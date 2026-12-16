#include <obs-module.h>//引入OBS Module(OBS模块API)
#include "freeze-filter.h"//引入Freeze Filter(冻结滤镜)头文件
#include "version.h"//引入Version(版本)头文件
#include <util/platform.h>//引入Platform(平台工具)
#include <obs-frontend-api.h>//引入OBS前端API

/*
 * 改造说明（2026-12-11）
 * ---------------------------------------------------------------
 * 原实现的两个致命问题：
 *   P0-A freeze_video_render() 在 processed_frame 时 draw_frame() 后直接 return，
 *        上游滤镜（抠像/检测）的 video_render 再没被调用过 → 整条链停摆。
 *   P0-B 只有一块 texrender，既当"实时帧"又当"冻结帧"；即便读到 freeze_mode=1，
 *        processed_frame 分支之后又把这块 render 重置并重画，缓存的帧被新帧覆盖 → 根本没冻。
 *
 * 改造成三层结构：
 *   1) render   —— live texrender：每一帧【无条件】渲染上游（冻结与否都渲染），
 *                  所以抠像、检测、任何上游滤镜在冻结期间照常跑。
 *   2) snapshot —— 冻结的那一瞬间把 live 烤成一张独立快照纹理，与 live 完全分离。
 *   3) 输出选择器 —— 按 freeze_mode 决定输出怎么拼：
 *        mode 0（整帧冻结）：RGB + alpha 全取快照 → 画面完全静止
 *        mode 1（只锁 alpha）：alpha 取快照、RGB 取 live → 形状/位置/大小冻结，
 *                              瓶子里的水、反光、编码噪声这些 RGB 内容照常流动
 *   解冻时不是硬切，用 unfreeze_fade 帧把 alpha 从快照线性拉回 live（默认 4 帧）。
 *
 * 这样既满足"冻结期间上游继续跑"，又满足"只锁瓶身不锁水"，且解冻不闪。
 *
 * 说明：在 upstream freeze-filter 基础上由本人改造（暂停/冻结逻辑、构建脚本与 aarch64 适配）。
 * 作者 / Author：沈诗淳（xxjsynjd） <https://github.com/xxjsynjd>
 * 主页 / 跨平台 ID：信息技术疑难解答 · 项目：CamStream / LanCast / OBS-Studio-For-Termux
 */

struct freeze_info {
	obs_source_t *source;//定义OBS Source(OBS源)

	gs_texrender_t *render;//live 实时渲染器（每帧无条件渲染上游）
	gs_texrender_t *snapshot;//冻结快照渲染器（独立于 live，冻结瞬间烤一份）
	bool snapshot_valid;//快照是否有效

	uint32_t cx;//定义Canvas Width(画布宽度)
	uint32_t cy;//定义Canvas Height(画布高度)
	bool target_valid;//定义Target Valid(目标有效)
	bool processed_frame;//保留字段（兼容旧语义，实际由 snapshot_valid 判断）

	bool log_enable;//定义Log Enable(启用日志)状态
	obs_hotkey_pair_id hotkey;//定义Hotkey Pair(热键对)
	obs_hotkey_id screenshot_hotkey;//定义Screenshot Hotkey(截图热键)

	float duration;//冻结已持续时长（秒）
	uint32_t duration_max;//最大持续时间（ms，0=无限）
	uint32_t refresh_interval;//刷新间隔（ms，0=不刷新；非0=到点重拍快照）
	float last_refresh;//上次刷新时间点

	uint32_t activate_action;
	uint32_t deactivate_action;
	uint32_t show_action;
	uint32_t hide_action;

	uint32_t delayed_action;
	uint64_t action_delay;
	uint64_t start_delay;
	uint64_t end_delay;
	float delay_duration;

	bool mask;//Mask(遮罩)开关
	gs_effect_t *effect;//着色器效果（支持 live+snapshot 双纹理混合）
	float mask_left;
	float mask_right;
	float mask_top;
	float mask_bottom;

	int freeze_mode;//0=整帧冻结  1=只锁 alpha（RGB 实时）
	uint32_t unfreeze_fade;//解冻淡入帧数（默认 4 帧）

	gs_texture_t *cached_frame;//保留字段（历史遗留）
	bool cached_status;//保留字段（历史遗留）

	float fade_frames_left;//解冻淡入剩余帧
	bool was_frozen;//上一帧是否处于冻结，用于捕捉解冻边沿
	bool soft_unfreeze;//软解冻：淡入期间滤镜仍保持 enabled，淡完才真禁用

	uint64_t live_frames;//冻结期间上游仍在渲染的帧计数（写进日志，供夜间验收取证）
	float log_timer;//日志节流计时
};

static const char *freeze_get_name(void *type_data)
{
	UNUSED_PARAMETER(type_data);
	return obs_module_text("Freeze");
}

static void free_textures(struct freeze_info *f, bool destroy_effect)
{
	obs_enter_graphics();
	if (destroy_effect) {
		if (f->effect) {
			gs_effect_destroy(f->effect);
			f->effect = NULL;
		}
	}
	if (f->render) {
		gs_texrender_destroy(f->render);
		f->render = NULL;
	}
	if (f->snapshot) {
		gs_texrender_destroy(f->snapshot);
		f->snapshot = NULL;
	}
	obs_leave_graphics();
	f->snapshot_valid = false;
}

static inline bool check_size(struct freeze_info *f)
{
	obs_source_t *target = obs_filter_get_target(f->source);

	f->target_valid = !!target;
	if (!f->target_valid)
		return true;

	const uint32_t cx = obs_source_get_base_width(target);
	const uint32_t cy = obs_source_get_base_height(target);

	f->target_valid = !!cx && !!cy;
	if (!f->target_valid)
		return true;

	if (cx != f->cx || cy != f->cy) {
		f->cx = cx;
		f->cy = cy;
		free_textures(f, false);//尺寸变了，live 与快照全部重建
		return true;
	}
	return false;
}

static void freeze_update(void *data, obs_data_t *settings)
{
	struct freeze_info *freeze = data;
	freeze->duration_max = (uint32_t)obs_data_get_int(settings, "duration");
	freeze->refresh_interval = (uint32_t)obs_data_get_int(settings, "refresh_interval");
	freeze->activate_action = (uint32_t)obs_data_get_int(settings, "activate_action");
	freeze->deactivate_action = (uint32_t)obs_data_get_int(settings, "deactivate_action");
	freeze->show_action = (uint32_t)obs_data_get_int(settings, "show_action");
	freeze->hide_action = (uint32_t)obs_data_get_int(settings, "hide_action");
	freeze->start_delay = obs_data_get_int(settings, "start_delay");
	freeze->end_delay = obs_data_get_int(settings, "end_delay");
	freeze->log_enable = obs_data_get_bool(settings, "log_enable");
	freeze->mask = obs_data_get_bool(settings, "mask");
	freeze->mask_left = (float)obs_data_get_double(settings, "mask_left") / 100.0f;
	freeze->mask_right = (float)obs_data_get_double(settings, "mask_right") / 100.0f;
	freeze->mask_top = (float)obs_data_get_double(settings, "mask_top") / 100.0f;
	freeze->mask_bottom = (float)obs_data_get_double(settings, "mask_bottom") / 100.0f;

	/* P0-A 的根因就在这三行缺失：属性面板里有 freeze_mode，但 update 从来不读它，
	   于是 freeze->freeze_mode 永远是 bzalloc 出来的 0，永远走"整链停摆"那条路。 */
	freeze->freeze_mode = (int)obs_data_get_int(settings, "freeze_mode");
	freeze->unfreeze_fade = (uint32_t)obs_data_get_int(settings, "unfreeze_fade");

	if (freeze->log_enable) {
		blog(LOG_INFO, "[Freeze Filter] mode=%d fade=%u mask=%s",
		     freeze->freeze_mode, freeze->unfreeze_fade, freeze->mask ? "on" : "off");
	}
}

static void *freeze_create(obs_data_t *settings, obs_source_t *source)
{
	struct freeze_info *freeze = bzalloc(sizeof(struct freeze_info));
	freeze->source = source;
	freeze->hotkey = OBS_INVALID_HOTKEY_PAIR_ID;
	freeze->screenshot_hotkey = OBS_INVALID_HOTKEY_ID;

	obs_enter_graphics();
	char *effect_path = obs_module_file("effects/freeze_part.effect");
	char *abs_path = os_get_abs_path_ptr(effect_path);
	if (abs_path) {
		freeze->effect = gs_effect_create_from_file(abs_path, NULL);
		bfree(abs_path);
	}
	if (!freeze->effect)
		freeze->effect = gs_effect_create_from_file(effect_path, NULL);
	bfree(effect_path);
	obs_leave_graphics();

	if (!freeze->effect)
		blog(LOG_WARNING, "[Freeze Filter] 着色器 effects/freeze_part.effect 加载失败，"
				  "将退化为直通模式（无法混合快照）");

	freeze_update(freeze, settings);
	return freeze;
}

static void freeze_destroy(void *data)
{
	struct freeze_info *freeze = data;
	if (freeze->hotkey != OBS_INVALID_HOTKEY_PAIR_ID) {
		obs_hotkey_pair_unregister(freeze->hotkey);
	}
	if (freeze->screenshot_hotkey != OBS_INVALID_HOTKEY_ID) {
		obs_hotkey_unregister(freeze->screenshot_hotkey);
	}
	free_textures(freeze, true);
	bfree(freeze);
}

/* 把当前 live 帧原样"烤"进 snapshot 纹理（不透明覆盖，不做混合） */
static void bake_snapshot(struct freeze_info *f, gs_texture_t *live)
{
	if (!live) {
		f->snapshot_valid = false;
		return;
	}
	if (!f->snapshot)
		f->snapshot = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	else
		gs_texrender_reset(f->snapshot);

	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
	if (gs_texrender_begin(f->snapshot, f->cx, f->cy)) {
		struct vec4 clear_color;
		vec4_zero(&clear_color);
		gs_clear(GS_CLEAR_COLOR, &clear_color, 0.0f, 0);
		gs_ortho(0.0f, (float)f->cx, 0.0f, (float)f->cy, -100.0f, 100.0f);

		gs_effect_t *e = obs_get_base_effect(OBS_EFFECT_DEFAULT);
		gs_eparam_t *image = gs_effect_get_param_by_name(e, "image");
		gs_effect_set_texture(image, live);
		while (gs_effect_loop(e, "Draw"))
			gs_draw_sprite(live, 0, f->cx, f->cy);

		gs_texrender_end(f->snapshot);
		f->snapshot_valid = true;
	} else {
		f->snapshot_valid = false;
	}
	gs_blend_state_pop();

	if (f->log_enable && f->snapshot_valid)
		blog(LOG_INFO, "[Freeze Filter] 快照已烤入 %ux%u", f->cx, f->cy);
}

/* 无条件把上游渲染进 live texrender —— 冻结期间也必须每帧执行 */
static void render_live(struct freeze_info *f, obs_source_t *target, obs_source_t *parent)
{
	if (!f->render)
		f->render = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	else
		gs_texrender_reset(f->render);

	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
	if (gs_texrender_begin(f->render, f->cx, f->cy)) {
		uint32_t parent_flags = obs_source_get_output_flags(target);
		bool custom_draw = (parent_flags & OBS_SOURCE_CUSTOM_DRAW) != 0;
		bool async = (parent_flags & OBS_SOURCE_ASYNC) != 0;
		struct vec4 clear_color;
		vec4_zero(&clear_color);
		gs_clear(GS_CLEAR_COLOR, &clear_color, 0.0f, 0);
		gs_ortho(0.0f, (float)f->cx, 0.0f, (float)f->cy, -100.0f, 100.0f);

		if (target == parent && !custom_draw && !async)
			obs_source_default_render(target);
		else
			obs_source_video_render(target);

		gs_texrender_end(f->render);
	}
	gs_blend_state_pop();

	f->live_frames++;
}

/*
 * 输出合成：
 *   live  —— 上游实时帧（RGB 与 alpha 都可能每帧在变）
 *   snap  —— 冻结快照
 *   mix_a —— alpha 里 live 的权重：0=全用快照alpha（冻结），1=全用live alpha（解冻完成）
 *   mix_c —— RGB 里 live 的权重：0=全用快照（整帧冻结），1=全用live（只锁alpha）
 */
static void draw_output(struct freeze_info *f, gs_texture_t *live, gs_texture_t *snap, float mix_a, float mix_c)
{
	gs_effect_t *effect = f->effect;
	bool custom = effect && gs_effect_get_param_by_name(effect, "frozen");

	if (!custom)
		effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);

	if (!live)
		return;

	gs_eparam_t *p = gs_effect_get_param_by_name(effect, "image");
	if (p)
		gs_effect_set_texture(p, live);

	if (custom) {
		p = gs_effect_get_param_by_name(effect, "frozen");
		gs_effect_set_texture(p, snap ? snap : live);
		p = gs_effect_get_param_by_name(effect, "mixAlpha");
		if (p)
			gs_effect_set_float(p, mix_a);
		p = gs_effect_get_param_by_name(effect, "mixRGB");
		if (p)
			gs_effect_set_float(p, mix_c);

		/* 遮罩：关闭时四个参数全 0（shader 里 0 表示不裁） */
		p = gs_effect_get_param_by_name(effect, "maskLeft");
		if (p)
			gs_effect_set_float(p, f->mask ? f->mask_left : 0.0f);
		p = gs_effect_get_param_by_name(effect, "maskRight");
		if (p)
			gs_effect_set_float(p, f->mask ? f->mask_right : 0.0f);
		p = gs_effect_get_param_by_name(effect, "maskTop");
		if (p)
			gs_effect_set_float(p, f->mask ? f->mask_top : 0.0f);
		p = gs_effect_get_param_by_name(effect, "maskBottom");
		if (p)
			gs_effect_set_float(p, f->mask ? f->mask_bottom : 0.0f);
	}

	gs_blend_state_push();
	gs_blend_function(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA);
	while (gs_effect_loop(effect, "Draw"))
		gs_draw_sprite(live, 0, f->cx, f->cy);
	gs_blend_state_pop();
}

static void freeze_video_render(void *data, gs_effect_t *effect)
{
	UNUSED_PARAMETER(effect);
	struct freeze_info *freeze = data;
	obs_source_t *target = obs_filter_get_target(freeze->source);
	obs_source_t *parent = obs_filter_get_parent(freeze->source);

	if (!freeze->target_valid || !target || !parent || !freeze->cx || !freeze->cy) {
		obs_source_skip_video_filter(freeze->source);
		return;
	}

	bool enabled = obs_source_enabled(freeze->source);
	bool frozen = enabled && !freeze->soft_unfreeze;

	/* 第一步：无论冻不冻，先把上游渲染进 live。
	   这一句是 P0-A 的解法——原来 return 之前根本没渲染上游。 */
	render_live(freeze, target, parent);

	gs_texture_t *live = gs_texrender_get_texture(freeze->render);

	/* 第二步：冻结态 */
	if (frozen) {
		if (!freeze->was_frozen) {
			freeze->was_frozen = true;
			freeze->fade_frames_left = 0.0f;
			freeze->snapshot_valid = false;//新一次冻结，快照重拍
			if (freeze->log_enable)
				blog(LOG_INFO, "[Freeze Filter] 开始冻结 mode=%d", freeze->freeze_mode);
		}

		if (!freeze->snapshot_valid)
			bake_snapshot(freeze, live);

		gs_texture_t *snap = freeze->snapshot_valid ? gs_texrender_get_texture(freeze->snapshot) : NULL;

		if (freeze->freeze_mode == 0)
			draw_output(freeze, live, snap, 0.0f, 0.0f);//整帧冻结
		else
			draw_output(freeze, live, snap, 0.0f, 1.0f);//只锁 alpha，RGB 走实时

		return;//上游已经渲染过了，这里 return 安全
	}

	/* 第三步：软解冻淡入（滤镜此时仍 enabled，所以 render 还会被调用） */
	if (freeze->soft_unfreeze) {
		gs_texture_t *snap = freeze->snapshot_valid ? gs_texrender_get_texture(freeze->snapshot) : NULL;
		if (snap && freeze->fade_frames_left > 0.0f) {
			float w = 1.0f - (freeze->fade_frames_left / (float)(freeze->unfreeze_fade + 1));
			if (w < 0.0f)
				w = 0.0f;
			/* mode0 时 RGB 与 alpha 一起拉回；mode1 时 RGB 一直是 live，只拉 alpha */
			draw_output(freeze, live, snap, w, freeze->freeze_mode == 0 ? w : 1.0f);
			freeze->fade_frames_left -= 1.0f;
		} else {
			draw_output(freeze, live, live, 1.0f, 1.0f);
		}
		return;
	}

	/* 第四步：完全解冻后的常态输出 */
	freeze->was_frozen = false;
	if (freeze->snapshot_valid) {
		freeze->snapshot_valid = false;
		freeze->live_frames = 0;
	}
	draw_output(freeze, live, live, 1.0f, 1.0f);
}

static void prop_list_add_actions(obs_property_t *p)
{
	obs_property_list_add_int(p, obs_module_text("None"), FREEZE_ACTION_NONE);
	obs_property_list_add_int(p, obs_module_text("FreezeEnable"), FREEZE_ACTION_ENABLE);
	obs_property_list_add_int(p, obs_module_text("FreezeDisable"), FREEZE_ACTION_DISABLE);
}

static obs_properties_t *freeze_properties(void *data)
{
	UNUSED_PARAMETER(data);
	obs_properties_t *ppts = obs_properties_create();

	obs_property_t *p = obs_properties_add_int(ppts, "duration", obs_module_text("Duration"), 0, 100000, 1000);
	obs_property_int_set_suffix(p, "ms");

	p = obs_properties_add_int(ppts, "refresh_interval", obs_module_text("RefreshInterval"), 0, 100000, 1000);
	obs_property_int_set_suffix(p, "ms");

	p = obs_properties_add_list(ppts, "freeze_mode", "冻结模式", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(p, "只锁 alpha（瓶身不动、水照常动）", 1);
	obs_property_list_add_int(p, "整帧冻结（画面完全静止）", 0);

	p = obs_properties_add_int(ppts, "unfreeze_fade", "解冻淡入帧数", 0, 30, 1);
	obs_property_int_set_suffix(p, " 帧");

	p = obs_properties_add_int(ppts, "start_delay", obs_module_text("StartDelay"), 0, 100000, 1000);
	obs_property_int_set_suffix(p, "ms");

	p = obs_properties_add_int(ppts, "end_delay", obs_module_text("EndDelay"), 0, 100000, 1000);
	obs_property_int_set_suffix(p, "ms");

	obs_properties_add_bool(ppts, "log_enable", obs_module_text("LogEnable"));

	obs_properties_t *group = obs_properties_create();
	p = obs_properties_add_float_slider(group, "mask_left", obs_module_text("MaskLeft"), 0.0, 100.0, .01);
	obs_property_float_set_suffix(p, "%");
	p = obs_properties_add_float_slider(group, "mask_right", obs_module_text("MaskRight"), 0.0, 100.0, .01);
	obs_property_float_set_suffix(p, "%");
	p = obs_properties_add_float_slider(group, "mask_top", obs_module_text("MaskTop"), 0.0, 100.0, .01);
	obs_property_float_set_suffix(p, "%");
	p = obs_properties_add_float_slider(group, "mask_bottom", obs_module_text("MaskBottom"), 0.0, 100.0, .01);
	obs_property_float_set_suffix(p, "%");

	obs_properties_add_group(ppts, "mask", obs_module_text("Mask"), OBS_GROUP_CHECKABLE, group);

	group = obs_properties_create();

	p = obs_properties_add_list(group, "activate_action", obs_module_text("ActivateAction"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_INT);
	prop_list_add_actions(p);
	p = obs_properties_add_list(group, "deactivate_action", obs_module_text("DeactivateAction"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_INT);
	prop_list_add_actions(p);
	p = obs_properties_add_list(group, "show_action", obs_module_text("ShowAction"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	prop_list_add_actions(p);
	p = obs_properties_add_list(group, "hide_action", obs_module_text("HideAction"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	prop_list_add_actions(p);

	obs_properties_add_group(ppts, "action", obs_module_text("Action"), OBS_GROUP_NORMAL, group);

	obs_properties_add_text(
		ppts, "plugin_info",
		"<a href=\"https://obsproject.com/forum/resources/freeze-filter.950/\">Freeze Filter</a> (" PROJECT_VERSION
		") by <a href=\"https://www.exeldro.com\">Exeldro</a><br/>"
		"本机改造版：三层缓冲 + 只锁 alpha + 解冻淡入（曲线救国版，2026-12-11）",
		OBS_TEXT_INFO);

	return ppts;
}

void freeze_defaults(obs_data_t *settings)
{
	/* 默认走"只锁 alpha"：瓶身/位置/大小不动，瓶里的水继续流 */
	obs_data_set_default_int(settings, "freeze_mode", 1);
	obs_data_set_default_int(settings, "unfreeze_fade", 4);
	obs_data_set_default_int(settings, "duration", 0);
	obs_data_set_default_int(settings, "refresh_interval", 0);
	obs_data_set_default_bool(settings, "mask", false);
	obs_data_set_default_bool(settings, "log_enable", true);
}

static void start_soft_unfreeze(struct freeze_info *freeze)
{
	if (!obs_source_enabled(freeze->source))
		return;
	if (freeze->unfreeze_fade == 0) {
		obs_source_set_enabled(freeze->source, false);
		return;
	}
	if (freeze->soft_unfreeze)
		return;
	freeze->soft_unfreeze = true;
	freeze->fade_frames_left = (float)freeze->unfreeze_fade;
	if (freeze->log_enable)
		blog(LOG_INFO, "[Freeze Filter] 解冻，淡入 %u 帧（滤镜保持启用直到淡完）", freeze->unfreeze_fade);
}

void freeze_do_action(struct freeze_info *freeze, uint32_t action)
{
	if (action == FREEZE_ACTION_ENABLE && !obs_source_enabled(freeze->source)) {
		freeze->soft_unfreeze = false;
		freeze->fade_frames_left = 0.0f;
		obs_source_set_enabled(freeze->source, true);
	} else if (action == FREEZE_ACTION_DISABLE && obs_source_enabled(freeze->source)) {
		start_soft_unfreeze(freeze);
	}
}

void freeze_do_or_delay_action(struct freeze_info *freeze, uint32_t action)
{
	if (action == FREEZE_ACTION_NONE)
		return;
	if ((freeze->start_delay && action == FREEZE_ACTION_ENABLE) ||
	    (freeze->end_delay && action == FREEZE_ACTION_DISABLE)) {
		if (freeze->log_enable) {
			obs_source_t *parent = obs_filter_get_parent(freeze->source);
			if (parent) {
				blog(LOG_INFO, "[Freeze Filter] %s Delayed '%s' '%s'",
				     action == FREEZE_ACTION_ENABLE ? "Enable" : "Disable", obs_source_get_name(parent),
				     obs_source_get_name(freeze->source));
			} else {
				blog(LOG_INFO, "[Freeze Filter] %s Delayed '%s'",
				     action == FREEZE_ACTION_ENABLE ? "Enable" : "Disable", obs_source_get_name(freeze->source));
			}
		}
		freeze->delay_duration = 0.0f;
		freeze->delayed_action = action;
	} else {
		freeze_do_action(freeze, action);
	}
}

bool freeze_enable_hotkey(void *data, obs_hotkey_pair_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(hotkey);
	struct freeze_info *freeze = data;
	if (!pressed)
		return false;
	if (obs_source_enabled(freeze->source))
		return false;
	freeze_do_or_delay_action(freeze, FREEZE_ACTION_ENABLE);
	return true;
}

bool freeze_disable_hotkey(void *data, obs_hotkey_pair_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(hotkey);
	struct freeze_info *freeze = data;
	if (!pressed)
		return false;
	if (!obs_source_enabled(freeze->source))
		return false;
	freeze_do_or_delay_action(freeze, FREEZE_ACTION_DISABLE);
	return true;
}

void freeze_screenshot_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(hotkey);
	struct freeze_info *freeze = data;
	if (!pressed)
		return;
	obs_frontend_take_source_screenshot(freeze->source);
}

static void freeze_tick(void *data, float t)
{
	struct freeze_info *f = data;

	if (f->soft_unfreeze) {
		if (f->fade_frames_left <= 0.0f) {
			if (f->log_enable)
				blog(LOG_INFO, "[Freeze Filter] 淡入完成，冻结期间上游渲染 %llu 帧",
				     (unsigned long long)f->live_frames);
			f->soft_unfreeze = false;
			f->snapshot_valid = false;
			f->live_frames = 0;
			obs_source_set_enabled(f->source, false);
		}
	}

	if (f->delayed_action != FREEZE_ACTION_NONE) {
		f->delay_duration += t;
		if (f->delay_duration * 1000.0 >=
		    (f->delayed_action == FREEZE_ACTION_ENABLE ? f->start_delay : f->end_delay)) {
			freeze_do_action(f, f->delayed_action);
			f->delayed_action = FREEZE_ACTION_NONE;
		}
	}

	if (obs_source_enabled(f->source)) {
		if (f->log_enable && f->duration == 0.0f) {
			obs_source_t *parent = obs_filter_get_parent(f->source);
			if (parent) {
				blog(LOG_INFO, "[Freeze Filter] Enabled '%s' '%s'",
				     obs_source_get_name(parent), obs_source_get_name(f->source));
			} else {
				blog(LOG_INFO, "[Freeze Filter] Enabled '%s'", obs_source_get_name(f->source));
			}
		}
		f->duration += t;

		if (f->duration_max && f->duration * 1000.0 > f->duration_max) {
			start_soft_unfreeze(f);
		} else if (f->refresh_interval && f->duration > f->last_refresh &&
			   (f->duration - f->last_refresh) * 1000.0 >= f->refresh_interval) {
			/* 刷新 = 重拍快照（整帧替换），不是"放一帧新画面"——那样必然闪。
			   默认 0 关闭。 */
			f->snapshot_valid = false;
			f->last_refresh = f->duration;
			if (f->log_enable)
				blog(LOG_INFO, "[Freeze Filter] 到刷新间隔，重拍快照");
		}

		/* 冻结期间每 5 秒打一次上游帧计数，用来证明"上游没停" */
		if (f->log_enable) {
			f->log_timer += t;
			if (f->log_timer >= 5.0f) {
				f->log_timer = 0.0f;
				blog(LOG_INFO, "[Freeze Filter] 冻结中：上游已渲染 %llu 帧，快照有效=%s，fade=%d",
				     (unsigned long long)f->live_frames, f->snapshot_valid ? "yes" : "no",
				     (int)f->fade_frames_left);
			}
		}
	} else {
		if (f->log_enable && f->duration != 0.0f) {
			obs_source_t *parent = obs_filter_get_parent(f->source);
			if (parent) {
				blog(LOG_INFO, "[Freeze Filter] Disabled '%s' '%s' ", obs_source_get_name(parent),
				     obs_source_get_name(f->source));
			} else {
				blog(LOG_INFO, "[Freeze Filter] Disabled '%s'", obs_source_get_name(f->source));
			}
		}
		f->duration = 0.0f;
		f->last_refresh = 0.0f;
		f->log_timer = 0.0f;
		if (f->fade_frames_left <= 0.0f)
			f->snapshot_valid = false;
	}

	if (f->hotkey == OBS_INVALID_HOTKEY_PAIR_ID) {
		obs_source_t *parent = obs_filter_get_parent(f->source);
		if (parent) {
			f->hotkey = obs_hotkey_pair_register_source(parent, "Freeze.Enable", obs_module_text("FreezeEnable"),
								    "Freeze.Disable", obs_module_text("FreezeDisable"),
								    freeze_enable_hotkey, freeze_disable_hotkey, f, f);
		}
	}
	if (f->screenshot_hotkey == OBS_INVALID_HOTKEY_ID) {
		obs_source_t *parent = obs_filter_get_parent(f->source);
		if (parent) {
			f->screenshot_hotkey = obs_hotkey_register_source(parent, "Freeze.Screenshot",
									  obs_module_text("Screenshot"), freeze_screenshot_hotkey, f);
		}
	}

	if (check_size(f))
		f->snapshot_valid = false;//尺寸变了，快照作废
}

void freeze_activate(void *data)
{
	struct freeze_info *freeze = data;
	freeze_do_or_delay_action(freeze, freeze->activate_action);
}

void freeze_deactivate(void *data)
{
	struct freeze_info *freeze = data;
	freeze_do_or_delay_action(freeze, freeze->deactivate_action);
}

void freeze_show(void *data)
{
	struct freeze_info *freeze = data;
	freeze_do_or_delay_action(freeze, freeze->show_action);
}

void freeze_hide(void *data)
{
	struct freeze_info *freeze = data;
	freeze_do_or_delay_action(freeze, freeze->hide_action);
}

struct obs_source_info freeze_filter = {
	.id = "freeze_filter",
	.type = OBS_SOURCE_TYPE_FILTER,
	.output_flags = OBS_OUTPUT_VIDEO | OBS_SOURCE_SRGB,
	.get_name = freeze_get_name,
	.create = freeze_create,
	.destroy = freeze_destroy,
	.load = freeze_update,
	.update = freeze_update,
	.video_render = freeze_video_render,
	.get_properties = freeze_properties,
	.get_defaults = freeze_defaults,
	.video_tick = freeze_tick,
	.activate = freeze_activate,
	.deactivate = freeze_deactivate,
	.show = freeze_show,
	.hide = freeze_hide,
};

OBS_DECLARE_MODULE()
OBS_MODULE_AUTHOR("Exeldro");
OBS_MODULE_USE_DEFAULT_LOCALE("freeze-filter", "en-US")
MODULE_EXPORT const char *obs_module_description(void)
{
	return obs_module_text("Description");
}

MODULE_EXPORT const char *obs_module_name(void)
{
	return obs_module_text("FreezeFilter");
}

bool obs_module_load(void)
{
	blog(LOG_INFO, "[Freeze Filter] loaded version %s (alpha-lock build)", PROJECT_VERSION);
	obs_register_source(&freeze_filter);
	return true;
}
