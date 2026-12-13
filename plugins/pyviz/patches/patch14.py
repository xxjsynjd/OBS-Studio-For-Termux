import io
p='pyviz.c'
s=io.open(p,encoding='utf-8').read()

a = s.index('static void render_vu(struct pyviz_data *d,')
b = s.index('static void render_placeholder(struct pyviz_data *d,')

NEW = r'''static void render_vu(struct pyviz_data *d, float x, float y, float w, float h,
		      float lvl, float pk)
{
	float pad = (w < h ? w : h) * 0.06f;
	bool horiz = w >= h * 1.6f;
	int seg = (int)par(d, "vu", "seg");
	if (seg < 1) seg = 8;
	bool legend = par(d, "vu", "legend") > 0.5;
	draw_rect(d, x, y, w, h, 0.06f, 0.07f, 0.09f, 0.92f);
	if (horiz) {
		float len = w - pad * 2, th = h - pad * 2, bl = len * lvl;
		/* 分段格 */
		for (int i = 0; i < seg; i++) {
			float t0 = (float)i / (float)seg, t1 = (float)(i + 1) / (float)seg;
			float sx = x + pad + len * t0;
			float sw2 = len * (t1 - t0) - 1.5f;
			if (sw2 < 1.0f) sw2 = 1.0f;
			int lit = lvl >= t1 - 0.0001f;
			float r = t0 < 0.5f ? 0.2f : (t0 < 0.8f ? 1.0f : 1.0f);
			float g = t0 < 0.5f ? 0.78f : (t0 < 0.8f ? 0.72f : 0.25f);
			float b2 = t0 < 0.5f ? 0.42f : 0.2f;
			draw_rect(d, sx, y + pad, sw2, th, r, g, b2, lit ? 1.0f : 0.12f);
		}
		(void)bl;
		if (pk > 0.001f)
			draw_rect(d, x + pad + len * pk - 1.5f, y + pad, 3.0f, th,
				  1.0f, 0.78f, 0.20f, 1.0f);
	} else {
		float th2 = h - pad * 2, wd = w - pad * 2, bh = th2 * lvl;
		draw_rect(d, x + pad, y + pad + (th2 - bh), wd, bh, 0.20f, 0.78f, 0.42f, 1.0f);
		if (bh > 0)
			draw_rect(d, x + pad + wd * 0.55f, y + pad + (th2 - bh), wd * 0.45f, bh,
				  0.35f, 0.92f, 0.55f, 0.95f);
		if (pk > 0.001f) {
			float py = y + pad + th2 * (1.0f - pk);
			draw_rect(d, x + pad, py - 1.5f, wd, 3.0f, 1.0f, 0.78f, 0.20f, 1.0f);
		}
	}
	if (legend) {
		/* 刻度：25% / 50% / 75% 位置 */
		for (int i = 1; i < 4; i++) {
			float t = (float)i / 4.0f;
			if (horiz)
				draw_rect(d, x + pad + (w - pad * 2) * t, y, 1.0f, h,
					  0.6f, 0.68f, 0.8f, 0.35f);
			else
				draw_rect(d, x, y + pad + (h - pad * 2) * t, w, 1.0f,
					  0.6f, 0.68f, 0.8f, 0.35f);
		}
	}
}

static void render_spectrum(struct pyviz_data *d, float x, float y, float w, float h)
{
	int nb = d->nb > 0 ? d->nb : 32;
	if (nb > BANDS) nb = BANDS;
	bool linear = par(d, "spec2d", "linear") > 0.5;
	bool horiz = w > h * 1.6f;
	draw_rect(d, x, y, w, h, 0.04f, 0.05f, 0.07f, 0.85f);
	for (int i = 0; i < nb; i++) {
		float v = d->bands[i];
		float t = (float)i / (float)nb;
		float r = 0.25f + 0.55f * (linear ? 1.0f - t : t);
		float g = 0.75f - 0.35f * (linear ? 1.0f - t : t);
		float b = 0.95f - 0.5f * (linear ? 1.0f - t : t);
		if (horiz) {
			float gap = w / (float)nb * 0.12f;
			float bw = (w - gap * (float)(nb - 1)) / (float)nb;
			if (bw < 1.0f) bw = 1.0f;
			float bh = h * v;
			if (bh < 1.0f) bh = 1.0f;
			draw_rect(d, x + i * (bw + gap), y + h - bh, bw, bh, r, g, b, 1.0f);
		} else {
			float gap = h / (float)nb * 0.12f;
			float bhh = (h - gap * (float)(nb - 1)) / (float)nb;
			if (bhh < 1.0f) bhh = 1.0f;
			float bl = w * v;
			if (bl < 1.0f) bl = 1.0f;
			draw_rect(d, x, y + h - (float)(i + 1) * (bhh + gap) + gap, bl, bhh,
				  r, g, b, 1.0f);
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

/* Spectrum3DAudacious：透视底盘 + 纵深柱 */
static void render_spec3d(struct pyviz_data *d, float x, float y, float w, float h)
{
	int nb = d->nb > 0 ? d->nb : 32;
	if (nb > BANDS) nb = BANDS;
	int bars = (int)par(d, "spec3d", "bars");
	if (bars < 4) bars = 28;
	if (bars > nb) bars = nb;
	float depth = (float)par(d, "spec3d", "rows") / 96.0f;
	if (depth > 1.0f) depth = 1.0f;
	float hue = (float)par(d, "spec3d", "hue_offset");
	int grad = (int)(hue * 4.0f);
	if (grad > 3) grad = 3;
	if (grad < 0) grad = 0;
	draw_rect(d, x, y, w, h, 0.03f, 0.04f, 0.08f, 0.9f);
	/* 底盘网格 */
	for (int i = 1; i <= 8; i++) {
		float t = (float)i / 8.0f;
		float yy = y + h * (0.55f + 0.45f * t);
		float inset = (1.0f - t) * w * 0.42f * depth;
		draw_rect(d, x + inset, yy, w - inset * 2, 1.5f, 0.18f, 0.3f, 0.45f, 0.55f);
	}
	for (int i = 0; i <= 16; i++) {
		float tt = (float)i / 16.0f;
		draw_rect(d, x + w * (0.5f + (tt - 0.5f) * 0.9f), y + h * 0.55f, 1.2f,
			  h * 0.45f, 0.16f, 0.24f, 0.36f, 0.5f);
	}
	float bw = w / (float)bars * 0.72f;
	for (int i = 0; i < bars; i++) {
		/* 每个柱聚合若干频带 */
		int k0 = i * nb / bars, k1 = (i + 1) * nb / bars;
		if (k1 <= k0) k1 = k0 + 1;
		float v = 0.0f;
		for (int k = k0; k < k1 && k < nb; k++) v += d->bands[k];
		v /= (float)(k1 - k0);
		float bh = h * 0.62f * v;
		if (bh < 1.0f) bh = 1.0f;
		float px = x + w * 0.06f + w * 0.88f * (float)i / (float)bars;
		float py = y + h * 0.62f - bh;
		float r, g, b;
		if (grad == 0) { r = 0.2f; g = 0.8f; b = 0.95f; }
		else if (grad == 1) { r = 0.95f; g = 0.55f; b = 0.15f; }
		else if (grad == 2) { r = 0.55f; g = 0.95f; b = 0.3f; }
		else { r = 0.7f - 0.5f * (float)i / bars; g = 0.35f + 0.5f * (float)i / bars; b = 0.95f; }
		float al = 0.45f + 0.55f * (float)i / (float)bars * depth;
		draw_rect(d, px, py, bw, bh, r, g, b, al);
		draw_rect(d, px, py, bw, 1.5f, 1.0f, 1.0f, 1.0f, 0.45f);
	}
}

/* Oscilloscope：波形折线 + 余晖 + 峰谷线 */
static void render_osc(struct pyviz_data *d, float x, float y, float w, float h)
{
	int pts = (int)par(d, "osc", "points");
	if (pts < 16) pts = 200;
	if (pts > 256) pts = 256;
	float lw = (float)par(d, "osc", "line_width");
	if (lw < 1.0f) lw = 3.0f;
	float sc = (float)par(d, "osc", "scale");
	if (sc <= 0.0f) sc = 0.8f;
	if (sc > 2.0f) sc = 2.0f;
	bool peaks = par(d, "osc", "show_peaks") > 0.5;
	draw_rect(d, x, y, w, h, 0.05f, 0.06f, 0.09f, 0.9f);
	draw_rect(d, x, y + h * 0.5f, w, 1.0f, 0.3f, 0.6f, 0.8f, 0.35f);
	float stepx = w / (float)pts;
	for (int layer = 2; layer >= 0; layer--) {
		float al = layer == 0 ? 0.95f : (layer == 1 ? 0.35f : 0.18f);
		float off = (float)layer * 0.6f;
		for (int i = 0; i < pts; i++) {
			float vy = d->wave[(i * 256 / pts) % 256];
			float py = y + h * 0.5f - vy * sc * h * 0.45f;
			if (py < y) py = y;
			if (py > y + h) py = y + h;
			draw_rect(d, x + (float)i * stepx, py - off - lw * 0.5f,
				  stepx + 1.0f, lw, 0.25f, 0.95f, 0.75f, al);
		}
	}
	if (peaks) {
		draw_rect(d, x, y + h * 0.05f, w, 1.0f, 1.0f, 0.5f, 0.2f, 0.6f);
		draw_rect(d, x, y + h * 0.95f, w, 1.0f, 1.0f, 0.5f, 0.2f, 0.6f);
	}
}

/* LoudMeter：三区响度 + 目标线 */
static void render_loud(struct pyviz_data *d, float x, float y, float w, float h)
{
	float target = (float)par(d, "loud", "lufs_target");
	float range = 24.0f;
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

/* ThrustMeter：低频推力分段表 */
static void render_thrust(struct pyviz_data *d, float x, float y, float w, float h)
{
	int nb = d->nb > 0 ? d->nb : 32;
	int cnt = nb < 4 ? nb : 4;
	float v = 0.0f;
	for (int i = 0; i < cnt; i++) v += d->bands[i];
	if (cnt > 0) v /= (float)cnt;
	float k = 0.22f - 0.05f * (float)par(d, "thrust", "release");
	if (k < 0.04f) k = 0.04f;
	if (k > 0.3f) k = 0.3f;
	d->thr_smooth += (v - d->thr_smooth) * k;
	float tv = d->thr_smooth;
	int seg = (int)par(d, "thrust", "seg");
	if (seg < 2) seg = 4;
	if (seg > 16) seg = 16;
	draw_rect(d, x, y, w, h, 0.07f, 0.06f, 0.08f, 0.9f);
	float pad = (w < h ? w : h) * 0.08f;
	float sw = (w - pad * 2) / (float)seg;
	float chh = h - pad * 2;
	for (int i = 0; i < seg; i++) {
		float t = (float)i / (float)seg;
		float al = tv > t ? 0.95f : 0.14f;
		float r = t < 0.5f ? 0.25f : 1.0f;
		float g = t < 0.5f ? 0.85f : (t < 0.8f ? 0.55f : 0.3f);
		float b = t < 0.5f ? 0.45f : 0.2f;
		draw_rect(d, x + pad + (float)i * sw + sw * 0.12f, y + pad, sw * 0.76f, chh,
			  r, g, b, al);
	}
}

/* TitleLineBar：标题条（无字体，色块表达版式） */
static void render_title(struct pyviz_data *d, float x, float y, float w, float h)
{
	float fs = (float)par(d, "title", "font_size");
	if (fs < 8.0f) fs = 36.0f;
	float k = fs / 36.0f;
	if (k < 0.3f) k = 0.3f;
	if (k > 2.0f) k = 2.0f;
	draw_rect(d, x, y, w, h, 0.05f, 0.06f, 0.1f, 0.9f);
	float box = h * 0.64f;
	draw_rect(d, x + h * 0.12f, y + h * 0.18f, box, box, 0.25f, 0.55f, 0.95f, 0.9f);
	float lx = x + w * 0.2f, lw = w * 0.52f;
	float lh = h * 0.16f * k;
	if (lh > h * 0.6f) lh = h * 0.6f;
	draw_rect(d, lx, y + h * 0.3f, lw, lh, 0.85f, 0.9f, 1.0f, 0.85f);
	draw_rect(d, lx, y + h * 0.3f + lh + 2.0f, lw * 0.62f, lh * 0.6f,
		  0.6f, 0.7f, 0.85f, 0.5f);
	draw_rect(d, x + w * 0.78f, y + h * 0.28f, w * 0.17f, lh * 0.8f,
		  0.35f, 0.45f, 0.6f, 0.7f);
	draw_rect(d, x + w * 0.78f, y + h * 0.28f + lh + 2.0f, w * 0.17f, lh * 0.8f,
		  0.35f, 0.45f, 0.6f, 0.7f);
}

/* ProgressBar：跟随内嵌媒体真实播放时间 */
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
	float th = (float)par(d, "progress", "thickness");
	if (th < 2.0f) th = 14.0f;
	if (th > h * 0.7f) th = h * 0.7f;
	float wr = (float)par(d, "progress", "width_ratio");
	if (wr <= 0.0f || wr > 1.0f) wr = 0.8f;
	float yr = (float)par(d, "progress", "y_ratio");
	if (yr < 0.0f) yr = 0.0f;
	if (yr > 1.0f) yr = 1.0f;
	draw_rect(d, x, y, w, h, 0.05f, 0.06f, 0.09f, 0.85f);
	float bx = x + w * (1.0f - wr) * 0.5f, bw = w * wr;
	float by = y + (h - th) * yr;
	draw_rect(d, bx, by, bw, th, 0.22f, 0.26f, 0.34f, 0.9f);
	if (pos > 0.0f) draw_rect(d, bx, by, bw * pos, th, 0.2f, 0.8f, 0.6f, 0.95f);
	if (par(d, "progress", "show_time") > 0.5) {
		float tw = th * 1.6f;
		if (tw > bw) tw = bw;
		if (pos > 0.001f)
			draw_rect(d, bx + bw * pos - tw * 0.5f, by - th * 0.15f, tw, th * 1.3f,
				  1.0f, 1.0f, 1.0f, 0.95f);
	}
	if (par(d, "progress", "show_countdown") > 0.5 && pos < 0.999f) {
		float rw = bw * (1.0f - pos) * 0.25f;
		if (rw > 1.0f)
			draw_rect(d, bx + bw - rw, by, rw, th, 1.0f, 0.45f, 0.25f, 0.55f);
	}
}

/* NoiseGateMeter：门限滞回 + 电平位置 + 状态灯 */
static void render_noisegate(struct pyviz_data *d, float x, float y, float w, float h)
{
	float open_db = (float)par(d, "noisegate", "open_db");
	float close_db = (float)par(d, "noisegate", "close_db");
	if (close_db > open_db) close_db = open_db - 1.0f;
	float t_open = (open_db + 90.0f) / 90.0f;   /* -90..0 dB → 0..1 */
	float t_close = (close_db + 90.0f) / 90.0f;
	float t_lvl = (d->rms_db + 90.0f) / 90.0f;
	if (t_open < 0) t_open = 0;
	if (t_open > 1) t_open = 1;
	if (t_close < 0) t_close = 0;
	if (t_close > 1) t_close = 1;
	if (t_lvl < 0) t_lvl = 0;
	if (t_lvl > 1) t_lvl = 1;
	draw_rect(d, x, y, w, h, 0.06f, 0.07f, 0.09f, 0.92f);
	bool horiz = w >= h * 1.6f;
	if (horiz) {
		float pad = h * 0.12f, len = w - pad * 2, th = h - pad * 2;
		draw_rect(d, x + pad, y + pad, len * t_lvl, th,
			  d->gate_open ? 0.25f : 0.5f,
			  d->gate_open ? 0.9f : 0.5f,
			  d->gate_open ? 0.55f : 0.55f, 0.95f);
		draw_rect(d, x + pad + len * t_open - 1.5f, y + pad, 3.0f, th, 1.0f, 0.9f, 0.3f, 1.0f);
		draw_rect(d, x + pad + len * t_close - 1.5f, y + pad, 3.0f, th, 1.0f, 0.5f, 0.3f, 0.85f);
	} else {
		float pad = w * 0.12f, wd = w - pad * 2, th2 = h - pad * 2;
		float bh = th2 * t_lvl;
		draw_rect(d, x + pad, y + pad + (th2 - bh), wd, bh,
			  d->gate_open ? 0.25f : 0.5f,
			  d->gate_open ? 0.9f : 0.5f,
			  d->gate_open ? 0.55f : 0.55f, 0.95f);
		draw_rect(d, x, y + pad + th2 * (1.0f - t_open), w, 1.5f, 1.0f, 0.9f, 0.3f, 0.9f);
		draw_rect(d, x, y + pad + th2 * (1.0f - t_close), w, 1.5f, 1.0f, 0.5f, 0.3f, 0.8f);
	}
	/* 状态灯 */
	float ds = (w < h ? w : h) * 0.18f;
	draw_rect(d, x + w - ds * 1.4f, y + ds * 0.4f, ds, ds,
		  d->gate_open ? 0.2f : 0.35f, d->gate_open ? 1.0f : 0.35f,
		  d->gate_open ? 0.4f : 0.35f, 0.95f);
}

/* PhaseMeter：相位相关度指针（-1..1） */
static void render_phase(struct pyviz_data *d, float x, float y, float w, float h)
{
	float c = d->phase_corr;
	if (c < -1.0f) c = -1.0f;
	if (c > 1.0f) c = 1.0f;
	float sc = (float)par(d, "phase", "scale");
	if (sc <= 0.0f) sc = 0.38f;
	if (sc > 1.0f) sc = 1.0f;
	draw_rect(d, x, y, w, h, 0.05f, 0.06f, 0.09f, 0.92f);
	bool vert = h > w * 1.2f;
	if (vert) {
		float mid = x + w * 0.5f;
		draw_rect(d, mid - 0.5f, y, 1.0f, h, 0.55f, 0.62f, 0.75f, 0.6f);
		float py = y + h * 0.5f - (h * 0.5f) * c * sc;
		draw_rect(d, mid - w * 0.18f, py - 2.0f, w * 0.36f, 4.0f, 0.3f, 0.95f, 0.7f, 1.0f);
		draw_rect(d, mid - 1.0f, py - (h * 0.5f), 2.0f, h * 0.5f, 0.3f, 0.95f, 0.7f, 0.5f);
	} else {
		float mid = y + h * 0.5f;
		draw_rect(d, x, mid - 0.5f, w, 1.0f, 0.55f, 0.62f, 0.75f, 0.6f);
		float px = x + w * 0.5f + (w * 0.5f) * c * sc;
		draw_rect(d, px - 2.0f, mid - h * 0.36f, 4.0f, h * 0.72f, 0.3f, 0.95f, 0.7f, 1.0f);
		draw_rect(d, x + w * 0.5f, mid - 1.0f, (w * 0.5f) * c * sc, 2.0f,
			  0.3f, 0.95f, 0.7f, 0.5f);
	}
}

/* PitchMeter：对数音高位置 + 置信度 */
static void render_pitch(struct pyviz_data *d, float x, float y, float w, float h)
{
	float fmin = (float)par(d, "pitch", "fmin");
	float fmax = (float)par(d, "pitch", "fmax");
	if (fmin < 40.0f) fmin = 80.0f;
	if (fmax <= fmin) fmax = 1000.0f;
	float hz = d->pitch_hz, conf = d->pitch_conf;
	float t = 0.0f;
	if (hz > 0.0f)
		t = logf(hz / fmin) / logf(fmax / fmin);
	if (t < 0.0f) t = 0.0f;
	if (t > 1.0f) t = 1.0f;
	draw_rect(d, x, y, w, h, 0.05f, 0.06f, 0.09f, 0.92f);
	bool vert = h > w * 1.2f;
	float al = conf > 0.05f ? 0.95f : 0.25f;
	if (vert) {
		float pad = w * 0.2f;
		/* 音高校准线（每 12 半音 ≈ 一格） */
		for (int i = 1; i < 6; i++)
			draw_rect(d, x, y + h * (float)i / 6.0f, w, 1.0f, 0.45f, 0.55f, 0.7f, 0.4f);
		float by = y + h * (1.0f - t);
		draw_rect(d, x + pad, by - 3.0f, w - pad * 2, 6.0f,
			  0.2f + 0.6f * (1.0f - t), 0.9f, 0.5f + 0.4f * t, al);
	} else {
		for (int i = 1; i < 6; i++)
			draw_rect(d, x + w * (float)i / 6.0f, y, 1.0f, h, 0.45f, 0.55f, 0.7f, 0.4f);
		float bx = x + w * t;
		draw_rect(d, bx - 3.0f, y + h * 0.2f, 6.0f, h * 0.6f,
			  0.2f + 0.6f * (1.0f - t), 0.9f, 0.5f + 0.4f * t, al);
	}
}

/* SpeakerMeter：低频（sub）与高频（tweet）能量对比 */
static void render_speaker(struct pyviz_data *d, float x, float y, float w, float h)
{
	int nb = d->nb > 0 ? d->nb : 32;
	if (nb > BANDS) nb = BANDS;
	float sr = d->sr ? (float)d->sr : 48000.0f;
	float top = sr * 0.45f;
	if (top > 16000.0f) top = 16000.0f;
	float sub_max = (float)par(d, "speaker", "sub_max");
	float tw_min = (float)par(d, "speaker", "tweet_min");
	if (sub_max <= 0.0f) sub_max = 200.0f;
	if (tw_min <= 0.0f) tw_min = 4000.0f;
	float sub = 0.0f, tweet = 0.0f, n1 = 0.0f, n2 = 0.0f;
	for (int b = 0; b < nb; b++) {
		float f0 = 20.0f * powf(top / 20.0f, (float)b / (float)nb);
		float f1 = 20.0f * powf(top / 20.0f, (float)(b + 1) / (float)nb);
		float fc = (f0 + f1) * 0.5f;
		if (fc <= sub_max) { sub += d->bands[b]; n1 += 1.0f; }
		if (fc >= tw_min) { tweet += d->bands[b]; n2 += 1.0f; }
	}
	if (n1 > 0.0f) sub /= n1;
	if (n2 > 0.0f) tweet /= n2;
	draw_rect(d, x, y, w, h, 0.06f, 0.06f, 0.08f, 0.92f);
	float pad = (w < h ? w : h) * 0.1f;
	float len = (w < h ? w : w) - pad * 2;
	float bh = (h - pad * 3.0f) * 0.5f;
	if (bh < 2.0f) bh = 2.0f;
	/* sub 行 */
	draw_rect(d, x + pad, y + pad, len, bh, 0.2f, 0.3f, 0.45f, 0.35f);
	draw_rect(d, x + pad, y + pad, len * sub, bh, 0.3f, 0.6f, 1.0f, 0.95f);
	/* tweet 行 */
	float y2 = y + pad * 2.0f + bh;
	draw_rect(d, x + pad, y2, len, bh, 0.2f, 0.3f, 0.45f, 0.35f);
	draw_rect(d, x + pad, y2, len * tweet, bh, 1.0f, 0.7f, 0.25f, 0.95f);
}

/* VibrationMeter：低频振动环 */
static void render_vibration(struct pyviz_data *d, float x, float y, float w, float h)
{
	float amp = d->vib_r;
	if (amp < 0.0f) amp = 0.0f;
	if (amp > 1.0f) amp = 1.0f;
	float rad_p = (float)par(d, "vibration", "radius");
	float k = rad_p / 220.0f;
	if (k < 0.4f) k = 0.4f;
	if (k > 1.0f) k = 1.0f;
	float cx = x + w * 0.5f, cy = y + h * 0.5f;
	float r = (w < h ? w : h) * 0.42f * k;
	draw_rect(d, x, y, w, h, 0.05f, 0.05f, 0.07f, 0.92f);
	int nseg = 24;
	for (int i = 0; i < nseg; i++) {
		float ang = -1.5707963f + (float)i * (6.2831853f / (float)nseg);
		float px = cx + cosf(ang) * r, py = cy + sinf(ang) * r;
		float t = (float)i / (float)nseg;
		float lit = amp > t ? 1.0f : 0.0f;
		float al = lit > 0.5f ? 0.95f : 0.18f;
		float sz = (w < h ? w : h) * 0.035f;
		if (sz < 2.0f) sz = 2.0f;
		draw_rect(d, px - sz * 0.5f, py - sz * 0.5f, sz, sz,
			  lit > 0.5f ? (1.0f - 0.6f * t) : 0.4f,
			  lit > 0.5f ? (0.35f + 0.6f * t) : 0.42f,
			  lit > 0.5f ? 0.3f : 0.5f, al);
	}
	/* 中心幅度 */
	float core = (w < h ? w : h) * 0.18f * (0.4f + 0.6f * amp);
	draw_rect(d, cx - core * 0.5f, cy - core * 0.5f, core, core,
		  0.3f, 0.95f, 0.8f, 0.35f + 0.5f * amp);
}

'''
s = s[:a] + NEW + s[b:]

# 分发
old_disp = '''		const char *id = MODS[i].id;
		if (!strcmp(id, "vu"))'''
assert old_disp in s
new_head = '''		const char *id = MODS[i].id;
		if (!strcmp(id, "vu"))'''
s = s.replace(old_disp, new_head, 1)

old_tail = '''		else if (!strcmp(id, "progress"))
			render_progress(d, 0.0f, 0.0f, cw, ch);
		else
			render_placeholder(d, 0.0f, 0.0f, cw, ch);'''
assert old_tail in s
new_tail = '''		else if (!strcmp(id, "progress"))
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
			render_placeholder(d, 0.0f, 0.0f, cw, ch);'''
s = s.replace(old_tail, new_tail, 1)

io.open(p,'w',encoding='utf-8').write(s)
print('patch14 ok')
