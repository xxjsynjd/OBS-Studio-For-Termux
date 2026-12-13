import io
p='pyviz.c'; s=io.open(p,encoding='utf-8').read()
def rep(a,b):
    global s
    assert a in s, a[:60]
    s=s.replace(a,b,1)

rep("""	int mod_rot[MAX_MODS];      /* 0=0° 1=90° 2=180° 3=270°（顺时针） */""",
"""	int mod_rot[MAX_MODS];      /* 0=0° 1=90° 2=180° 3=270°（顺时针） */
	float crop[MAX_MODS][4];    /* 裁剪比例：左/上/右/下，0~0.9 */
	bool clip_on;               /* 当前模块是否裁剪 */
	float clip[4];              /* 可见区 x,y,w,h（屏幕坐标） */""")

rep("""	if (!d->solid || !d->white) return;
	struct vec4 c = {r, g, b, a};""",
"""	if (!d->solid || !d->white) return;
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
	struct vec4 c = {r, g, b, a};""")

rep("""		d->mod_rot[i] = (int)obs_data_get_int(s, k) & 3;""",
"""		d->mod_rot[i] = (int)obs_data_get_int(s, k) & 3;
		for (int c = 0; c < 4; c++) {
			char ck[64];
			snprintf(ck, sizeof ck, "crop_%s_%d", MODS[i].id, c);
			d->crop[i][c] = (float)obs_data_get_double(s, ck);
			if (d->crop[i][c] < 0.0f) d->crop[i][c] = 0.0f;
			if (d->crop[i][c] > 0.45f) d->crop[i][c] = 0.45f;
		}""")

rep("""		{
			char ok[64];
			snprintf(ok, sizeof ok, "rot_%s", MODS[i].id);
			obs_data_set_default_int(s, ok, 0);
		}""",
"""		{
			char ok[64];
			snprintf(ok, sizeof ok, "rot_%s", MODS[i].id);
			obs_data_set_default_int(s, ok, 0);
			for (int c = 0; c < 4; c++) {
				char ck[64];
				snprintf(ck, sizeof ck, "crop_%s_%d", MODS[i].id, c);
				obs_data_set_default_double(s, ck, 0.0);
			}
		}""")

# render 循环里设置 clip
rep("""		int rot = d->mod_rot[i];
		gs_matrix_push();""",
"""		int rot = d->mod_rot[i];
		float cl = d->crop[i][0], ct = d->crop[i][1];
		float cr = d->crop[i][2], cb = d->crop[i][3];
		if (cl + cr < 0.9f && ct + cb < 0.9f && (cl + cr + ct + cb) > 0.0f) {
			d->clip_on = true;
			d->clip[0] = x + w * cl;
			d->clip[1] = y + h * ct;
			d->clip[2] = w * (1.0f - cl - cr);
			d->clip[3] = h * (1.0f - ct - cb);
		} else {
			d->clip_on = false;
		}
		gs_matrix_push();""")

rep("""		gs_matrix_pop();
	}
}

/* ---------------- source 生命周期 ---------------- */""",
"""		gs_matrix_pop();
	}
	d->clip_on = false;
}

/* ---------------- source 生命周期 ---------------- */""")

io.open(p,'w',encoding='utf-8').write(s)
print('patch9 ok')
