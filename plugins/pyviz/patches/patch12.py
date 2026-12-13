import io
p='pyviz.c'
s=io.open(p,encoding='utf-8').read()

# ---- 1) 模块数 8 -> 13 ----
assert '#define MAX_MODS 8' in s
s = s.replace('#define MAX_MODS 8', '#define MAX_MODS 13', 1)

# ---- 2) 替换 MODS 表（参数按各脚本真实 argparse） ----
a = s.index('static const struct mod_def MODS[MAX_MODS] = {')
b = s.index('};', a) + 2
NEW_MODS = '''static const struct mod_def MODS[MAX_MODS] = {
	{"vu", "VU_Meter", "VU_Meter.py", 9, {
		{"db_min", "最低电平 (dB)", -54, -90, 0, false},
		{"db_max", "最高电平 (dB)", 6, 0, 24, false},
		{"release", "回落速度", 0.5, 0, 3, false},
		{"release_db", "回落 dB/s", 20, 0, 80, false},
		{"window", "窗口 (ms)", 35, 5, 200, false},
		{"seg", "分段数", 8, 3, 32, false},
		{"peak_hold", "峰值保持", 1, 0, 1, true},
		{"peak_release", "峰值下落", 1.2, 0, 3, false},
		{"legend", "显示刻度", 0, 0, 1, true},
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
	{"spec3d", "Spectrum3DAudacious", "Spectrum3DAudacious.py", 7, {
		{"bars", "横向柱数", 28, 8, 64, false},
		{"rows", "纵深层数", 36, 4, 96, false},
		{"fmin", "最低频率 (Hz)", 40, 20, 200, false},
		{"fmax", "最高频率 (Hz)", 14000, 1000, 20000, false},
		{"db_min", "下限电平 (dB)", -85, -120, -20, false},
		{"db_max", "上限电平 (dB)", -5, -40, 20, false},
		{"hue_offset", "色相偏移", 0.5, 0, 1, false},
	}},
	{"osc", "Oscilloscope", "Oscilloscope.py", 4, {
		{"points", "采样点数", 200, 64, 256, false},
		{"line_width", "线宽 (px)", 3, 1, 12, false},
		{"scale", "幅度", 0.8, 0.1, 2, false},
		{"show_peaks", "峰谷线", 0, 0, 1, true},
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
};'''
s = s[:a] + NEW_MODS + s[b:]

# ---- 3) DEF_RECT 13 行 ----
a = s.index('const float DEF_RECT[MAX_MODS][4] = {')
b = s.index('};', a) + 2
NEW_RECT = '''const float DEF_RECT[MAX_MODS][4] = {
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
};'''
s = s[:a] + NEW_RECT + s[b:]

# ---- 4) struct 新字段 ----
old = '''	float vu_hold;              /* 峰值保持线 */
	int hold_cnt;
	float thr_smooth;           /* 低频推力平滑 */'''
assert old in s
new = '''	float vu_hold;              /* 峰值保持线 */
	int hold_cnt;
	float thr_smooth;           /* 低频推力平滑 */
	bool gate_open;             /* 噪声门状态 */
	int gate_cnt;               /* 关门保持计数 */
	float phase_corr;           /* 相位相关度 -1..1 */
	float pitch_hz, pitch_conf; /* 音高与置信 */
	float vib_r;                /* 振动表当前幅度 */'''
s = s.replace(old, new, 1)

# ---- 5) 参数按名字取（避免下标错位） ----
old = '''static void fft(float *re, float *im, int n)'''
assert old in s
new = '''/* 按 "模块id + 参数名" 取参数值，参数表顺序变了也不用改渲染代码 */
static double par(struct pyviz_data *d, const char *mid, const char *key)
{
	for (int i = 0; i < MAX_MODS; i++) {
		if (strcmp(MODS[i].id, mid)) continue;
		for (int q = 0; q < MODS[i].nparams && q < 12; q++)
			if (!strcmp(MODS[i].params[q].key, key))
				return d->mp[i][q];
		break;
	}
	return 0.0;
}

static void fft(float *re, float *im, int n)'''
s = s.replace(old, new, 1)

io.open(p,'w',encoding='utf-8').write(s)
print('patch12 ok')
