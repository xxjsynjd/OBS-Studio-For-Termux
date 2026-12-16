/*
 * Termux:API 麦克风输入源 for OBS Studio (Android/Termux)
 *
 * 为什么要分段：Termux:API 的 termux-microphone-record 底层是 Android
 * MediaRecorder，只能录成 aac / amr / opus 文件，拿不到裸 PCM，也没有
 * 直播流接口。所以这里用「分段录制 + 逐段解码」：
 *
 *   1. termux-microphone-record 开录一段（-l 0 不限时，由我们控制长度）
 *   2. 睡 N 秒后 termux-microphone-record -q 让它收尾落盘
 *   3. ffmpeg 把这段 m4a 解成 s16le 48k 立体声，从 stdout 读回来
 *   4. 转 float planar，obs_source_output_audio 输出，时间戳连续累加
 *
 * 代价是延迟约等于一个分段长度（默认 1 秒，最小值也是 1 秒），段与段
 * 之间有极短的间隙。这是 Termux:API 能力的硬上限，不是实现偷懒。
 *
 * 麦克风走这里；系统内录（应用声音）请用 pulse-system-audio 源。
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * 作者 / Author：沈诗淳（xxjsynjd） <https://github.com/xxjsynjd>
 * 主页 / 跨平台 ID：信息技术疑难解答 · 项目：CamStream / LanCast / OBS-Studio-For-Termux
 */

#include <obs-module.h>
#include <util/platform.h>
#include <util/threading.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TM_ID "termux_mic_source"
#define TM_OUT_RATE 48000
#define TM_OUT_CH 2

struct tm_data {
	obs_source_t *source;
	pthread_t thread;
	bool thread_valid;
	volatile bool running;
	pthread_mutex_t lock;

	int seg_sec;
	bool keep_segments;
	char seg_dir[512];
	char seg_path[576];

	uint64_t ts_ns;
	float *planar[TM_OUT_CH];
	int planar_cap;
};

static const char *tm_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return "Termux:API 麦克风";
}

static void tm_get_defaults(obs_data_t *settings)
{
	obs_data_set_default_int(settings, "seg_sec", 1);
	obs_data_set_default_bool(settings, "keep_segments", false);
	obs_data_set_default_string(settings, "seg_dir", "");
}

static obs_properties_t *tm_get_properties(void *data)
{
	UNUSED_PARAMETER(data);
	obs_properties_t *props = obs_properties_create();

	obs_properties_add_int(props, "seg_sec", "分段长度（秒）", 1, 5, 1);
	obs_properties_add_bool(props, "keep_segments", "保留分段 m4a 文件");
	obs_properties_add_text(props, "seg_dir", "分段文件目录（留空用临时目录）",
				OBS_TEXT_DEFAULT);

	obs_properties_add_text(
		props, "hint",
		"说明：Termux:API 只能录 aac/amr 文件，没有裸 PCM 流，"
		"所以是分段录制再解码，延迟约等于分段长度，段间有极短间隙。"
		"系统内录请用「PulseAudio 系统音频」源。",
		OBS_TEXT_INFO);

	return props;
}

static bool tm_reserve(struct tm_data *ctx, int frames)
{
	if (frames <= ctx->planar_cap)
		return true;

	for (int c = 0; c < TM_OUT_CH; c++) {
		float *p = (float *)brealloc(ctx->planar[c],
					     sizeof(float) * (size_t)frames);
		if (!p)
			return false;
		ctx->planar[c] = p;
	}
	ctx->planar_cap = frames;
	return true;
}

static bool tm_emit(struct tm_data *ctx, const int16_t *raw, int frames)
{
	if (!tm_reserve(ctx, frames))
		return false;

	for (int i = 0; i < frames; i++) {
		ctx->planar[0][i] = (float)raw[i * 2 + 0] / 32768.0f;
		ctx->planar[1][i] = (float)raw[i * 2 + 1] / 32768.0f;
	}

	struct obs_source_audio out;
	memset(&out, 0, sizeof(out));
	for (int c = 0; c < TM_OUT_CH; c++)
		out.data[c] = (const uint8_t *)ctx->planar[c];
	out.frames = (uint32_t)frames;
	out.speakers = SPEAKERS_STEREO;
	out.format = AUDIO_FORMAT_FLOAT_PLANAR;
	out.samples_per_sec = TM_OUT_RATE;

	if (ctx->ts_ns == 0)
		ctx->ts_ns = os_gettime_ns();
	out.timestamp = ctx->ts_ns;
	ctx->ts_ns += (uint64_t)frames * 1000000000ULL / TM_OUT_RATE;

	obs_source_output_audio(ctx->source, &out);
	return true;
}

/* 解码一段 m4a 并投递 */
static void tm_decode_segment(struct tm_data *ctx)
{
	FILE *f = fopen(ctx->seg_path, "rb");
	if (!f)
		return;
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	fclose(f);
	if (size <= 0) {
		blog(LOG_WARNING, "[termux-mic] 分段文件为空: %s", ctx->seg_path);
		return;
	}

	char cmd[1024];
	snprintf(cmd, sizeof(cmd),
		 "ffmpeg -hide_banner -loglevel error -i '%s' -f s16le "
		 "-acodec pcm_s16le -ac %d -ar %d - 2>/dev/null",
		 ctx->seg_path, TM_OUT_CH, TM_OUT_RATE);

	FILE *pipe = popen(cmd, "r");
	if (!pipe) {
		blog(LOG_ERROR, "[termux-mic] ffmpeg 启动失败");
		return;
	}

	const int chunk = TM_OUT_RATE / 10; /* 100ms */
	int16_t *buf = (int16_t *)malloc(sizeof(int16_t) * (size_t)chunk * TM_OUT_CH);
	if (!buf) {
		pclose(pipe);
		return;
	}

	while (os_atomic_load_bool(&ctx->running)) {
		size_t got = fread(buf, sizeof(int16_t) * TM_OUT_CH, (size_t)chunk, pipe);
		if (got == 0)
			break;
		if (!tm_emit(ctx, buf, (int)got))
			break;
	}

	free(buf);
	pclose(pipe);
}

/* 录一段 */
static void tm_record_segment(struct tm_data *ctx)
{
	remove(ctx->seg_path);

	char cmd[1024];
	snprintf(cmd, sizeof(cmd),
		 "termux-microphone-record -f '%s' -l 0 -e aac -b 128 -r 44100 -c 1 "
		 ">/dev/null 2>&1",
		 ctx->seg_path);
	if (system(cmd) != 0) {
		blog(LOG_WARNING, "[termux-mic] 录音启动失败");
		return;
	}

	const int step = 50;
	int waited = 0;
	const int total = ctx->seg_sec * 1000;
	while (waited < total && os_atomic_load_bool(&ctx->running)) {
		os_sleep_ms((uint32_t)(step < total - waited ? step : total - waited));
		waited += step;
	}

	if (system("termux-microphone-record -q >/dev/null 2>&1") != 0)
		blog(LOG_WARNING, "[termux-mic] 停止录音失败");
	os_sleep_ms(120); /* 等 MediaRecorder 把 moov 写完 */
}

static void *tm_thread(void *param)
{
	struct tm_data *ctx = (struct tm_data *)param;

	blog(LOG_INFO, "[termux-mic] 采集线程启动，分段 %d 秒，目录 %s",
	     ctx->seg_sec, ctx->seg_path);

	while (os_atomic_load_bool(&ctx->running)) {
		tm_record_segment(ctx);
		if (!os_atomic_load_bool(&ctx->running))
			break;
		tm_decode_segment(ctx);
		if (!ctx->keep_segments)
			remove(ctx->seg_path);
	}

	system("termux-microphone-record -q >/dev/null 2>&1");
	blog(LOG_INFO, "[termux-mic] 采集线程退出");
	return NULL;
}

static void *tm_create(obs_data_t *settings, obs_source_t *source)
{
	struct tm_data *ctx = (struct tm_data *)bzalloc(sizeof(struct tm_data));
	ctx->source = source;
	pthread_mutex_init(&ctx->lock, NULL);

	ctx->seg_sec = (int)obs_data_get_int(settings, "seg_sec");
	if (ctx->seg_sec < 1)
		ctx->seg_sec = 1;
	if (ctx->seg_sec > 5)
		ctx->seg_sec = 5;

	ctx->keep_segments = obs_data_get_bool(settings, "keep_segments");
	snprintf(ctx->seg_dir, sizeof(ctx->seg_dir), "%s",
		 obs_data_get_string(settings, "seg_dir"));

	if (ctx->seg_dir[0])
		snprintf(ctx->seg_path, sizeof(ctx->seg_path), "%s/obs-mic-seg.m4a",
			 ctx->seg_dir);
	else
		snprintf(ctx->seg_path, sizeof(ctx->seg_path),
			 "/data/data/com.termux/files/usr/tmp/obs-mic-seg.m4a");

	return ctx;
}

static void tm_destroy(void *data)
{
	struct tm_data *ctx = (struct tm_data *)data;
	if (!ctx)
		return;

	if (ctx->thread_valid) {
		os_atomic_set_bool(&ctx->running, false);
		pthread_join(ctx->thread, NULL);
		ctx->thread_valid = false;
	}

	for (int c = 0; c < TM_OUT_CH; c++)
		bfree(ctx->planar[c]);

	pthread_mutex_destroy(&ctx->lock);
	bfree(ctx);
}

static void tm_update(void *data, obs_data_t *settings)
{
	struct tm_data *ctx = (struct tm_data *)data;
	pthread_mutex_lock(&ctx->lock);

	int seg = (int)obs_data_get_int(settings, "seg_sec");
	ctx->seg_sec = seg < 1 ? 1 : (seg > 5 ? 5 : seg);
	ctx->keep_segments = obs_data_get_bool(settings, "keep_segments");
	snprintf(ctx->seg_dir, sizeof(ctx->seg_dir), "%s",
		 obs_data_get_string(settings, "seg_dir"));

	pthread_mutex_unlock(&ctx->lock);
}

static void tm_activate(void *data)
{
	struct tm_data *ctx = (struct tm_data *)data;
	if (ctx->thread_valid)
		return;

	ctx->ts_ns = 0;
	os_atomic_set_bool(&ctx->running, true);
	if (pthread_create(&ctx->thread, NULL, tm_thread, ctx) == 0)
		ctx->thread_valid = true;
	else
		blog(LOG_ERROR, "[termux-mic] 线程创建失败");
}

static void tm_deactivate(void *data)
{
	struct tm_data *ctx = (struct tm_data *)data;
	if (!ctx->thread_valid)
		return;

	os_atomic_set_bool(&ctx->running, false);
	pthread_join(ctx->thread, NULL);
	ctx->thread_valid = false;
}

struct obs_source_info termux_mic_source = {
	.id = TM_ID,
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_AUDIO,
	.get_name = tm_get_name,
	.create = tm_create,
	.destroy = tm_destroy,
	.update = tm_update,
	.get_defaults = tm_get_defaults,
	.get_properties = tm_get_properties,
	.activate = tm_activate,
	.deactivate = tm_deactivate,
};

OBS_DECLARE_MODULE()

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Termux:API 麦克风输入（分段录制 + ffmpeg 解码）";
}

MODULE_EXPORT bool obs_module_load(void)
{
	obs_register_source(&termux_mic_source);
	blog(LOG_INFO, "[termux-mic] 插件加载完成，源 ID: %s", TM_ID);
	return true;
}
