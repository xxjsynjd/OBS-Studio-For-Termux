/*
 * Termux:API camera source for OBS Studio (Android/Termux)
 *
 * Termux:API 没有视频流接口，只有 termux-camera-photo 的单张 JPEG 拍照能力，
 * 所以这里用「轮询抓帧」的方式实现异步视频源：后台线程按设定的帧率反复调用
 * termux-camera-photo 落一张 JPEG 到临时目录，用 libjpeg 解码后转 I420，
 * 通过 obs_source_output_video 输出。
 *
 * 受 termux-camera-photo 单次调用耗时（am broadcast + Camera2 拍摄）限制，
 * 稳定可用帧率在 1~3 fps，属性里上限给到 10 fps。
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

#include <jpeglib.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TC_ID "termux_camera_source"
#define TC_MAX_DIM 8192
/* 低于该平均亮度的帧视为传感器未收敛的黑帧 */
#define TC_BLACK_THRESHOLD 24

struct tc_data {
	obs_source_t *source;
	pthread_t thread;
	bool thread_valid;
	volatile bool running;
	pthread_mutex_t lock;

	char cam_id[32];
	char tmp_path[512];
	int fps;

	int width;
	int height;
	uint64_t frames_ok;
	uint64_t frames_fail;
	uint64_t frames_black;
};

struct tc_jpeg_err {
	struct jpeg_error_mgr pub;
	jmp_buf jump;
};

static void tc_jpeg_error_exit(j_common_ptr cinfo)
{
	struct tc_jpeg_err *err = (struct tc_jpeg_err *)cinfo->err;
	longjmp(err->jump, 1);
}

static const char *tc_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return "Termux:API 相机";
}

static void tc_get_defaults(obs_data_t *settings)
{
	obs_data_set_default_string(settings, "cam_id", "0");
	obs_data_set_default_int(settings, "fps", 2);
	obs_data_set_default_string(settings, "tmp_path",
				    "/data/data/com.termux/files/usr/tmp/obs-tc-frame.jpg");
}

static obs_properties_t *tc_get_properties(void *data)
{
	UNUSED_PARAMETER(data);
	obs_properties_t *props = obs_properties_create();

	obs_properties_add_text(props, "cam_id",
				"摄像头编号（termux-camera-info 里的 id）",
				OBS_TEXT_DEFAULT);
	obs_properties_add_int(props, "fps", "抓帧帧率", 1, 10, 1);
	obs_properties_add_text(props, "tmp_path", "临时帧文件路径",
				OBS_TEXT_DEFAULT);

	obs_properties_add_text(
		props, "hint",
		"说明：Termux:API 只能单张拍照，帧率受 am broadcast 延迟限制，"
		"建议 1~3 fps；相机权限需在 Termux:API 应用里授予。",
		OBS_TEXT_INFO);

	return props;
}

/* RGB24 -> I420，简单 4:2:0 抽样 */
static void tc_rgb_to_i420(const uint8_t *rgb, int w, int h, uint8_t *y_plane,
			   uint8_t *u_plane, uint8_t *v_plane)
{
	const int cw = (w + 1) / 2;
	const int ch = (h + 1) / 2;

	for (int j = 0; j < h; j++) {
		const uint8_t *row = rgb + (size_t)j * w * 3;
		for (int i = 0; i < w; i++) {
			const uint8_t r = row[i * 3 + 0];
			const uint8_t g = row[i * 3 + 1];
			const uint8_t b = row[i * 3 + 2];
			int yy = ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16;
			y_plane[(size_t)j * w + i] = (uint8_t)(yy < 0 ? 0 : (yy > 255 ? 255 : yy));
		}
	}

	for (int j = 0; j < ch; j++) {
		for (int i = 0; i < cw; i++) {
			int sx = i * 2;
			int sy = j * 2;
			if (sx >= w)
				sx = w - 1;
			if (sy >= h)
				sy = h - 1;
			const uint8_t *p = rgb + ((size_t)sy * w + sx) * 3;
			const int r = p[0], g = p[1], b = p[2];
			int uu = ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128;
			int vv = ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128;
			u_plane[(size_t)j * cw + i] =
				(uint8_t)(uu < 0 ? 0 : (uu > 255 ? 255 : uu));
			v_plane[(size_t)j * cw + i] =
				(uint8_t)(vv < 0 ? 0 : (vv > 255 ? 255 : vv));
		}
	}
}

/* 解码一张 JPEG 并投递为异步视频帧 */
static bool tc_push_jpeg(struct tc_data *ctx, const uint8_t *jpg, size_t len)
{
	struct jpeg_decompress_struct cinfo;
	struct tc_jpeg_err jerr;
	uint8_t *volatile rgb = NULL;
	volatile bool ok = false;

	memset(&cinfo, 0, sizeof(cinfo));
	memset(&jerr, 0, sizeof(jerr));

	cinfo.err = jpeg_std_error(&jerr.pub);
	jerr.pub.error_exit = tc_jpeg_error_exit;

	if (setjmp(jerr.jump)) {
		jpeg_destroy_decompress(&cinfo);
		free((void *)rgb);
		return false;
	}

	jpeg_create_decompress(&cinfo);
	jpeg_mem_src(&cinfo, jpg, (unsigned long)len);
	jpeg_read_header(&cinfo, TRUE);
	cinfo.out_color_space = JCS_RGB;
	/* 相机全尺寸 4208x3120，用 DCT 缩放降到 1/4（约 1052x780），
	 * 既躲开尺寸上限，也让解码和 RGB->I420 转换便宜十几倍 */
	cinfo.scale_num = 1;
	cinfo.scale_denom = 4;
	jpeg_start_decompress(&cinfo);

	int w = (int)cinfo.output_width;
	int h = (int)cinfo.output_height;

	if (w <= 0 || h <= 0 || w > TC_MAX_DIM || h > TC_MAX_DIM) {
		blog(LOG_WARNING, "[termux-camera] 尺寸超限 %dx%d（上限 %d）", w, h, TC_MAX_DIM);
		jpeg_abort_decompress(&cinfo);
		jpeg_destroy_decompress(&cinfo);
		return false;
	}

	rgb = (uint8_t *)malloc((size_t)w * h * 3);
	if (!rgb) {
		jpeg_abort_decompress(&cinfo);
		jpeg_destroy_decompress(&cinfo);
		return false;
	}

	while (cinfo.output_scanline < cinfo.output_height) {
		uint8_t *row = rgb + (size_t)cinfo.output_scanline * w * 3;
		jpeg_read_scanlines(&cinfo, &row, 1);
	}

	jpeg_finish_decompress(&cinfo);
	jpeg_destroy_decompress(&cinfo);

	pthread_mutex_lock(&ctx->lock);
	ctx->width = w;
	ctx->height = h;
	pthread_mutex_unlock(&ctx->lock);

	struct obs_source_frame frame;
	memset(&frame, 0, sizeof(frame));
	obs_source_frame_init(&frame, VIDEO_FORMAT_BGRA, (uint32_t)w,
			      (uint32_t)h);

	if (frame.data[0]) {
		uint64_t ysum = 0;
		size_t ysamples = 0;
		for (int j = 0; j < h; j++) {
			const uint8_t *sp = rgb + (size_t)j * w * 3;
			uint8_t *dp = frame.data[0] +
				      (size_t)j * frame.linesize[0];
			for (int i = 0; i < w; i++) {
				const int r = sp[i * 3 + 0];
				const int g = sp[i * 3 + 1];
				const int b = sp[i * 3 + 2];
				dp[i * 4 + 0] = (uint8_t)b;
				dp[i * 4 + 1] = (uint8_t)g;
				dp[i * 4 + 2] = (uint8_t)r;
				dp[i * 4 + 3] = 255;
				if ((((size_t)j * w + i) % 97) == 0) {
					int yy = ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16;
					ysum += (uint64_t)(yy < 0 ? 0 : yy);
					ysamples++;
				}
			}
		}
		int avgY = (int)(ysamples ? ysum / ysamples : 0);

		if (avgY < TC_BLACK_THRESHOLD) {
			ctx->frames_black++;
			if ((ctx->frames_black % 20) == 1)
				blog(LOG_WARNING,
				     "[termux-camera] 丢弃全黑帧 %dx%d avgY=%d（累计 %llu）",
				     w, h, avgY,
				     (unsigned long long)ctx->frames_black);
			goto finish;
		}

		frame.timestamp = os_gettime_ns();
		obs_source_output_video(ctx->source, &frame);
		ctx->frames_ok++;
		if (ctx->frames_ok == 1)
			blog(LOG_INFO,
			     "[termux-camera] 首帧已送达 %dx%d avgY=%d",
			     w, h, avgY);
		ok = true;
finish:
		;
	}

	obs_source_frame_free(&frame);
	free((void *)rgb);
	return ok;
}

static bool tc_grab_once(struct tc_data *ctx)
{
	char cmd[768];
	snprintf(cmd, sizeof(cmd),
		 "timeout 8 termux-camera-photo -c '%s' '%s' >/dev/null 2>&1", ctx->cam_id,
		 ctx->tmp_path);

	if (system(cmd) != 0) {
		ctx->frames_fail++;
		return false;
	}

	FILE *f = fopen(ctx->tmp_path, "rb");
	if (!f) {
		ctx->frames_fail++;
		return false;
	}

	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (len <= 0 || len > 32 * 1024 * 1024) {
		fclose(f);
		ctx->frames_fail++;
		return false;
	}

	uint8_t *buf = (uint8_t *)malloc((size_t)len);
	if (!buf) {
		fclose(f);
		ctx->frames_fail++;
		return false;
	}
	size_t rd = fread(buf, 1, (size_t)len, f);
	fclose(f);
	/* 调试期保留最后一帧，便于核对 */

	bool ok = false;
	if (rd == (size_t)len)
		ok = tc_push_jpeg(ctx, buf, rd);

	free(buf);

	if (ok)
		ctx->frames_ok++;
	else
		ctx->frames_fail++;

	return ok;
}

static void *tc_thread(void *param)
{
	struct tc_data *ctx = (struct tc_data *)param;

	blog(LOG_INFO, "[termux-camera] 抓帧线程启动 cam=%s fps=%d", ctx->cam_id,
	     ctx->fps);

	while (os_atomic_load_bool(&ctx->running)) {
		tc_grab_once(ctx);
		int interval = 1000 / (ctx->fps > 0 ? ctx->fps : 2);
		os_sleep_ms((uint32_t)(interval > 50 ? interval : 50));
	}

	blog(LOG_INFO, "[termux-camera] 抓帧线程退出 ok=%llu fail=%llu",
	     (unsigned long long)ctx->frames_ok,
	     (unsigned long long)ctx->frames_fail);
	return NULL;
}

static void *tc_create(obs_data_t *settings, obs_source_t *source)
{
	struct tc_data *ctx = (struct tc_data *)bzalloc(sizeof(struct tc_data));
	ctx->source = source;
	pthread_mutex_init(&ctx->lock, NULL);

	const char *id = obs_data_get_string(settings, "cam_id");
	const char *tmp = obs_data_get_string(settings, "tmp_path");
	snprintf(ctx->cam_id, sizeof(ctx->cam_id), "%s",
		 (id && *id) ? id : "0");
	snprintf(ctx->tmp_path, sizeof(ctx->tmp_path), "%s",
		 (tmp && *tmp) ? tmp : "/data/data/com.termux/files/usr/tmp/obs-tc-frame.jpg");
	ctx->fps = (int)obs_data_get_int(settings, "fps");
	if (ctx->fps < 1)
		ctx->fps = 1;
	if (ctx->fps > 10)
		ctx->fps = 10;

	return ctx;
}

static void tc_destroy(void *data)
{
	struct tc_data *ctx = (struct tc_data *)data;
	if (!ctx)
		return;

	if (ctx->thread_valid) {
		os_atomic_set_bool(&ctx->running, false);
		pthread_join(ctx->thread, NULL);
		ctx->thread_valid = false;
	}

	pthread_mutex_destroy(&ctx->lock);
	bfree(ctx);
}

static void tc_update(void *data, obs_data_t *settings)
{
	struct tc_data *ctx = (struct tc_data *)data;
	pthread_mutex_lock(&ctx->lock);

	const char *id = obs_data_get_string(settings, "cam_id");
	const char *tmp = obs_data_get_string(settings, "tmp_path");
	snprintf(ctx->cam_id, sizeof(ctx->cam_id), "%s",
		 (id && *id) ? id : "0");
	snprintf(ctx->tmp_path, sizeof(ctx->tmp_path), "%s",
		 (tmp && *tmp) ? tmp : "/data/data/com.termux/files/usr/tmp/obs-tc-frame.jpg");

	int fps = (int)obs_data_get_int(settings, "fps");
	ctx->fps = fps < 1 ? 1 : (fps > 10 ? 10 : fps);

	pthread_mutex_unlock(&ctx->lock);
}

static void tc_activate(void *data)
{
	struct tc_data *ctx = (struct tc_data *)data;
	if (ctx->thread_valid)
		return;

	os_atomic_set_bool(&ctx->running, true);
	if (pthread_create(&ctx->thread, NULL, tc_thread, ctx) == 0)
		ctx->thread_valid = true;
	else
		blog(LOG_ERROR, "[termux-camera] 抓帧线程创建失败");
}

static void tc_deactivate(void *data)
{
	struct tc_data *ctx = (struct tc_data *)data;
	if (!ctx->thread_valid)
		return;

	os_atomic_set_bool(&ctx->running, false);
	pthread_join(ctx->thread, NULL);
	ctx->thread_valid = false;
}

static uint32_t tc_get_width(void *data)
{
	struct tc_data *ctx = (struct tc_data *)data;
	pthread_mutex_lock(&ctx->lock);
	uint32_t w = (uint32_t)(ctx->width > 0 ? ctx->width : 1280);
	pthread_mutex_unlock(&ctx->lock);
	return w;
}

static uint32_t tc_get_height(void *data)
{
	struct tc_data *ctx = (struct tc_data *)data;
	pthread_mutex_lock(&ctx->lock);
	uint32_t h = (uint32_t)(ctx->height > 0 ? ctx->height : 720);
	pthread_mutex_unlock(&ctx->lock);
	return h;
}

struct obs_source_info termux_camera_source = {
	.id = TC_ID,
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_ASYNC_VIDEO,
	.get_name = tc_get_name,
	.create = tc_create,
	.destroy = tc_destroy,
	.update = tc_update,
	.get_defaults = tc_get_defaults,
	.get_properties = tc_get_properties,
	.activate = tc_activate,
	.deactivate = tc_deactivate,
	.get_width = tc_get_width,
	.get_height = tc_get_height,
};

OBS_DECLARE_MODULE()

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Termux:API 相机源（termux-camera-photo 轮询抓帧）";
}

MODULE_EXPORT bool obs_module_load(void)
{
	obs_register_source(&termux_camera_source);
	blog(LOG_INFO, "[termux-camera] 插件加载完成，源 ID: %s", TC_ID);
	return true;
}
