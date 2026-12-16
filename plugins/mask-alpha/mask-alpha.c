/*
 * mask-alpha —— 定界框 alpha 滤镜（aarch64 / OBS 30）
 * 读上游 obs-detect 公布的定界框，把上游整幅渲染到 RGBA texrender，
 * 只把框内那一块画出去，框外 alpha=0 —— 真正的透明通道。
 *
 * 说明：本人新增的 mask-alpha 滤镜，复用 background-filter 的分割结果做 alpha 抠像。
 * 作者 / Author：沈诗淳（xxjsynjd） <https://github.com/xxjsynjd>
 * 主页 / 跨平台 ID：信息技术疑难解答 · 项目：CamStream / LanCast / OBS-Studio-For-Termux
 */
#include <obs-module.h>
#include <obs-config.h>
#include <graphics/graphics.h>
#include <util/bmem.h>

static obs_module_t *g_module = NULL;

struct ma_data {
	obs_source_t *context;
	int last_x, last_y, last_w, last_h;
};

static const char *ma_get_name(void *unused)
{
	(void)unused;
	return "Mask Alpha (定界框透明)";
}

static void *ma_create(obs_data_t *settings, obs_source_t *source)
{
	(void)settings;
	struct ma_data *d = bzalloc(sizeof(*d));
	d->context = source;
	blog(LOG_INFO, "[mask-alpha] created (texrender mode)");
	return d;
}

static void ma_destroy(void *data)
{
	bfree(data);
}

static void ma_update(void *data, obs_data_t *settings)
{
	(void)data;
	(void)settings;
}

static void ma_render(void *data, gs_effect_t *unused)
{
	(void)unused;
	struct ma_data *d = data;
	obs_source_t *target = obs_filter_get_target(d->context);
	obs_source_t *parent = obs_filter_get_parent(d->context);

	if (!target || !parent) {
		obs_source_skip_video_filter(d->context);
		return;
	}

	int bx = 0, by = 0, bw = 0, bh = 0, fw = 0, fh = 0;
	bool ok = false;
	obs_data_t *ps = obs_source_get_private_settings(parent);
	if (ps) {
		bx = (int)obs_data_get_int(ps, "dbg_box_x");
		by = (int)obs_data_get_int(ps, "dbg_box_y");
		bw = (int)obs_data_get_int(ps, "dbg_box_w");
		bh = (int)obs_data_get_int(ps, "dbg_box_h");
		fw = (int)obs_data_get_int(ps, "dbg_box_fw");
		fh = (int)obs_data_get_int(ps, "dbg_box_fh");
		ok = obs_data_get_bool(ps, "dbg_box_ok");
		obs_data_release(ps);
	}

	uint32_t sw = obs_source_get_base_width(target);
	uint32_t sh = obs_source_get_base_height(target);
	if (sw == 0 || sh == 0 || !ok || bw <= 0 || bh <= 0 || fw <= 0 || fh <= 0) {
		obs_source_skip_video_filter(d->context);
		return;
	}

	float kx = (float)sw / (float)fw;
	float ky = (float)sh / (float)fh;
	int x0 = (int)(bx * kx), y0 = (int)(by * ky);
	int w0 = (int)(bw * kx), h0 = (int)(bh * ky);
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x0 + w0 > (int)sw) w0 = (int)sw - x0;
	if (y0 + h0 > (int)sh) h0 = (int)sh - y0;
	if (w0 <= 0 || h0 <= 0) {
		obs_source_skip_video_filter(d->context);
		return;
	}

	gs_texrender_t *tr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	if (!tr) {
		obs_source_skip_video_filter(d->context);
		return;
	}
	gs_texrender_begin(tr, sw, sh);
	obs_source_video_render(target);
	gs_texrender_end(tr);

	gs_texture_t *tex = gs_texrender_get_texture(tr);
	if (!tex) {
		gs_texrender_destroy(tr);
		obs_source_skip_video_filter(d->context);
		return;
	}

	gs_effect_t *e = obs_get_base_effect(OBS_EFFECT_DEFAULT);
	gs_eparam_t *pimg = gs_effect_get_param_by_name(e, "image");
	if (pimg)
		gs_effect_set_texture(pimg, tex);

	gs_matrix_push();
	gs_matrix_translate3f((float)x0, (float)y0, 0.0f);
	while (gs_effect_loop(e, "Draw"))
		gs_draw_sprite_subregion(tex, 0, (uint32_t)x0, (uint32_t)y0,
					 (uint32_t)w0, (uint32_t)h0);
	gs_matrix_pop();

	gs_texrender_destroy(tr);

	d->last_x = x0;
	d->last_y = y0;
	d->last_w = w0;
	d->last_h = h0;

	static int cnt = 0;
	if (++cnt % 60 == 0)
		blog(LOG_INFO, "[mask-alpha] rect=%d,%d %dx%d (src %ux%u)",
		     x0, y0, w0, h0, sw, sh);
}

static obs_properties_t *ma_properties(void *data)
{
	(void)data;
	obs_properties_t *props = obs_properties_create();
	obs_properties_add_text(props, "note",
				"框由上游 obs-detect 的 dbg_box_* 提供，"
				"本滤镜只负责把框内画出去、框外置透明",
				OBS_TEXT_INFO);
	return props;
}

struct obs_source_info mask_alpha_info = {
	.id = "mask_alpha_filter",
	.type = OBS_SOURCE_TYPE_FILTER,
	.output_flags = OBS_SOURCE_VIDEO,
	.get_name = ma_get_name,
	.create = ma_create,
	.destroy = ma_destroy,
	.update = ma_update,
	.video_render = ma_render,
	.get_properties = ma_properties,
};

/* ---- OBS 模块公共符号 ---- */
void obs_module_set_pointer(obs_module_t *module) { g_module = module; }
int obs_module_ver(void) { return LIBOBS_API_VER; }
const char *obs_module_name(void) { return "mask-alpha"; }
const char *obs_module_description(void) { return "BBox alpha mask filter"; }
const char *obs_module_author(void) { return "liuzhou"; }
void obs_module_set_locale(const char *locale) { UNUSED_PARAMETER(locale); }
void obs_module_free_locale(void) { }
const char *obs_module_text(const char *lookup) { return lookup; }

bool obs_module_load(void)
{
	obs_register_source(&mask_alpha_info);
	blog(LOG_INFO, "[mask-alpha] plugin loaded v1.1 (api=%d)", LIBOBS_API_VER);
	return true;
}

void obs_module_unload(void)
{
	blog(LOG_INFO, "[mask-alpha] unloaded");
}
