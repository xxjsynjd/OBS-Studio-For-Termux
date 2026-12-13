import io
p='pyviz.c'
s=io.open(p,encoding='utf-8').read()

# 1) 修掉 render_vu 里多余的花括号
s=s.replace('''static void render_vu(struct pyviz_data *d, float x, float y, float w, float h, float lvl, float pk)
{
{
	float pad''','''static void render_vu(struct pyviz_data *d, float x, float y, float w, float h, float lvl, float pk)
{
	float pad''',1)

# 2) 重写模块绘制循环：旋转=内容宽高互换，裁剪=内框重画
a=s.index('\tfor (int i = 0; i < MAX_MODS; i++) {\n\t\tif (!d->mod_on[i]) continue;')
b=s.index('\td->clip_on = false;\n}\n', a)

new = '''	for (int i = 0; i < MAX_MODS; i++) {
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
		else if (!strcmp(id, "spec2d"))
			render_spectrum(d, 0.0f, 0.0f, cw, ch);
		else
			render_placeholder(d, 0.0f, 0.0f, cw, ch);
		gs_matrix_pop();
	}
'''
s = s[:a] + new + s[b+len('\td->clip_on = false;\n}\n'):]
io.open(p,'w',encoding='utf-8').write(s)
print('render loop rewritten')
