/*
 * PulseAudio 系统音频（内录）源 for OBS Studio (Android/Termux)
 *
 * 抓的是 Termux pulseaudio 里 sink 的 monitor 源，也就是「设备正在播放的
 * 声音」——不是麦克风。Android 上要能内录，前提是应用声音真的经过这个
 * pulse sink（module-sles-sink），否则 monitor 只有静音。
 *
 * 实现：parec 直接吐裸 PCM 到 stdout，线程读管道 -> s16le 转 float planar
 * -> obs_source_output_audio。跟麦克风那条 Termux:API 链路完全独立。
 *
 * 需要的 pulse 侧准备：
 *     pulseaudio --start
 *     pactl list short sources        # 找到 *.monitor 那个源
 * 我们的 ~/.config/pulse/default.pa 里已经 load-module module-sles-source，
 * 但内录用的是 module-sles-sink 产生的 monitor，默认就在。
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

#define PS_ID "pulse_system_audio_source"
#define PS_DEFAULT_DEVICE "OpenSL_ES_sink.monitor"
#define PS_MAX_CH 2

struct ps_data {
	obs_source_t *source;
	pthread_t thread;
	bool thread_valid;
	volatile bool running;
	pthread_mutex_t lock;

	int rate;
	int latency_ms;
	char device[128];

	uint64_t ts_ns;
	float *planar[PS_MAX_CH];
	int planar_cap;
};

static const char *ps_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return "PulseAudio 系统音频";
}

static void ps_get_defaults(obs_data_t *settings)
{
	obs_data_set_default_string(settings, "device", PS_DEFAULT_DEVICE);
	obs_data_set_default_int(settings, "rate", 48000);
	obs_data_set_default_int(settings, "latency_ms", 20);
}

static obs_properties_t *ps_get_properties(void *data)
{
	UNUSED_PARAMETER(data);
	obs_properties_t *props = obs_properties_create();

	obs_properties_add_text(props, "device",
				"PulseAudio 源名（*.monitor 用于内录）",
				OBS_TEXT_DEFAULT);
	obs_properties_add_int_slider(props, "rate", "采样率", 8000, 48000, 1000);
	obs_properties_add_int(props, "latency_ms", "延迟 (ms)", 5, 200, 5);

	obs_properties_add_text(
		props, "hint",
		"用 pactl list short sources 查源名；OpenSL_ES_sink.monitor 是"
		"设备播放声音的回环，OpenSL_ES_source 才是麦克风（走 pulse）。"
		"麦克风请用 Termux:API 麦克风源。",
		OBS_TEXT_INFO);

	return props;
}

static bool ps_reserve(struct ps_data *ctx, int frames)
{
	if (frames <= ctx->planar_cap)
		return true;

	for (int c = 0; c < PS_MAX_CH; c++) {
		float *p = (float *)brealloc(ctx->planar[c],
					     sizeof(float) * (size_t)frames);
		if (!p)
			return false;
		ctx->planar[c] = p;
	}
	ctx->planar_cap = frames;
	return true;
}

static void *ps_thread(void *param)
{
	struct ps_data *ctx = (struct ps_data *)param;

	char cmd[768];
	const char *dev = ctx->device[0] ? ctx->device : PS_DEFAULT_DEVICE;
	snprintf(cmd, sizeof(cmd),
		 "parec --format=s16le --rate=%d --channels=%d --latency-msec=%d "
		 "--device='%s' 2>/dev/null",
		 ctx->rate, PS_MAX_CH, ctx->latency_ms, dev);

	FILE *pipe = popen(cmd, "r");
	if (!pipe) {
		blog(LOG_ERROR, "[pulse-system-audio] parec 启动失败，检查 pulseaudio");
		return NULL;
	}
	blog(LOG_INFO, "[pulse-system-audio] parec 已启动: %s", cmd);

	const int chunk = (ctx->rate / 1000) * (ctx->latency_ms > 0 ? ctx->latency_ms : 20);
	const int cap = chunk > 0 ? chunk : 960;
	int16_t *raw = (int16_t *)malloc(sizeof(int16_t) * (size_t)cap * PS_MAX_CH);

	if (!raw || !ps_reserve(ctx, cap)) {
		free(raw);
		pclose(pipe);
		return NULL;
	}

	while (os_atomic_load_bool(&ctx->running)) {
		size_t got = fread(raw, sizeof(int16_t) * PS_MAX_CH, (size_t)cap, pipe);
		if (got == 0) {
			if (feof(pipe))
				break;
			continue;
		}
		if (!ps_reserve(ctx, (int)got))
			break;

		for (size_t i = 0; i < got; i++) {
			ctx->planar[0][i] = (float)raw[i * 2 + 0] / 32768.0f;
			ctx->planar[1][i] = (float)raw[i * 2 + 1] / 32768.0f;
		}

		struct obs_source_audio out;
		memset(&out, 0, sizeof(out));
		for (int c = 0; c < PS_MAX_CH; c++)
			out.data[c] = (const uint8_t *)ctx->planar[c];
		out.frames = (uint32_t)got;
		out.speakers = SPEAKERS_STEREO;
		out.format = AUDIO_FORMAT_FLOAT_PLANAR;
		out.samples_per_sec = (uint32_t)ctx->rate;

		if (ctx->ts_ns == 0)
			ctx->ts_ns = os_gettime_ns();
		out.timestamp = ctx->ts_ns;
		ctx->ts_ns += (uint64_t)got * 1000000000ULL / (uint64_t)ctx->rate;

		obs_source_output_audio(ctx->source, &out);
	}

	free(raw);
	pclose(pipe);
	blog(LOG_INFO, "[pulse-system-audio] parec 管道已关闭");
	return NULL;
}

static void *ps_create(obs_data_t *settings, obs_source_t *source)
{
	struct ps_data *ctx = (struct ps_data *)bzalloc(sizeof(struct ps_data));
	ctx->source = source;
	pthread_mutex_init(&ctx->lock, NULL);

	ctx->rate = (int)obs_data_get_int(settings, "rate");
	if (ctx->rate < 8000)
		ctx->rate = 48000;

	ctx->latency_ms = (int)obs_data_get_int(settings, "latency_ms");
	if (ctx->latency_ms < 5)
		ctx->latency_ms = 20;

	snprintf(ctx->device, sizeof(ctx->device), "%s",
		 obs_data_get_string(settings, "device"));
	if (!ctx->device[0])
		snprintf(ctx->device, sizeof(ctx->device), "%s", PS_DEFAULT_DEVICE);

	return ctx;
}

static void ps_destroy(void *data)
{
	struct ps_data *ctx = (struct ps_data *)data;
	if (!ctx)
		return;

	if (ctx->thread_valid) {
		os_atomic_set_bool(&ctx->running, false);
		pthread_join(ctx->thread, NULL);
		ctx->thread_valid = false;
	}

	for (int c = 0; c < PS_MAX_CH; c++)
		bfree(ctx->planar[c]);

	pthread_mutex_destroy(&ctx->lock);
	bfree(ctx);
}

static void ps_update(void *data, obs_data_t *settings)
{
	struct ps_data *ctx = (struct ps_data *)data;
	pthread_mutex_lock(&ctx->lock);

	int rate = (int)obs_data_get_int(settings, "rate");
	int lat = (int)obs_data_get_int(settings, "latency_ms");
	ctx->rate = rate < 8000 ? 48000 : rate;
	ctx->latency_ms = lat < 5 ? 20 : lat;

	snprintf(ctx->device, sizeof(ctx->device), "%s",
		 obs_data_get_string(settings, "device"));
	if (!ctx->device[0])
		snprintf(ctx->device, sizeof(ctx->device), "%s", PS_DEFAULT_DEVICE);

	pthread_mutex_unlock(&ctx->lock);
}

static void ps_activate(void *data)
{
	struct ps_data *ctx = (struct ps_data *)data;
	if (ctx->thread_valid)
		return;

	ctx->ts_ns = 0;
	os_atomic_set_bool(&ctx->running, true);
	if (pthread_create(&ctx->thread, NULL, ps_thread, ctx) == 0)
		ctx->thread_valid = true;
	else
		blog(LOG_ERROR, "[pulse-system-audio] 线程创建失败");
}

static void ps_deactivate(void *data)
{
	struct ps_data *ctx = (struct ps_data *)data;
	if (!ctx->thread_valid)
		return;

	os_atomic_set_bool(&ctx->running, false);
	pthread_join(ctx->thread, NULL);
	ctx->thread_valid = false;
}

struct obs_source_info pulse_system_audio_source = {
	.id = PS_ID,
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_AUDIO,
	.get_name = ps_get_name,
	.create = ps_create,
	.destroy = ps_destroy,
	.update = ps_update,
	.get_defaults = ps_get_defaults,
	.get_properties = ps_get_properties,
	.activate = ps_activate,
	.deactivate = ps_deactivate,
};

OBS_DECLARE_MODULE()

MODULE_EXPORT const char *obs_module_description(void)
{
	return "PulseAudio 系统音频（sink monitor 内录）";
}

MODULE_EXPORT bool obs_module_load(void)
{
	obs_register_source(&pulse_system_audio_source);
	blog(LOG_INFO, "[pulse-system-audio] 插件加载完成，源 ID: %s", PS_ID);
	return true;
}
