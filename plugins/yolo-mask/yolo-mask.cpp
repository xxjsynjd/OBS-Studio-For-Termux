// yolo-mask.cpp — OBS 同步滤镜：YOLOv8-seg 实例分割 -> 像素级 alpha
// 用途：替换 mask-alpha 的矩形裁剪，输出贴物体轮廓的 alpha（COCO class 39 = bottle）
// 依赖：libobs 33.x + onnxruntime 1.32 (Termux aarch64)

extern "C" {
#include <obs-module.h>
#include <graphics/graphics.h>
#include <util/platform.h>
}

#include <onnxruntime_cxx_api.h>

#include <vector>
#include <string>
#include <cmath>
#include <cstring>
#include <mutex>

#define NET_W 640
#define NET_H 640
#define MASK_W 160
#define MASK_H 160
#define NUM_CLS 80
#define NUM_COEF 32
#define ROW_LEN (4 + NUM_CLS + NUM_COEF)

struct ym_data {
	obs_source_t *source;

	std::string model_path;
	int class_id;
	float conf_th;
	int refresh_every;

	Ort::Env *env;
	Ort::Session *sess;
	Ort::MemoryInfo *mem;
	bool ort_ready;

	std::vector<std::string> in_names_s, out_names_s;
	std::vector<const char *> in_names_p, out_names_p;

	gs_texrender_t *tr;
	gs_stagesurface_t *stage;

	std::vector<float> mask; /* 源尺寸软 alpha, 0..1
 *
 * 说明：本人自研的 YOLO 掩膜抠像滤镜（检测框约束 + 掩膜羽化）。
 * 作者 / Author：沈诗淳（xxjsynjd） <https://github.com/xxjsynjd>
 * 主页 / 跨平台 ID：信息技术疑难解答 · 项目：CamStream / LanCast / OBS-Studio-For-Termux
 */
	std::vector<float> mask_prev;
	uint32_t sw, sh;
	uint64_t frame;
	bool mask_valid;

	uint32_t last_px;
	std::mutex lock;
};

static std::string obs_plugin_file(const char *rel)
{
	char *p = obs_module_file(rel);
	if (!p)
		return std::string();
	std::string s(p);
	bfree(p);
	return s;
}

static const char *ym_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return "YOLO Object Mask (alpha)";
}

/* ---------- 推理 ---------- */
static float sigmoidf(float x)
{
	return 1.0f / (1.0f + expf(-x));
}

static void ym_infer(ym_data *d, const uint8_t *src, uint32_t linesize)
{
	if (!d->ort_ready || !d->sess)
		return;

	std::vector<float> in((size_t)3 * NET_W * NET_H);
	const uint32_t plane = NET_W * NET_H;

	for (uint32_t y = 0; y < NET_H; y++) {
		uint32_t sy = (uint32_t)((uint64_t)y * d->sh / NET_H);
		const uint8_t *row = src + (size_t)sy * linesize;
		for (uint32_t x = 0; x < NET_W; x++) {
			uint32_t sx = (uint32_t)((uint64_t)x * d->sw / NET_W);
			const uint8_t *px = row + (size_t)sx * 4;
			in[y * NET_W + x] = px[2] / 255.0f;            /* R */
			in[plane + y * NET_W + x] = px[1] / 255.0f;    /* G */
			in[2 * plane + y * NET_W + x] = px[0] / 255.0f; /* B */
		}
	}

	std::vector<int64_t> ishape = {1, 3, NET_H, NET_W};
	Ort::Value it = Ort::Value::CreateTensor<float>(
		*d->mem, in.data(), in.size(), ishape.data(), ishape.size());

	std::vector<Ort::Value> outs;
	try {
		outs = d->sess->Run(Ort::RunOptions{nullptr}, d->in_names_p.data(),
				    &it, 1, d->out_names_p.data(), d->out_names_p.size());
	} catch (const std::exception &e) {
		blog(LOG_ERROR, "[yolo-mask] run fail: %s", e.what());
		return;
	}
	if (outs.size() < 2)
		return;

	const float *o0 = outs[0].GetTensorData<float>();
	const float *o1 = outs[1].GetTensorData<float>();
	/* o0: [1, 116, 8400]；o1: [1, 32, 160, 160] */
	const uint32_t N = 8400;

	/* 找该类别置信度最高的输出 */
	int best = -1;
	float bestc = -1.0f;
	for (uint32_t i = 0; i < N; i++) {
		float c = o0[((size_t)(4 + d->class_id)) * N + i];
		if (c > bestc) {
			bestc = c;
			best = (int)i;
		}
	}
	if (best < 0 || bestc < d->conf_th) {
		blog(LOG_INFO, "[yolo-mask] no obj cls=%d best=%.3f", d->class_id, bestc);
		return; /* 保持上一帧 mask，避免闪烁 */
	}

	/* 该实例的 32 个 mask 系数 */
	float coef[NUM_COEF];
	for (int k = 0; k < NUM_COEF; k++)
		coef[k] = o0[((size_t)(4 + NUM_CLS + k)) * N + best];

	/* protos [32,160,160] -> 160x160 概率图 */
	const uint32_t mp = MASK_W * MASK_H;
	std::vector<float> m160(mp);
	for (uint32_t p = 0; p < mp; p++) {
		float acc = 0.f;
		for (int k = 0; k < NUM_COEF; k++)
			acc += coef[k] * o1[(size_t)k * mp + p];
		float v = sigmoidf(acc);
		/* 软边：0.45~0.55 之间线性过渡 */
		float a = (v - 0.45f) / 0.10f;
		if (a < 0.f) a = 0.f;
		if (a > 1.f) a = 1.f;
		m160[p] = a;
	}

	/* 上采样到源尺寸 */
	std::vector<float> nm((size_t)d->sw * d->sh);
	uint32_t px = 0;
	for (uint32_t y = 0; y < d->sh; y++) {
		uint32_t my = (uint32_t)((uint64_t)y * MASK_H / d->sh);
		for (uint32_t x = 0; x < d->sw; x++) {
			uint32_t mx = (uint32_t)((uint64_t)x * MASK_W / d->sw);
			float v = m160[my * MASK_W + mx];
			nm[(size_t)y * d->sw + x] = v;
			if (v > 0.5f) px++;
		}
	}

	/* 面积突变保护：新老 mask 覆盖率差 > 60% 时保留旧 mask */
	if (d->mask_valid && d->last_px > 0) {
		float oldp = (float)d->last_px / (d->sw * d->sh);
		float newp = (float)px / (d->sw * d->sh);
		if (fabsf(newp - oldp) > 0.6f) {
			blog(LOG_INFO, "[yolo-mask] jump guard %.3f->%.3f", oldp, newp);
			return;
		}
	}

	d->mask.swap(nm);
	d->mask_valid = true;
	d->last_px = px;
	blog(LOG_INFO, "[yolo-mask] obj=%d conf=%.3f px=%u", best, bestc, px);
}

/* ---------- 渲染 ---------- */
static void ym_render(void *data, gs_effect_t *effect)
{
	UNUSED_PARAMETER(effect);
	ym_data *d = (ym_data *)data;
	obs_source_t *target = obs_filter_get_target(d->source);
	if (!target) {
		obs_source_skip_video_filter(d->source);
		return;
	}
	uint32_t w = obs_source_get_base_width(target);
	uint32_t h = obs_source_get_base_height(target);
	if (!w || !h) {
		obs_source_skip_video_filter(d->source);
		return;
	}

	/* 1) 上游整帧 -> texrender */
	gs_texrender_reset(d->tr);
	if (!gs_texrender_begin(d->tr, w, h)) {
		obs_source_skip_video_filter(d->source);
		return;
	}
	gs_ortho(0.f, (float)w, 0.f, (float)h, -100.f, 100.f);
	obs_source_video_render(target);
	gs_texrender_end(d->tr);

	gs_texture_t *tex = gs_texrender_get_texture(d->tr);
	if (!tex) {
		obs_source_skip_video_filter(d->source);
		return;
	}

	/* 2) 读回 CPU */
	if (d->sw != w || d->sh != h) {
		if (d->stage)
			gs_stagesurface_destroy(d->stage);
		d->stage = gs_stagesurface_create(w, h, GS_RGBA);
		d->sw = w;
		d->sh = h;
		d->mask.assign((size_t)w * h, 1.0f);
		d->mask_valid = false;
		d->last_px = 0;
	}
	if (!d->stage) {
		obs_source_skip_video_filter(d->source);
		return;
	}
	gs_stage_texture(d->stage, tex);

	uint8_t *src = nullptr;
	uint32_t linesize = 0;
	if (!gs_stagesurface_map(d->stage, &src, &linesize)) {
		obs_source_skip_video_filter(d->source);
		return;
	}

	/* 3) 定时刷新 mask（默认逐帧；瓶子锁死时可设 10~30） */
	bool need = !d->mask_valid || (d->refresh_every <= 1) ||
		    (d->frame % (uint64_t)d->refresh_every == 0);
	if (need) {
		std::lock_guard<std::mutex> g(d->lock);
		ym_infer(d, src, linesize);
	}
	d->frame++;

	/* 4) 逐像素写 alpha */
	{
		std::lock_guard<std::mutex> g(d->lock);
		for (uint32_t y = 0; y < h; y++) {
			uint8_t *row = src + (size_t)y * linesize;
			const float *mrow = &d->mask[(size_t)y * w];
			for (uint32_t x = 0; x < w; x++) {
				float a = mrow[x];
				if (a > 1.f) a = 1.f;
				row[(size_t)x * 4 + 3] = (uint8_t)(a * 255.0f);
			}
		}
	}

	/* 5) 上传成纹理并画出去 */
	gs_texture_t *out = gs_texture_create(w, h, GS_RGBA, 1, nullptr, GS_DYNAMIC);
	uint8_t *dst = nullptr;
	uint32_t dls = 0;
	if (out && gs_texture_map(out, &dst, &dls)) {
		for (uint32_t y = 0; y < h; y++)
			memcpy(dst + (size_t)y * dls, src + (size_t)y * linesize,
			       (size_t)w * 4);
		gs_texture_unmap(out);
	}
	gs_stagesurface_unmap(d->stage);

	if (out) {
		gs_effect_t *def = obs_get_base_effect(OBS_EFFECT_DEFAULT);
		while (gs_effect_loop(def, "Draw"))
			gs_draw_sprite(out, 0, w, h);
		gs_texture_destroy(out);
	} else {
		obs_source_skip_video_filter(d->source);
	}
}

/* ---------- 生命周期 ---------- */
static void ym_update(void *data, obs_data_t *settings);

static void *ym_create(obs_data_t *settings, obs_source_t *source)
{
	ym_data *d = new ym_data();
	d->source = source;
	d->class_id = 39;
	d->conf_th = 0.25f;
	d->refresh_every = 1;
	d->sw = d->sh = 0;
	d->frame = 0;
	d->mask_valid = false;
	d->last_px = 0;
	d->env = nullptr;
	d->sess = nullptr;
	d->mem = nullptr;
	d->ort_ready = false;
	d->stage = nullptr;
	d->tr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);

	d->model_path = obs_plugin_file("models/yolov8n-seg.onnx");
	if (d->model_path.empty())
		d->model_path = "/data/data/com.termux/files/usr/share/obs/obs-plugins/yolo-mask/models/yolov8n-seg.onnx";

	ym_update(d, settings);
	return d;
}

static void ym_destroy(void *data)
{
	ym_data *d = (ym_data *)data;
	if (d->sess)
		delete d->sess;
	if (d->env)
		delete d->env;
	if (d->mem)
		delete d->mem;
	if (d->stage)
		gs_stagesurface_destroy(d->stage);
	if (d->tr)
		gs_texrender_destroy(d->tr);
	delete d;
}

static void ym_update(void *data, obs_data_t *settings)
{
	ym_data *d = (ym_data *)data;

	std::string mp = obs_data_get_string(settings, "model_path");
	if (!mp.empty())
		d->model_path = mp;
	d->class_id = (int)obs_data_get_int(settings, "class_id");
	d->conf_th = (float)obs_data_get_double(settings, "conf");
	int every = (int)obs_data_get_int(settings, "refresh_every");
	d->refresh_every = every < 1 ? 1 : every;

	std::lock_guard<std::mutex> g(d->lock);
	if (d->sess) {
		delete d->sess;
		d->sess = nullptr;
	}
	if (d->env) {
		delete d->env;
		d->env = nullptr;
	}
	if (d->mem) {
		delete d->mem;
		d->mem = nullptr;
	}
	d->ort_ready = false;
	d->mask_valid = false;

	try {
		d->env = new Ort::Env(ORT_LOGGING_LEVEL_WARNING, "yolo-mask");
		Ort::SessionOptions so;
		so.SetIntraOpNumThreads(2);
		so.SetGraphOptimizationLevel(
			GraphOptimizationLevel::ORT_ENABLE_ALL);
		d->sess = new Ort::Session(*d->env, d->model_path.c_str(), so);
		d->mem = new Ort::MemoryInfo(
			Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault));

		Ort::AllocatorWithDefaultOptions alloc;
		d->in_names_s.clear();
		d->out_names_s.clear();
		for (size_t i = 0; i < d->sess->GetInputCount(); i++)
			d->in_names_s.push_back(
				d->sess->GetInputNameAllocated(i, alloc).get());
		for (size_t i = 0; i < d->sess->GetOutputCount(); i++)
			d->out_names_s.push_back(
				d->sess->GetOutputNameAllocated(i, alloc).get());
		d->in_names_p.clear();
		d->out_names_p.clear();
		for (auto &s : d->in_names_s)
			d->in_names_p.push_back(s.c_str());
		for (auto &s : d->out_names_s)
			d->out_names_p.push_back(s.c_str());
		d->ort_ready = true;
		blog(LOG_INFO,
		     "[yolo-mask] session ok: %s in=%zu out=%zu",
		     d->model_path.c_str(), d->in_names_s.size(),
		     d->out_names_s.size());
	} catch (const std::exception &e) {
		blog(LOG_ERROR, "[yolo-mask] session fail: %s", e.what());
	}
}

static void ym_defaults(obs_data_t *settings)
{
	obs_data_set_default_string(settings, "model_path", "");
	obs_data_set_default_int(settings, "class_id", 39);
	obs_data_set_default_double(settings, "conf", 0.25);
	obs_data_set_default_int(settings, "refresh_every", 1);
}

static obs_properties_t *ym_props(void *data)
{
	UNUSED_PARAMETER(data);
	obs_properties_t *p = obs_properties_create();
	obs_properties_add_path(p, "model_path", "ONNX 模型路径",
				OBS_PATH_FILE, "*.onnx",
				"/data/data/com.termux/files/usr/share/obs/obs-plugins/yolo-mask/models");
	obs_properties_add_int(p, "class_id", "类别 ID（39=bottle）", 0, 79, 1);
	obs_properties_add_float_slider(p, "conf", "置信度阈值", 0.05, 0.95, 0.01);
	obs_properties_add_int(p, "refresh_every", "每 N 帧重推理", 1, 60, 1);
	return p;
}

static obs_source_info make_info(void)
{
	obs_source_info i = {};
	i.id = "yolo_mask_filter";
	i.type = OBS_SOURCE_TYPE_FILTER;
	i.output_flags = OBS_SOURCE_VIDEO;
	i.get_name = ym_name;
	i.create = ym_create;
	i.destroy = ym_destroy;
	i.get_defaults = ym_defaults;
	i.get_properties = ym_props;
	i.update = ym_update;
	i.video_render = ym_render;
	return i;
}

static obs_source_info g_info = make_info();

extern "C" {
OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("yolo-mask", "en-US")

bool obs_module_load(void)
{
	obs_register_source(&g_info);
	blog(LOG_INFO, "[yolo-mask] plugin loaded");
	return true;
}

void obs_module_unload(void) {}
}
