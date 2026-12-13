/* pyviz — 「媒体源(高级)」：把 Python 可视化工具集的模块搬进 OBS 作为可布局图层 */
#include <obs-module.h>
#include <graphics/graphics.h>
#include <util/platform.h>
#include <math.h>
#include <pthread.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#include <string.h>
#include <stdlib.h>

#define PYVIZ_ID "pyviz_source"

void pyviz_open_layout_editor(obs_source_t *src);
#define MAX_MODS 8
#define FFT_N 1024
#define BANDS 96

struct param_def {
	const char *key;
	const char *label;
	double def, min, max;
	bool is_bool;
};

struct mod_def {
	const char *id;
	const char *name;
	const char *script;
	int nparams;
	struct param_def params[12];
};

/* 参数项直接对应各脚本的命令行参数 */
static const struct mod_def MODS[MAX_MODS] = {
	{"vu", "VU_Meter", "VU_Meter.py", 6, {
		{"db_min", "最低电平 (dB)", -54, -90, 0, false},
		{"db_max", "最高电平 (dB)", 6, 0, 24, false},
		{"release", "回落速度", 0.5, 0, 3, false},
		{"release_db", "回落 dB/s", 20, 0, 80, false},
		{"window", "窗口 (ms)", 35, 5, 200, false},
		{"peak_hold", "峰值保持", 1, 0, 1, true},
	}},
	{"spec2d", "Spectrum_2d", "Spectrum_2d.py", 4, {
		{"bands", "频段数", 32, 8, 96, false},
		{"floor", "地板 (dB)", -80, -120, -20, false},
		{"gain", "增益 (dB)", 6, -20, 40, false},
		{"legend", "显示刻度", 0, 0, 1, true},
	}},
	{"spec3d", "Spectrum3DAudacious", "Spectrum3DAudacious.py", 3, {
		{"depth", "纵深", 0.6, 0, 1, false},
		{"grid", "底盘网格", 1, 0, 1, true},
		{"gradient", "渐变档", 0, 0, 4, false},
	}},
	{"osc", "Oscilloscope", "Oscilloscope.py", 3, {
		{"points", "采样点数", 512, 64, 2048, false},
		{"trail", "余晖拖尾", 0.35, 0, 1, false},
		{"peak_line", "峰谷线", 0, 0, 1, true},
	}},
	{"loud", "LoudMeter", "LoudMeter.py", 2, {
		{"target", "目标 LUFS", -14, -30, 0, false},
		{"range", "显示范围", 20, 5, 60, false},
	}},
	{"thrust", "ThrustMeter", "ThrustMeter.py", 2, {
		{"low_hz", "低频上限 (Hz)", 120, 40, 400, false},
		{"attack", "起振", 0.2, 0, 1, false},
	}},
	{"title", "TitleLineBar", "TitleLineBar.py", 2, {
		{"show_album", "显示专辑", 1, 0, 1, true},
		{"show_time", "显示时长", 1, 0, 1, true},
	}},
	{"progress", "ProgressBar", "ProgressBar.py", 2, {
		{"thick", "条厚", 0.08, 0.01, 0.5, false},
		{"show_dot", "端点圆点", 1, 0, 1, true},
	}},
};

/* ---------------- 音频与频谱 ---------------- */
const float DEF_RECT[MAX_MODS][4] = {
	{0.03f, 0.86f, 0.94f, 0.09f},
	{0.03f, 0.52f, 0.94f, 0.30f},
	{0.03f, 0.22f, 0.94f, 0.26f},
	{0.03f, 0.40f, 0.94f, 0.10f},
	{0.03f, 0.62f, 0.30f, 0.08f},
	{0.34f, 0.62f, 0.30f, 0.08f},
	{0.03f, 0.05f, 0.94f, 0.06f},
	{0.03f, 0.94f, 0.94f, 0.04f},
};

struct pyviz_data {
	obs_source_t *source;
	obs_source_t *audio_src;
	obs_source_t *media;
	bool media_show;
	int media_fit;
	bool media_started;
	char *ap_file, *ap_url;
	bool ap_loop, ap_restart, ap_on;
	char *snap_file, *snap_url;
	bool snap_loop, snap_restart, snap_on;
	gs_effect_t *solid;
	gs_texture_t *white;
	gs_eparam_t *col;

	pthread_mutex_t lock;
	float pcm[FFT_N];
	int pcm_n;
	float rms_db, peak_db;
	float vu_level, vu_peak;
	float vu_hold;              /* 峰值保持线 */
	int hold_cnt;
	float thr_smooth;           /* 低频推力平滑 */
	float bands[BANDS];
	int nb;                     /* 实际分带数（spec2d.bands） */
	uint32_t sr;                /* 实际采样率（来自音频回调） */
	double mp[MAX_MODS][12];    /* 各模块脚本参数值 */
	float wave[256];
	int wave_n;

	bool mod_on[MAX_MODS];
	int mod_rot[MAX_MODS];      /* 0=0° 1=90° 2=180° 3=270°（顺时针） */
	float crop[MAX_MODS][4];    /* 裁剪比例：左/上/右/下，0~0.9 */
	bool clip_on;               /* 当前模块是否裁剪 */
	float clip[4];              /* 可见区 x,y,w,h（屏幕坐标） */
	float smooth;
	float rect[MAX_MODS][4]; /* x,y,w,h 归一化 */

	uint32_t width, height;
};

static void fft(float *re, float *im, int n)
{
	for (int i = 1, j = 0; i < n; i++) {
		int bit = n >> 1;
		for (; j & bit; bit >>= 1) j ^= bit;
		j ^= bit;
		if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t;
			     t = im[i]; im[i] = im[j]; im[j] = t; }
	}
	for (int len = 2; len <= n; len <<= 1) {
		float ang = -2.0f * (float)M_PI / (float)len;
		for (int i = 0; i < n; i += len) {
			for (int k = 0; k < len / 2; k++) {
				float wr = cosf(ang * k), wi = sinf(ang * k);
				float ur = re[i + k], ui = im[i + k];
				float vr = re[i + k + len / 2] * wr - im[i + k + len / 2] * wi;
				float vi = re[i + k + len / 2] * wi + im[i + k + len / 2] * wr;
				re[i + k] = ur + vr; im[i + k] = ui + vi;
				re[i + k + len / 2] = ur - vr; im[i + k + len / 2] = ui - vi;
			}
		}
	}
}

static void analyze(struct pyviz_data *d)
{
	float re[FFT_N], im[FFT_N];
	float sum2 = 0, peak = 0;
	for (int i = 0; i < FFT_N; i++) {
		float hann = 0.5f - 0.5f * cosf(2.0f * (float)M_PI * i / (FFT_N - 1));
		float v = d->pcm[i];
		sum2 += v * v;
		float a = fabsf(v);
		if (a > peak) peak = a;
		re[i] = v * hann; im[i] = 0.0f;
	}
	float rms = sqrtf(sum2 / FFT_N);
	d->rms_db = 20.0f * log10f(rms + 1e-9f);
	d->peak_db = 20.0f * log10f(peak + 1e-9f);

	fft(re, im, FFT_N);

	/* 对数分带 20Hz - 上界（按真实采样率，避免 44.1k 素材整体偏移） */
	float sr = d->sr ? (float)d->sr : 48000.0f;
	float top = sr * 0.45f;
	if (top > 16000.0f) top = 16000.0f;
	if (top < 1000.0f) top = 1000.0f;
	int nb = d->nb > 0 ? d->nb : 32;
	if (nb > BANDS) nb = BANDS;
	float p_floor = (float)d->mp[1][1];   /* spec2d.floor，dB */
	float p_gain = (float)d->mp[1][2];    /* spec2d.gain，dB */
	for (int b = 0; b < nb; b++) {
		float f0 = 20.0f * powf(top / 20.0f, (float)b / nb);
		float f1 = 20.0f * powf(top / 20.0f, (float)(b + 1) / nb);
		int k0 = (int)(f0 / sr * FFT_N), k1 = (int)(f1 / sr * FFT_N);
		if (k0 < 1) k0 = 1;
		if (k1 <= k0) k1 = k0 + 1;
		float mx = 0;
		for (int k = k0; k < k1 && k < FFT_N / 2; k++) {
			float mag = sqrtf(re[k] * re[k] + im[k] * im[k]) / (FFT_N / 4.0f);
			if (mag > mx) mx = mag;
		}
		float db = 20.0f * log10f(mx + 1e-9f) + p_gain;
		float v = (db - p_floor) / (p_floor < -1.0f ? -p_floor : 60.0f);
		if (v < 0) v = 0;
		if (v > 1) v = 1;
		d->bands[b] = d->bands[b] * 0.7f + v * 0.3f;
	}

	pthread_mutex_unlock(&d->lock);
}

static void on_audio(void *param, obs_source_t *src, const struct audio_data *audio, bool muted)
{
	struct pyviz_data *d = (struct pyviz_data *)param;
	(void)src;
	if (!d || muted || !audio || !audio->data[0]) return;

	pthread_mutex_lock(&d->lock);
	if (!d->sr) {
		audio_t *at = obs_get_audio();
		if (at) {
			const struct audio_output_info *ai = audio_output_get_info(at);
			if (ai && ai->samples_per_sec)
				d->sr = ai->samples_per_sec;
		}
	}
	int frames = (int)audio->frames;
	int take = frames < FFT_N ? frames : FFT_N;
	float *p = (float *)audio->data[0];
	if (frames >= FFT_N) {
		memcpy(d->pcm, p + (frames - FFT_N), FFT_N * sizeof(float));
		d->pcm_n = FFT_N;
	} else {
		memmove(d->pcm, d->pcm + take, (FFT_N - take) * sizeof(float));
		memcpy(d->pcm + (FFT_N - take), p, take * sizeof(float));
		d->pcm_n += take;
		if (d->pcm_n > FFT_N) d->pcm_n = FFT_N;
	}
	/* 波形抽样 */
	int step = frames / 256;
	if (step < 1) step = 1;
	for (int i = 0; i < 256 && i * step < frames; i++)
		d->wave[i] = p[i * step];
	d->wave_n = 256;

	analyze(d); /* 内部解锁 */
}

/* ---------------- 音频源挂接 ---------------- */
static bool enum_first_audio(void *param, obs_source_t *src)
{
	obs_source_t **out = (obs_source_t **)param;
	if (!src) return true;
	if (!strcmp(obs_source_get_id(src), PYVIZ_ID)) return true;
	if (obs_source_get_output_flags(src) & OBS_SOURCE_AUDIO) {
		*out = src;
		return false; /* 命中即停 */
	}
	return true;
}

static void attach_audio(struct pyviz_data *d, obs_data_t *s)
{
	if (d->media) {
		obs_source_dec_active(d->media);
		obs_source_dec_showing(d->media);
		obs_source_remove_audio_capture_callback(d->media, on_audio, d);
		obs_source_release(d->media);
		d->media = NULL;
	}
	if (d->audio_src) {
		obs_source_remove_audio_capture_callback(d->audio_src, on_audio, d);
		obs_source_release(d->audio_src);
		d->audio_src = NULL;
	}
	const char *want = obs_data_get_string(s, "audio_source");
	obs_source_t *asrc = NULL;
	if (want && *want) asrc = obs_get_source_by_name(want);
	if (!asrc) obs_enum_sources(enum_first_audio, &asrc);
	if (!asrc) {
		blog(LOG_WARNING, "[pyviz] 没找到可用音频源，先挂空转");
		return;
	}
	d->audio_src = asrc; /* 持有引用 */
	obs_source_add_audio_capture_callback(asrc, on_audio, d);
	blog(LOG_INFO, "[pyviz] 已挂接音频源：%s", obs_source_get_name(asrc));
}

/* ---------------- 绘制 ---------------- */
static gs_texture_t *make_white(void)
{
	uint32_t px = 0xFFFFFFFFu;
	const uint8_t *data[1] = {(const uint8_t *)&px};
	return gs_texture_create(1, 1, GS_RGBA, 1, data, 0);
}

static void draw_rect(struct pyviz_data *d, float x, float y, float w, float h,
		      float r, float g, float b, float a)
{
	if (!d->solid || !d->white) return;
	if (d->clip_on) {
		float cx = d->clip[0], cy = d->clip[1];
		float cw = d->clip[2], ch = d->clip[3];
		float x1 = x, y1 = y, x2 = x + w, y2 = y + h;
		if (x1 < cx) x1 = cx;
		if (y1 < cy) y1 = cy;
		if (x2 > cx + cw) x2 = cx + cw;
		if (y2 > cy + ch) y2 = cy + ch;
		if (x2 <= x1 || y2 <= y1) return;
		x = x1; y = y1; w = x2 - x1; h = y2 - y1;
	}
	struct vec4 c;
	c.x = r; c.y = g; c.z = b; c.w = a;
	gs_technique_t *tech = gs_effect_get_technique(d->solid, "Solid");
	if (!tech) return;
	gs_matrix_push();
	gs_matrix_translate3f(x, y, 0.0f);
	gs_matrix_scale3f(w, h, 1.0f);
	gs_technique_begin(tech);
	gs_technique_begin_pass(tech, 0);
	gs_effect_set_vec4(d->col, &c);
	gs_draw_sprite(d->white, 0, 1, 1);
	gs_technique_end_pass(tech);
	gs_technique_end(tech);
	gs_matrix_pop();
}

static void render_vu(struct pyviz_data *d, float x, float y, float w, float h, float lvl, float pk)
{
	float pad = (w < h ? w : h) * 0.06f;
	bool horiz = w >= h * 1.6f;
	draw_rect(d, x, y, w, h, 0.06f, 0.07f, 0.09f, 0.92f);
	if (horiz) {
		float len = w - pad * 2, th = h - pad * 2, bl = len * lvl;
		draw_rect(d, x + pad, y + pad, bl, th, 0.20f, 0.78f, 0.42f, 1.0f);
		if (bl > 0)
			draw_rect(d, x + pad, y + pad, bl, th * 0.45f, 0.35f, 0.92f, 0.55f, 0.95f);
		if (pk > 0.001f) {
			float px = x + pad + len * pk;
			draw_rect(d, px - 1.5f, y + pad, 3.0f, th, 1.0f, 0.78f, 0.20f, 1.0f);
		}
	} else {
		float th = h - pad * 2, wd = w - pad * 2, bh = th * lvl;
		draw_rect(d, x + pad, y + pad + (th - bh), wd, bh, 0.20f, 0.78f, 0.42f, 1.0f);
		if (bh > 0)
			draw_rect(d, x + pad + wd * 0.55f, y + pad + (th - bh), wd * 0.45f, bh,
				  0.35f, 0.92f, 0.55f, 0.95f);
		if (pk > 0.001f) {
			float py = y + pad + th * (1.0f - pk);
			draw_rect(d, x + pad, py - 1.5f, wd, 3.0f, 1.0f, 0.78f, 0.20f, 1.0f);
		}
	}
}

static void render_spectrum(struct pyviz_data *d, float x, float y, float w, float h)
{
	int nb = d->nb > 0 ? d->nb : 32;
	if (nb > BANDS) nb = BANDS;
	bool horiz = w > h * 1.6f;
	draw_rect(d, x, y, w, h, 0.04f, 0.05f, 0.07f, 0.85f);
	if (horiz) {
		float gap = w / (float)nb * 0.12f;
		float bw = (w - gap * (nb - 1)) / (float)nb;
		for (int i = 0; i < nb; i++) {
			float v = d->bands[i], bh = h * v;
			if (bh < 1.0f) bh = 1.0f;
			float t = (float)i / (float)nb;
			draw_rect(d, x + i * (bw + gap), y + h - bh, bw, bh,
				  0.25f + 0.55f * t, 0.75f - 0.35f * t, 0.95f - 0.5f * t, 1.0f);
		}
	} else {
		float gap = h / (float)nb * 0.12f;
		float bh = (h - gap * (nb - 1)) / (float)nb;
		for (int i = 0; i < nb; i++) {
			float v = d->bands[i], bl = w * v;
			if (bl < 1.0f) bl = 1.0f;
			float t = (float)i / (float)nb;
			draw_rect(d, x, y + h - (i + 1) * (bh + gap) + gap, bl, bh,
				  0.25f + 0.55f * t, 0.75f - 0.35f * t, 0.95f - 0.5f * t, 1.0f);
		}
	}
}

/* ---------- 频谱刻度（spec2d.legend） ---------- */
static void render_legend(struct pyviz_data *d, float x, float y, float w, float h)
{
	float p_floor = (float)d->mp[1][1];
	float p_gain = (float)d->mp[1][2];
	const float marks[3] = {-60.0f, -30.0f, -10.0f};
	for (int i = 0; i < 3; i++) {
		float v = (marks[i] + p_gain - p_floor) /
			  (p_floor < -1.0f ? -p_floor : 60.0f);
		if (v <= 0.02f || v >= 0.98f) continue;
		float yy = y + h * (1.0f - v);
		draw_rect(d, x, yy, w, 1.0f, 0.5f, 0.62f, 0.8f, 0.55f);
	}
}

/* ---------- Spectrum3DAudacious：透视底盘 + 纵深柱 ---------- */
static void render_spec3d(struct pyviz_data *d, float x, float y, float w, float h)
{
	int nb = d->nb > 0 ? d->nb : 32;
	if (nb > BANDS) nb = BANDS;
	float depth = (float)d->mp[2][0];
	if (depth < 0.0f) depth = 0.0f;
	if (depth > 1.0f) depth = 1.0f;
	bool grid = d->mp[2][1] > 0.5;
	int grad = (int)d->mp[2][2];
	draw_rect(d, x, y, w, h, 0.03f, 0.04f, 0.08f, 0.9f);
	if (grid) {
		for (int i = 1; i <= 8; i++) {
			float t = (float)i / 8.0f;
			float yy = y + h * (0.55f + 0.45f * t);
			float inset = (1.0f - t) * w * 0.42f * depth;
			draw_rect(d, x + inset, yy, w - inset * 2, 1.5f, 0.18f, 0.3f, 0.45f, 0.55f);
		}
		for (int i = 0; i <= 16; i++) {
			float tt = (float)i / 16.0f;
			float xx = x + w * (0.5f + (tt - 0.5f) * 0.9f);
			draw_rect(d, xx, y + h * 0.55f, 1.2f, h * 0.45f, 0.16f, 0.24f, 0.36f, 0.5f);
		}
	}
	float bw = w / (float)nb * 0.72f;
	for (int i = 0; i < nb; i++) {
		float bh = h * 0.62f * d->bands[i];
		if (bh < 1.0f) bh = 1.0f;
		float px = x + w * 0.06f + w * 0.88f * (float)i / (float)nb;
		float py = y + h * 0.62f - bh;
		float r, g, b;
		if (grad == 0) { r = 0.2f; g = 0.8f; b = 0.95f; }
		else if (grad == 1) { r = 0.95f; g = 0.55f; b = 0.15f; }
		else if (grad == 2) { r = 0.55f; g = 0.95f; b = 0.3f; }
		else { r = 0.7f - 0.5f * (float)i / nb; g = 0.35f + 0.5f * (float)i / nb; b = 0.95f; }
		float a = 0.45f + 0.55f * (float)i / (float)nb * depth;
		draw_rect(d, px, py, bw, bh, r, g, b, a);
		draw_rect(d, px, py, bw, 1.5f, 1.0f, 1.0f, 1.0f, 0.45f);
	}
}

/* ---------- Oscilloscope：波形折线 + 余晖 + 峰谷线 ---------- */
static void render_osc(struct pyviz_data *d, float x, float y, float w, float h)
{
	int pts = (int)d->mp[3][0];
	if (pts < 64) pts = 64;
	if (pts > 256) pts = 256;
	int trail = (int)(d->mp[3][1] * 2.0f);
	if (trail < 0) trail = 0;
	if (trail > 2) trail = 2;
	draw_rect(d, x, y, w, h, 0.05f, 0.06f, 0.09f, 0.9f);
	draw_rect(d, x, y + h * 0.5f, w, 1.0f, 0.3f, 0.6f, 0.8f, 0.35f);
	float stepx = w / (float)pts;
	for (int layer = trail; layer >= 0; layer--) {
		float a = layer == 0 ? 0.95f : (layer == 1 ? 0.35f : 0.18f);
		float off = (float)layer * 0.6f;
		for (int i = 0; i < pts; i++) {
			float vy = d->wave[(i * 256 / pts) % 256];
			float py = y + h * 0.5f - vy * h * 0.45f;
			draw_rect(d, x + i * stepx, py - off, stepx + 1.0f, 2.0f,
				  0.25f, 0.95f, 0.75f, a);
		}
	}
	if (d->mp[3][2] > 0.5) {
		draw_rect(d, x, y + h * 0.05f, w, 1.0f, 1.0f, 0.5f, 0.2f, 0.6f);
		draw_rect(d, x, y + h * 0.95f, w, 1.0f, 1.0f, 0.5f, 0.2f, 0.6f);
	}
}

/* ---------- LoudMeter：三区响度 + 目标线 ---------- */
static void render_loud(struct pyviz_data *d, float x, float y, float w, float h)
{
	float target = (float)d->mp[4][0];
	float range = (float)d->mp[4][1];
	if (range < 5.0f) range = 20.0f;
	float loud = d->rms_db + 3.0f;
	float t = (loud - target) / range + 0.5f;
	if (t < 0) t = 0;
	if (t > 1) t = 1;
	draw_rect(d, x, y, w, h, 0.06f, 0.07f, 0.1f, 0.9f);
	float pad = (w < h ? w : h) * 0.12f;
	float tx = x + pad, tw = w - pad * 2, th = h - pad * 2;
	float by = y + pad + th * 0.35f, bh = th * 0.3f;
	draw_rect(d, tx, by, tw * 0.35f, bh, 0.15f, 0.45f, 0.75f, 0.25f);
	draw_rect(d, tx + tw * 0.35f, by, tw * 0.3f, bh, 0.2f, 0.8f, 0.4f, 0.3f);
	draw_rect(d, tx + tw * 0.65f, by, tw * 0.35f, bh, 0.95f, 0.55f, 0.15f, 0.3f);
	if (t > 0.65f)
		draw_rect(d, tx, by, tw * t, bh, 1.0f, 0.6f, 0.2f, 0.95f);
	else
		draw_rect(d, tx, by, tw * t, bh, 0.35f, 0.9f, 0.6f, 0.95f);
	draw_rect(d, tx + tw * 0.5f - 1.5f, by - bh * 0.4f, 3.0f, bh * 1.8f,
		  1.0f, 1.0f, 1.0f, 0.9f);
}

/* ---------- ThrustMeter：低频推力分段表 ---------- */
static void render_thrust(struct pyviz_data *d, float x, float y, float w, float h)
{
	int nb = d->nb > 0 ? d->nb : 32;
	float v = 0.0f;
	int cnt = nb < 4 ? nb : 4;
	for (int i = 0; i < cnt; i++) v += d->bands[i];
	if (cnt > 0) v /= (float)cnt;
	float atk = (float)d->mp[5][1];
	if (atk < 0.02f) atk = 0.02f;
	if (atk > 1.0f) atk = 1.0f;
	d->thr_smooth += (v - d->thr_smooth) * atk;
	float tv = d->thr_smooth;
	draw_rect(d, x, y, w, h, 0.07f, 0.06f, 0.08f, 0.9f);
	int seg = 8;
	float pad = (w < h ? w : h) * 0.08f;
	float sw = (w - pad * 2) / (float)seg;
	float chh = h - pad * 2;
	for (int i = 0; i < seg; i++) {
		float t = (float)i / (float)seg;
		float a = tv > t ? 0.95f : 0.14f;
		float r = t < 0.5f ? 0.25f : 1.0f;
		float g = t < 0.5f ? 0.85f : (t < 0.8f ? 0.55f : 0.3f);
		float b = t < 0.5f ? 0.45f : 0.2f;
		draw_rect(d, x + pad + i * sw + sw * 0.12f, y + pad, sw * 0.76f, chh, r, g, b, a);
	}
}

/* ---------- TitleLineBar：标题条（无字体，用色块表示版式） ---------- */
static void render_title(struct pyviz_data *d, float x, float y, float w, float h)
{
	draw_rect(d, x, y, w, h, 0.05f, 0.06f, 0.1f, 0.9f);
	if (d->mp[6][0] > 0.5)
		draw_rect(d, x + h * 0.12f, y + h * 0.18f, h * 0.64f, h * 0.64f,
			  0.25f, 0.55f, 0.95f, 0.9f);
	float lx = x + w * 0.2f, lw = w * 0.52f;
	draw_rect(d, lx, y + h * 0.3f, lw, h * 0.16f, 0.85f, 0.9f, 1.0f, 0.85f);
	draw_rect(d, lx, y + h * 0.56f, lw * 0.62f, h * 0.1f, 0.6f, 0.7f, 0.85f, 0.5f);
	if (d->mp[6][1] > 0.5) {
		draw_rect(d, x + w * 0.78f, y + h * 0.28f, w * 0.17f, h * 0.12f,
			  0.35f, 0.45f, 0.6f, 0.7f);
		draw_rect(d, x + w * 0.78f, y + h * 0.54f, w * 0.17f, h * 0.12f,
			  0.35f, 0.45f, 0.6f, 0.7f);
	}
}

/* ---------- ProgressBar：跟随内嵌媒体真实播放时间 ---------- */
static void render_progress(struct pyviz_data *d, float x, float y, float w, float h)
{
	float pos = 0.0f;
	if (d->media) {
		int64_t cur = obs_source_media_get_time(d->media);
		int64_t dur = obs_source_media_get_duration(d->media);
		if (cur > 0 && dur > 0) pos = (float)((double)cur / (double)dur);
	}
	if (pos < 0.0f) pos = 0.0f;
	if (pos > 1.0f) pos = 1.0f;
	float thick = (float)d->mp[7][0];
	if (thick <= 0.0f || thick > 0.5f) thick = 0.08f;
	draw_rect(d, x, y, w, h, 0.05f, 0.06f, 0.09f, 0.85f);
	float th = h * thick;
	if (th < 2.0f) th = 2.0f;
	float by = y + (h - th) * 0.5f;
	draw_rect(d, x, by, w, th, 0.22f, 0.26f, 0.34f, 0.9f);
	if (pos > 0.0f)
		draw_rect(d, x, by, w * pos, th, 0.2f, 0.8f, 0.6f, 0.95f);
	if (d->mp[7][1] > 0.5 && pos > 0.001f) {
		float dw = th * 1.3f;
		if (dw > w) dw = w;
		draw_rect(d, x + w * pos - dw * 0.5f, by - th * 0.12f, dw, th * 1.24f,
			  1.0f, 1.0f, 1.0f, 0.95f);
	}
}

static void render_placeholder(struct pyviz_data *d, float x, float y, float w, float h)
{
	draw_rect(d, x, y, w, h, 0.12f, 0.13f, 0.16f, 0.55f);
	float edge = 2.0f;
	draw_rect(d, x, y, w, edge, 0.35f, 0.4f, 0.5f, 0.9f);
	draw_rect(d, x, y + h - edge, w, edge, 0.35f, 0.4f, 0.5f, 0.9f);
	draw_rect(d, x, y, edge, h, 0.35f, 0.4f, 0.5f, 0.9f);
	draw_rect(d, x + w - edge, y, edge, h, 0.35f, 0.4f, 0.5f, 0.9f);
}

static void pyviz_render(void *data, gs_effect_t *effect)
{
	struct pyviz_data *d = (struct pyviz_data *)data;
	(void)effect;

	pthread_mutex_lock(&d->lock);
	float dbmin = (float)d->mp[0][0];            /* vu.db_min，默认 -54 */
	float span = (float)(d->mp[0][1] - d->mp[0][0]); /* vu.db_max - db_min */
	if (span < 1.0f) span = 60.0f;
	float lvl = (d->rms_db - dbmin) / span;
	if (lvl < 0) lvl = 0;
	if (lvl > 1) lvl = 1;
	/* release（0~3）决定回落速度：0 最慢、3 最快 */
	float rel = (float)d->mp[0][2];
	float decay = 0.08f + 0.09f * rel;
	if (decay > 0.42f) decay = 0.42f;
	float smooth = lvl > d->smooth ? lvl : d->smooth * (1.0f - decay) + lvl * decay;
	d->smooth = smooth;
	float pk = (d->peak_db - dbmin) / span;
	if (pk < 0) pk = 0;
	if (pk > 1) pk = 1;
	/* peak_hold：开启则峰值线保持约 45 帧后缓慢下落 */
	if (d->mp[0][5] > 0.5) {
		if (pk >= d->vu_hold) {
			d->vu_hold = pk;
			d->hold_cnt = 0;
		} else if (++d->hold_cnt > 45 && d->vu_hold > 0.0f) {
			d->vu_hold -= 0.01f;
		}
	} else {
		d->vu_hold = pk;
	}
	pk = d->vu_hold;
	pthread_mutex_unlock(&d->lock);

	if (!d->solid) return;
	if (!d->white) d->white = make_white();

	float W = (float)d->width, H = (float)d->height;
	if (d->media && d->media_show) {
		if (!d->media_started) {
			d->media_started = true;
			obs_source_media_restart(d->media);
		}
		uint32_t mw = obs_source_get_width(d->media);
		uint32_t mh = obs_source_get_height(d->media);
		if (mw && mh) {
			float sx = W / (float)mw, sy = H / (float)mh;
			float sc = 0.0f;
			if (d->media_fit == 1) sc = sx < sy ? sx : sy;
			else if (d->media_fit == 2) sc = sx > sy ? sx : sy;
			if (sc == 0.0f) {
				gs_matrix_push();
				gs_matrix_scale3f(sx, sy, 1.0f);
				obs_source_video_render(d->media);
				gs_matrix_pop();
			} else {
				float dw = mw * sc, dh = mh * sc;
				float ox = (W - dw) * 0.5f, oy = (H - dh) * 0.5f;
				gs_matrix_push();
				gs_matrix_translate3f(ox, oy, 0.0f);
				gs_matrix_scale3f(sc, sc, 1.0f);
				obs_source_video_render(d->media);
				gs_matrix_pop();
			}
		} else {
			obs_source_video_render(d->media);
		}
	}
	for (int i = 0; i < MAX_MODS; i++) {
		if (!d->mod_on[i]) continue;
		float x = d->rect[i][0] * W, y = d->rect[i][1] * H;
		float w = d->rect[i][2] * W, h = d->rect[i][3] * H;
		int rot = d->mod_rot[i] & 3;
		/* 裁剪：把绘制区收到内框，模块按内框重画（OBS crop 的等价观感） */
		float cl = d->crop[i][0], ct = d->crop[i][1];
		float cr = d->crop[i][2], cb = d->crop[i][3];
		float ix = x + w * cl, iy = y + h * ct;
		float iw = w * (1.0f - cl - cr), ih = h * (1.0f - ct - cb);
		if (iw < 8.0f || ih < 8.0f) continue;
		/* 90°/270°：内容按互换后的宽高绘制，旋转后正好填满内框，不被拉伸变形 */
		float cw = (rot & 1) ? ih : iw;
		float ch = (rot & 1) ? iw : ih;
		d->clip_on = false;

		gs_matrix_push();
		if (rot) {
			gs_matrix_translate3f(ix + iw * 0.5f, iy + ih * 0.5f, 0.0f);
			gs_matrix_rotaa4f(0.0f, 0.0f, -1.0f, (float)rot * (float)M_PI * 0.5f);
			gs_matrix_translate3f(-cw * 0.5f, -ch * 0.5f, 0.0f);
		} else {
			gs_matrix_translate3f(ix, iy, 0.0f);
		}

		const char *id = MODS[i].id;
		if (!strcmp(id, "vu"))
			render_vu(d, 0.0f, 0.0f, cw, ch, smooth, pk);
		else if (!strcmp(id, "spec2d")) {
			render_spectrum(d, 0.0f, 0.0f, cw, ch);
			if (d->mp[1][3] > 0.5)
				render_legend(d, 0.0f, 0.0f, cw, ch);
		} else if (!strcmp(id, "spec3d"))
			render_spec3d(d, 0.0f, 0.0f, cw, ch);
		else if (!strcmp(id, "osc"))
			render_osc(d, 0.0f, 0.0f, cw, ch);
		else if (!strcmp(id, "loud"))
			render_loud(d, 0.0f, 0.0f, cw, ch);
		else if (!strcmp(id, "thrust"))
			render_thrust(d, 0.0f, 0.0f, cw, ch);
		else if (!strcmp(id, "title"))
			render_title(d, 0.0f, 0.0f, cw, ch);
		else if (!strcmp(id, "progress"))
			render_progress(d, 0.0f, 0.0f, cw, ch);
		else
			render_placeholder(d, 0.0f, 0.0f, cw, ch);
		gs_matrix_pop();
	}
	d->clip_on = false;
}

/* ---------------- source 生命周期 ---------------- */
static const char *pyviz_get_name(void *type_data)
{
	(void)type_data;
	return "媒体源(高级)";
}

static void pyviz_get_defaults(obs_data_t *s)
{
	obs_data_set_default_bool(s, "media_grp", false);
	obs_data_set_default_int(s, "media_fit", 2);
	obs_data_set_default_bool(s, "media_show", true);
	obs_data_set_default_bool(s, "media_loop", true);
	obs_data_set_default_bool(s, "media_restart", true);
	obs_data_set_default_string(s, "media_file", "");
	obs_data_set_default_string(s, "media_url", "");
	obs_data_set_default_int(s, "width", 1920);
	obs_data_set_default_int(s, "height", 1080);
	for (int i = 0; i < MAX_MODS; i++) {
	for (int q = 0; q < MODS[i].nparams /**/ && q < 12; q++) {
		char pk[96];
		snprintf(pk, sizeof pk, "%s_%s", MODS[i].id, MODS[i].params[q].key);
		if (MODS[i].params[q].is_bool)
			obs_data_set_default_bool(s, pk, MODS[i].params[q].def != 0);
		else
			obs_data_set_default_double(s, pk, MODS[i].params[q].def);
	}
	}
	for (int i = 0; i < MAX_MODS; i++) {
		char k[64];
		snprintf(k, sizeof k, "on_%s", MODS[i].id);
		obs_data_set_default_bool(s, k, i < 2);
		for (int p = 0; p < MODS[i].nparams; p++) {
			char pk[96];
			snprintf(pk, sizeof pk, "%s_%s", MODS[i].id, MODS[i].params[p].key);
			if (MODS[i].params[p].is_bool)
				obs_data_set_default_bool(s, pk, MODS[i].params[p].def != 0);
			else
				obs_data_set_default_double(s, pk, MODS[i].params[p].def);
		}
		for (int r = 0; r < 4; r++) {
			char rk[64];
			snprintf(rk, sizeof rk, "rect_%s_%d", MODS[i].id, r);
			obs_data_set_default_double(s, rk, DEF_RECT[i][r]);
		}
		{
			char ok[64];
			snprintf(ok, sizeof ok, "rot_%s", MODS[i].id);
			obs_data_set_default_int(s, ok, 0);
			for (int c = 0; c < 4; c++) {
				char ck[64];
				snprintf(ck, sizeof ck, "crop_%s_%d", MODS[i].id, c);
				obs_data_set_default_double(s, ck, 0.0);
			}
		}
	}
	/* 与 obs-ffmpeg-source.c 的 get_defaults 对齐，避免属性页读成 0 把参数拉到底 */
	obs_data_set_default_bool(s, "hw_decode", true);
	obs_data_set_default_int(s, "buffering_mb", 2);
	obs_data_set_default_int(s, "speed_percent", 100);
	obs_data_set_default_int(s, "reconnect_delay_sec", 10);
	obs_data_set_default_string(s, "color_range", "auto");
	obs_data_set_default_string(s, "ffmpeg_options", "");
	obs_data_set_default_bool(s, "full_decode", false);
	obs_data_set_default_bool(s, "linear_alpha", false);
}

static void load_settings(struct pyviz_data *d, obs_data_t *s)
{
	d->media_fit = obs_data_has_user_value(s, "media_fit") ? (int)obs_data_get_int(s, "media_fit") : 2;
	d->media_show = obs_data_has_user_value(s, "media_show")
		? obs_data_get_bool(s, "media_show") : true;
	d->width = (uint32_t)obs_data_get_int(s, "width");
	d->height = (uint32_t)obs_data_get_int(s, "height");
	if (d->width < 16) d->width = 1920;
	if (d->height < 16) d->height = 1080;
	for (int i = 0; i < MAX_MODS; i++) {
		for (int q = 0; q < MODS[i].nparams && q < 12; q++) {
			char pk[96];
			snprintf(pk, sizeof pk, "%s_%s", MODS[i].id, MODS[i].params[q].key);
			d->mp[i][q] = MODS[i].params[q].is_bool
				? (obs_data_get_bool(s, pk) ? 1.0 : 0.0)
				: obs_data_get_double(s, pk);
		}
	}
	int nbv = (int)d->mp[1][0];   /* spec2d.bands */
	if (nbv < 8) nbv = 8;
	if (nbv > BANDS) nbv = BANDS;
	d->nb = nbv;

	for (int i = 0; i < MAX_MODS; i++) {
		char k[64];
		snprintf(k, sizeof k, "on_%s", MODS[i].id);
		d->mod_on[i] = obs_data_get_bool(s, k);
		snprintf(k, sizeof k, "rot_%s", MODS[i].id);
		d->mod_rot[i] = (int)obs_data_get_int(s, k) & 3;
		for (int c = 0; c < 4; c++) {
			char ck[64];
			snprintf(ck, sizeof ck, "crop_%s_%d", MODS[i].id, c);
			d->crop[i][c] = (float)obs_data_get_double(s, ck);
			if (d->crop[i][c] < 0.0f) d->crop[i][c] = 0.0f;
			if (d->crop[i][c] > 0.45f) d->crop[i][c] = 0.45f;
		}
		for (int r = 0; r < 4; r++) {
			char rk[64];
			snprintf(rk, sizeof rk, "rect_%s_%d", MODS[i].id, r);
			d->rect[i][r] = (float)obs_data_get_double(s, rk);
		if (d->rect[i][2] <= 0.0f || d->rect[i][3] <= 0.0f)
			for (int q = 0; q < 4; q++) d->rect[i][q] = DEF_RECT[i][q];
		}
	}
}

static bool str_same(const char *a, const char *b)
{
	if (!a && !b) return true;
	if (!a || !b) return false;
	return strcmp(a, b) == 0;
}

static void sync_media(struct pyviz_data *d, obs_data_t *s)
{
	if (!d->media) return;
	bool on = obs_data_get_bool(s, "media_grp");
	const char *file = obs_data_get_string(s, "media_file");
	const char *url = obs_data_get_string(s, "media_url");
	bool loop = obs_data_get_bool(s, "media_loop");
	bool restart = obs_data_get_bool(s, "media_restart");
	bool use_url = (url && *url);
	const char *f = use_url ? "" : (file ? file : "");
	const char *u = use_url ? url : "";

	bool same_applied = str_same(f, d->ap_file) && str_same(u, d->ap_url) &&
			    loop == d->ap_loop && restart == d->ap_restart && on == d->ap_on;
	if (same_applied)
		return;

	bool same_snap = str_same(f, d->snap_file) && str_same(u, d->snap_url) &&
			 loop == d->snap_loop && restart == d->snap_restart &&
			 on == d->snap_on;
	if (same_snap && d->ap_file) {
		blog(LOG_INFO, "[pyviz] 检测到取消回退，保持当前播放不变");
		return;
	}

	obs_data_t *ms = obs_source_get_settings(d->media);
	/* 默认值与 obs-ffmpeg-source.c 保持一致，再让用户设置覆盖 */
	obs_data_set_default_bool(ms, "hw_decode", true);
	obs_data_set_default_int(ms, "buffering_mb", 2);
	obs_data_set_default_int(ms, "speed_percent", 100);
	obs_data_set_default_int(ms, "reconnect_delay_sec", 10);
	obs_data_set_default_string(ms, "color_range", "auto");
	obs_data_set_default_string(ms, "ffmpeg_options", "");
	obs_data_set_default_bool(ms, "full_decode", false);
	obs_data_set_default_bool(ms, "linear_alpha", false);
	/* 把本源的设置整体透传给内嵌媒体源（含 hw_decode / speed_percent 等） */
	obs_data_apply(ms, s);
	obs_data_set_bool(ms, "is_local_file", !use_url);
	obs_data_set_string(ms, use_url ? "input" : "local_file", use_url ? u : f);
	obs_data_set_bool(ms, "looping", loop);
	obs_data_set_bool(ms, "restart_on_activate", restart);
	obs_data_set_bool(ms, "clear_on_media_end", false);
	obs_data_set_bool(ms, "close_when_inactive", false);
	obs_data_set_bool(ms, "is_playing", true);
	obs_source_update(d->media, ms);
	obs_data_release(ms);

	bfree(d->ap_file); d->ap_file = bstrdup(f);
	bfree(d->ap_url); d->ap_url = bstrdup(u);
	d->ap_loop = loop;
	d->ap_restart = restart;
	d->ap_on = on;

	if (!on) {
		obs_source_media_stop(d->media);
		return;
	}
	obs_source_media_restart(d->media);
	blog(LOG_INFO, "[pyviz] 应用媒体设置 on=%d file=%s url=%s", (int)on, f, u);
}

static void pyviz_src_media_play_pause(void *data, bool pause)
{
	struct pyviz_data *d = (struct pyviz_data *)data;
	if (d && d->media) obs_source_media_play_pause(d->media, pause);
}

static void pyviz_src_media_restart(void *data)
{
	struct pyviz_data *d = (struct pyviz_data *)data;
	if (d && d->media) obs_source_media_restart(d->media);
}

static void pyviz_src_media_stop(void *data)
{
	struct pyviz_data *d = (struct pyviz_data *)data;
	if (d && d->media) obs_source_media_stop(d->media);
}

static enum obs_media_state pyviz_src_media_state(void *data)
{
	struct pyviz_data *d = (struct pyviz_data *)data;
	return (d && d->media) ? obs_source_media_get_state(d->media) : OBS_MEDIA_STATE_NONE;
}

static int64_t pyviz_src_media_duration(void *data)
{
	struct pyviz_data *d = (struct pyviz_data *)data;
	return (d && d->media) ? obs_source_media_get_duration(d->media) : 0;
}

static int64_t pyviz_src_media_time(void *data)
{
	struct pyviz_data *d = (struct pyviz_data *)data;
	return (d && d->media) ? obs_source_media_get_time(d->media) : 0;
}

static bool pyviz_media_reload(obs_properties_t *p, obs_property_t *pr, void *data)
{
	(void)p; (void)pr;
	struct pyviz_data *d = (struct pyviz_data *)data;
	if (d && d->media) obs_source_media_restart(d->media);
	return false;
}

static bool pyviz_media_pp(obs_properties_t *p, obs_property_t *pr, void *data)
{
	(void)p; (void)pr;
	struct pyviz_data *d = (struct pyviz_data *)data;
	if (d && d->media) {
		enum obs_media_state st = obs_source_media_get_state(d->media);
		obs_source_media_play_pause(d->media, st == OBS_MEDIA_STATE_PLAYING);
	}
	return false;
}

static bool pyviz_media_stop(obs_properties_t *p, obs_property_t *pr, void *data)
{
	(void)p; (void)pr;
	struct pyviz_data *d = (struct pyviz_data *)data;
	if (d && d->media) obs_source_media_stop(d->media);
	return false;
}

static void *pyviz_create(obs_data_t *settings, obs_source_t *source)
{
	struct pyviz_data *d = bzalloc(sizeof(*d));
	d->source = source;
	pthread_mutex_init(&d->lock, NULL);
	load_settings(d, settings);

	d->media = obs_source_create_private("ffmpeg_source", "pyviz-内核媒体", NULL);
	if (d->media) {
		obs_source_inc_showing(d->media);
		obs_source_inc_active(d->media);
		obs_source_add_audio_capture_callback(d->media, on_audio, d);
		sync_media(d, settings);
		blog(LOG_INFO, "[pyviz] 内嵌原版媒体源已创建 active=%d showing=%d",
		     (int)obs_source_active(d->media), (int)obs_source_showing(d->media));
	}

	d->solid = obs_get_base_effect(OBS_EFFECT_SOLID);
	if (d->solid)
		d->col = gs_effect_get_param_by_name(d->solid, "color");

	blog(LOG_INFO, "[pyviz] 创建 媒体源(高级) %ux%u（音频来自内嵌媒体）", d->width, d->height);
	return d;
}

static void pyviz_destroy(void *data)
{
	struct pyviz_data *d = (struct pyviz_data *)data;
	if (d->media) {
		obs_source_remove_audio_capture_callback(d->media, on_audio, d);
		obs_source_dec_active(d->media);
		obs_source_dec_showing(d->media);
		obs_source_release(d->media);
		d->media = NULL;
	}
	if (d->audio_src) {
		obs_source_remove_audio_capture_callback(d->audio_src, on_audio, d);
		obs_source_release(d->audio_src);
	}
	if (d->white) { obs_enter_graphics(); gs_texture_destroy(d->white); d->white = NULL; obs_leave_graphics(); }
	bfree(d->ap_file);
	bfree(d->ap_url);
	bfree(d->snap_file);
	bfree(d->snap_url);
	pthread_mutex_destroy(&d->lock);
	bfree(d);
}

static void pyviz_update(void *data, obs_data_t *settings)
{
	struct pyviz_data *d = (struct pyviz_data *)data;
	load_settings(d, settings);
	sync_media(d, settings);
	if (!d->audio_src && !d->media) attach_audio(d, settings);
}

static uint32_t pyviz_width(void *data) { return ((struct pyviz_data *)data)->width; }
static uint32_t pyviz_height(void *data) { return ((struct pyviz_data *)data)->height; }

static bool pyviz_layout_click(obs_properties_t *props, obs_property_t *prop, void *data);

static obs_properties_t *pyviz_properties(void *data)
{
	struct pyviz_data *d = (struct pyviz_data *)data;
	obs_properties_t *p = obs_properties_create();
	obs_properties_set_flags(p, OBS_PROPERTIES_DEFER_UPDATE);
	if (d) {
		obs_data_t *cs = obs_source_get_settings(d->source);
		const char *f0 = obs_data_get_string(cs, "media_file");
		const char *u0 = obs_data_get_string(cs, "media_url");
		bool uu = (u0 && *u0);
		bfree(d->snap_file);
		bfree(d->snap_url);
		d->snap_file = bstrdup(uu ? "" : (f0 ? f0 : ""));
		d->snap_url = bstrdup(uu ? u0 : "");
		d->snap_loop = obs_data_get_bool(cs, "media_loop");
		d->snap_restart = obs_data_get_bool(cs, "media_restart");
		d->snap_on = obs_data_get_bool(cs, "media_grp");
		obs_data_release(cs);
	}
	obs_properties_add_int(p, "width", "画布宽", 320, 7680, 1);
	obs_properties_add_int(p, "height", "画布高", 240, 4320, 1);
	obs_properties_add_button2(p, "layout", "编辑界面布局...",
		pyviz_layout_click, d);

	obs_properties_t *msub = obs_properties_create();
	obs_properties_add_text(msub, "media_file", "本地文件（绝对路径）", OBS_TEXT_DEFAULT);
	obs_properties_add_text(msub, "media_url", "网络地址 URL（优先于本地文件）", OBS_TEXT_DEFAULT);
	obs_property_t *fitp = obs_properties_add_list(msub, "media_fit", "画面填充",
		OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(fitp, "拉伸铺满（会变形）", 0);
	obs_property_list_add_int(fitp, "等比适应（留黑边）", 1);
	obs_property_list_add_int(fitp, "等比裁剪铺满", 2);
	obs_properties_add_bool(msub, "media_show", "显示画面（铺在可视化下层）");
	obs_properties_add_bool(msub, "media_loop", "循环播放");
	obs_properties_add_bool(msub, "media_restart", "加载后自动播放");
	obs_properties_add_bool(msub, "hw_decode", "硬件解码（hw_decode）");
	obs_properties_add_int(msub, "buffering_mb", "缓冲大小 MB（buffering_mb）", 1, 32, 1);
	obs_properties_add_int(msub, "speed_percent", "播放速度 %（speed_percent）", 10, 400, 1);
	obs_properties_add_int(msub, "reconnect_delay_sec", "网络重连间隔 s（reconnect_delay_sec）", 1, 120, 1);
	obs_property_t *crp = obs_properties_add_list(msub, "color_range", "色彩范围（color_range）",
		OBS_COMBO_TYPE_EDITABLE, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(crp, "auto", "auto");
	obs_property_list_add_string(crp, "tv（有限范围）", "tv");
	obs_property_list_add_string(crp, "pc（完整范围）", "pc");
	obs_properties_add_text(msub, "ffmpeg_options", "FFmpeg 自定义参数（ffmpeg_options）",
		OBS_TEXT_DEFAULT);
	obs_properties_add_button2(msub, "media_reload", "重新加载", pyviz_media_reload, d);
	obs_properties_add_button2(msub, "media_pp", "播放 / 暂停", pyviz_media_pp, d);
	obs_properties_add_button2(msub, "media_stop", "停止", pyviz_media_stop, d);
	obs_properties_add_group(p, "media_grp", "媒体源（内置原版）", OBS_GROUP_CHECKABLE, msub);
	for (int i = 0; i < MAX_MODS; i++) {
		char k[64];
		snprintf(k, sizeof k, "on_%s", MODS[i].id);
		obs_properties_t *sub = obs_properties_create();
		for (int q = 0; q < MODS[i].nparams; q++) {
			char pk[96];
			snprintf(pk, sizeof pk, "%s_%s", MODS[i].id, MODS[i].params[q].key);
			if (MODS[i].params[q].is_bool)
				obs_properties_add_bool(sub, pk, MODS[i].params[q].label);
			else
				obs_properties_add_float_slider(sub, pk, MODS[i].params[q].label,
					MODS[i].params[q].min, MODS[i].params[q].max, 0.1);
		}
		obs_properties_add_group(p, k, MODS[i].name, OBS_GROUP_CHECKABLE, sub);
	}
	(void)d;
	return p;
}

static bool pyviz_layout_click(obs_properties_t *props, obs_property_t *prop, void *data)
{
	(void)props; (void)prop;
	struct pyviz_data *d = (struct pyviz_data *)data;
	if (d && d->source) pyviz_open_layout_editor(d->source);
	return false;
}

struct obs_source_info pyviz_source = {
	.id = PYVIZ_ID,
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB |
			 OBS_SOURCE_CONTROLLABLE_MEDIA,
	.get_name = pyviz_get_name,
	.create = pyviz_create,
	.destroy = pyviz_destroy,
	.update = pyviz_update,
	.get_defaults = pyviz_get_defaults,
	.get_properties = pyviz_properties,
	.get_width = pyviz_width,
	.get_height = pyviz_height,
	.video_render = pyviz_render,
	.media_play_pause = pyviz_src_media_play_pause,
	.media_restart = pyviz_src_media_restart,
	.media_stop = pyviz_src_media_stop,
	.media_get_state = pyviz_src_media_state,
	.media_get_duration = pyviz_src_media_duration,
	.media_get_time = pyviz_src_media_time,
};

OBS_DECLARE_MODULE()

bool obs_module_load(void)
{
	obs_register_source(&pyviz_source);
	blog(LOG_INFO, "[pyviz] 已注册源 %s", PYVIZ_ID);
	return true;
}

const char *obs_module_description(void)
{
	return "媒体源(高级)：音频可视化模块布局";
}
