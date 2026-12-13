/* headless_shoot —— 无 UI 的 libobs 渲染取证工具（pyviz 几何验证用）
 * 用法：headless_shoot <插件so目录> <插件data目录> <输出PPM> [参数...]
 * 参数：rot <0..3>  crop <l> <t> <r> <b>  rect <x> <y> <w> <h>  media <文件路径>
 */
#include <obs.h>
#include <obs-module.h>
#include <graphics/graphics.h>
#include <util/base.h>
#include <util/platform.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void write_ppm(const char *path, uint8_t *data, uint32_t linesize,
		      uint32_t w, uint32_t h)
{
	FILE *f = fopen(path, "wb");
	if (!f) {
		fprintf(stderr, "打不开输出文件 %s\n", path);
		return;
	}
	fprintf(f, "P6\n%u %u\n255\n", w, h);
	for (uint32_t y = 0; y < h; y++) {
		uint8_t *row = data + y * linesize;
		for (uint32_t x = 0; x < w; x++) {
			uint8_t px[3] = {row[x * 4 + 0], row[x * 4 + 1], row[x * 4 + 2]};
			fwrite(px, 1, 3, f);
		}
	}
	fclose(f);
}

int main(int argc, char **argv)
{
	if (argc < 4) {
		fprintf(stderr, "用法：%s <rundir> <data目录未用> <out.ppm> [参数]\n", argv[0]);
		return 2;
	}
	const char *bindir = argv[1];
	const char *datadir = argv[2];
	const char *outpath = argv[3];

	int rot = 0, media_show = 0;
	float crop[4] = {0};
	float rect[4] = {0.10f, 0.10f, 0.60f, 0.30f};
	const char *mediafile = NULL;
	for (int i = 4; i < argc; i++) {
		if (!strcmp(argv[i], "rot") && i + 1 < argc) rot = atoi(argv[++i]);
		else if (!strcmp(argv[i], "media") && i + 1 < argc) {
			mediafile = argv[++i];
			media_show = 1;
		} else if (!strcmp(argv[i], "crop") && i + 4 < argc) {
			for (int k = 0; k < 4; k++) crop[k] = (float)atof(argv[++i]);
		} else if (!strcmp(argv[i], "rect") && i + 4 < argc) {
			for (int k = 0; k < 4; k++) rect[k] = (float)atof(argv[++i]);
		}
	}

	if (!obs_startup("en-US", NULL, NULL)) {
		fprintf(stderr, "obs_startup 失败\n");
		return 4;
	}

	struct obs_video_info ovi = {0};
	ovi.fps_num = 30;
	ovi.fps_den = 1;
	ovi.base_width = 1920;
	ovi.base_height = 1080;
	ovi.output_width = 1920;
	ovi.output_height = 1080;
	ovi.output_format = VIDEO_FORMAT_RGBA;
	ovi.adapter = 0;
	ovi.gpu_conversion = false;
	ovi.colorspace = VIDEO_CS_709;
	ovi.range = VIDEO_RANGE_FULL;
	ovi.scale_type = OBS_SCALE_BILINEAR;
	if (obs_reset_video(&ovi) != OBS_VIDEO_SUCCESS) {
		fprintf(stderr, "obs_reset_video 失败（可能没有可用 GL/EGL）\n");
		return 5;
	}

	struct obs_audio_info oai = {0};
	oai.samples_per_sec = 48000;
	oai.speakers = SPEAKERS_STEREO;
	obs_reset_audio(&oai);

	char binroot[512], dataroot[512], libobsdata[512];
	snprintf(binroot, sizeof binroot, "%s/lib/obs-plugins/%%module%%.so", bindir);
	snprintf(dataroot, sizeof dataroot, "%s/share/obs/obs-plugins/%%module%%", bindir);
	snprintf(libobsdata, sizeof libobsdata, "%s/share/obs/libobs", bindir);
	obs_add_data_path(libobsdata);
	obs_add_module_path(binroot, dataroot);
	struct obs_module_failure_info mfi = {0};
	obs_load_all_modules2(&mfi);
	fprintf(stderr, "模块加载失败数=%d\n", (int)mfi.count);

	obs_data_t *s = obs_data_create();
	obs_data_set_bool(s, "media_grp", media_show);
	if (mediafile) {
		obs_data_set_bool(s, "is_local_file", true);
		obs_data_set_string(s, "local_file", mediafile);
		obs_data_set_bool(s, "looping", true);
	}
	obs_data_set_bool(s, "on_vu", true);
	obs_data_set_bool(s, "on_spec2d", true);
	obs_data_set_bool(s, "on_spec3d", false);
	obs_data_set_double(s, "rect_vu_0", 0.03);
	obs_data_set_double(s, "rect_vu_1", 0.86);
	obs_data_set_double(s, "rect_vu_2", 0.94);
	obs_data_set_double(s, "rect_vu_3", 0.09);
	for (int k = 0; k < 4; k++) {
		char key[32];
		snprintf(key, sizeof key, "rect_spec2d_%d", k);
		obs_data_set_double(s, key, rect[k]);
	}
	obs_data_set_int(s, "rot_spec2d", rot);
	obs_data_set_int(s, "rot_vu", rot);
	for (int k = 0; k < 4; k++) {
		char key[32];
		snprintf(key, sizeof key, "crop_spec2d_%d", k);
		obs_data_set_double(s, key, crop[k]);
		snprintf(key, sizeof key, "crop_vu_%d", k);
		obs_data_set_double(s, key, crop[k]);
	}
	obs_source_t *src = obs_source_create("pyviz_source", "headless", s, NULL);
	if (!src) {
		fprintf(stderr, "创建 pyviz_source 失败\n");
		return 6;
	}

	/* 让源进入活动状态，由 libobs 视频线程自己 tick/解码 */
	obs_source_inc_showing(src);
	obs_source_inc_active(src);
	os_sleep_ms(2500);

	obs_enter_graphics();
	gs_texrender_t *tr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	gs_texrender_begin(tr, 1920, 1080);
	struct vec4 bg = {0.094f, 0.125f, 0.172f, 1.0f};
	gs_clear(GS_CLEAR_COLOR, &bg, 1.0f, 0);
	obs_source_video_render(src);
	gs_texrender_end(tr);
	gs_stagesurf_t *stg = gs_stagesurface_create(1920, 1080, GS_RGBA);
	gs_stage_texture(stg, gs_texrender_get_texture(tr));
	uint8_t *d = NULL;
	uint32_t linesize = 0;
	gs_stagesurface_map(stg, &d, &linesize);
	write_ppm(outpath, d, linesize, 1920, 1080);
	gs_stagesurface_unmap(stg);
	gs_stagesurface_destroy(stg);
	gs_texrender_destroy(tr);
	obs_leave_graphics();

	obs_source_release(src);
	obs_data_release(s);
	obs_shutdown();
	fprintf(stderr, "已写出 %s\n", outpath);
	return 0;
}
