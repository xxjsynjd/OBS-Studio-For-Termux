import io
p='pyviz.c'
s=io.open(p,encoding='utf-8').read()

NEW = r'''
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

'''

anchor = 'static void render_placeholder(struct pyviz_data *d, float x, float y, float w, float h)\n{'
assert anchor in s
s = s.replace(anchor, NEW.lstrip('\n') + anchor, 1)

old_disp = '''		const char *id = MODS[i].id;
		if (!strcmp(id, "vu"))
			render_vu(d, 0.0f, 0.0f, cw, ch, smooth, pk);
		else if (!strcmp(id, "spec2d"))
			render_spectrum(d, 0.0f, 0.0f, cw, ch);
		else
			render_placeholder(d, 0.0f, 0.0f, cw, ch);'''
new_disp = '''		const char *id = MODS[i].id;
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
			render_placeholder(d, 0.0f, 0.0f, cw, ch);'''
assert old_disp in s
s = s.replace(old_disp, new_disp, 1)

io.open(p,'w',encoding='utf-8').write(s)
print('patch11 ok, lines=', s.count('\n'))
