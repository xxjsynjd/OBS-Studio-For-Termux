/* pyviz — 「媒体源(高级)」：把 Python 可视化工具集的模块搬进 OBS 作为可布局图层 */
#include <obs-module.h>
#include "font_bits.h"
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
#define MAX_MODS 13
#define MAX_OBJS 3
#define FFT_N 2048
#define BANDS 96
#define SPEC_HIST 36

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
	struct param_def params[32];
};

/* 参数项直接对应各脚本的命令行参数 */
static const struct mod_def MODS[MAX_MODS] = {
	{"vu", "VU_Meter", "VU_Meter.py", 9, {
		{"db_min", "最低电平 (dB)", -54, -90, 0, false},
		{"db_max", "最高电平 (dB)", 6, 0, 24, false},
		{"release", "回落速度", 0.5, 0, 3, false},
		{"release_db", "回落 dB/s", 20, 0, 80, false},
		{"window", "窗口 (ms)", 35, 5, 200, false},
		{"seg", "分段数", 8, 3, 32, false},
		{"peak_hold", "峰值保持", 1, 0, 1, true},
		{"peak_release", "峰值下落", 1.2, 0, 3, false},
		{"legend", "显示刻度", 1, 0, 1, true},
	}},
	{"spec2d", "Spectrum_2d", "Spectrum_2d.py", 8, {
		{"bands", "频段数", 64, 8, 96, false},
		{"fmin", "最低频率 (Hz)", 30, 20, 200, false},
		{"fmax", "最高频率 (Hz)", 16000, 1000, 20000, false},
		{"linear", "线性频段", 0, 0, 1, true},
		{"db_min", "下限电平 (dB)", -80, -120, -20, false},
		{"db_max", "上限电平 (dB)", 0, -40, 20, false},
		{"release", "峰值回落 (s)", 0.4, 0, 2, false},
		{"release_db", "回落触发 (dB)", 30, 0, 80, false},
	}},
	{"spec3d", "Spectrum3DAudacious", "Spectrum3DAudacious.py", 28, {
		{"bars", "横向柱数", 28, 8, 64, false},
		{"rows", "纵深层数", 36, 4, 96, false},
		{"fmin", "最低频率 (Hz)", 40, 20, 200, false},
		{"fmax", "最高频率 (Hz)", 14000, 1000, 20000, false},
		{"db_min", "下限电平 (dB)", -85, -120, -20, false},
		{"db_max", "上限电平 (dB)", -5, -40, 20, false},
		{"hue_offset", "色相偏移", 0.5, 0, 1, false},
		{"gradient", "渐变类型 0角度1线性2径向3对称4菱形", 0, 0, 4, false},
		{"hue_reverse", "色环反向", 0, 0, 1, true},
		{"flip_freq", "翻转频谱（低频在右）", 0, 0, 1, true},
		{"grid", "底盘网格线", 0, 0, 1, true},
		{"mask_wb", "纵深渐隐（近白→远黑）", 0, 0, 1, true},
		{"osc_period", "摆动周期 (s)", 15, 1, 60, false},
		{"osc_angle", "摆动幅度 (度)", 120, 0, 360, false},
		{"pitch", "俯视角 (度)", 35, 0, 90, false},
		{"yaw_offset", "初始偏航 (度)", 20, -180, 180, false},
		{"persp", "透视强度", 0.1, 0, 0.5, false},
		{"x_span", "横向跨度", 1.0, 0.2, 3, false},
		{"depth", "纵深深度", 1.6, 0.2, 5, false},
		{"scale_x", "横向缩放", 0.42, 0.1, 1, false},
		{"scale_y", "纵向缩放", 0.32, 0.1, 1, false},
		{"y_offset", "纵向位置", 0.68, 0, 1, false},
		{"rot_x", "云台俯仰 rot-x (度)", 0, -180, 180, false},
		{"rot_y", "云台偏航 rot-y (度)", 0, -180, 180, false},
		{"rot_z", "云台翻滚 rot-z (度)", 0, -180, 180, false},
		{"mask_near", "蒙版近端透明度", 1.0, 0, 1, false},
		{"mask_far", "蒙版远端透明度", 0.0, 0, 1, false},
		{"mask_mid", "蒙版插值中点", 0.5, 0, 1, false},
	}},
	{"osc", "Oscilloscope", "Oscilloscope.py", 5, {
		{"points", "采样点数", 200, 64, 256, false},
		{"line_width", "线宽 (px)", 3, 1, 12, false},
		{"scale", "幅度", 0.8, 0.1, 2, false},
		{"show_peaks", "峰谷数值", 0, 0, 1, true},
		{"peak_lines", "峰谷水平线", 1, 0, 1, true},
	}},
	{"loud", "LoudMeter", "LoudMeter.py", 4, {
		{"lufs_target", "目标 LUFS", -14, -40, 0, false},
		{"release", "电平回落 (s)", 0.5, 0, 3, false},
		{"peak_hold", "峰值保持 (s)", 1.5, 0, 5, false},
		{"window", "分析窗口 (ms)", 400, 50, 1000, false},
	}},
	{"thrust", "ThrustMeter", "ThrustMeter.py", 4, {
		{"window", "分析窗口 (ms)", 40, 10, 200, false},
		{"release", "回落 (s)", 0.4, 0, 3, false},
		{"peak_hold", "峰值保持 (s)", 1.2, 0, 5, false},
		{"seg", "分段数", 4, 2, 16, false},
	}},
	{"title", "TitleLineBar", "TitleLineBar.py", 2, {
		{"font_size", "字号 (px)", 36, 8, 96, false},
		{"resolution", "画布宽", 1920, 640, 3840, false},
	}},
	{"progress", "ProgressBar", "ProgressBar.py", 5, {
		{"thickness", "条厚 (px)", 14, 2, 60, false},
		{"width_ratio", "宽度占比", 0.8, 0.2, 1, false},
		{"y_ratio", "纵向位置", 0.5, 0, 1, false},
		{"show_time", "显示时间", 1, 0, 1, true},
		{"show_countdown", "倒计时", 0, 0, 1, true},
	}},
	{"noisegate", "NoiseGateMeter", "NoiseGateMeter.py", 4, {
		{"open_db", "开启门限 (dB)", -30, -90, 0, false},
		{"close_db", "关闭门限 (dB)", -36, -90, 0, false},
		{"hold_ms", "保持 (ms)", 120, 0, 1000, false},
		{"window", "分析窗口 (ms)", 30, 5, 200, false},
	}},
	{"phase", "PhaseMeter", "PhaseMeter.py", 3, {
		{"window", "分析窗口 (ms)", 30, 5, 200, false},
		{"decay", "指针衰减", 0.82, 0, 1, false},
		{"scale", "指针幅度", 0.38, 0.05, 1, false},
	}},
	{"pitch", "PitchMeter", "PitchMeter.py", 4, {
		{"fmin", "音高下限 (Hz)", 80, 40, 300, false},
		{"fmax", "音高上限 (Hz)", 1000, 200, 2000, false},
		{"threshold", "置信阈值", 0.08, 0.01, 1, false},
		{"energy_gate", "能量门限 (dB)", -50, -90, 0, false},
	}},
	{"speaker", "SpeakerMeter", "SpeakerMeter.py", 2, {
		{"sub_max", "低频上限 (Hz)", 200, 60, 400, false},
		{"tweet_min", "高频起点 (Hz)", 4000, 1000, 12000, false},
	}},
	{"vibration", "VibrationMeter", "VibrationMeter.py", 5, {
		{"radius", "半径 (px)", 220, 60, 600, false},
		{"lowpass", "低通上限 (Hz)", 120, 40, 400, false},
		{"window", "分析窗口 (ms)", 50, 5, 200, false},
		{"release", "回落 (s)", 0.5, 0, 3, false},
		{"peak_hold", "峰值保持 (s)", 1.5, 0, 5, false},
	}},
};

/* ---------------- 音频与频谱 ---------------- */
const float DEF_RECT[MAX_MODS][4] = {
	{0.03f, 0.86f, 0.94f, 0.09f},   /* vu */
	{0.03f, 0.52f, 0.94f, 0.30f},   /* spec2d */
	{0.03f, 0.22f, 0.94f, 0.26f},   /* spec3d */
	{0.03f, 0.40f, 0.94f, 0.10f},   /* osc */
	{0.03f, 0.62f, 0.30f, 0.08f},   /* loud */
	{0.34f, 0.62f, 0.30f, 0.08f},   /* thrust */
	{0.03f, 0.05f, 0.94f, 0.06f},   /* title */
	{0.03f, 0.94f, 0.94f, 0.04f},   /* progress */
	{0.03f, 0.72f, 0.45f, 0.10f},   /* noisegate */
	{0.03f, 0.10f, 0.28f, 0.30f},   /* phase */
	{0.55f, 0.10f, 0.42f, 0.30f},   /* pitch */
	{0.55f, 0.72f, 0.42f, 0.10f},   /* speaker */
	{0.78f, 0.36f, 0.19f, 0.34f},   /* vibration */
};

/* —— 脚本 --image-add / --text-add 的对象层 —— */
#define PV_NOBJ 3
#define PV_KFMAX 12
#define PV_KF_PROPS 10
#define PV_KF_FIELDS 10

struct pv_kf {
	float t;             /* 秒 */
	int bez;             /* 1=贝塞尔段 */
	float cb[4];         /* cubic-bezier x1,y1,x2,y2 */
	int n;
	int f[PV_KF_PROPS];  /* 字段 id */
	float v[PV_KF_PROPS];
};

struct pv_obj {
	int kind;            /* 0 关 / 1 图像 / 2 文本 */
	char *path;          /* 图像绝对路径 */
	char *text;          /* 文本内容 */
	gs_texture_t *tex;
	char *tex_path;      /* 已加载贴图对应的路径（变了就重载） */
	float x, y, z;
	float scale, size, alpha, thick;
	float rot_x, rot_y, rot_z;   /* 对象自身三轴（obj-rot-x/y/z） */
	float box_w;                 /* 文本换行宽度 */
	int solid;                   /* 图像也做挤出 */
	int clip;                    /* 被柱条遮挡（默认） */
	int flt;                     /* 贴到最前，不参与遮挡 */
	char *name;                  /* 图层名（显示在层级总览里） */
	int layer;                   /* 层级：<0 柱条之后，>=0 柱条之前，越大越前 */
	/* 关键帧轨道（脚本 -kp/-kt/-ktp/-kcb/-k-*） */
	struct pv_kf kfv[PV_KFMAX];
	int nkf;
	float base[10];      /* 静态基线 x,y,z,scale,alpha,thick,size,rotx,roty,rotz */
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
	gs_texture_t *glyph[95];
	gs_texture_t *glyph_dim[95];
	gs_effect_t *poly;                  /* 顶点色多边形 effect（3D 频谱用） */
	float spec_hist[SPEC_HIST][BANDS];  /* 3D 频谱的纵深拖尾历史 */
	int spec_hist_pos;
	int spec_hist_cnt;
	float spec3d_t;
	float cur_ix, cur_iy, cur_iw, cur_ih, cur_cw, cur_ch;
	int cur_rot;
	gs_texture_t *white;
	gs_eparam_t *col;

	pthread_mutex_t lock;
	float pcm[FFT_N];
	int pcm_n;
	float rms_db, peak_db;
	float vu_db, vu_pk_db;      /* 指针 dB / 峰值保持 dB（脚本弹道） */
	float vu_level, vu_peak;
	float vu_hold;              /* 峰值保持线 */
	int hold_cnt;
	float thr_smooth;           /* 低频推力平滑 */
	bool gate_open;             /* 噪声门状态 */
	int gate_cnt;               /* 关门保持计数 */
	float phase_corr;           /* 相位相关度 -1..1 */
	float pitch_hz, pitch_conf; /* 音高与置信 */
	float vib_r;                /* 振动表当前幅度 */
	float vib_pk;               /* 振动表峰值（1.5s 保持） */
	float spk_sub_age[14], spk_sub_str[14];   /* 低音炮波纹环 */
	int spk_sub_n;
	float spk_tw_age[10], spk_tw_str[10];     /* 高音波纹环 */
	int spk_tw_n;
	float loud_db, loud_pk;	/* LUFS 指针与峰值 */
	float pitch_hist[512];	/* 音高历史（Hz，0=无） */
	int pitch_pos, pitch_cnt;
	float ng_since;			/* 噪声门切换后的秒数 */
	float bands[BANDS];
	int nb;                     /* 实际分带数（spec2d.bands） */
	uint32_t sr;                /* 实际采样率（来自音频回调） */
	int out_speakers;           /* 转发音频时用的声道布局（枚举值） */
	int out_format;             /* 转发音频时用的采样格式（枚举值） */
	uint32_t out_sr;
	double mp[MAX_MODS][32];    /* 各模块脚本参数值 */
	float wave[256];
	int wave_n;

	bool mod_on[MAX_MODS];
	int mod_rot[MAX_MODS];      /* 0=0° 1=90° 2=180° 3=270°（顺时针） */
	int mod_layer[MAX_MODS];    /* 模块叠放次序：越大越前，默认按索引 */
	float crop[MAX_MODS][4];    /* 裁剪比例：左/上/右/下，0~0.9 */
	bool clip_on;               /* 当前模块是否裁剪 */
	float clip[4];              /* 可见区 x,y,w,h（屏幕坐标） */
	float smooth;
	float rect[MAX_MODS][4]; /* x,y,w,h 归一化 */

	uint32_t width, height;

	struct pv_obj objs[MAX_OBJS];
};

/* 按 "模块id + 参数名" 取参数值，参数表顺序变了也不用改渲染代码 */
static double par(struct pyviz_data *d, const char *mid, const char *key)
{
	for (int i = 0; i < MAX_MODS; i++) {
		if (strcmp(MODS[i].id, mid)) continue;
		for (int q = 0; q < MODS[i].nparams && q < 32; q++)
			if (!strcmp(MODS[i].params[q].key, key))
				return d->mp[i][q];
		break;
	}
	return 0.0;
}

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
	float sr0 = d->sr ? (float)d->sr : 48000.0f;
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

	/* 指针弹道（对齐 VU_Meter.py apply_ballistics）：
	   上升瞬时跟随，下降按 dB/s 线性回落；峰值线以更慢速度回落。
	   release 是"回落 release_db 分贝所需秒数"。 */
	{
		float dt = FFT_N / sr0;
		float rel_s = (float)par(d, "vu", "release");
		float rel_db = (float)par(d, "vu", "release_db");
		float pkh_s = (float)par(d, "vu", "peak_release");
		if (rel_s < 0.05f) rel_s = 0.05f;
		if (rel_db < 1.0f) rel_db = 1.0f;
		if (pkh_s < 0.05f) pkh_s = 0.05f;
		float rel_step = rel_db * dt / rel_s;
		float pk_step = rel_db * dt / pkh_s;
		float tgt = d->rms_db;
		d->vu_db = (tgt > d->vu_db) ? tgt : d->vu_db - rel_step;
		if (d->vu_db < -120.0f) d->vu_db = -120.0f;
		d->vu_pk_db = (d->vu_db > d->vu_pk_db) ? d->vu_db : d->vu_pk_db - pk_step;
		if (d->vu_pk_db < -120.0f) d->vu_pk_db = -120.0f;
	}

	fft(re, im, FFT_N);

	/* 对数分带 20Hz - 上界（按真实采样率，避免 44.1k 素材整体偏移） */
	float sr = d->sr ? (float)d->sr : 48000.0f;
	float top = sr * 0.45f;
	if (top > 16000.0f) top = 16000.0f;
	if (top < 1000.0f) top = 1000.0f;
	int nb = d->nb > 0 ? d->nb : 32;
	if (nb > BANDS) nb = BANDS;
	float p_floor = (float)par(d, "spec2d", "db_min");   /* 下限电平 dB */
	float p_gain = (float)par(d, "spec2d", "db_max");    /* 上限电平 dB */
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
		float db = 20.0f * log10f(mx + 1e-9f);
		float span_db = p_gain - p_floor;
		if (span_db < 6.0f) span_db = 80.0f;
		float v = (db - p_floor) / span_db;
		if (v < 0) v = 0;
		if (v > 1) v = 1;
		if (!(v >= 0.0f) || v > 1.0f)
			v = 0.0f;   /* 挡掉 NaN/Inf，避免污染 3D 顶点 */
		d->bands[b] = d->bands[b] * 0.7f + v * 0.3f;
	}

	/* --- 3D 频谱纵深拖尾：把当前帧频谱压入环形历史 --- */
	d->spec_hist_pos = (d->spec_hist_pos + 1) % SPEC_HIST;
	if (d->spec_hist_cnt < SPEC_HIST)
		d->spec_hist_cnt++;
	memcpy(d->spec_hist[d->spec_hist_pos], d->bands, sizeof(float) * (size_t)nb);

	/* --- 噪声门：open/close 滞回 + hold --- */
	{
		float open_db = (float)par(d, "noisegate", "open_db");
		float close_db = (float)par(d, "noisegate", "close_db");
		if (close_db > open_db) close_db = open_db - 1.0f;
		int hold_fr = (int)((float)par(d, "noisegate", "hold_ms") / 1000.0f * 60.0f);
		if (!d->gate_open) {
			if (d->rms_db > open_db) {
				d->gate_open = true;
				d->gate_cnt = 0;
			}
		} else if (d->rms_db < close_db) {
			if (++d->gate_cnt > hold_fr) d->gate_open = false;
		} else {
			d->gate_cnt = 0;
		}
	}

	/* --- 相位相关度：相邻样本归一化相关（-1..1） --- */
	{
		float xy = 0.0f, xx = 0.0f, yy = 0.0f;
		for (int i = 1; i < FFT_N; i++) {
			xy += d->pcm[i] * d->pcm[i - 1];
			xx += d->pcm[i] * d->pcm[i];
			yy += d->pcm[i - 1] * d->pcm[i - 1];
		}
		float den = sqrtf(xx * yy);
		float c = den > 1e-12f ? xy / den : 0.0f;
		float decay = (float)par(d, "phase", "decay");
		if (decay < 0.0f) decay = 0.0f;
		if (decay > 0.95f) decay = 0.95f;
		d->phase_corr = d->phase_corr * decay + c * (1.0f - decay);
	}

	/* --- 音高：4× 降采样自相关，取归一化相关最大滞后 --- */
	{
		int nd = FFT_N / 4;
		float ds[FFT_N / 4];
		for (int i = 0; i < nd; i++) ds[i] = d->pcm[i * 4];
		int srq = (int)(sr * 0.25f);
		int fmin = (int)par(d, "pitch", "fmin");
		int fmax = (int)par(d, "pitch", "fmax");
		if (fmin < 40) fmin = 40;
		if (fmax > srq / 2) fmax = srq / 2;
		int lmin = srq / (fmax > 1 ? fmax : 1);
		int lmax = srq / (fmin > 1 ? fmin : 1);
		if (lmin < 2) lmin = 2;
		if (lmax > nd / 2) lmax = nd / 2;
		float e0 = 0.0f;
		for (int i = 0; i < nd; i++) e0 += ds[i] * ds[i];
		float best = 0.0f;
		int bl = 0;
		for (int lag = lmin; lag <= lmax; lag++) {
			float xy = 0.0f, e1 = 0.0f;
			int n = nd - lag;
			for (int i = 0; i < n; i++) {
				xy += ds[i] * ds[i + lag];
				e1 += ds[i + lag] * ds[i + lag];
			}
			float den = sqrtf(e0 * e1);
			float r = den > 1e-12f ? xy / den : 0.0f;
			if (r > best) {
				best = r;
				bl = lag;
			}
		}
		float thr = (float)par(d, "pitch", "threshold");
		if (thr < 0.01f) thr = 0.01f;
		if (bl > 0 && best > thr && d->rms_db > (float)par(d, "pitch", "energy_gate")) {
			d->pitch_hz = (float)srq / (float)bl;
			d->pitch_conf = best;
		} else {
			d->pitch_conf *= 0.85f;
			if (d->pitch_conf < 0.02f) d->pitch_conf = 0.0f;
		}
	}

	/* --- 振动表：低于 lowpass 的能量 --- */
	{
		float lpf = (float)par(d, "vibration", "lowpass");
		if (lpf <= 0.0f) lpf = 120.0f;
		float e = 0.0f, cnt2 = 0.0f;
		for (int b = 0; b < nb; b++) {
			float f1 = 20.0f * powf(top / 20.0f, (float)(b + 1) / (float)nb);
			if (f1 <= lpf) {
				e += d->bands[b];
				cnt2 += 1.0f;
			}
		}
		if (cnt2 > 0.0f) e /= cnt2;
		/* 脚本 norm = clip((db+50)/50, 0, 1) */
		float en = (e + 50.0f) / 50.0f;
		if (en < 0.0f)
			en = 0.0f;
		if (en > 1.0f)
			en = 1.0f;
		float relv = (float)par(d, "vibration", "release");
		float k = 0.18f - 0.04f * relv;
		if (k < 0.03f)
			k = 0.03f;
		if (k > 0.3f)
			k = 0.3f;
		d->vib_r += (en - d->vib_r) * k;
		/* 峰值保持 peak_hold(秒) */
		float holdv = (float)par(d, "vibration", "peak_hold");
		if (holdv < 0.1f)
			holdv = 1.5f;
		float pd = 1.0f / (holdv * 30.0f);
		if (d->vib_r >= d->vib_pk)
			d->vib_pk = d->vib_r;
		else {
			d->vib_pk -= pd;
			if (d->vib_pk < d->vib_r)
				d->vib_pk = d->vib_r;
		}
	}

	/* --- 音高历史（PitchMeter 曲线） --- */
	d->pitch_hist[d->pitch_pos] = d->pitch_conf > 0.05f ? d->pitch_hz : 0.0f;
	d->pitch_pos = (d->pitch_pos + 1) % 512;
	if (d->pitch_cnt < 512)
		d->pitch_cnt++;

	/* --- 噪声门切换计时（指示灯呼吸用） --- */
	{
		static bool prev_open = false;
		if (d->gate_open != prev_open) {
			d->ng_since = 0.0f;
			prev_open = d->gate_open;
		} else {
			d->ng_since += (float)FFT_N / (d->sr ? (float)d->sr : 48000.0f);
		}
	}

	pthread_mutex_unlock(&d->lock);
}

static void on_audio(void *param, obs_source_t *src, const struct audio_data *audio, bool muted)
{
	struct pyviz_data *d = (struct pyviz_data *)param;
	(void)src;
	if (!d || !audio || !audio->data[0]) return;

	/* 把内嵌媒体源解出的 PCM 转发给 pyviz 自身：
	   这样混音器里就有"媒体源(高级)"的音频轨道，可单独调音量/静音/监听 */
	if (d->source) {
		if (d->out_sr == 0) {
			audio_t *at0 = obs_get_audio();
			const struct audio_output_info *ai0 =
				at0 ? audio_output_get_info(at0) : NULL;
			if (ai0) {
				d->out_speakers = (int)ai0->speakers;
				d->out_format = (int)ai0->format;
				d->out_sr = ai0->samples_per_sec;
			} else {
				d->out_speakers = SPEAKERS_STEREO;
				d->out_format = AUDIO_FORMAT_FLOAT_PLANAR;
				d->out_sr = 48000;
			}
		}
		struct obs_source_audio oa;
		memset(&oa, 0, sizeof oa);
		for (int pi = 0; pi < MAX_AV_PLANES; pi++)
			oa.data[pi] = audio->data[pi];
		oa.frames = audio->frames;
		oa.timestamp = audio->timestamp;
		oa.speakers = (enum speaker_layout)d->out_speakers;
		oa.format = (enum audio_format)d->out_format;
		oa.samples_per_sec = d->out_sr;
		obs_source_output_audio(d->source, &oa);
	}
	if (muted) return;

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

/* ---------- 16x16 点阵字体（DejaVuSansMono 派生） ---------- */
static gs_texture_t *make_glyph(int idx, uint8_t v)
{
	const unsigned short *bits = FONT_BITS[idx];
	uint8_t px[16 * 16 * 4];
	memset(px, 0, sizeof(px));
	for (int yy = 0; yy < 16; yy++) {
		unsigned short m = bits[yy];
		for (int xx = 0; xx < 16; xx++) {
			if (!(m & (1u << xx)))
				continue;
			uint8_t *q = px + (yy * 16 + xx) * 4;
			q[0] = q[1] = q[2] = v;
			q[3] = 255;
		}
	}
	const uint8_t *data[1] = {px};
	return gs_texture_create(16, 16, GS_RGBA, 1, data, 0);
}

/* align: 0 左对齐 1 居中 2 右对齐 */
static void draw_text(struct pyviz_data *d, const char *s, float px, float py,
		      float size, int gray, int align)
{
	if (!d || !s || !*s)
		return;
	float adv = size * 0.62f;
	float qw = adv * 1.78f;
	float qh = size * 1.16f;
	float total = (float)strlen(s) * adv;
	float x0 = px;
	if (align == 1)
		x0 -= total * 0.5f;
	else if (align == 2)
		x0 -= total;
	for (const char *q = s; *q; q++) {
		int idx = (int)(unsigned char)*q - 32;
		if (idx < 0 || idx >= 95) {
			x0 += adv;
			continue;
		}
		gs_texture_t **slot = gray ? &d->glyph_dim[idx] : &d->glyph[idx];
		if (!*slot)
			*slot = make_glyph(idx, gray ? 205 : 255); /* 惰性建：create 阶段图形上下文未必可用 */
		if (*slot) {
			gs_effect_t *be = obs_get_base_effect(OBS_EFFECT_DEFAULT);
			gs_eparam_t *img = gs_effect_get_param_by_name(be, "image");
			gs_eparam_t *mul = gs_effect_get_param_by_name(be, "color");
			if (img) gs_effect_set_texture(img, *slot);
			if (mul) {
				struct vec4 c4 = {1.0f, 1.0f, 1.0f, 1.0f};
				gs_effect_set_vec4(mul, &c4);
			}
			gs_technique_t *dt = gs_effect_get_technique(be, "Draw");
			if (dt) {
				gs_matrix_push();
				gs_matrix_translate3f(x0, py, 0.0f);
				gs_technique_begin(dt);
				gs_technique_begin_pass(dt, 0);
				gs_draw_sprite(*slot, 0, (int)qw, (int)qh);
				gs_technique_end_pass(dt);
				gs_technique_end(dt);
				gs_matrix_pop();
			}
		}
		x0 += adv;
	}
}

/* VU 电平条配色（脚本 VU_Meter.py 的 COLOR_STOPS，按 dB 插值） */
static void vu_color(float db, float *r, float *g, float *b)
{
	static const float xs[8] = {-60.f, -40.f, -22.f, -12.f, -6.f, -2.f, 0.f, 6.f};
	static const float cs[8][3] = {{16, 70, 45},   {20, 160, 80},  {90, 215, 70},
				       {190, 225, 55}, {250, 205, 40}, {255, 135, 25},
				       {255, 70, 45},  {255, 45, 45}};
	int i = 0;
	while (i < 6 && db > xs[i + 1])
		i++;
	float t = (db - xs[i]) / (xs[i + 1] - xs[i]);
	if (t < 0) t = 0;
	if (t > 1) t = 1;
	*r = (cs[i][0] + (cs[i + 1][0] - cs[i][0]) * t) / 255.f;
	*g = (cs[i][1] + (cs[i + 1][1] - cs[i][1]) * t) / 255.f;
	*b = (cs[i][2] + (cs[i + 1][2] - cs[i][2]) * t) / 255.f;
}

/* 频谱配色（Spectrum_2d.py 的 COLOR_STOPS） */
static void sp_color(float db, float *r, float *g, float *b)
{
	static const float xs[7] = {-80.f, -55.f, -35.f, -22.f, -14.f, -6.f, -1.f};
	static const float cs[7][3] = {{10, 30, 80},  {20, 90, 190},  {40, 170, 220},
				       {70, 220, 160}, {200, 230, 60}, {255, 170, 40},
				       {255, 70, 60}};
	int i = 0;
	while (i < 5 && db > xs[i + 1])
		i++;
	float t = (db - xs[i]) / (xs[i + 1] - xs[i]);
	if (t < 0) t = 0;
	if (t > 1) t = 1;
	*r = (cs[i][0] + (cs[i + 1][0] - cs[i][0]) * t) / 255.f;
	*g = (cs[i][1] + (cs[i + 1][1] - cs[i][1]) * t) / 255.f;
	*b = (cs[i][2] + (cs[i + 1][2] - cs[i][2]) * t) / 255.f;
}

static void render_vu(struct pyviz_data *d, float x, float y, float w, float h,
		      float lvl, float pk)
{
	/* 边距按脚本比例（max() 只是防止极小画面的下限，这里下限收到 2px，
	   否则模块被摆成扁条时 mt+mb 会吃光高度） */
	float mx = fmaxf(2.0f, w * 0.075f);
	float mt = fmaxf(2.0f, h * 0.06f);
	float mb = fmaxf(2.0f, h * 0.075f);
	float gap = fmaxf(2.0f, w * 0.028f);
	int nch = 2;
	float bh = h - mt - mb;
	if (bh < 4.0f)
		bh = 4.0f;
	float avail = w - 2.0f * mx - gap * (float)(nch - 1);
	float bw = avail / (float)nch;
	if (bw < 6.0f)
		bw = 6.0f;

	float dbmin = (float)par(d, "vu", "db_min");
	float dbmax = (float)par(d, "vu", "db_max");
	if (dbmax - dbmin < 6.0f) {
		dbmin = -54.0f;
		dbmax = 6.0f;
	}
	int seg = (int)par(d, "vu", "seg");
	if (seg < 2)
		seg = 8;
	bool legend = par(d, "vu", "legend") > 0.5f;

	draw_rect(d, x, y, w, h, 13 / 255.f, 14 / 255.f, 18 / 255.f, 1.0f);

	int rows = (int)bh;
	int fill = (int)(lvl * (float)rows + 0.5f);
	float span = dbmax - dbmin;
	float fsz = fmaxf(12.0f, h * 0.026f);
	float pky = y + mt + bh - pk * bh;

	for (int c = 0; c < nch; c++) {
		float bx = x + mx + (float)c * (bw + gap);
		/* 脚本 VU_Meter.py：逐行取渐变 → 每个 8px 分格的网格线整行压暗 0.22，
		   未点亮区整体 ×0.09；不再按块取色（那样会有明显色阶断层） */
		for (int row = 0; row < rows; row++) {
			float frac = rows > 1 ? (float)(rows - 1 - row) / (float)(rows - 1) : 0.0f;
			float r, g, b;
			vu_color(dbmin + frac * span, &r, &g, &b);
			bool lit = (rows - 1 - row) < fill;
			float m = lit ? 1.0f : 0.09f;
			if (((int)(bh - 1.0f - (float)row) % seg) == 0 && (int)bh - 1 - row >= 0)
				m *= 0.22f;
			draw_rect(d, bx, y + mt + (float)row, bw, 1.0f, r * m, g * m, b * m,
				  1.0f);
		}
		if (legend) {
			char buf[16];
			float pdb = dbmin + pk * span;
			snprintf(buf, sizeof(buf), "%+.1f", pdb);
			float ty = pky - 3.0f - fsz - 4.0f;
			if (ty < y + mt)
				ty = pky + 5.0f;
			draw_text(d, buf, bx + bw * 0.5f, ty, fsz, 0, 1);
		}
		if (pk > 0.002f) {
			float py = pky;
			if (py < y + mt)
				py = y + mt;
			if (py > y + mt + bh - 3.0f)
				py = y + mt + bh - 3.0f;
			draw_rect(d, bx, py, bw, 3.0f, 1.0f, 1.0f, 1.0f, 1.0f);
		}
	}
}

/* 2D 频谱：LOG 分带 LED 竖条 + 参考网格（对齐 Spectrum_2d.py） */
static void render_spectrum(struct pyviz_data *d, float x, float y, float w, float h)
{
	float mx = fmaxf(16.0f, w * 0.03f);
	float mt = fmaxf(30.0f, h * 0.05f);
	float mb = fmaxf(40.0f, h * 0.06f);
	float gap = 2.0f;
	int nb = (int)par(d, "spec2d", "bands");
	if (nb < 4)
		nb = 64;
	if (nb > BANDS)
		nb = BANDS;
	float bh = h - mt - mb;
	if (bh < 8.0f)
		bh = 8.0f;
	float avail = w - 2.0f * mx - gap * (float)(nb - 1);
	float bw = avail / (float)nb;
	if (bw < 2.0f)
		bw = 2.0f;
	float dbmin = (float)par(d, "spec2d", "db_min");
	float dbmax = (float)par(d, "spec2d", "db_max");
	if (dbmax - dbmin < 6.0f) {
		dbmin = -80.0f;
		dbmax = 0.0f;
	}
	int seg = (int)par(d, "spec2d", "seg");
	if (seg < 1)
		seg = 6;

	draw_rect(d, x, y, w, h, 8 / 255.f, 8 / 255.f, 14 / 255.f, 1.0f);
	for (int gi = 1; gi < 5; gi++)
		draw_rect(d, x + mx, y + mt + bh * (float)gi / 5.0f, w - 2.0f * mx,
			  1.0f, 30 / 255.f, 32 / 255.f, 44 / 255.f, 1.0f);

	int rows = (int)bh;
	int live = d->nb > 0 ? d->nb : nb;
	for (int i = 0; i < nb; i++) {
		float v = (i < live) ? d->bands[i] : 0.0f;
		float bx = x + mx + (float)i * (bw + gap);
		int fill = (int)(v * (float)rows + 0.5f);
		for (int row = rows - 1; row >= 0; row -= seg) {
			int hs = seg;
			if (row - hs + 1 < 0)
				hs = row + 1;
			float yb = y + mt + (float)(row - hs + 1);
			float frac = (float)(rows - 1 - row) / (float)(rows - 1);
			float r, g, b;
			sp_color(dbmin + frac * (dbmax - dbmin), &r, &g, &b);
			bool lit = (rows - 1 - row) < fill;
			float m = lit ? 1.0f : 0.10f;
			draw_rect(d, bx, yb, bw, (float)hs, r * m, g * m, b * m, 1.0f);
			if (hs > 2)
				draw_rect(d, bx, yb + (float)hs - 1.0f, bw, 1.0f,
					  r * 0.25f * m, g * 0.25f * m, b * 0.25f * m, 1.0f);
		}
	}
}

/* 频谱刻度（spec2d.legend） */
static void render_legend(struct pyviz_data *d, float x, float y, float w, float h)
{
	float p_lo = (float)par(d, "spec2d", "db_min");
	float p_hi = (float)par(d, "spec2d", "db_max");
	float span = p_hi - p_lo;
	if (span < 1.0f) span = 80.0f;
	const float marks[3] = {-60.0f, -30.0f, -10.0f};
	for (int i = 0; i < 3; i++) {
		float v = (marks[i] - p_lo) / span;
		if (v <= 0.02f || v >= 0.98f) continue;
		draw_rect(d, x, y + h * (1.0f - v), w, 1.0f, 0.5f, 0.62f, 0.8f, 0.55f);
	}
}

/* HSV(h,1,1) → RGB，对应脚本 hue_to_rgb */
static void hue_rgb(float hv, float *r, float *g, float *b)
{
	hv -= floorf(hv);
	int i = (int)(hv * 6.0f);
	float f = hv * 6.0f - (float)i;
	float q = 1.0f - f;
	switch (i % 6) {
	case 0: *r = 1; *g = f; *b = 0; break;
	case 1: *r = q; *g = 1; *b = 0; break;
	case 2: *r = 0; *g = 1; *b = f; break;
	case 3: *r = 0; *g = q; *b = 1; break;
	case 4: *r = f; *g = 0; *b = 1; break;
	default: *r = 1; *g = 0; *b = q; break;
	}
}

/* 模块局部坐标 → 画布 NDC（复刻渲染循环的矩阵语义，rot 时绕内框中心旋转） */
static void mod_to_canvas(struct pyviz_data *d, float lx, float ly, float *ox, float *oy)
{
	float px, py;
	if (!d->cur_rot) {
		px = d->cur_ix + lx;
		py = d->cur_iy + ly;
	} else {
		float ang = -(float)d->cur_rot * (float)M_PI * 0.5f;
		float ca = cosf(ang), sa = sinf(ang);
		float qx = lx - d->cur_cw * 0.5f;
		float qy = ly - d->cur_ch * 0.5f;
		px = d->cur_ix + d->cur_iw * 0.5f + qx * ca - qy * sa;
		py = d->cur_iy + d->cur_ih * 0.5f + qx * sa + qy * ca;
	}
	/* 顶点缓冲的 ViewProj 就是 OBS 的画布正交投影，输入取画布像素坐标 */
	*ox = px;
	*oy = py;
}

/* 脚本 project()：欧拉 X→Y→Z + yaw + pitch + 透视 */
static void p3d_project2(float x, float y, float z, float W, float H, float yaw,
			  const float *cf, float *sx, float *sy, float *dp)
{
	float x_span = cf[0], depth = cf[1], kx = cf[2], ky = cf[3];
	float y_off = cf[4], persp = cf[5], pitch_d = cf[6], yaw_off = cf[7];
	float rot_x = cf[8], rot_y = cf[9], rot_z = cf[10];

	float wx = x * x_span;
	float wy = (y - 0.5f) * depth;
	float wz = z;

	/* 脚本 project() 的静态三轴云台旋转，欧拉顺序 X → Y → Z */
	if (rot_x != 0.0f) {
		float ax = rot_x * (float)M_PI / 180.0f;
		float cx = cosf(ax), sx = sinf(ax);
		float ry = wy * cx - wz * sx;
		float rz = wy * sx + wz * cx;
		wy = ry; wz = rz;
	}
	if (rot_y != 0.0f) {
		float ay = rot_y * (float)M_PI / 180.0f;
		float cy = cosf(ay), sy = sinf(ay);
		float rx = wx * cy + wz * sy;
		float rz = -wx * sy + wz * cy;
		wx = rx; wz = rz;
	}
	if (rot_z != 0.0f) {
		float az = rot_z * (float)M_PI / 180.0f;
		float cz = cosf(az), sz = sinf(az);
		float rx = wx * cz - wy * sz;
		float ry = wx * sz + wy * cz;
		wx = rx; wy = ry;
	}

	float yaw_total = yaw + yaw_off * (float)M_PI / 180.0f;
	float ca = cosf(yaw_total), sa = sinf(yaw_total);
	float rx = wx * ca - wy * sa;
	float ry = wx * sa + wy * ca;
	float rz = wz;

	float pitch = pitch_d * (float)M_PI / 180.0f;
	float cp = cosf(pitch), sp = sinf(pitch);
	float scr_y = -rz * cp - ry * sp;
	float dep = ry * cp - rz * sp;
	float pers = 1.0f / (1.0f + dep * persp);

	*sx = W * 0.5f + rx * W * kx * pers;
	*sy = H * y_off + scr_y * H * ky * pers;
	*dp = dep;
}

/* 脚本 _grad_t：把平面坐标映射到渐变进度 t∈[0,1] */
static float p3d_grad_t(int gt, float x, float yn)
{
	if (gt == 1)
		return (x + 1.0f) * 0.5f;
	if (gt == 2) {
		float r = sqrtf(x * x + yn * yn) * 0.7071068f;
		return r > 1.0f ? 1.0f : r;
	}
	if (gt == 3)
		return fabsf(x) > 1.0f ? 1.0f : fabsf(x);
	if (gt == 4) {
		float dd = (fabsf(x) + fabsf(yn)) * 0.5f;
		return dd > 1.0f ? 1.0f : dd;
	}
	return atan2f(yn, x) / (2.0f * (float)M_PI);
}

static void pv_begin(void);
static void pv_flush(struct pyviz_data *d);

static void poly_quad(struct pyviz_data *d, float *q, float r, float g, float b);

/* 落一批顶点（超过顶点上限前分批，避免 65535 溢出） */
static void p3d_emit(struct pyviz_data *d, int *vc)
{
	gs_vertbuffer_t *vb = gs_render_save();
	if (vb) {
		gs_technique_t *tech = gs_effect_get_technique(d->poly, "Poly");
		if (tech && gs_technique_begin(tech)) {
			if (gs_technique_begin_pass(tech, 0)) {
				gs_load_vertexbuffer(vb);
				gs_draw(GS_TRIS, 0, 0);
				gs_technique_end_pass(tech);
			}
			gs_technique_end(tech);
		}
		gs_vertexbuffer_destroy(vb);
	}
	gs_render_start(true);
	*vc = 0;
}

/* 1px 级细线：用两条三角拼成带宽度的线段 */
static void p3d_seg(struct pyviz_data *d, float x0, float y0, float x1, float y1,
		    float r, float g, float b, int *vc)
{
	float nx = y1 - y0, ny = x0 - x1;
	float len = sqrtf(nx * nx + ny * ny);
	if (len < 1e-4f)
		return;
	float hw = 0.6f / len;
	float quad[8] = {x0 + nx * hw, y0 + ny * hw, x1 + nx * hw, y1 + ny * hw,
			 x1 - nx * hw, y1 - ny * hw, x0 - nx * hw, y0 - ny * hw};
	poly_quad(d, quad, r, g, b);
	*vc += 6;
}

/* 四边形 → 两个三角形（顶点色：gs_color4v 在 libobs 里是空实现，必须用 gs_color） */
static void poly_quad(struct pyviz_data *d, float *pts, float r, float g, float b)
{
	float vx[6], vy[6];
	mod_to_canvas(d, pts[0], pts[1], &vx[0], &vy[0]);
	mod_to_canvas(d, pts[2], pts[3], &vx[1], &vy[1]);
	mod_to_canvas(d, pts[4], pts[5], &vx[2], &vy[2]);
	mod_to_canvas(d, pts[6], pts[7], &vx[3], &vy[3]);
	vx[4] = vx[0]; vy[4] = vy[0];
	vx[5] = vx[1]; vy[5] = vy[1];

	uint32_t cr = (uint32_t)(r > 1 ? 255 : (r < 0 ? 0 : r * 255.0f));
	uint32_t cg = (uint32_t)(g > 1 ? 255 : (g < 0 ? 0 : g * 255.0f));
	uint32_t cb = (uint32_t)(b > 1 ? 255 : (b < 0 ? 0 : b * 255.0f));
	uint32_t color = 0xFF000000u | (cb << 16) | (cg << 8) | cr;

	for (int i = 0; i < 6; i++) {
		gs_color(color);
		gs_texcoord(0.0f, 0.0f, 0);
		gs_vertex3f(vx[i], vy[i], 0.0f);
	}
}

/* ---------------- 2D 矢量图元：复用 poly.effect 顶点色管线 ---------------- */
static uint32_t pv_c3(float r, float g, float b)
{
	int ir = (int)(r * 255.0f + 0.5f), ig = (int)(g * 255.0f + 0.5f),
	    ib = (int)(b * 255.0f + 0.5f);
	if (ir < 0) ir = 0;
	if (ir > 255) ir = 255;
	if (ig < 0) ig = 0;
	if (ig > 255) ig = 255;
	if (ib < 0) ib = 0;
	if (ib > 255) ib = 255;
	return 0xFF000000u | ((uint32_t)ib << 16) | ((uint32_t)ig << 8) | (uint32_t)ir;
}
static uint32_t pv_c3a(float r, float g, float b, float a)
{
	uint32_t c = pv_c3(r, g, b);
	int ia = (int)(a * 255.0f + 0.5f);
	if (ia < 0) ia = 0;
	if (ia > 255) ia = 255;
	return (c & 0x00FFFFFFu) | ((uint32_t)ia << 24);
}
static void pv_begin(void) { gs_render_start(true); }
static void pv_flush(struct pyviz_data *d)
{
	gs_vertbuffer_t *vb = gs_render_save();
	if (!vb)
		return;
	if (d->poly) {
		gs_technique_t *t = gs_effect_get_technique(d->poly, "Poly");
		if (t) {
			gs_technique_begin(t);
			gs_technique_begin_pass(t, 0);
			gs_load_vertexbuffer(vb);
			gs_draw(GS_TRIS, 0, 0);
			gs_technique_end_pass(t);
			gs_technique_end(t);
		}
	}
	gs_vertexbuffer_destroy(vb);
}
static void pv_tri(struct pyviz_data *d, float x0, float y0, float x1, float y1,
		   float x2, float y2, uint32_t c)
{
	float px, py;
	mod_to_canvas(d, x0, y0, &px, &py);
	gs_color(c); gs_texcoord(0.0f, 0.0f, 0); gs_vertex3f(px, py, 0.0f);
	mod_to_canvas(d, x1, y1, &px, &py);
	gs_color(c); gs_texcoord(0.0f, 0.0f, 0); gs_vertex3f(px, py, 0.0f);
	mod_to_canvas(d, x2, y2, &px, &py);
	gs_color(c); gs_texcoord(0.0f, 0.0f, 0); gs_vertex3f(px, py, 0.0f);
}
static void pv_rect2(struct pyviz_data *d, float x0, float y0, float x1, float y1, uint32_t c)
{
	pv_tri(d, x0, y0, x1, y0, x1, y1, c);
	pv_tri(d, x0, y0, x1, y1, x0, y1, c);
}
static void pv_disc(struct pyviz_data *d, float cx, float cy, float r, uint32_t c, int seg)
{
	if (seg < 10) seg = 28;
	for (int i = 0; i < seg; i++) {
		float a0 = 2.0f * (float)M_PI * (float)i / (float)seg;
		float a1 = 2.0f * (float)M_PI * (float)(i + 1) / (float)seg;
		pv_tri(d, cx, cy, cx + cosf(a0) * r, cy + sinf(a0) * r,
		       cx + cosf(a1) * r, cy + sinf(a1) * r, c);
	}
}
static void pv_band(struct pyviz_data *d, float cx, float cy, float r0, float r1,
		     float a0, float a1, uint32_t c, int seg)
{
	if (seg < 8) seg = 28;
	for (int i = 0; i < seg; i++) {
		float b0 = a0 + (a1 - a0) * (float)i / (float)seg;
		float b1 = a0 + (a1 - a0) * (float)(i + 1) / (float)seg;
		float c0 = cosf(b0), s0 = sinf(b0), c1 = cosf(b1), s1 = sinf(b1);
		pv_tri(d, cx + c0 * r0, cy + s0 * r0, cx + c0 * r1, cy + s0 * r1,
		       cx + c1 * r1, cy + s1 * r1, c);
		pv_tri(d, cx + c0 * r0, cy + s0 * r0, cx + c1 * r1, cy + s1 * r1,
		       cx + c1 * r0, cy + s1 * r0, c);
	}
}
static void pv_line(struct pyviz_data *d, float x0, float y0, float x1, float y1,
		     float wd, uint32_t c)
{
	float dx = x1 - x0, dy = y1 - y0;
	float L = sqrtf(dx * dx + dy * dy);
	if (L < 0.0001f) return;
	float nx = -dy / L * wd * 0.5f, ny = dx / L * wd * 0.5f;
	pv_tri(d, x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, c);
	pv_tri(d, x0 + nx, y0 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny, c);
}
/* 圆角矩形（脚本 rounded_rectangle 等价） */
static void pv_rrect(struct pyviz_data *d, float x, float y, float w, float h, float r, uint32_t c)
{
	if (r > h * 0.5f) r = h * 0.5f;
	if (r > w * 0.5f) r = w * 0.5f;
	if (r < 1.0f) {
		pv_rect2(d, x, y, x + w, y + h, c);
		return;
	}
	pv_rect2(d, x + r, y, x + w - r, y + h, c);
	pv_rect2(d, x, y + r, x + w, y + h - r, c);
	pv_band(d, x + r, y + r, 0.0f, r, (float)M_PI, (float)M_PI * 1.5f, c, 10);
	pv_band(d, x + w - r, y + r, 0.0f, r, (float)M_PI * 1.5f, (float)M_PI * 2.0f, c, 10);
	pv_band(d, x + w - r, y + h - r, 0.0f, r, 0.0f, (float)M_PI * 0.5f, c, 10);
	pv_band(d, x + r, y + h - r, 0.0f, r, (float)M_PI * 0.5f, (float)M_PI, c, 10);
}


/* ---------------- 对象层（脚本 --image-add / --text-add） ---------------- */

static void pv_tex_quad(struct pyviz_data *d, gs_texture_t *tex, const float *q,
			float alpha)
{
	(void)d;
	if (!tex)
		return;
	gs_effect_t *e = obs_get_base_effect(OBS_EFFECT_DEFAULT);
	if (!e)
		return;
	gs_eparam_t *pimg = gs_effect_get_param_by_name(e, "image");
	gs_eparam_t *pcol = gs_effect_get_param_by_name(e, "color");
	gs_technique_t *tech = gs_effect_get_technique(e, "Draw");
	if (!tech || !gs_technique_begin(tech))
		return;
	if (pimg)
		gs_effect_set_texture(pimg, tex);
	if (pcol) {
		struct vec4 c;
		vec4_set(&c, 1.0f, 1.0f, 1.0f, alpha);
		gs_effect_set_vec4(pcol, &c);
	}
	if (gs_technique_begin_pass(tech, 0)) {
		gs_render_start(true);
		for (int k = 0; k < 4; k++) {
			gs_texcoord((k == 1 || k == 2) ? 1.0f : 0.0f,
				    (k >= 2) ? 1.0f : 0.0f, 0);
			gs_vertex2f(q[k * 2], q[k * 2 + 1]);
		}
		gs_render_stop(GS_TRIS);
		gs_technique_end_pass(tech);
	}
	gs_technique_end(tech);
}

static int pv_kf_field(const char *s, size_t len)
{
	if (!strncmp(s, "rot-x", len)) return 7;
	if (!strncmp(s, "rot-y", len)) return 8;
	if (!strncmp(s, "rot-z", len)) return 9;
	if (!strncmp(s, "x", len)) return 0;
	if (!strncmp(s, "y", len)) return 1;
	if (!strncmp(s, "z", len)) return 2;
	if (!strncmp(s, "scale", len)) return 3;
	if (!strncmp(s, "alpha", len)) return 4;
	if (!strncmp(s, "thick", len) || !strncmp(s, "thickness", len)) return 5;
	if (!strncmp(s, "size", len)) return 6;
	return -1;
}

/* 解析关键帧文本：每行 "<秒> <l|b:x1,y1,x2,y2> x=..,y=..,rot-z=.." */
static void obj_parse_keys(struct pv_obj *o, const char *txt)
{
	o->nkf = 0;
	if (!txt || !*txt)
		return;
	const char *p = txt;
	while (*p && o->nkf < PV_KFMAX) {
		while (*p == '\n' || *p == '\r' || *p == ' ' || *p == '\t') p++;
		if (!*p) break;
		float t = 0.0f;
		char *end = NULL;
		t = strtof(p, &end);
		if (end == p) { while (*p && *p != '\n') p++; continue; }
		p = end;
		while (*p == ' ' || *p == '\t') p++;
		struct pv_kf *k = &o->kfv[o->nkf];
		k->n = 0;
		k->bez = 0;
		k->t = t;
		k->cb[0] = 0.25f; k->cb[1] = 0.1f; k->cb[2] = 0.25f; k->cb[3] = 1.0f;
		if (*p == 'b') {
			k->bez = 1;
			p++;
			if (*p == ':') {
				p++;
				for (int c = 0; c < 4; c++) {
					char *e2 = NULL;
					float val = strtof(p, &e2);
					if (e2 == p) break;
					k->cb[c] = val;
					p = e2;
					while (*p == ' ') p++;
					if (*p == ',') p++;
				}
			}
		} else {
			while (*p && *p != ' ' && *p != '\t' && *p != '\n') p++;
		}
		while (*p == ' ' || *p == '\t') p++;
		/* 属性组 */
		while (*p && *p != '\n' && k->n < PV_KF_PROPS) {
			while (*p == ' ' || *p == ',') p++;
			const char *nm = p;
			while (*p && *p != '=' && *p != ',' && *p != '\n' && *p != ' ') p++;
			size_t nl = (size_t)(p - nm);
			if (*p != '=') { while (*p && *p != ',' && *p != '\n') p++; continue; }
			p++;
			char *e3 = NULL;
			float val = strtof(p, &e3);
			if (e3 == p) { while (*p && *p != ',' && *p != '\n') p++; continue; }
			p = e3;
			int id = pv_kf_field(nm, nl);
			if (id >= 0) {
				k->f[k->n] = id;
				k->v[k->n] = val;
				k->n++;
			}
		}
		o->nkf++;
	}
	/* 按时间排序（插入排序，最多 12 帧） */
	for (int a = 1; a < o->nkf; a++) {
		struct pv_kf tmp = o->kfv[a];
		int b = a - 1;
		while (b >= 0 && o->kfv[b].t > tmp.t) {
			o->kfv[b + 1] = o->kfv[b];
			b--;
		}
		o->kfv[b + 1] = tmp;
	}
}

static float pv_bez_cubic(float u, const float *cb)
{
	float lo = 0.0f, hi = 1.0f, t = 0.0f;
	if (u <= 0.0f) return 0.0f;
	if (u >= 1.0f) return 1.0f;
	for (int i = 0; i < 24; i++) {
		t = (lo + hi) * 0.5f;
		float x = 3.0f * (1.0f - t) * (1.0f - t) * t * cb[0] +
			  3.0f * (1.0f - t) * t * t * cb[2] + t * t * t;
		if (x < u) lo = t; else hi = t;
	}
	float y = 3.0f * (1.0f - t) * (1.0f - t) * t * cb[1] +
		  3.0f * (1.0f - t) * t * t * cb[3] + t * t * t;
	if (y < 0.0f) y = 0.0f;
	if (y > 1.0f) y = 1.0f;
	return y;
}

static float *pv_obj_slot(struct pv_obj *o, int id)
{
	switch (id) {
	case 0: return &o->x;
	case 1: return &o->y;
	case 2: return &o->z;
	case 3: return &o->scale;
	case 4: return &o->alpha;
	case 5: return &o->thick;
	case 6: return &o->size;
	case 7: return &o->rot_x;
	case 8: return &o->rot_y;
	case 9: return &o->rot_z;
	default: return NULL;
	}
}

static float pv_kf_val(const struct pv_kf *k, int id, float basev)
{
	for (int i = 0; i < k->n; i++)
		if (k->f[i] == id) return k->v[i];
	return basev;
}

static void pv_kf_apply(struct pv_obj *o, const struct pv_kf *k)
{
	for (int i = 0; i < k->n; i++) {
		float *sl = pv_obj_slot(o, k->f[i]);
		if (sl) *sl = k->v[i];
	}
}

/* 按媒体时间 t(秒) 采样对象关键帧；无关键帧则用静态值 */
static void obj_sample(struct pv_obj *o, float t)
{
	if (o->nkf <= 0)
		return;
	for (int id = 0; id < PV_KF_FIELDS; id++) {
		float *sl = pv_obj_slot(o, id);
		if (sl) *sl = o->base[id];
	}
	if (t <= o->kfv[0].t) { pv_kf_apply(o, &o->kfv[0]); return; }
	if (t >= o->kfv[o->nkf - 1].t) { pv_kf_apply(o, &o->kfv[o->nkf - 1]); return; }
	for (int i = 0; i + 1 < o->nkf; i++) {
		struct pv_kf *a = &o->kfv[i];
		struct pv_kf *b = &o->kfv[i + 1];
		if (t < a->t || t > b->t) continue;
		float span = b->t - a->t;
		float u = (span <= 1e-6f) ? 0.0f : (t - a->t) / span;
		if (b->bez) u = pv_bez_cubic(u, b->cb);
		for (int id = 0; id < PV_KF_FIELDS; id++) {
			float va = pv_kf_val(a, id, o->base[id]);
			float vb = pv_kf_val(b, id, o->base[id]);
			float *sl = pv_obj_slot(o, id);
			if (sl) *sl = va + (vb - va) * u;
		}
		return;
	}
}

static void obj_load_settings(struct pyviz_data *d, obs_data_t *s)
{
	static const char *kk[4] = {"kx", "ky", "krot", "ka"};
	(void)kk;
	for (int k = 0; k < PV_NOBJ; k++) {
		struct pv_obj *o = &d->objs[k];
		char key[64];
		snprintf(key, sizeof key, "obj%d_kind", k + 1);
		o->kind = (int)obs_data_get_int(s, key);
		snprintf(key, sizeof key, "obj%d_path", k + 1);
		const char *pth = obs_data_get_string(s, key);
		if (!pth) pth = "";
		if (!o->path || strcmp(o->path, pth)) {
			bfree(o->path);
			o->path = bstrdup(pth);
		}
		snprintf(key, sizeof key, "obj%d_text", k + 1);
		const char *txt = obs_data_get_string(s, key);
		if (!txt) txt = "";
		if (!o->text || strcmp(o->text, txt)) {
			bfree(o->text);
			o->text = bstrdup(txt);
		}
		snprintf(key, sizeof key, "obj%d_x", k + 1); o->x = (float)obs_data_get_double(s, key);
		snprintf(key, sizeof key, "obj%d_y", k + 1); o->y = (float)obs_data_get_double(s, key);
		snprintf(key, sizeof key, "obj%d_z", k + 1); o->z = (float)obs_data_get_double(s, key);
		snprintf(key, sizeof key, "obj%d_scale", k + 1); o->scale = (float)obs_data_get_double(s, key);
		snprintf(key, sizeof key, "obj%d_size", k + 1); o->size = (float)obs_data_get_double(s, key);
		snprintf(key, sizeof key, "obj%d_alpha", k + 1); o->alpha = (float)obs_data_get_double(s, key);
		snprintf(key, sizeof key, "obj%d_thick", k + 1); o->thick = (float)obs_data_get_double(s, key);
		snprintf(key, sizeof key, "obj%d_rot_x", k + 1); o->rot_x = (float)obs_data_get_double(s, key);
		snprintf(key, sizeof key, "obj%d_rot_y", k + 1); o->rot_y = (float)obs_data_get_double(s, key);
		snprintf(key, sizeof key, "obj%d_rot_z", k + 1); o->rot_z = (float)obs_data_get_double(s, key);
		snprintf(key, sizeof key, "obj%d_box_w", k + 1); o->box_w = (float)obs_data_get_double(s, key);
		snprintf(key, sizeof key, "obj%d_solid", k + 1); o->solid = obs_data_get_bool(s, key) ? 1 : 0;
		snprintf(key, sizeof key, "obj%d_clip", k + 1); o->clip = obs_data_get_bool(s, key) ? 1 : 0;
		snprintf(key, sizeof key, "obj%d_float", k + 1); o->flt = obs_data_get_bool(s, key) ? 1 : 0;
		snprintf(key, sizeof key, "obj%d_name", k + 1);
		const char *nmv = obs_data_get_string(s, key);
		if (!nmv) nmv = "";
		if (!o->name || strcmp(o->name, nmv)) {
			bfree(o->name);
			o->name = bstrdup(nmv);
		}
		snprintf(key, sizeof key, "obj%d_layer", k + 1);
		if (obs_data_has_user_value(s, key))
			o->layer = (int)obs_data_get_int(s, key);
		else
			o->layer = o->clip ? -(k + 1) : k;   /* 旧场景：clip 的放到柱条之后 */

		o->base[0] = o->x; o->base[1] = o->y; o->base[2] = o->z;
		o->base[3] = o->scale; o->base[4] = o->alpha; o->base[5] = o->thick;
		o->base[6] = o->size; o->base[7] = o->rot_x; o->base[8] = o->rot_y;
		o->base[9] = o->rot_z;

		snprintf(key, sizeof key, "obj%d_keys", k + 1);
		obj_parse_keys(o, obs_data_get_string(s, key));
		/* 纹理必须在图形线程创建，这里只记录路径，实际加载放到渲染时 */
	}
}

static void obj_draw(struct pyviz_data *d, struct pv_obj *o, float w, float h,
		     float yaw, const float *cf);

/* 纹理惰性加载：必须在图形线程（渲染时）调用 */
static void obj_ensure_tex(struct pv_obj *o)
{
	if (o->kind != 1)
		return;
	if (!o->tex || !o->tex_path || strcmp(o->tex_path, o->path ? o->path : "")) {
		if (o->tex) {
			gs_texture_destroy(o->tex);
			o->tex = NULL;
		}
		if (o->path && *o->path)
			o->tex = gs_texture_create_from_file(o->path);
		bfree(o->tex_path);
		o->tex_path = bstrdup(o->path ? o->path : "");
	}
}

/* 按当前媒体时间采样关键帧后再画 */
static void obj_draw_k(struct pyviz_data *d, int k, float w, float h, float yaw,
		       const float *cf, float tsec)
{
	struct pv_obj *src = &d->objs[k];
	if (src->kind <= 0)
		return;
	obj_ensure_tex(src);
	struct pv_obj oc = *src;
	obj_sample(&oc, tsec);
	obj_draw(d, &oc, w, h, yaw, cf);
}

/* 层级绘制：side 0=柱条之后(layer<0) 1=柱条之前(layer>=0) 2=最前(float) */
static void obj_draw_layer(struct pyviz_data *d, float w, float h, float yaw,
			   const float *cf, float osec, int side)
{
	int order[PV_NOBJ], n = 0;
	for (int k = 0; k < PV_NOBJ; k++) {
		struct pv_obj *o = &d->objs[k];
		if (o->kind <= 0) continue;
		int sd = o->flt ? 2 : (o->layer < 0 ? 0 : 1);
		if (sd == side) order[n++] = k;
	}
	for (int i = 1; i < n; i++) {   /* 稳定插入排序：layer 升序，同层按槽号 */
		int v = order[i], j = i - 1;
		while (j >= 0 && (d->objs[order[j]].layer > d->objs[v].layer ||
		       (d->objs[order[j]].layer == d->objs[v].layer && order[j] > v))) {
			order[j + 1] = order[j];
			j--;
		}
		order[j + 1] = v;
	}
	for (int i = 0; i < n; i++)
		obj_draw_k(d, order[i], w, h, yaw, cf, osec);
}

/* 层级总览文本（属性页只读信息） */
static void pv_layer_order_text(struct pyviz_data *d, char *buf, size_t sz)
{
	int order[PV_NOBJ], n = 0;
	for (int k = 0; k < PV_NOBJ; k++)
		if (d->objs[k].kind > 0) order[n++] = k;
	for (int i = 1; i < n; i++) {
		int v = order[i], j = i - 1;
		while (j >= 0 && (d->objs[order[j]].layer > d->objs[v].layer ||
		       (d->objs[order[j]].layer == d->objs[v].layer && order[j] > v))) {
			order[j + 1] = order[j];
			j--;
		}
		order[j + 1] = v;
	}
	snprintf(buf, sz, "层级总览（后→前）：");
	size_t used = strlen(buf);
	for (int i = 0; i < n; i++) {
		struct pv_obj *o = &d->objs[order[i]];
		snprintf(buf + used, sz - used, "%s%s[%d]",
			i ? "  →  " : "",
			(o->name && *o->name) ? o->name :
			(o->kind == 1 ? "图像对象" : "文本对象"),
			o->layer);
		used = strlen(buf);
	}
	if (!n) snprintf(buf + used, sz - used, "（无对象）");
}

static void obj_draw(struct pyviz_data *d, struct pv_obj *o, float w, float h,
		     float yaw, const float *cf)
{
	if (o->kind <= 0)
		return;
	float sx, sy, dep;
	p3d_project2(o->x, o->y, o->z, w, h, yaw, cf, &sx, &sy, &dep);
	float pers = 1.0f / (1.0f + dep * cf[5]);
	if (pers < 0.05f || pers > 20.0f)
		return;

	if (o->kind == 2) {
		/* 文本：点阵字按透视倍率缩放，居中于投影点 */
		if (!o->text || !*o->text)
			return;
		int len = (int)strlen(o->text);
		float size = o->size * pers;
		if (size < 4.0f) size = 4.0f;
		float tw = size * 0.62f * 1.78f * (float)(len > 0 ? len : 1);
		if (o->rot_z != 0.0f) {
			/* 屏幕平面内旋转（对应脚本 im.rotate(rot-z)） */
			gs_matrix_push();
			gs_matrix_translate3f(sx, sy, 0.0f);
			gs_matrix_rotaa4f(0.0f, 0.0f, 1.0f,
					  -o->rot_z * 3.14159265f / 180.0f);
			gs_matrix_translate3f(-sx, -sy, 0.0f);
			draw_text(d, o->text, sx - tw * 0.5f, sy - size * 0.5f,
				  size, 1, 0);
			gs_matrix_pop();
		} else {
			draw_text(d, o->text, sx - tw * 0.5f, sy - size * 0.5f,
				  size, 1, 0);
		}
		return;
	}

	if (!o->tex)
		return;
	float tw = (float)gs_texture_get_width(o->tex);
	float th = (float)gs_texture_get_height(o->tex);
	if (tw < 1.0f) tw = 1.0f;
	float iw = w * o->scale * pers;
	float ih = iw * th / tw;
	float q[8] = {sx - iw * 0.5f, sy - ih * 0.5f, sx + iw * 0.5f, sy - ih * 0.5f,
		      sx + iw * 0.5f, sy + ih * 0.5f, sx - iw * 0.5f, sy + ih * 0.5f};

	/* obj-rot-z 在脚本里是屏幕平面内旋转（im.rotate） */
	if (o->rot_z != 0.0f) {
		float a = o->rot_z * (float)M_PI / 180.0f;
		float ca = cosf(a), sa = sinf(a);
		for (int i = 0; i < 4; i++) {
			float dx = q[i * 2] - sx, dy = q[i * 2 + 1] - sy;
			q[i * 2] = sx + dx * ca - dy * sa;
			q[i * 2 + 1] = sy + dx * sa + dy * ca;
		}
	}

	/* 沿纵深挤出：脚本 thickness>0 且（文本 或 solid）时做侧面/背面 */
	if (o->thick > 0.0f && o->solid) {
		float bx, by, bdep;
		p3d_project2(o->x, o->y + o->thick, o->z, w, h, yaw, cf, &bx, &by, &bdep);
		float bq[8] = {bx - iw * 0.5f, by - ih * 0.5f, bx + iw * 0.5f, by - ih * 0.5f,
			       bx + iw * 0.5f, by + ih * 0.5f, bx - iw * 0.5f, by + ih * 0.5f};
		const float sh[4] = {0.5f, 0.66f, 0.58f, 0.45f};
		pv_begin();
		for (int i = 0; i < 4; i++) {
			int i2 = (i + 1) % 4;
			float fq[8] = {q[i * 2], q[i * 2 + 1], q[i2 * 2], q[i2 * 2 + 1],
				       bq[i2 * 2], bq[i2 * 2 + 1], bq[i * 2], bq[i * 2 + 1]};
			poly_quad(d, fq, 0.78f * sh[i] * o->alpha, 0.78f * sh[i] * o->alpha, 0.82f * sh[i] * o->alpha);
		}
		poly_quad(d, bq, 0.25f * o->alpha, 0.25f * o->alpha, 0.27f * o->alpha);
		pv_flush(d);
	}
	pv_tex_quad(d, o->tex, q, o->alpha);
}

static void render_spec3d(struct pyviz_data *d, float x, float y, float w, float h)
{
	(void)x; (void)y;
	int64_t oms = d->media ? obs_source_media_get_time(d->media) : 0;
	float osec = (float)(oms / 1000.0);
	if (osec <= 0.0f)
		osec = (float)(obs_get_total_frames()) / 30.0f;
	if (!d->poly)
		return;
	int bands = (int)par(d, "spec3d", "bars");
	if (bands < 4) bands = 28;
	if (bands > BANDS) bands = BANDS;
	int rows = (int)par(d, "spec3d", "rows");
	if (rows < 4) rows = 36;
	if (rows > SPEC_HIST) rows = SPEC_HIST;

	float hue_off = (float)par(d, "spec3d", "hue_offset");
	int gt = (int)par(d, "spec3d", "gradient");
	if (gt < 0) gt = 0;
	if (gt > 4) gt = 4;
	int hue_rev = par(d, "spec3d", "hue_reverse") > 0.5;
	int flip = par(d, "spec3d", "flip_freq") > 0.5;
	int grid = par(d, "spec3d", "grid") > 0.5;
	int maskwb = par(d, "spec3d", "mask_wb") > 0.5;

	float osc_period = (float)par(d, "spec3d", "osc_period");
	if (osc_period < 0.5f) osc_period = 15.0f;
	float osc_ang = (float)par(d, "spec3d", "osc_angle");
	float cf[11] = {
		(float)par(d, "spec3d", "x_span"),
		(float)par(d, "spec3d", "depth"),
		(float)par(d, "spec3d", "scale_x"),
		(float)par(d, "spec3d", "scale_y"),
		(float)par(d, "spec3d", "y_offset"),
		(float)par(d, "spec3d", "persp"),
		(float)par(d, "spec3d", "pitch"),
		(float)par(d, "spec3d", "yaw_offset"),
		(float)par(d, "spec3d", "rot_x"),
		(float)par(d, "spec3d", "rot_y"),
		(float)par(d, "spec3d", "rot_z"),
	};
	if (cf[0] < 0.05f) cf[0] = 1.0f;
	if (cf[1] < 0.05f) cf[1] = 1.6f;
	if (cf[2] < 0.01f) cf[2] = 0.42f;
	if (cf[3] < 0.01f) cf[3] = 0.32f;
	if (cf[4] <= 0.0f) cf[4] = 0.68f;
	if (cf[6] <= 0.5f) cf[6] = 35.0f;   /* 俯视角 0 会让纵深塌成一条线 */

	d->spec3d_t += 1.0f / 60.0f;
	if (d->spec3d_t > 600.0f) d->spec3d_t = 0.0f;
	float phase = (d->spec3d_t / osc_period) * 2.0f * (float)M_PI;
	float yaw = sinf(phase) * osc_ang * (float)M_PI / 180.0f;

	float t_step = 1.0f / (float)(rows > 1 ? rows - 1 : 1);
	float half_d = t_step * 0.5f;
	float bar_w = (bands > 1) ? fabsf(2.0f / (float)(bands - 1) * 0.42f) : 0.05f;

	float bg_r = 4 / 255.f, bg_g = 5 / 255.f, bg_b = 10 / 255.f;
	int vc = 0;
	gs_render_start(true);
	{
		float bgq[8] = {0, 0, w, 0, w, h, 0, h};
		poly_quad(d, bgq, bg_r, bg_g, bg_b);
		vc += 6;
	}
	p3d_emit(d, &vc);   /* 先落背景，腾出批次给对象层 */

	/* 层级 <0 的对象：画在柱条之前，会被柱条遮挡 */
	obj_draw_layer(d, w, h, yaw, cf, osec, 0);
	gs_render_start(true);

	/* 底盘网格：格子数跟随频谱墙（横向 bands 列、纵深 rows 排），线色跟随渐变压暗 0.32 */
	if (grid) {
		float gr, gg, gb;
		for (int gi = 0; gi <= bands; gi++) {
			float xx = -1.0f + 2.0f * (float)gi / (float)bands;
			for (int jj = 0; jj < rows; jj++) {
				float y0 = (float)jj / (float)rows;
				float y1 = (float)(jj + 1) / (float)rows;
				float sx0, sy0, dp0, sx1, sy1, dp1;
				float xc = flip ? -xx : xx;
				float yn = ((y0 + y1) * 0.5f - 0.5f) * 2.0f;
				float tt = p3d_grad_t(gt, xc, yn);
				if (hue_rev) tt = -tt;
				hue_rgb(tt + hue_off, &gr, &gg, &gb);
				gr *= 0.32f; gg *= 0.32f; gb *= 0.32f;
				p3d_project2(xx, y0, 0.0f, w, h, yaw, cf, &sx0, &sy0, &dp0);
				p3d_project2(xx, y1, 0.0f, w, h, yaw, cf, &sx1, &sy1, &dp1);
				p3d_seg(d, sx0, sy0, sx1, sy1, gr, gg, gb, &vc);
				if (vc > 60000) p3d_emit(d, &vc);
			}
		}
		for (int gj = 0; gj <= rows; gj++) {
			float yy = (float)gj / (float)rows;
			for (int b = 0; b < bands; b++) {
				float x0 = -1.0f + 2.0f * (float)b / (float)bands;
				float x1 = -1.0f + 2.0f * (float)(b + 1) / (float)bands;
				float sx0, sy0, dp0, sx1, sy1, dp1;
				float xcm = (x0 + x1) * 0.5f;
				float xc = flip ? -xcm : xcm;
				float yn = (yy - 0.5f) * 2.0f;
				float tt = p3d_grad_t(gt, xc, yn);
				if (hue_rev) tt = -tt;
				hue_rgb(tt + hue_off, &gr, &gg, &gb);
				gr = gr * 0.32f; gg = gg * 0.32f; gb = gb * 0.32f;
				p3d_project2(x0, yy, 0.0f, w, h, yaw, cf, &sx0, &sy0, &dp0);
				p3d_project2(x1, yy, 0.0f, w, h, yaw, cf, &sx1, &sy1, &dp1);
				p3d_seg(d, sx0, sy0, sx1, sy1, gr, gg, gb, &vc);
				if (vc > 60000) p3d_emit(d, &vc);
			}
		}
		p3d_emit(d, &vc);
	}

	int n_used = d->spec_hist_cnt < rows ? d->spec_hist_cnt : rows;
	/* 必须“先远后近”画：j 从最老的一排往最新走，否则近排会被后画的远排整片盖掉 */
	for (int jj = n_used - 1; jj >= 0; jj--) {
		int back = n_used - 1 - jj;
		int slot = (d->spec_hist_pos - back + SPEC_HIST * 2) % SPEC_HIST;
		float t_pos = 1.0f - (float)back * t_step;
		float *row = d->spec_hist[slot];
		float alpha = 1.0f;
		if (maskwb) {
			/* 等价 -p/-a/-l/-c 三点蒙版：近端 alpha_near、远端 alpha_far、
			   两段以 mid 为中点的线性插值（PS 色标中点语义） */
			float a_near = (float)par(d, "spec3d", "mask_near");
			float a_far = (float)par(d, "spec3d", "mask_far");
			float mid = (float)par(d, "spec3d", "mask_mid");
			if (mid < 0.02f) mid = 0.02f;
			if (mid > 0.98f) mid = 0.98f;
			/* t_pos：0 最近排，1 最远排，与脚本 loc 一致 */
			if (t_pos <= mid)
				alpha = a_near + (a_far - a_near) * (0.5f * t_pos / mid);
			else
				alpha = a_near + (a_far - a_near) *
					(0.5f + 0.5f * (t_pos - mid) / (1.0f - mid));
			if (alpha < 0.0f) alpha = 0.0f;
			if (alpha > 1.0f) alpha = 1.0f;
		}
		for (int b = 0; b < bands; b++) {
			int bi = (int)((float)b * (float)BANDS / (float)bands);
			if (bi >= BANDS) bi = BANDS - 1;
			float v = row[bi];
			/* 过滤 NaN / Inf：分析里 log10(0) 之类的非有限值一旦进顶点，
			   投影会飞出画面形成大片怪三角 */
			if (!(v >= 0.0f))
				v = 0.0f;
			if (v > 1.0f)
				v = 1.0f;
			v = powf(v, 0.7f);
			if (!(v >= 0.008f))
				continue;
			float x_c = -1.0f + 2.0f * (float)b / (float)(bands - 1 > 0 ? bands - 1 : 1);
			float x_used = flip ? -x_c : x_c;

			float p_bl[3], p_br[3], p_fr[3], p_fl[3];
			float t_bl[3], t_br[3], t_fr[3], t_fl[3];
			p3d_project2(x_c - bar_w, t_pos + half_d, 0.0f, w, h, yaw, cf, &p_bl[0], &p_bl[1], &p_bl[2]);
			p3d_project2(x_c + bar_w, t_pos + half_d, 0.0f, w, h, yaw, cf, &p_br[0], &p_br[1], &p_br[2]);
			p3d_project2(x_c + bar_w, t_pos - half_d, 0.0f, w, h, yaw, cf, &p_fr[0], &p_fr[1], &p_fr[2]);
			p3d_project2(x_c - bar_w, t_pos - half_d, 0.0f, w, h, yaw, cf, &p_fl[0], &p_fl[1], &p_fl[2]);
			p3d_project2(x_c - bar_w, t_pos + half_d, v, w, h, yaw, cf, &t_bl[0], &t_bl[1], &t_bl[2]);
			p3d_project2(x_c + bar_w, t_pos + half_d, v, w, h, yaw, cf, &t_br[0], &t_br[1], &t_br[2]);
			p3d_project2(x_c + bar_w, t_pos - half_d, v, w, h, yaw, cf, &t_fr[0], &t_fr[1], &t_fr[2]);
			p3d_project2(x_c - bar_w, t_pos - half_d, v, w, h, yaw, cf, &t_fl[0], &t_fl[1], &t_fl[2]);

			float yn = (t_pos - 0.5f) * 2.0f;
			float tt = p3d_grad_t(gt, x_used, yn);
			if (hue_rev) tt = -tt;
			float cr, cg, cb;
			hue_rgb(tt + hue_off, &cr, &cg, &cb);

			/* 脚本 blend(fg, alpha, bg) */
			float br_r = cr, br_g = cg, br_b = cb;
			if (alpha < 1.0f) {
				br_r = bg_r * (1.0f - alpha) + cr * alpha;
				br_g = bg_g * (1.0f - alpha) + cg * alpha;
				br_b = bg_b * (1.0f - alpha) + cb * alpha;
			}

			const float shades[4] = {0.55f, 0.78f, 0.65f, 0.5f};
			float bot[4][2] = {{p_bl[0], p_bl[1]}, {p_br[0], p_br[1]},
					   {p_fr[0], p_fr[1]}, {p_fl[0], p_fl[1]}};
			float top[4][2] = {{t_bl[0], t_bl[1]}, {t_br[0], t_br[1]},
					   {t_fr[0], t_fr[1]}, {t_fl[0], t_fl[1]}};
			for (int k = 0; k < 4; k++) {
				int k2 = (k + 1) % 4;
				float quad[8] = {bot[k][0], bot[k][1], bot[k2][0], bot[k2][1],
						 top[k2][0], top[k2][1], top[k][0], top[k][1]};
				float m = shades[k];
				poly_quad(d, quad, br_r * m, br_g * m, br_b * m);
				vc += 6;
			}
			float qtop[8] = {top[0][0], top[0][1], top[1][0], top[1][1],
					 top[2][0], top[2][1], top[3][0], top[3][1]};
			poly_quad(d, qtop, br_r * 1.18f, br_g * 1.18f, br_b * 1.18f);
			vc += 6;
			if (vc > 60000) p3d_emit(d, &vc);
		}
	}
	p3d_emit(d, &vc);

	/* 层级 >=0 的对象压在柱条之上；float 永远最前 */
	obj_draw_layer(d, w, h, yaw, cf, osec, 1);
	obj_draw_layer(d, w, h, yaw, cf, osec, 2);

	/* 左上角标题（脚本 draw.text((24,22))） */
	draw_text(d, "AUDACIOUS 3D SPECTRUM", 24.0f, 22.0f, 16.0f, 1, 0);
}


static void render_osc(struct pyviz_data *d, float x, float y, float w, float h)
{
	/* 对齐 Oscilloscope.py：BG(8,10,14) + 0.25/0.5/0.75 网格 + 中线 +
	   荧光青波形 + 峰值红线 / 谷值蓝线 + 数值 */
	float bg[3] = {8 / 255.f, 10 / 255.f, 14 / 255.f};
	draw_rect(d, x, y, w, h, bg[0], bg[1], bg[2], 1.0f);
	float margin_x = fmaxf(2.0f, w * 0.02f);
	float top_pad = fmaxf(2.0f, h * 0.08f), bot_pad = fmaxf(2.0f, h * 0.08f);
	float gy0 = y + top_pad, gh = h - top_pad - bot_pad;
	if (gh < 6.0f) { gy0 = y + 2.0f; gh = h - 4.0f; }
	float cy = gy0 + gh * 0.5f;

	int n = d->wave_n;
	if (n < 2) return;
	float maxv = 0.0f;
	for (int i = 0; i < n; i++) {
		float a = fabsf(d->wave[i]);
		if (a > maxv) maxv = a;
	}
	if (maxv < 1e-5f) maxv = 1e-5f;

	float scale = 0.9f;
	float lw = fmaxf(1.0f, h * 0.006f);

	/* 网格 */
	for (int i = 1; i <= 3; i++) {
		float gy = gy0 + gh * (float)i * 0.25f;
		draw_rect(d, x + margin_x, gy, w - margin_x * 2.0f, 1.0f, 28 / 255.f, 33 / 255.f,
			  42 / 255.f, 1.0f);
	}
	draw_rect(d, x + margin_x, cy, w - margin_x * 2.0f, 1.0f, 48 / 255.f, 54 / 255.f,
		  66 / 255.f, 1.0f);

	/* 峰谷水平线 */
	pv_begin();
	uint32_t lc = pv_c3(0.0f, 1.0f, 180 / 255.f);
	float prevx = 0.0f, prevy = 0.0f;
	for (int i = 0; i < n; i++) {
		float px = x + margin_x + (w - margin_x * 2.0f) * (float)i / (float)(n - 1);
		float py = cy - d->wave[i] / maxv * (gh * 0.5f) * scale;
		if (py < gy0) py = gy0;
		if (py > gy0 + gh) py = gy0 + gh;
		if (i > 0)
			pv_line(d, prevx, prevy, px, py, lw, lc);
		prevx = px; prevy = py;
	}
	pv_flush(d);

	if (par(d, "osc", "peak_lines") > 0.5f) {
		float py = cy - scale * (gh * 0.5f);
		draw_rect(d, x + margin_x, py, w - margin_x * 2.0f, 1.0f, 1.0f, 96 / 255.f,
			  84 / 255.f, 1.0f);
		draw_rect(d, x + margin_x, cy + scale * (gh * 0.5f), w - margin_x * 2.0f, 1.0f,
			  96 / 255.f, 168 / 255.f, 1.0f, 1.0f);
	}
	if (par(d, "osc", "show_peaks") > 0.5f) {
		float fs = fmaxf(8.0f, h * 0.055f);
		char b1[24];
		snprintf(b1, sizeof(b1), "PEAK %+.2f", maxv);
		draw_text(d, b1, x + margin_x, y + 2.0f, fs, 0, 0);
	}
}


/* LoudMeter：三区响度 + 目标线 */
static void render_loud(struct pyviz_data *d, float x, float y, float w, float h)
{
	/* 对齐 LoudMeter.py 的 draw_lufs_meter：-60..0 dB 刻度、三色区段、
	   绿填充到当前指针、白游标、白峰值、黄色目标三角、底部 LUFS 文字 */
	const float DB_MIN = -60.0f, DB_MAX = 0.0f;
	float lufs = d->rms_db - 0.691f;	/* LUFS = 10log10(MS) - 0.691 */
	float rel_s = (float)par(d, "loud", "release");
	float hold_s = (float)par(d, "loud", "peak_hold");
	if (rel_s < 0.02f) rel_s = 0.5f;
	if (hold_s < 0.02f) hold_s = 1.5f;
	float dt = (float)FFT_N / (d->sr ? (float)d->sr : 48000.0f);
	d->loud_db = (lufs > d->loud_db) ? lufs : d->loud_db - dt / rel_s;
	d->loud_pk = (lufs > d->loud_pk) ? lufs : d->loud_pk - dt / hold_s;
	if (d->loud_db < -90.0f) d->loud_db = -90.0f;
	if (d->loud_pk < -90.0f) d->loud_pk = -90.0f;
	float span = DB_MAX - DB_MIN;
	float target = (float)par(d, "loud", "lufs_target");

	draw_rect(d, x, y, w, h, 30 / 255.f, 32 / 255.f, 40 / 255.f, 1.0f);
	/* 区段底色（先铺，再被填充覆盖） */
	float x24 = x + (-24.0f - DB_MIN) / span * w;
	float x09 = x + (-9.0f - DB_MIN) / span * w;
	float x06 = x + (-6.0f - DB_MIN) / span * w;
	draw_rect(d, x24, y, x09 - x24, h, 40 / 255.f, 130 / 255.f, 70 / 255.f, 1.0f);
	draw_rect(d, x09, y, x06 - x09, h, 170 / 255.f, 140 / 255.f, 40 / 255.f, 1.0f);
	draw_rect(d, x06, y, x + w - x06, h, 170 / 255.f, 50 / 255.f, 45 / 255.f, 1.0f);

	float ticks[5] = {-36.0f, -24.0f, -14.0f, -9.0f, -6.0f};
	for (int i = 0; i < 5; i++) {
		float px = x + (ticks[i] - DB_MIN) / span * w;
		draw_rect(d, px - 0.5f, y - 3.0f, 1.0f, h + 6.0f, 180 / 255.f, 185 / 255.f,
			  195 / 255.f, 1.0f);
	}

	float curx = x + (d->loud_db - DB_MIN) / span * w;
	if (curx < x) curx = x;
	if (curx > x + w) curx = x + w;
	draw_rect(d, x, y, curx - x, h, 80 / 255.f, 200 / 255.f, 120 / 255.f, 1.0f);
	draw_rect(d, curx - 1.0f, y - 4.0f, 2.0f, h + 8.0f, 1.0f, 1.0f, 1.0f, 1.0f);

	float pxp = x + (d->loud_pk - DB_MIN) / span * w;
	if (pxp < x) pxp = x;
	if (pxp > x + w - 2.0f) pxp = x + w - 2.0f;
	draw_rect(d, pxp, y, 2.0f, h, 1.0f, 1.0f, 1.0f, 1.0f);

	float tx = x + (target - DB_MIN) / span * w;
	pv_begin();
	pv_tri(d, tx, y - 6.0f, tx - 5.0f, y - 14.0f, tx + 5.0f, y - 14.0f,
	       pv_c3(1.0f, 200 / 255.f, 40 / 255.f));
	pv_flush(d);

	char buf[32];
	float fs = fmaxf(10.0f, h * 0.15f);
	if (fs > 24.0f) fs = 24.0f;
	snprintf(buf, sizeof(buf), "%.1f LUFS", d->loud_db);
	draw_text(d, buf, x + 6.0f, y + h + 8.0f, fs, 0, 0);
}


/* ThrustMeter：低频推力分段表 */
static void render_thrust(struct pyviz_data *d, float x, float y, float w, float h)
{
	/* 对齐 ThrustMeter.py：圆角卡片 + RAIL 内槽 + 绿→黄→橙→红 渐变填充
	   + seg 竖分格 + 白峰值 + 左上 THRUST / 右上百分比 */
	static const float st_x[5] = {0.00f, 0.45f, 0.70f, 0.85f, 1.00f};
	static const float st_c[5][3] = {{40, 180, 90}, {150, 220, 60}, {250, 200, 45},
					 {255, 130, 40}, {255, 55, 45}};
	float frac = d->thr_smooth;
	if (frac < 0.0f) frac = 0.0f;
	if (frac > 1.0f) frac = 1.0f;
	int seg = (int)par(d, "thrust", "seg");
	if (seg < 1) seg = 4;

	float radius = fmaxf(3.0f, h * 0.25f);
	pv_begin();
	pv_rrect(d, x, y, w, h, radius, pv_c3(16 / 255.f, 17 / 255.f, 21 / 255.f));
	pv_flush(d);

	float pad = 3.0f;
	float ix0 = x + pad, iy0 = y + pad, ix1 = x + w - pad, iy1 = y + h - pad;
	pv_begin();
	pv_rrect(d, ix0, iy0, ix1 - ix0, iy1 - iy0, fmaxf(2.0f, radius - 2.0f),
		 pv_c3(40 / 255.f, 43 / 255.f, 52 / 255.f));
	pv_flush(d);

	float fill_w = (ix1 - ix0) * frac;
	float step = 2.0f;
	for (float px = 0.0f; px < fill_w; px += step) {
		float f = px / fmaxf(ix1 - ix0, 1.0f);
		int i = 0;
		while (i < 3 && f > st_x[i + 1]) i++;
		float t = (f - st_x[i]) / fmaxf(st_x[i + 1] - st_x[i], 1e-6f);
		if (t < 0) t = 0;
		if (t > 1) t = 1;
		float r = (st_c[i][0] + (st_c[i + 1][0] - st_c[i][0]) * t) / 255.f;
		float g = (st_c[i][1] + (st_c[i + 1][1] - st_c[i][1]) * t) / 255.f;
		float b = (st_c[i][2] + (st_c[i + 1][2] - st_c[i][2]) * t) / 255.f;
		float segw = fminf(step, fill_w - px);
		draw_rect(d, ix0 + px, iy0, segw, iy1 - iy0, r, g, b, 1.0f);
	}
	if (seg > 1) {
		for (float px = 0.0f; px < ix1 - ix0; px += (float)seg)
			draw_rect(d, ix0 + px, iy0, 1.0f, iy1 - iy0, 16 / 255.f, 17 / 255.f,
				  21 / 255.f, 0.35f);
	}
	draw_rect(d, ix0 + (ix1 - ix0) * frac - 1.0f, iy0, 2.0f, iy1 - iy0, 1.0f, 1.0f,
		  1.0f, 0.94f);

	float fs = fmaxf(9.0f, h * 0.22f);
	if (fs > 22.0f) fs = 22.0f;
	draw_text(d, "THRUST", x + 6.0f, y + 2.0f, fs, 0, 0);
	char buf[16];
	snprintf(buf, sizeof(buf), "%3d%%", (int)(frac * 100.0f));
	draw_text(d, buf, x + w - 6.0f, y + 2.0f, fs, 0, 2);
}


/* TitleLineBar：标题条（无字体，色块表达版式） */
static void render_title(struct pyviz_data *d, float x, float y, float w, float h)
{
	/* 对齐 TitleLineBar.py：深灰底 + 两行文本（信息行 / 应用+时间行）
	   注：脚本用 pygame 渲染中文标题，插件走点阵 ASCII，中文会缺字 */
	draw_rect(d, x, y, w, h, 30 / 255.f, 30 / 255.f, 30 / 255.f, 1.0f);
	float fs = fmaxf(9.0f, h * 0.28f);
	if (fs > 26.0f) fs = 26.0f;
	const char *name = "(no media)";
	if (d->ap_file && d->ap_file[0]) {
		const char *sl = strrchr(d->ap_file, '/');
		name = sl ? sl + 1 : d->ap_file;
	}
	int64_t t_ms = d->media ? obs_source_media_get_time(d->media) : 0;
	int64_t d_ms = d->media ? obs_source_media_get_duration(d->media) : 0;
	int cur = (int)(t_ms / 1000), tot = (int)(d_ms / 1000);
	char line1[256], line2[256];
	snprintf(line1, sizeof(line1), "%s", name);
	snprintf(line2, sizeof(line2), "XinXiJiShuYiNanJieDa %02d:%02d / %02d:%02d", cur / 60,
		 cur % 60, tot / 60, tot % 60);
	float line_h = h * 0.5f;
	draw_text(d, line1, x + w * 0.02f, y + line_h * 0.10f, fs, 0, 0);
	draw_text(d, line2, x + w * 0.02f, y + line_h * 1.05f, fs * 0.8f, 1, 0);
}


/* ProgressBar：跟随内嵌媒体真实播放时间 */
static void render_progress(struct pyviz_data *d, float x, float y, float w, float h)
{
	/* 对齐 ProgressBar.py：胶囊轨道 + 左→右 绿蓝黄橙红 渐变填充 + 白色圆头
	   + 左右时间文字 */
	static const float gx[5] = {0.00f, 0.45f, 0.70f, 0.88f, 1.00f};
	static const float gc[5][3] = {{60, 220, 140}, {90, 200, 255}, {200, 180, 80},
				       {255, 130, 60}, {255, 60, 50}};
	int64_t t_ms = d->media ? obs_source_media_get_time(d->media) : 0;
	int64_t d_ms = d->media ? obs_source_media_get_duration(d->media) : 0;
	if (t_ms < 0) t_ms = 0;
	float cur = (float)t_ms / 1000.0f, total = (float)d_ms / 1000.0f;

	float thick = (float)par(d, "progress", "thickness");
	if (thick < 2.0f) thick = 14.0f;
	float bar_h = fminf(thick, h * 0.6f);
	if (bar_h < 3.0f) bar_h = 3.0f;
	float ratio = (float)par(d, "progress", "width_ratio");
	if (ratio <= 0.0f || ratio > 1.0f) ratio = 0.8f;
	float bar_w = w * ratio;
	float bx = x + (w - bar_w) * 0.5f;
	float by = y + (h - bar_h) * 0.5f;
	float rad = bar_h * 0.5f;

	pv_begin();
	pv_rrect(d, bx, by, bar_w, bar_h, rad, pv_c3(35 / 255.f, 38 / 255.f, 46 / 255.f));
	pv_flush(d);

	float frac = (total > 0.0f) ? cur / total : 0.0f;
	if (frac < 0.0f) frac = 0.0f;
	if (frac > 1.0f) frac = 1.0f;
	float fill_w = bar_w * frac;
	for (float px = 0.0f; px < fill_w; px += 2.0f) {
		float t = px / fmaxf(bar_w, 1.0f);
		int i = 0;
		while (i < 3 && t > gx[i + 1]) i++;
		float k = (t - gx[i]) / fmaxf(gx[i + 1] - gx[i], 1e-6f);
		if (k < 0) k = 0;
		if (k > 1) k = 1;
		float r = (gc[i][0] + (gc[i + 1][0] - gc[i][0]) * k) / 255.f;
		float g = (gc[i][1] + (gc[i + 1][1] - gc[i][1]) * k) / 255.f;
		float b = (gc[i][2] + (gc[i + 1][2] - gc[i][2]) * k) / 255.f;
		draw_rect(d, bx + px, by + 1.0f, fminf(2.0f, fill_w - px), bar_h - 2.0f,
			  r, g, b, 1.0f);
	}
	/* 左端圆角补色，避免填充分块盖掉胶囊外形 */
	if (fill_w > rad) {
		pv_begin();
		pv_band(d, bx + rad, by + rad, 0.0f, rad, (float)M_PI * 0.5f,
			(float)M_PI * 1.5f, pv_c3(gc[0][0] / 255.f, gc[0][1] / 255.f, gc[0][2] / 255.f), 20);
		pv_flush(d);
	}
	float kx = bx + fill_w;
	if (kx < bx + rad) kx = bx + rad;
	if (kx > bx + bar_w - rad) kx = bx + bar_w - rad;
	float kr = rad + 2.0f;
	pv_begin();
	pv_disc(d, kx, by + rad, kr, pv_c3(20 / 255.f, 22 / 255.f, 28 / 255.f), 24);
	pv_disc(d, kx, by + rad, kr - 2.0f, pv_c3(1.0f, 1.0f, 1.0f), 24);
	pv_flush(d);

	if (par(d, "progress", "show_time") > 0.5f) {
		char b1[32], b2[32];
		int cs = (int)cur;
		snprintf(b1, sizeof(b1), "%02d:%02d", cs / 60, cs % 60);
		int ts = (int)total;
		snprintf(b2, sizeof(b2), "%02d:%02d", ts / 60, ts % 60);
		float fs = fmaxf(8.0f, h * 0.28f);
		if (fs > 20.0f) fs = 20.0f;
		draw_text(d, b1, bx, by + bar_h + 3.0f, fs, 1, 0);
		draw_text(d, b2, bx + bar_w, by + bar_h + 3.0f, fs, 1, 2);
	}
}


/* NoiseGateMeter：门限滞回 + 电平位置 + 状态灯 */
static void render_noisegate(struct pyviz_data *d, float x, float y, float w, float h)
{
	/* 对齐 NoiseGateMeter.py：圆角面板 + 大圆指示灯 + 阈值标尺（开/关线 +
	   当前指针 + 三段底色 + 刻度文字）+ 右上 dB 读数 */
	float bg_r = 30 / 255.f, bg_g = 32 / 255.f, bg_b = 40 / 255.f;
	float rad = fmaxf(4.0f, h * 0.05f);
	pv_begin();
	pv_rrect(d, x, y, w, h, rad, pv_c3(bg_r, bg_g, bg_b));
	pv_rrect(d, x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f, fmaxf(3.0f, rad - 1.0f),
		 pv_c3(24 / 255.f, 26 / 255.f, 32 / 255.f));
	pv_flush(d);

	float fs = fmaxf(9.0f, h * 0.13f);
	if (fs > 20.0f) fs = 20.0f;
	draw_text(d, "NOISE GATE", x + 10.0f, y + 6.0f, fs, 0, 0);

	float cx = x + w * 0.5f, cy = y + h * 0.36f, r = h * 0.17f;
	bool open = d->gate_open;
	if (r > 3.0f) {
		pv_begin();
		if (open) {
			pv_disc(d, cx, cy, r * 1.75f, pv_c3a(80 / 255.f, 240 / 255.f, 130 / 255.f, 0.16f), 26);
			pv_disc(d, cx, cy, r, pv_c3(80 / 255.f, 240 / 255.f, 130 / 255.f), 26);
			pv_disc(d, cx - r * 0.28f, cy - r * 0.28f, r * 0.34f,
				pv_c3a(1.0f, 1.0f, 1.0f, 0.45f), 18);
		} else {
			pv_disc(d, cx, cy, r, pv_c3(60 / 255.f, 62 / 255.f, 70 / 255.f), 26);
			pv_band(d, cx, cy, r - 1.0f, r, 0.0f, 2.0f * (float)M_PI,
				pv_c3(90 / 255.f, 95 / 255.f, 105 / 255.f), 26);
		}
		pv_flush(d);
	}
	const char *state = open ? "OPEN" : "CLOSED";
	draw_text(d, state, cx, cy + r + 4.0f, fs, open ? 0 : 1, 1);

	/* 阈值标尺 */
	float u = h / 1080.0f;          /* 以脚本 1920x1080 画布为基准缩放 */
	float bx0 = x + 20.0f, bx1 = x + w - 20.0f;
	float bh = fmaxf(4.0f, 10.0f * u);
	float by = y + h - bh - 34.0f * u;
	if (by < y + h * 0.6f) {	/* 模块很矮时把标尺收到下沿 */
		bh = fmaxf(4.0f, h * 0.12f);
		by = y + h - bh - 6.0f;
	}
	if (bx1 - bx0 < 10.0f) return;
	float bspan = bx1 - bx0;
	float dbmin = -60.0f, dbmax = 0.0f;
	draw_rect(d, bx0, by, bspan, bh, 25 / 255.f, 27 / 255.f, 33 / 255.f, 1.0f);
	for (float k = 0.0f; k < bspan; k += 3.0f) {
		float t = k / bspan;
		float cr, cg, cb;
		if (t < 0.4f) { cr = 60 / 255.f; cg = 90 / 255.f; cb = 70 / 255.f; }
		else if (t < 0.7f) { cr = 90 / 255.f; cg = 130 / 255.f; cb = 80 / 255.f; }
		else { cr = 130 / 255.f; cg = 90 / 255.f; cb = 70 / 255.f; }
		draw_rect(d, bx0 + k, by, fminf(2.0f, bspan - k), bh, cr, cg, cb, 1.0f);
	}
	float px = bx0 + (d->rms_db - dbmin) / (dbmax - dbmin) * bspan;
	if (px < bx0) px = bx0;
	if (px > bx1 - 3.0f) px = bx1 - 3.0f;
	draw_rect(d, px, by - 2.0f, 3.0f, bh + 4.0f, 1.0f, 1.0f, 1.0f, 1.0f);

	float odb = (float)par(d, "noisegate", "open_db");
	float cdb = (float)par(d, "noisegate", "close_db");
	float ox = bx0 + (odb - dbmin) / (dbmax - dbmin) * bspan;
	float cx2 = bx0 + (cdb - dbmin) / (dbmax - dbmin) * bspan;
	draw_rect(d, ox, by - 3.0f, 2.0f, bh + 6.0f, 1.0f, 220 / 255.f, 90 / 255.f, 1.0f);
	draw_rect(d, cx2, by - 2.0f, 1.0f, bh + 4.0f, 1.0f, 130 / 255.f, 60 / 255.f, 1.0f);

	if (bh > 5.0f) {
		float tfs = fmaxf(7.0f, h * 0.06f);
		if (tfs > 13.0f)
			tfs = 13.0f;
		float marks[5] = {-60.0f, -40.0f, -30.0f, -20.0f, 0.0f};
		float lastr = -1.0e9f;
		for (int i = 0; i < 5; i++) {
			float mx = bx0 + (marks[i] - dbmin) / (dbmax - dbmin) * bspan;
			char mb[8];
			snprintf(mb, sizeof(mb), "%d", (int)marks[i]);
			float tw2 = tfs * 0.62f * 1.78f * (float)strlen(mb);
			if (mx - tw2 * 0.5f < lastr + 2.0f)
				continue;   /* 与上一个刻度文字重叠，跳过 */
			draw_text(d, mb, mx, by + bh + 2.0f, tfs, 1, 1);
			lastr = mx + tw2 * 0.5f;
		}
		char nb[24];
		snprintf(nb, sizeof(nb), "%6.1f dB", d->rms_db);
		draw_text(d, nb, x + 20.0f, by - 22.0f, fs, 0, 0);
	}
}


/* PhaseMeter：相位相关度指针（-1..1） */
static void render_phase(struct pyviz_data *d, float x, float y, float w, float h)
{
	/* 对齐 PhaseMeter.py：极坐标同心圆 + 十字 + 对角线 + 相位点 +
	   下方 CORRELATION 双色条 + 数值 */
	float c = d->phase_corr;
	if (c < -1.0f) c = -1.0f;
	if (c > 1.0f) c = 1.0f;
	draw_rect(d, x, y, w, h, 6 / 255.f, 8 / 255.f, 12 / 255.f, 1.0f);

	float bar_h = fmaxf(6.0f, h * 0.10f);
	float dial_h = h - bar_h - (h * 0.16f);
	if (dial_h < 10.0f) dial_h = h * 0.7f;
	float scale = (float)par(d, "phase", "scale");
	if (scale <= 0.05f || scale > 0.5f) scale = 0.38f;
	float r = fminf(w, dial_h) * 0.5f * (scale / 0.38f) * 0.86f;
	if (r < 4.0f) r = 4.0f;
	float cx = x + w * 0.5f, cy = y + dial_h * 0.5f;

	pv_begin();
	float grid[3] = {30 / 255.f, 35 / 255.f, 45 / 255.f};
	pv_band(d, cx, cy, r - 1.0f, r, 0.0f, 2.0f * (float)M_PI, pv_c3(grid[0], grid[1], grid[2]), 32);
	pv_band(d, cx, cy, r * 0.66f - 1.0f, r * 0.66f, 0.0f, 2.0f * (float)M_PI,
		pv_c3(grid[0], grid[1], grid[2]), 32);
	pv_band(d, cx, cy, r * 0.33f - 1.0f, r * 0.33f, 0.0f, 2.0f * (float)M_PI,
		pv_c3(grid[0], grid[1], grid[2]), 28);
	pv_line(d, cx - r, cy, cx + r, cy, 1.0f, pv_c3(grid[0], grid[1], grid[2]));
	pv_line(d, cx, cy - r, cx, cy + r, 1.0f, pv_c3(grid[0], grid[1], grid[2]));
	float dcol[3] = {40 / 255.f, 45 / 255.f, 55 / 255.f};
	pv_line(d, cx - r * 0.7f, cy - r * 0.7f, cx + r * 0.7f, cy + r * 0.7f, 1.0f,
		pv_c3(dcol[0], dcol[1], dcol[2]));
	pv_line(d, cx - r * 0.7f, cy + r * 0.7f, cx + r * 0.7f, cy - r * 0.7f, 1.0f,
		pv_c3(dcol[0], dcol[1], dcol[2]));
	/* 相位点：相关度 +1 落在 MONO 方向，-1 落在反相方向 */
	float ang = (float)M_PI * 0.25f * (1.0f - c);
	float dist = r * (0.55f + 0.35f * fabsf(c));
	float dotr = fmaxf(1.5f, r * 0.05f);
	uint32_t dc = (c >= 0.0f) ? pv_c3(0.0f, 1.0f, 180 / 255.f) : pv_c3(1.0f, 100 / 255.f, 80 / 255.f);
	pv_disc(d, cx + cosf(-ang) * dist, cy + sinf(-ang) * dist, dotr, dc, 14);
	pv_flush(d);

	float fs = fmaxf(8.0f, r * 0.13f);
	draw_text(d, "L", cx - r, cy - r - fs - 2.0f, fs, 1, 0);
	draw_text(d, "R", cx + r - fs * 0.5f, cy - r - fs - 2.0f, fs, 1, 0);
	draw_text(d, "MONO", cx, cy - r - fs - 2.0f, fs, 1, 1);

	/* 相关度条 */
	float by = y + h - bar_h - h * 0.06f;
	float bw = w * 0.82f;
	float bx = x + (w - bw) * 0.5f;
	pv_begin();
	pv_rrect(d, bx, by, bw, bar_h, bar_h * 0.5f, pv_c3(25 / 255.f, 28 / 255.f, 35 / 255.f));
	pv_flush(d);
	float zero = bx + bw * 0.5f;
	float val_w = bw * 0.5f * fabsf(c);
	if (c >= 0.0f)
		draw_rect(d, zero + 1.0f, by + 2.0f, val_w, bar_h - 4.0f, 60 / 255.f, 200 / 255.f,
			  120 / 255.f, 1.0f);
	else
		draw_rect(d, zero - val_w, by + 2.0f, val_w, bar_h - 4.0f, 1.0f, 70 / 255.f,
			  60 / 255.f, 1.0f);
	draw_rect(d, zero - 1.0f, by - 2.0f, 2.0f, bar_h + 4.0f, 100 / 255.f, 105 / 255.f,
		  115 / 255.f, 1.0f);
	char buf[16];
	snprintf(buf, sizeof(buf), "%+.2f", c);
	draw_text(d, "CORRELATION", bx, by - fs - 3.0f, fs, 1, 0);
	draw_text(d, buf, bx + bw, by - fs - 3.0f, fs, 0, 2);
}


/* PitchMeter：对数音高位置 + 置信度 */
static void midi_name(int midi, char *out, int cap)
{
	static const char nm[12][3] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
	int n = midi % 12;
	int oct = midi / 12 - 1;
	snprintf(out, cap, "%s%d", nm[n < 0 ? n + 12 : n], oct);
}

static void render_pitch(struct pyviz_data *d, float x, float y, float w, float h)
{
	/* 对齐 PitchMeter.py draw_pitch_meter：圆角面板 + 半音刻度线 + 音名 +
	   红色曲线 + 白点 + 笔尖竖线与发光 + 右上音名 */
	float bg[3] = {14 / 255.f, 15 / 255.f, 20 / 255.f};
	float rad = fmaxf(3.0f, h * 0.03f);
	/* 底色走 solid 通道，poly 只做圆角与曲线，任何一条管线失效都还能看见画面 */
	draw_rect(d, x, y, w, h, bg[0], bg[1], bg[2], 1.0f);
	if (d->poly) {
		pv_begin();
		pv_rrect(d, x, y, w, h, rad, pv_c3(bg[0], bg[1], bg[2]));
		pv_flush(d);
	}

	float fmin = (float)par(d, "pitch", "fmin");
	float fmax = (float)par(d, "pitch", "fmax");
	if (fmin < 20.0f) fmin = 80.0f;
	if (fmax < fmin * 2.0f) fmax = 1000.0f;
	float lf0 = log2f(fmin), lf1 = log2f(fmax);
	float span = lf1 - lf0;
	if (span < 0.1f) span = 0.1f;

	/* 半音刻度 + 音名（1280x720 时约 8 条以内可读） */
	int m0 = (int)floorf(69.0f + 12.0f * lf0);
	int m1 = (int)ceilf(69.0f + 12.0f * lf1);
	if (m1 - m0 > 48) m1 = m0 + 48;
	float fs = fmaxf(7.0f, h * 0.035f);
	for (int m = m0; m <= m1; m++) {
		float f = 440.0f * powf(2.0f, (float)(m - 69) / 12.0f);
		if (f < fmin || f > fmax) continue;
		float yy = y + h - (log2f(f) - lf0) / span * (h - 4.0f) - 2.0f;
		bool whole = (m % 12 == 0 || m % 12 == 7);
		draw_rect(d, x + 2.0f, yy, w - 4.0f, 1.0f, 40 / 255.f, 44 / 255.f, 54 / 255.f,
			  whole ? 1.0f : 0.6f);
		if (whole && fs > 7.0f) {
			char nm[8];
			midi_name(m, nm, sizeof nm);
			draw_text(d, nm, x + 3.0f, yy - fs - 1.0f, fs, 1, 0);
		}
	}

	/* 历史曲线 */
	int cap = 512;
	int cnt = d->pitch_cnt < cap ? d->pitch_cnt : cap;
	if (cnt > 1) {
		pv_begin();
		float px0 = 0.0f, py0 = 0.0f;
		bool have = false;
		for (int i = 0; i < cnt; i++) {
			int idx = (d->pitch_pos - cnt + i + cap * 2) % cap;
			float f = d->pitch_hist[idx];
			if (f <= 0.0f) { have = false; continue; }
			float tx = x + 2.0f + (w - 4.0f) * (float)i / (float)(cnt - 1);
			float lf = log2f(f);
			float ty = y + h - (lf - lf0) / span * (h - 4.0f) - 2.0f;
			if (ty < y + 1.0f) ty = y + 1.0f;
			if (ty > y + h - 1.0f) ty = y + h - 1.0f;
			if (have)
				pv_line(d, px0, py0, tx, ty, fmaxf(1.0f, h * 0.006f),
					pv_c3(1.0f, 70 / 255.f, 70 / 255.f));
			px0 = tx; py0 = ty; have = true;
		}
		/* 笔尖 */
		float penx = x + w - 8.0f;
		pv_line(d, penx, y + 3.0f, penx, y + h - 3.0f, 1.0f,
			pv_c3a(255 / 255.f, 90 / 255.f, 90 / 255.f, 0.5f));
		pv_disc(d, penx, py0, fmaxf(2.0f, h * 0.02f), pv_c3(230 / 255.f, 230 / 255.f, 230 / 255.f), 14);
		pv_flush(d);
	}

	char nm[8];
	int midi = (int)(69.0f + 12.0f * log2f(fmaxf(d->pitch_hz, 1.0f)));
	midi_name(midi, nm, sizeof nm);
	draw_text(d, nm, x + w - 4.0f, y + 3.0f, fmaxf(8.0f, h * 0.05f), 0, 2);
}


/* SpeakerMeter：低频（sub）与高频（tweet）能量对比 */
static void render_speaker(struct pyviz_data *d, float x, float y, float w, float h)
{
	/* 对齐 SpeakerMeter.py draw_subwoofer / draw_tweeter：波纹环 + 盆体 + 亮度随能量 */
	draw_rect(d, x, y, w, h, 10 / 255.f, 11 / 255.f, 15 / 255.f, 1.0f);
	int nb = d->nb > 4 ? d->nb : 4;
	float sub_e = 0.0f, tw_e = 0.0f;
	int nn = nb / 6 > 1 ? nb / 6 : 1;
	for (int i = 0; i < nn; i++)
		sub_e += d->bands[i];
	for (int i = nb - nn; i < nb; i++)
		tw_e += d->bands[i];
	sub_e /= (float)nn;
	tw_e /= (float)nn;
	float subf = (sub_e + 90.0f) / 90.0f;
	float twf = (tw_e + 90.0f) / 90.0f;
	if (subf < 0.0f)
		subf = 0.0f;
	if (subf > 1.0f)
		subf = 1.0f;
	if (twf < 0.0f)
		twf = 0.0f;
	if (twf > 1.0f)
		twf = 1.0f;

	float base = fminf(w, h);
	float sub_r = base * 0.20f, tw_r = base * 0.13f;
	if (sub_r < 4.0f)
		sub_r = 4.0f;
	if (tw_r < 3.0f)
		tw_r = 3.0f;
	float cy = y + h * 0.5f;
	float scx = x + w * 0.25f, tcx = x + w * 0.75f;
	float kk = sub_r / 216.0f;   /* 尺寸缩放基准（脚本 1080 高对应 216） */

	/* 波纹环：能量过门槛压入，年龄逐帧递增 */
	if (subf > 0.30f && d->spk_sub_n < 14) {
		d->spk_sub_age[d->spk_sub_n] = 0.0f;
		d->spk_sub_str[d->spk_sub_n] = subf;
		d->spk_sub_n++;
	}
	if (twf > 0.40f && d->spk_tw_n < 10) {
		d->spk_tw_age[d->spk_tw_n] = 0.0f;
		d->spk_tw_str[d->spk_tw_n] = twf;
		d->spk_tw_n++;
	}

	pv_begin();
	for (int i = 0; i < d->spk_sub_n; i++) {
		float age = d->spk_sub_age[i], st = d->spk_sub_str[i];
		float rr = sub_r + (10.0f + age * (10.0f + 22.0f * st)) * kk;
		float al = (1.0f - age / 14.0f) * 130.0f * st / 255.0f;
		if (al <= 0.0f)
			continue;
		float cr = (age < 7.0f) ? 40 / 255.f : 20 / 255.f;
		float cg = (age < 7.0f) ? 90 / 255.f : 30 / 255.f;
		float cb = (age < 7.0f) ? 200 / 255.f : 60 / 255.f;
		pv_band(d, scx, cy, rr - 2.0f * kk, rr, 0.0f, 2.0f * (float)M_PI,
			pv_c3a(cr, cg, cb, al), 40);
	}
	/* 外框 */
	pv_band(d, scx, cy, sub_r + 6.0f * kk, sub_r + 8.0f * kk, 0.0f,
		2.0f * (float)M_PI, pv_c3(55 / 255.f, 60 / 255.f, 72 / 255.f), 44);
	/* 盆体（膨胀） */
	float bulge = 1.0f + 0.12f * subf;
	float sub_in = sub_r * bulge;
	pv_disc(d, scx, cy, sub_in, pv_c3(20 / 255.f, 30 / 255.f, 60 / 255.f), 44);
	{
		float face = 40.0f + 90.0f * subf;
		float f2 = face + 40.0f;
		if (f2 > 255.0f)
			f2 = 255.0f;
		pv_disc(d, scx, cy, sub_in * 0.72f,
			pv_c3(face / 3.0f / 255.0f, face / 255.0f, f2 / 255.0f), 40);
	}
	pv_disc(d, scx, cy, sub_in * 0.30f, pv_c3(18 / 255.f, 22 / 255.f, 30 / 255.f), 28);
	if (subf > 0.55f) {
		float gl = (subf - 0.55f) / 0.45f * 180.0f / 255.0f;
		pv_band(d, scx, cy, sub_in + 2.0f * kk, sub_in + 5.0f * kk, 0.0f,
			2.0f * (float)M_PI, pv_c3a(110 / 255.f, 190 / 255.f, 1.0f, gl), 44);
	}

	/* 高音波纹 */
	for (int i = 0; i < d->spk_tw_n; i++) {
		float age = d->spk_tw_age[i], st = d->spk_tw_str[i];
		float rr = tw_r + (6.0f + age * (7.0f + 15.0f * st)) * kk;
		float al = (1.0f - age / 10.0f) * 150.0f * st / 255.0f;
		if (al <= 0.0f)
			continue;
		float cr = (age < 5.0f) ? 220 / 255.f : 60 / 255.f;
		float cg = (age < 5.0f) ? 130 / 255.f : 35 / 255.f;
		float cb = (age < 5.0f) ? 40 / 255.f : 10 / 255.f;
		pv_band(d, tcx, cy, rr - 2.0f * kk, rr, 0.0f, 2.0f * (float)M_PI,
			pv_c3a(cr, cg, cb, al), 36);
	}
	/* 号角梯形外框 */
	{
		float hw = tw_r * 1.7f;
		float x1 = tcx - hw * 0.45f, y1 = cy - tw_r * 0.55f;
		float x2 = tcx + hw * 0.45f, y2 = y1;
		float x3 = tcx + hw * 0.90f, y3 = cy + tw_r * 0.90f;
		float x4 = tcx - hw * 0.90f, y4 = y3;
		float lw = fmaxf(1.0f, 2.0f * kk);
		float pr = 55 / 255.f, pg = 60 / 255.f, pb = 72 / 255.f;
		pv_line(d, x1, y1, x2, y2, lw, pv_c3(pr, pg, pb));
		pv_line(d, x2, y2, x3, y3, lw, pv_c3(pr, pg, pb));
		pv_line(d, x3, y3, x4, y4, lw, pv_c3(pr, pg, pb));
		pv_line(d, x4, y4, x1, y1, lw, pv_c3(pr, pg, pb));
	}
	/* 振膜 */
	float tw_in = tw_r * (1.0f + 0.15f * twf);
	pv_disc(d, tcx, cy, tw_in, pv_c3(60 / 255.f, 35 / 255.f, 10 / 255.f), 40);
	{
		float face = 120.0f + 100.0f * twf;
		float f2 = face - 40.0f;
		float f3 = face - 90.0f;
		if (f2 < 0.0f)
			f2 = 0.0f;
		if (f3 < 0.0f)
			f3 = 0.0f;
		pv_disc(d, tcx, cy, tw_in * 0.62f,
			pv_c3(face / 255.0f, f2 / 255.0f, f3 / 255.0f), 36);
	}
	if (twf > 0.5f) {
		float gl = (twf - 0.5f) / 0.5f * 190.0f / 255.0f;
		pv_band(d, tcx, cy, tw_in + 2.0f * kk, tw_in + 5.0f * kk, 0.0f,
			2.0f * (float)M_PI, pv_c3a(1.0f, 220 / 255.f, 120 / 255.f, gl), 40);
	}
	pv_flush(d);

	float fs = fmaxf(7.0f, base * 0.075f);
	if (fs > 26.0f)
		fs = 26.0f;
	draw_text(d, "SUBWOOFER", scx, cy + sub_in + 30.0f * kk, fs,
		  0, 1);
	draw_text(d, "TWEETER", tcx, cy + tw_in + 30.0f * kk, fs, 0, 1);

	/* 环年龄递增并清理 */
	for (int i = 0; i < d->spk_sub_n; i++)
		d->spk_sub_age[i] += 1.0f;
	int w2 = 0;
	for (int i = 0; i < d->spk_sub_n; i++) {
		if (d->spk_sub_age[i] < 14.0f) {
			d->spk_sub_age[w2] = d->spk_sub_age[i];
			d->spk_sub_str[w2] = d->spk_sub_str[i];
			w2++;
		}
	}
	d->spk_sub_n = w2;
	for (int i = 0; i < d->spk_tw_n; i++)
		d->spk_tw_age[i] += 1.0f;
	w2 = 0;
	for (int i = 0; i < d->spk_tw_n; i++) {
		if (d->spk_tw_age[i] < 10.0f) {
			d->spk_tw_age[w2] = d->spk_tw_age[i];
			d->spk_tw_str[w2] = d->spk_tw_str[i];
			w2++;
		}
	}
	d->spk_tw_n = w2;
}


/* VibrationMeter：低频振动环 */
static void render_vibration(struct pyviz_data *d, float x, float y, float w, float h)
{
	/* 对齐 VibrationMeter.py：270° 表盘 + 28 刻度 + 红指针 + 峰值三角 + 百分比 */
	float amp = d->vib_r;
	if (amp < 0.0f)
		amp = 0.0f;
	if (amp > 1.0f)
		amp = 1.0f;
	float pk = d->vib_pk;
	if (pk < 0.0f)
		pk = 0.0f;
	if (pk > 1.0f)
		pk = 1.0f;
	draw_rect(d, x, y, w, h, 16 / 255.f, 17 / 255.f, 21 / 255.f, 1.0f);
	float rpar = (float)par(d, "vibration", "radius");
	if (rpar < 10.0f)
		rpar = 220.0f;
	float base = fminf(w, h);
	float rad = base * 0.20f * (rpar / 220.0f);
	if (rad < 6.0f)
		rad = 6.0f;
	float kk = rad / 216.0f;
	float cx = x + w * 0.5f, cy = y + h * 0.5f;

	pv_begin();
	/* 外圈震动波纹 3 层 */
	for (int k = 0; k < 3; k++) {
		float rr = rad + (8.0f + k * 14.0f) * kk;
		float al = fmaxf(0.0f, 120.0f - k * 35.0f) * (0.3f + 0.7f * amp) / 255.0f;
		if (al <= 0.0f)
			continue;
		pv_band(d, cx, cy, rr - 2.0f * kk, rr, 0.0f, 2.0f * (float)M_PI,
			pv_c3a(1.0f, 120 / 255.f, 90 / 255.f, al), 40);
	}
	/* 表盘底 + 描边 */
	pv_disc(d, cx, cy, rad, pv_c3(30 / 255.f, 32 / 255.f, 40 / 255.f), 48);
	pv_band(d, cx, cy, rad - 2.0f * kk, rad, 0.0f, 2.0f * (float)M_PI,
		pv_c3(70 / 255.f, 75 / 255.f, 85 / 255.f), 48);
	/* 刻度：-135° 起 270° 共 28 段 */
	for (int i = 0; i <= 28; i++) {
		float t = (float)i / 28.0f;
		float ang = (-135.0f + 270.0f * t) * 3.14159265f / 180.0f;
		float r0 = rad * 0.85f;
		float r1 = rad * ((i % 4 == 0) ? 0.95f : 0.90f);
		float ca = cosf(ang), sa = sinf(ang);
		float lw = (i % 4 == 0) ? fmaxf(1.5f, 2.0f * kk) : fmaxf(1.0f, kk);
		if (i % 4 == 0)
			pv_line(d, cx + ca * r0, cy + sa * r0, cx + ca * r1, cy + sa * r1,
				lw, pv_c3(180 / 255.f, 185 / 255.f, 195 / 255.f));
		else
			pv_line(d, cx + ca * r0, cy + sa * r0, cx + ca * r1, cy + sa * r1,
				lw, pv_c3a(180 / 255.f, 185 / 255.f, 195 / 255.f, 120 / 255.f));
	}
	/* 指针 */
	{
		float ang = (-135.0f + 270.0f * amp) * 3.14159265f / 180.0f;
		pv_line(d, cx, cy, cx + cosf(ang) * rad * 0.75f,
			cy + sinf(ang) * rad * 0.75f, fmaxf(2.0f, 3.0f * kk),
			pv_c3(1.0f, 90 / 255.f, 70 / 255.f));
	}
	pv_disc(d, cx, cy, fmaxf(3.0f, 6.0f * kk), pv_c3(1.0f, 90 / 255.f, 70 / 255.f), 20);
	/* 峰值小三角 */
	{
		float ang = (-135.0f + 270.0f * pk) * 3.14159265f / 180.0f;
		float px = cx + cosf(ang) * rad * 0.82f;
		float py = cy + sinf(ang) * rad * 0.82f;
		float s5 = fmaxf(3.0f, 5.0f * kk);
		pv_tri(d, px, py - s5, px - s5, py + s5 * 0.8f, px + s5, py + s5 * 0.8f,
		       pv_c3a(1.0f, 1.0f, 1.0f, 0.85f));
	}
	pv_flush(d);

	float fs = fmaxf(8.0f, rad * 0.08f);
	char buf[16];
	snprintf(buf, sizeof(buf), "%d%%", (int)(amp * 100.0f));
	draw_text(d, buf, cx, cy + rad * 0.45f, fs, 0, 1);
	float lfs = fmaxf(7.0f, rad * 0.055f);
	draw_text(d, "VIBRATION", cx, cy + rad + 10.0f * kk, lfs, 1, 1);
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
	float dbmin = (float)par(d, "vu", "db_min");
	float span = (float)(par(d, "vu", "db_max") - par(d, "vu", "db_min"));
	if (span < 1.0f) span = 60.0f;
	/* 弹道（dB）已在 analyze() 里算好，这里只做归一化；peak_hold 关掉就走同一套回落 */
	float lvl = (d->vu_db - dbmin) / span;
	if (lvl < 0) lvl = 0;
	if (lvl > 1) lvl = 1;
	float smooth = lvl;
	d->smooth = smooth;
	float pk = (d->vu_pk_db - dbmin) / span;
	if (pk < 0) pk = 0;
	if (pk > 1) pk = 1;
	if (par(d, "vu", "peak_hold") <= 0.5)
		pk = smooth;
	d->vu_hold = pk;
	pthread_mutex_unlock(&d->lock);

	if (!d->solid) return;
	if (!d->white) d->white = make_white();

	float W = (float)d->width, H = (float)d->height;
	/* 媒体必须真正播放，音频才会走 on_audio 进来；与是否显示画面无关 */
	if (d->media && !d->media_started) {
		d->media_started = true;
		obs_source_media_restart(d->media);
	}
	if (d->media && d->media_show) {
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
	/* 模块叠放次序：按 mod_layer 升序（大的后画=更前），同层保持原索引 */
	int ord[MAX_MODS];
	for (int i = 0; i < MAX_MODS; i++) ord[i] = i;
	for (int i = 1; i < MAX_MODS; i++) {
		int v = ord[i], j = i - 1;
		while (j >= 0 && d->mod_layer[ord[j]] > d->mod_layer[v]) {
			ord[j + 1] = ord[j];
			j--;
		}
		ord[j + 1] = v;
	}
	for (int oi = 0; oi < MAX_MODS; oi++) {
		int i = ord[oi];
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
		d->cur_ix = ix; d->cur_iy = iy; d->cur_iw = iw; d->cur_ih = ih;
		d->cur_cw = cw; d->cur_ch = ch; d->cur_rot = rot;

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
			if (par(d, "spec2d", "linear") >= 0.0f)
				render_legend(d, 0.0f, 0.0f, cw, ch);
		} else if (!strcmp(id, "spec3d")) {
			/* 3D 频谱以 1920x1080 为设计基准，再整体缩放到模块框：
			   框怎么改，整块 3D 画面（含背景、墙、对象）就怎么跟着缩，
			   不会出现"背景铺满一块、内容只占一角"的割裂感 */
			float sxd = 1920.0f, syd = 1080.0f;
			gs_matrix_push();
			gs_matrix_scale3f(cw / sxd, ch / syd, 1.0f);
			render_spec3d(d, 0.0f, 0.0f, sxd, syd);
			gs_matrix_pop();
		}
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
		else if (!strcmp(id, "noisegate"))
			render_noisegate(d, 0.0f, 0.0f, cw, ch);
		else if (!strcmp(id, "phase"))
			render_phase(d, 0.0f, 0.0f, cw, ch);
		else if (!strcmp(id, "pitch"))
			render_pitch(d, 0.0f, 0.0f, cw, ch);
		else if (!strcmp(id, "speaker"))
			render_speaker(d, 0.0f, 0.0f, cw, ch);
		else if (!strcmp(id, "vibration"))
			render_vibration(d, 0.0f, 0.0f, cw, ch);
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
	for (int q = 0; q < MODS[i].nparams && q < 32; q++) {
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
		snprintf(k, sizeof k, "layer_%s", MODS[i].id);
		obs_data_set_default_int(s, k, i);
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
		for (int q = 0; q < MODS[i].nparams && q < 32; q++) {
			char pk[96];
			snprintf(pk, sizeof pk, "%s_%s", MODS[i].id, MODS[i].params[q].key);
			d->mp[i][q] = MODS[i].params[q].is_bool
				? (obs_data_get_bool(s, pk) ? 1.0 : 0.0)
				: obs_data_get_double(s, pk);
		}
	}
	obj_load_settings(d, s);
	int nbv = (int)d->mp[1][0];   /* spec2d.bands（spec2d 参数表第 1 项） */
	if (nbv < 8) nbv = 8;
	if (nbv > BANDS) nbv = BANDS;
	d->nb = nbv;

	for (int i = 0; i < MAX_MODS; i++) {
		char k[64];
		snprintf(k, sizeof k, "on_%s", MODS[i].id);
		d->mod_on[i] = obs_data_get_bool(s, k);
		snprintf(k, sizeof k, "rot_%s", MODS[i].id);
		d->mod_rot[i] = (int)obs_data_get_int(s, k) & 3;
		snprintf(k, sizeof k, "layer_%s", MODS[i].id);
		d->mod_layer[i] = (int)obs_data_get_int(s, k);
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
		}
		/* 只有真正缺值时（宽或高为 0）才回退默认布局；判定必须放在读满 4 个值之后 */
		if (d->rect[i][2] <= 0.0f || d->rect[i][3] <= 0.0f) {
			for (int q = 0; q < 4; q++)
				d->rect[i][q] = DEF_RECT[i][q];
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
	d->rms_db = -120.0f;
	d->peak_db = -120.0f;
	d->vu_db = -120.0f;
	d->vu_pk_db = -120.0f;
	d->loud_db = -90.0f;
	d->loud_pk = -90.0f;
	d->ng_since = 0.0f;
	d->pitch_pos = 0;
	d->pitch_cnt = 0;
	d->vib_r = 0.0f;
	d->thr_smooth = 0.0f;
	/* 音频轨道默认分配到 1 号轨，避免混音器里显示"未分配" */
	obs_source_set_audio_mixers(source, 0x1);
	for (int gi = 0; gi < 95; gi++) {
		d->glyph[gi] = make_glyph(gi, 255);
		d->glyph_dim[gi] = make_glyph(gi, 205);
	}

	d->media = obs_source_create_private("ffmpeg_source", "pyviz-内核媒体", NULL);
	if (d->media) {
		obs_source_inc_showing(d->media);
		obs_source_inc_active(d->media);
		obs_source_add_audio_capture_callback(d->media, on_audio, d);
		sync_media(d, settings);
		blog(LOG_INFO, "[pyviz] 内嵌原版媒体源已创建 active=%d showing=%d",
		     (int)obs_source_active(d->media), (int)obs_source_showing(d->media));
	}

	obs_enter_graphics();
	{
		char *ep = obs_module_file("poly.effect");
		if (ep) {
			d->poly = gs_effect_create_from_file(ep, NULL);
			bfree(ep);
		}
		if (!d->poly)
			blog(LOG_WARNING, "[pyviz] poly.effect 加载失败（3D 频谱会空白）");
	}
	obs_leave_graphics();
	d->solid = obs_get_base_effect(OBS_EFFECT_SOLID);
	if (d->solid)
		d->col = gs_effect_get_param_by_name(d->solid, "color");

	blog(LOG_INFO, "[pyviz] 创建 媒体源(高级) %ux%u（音频来自内嵌媒体）", d->width, d->height);
	return d;
}

static void pyviz_destroy(void *data)
{
	struct pyviz_data *d = (struct pyviz_data *)data;
	for (int k = 0; k < PV_NOBJ; k++) {
		if (d->objs[k].tex) gs_texture_destroy(d->objs[k].tex);
		bfree(d->objs[k].path);
		bfree(d->objs[k].text);
		bfree(d->objs[k].tex_path);
		bfree(d->objs[k].name);
	}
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
	if (d->poly) { obs_enter_graphics(); gs_effect_destroy(d->poly); d->poly = NULL; obs_leave_graphics(); }
	obs_enter_graphics();
	for (int gi = 0; gi < 95; gi++) {
		if (d->glyph[gi]) { gs_texture_destroy(d->glyph[gi]); d->glyph[gi] = NULL; }
		if (d->glyph_dim[gi]) { gs_texture_destroy(d->glyph_dim[gi]); d->glyph_dim[gi] = NULL; }
	}
	obs_leave_graphics();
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
static bool pyviz_layer_click(obs_properties_t *props, obs_property_t *prop, void *data);

/* 参数键名是纯整数语义（柱数/频段/度/周期等），用数值框而不是滑条 */
static bool pv_is_int_param(const char *k)
{
	static const char *ints[] = {
		"bars", "rows", "bands", "fmin", "fmax", "db_min", "db_max",
		"osc_period", "osc_angle", "pitch", "yaw_offset", "points",
		"frame_ms", "window", "hold", "seg", "line_width", "font_size",
		"size", "width", "height", "sub_max", "tweet_min", "radius",
		"lowpass", "thickness", "release_ms", "peak_hold",
	};
	for (size_t i = 0; i < sizeof(ints) / sizeof(ints[0]); i++)
		if (!strcmp(k, ints[i]))
			return true;
	return false;
}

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
	if (d) {
		char ord[512];
		pv_layer_order_text(d, ord, sizeof ord);
		obs_properties_add_text(p, "obj_order", ord, OBS_TEXT_INFO);
	}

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

	/* 对象层：对应脚本 --image-add / --text-add（obj-rot-* / thickness / solid / clip） */
	for (int k = 0; k < PV_NOBJ; k++) {
		char gname[32], key[64];
		snprintf(gname, sizeof gname, "对象层 %d", k + 1);
		obs_properties_t *os = obs_properties_create();
		snprintf(key, sizeof key, "obj%d_kind", k + 1);
		obs_property_t *pl = obs_properties_add_list(os, key, "类型",
			OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
		obs_property_list_add_int(pl, "关闭", 0);
		obs_property_list_add_int(pl, "图像（--image-add）", 1);
		obs_property_list_add_int(pl, "文本（--text-add）", 2);
		snprintf(key, sizeof key, "obj%d_name", k + 1);
		obs_properties_add_text(os, key, "图层名（层级总览里显示）", OBS_TEXT_DEFAULT);
		snprintf(key, sizeof key, "obj%d_layer", k + 1);
		obs_property_t *ply = obs_properties_add_int(os, key,
			"层级 layer（负=柱条之后，正=柱条之前，越大越前）", -50, 50, 1);
		obs_property_set_long_description(ply,
			"等于 PS 图层面板里的叠放次序：负层被频谱柱条遮挡，正层压在柱条上，"
			"同一侧按数值从小到大绘制（大的在上）");
		{
			const char *ops[4] = {"top", "up", "dn", "bot"};
			const char *labs[4] = {"置顶", "上移一层", "下移一层", "置底"};
			for (int oq = 0; oq < 4; oq++) {
				snprintf(key, sizeof key, "obj%d_%s", k + 1, ops[oq]);
				obs_properties_add_button2(os, key, labs[oq],
					pyviz_layer_click, d);
			}
		}
		snprintf(key, sizeof key, "obj%d_path", k + 1);
		obs_properties_add_text(os, key, "图像绝对路径", OBS_TEXT_DEFAULT);
		snprintf(key, sizeof key, "obj%d_text", k + 1);
		obs_properties_add_text(os, key, "文本内容", OBS_TEXT_DEFAULT);
		snprintf(key, sizeof key, "obj%d_x", k + 1);
		obs_properties_add_float_slider(os, key, "位置 x（-1..1）", -1.0, 1.0, 0.01);
		snprintf(key, sizeof key, "obj%d_y", k + 1);
		obs_properties_add_float_slider(os, key, "位置 y（0..1 纵深）", 0.0, 1.0, 0.01);
		snprintf(key, sizeof key, "obj%d_z", k + 1);
		obs_properties_add_float_slider(os, key, "高度 z", 0.0, 1.5, 0.01);
		snprintf(key, sizeof key, "obj%d_scale", k + 1);
		obs_properties_add_float_slider(os, key, "图像宽度比 scale", 0.02, 1.0, 0.01);
		snprintf(key, sizeof key, "obj%d_size", k + 1);
		obs_properties_add_float_slider(os, key, "文本字号 size", 8.0, 120.0, 1.0);
		snprintf(key, sizeof key, "obj%d_alpha", k + 1);
		obs_properties_add_float_slider(os, key, "透明度 alpha", 0.0, 1.0, 0.01);
		snprintf(key, sizeof key, "obj%d_thick", k + 1);
		obs_properties_add_float_slider(os, key, "挤出厚度 thickness", 0.0, 0.5, 0.01);
		snprintf(key, sizeof key, "obj%d_rot_x", k + 1);
		obs_properties_add_float_slider(os, key, "obj-rot-x", -180.0, 180.0, 1.0);
		snprintf(key, sizeof key, "obj%d_rot_y", k + 1);
		obs_properties_add_float_slider(os, key, "obj-rot-y", -180.0, 180.0, 1.0);
		snprintf(key, sizeof key, "obj%d_rot_z", k + 1);
		obs_properties_add_float_slider(os, key, "obj-rot-z（平面内旋转）", -180.0, 180.0, 1.0);
		snprintf(key, sizeof key, "obj%d_box_w", k + 1);
		obs_properties_add_float_slider(os, key, "文本换行宽度 box-w", 0.0, 1.0, 0.01);
		snprintf(key, sizeof key, "obj%d_solid", k + 1);
		obs_properties_add_bool(os, key, "图像也做挤出（solid）");
		snprintf(key, sizeof key, "obj%d_clip", k + 1);
		obs_properties_add_bool(os, key, "被柱条遮挡（clip）");
		snprintf(key, sizeof key, "obj%d_float", k + 1);
		obs_properties_add_bool(os, key, "贴到最前（text-float）");
		snprintf(key, sizeof key, "obj%d_keys", k + 1);
		obs_property_t *pk = obs_properties_add_text(os, key,
			"关键帧（每行：秒 类型 属性）\n例：0 b:0.25,0.1,0.25,1 x=-0.3,y=0.2\n3 l x=0.3,y=0.2,rot-z=180",
			OBS_TEXT_MULTILINE);
		obs_property_set_long_description(pk,
			"类型 l=线性，b:x1,y1,x2,y2=贝塞尔；属性 x y z scale alpha thick size rot-x rot-y rot-z；"
			"段间曲线由后一帧决定，早于首帧取首帧、晚于末帧取末帧");
		obs_properties_add_group(p, gname, gname, OBS_GROUP_NORMAL, os);
	}
	for (int i = 0; i < MAX_MODS; i++) {
		char k[64];
		snprintf(k, sizeof k, "on_%s", MODS[i].id);
		obs_properties_t *sub = obs_properties_create();
		{
			char lk[64];
			snprintf(lk, sizeof lk, "layer_%s", MODS[i].id);
			obs_property_t *pl = obs_properties_add_int(sub, lk,
				"层级 layer（越大越前，可与其他模块/对象交叉）", -50, 50, 1);
			obs_property_set_long_description(pl,
				"13 个模块共用一套叠放次序：默认按模块顺序（VU→Vibration）；"
				"改大就叠到别模块之上。spec3d 的对象层跟随本模块的层级。");
		}
		for (int q = 0; q < MODS[i].nparams; q++) {
			char pk[96];
			snprintf(pk, sizeof pk, "%s_%s", MODS[i].id,
				 MODS[i].params[q].key);
			if (MODS[i].params[q].is_bool) {
				obs_properties_add_bool(sub, pk, MODS[i].params[q].label);
				continue;
			}
			/* 枚举型参数用下拉菜单，别让用户去拖数字滑条 */
			if (!strcmp(MODS[i].params[q].key, "gradient")) {
				obs_property_t *pl = obs_properties_add_list(sub, pk,
					"渐变类型（--gradient）", OBS_COMBO_TYPE_LIST,
					OBS_COMBO_FORMAT_INT);
				obs_property_list_add_int(pl, "角度 angular", 0);
				obs_property_list_add_int(pl, "线性 linear", 1);
				obs_property_list_add_int(pl, "径向 radial", 2);
				obs_property_list_add_int(pl, "对称 reflected", 3);
				obs_property_list_add_int(pl, "菱形 diamond", 4);
				continue;
			}
			/* 纯整数参数用数值输入框（可精确键入，步进 1） */
			if (pv_is_int_param(MODS[i].params[q].key)) {
				if (MODS[i].params[q].min >= -99999.0 &&
				    MODS[i].params[q].max <= 99999.0)
					obs_properties_add_int(sub, pk,
						MODS[i].params[q].label,
						(int)MODS[i].params[q].min,
						(int)MODS[i].params[q].max, 1);
				else
					obs_properties_add_int_slider(sub, pk,
						MODS[i].params[q].label,
						(int)MODS[i].params[q].min,
						(int)MODS[i].params[q].max, 1);
				continue;
			}
			{
				double span = MODS[i].params[q].max -
					      MODS[i].params[q].min;
				double step = span > 50.0 ? 0.5 : 0.01;
				obs_properties_add_float_slider(sub, pk,
					MODS[i].params[q].label,
					MODS[i].params[q].min,
					MODS[i].params[q].max, step);
			}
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

/* 对象层级按钮：置顶 / 上移一层 / 下移一层 / 置底 */
static bool pyviz_layer_click(obs_properties_t *props, obs_property_t *prop, void *data)
{
	(void)props;
	struct pyviz_data *d = (struct pyviz_data *)data;
	if (!d || !d->source) return false;
	const char *nm = obs_property_name(prop);
	if (!nm) return false;
	const char *us = strrchr(nm, '_');
	if (!us) return false;
	int idx = atoi(nm + 3) - 1;
	if (idx < 0 || idx >= PV_NOBJ) return false;

	int lo = 999, hi = -999;
	for (int k = 0; k < PV_NOBJ; k++) {
		if (d->objs[k].kind <= 0) continue;
		if (d->objs[k].layer < lo) lo = d->objs[k].layer;
		if (d->objs[k].layer > hi) hi = d->objs[k].layer;
	}
	int nv = d->objs[idx].layer;
	if (!strcmp(us + 1, "top")) nv = (hi > -999 ? hi : 0) + 1;
	else if (!strcmp(us + 1, "bot")) nv = (lo < 999 ? lo : 0) - 1;
	else if (!strcmp(us + 1, "up")) nv = d->objs[idx].layer + 1;
	else if (!strcmp(us + 1, "dn")) nv = d->objs[idx].layer - 1;
	if (nv > 50) nv = 50;
	if (nv < -50) nv = -50;

	obs_data_t *st = obs_source_get_settings(d->source);
	char lk[64];
	snprintf(lk, sizeof lk, "obj%d_layer", idx + 1);
	obs_data_set_int(st, lk, nv);
	obs_source_update(d->source, st);
	obs_data_release(st);
	return true;
}

struct obs_source_info pyviz_source = {
	.id = PYVIZ_ID,
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_AUDIO | OBS_SOURCE_CUSTOM_DRAW |
			 OBS_SOURCE_SRGB | OBS_SOURCE_CONTROLLABLE_MEDIA,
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
