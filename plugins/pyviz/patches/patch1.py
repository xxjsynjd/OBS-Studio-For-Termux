import io
p='pyviz.c'
s=io.open(p,encoding='utf-8').read()
def rep(a,b):
    global s
    assert a in s, a[:70]
    s=s.replace(a,b,1)

rep("\tbool media_show;\n", "\tbool media_show;\n\tint media_fit;\n")
rep('\td->media_show = obs_data_has_user_value(s, "media_show")',
    '\td->media_fit = obs_data_has_user_value(s, "media_fit") ? (int)obs_data_get_int(s, "media_fit") : 2;\n\td->media_show = obs_data_has_user_value(s, "media_show")')
rep('\tobs_data_set_default_bool(s, "media_show", true);',
    '\tobs_data_set_default_int(s, "media_fit", 2);\n\tobs_data_set_default_bool(s, "media_show", true);')

rep('''		if (!d->media_started) {
			d->media_started = true;
			obs_source_media_restart(d->media);
			blog(LOG_INFO, "[pyviz] 首帧触发媒体启动");
		}
		uint32_t mw = obs_source_get_width(d->media);
		static int dbgc = 0;
		if ((++dbgc % 120) == 0)
			blog(LOG_INFO, "[pyviz] media w=%u h=%u state=%d show=%d",
			     mw, obs_source_get_height(d->media),
			     (int)obs_source_media_get_state(d->media), (int)d->media_show);
		uint32_t mh = obs_source_get_height(d->media);
		if (mw && mh) {
			gs_matrix_push();
			gs_matrix_scale3f(W / (float)mw, H / (float)mh, 1.0f);
			obs_source_video_render(d->media);
			gs_matrix_pop();
		} else {
			obs_source_video_render(d->media);
		}''',
'''		if (!d->media_started) {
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
		}''')

rep('''	float pad = h * 0.06f;
	draw_rect(d, x, y, w, h, 0.06f, 0.07f, 0.09f, 0.92f);           /* 底板 */
	float meter_w = w - pad * 2;
	float bw = meter_w * lvl;
	draw_rect(d, x + pad, y + pad, bw, h - pad * 2, 0.20f, 0.78f, 0.42f, 1.0f);
	if (bw > 0) {
		draw_rect(d, x + pad, y + pad, bw, (h - pad * 2) * 0.45f, 0.35f, 0.92f, 0.55f, 0.95f);
	}
	if (pk > 0.001f) {
		float px = x + pad + meter_w * pk;
		draw_rect(d, px - 1.5f, y + pad, 3.0f, h - pad * 2, 1.0f, 0.78f, 0.20f, 1.0f);
	}''',
'''	float pad = (w < h ? w : h) * 0.06f;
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
	}''')

rep('''	int nb = BANDS;
	float gap = w / (float)nb * 0.12f;
	float bw = (w - gap * (nb - 1)) / (float)nb;
	draw_rect(d, x, y, w, h, 0.04f, 0.05f, 0.07f, 0.85f);
	for (int i = 0; i < nb; i++) {
		float v = d->bands[i];
		float bh = h * v;
		if (bh < 1.0f) bh = 1.0f;
		float t = (float)i / (float)nb;
		draw_rect(d, x + i * (bw + gap), y + h - bh, bw, bh,
			  0.25f + 0.55f * t, 0.75f - 0.35f * t, 0.95f - 0.5f * t, 1.0f);
	}''',
'''	int nb = BANDS;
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
	}''')

rep('static bool pyviz_media_reload(obs_properties_t *p, obs_property_t *pr, void *data)',
'''static void pyviz_src_media_play_pause(void *data, bool pause)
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

static bool pyviz_media_reload(obs_properties_t *p, obs_property_t *pr, void *data)''')

rep('obs_properties_add_bool(msub, "media_show", "显示画面（铺在可视化下层）");',
'''obs_property_t *fitp = obs_properties_add_list(msub, "media_fit", "画面填充",
		OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(fitp, "拉伸铺满（会变形）", 0);
	obs_property_list_add_int(fitp, "等比适应（留黑边）", 1);
	obs_property_list_add_int(fitp, "等比裁剪铺满", 2);
	obs_properties_add_bool(msub, "media_show", "显示画面（铺在可视化下层）");''')

rep('\t.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB,',
    '\t.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB |\n\t\t\t OBS_SOURCE_CONTROLLABLE_MEDIA,')

rep('\t.video_render = pyviz_render,\n};',
'''\t.video_render = pyviz_render,
\t.media_play_pause = pyviz_src_media_play_pause,
\t.media_restart = pyviz_src_media_restart,
\t.media_stop = pyviz_src_media_stop,
\t.media_get_state = pyviz_src_media_state,
\t.media_get_duration = pyviz_src_media_duration,
\t.media_get_time = pyviz_src_media_time,
};''')

io.open(p,'w',encoding='utf-8').write(s)
print('done', 'media_fit' in s, 'CONTROLLABLE' in s)
