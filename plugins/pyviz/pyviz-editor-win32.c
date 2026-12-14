/* pyviz 布局编辑器 —— Win32 原生实现（不依赖 Qt）
 *
 * 与 pyviz-editor.cpp 功能对齐的部分：
 *   - 左侧模块列表（勾选=显示/隐藏，点击选中）
 *   - 画布：16:9 设计基准 1920x1080，归一化 rect 拖拽 + 8 向缩放
 *   - 吸附：0 / 0.5 / 1 与其他模块的左边/中线/右边，阈值 8px，青色虚线提示
 *   - 右键菜单：显示隐藏、旋转、对齐到画布 9 格、层级（上/下/顶/底）、铺满、复位
 *   - 保存：写 rect_<id>_<r> / on_<id> / layer_<id> 后 obs_source_update + frontend save
 * 未实现（Windows 上仍走 OBS 属性页）：参数编辑、裁剪四边。
 *
 * 注意：MOD_ID / MOD_CN / DEF_RECT 必须与 pyviz.c 的 MODS 表保持一致。
 */

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <obs-module.h>

#define MAX_MODS 13
#define MIN_SIZE 0.02f

static const char *MOD_ID[MAX_MODS] = {"vu", "spec2d", "spec3d", "osc", "loud",
				       "thrust", "title", "progress", "noisegate",
				       "phase", "pitch", "speaker", "vibration"};

static const char *MOD_CN[MAX_MODS] = {"VU 电平表", "频谱 2D", "频谱 3D", "示波器",
				       "响度表", "推力表", "标题条", "进度条",
				       "噪声门", "相位", "音高", "说话人", "振动"};

static const float DEF_RECT[MAX_MODS][4] = {
	{0.03f, 0.86f, 0.94f, 0.09f}, {0.03f, 0.52f, 0.94f, 0.30f},
	{0.03f, 0.22f, 0.94f, 0.26f}, {0.03f, 0.40f, 0.94f, 0.10f},
	{0.03f, 0.62f, 0.30f, 0.08f}, {0.34f, 0.62f, 0.30f, 0.08f},
	{0.03f, 0.05f, 0.94f, 0.06f}, {0.03f, 0.94f, 0.94f, 0.04f},
	{0.03f, 0.72f, 0.45f, 0.10f}, {0.03f, 0.10f, 0.28f, 0.30f},
	{0.55f, 0.10f, 0.42f, 0.30f}, {0.55f, 0.72f, 0.42f, 0.10f},
	{0.78f, 0.36f, 0.19f, 0.34f},
};

static const COLORREF MOD_COLOR[MAX_MODS] = {
	0x4A9EFF, 0x36C6A8, 0x8A7BFF, 0xE0A33E, 0xE86A6A, 0x54C265, 0x9FB3C8,
	0x3FA9D4, 0xB967E8, 0xE07A3E, 0x52B788, 0xC95B8C, 0x7E8EF0,
};

enum { DRAG_MOVE = 1, DRAG_BR, DRAG_TL, DRAG_TR, DRAG_BL, DRAG_TOP, DRAG_BOT,
       DRAG_LEFT, DRAG_RIGHT };

static struct {
	obs_source_t *src;
	HWND hwnd;
	int on[MAX_MODS];
	int layer[MAX_MODS];
	float rc[MAX_MODS][4];
	float snapOn[MAX_MODS], snapRc[MAX_MODS][4];
	int snapLayer[MAX_MODS];
	int sel, drag, dragMode, hot, btnHot;
	POINT dragStart;
	float rc0[4];
	float gv, gh;
	int scale;
	HFONT f, fb;
	int q; /* 退出即关闭 */
} E = {0};

/* ------------------------------------------------------------------ 数据 */

static void eqkey(char *buf, size_t n, const char *pre, const char *id, int idx)
{
	if (idx >= 0)
		snprintf(buf, n, "%s_%s_%d", pre, id, idx);
	else
		snprintf(buf, n, "%s_%s", pre, id);
}

static void ed_load(void)
{
	obs_data_t *st = obs_source_get_settings(E.src);
	for (int i = 0; i < MAX_MODS; i++) {
		char k[80];
		eqkey(k, sizeof k, "on", MOD_ID[i], -1);
		E.on[i] = obs_data_get_bool(st, k) ? 1 : 0;
		eqkey(k, sizeof k, "layer", MOD_ID[i], -1);
		E.layer[i] = (int)obs_data_get_int(st, k);
		for (int r = 0; r < 4; r++) {
			eqkey(k, sizeof k, "rect", MOD_ID[i], r);
			E.rc[i][r] = (float)obs_data_get_double(st, k);
		}
		if (E.rc[i][2] <= 0.0f || E.rc[i][3] <= 0.0f)
			for (int r = 0; r < 4; r++)
				E.rc[i][r] = DEF_RECT[i][r];
	}
	obs_data_release(st);
	E.sel = -1;
}

static void ed_snapshot(void)
{
	for (int i = 0; i < MAX_MODS; i++) {
		E.snapOn[i] = (float)E.on[i];
		E.snapLayer[i] = E.layer[i];
		for (int r = 0; r < 4; r++)
			E.snapRc[i][r] = E.rc[i][r];
	}
}

static void ed_restore_snapshot(void)
{
	for (int i = 0; i < MAX_MODS; i++) {
		E.on[i] = (int)E.snapOn[i];
		E.layer[i] = E.snapLayer[i];
		for (int r = 0; r < 4; r++)
			E.rc[i][r] = E.snapRc[i][r];
	}
}

static void ed_front_save(void)
{
	HMODULE h = GetModuleHandleA("obs-frontend-api.dll");
	if (!h)
		h = GetModuleHandleA("obs-frontend-api");
	if (!h)
		return;
	void (*fn)(void) =
		(void (*)(void))GetProcAddress(h, "obs_frontend_save");
	if (fn)
		fn();
}

static void ed_save(void)
{
	obs_data_t *st = obs_source_get_settings(E.src);
	for (int i = 0; i < MAX_MODS; i++) {
		char k[80];
		eqkey(k, sizeof k, "on", MOD_ID[i], -1);
		obs_data_set_bool(st, k, E.on[i] != 0);
		eqkey(k, sizeof k, "layer", MOD_ID[i], -1);
		obs_data_set_int(st, k, E.layer[i]);
		for (int r = 0; r < 4; r++) {
			eqkey(k, sizeof k, "rect", MOD_ID[i], r);
			obs_data_set_double(st, k, E.rc[i][r]);
		}
	}
	obs_source_update(E.src, st);
	obs_data_release(st);
	ed_front_save();
}

/* ------------------------------------------------------------------ 布局 */

static int S(int v) { return MulDiv(v, E.scale, 96); }

static int list_w(void) { return S(250); }
static int bar_h(void) { return S(56); }

static void canvas_rect(RECT *r)
{
	RECT c;
	GetClientRect(E.hwnd, &c);
	int pad = S(14);
	int lw = list_w(), bh = bar_h();
	int aw = c.right - lw - pad * 2;
	int ah = c.bottom - bh - pad * 2;
	if (aw < 80 || ah < 45) {
		r->left = r->top = r->right = r->bottom = 0;
		return;
	}
	int w = aw, h = (int)((float)aw * 9.0f / 16.0f);
	if (h > ah) {
		h = ah;
		w = (int)((float)ah * 16.0f / 9.0f);
	}
	int x = lw + pad + (aw - w) / 2;
	int y = pad + (ah - h) / 2;
	r->left = x;
	r->top = y;
	r->right = x + w;
	r->bottom = y + h;
}

static void btn_rects(RECT *a, RECT *b, RECT *c)
{
	RECT cl;
	GetClientRect(E.hwnd, &cl);
	int bh = S(34), y = cl.bottom - S(44);
	int w1 = S(130), w2 = S(96), w3 = S(96);
	int x3 = cl.right - S(16) - w3;
	int x2 = x3 - S(10) - w2;
	int x1 = x2 - S(10) - w1;
	if (a) { a->left = x1; a->top = y; a->right = x1 + w1; a->bottom = y + bh; }
	if (b) { b->left = x2; b->top = y; b->right = x2 + w2; b->bottom = y + bh; }
	if (c) { c->left = x3; c->top = y; c->right = x3 + w3; c->bottom = y + bh; }
}

static int list_item_h(void) { return S(30); }

static int list_hit(int x, int y)
{
	RECT cl;
	GetClientRect(E.hwnd, &cl);
	if (x < 0 || x >= list_w())
		return -1;
	if (y < S(44))
		return -1;
	int i = (y - S(44)) / list_item_h();
	if (i < 0 || i >= MAX_MODS)
		return -1;
	return i;
}

static int in_checkbox(int x, int y, int idx)
{
	RECT cl;
	GetClientRect(E.hwnd, &cl);
	(void)cl;
	int top = S(44) + idx * list_item_h();
	int box = S(15);
	int by = top + (list_item_h() - box) / 2;
	(void)by;
	if (x >= S(12) && x <= S(12) + box * 2 && y >= top &&
	    y <= top + list_item_h())
		return 1;
	return 0;
}

/* 绘制顺序：layer 升序，同层按索引（大的后画=更前） */
static void order_list(int *ord)
{
	for (int i = 0; i < MAX_MODS; i++)
		ord[i] = i;
	for (int i = 1; i < MAX_MODS; i++) {
		int v = ord[i], j = i - 1;
		while (j >= 0 && (E.layer[ord[j]] > E.layer[v] ||
				  (E.layer[ord[j]] == E.layer[v] && ord[j] > v))) {
			ord[j + 1] = ord[j];
			j--;
		}
		ord[j + 1] = v;
	}
}

static void rc_px(RECT cv, int i, RECT *out)
{
	int w = cv.right - cv.left, h = cv.bottom - cv.top;
	out->left = cv.left + (int)lroundf(E.rc[i][0] * w);
	out->top = cv.top + (int)lroundf(E.rc[i][1] * h);
	out->right = cv.left + (int)lroundf((E.rc[i][0] + E.rc[i][2]) * w);
	out->bottom = cv.top + (int)lroundf((E.rc[i][1] + E.rc[i][3]) * h);
}

static int hit_test(int x, int y)
{
	RECT cv;
	canvas_rect(&cv);
	if (!cv.right || x < cv.left || x > cv.right || y < cv.top || y > cv.bottom)
		return -1;
	int ord[MAX_MODS];
	order_list(ord);
	for (int k = MAX_MODS - 1; k >= 0; k--) {
		int i = ord[k];
		RECT r;
		rc_px(cv, i, &r);
		if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom)
			return i;
	}
	return -1;
}

static int edge_mode(int x, int y, int i)
{
	RECT cv, r;
	canvas_rect(&cv);
	rc_px(cv, i, &r);
	int t = S(6);
	int L = x <= r.left + t, R = x >= r.right - t;
	int T = y <= r.top + t, B = y >= r.bottom - t;
	if (T && L) return DRAG_TL;
	if (T && R) return DRAG_TR;
	if (B && L) return DRAG_BL;
	if (B && R) return DRAG_BR;
	if (T) return DRAG_TOP;
	if (B) return DRAG_BOT;
	if (L) return DRAG_LEFT;
	if (R) return DRAG_RIGHT;
	return DRAG_MOVE;
}

/* ------------------------------------------------------------------ 绘制 */

static HFONT mkfont(int px, int bold)
{
	LOGFONTW lf;
	memset(&lf, 0, sizeof lf);
	lf.lfHeight = -px;
	lf.lfWeight = bold ? FW_SEMIBOLD : FW_NORMAL;
	lf.lfQuality = CLEARTYPE_QUALITY;
	lstrcpyW(lf.lfFaceName, L"Microsoft YaHei UI");
	if (!*lf.lfFaceName)
		lstrcpyW(lf.lfFaceName, L"SimHei");
	return CreateFontIndirectW(&lf);
}

static void fill_rect(HDC dc, RECT r, COLORREF c)
{
	HBRUSH b = CreateSolidBrush(c);
	FillRect(dc, &r, b);
	DeleteObject(b);
}

static void draw_text(HDC dc, RECT r, const char *utf8, COLORREF col, HFONT f,
		      UINT flags)
{
	wchar_t w[256];
	int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, w, 255);
	if (!n)
		return;
	w[n] = 0;
	SetTextColor(dc, col);
	SelectObject(dc, f);
	DrawTextW(dc, w, -1, &r, flags | DT_NOPREFIX);
}

static void draw_all(HDC dc, RECT cl)
{
	RECT cv, b1, b2, b3;
	canvas_rect(&cv);
	btn_rects(&b1, &b2, &b3);

	/* 背景 */
	fill_rect(dc, cl, RGB(30, 30, 30));
	RECT lw = {0, 0, list_w(), cl.bottom};
	fill_rect(dc, lw, RGB(37, 37, 38));
	fill_rect(dc, (RECT){list_w() - 1, 0, list_w(), cl.bottom}, RGB(60, 60, 60));

	/* 标题 */
	RECT th = {S(12), S(12), list_w(), S(40)};
	draw_text(dc, th, "模块（勾选=显示）", RGB(200, 200, 200), E.fb,
		  DT_LEFT | DT_VCENTER | DT_SINGLELINE);

	/* 列表项 */
	for (int i = 0; i < MAX_MODS; i++) {
		int top = S(44) + i * list_item_h();
		RECT ir = {0, top, list_w() - 1, top + list_item_h()};
		if (i == E.sel) {
			fill_rect(dc, ir, RGB(50, 60, 72));
		} else if (i == E.hot) {
			fill_rect(dc, ir, RGB(44, 44, 46));
		}
		int box = S(15);
		RECT br = {S(12), top + (list_item_h() - box) / 2,
			   S(12) + box, top + (list_item_h() - box) / 2 + box};
		fill_rect(dc, br, E.on[i] ? RGB(74, 158, 255) : RGB(55, 55, 58));
		if (E.on[i]) {
			RECT tick = {br.left + S(4), br.top + S(5), br.right - S(4),
				     br.bottom - S(7)};
			fill_rect(dc, tick, RGB(255, 255, 255));
		}
		RECT tr = {S(36), top, list_w() - S(46), top + list_item_h()};
		draw_text(dc, tr,
			  MOD_CN[i],
			  E.on[i] ? RGB(230, 230, 230) : RGB(130, 130, 130),
			  E.f, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
		char lb[32];
		snprintf(lb, sizeof lb, "%d", E.layer[i]);
		RECT lr = {list_w() - S(46), top, list_w() - S(10),
			   top + list_item_h()};
		draw_text(dc, lr, lb, RGB(120, 150, 180), E.f,
			  DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
	}

	if (!cv.right)
		return;

	/* 画布 */
	fill_rect(dc, cv, RGB(0, 0, 0));
	int w = cv.right - cv.left, h = cv.bottom - cv.top;
	/* 网格 12x12 暗线 + 中轴 */
	for (int i = 1; i < 12; i++) {
		int x = cv.left + w * i / 12;
		fill_rect(dc, (RECT){x, cv.top, x + 1, cv.bottom}, RGB(26, 26, 26));
		int y = cv.top + h * i / 12;
		fill_rect(dc, (RECT){cv.left, y, cv.right, y + 1}, RGB(26, 26, 26));
	}
	fill_rect(dc, (RECT){cv.left + w / 2, cv.top, cv.left + w / 2 + 1, cv.bottom},
		  RGB(45, 52, 60));
	fill_rect(dc, (RECT){cv.left, cv.top + h / 2, cv.right, cv.top + h / 2 + 1},
		  RGB(45, 52, 60));

	/* 模块块 */
	int ord[MAX_MODS];
	order_list(ord);
	for (int k = 0; k < MAX_MODS; k++) {
		int i = ord[k];
		RECT r;
		rc_px(cv, i, &r);
		COLORREF base = MOD_COLOR[i];
		if (!E.on[i]) {
			int rr = GetRValue(base) / 3, gg = GetGValue(base) / 3,
			    bb = GetBValue(base) / 3;
			fill_rect(dc, r, RGB(rr, gg, bb));
			RECT b = r;
			fill_rect(dc, (RECT){b.left, b.top, b.right, b.top + 1}, RGB(75, 75, 75));
			fill_rect(dc, (RECT){b.left, b.bottom - 1, b.right, b.bottom}, RGB(75, 75, 75));
			fill_rect(dc, (RECT){b.left, b.top, b.left + 1, b.bottom}, RGB(75, 75, 75));
			fill_rect(dc, (RECT){b.right - 1, b.top, b.right, b.bottom}, RGB(75, 75, 75));
		} else {
			fill_rect(dc, r, base);
		}
		RECT tr = {r.left + S(4), r.top + S(2), r.right - S(4),
			   r.bottom - S(2)};
		draw_text(dc, tr, MOD_CN[i], RGB(20, 20, 20), E.fb,
			  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
		if (i == E.sel) {
			HBRUSH pb = CreatePen(PS_SOLID, S(2), RGB(0, 229, 255));
			HGDIOBJ old = SelectObject(dc, pb);
			SelectObject(dc, (HGDIOBJ)GetStockObject(NULL_BRUSH));
			Rectangle(dc, r.left, r.top, r.right, r.bottom);
			SelectObject(dc, old);
			DeleteObject(pb);
			int hs = S(5);
			RECT c1 = {r.right - hs, r.bottom - hs, r.right + hs,
				   r.bottom + hs};
			fill_rect(dc, c1, RGB(0, 229, 255));
		}
	}

	/* 吸附线 */
	if (E.gv >= 0) {
		int x = cv.left + (int)lroundf(E.gv * w);
		for (int y = cv.top; y < cv.bottom; y += S(6))
			fill_rect(dc, (RECT){x, y, x + 1, y + S(3)}, RGB(0, 229, 255));
	}
	if (E.gh >= 0) {
		int y = cv.top + (int)lroundf(E.gh * h);
		for (int x = cv.left; x < cv.right; x += S(6))
			fill_rect(dc, (RECT){x, y, x + S(3), y + 1}, RGB(0, 229, 255));
	}

	/* 底部按钮 */
	COLORREF c1 = (E.btnHot == 1) ? RGB(64, 88, 112) : RGB(48, 48, 50);
	COLORREF c2 = (E.btnHot == 2) ? RGB(64, 88, 112) : RGB(48, 48, 50);
	COLORREF c3 = RGB(52, 52, 54);
	fill_rect(dc, b1, c3);
	fill_rect(dc, b2, c2);
	fill_rect(dc, b3, c1);
	draw_text(dc, b1, "恢复默认布局", RGB(210, 210, 210), E.f,
		  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
	draw_text(dc, b2, "取消", RGB(210, 210, 210), E.f,
		  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
	draw_text(dc, b3, "保存", RGB(240, 245, 250), E.fb,
		  DT_CENTER | DT_VCENTER | DT_SINGLELINE);

	/* 底部提示 */
	RECT hint = {list_w() + S(10), cl.bottom - S(38), cl.right - S(430),
		     cl.bottom - S(12)};
	char line[160];
	snprintf(line, sizeof line,
		 "拖整块移动 · 拖边角缩放 · 右键层级/旋转/对齐 · 双击开关 · 方向键微调（Ctrl 大步）");
	draw_text(dc, hint, line, RGB(120, 120, 120), E.f,
		  DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

/* ------------------------------------------------------------------ 交互 */

static void clamp_rc(int i)
{
	float x = E.rc[i][0], y = E.rc[i][1], w = E.rc[i][2], h = E.rc[i][3];
	if (w < MIN_SIZE) w = MIN_SIZE;
	if (h < MIN_SIZE) h = MIN_SIZE;
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > 1.0f) { if (x > 1.0f - MIN_SIZE) x = 1.0f - MIN_SIZE; w = 1.0f - x; }
	if (y + h > 1.0f) { if (y > 1.0f - MIN_SIZE) y = 1.0f - MIN_SIZE; h = 1.0f - y; }
	E.rc[i][0] = x; E.rc[i][1] = y; E.rc[i][2] = w; E.rc[i][3] = h;
}

static void do_move(int px, int py)
{
	if (E.drag < 0) return;
	RECT cv;
	canvas_rect(&cv);
	int w = cv.right - cv.left, h = cv.bottom - cv.top;
	if (!w || !h) return;
	int dx = px - E.dragStart.x, dy = py - E.dragStart.y;
	/* 死区 3px */
	if (abs(dx) + abs(dy) < 3) return;
	float fx = (float)dx / (float)w, fy = (float)dy / (float)h;
	float x = E.rc0[0], y = E.rc0[1], ww = E.rc0[2], hh = E.rc0[3];
	switch (E.dragMode) {
	case DRAG_BR: ww += fx; hh += fy; break;
	case DRAG_TL: x += fx; y += fy; ww -= fx; hh -= fy; break;
	case DRAG_TR: y += fy; ww += fx; hh -= fy; break;
	case DRAG_BL: x += fx; ww -= fx; hh += fy; break;
	case DRAG_TOP: y += fy; hh -= fy; break;
	case DRAG_BOT: hh += fy; break;
	case DRAG_LEFT: x += fx; ww -= fx; break;
	case DRAG_RIGHT: ww += fx; break;
	default: x += fx; y += fy; break;
	}
	if (ww < MIN_SIZE) {
		if (E.dragMode == DRAG_TL || E.dragMode == DRAG_BL || E.dragMode == DRAG_LEFT)
			x -= (MIN_SIZE - ww);
		ww = MIN_SIZE;
	}
	if (hh < MIN_SIZE) {
		if (E.dragMode == DRAG_TL || E.dragMode == DRAG_TR || E.dragMode == DRAG_TOP)
			y -= (MIN_SIZE - hh);
		hh = MIN_SIZE;
	}
	if (x < 0) { if (E.dragMode == DRAG_TL || E.dragMode == DRAG_BL || E.dragMode == DRAG_LEFT) ww += x; x = 0; }
	if (y < 0) { if (E.dragMode == DRAG_TL || E.dragMode == DRAG_TR || E.dragMode == DRAG_TOP) hh += y; y = 0; }
	if (x + ww > 1.0f) ww = 1.0f - x;
	if (y + hh > 1.0f) hh = 1.0f - y;

	E.gv = E.gh = -1.0f;
	if (E.dragMode == DRAG_MOVE) {
		float thr = 8.0f / (float)w, thry = 8.0f / (float)h;
		float vx[3] = {x, x + ww * 0.5f, x + ww};
		float hy[3] = {y, y + hh * 0.5f, y + hh};
		float tg[64], tgy[64];
		int nt = 0, ny = 0;
		tg[nt++] = 0.0f; tg[nt++] = 0.5f; tg[nt++] = 1.0f;
		tgy[ny++] = 0.0f; tgy[ny++] = 0.5f; tgy[ny++] = 1.0f;
		for (int i = 0; i < MAX_MODS; i++) {
			if (!E.on[i] || i == E.drag) continue;
			if (nt + 3 < 64) {
				tg[nt++] = E.rc[i][0];
				tg[nt++] = E.rc[i][0] + E.rc[i][2] * 0.5f;
				tg[nt++] = E.rc[i][0] + E.rc[i][2];
			}
			if (ny + 3 < 64) {
				tgy[ny++] = E.rc[i][1];
				tgy[ny++] = E.rc[i][1] + E.rc[i][3] * 0.5f;
				tgy[ny++] = E.rc[i][1] + E.rc[i][3];
			}
		}
		float best = thr, bx = 0, bp = -1;
		for (int a = 0; a < 3; a++)
			for (int t = 0; t < nt; t++) {
				float d = fabsf(vx[a] - tg[t]);
				if (d < best) { best = d; bx = tg[t] - vx[a]; bp = tg[t]; }
			}
		if (bp >= 0) { x += bx; E.gv = bp; }
		float besty = thry, by = 0, bpy = -1;
		for (int a = 0; a < 3; a++)
			for (int t = 0; t < ny; t++) {
				float d = fabsf(hy[a] - tgy[t]);
				if (d < besty) { besty = d; by = tgy[t] - hy[a]; bpy = tgy[t]; }
			}
			if (bpy >= 0) { y += by; E.gh = bpy; }
		if (x < 0) x = 0;
		if (y < 0) y = 0;
		if (x + ww > 1.0f) x = 1.0f - ww;
		if (y + hh > 1.0f) y = 1.0f - hh;
		if (x < 0) x = 0;
		if (y < 0) y = 0;
	}
	E.rc[E.drag][0] = x; E.rc[E.drag][1] = y;
	E.rc[E.drag][2] = ww; E.rc[E.drag][3] = hh;
}

static void layer_op(int i, int op)
{
	int lo = 0, hi = 0, any = 0;
	for (int k = 0; k < MAX_MODS; k++) {
		if (k == i) continue;
		if (!any) { lo = hi = E.layer[k]; any = 1; }
		if (E.layer[k] < lo) lo = E.layer[k];
		if (E.layer[k] > hi) hi = E.layer[k];
	}
	if (!any) { lo = hi = E.layer[i]; }
	switch (op) {
	case 0: E.layer[i] = E.layer[i] + 1; break;               /* 上一级 */
	case 1: E.layer[i] = E.layer[i] - 1; break;               /* 下一级 */
	case 2: E.layer[i] = hi + 1; break;                        /* 顶级 */
	case 3: E.layer[i] = lo - 1; break;                        /* 底级 */
	}
	if (E.layer[i] > 50) E.layer[i] = 50;
	if (E.layer[i] < -50) E.layer[i] = -50;
}

static void align_to(int i, int k)
{
	float mg = 0.02f;
	float w = E.rc[i][2], h = E.rc[i][3];
	int cx = k % 3, cy = k / 3;
	float x = cx == 0 ? mg : (cx == 1 ? (1.0f - w) * 0.5f : 1.0f - w - mg);
	float y = cy == 0 ? mg : (cy == 1 ? (1.0f - h) * 0.5f : 1.0f - h - mg);
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	E.rc[i][0] = x; E.rc[i][1] = y;
}

static void reset_one(int i)
{
	for (int r = 0; r < 4; r++) E.rc[i][r] = DEF_RECT[i][r];
	E.layer[i] = 0;
}

/* 右键菜单：命令 2000 + idx*100 + n */
static void popup_menu(int i, int sx, int sy)
{
	HMENU m = CreatePopupMenu();
	HMENU sub;
	AppendMenuW(m, MF_STRING, 2000 + i * 100 + 0, L"显示 / 隐藏该模块");
	sub = CreatePopupMenu();
	AppendMenuW(sub, MF_STRING, 2000 + i * 100 + 10, L"0°");
	AppendMenuW(sub, MF_STRING, 2000 + i * 100 + 11, L"90°");
	AppendMenuW(sub, MF_STRING, 2000 + i * 100 + 12, L"180°");
	AppendMenuW(sub, MF_STRING, 2000 + i * 100 + 13, L"270°");
	AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, L"旋转");
	sub = CreatePopupMenu();
	const wchar_t *grid[9] = {L"左上", L"上", L"右上", L"左", L"居中",
				  L"右", L"左下", L"下", L"右下"};
	for (int k = 0; k < 9; k++)
		AppendMenuW(sub, MF_STRING, 2000 + i * 100 + 20 + k, grid[k]);
	AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, L"对齐到画布");
	sub = CreatePopupMenu();
	AppendMenuW(sub, MF_STRING, 2000 + i * 100 + 30, L"向上一级");
	AppendMenuW(sub, MF_STRING, 2000 + i * 100 + 31, L"向下一级");
	AppendMenuW(sub, MF_STRING, 2000 + i * 100 + 32, L"置为顶级");
	AppendMenuW(sub, MF_STRING, 2000 + i * 100 + 33, L"置为底级");
	AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, L"层级");
	AppendMenuW(m, MF_STRING, 2000 + i * 100 + 40, L"铺满画布");
	AppendMenuW(m, MF_STRING, 2000 + i * 100 + 41, L"复位为默认");
	AppendMenuW(m, MF_SEPARATOR, 0, NULL);
	AppendMenuW(m, MF_STRING, 2000 + i * 100 + 50, L"全部复位为默认");

	int cmd = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN,
				      sx, sy, 0, E.hwnd, NULL);
	DestroyMenu(m);
	if (cmd < 2000) return;
	int idx = (cmd - 2000) / 100, opt = (cmd - 2000) % 100;
	if (idx < 0 || idx >= MAX_MODS) return;

	obs_data_t *st;
	if (opt == 0) {
		E.on[idx] = !E.on[idx];
	} else if (opt >= 10 && opt <= 13) {
		st = obs_source_get_settings(E.src);
		char k[80];
		eqkey(k, sizeof k, "rot", MOD_ID[idx], -1);
		obs_data_set_int(st, k, opt - 10);
		obs_source_update(E.src, st);
		obs_data_release(st);
	} else if (opt >= 20 && opt <= 28) {
		align_to(idx, opt - 20);
	} else if (opt >= 30 && opt <= 33) {
		layer_op(idx, opt - 30);
	} else if (opt == 40) {
		E.rc[idx][0] = 0; E.rc[idx][1] = 0; E.rc[idx][2] = 1; E.rc[idx][3] = 1;
	} else if (opt == 41) {
		reset_one(idx);
	} else if (opt == 50) {
		for (int k = 0; k < MAX_MODS; k++) reset_one(k);
	}
	ed_save();
	InvalidateRect(E.hwnd, NULL, FALSE);
}

/* ------------------------------------------------------------------ 窗口 */

static int btn_hit(int x, int y)
{
	RECT b1, b2, b3;
	btn_rects(&b1, &b2, &b3);
	POINT p = {x, y};
	if (PtInRect(&b1, p)) return 3;
	if (PtInRect(&b2, p)) return 2;
	if (PtInRect(&b3, p)) return 1;
	return 0;
}

static LRESULT CALLBACK ed_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_CREATE: {
		E.hwnd = h;
		E.scale = 96;
		HDC dc = GetDC(h);
		E.scale = GetDeviceCaps(dc, LOGPIXELSY);
		ReleaseDC(h, dc);
		if (E.scale <= 0 || E.scale > 480) E.scale = 96;
		E.f = mkfont(S(14), 0);
		E.fb = mkfont(S(14), 1);
		ed_load();
		ed_snapshot();
		return 0;
	}
	case WM_PAINT: {
		PAINTSTRUCT ps;
		HDC dc = BeginPaint(h, &ps);
		RECT cl;
		GetClientRect(h, &cl);
		HDC mem = CreateCompatibleDC(dc);
		HBITMAP bmp = CreateCompatibleBitmap(dc, cl.right, cl.bottom);
		HGDIOBJ old = SelectObject(mem, bmp);
		draw_all(mem, cl);
		BitBlt(dc, 0, 0, cl.right, cl.bottom, mem, 0, 0, SRCCOPY);
		SelectObject(mem, old);
		DeleteObject(bmp);
		DeleteDC(mem);
		EndPaint(h, &ps);
		return 0;
	}
	case WM_ERASEBKGND:
		return 1;
	case WM_LBUTTONDOWN: {
		int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
		int b = btn_hit(x, y);
		if (b) { E.btnHot = b; InvalidateRect(h, NULL, FALSE); return 0; }
		int li = list_hit(x, y);
		if (li >= 0) {
			if (in_checkbox(x, y, li)) { E.on[li] = !E.on[li]; ed_save(); }
			E.sel = li;
			InvalidateRect(h, NULL, FALSE);
			return 0;
		}
		int i = hit_test(x, y);
		if (i >= 0) {
			E.sel = i;
			E.drag = i;
			E.dragMode = edge_mode(x, y, i);
			for (int r = 0; r < 4; r++) E.rc0[r] = E.rc[i][r];
			E.dragStart.x = x;
			E.dragStart.y = y;
			SetCapture(h);
			InvalidateRect(h, NULL, FALSE);
			return 0;
		}
		E.sel = -1;
		InvalidateRect(h, NULL, FALSE);
		return 0;
	}
	case WM_MOUSEMOVE: {
		int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
		if (E.drag >= 0) {
			do_move(x, y);
			InvalidateRect(h, NULL, FALSE);
			return 0;
		}
		int b = btn_hit(x, y), li = list_hit(x, y);
		int nh = b ? b : 0;
		if (!b && li >= 0) nh = 0;
		if (E.btnHot != nh) { E.btnHot = nh; InvalidateRect(h, NULL, FALSE); }
		int hh = hit_test(x, y);
		if (hh >= 0) {
			int m = edge_mode(x, y, hh);
			static LPCSTR curs[] = {NULL, IDC_HAND, IDC_SIZENWSE,
						IDC_SIZENWSE, IDC_SIZENESW,
						IDC_SIZENESW, IDC_SIZENS,
						IDC_SIZENS, IDC_SIZEWE, IDC_SIZEWE};
			SetCursor(LoadCursorA(NULL, curs[m]));
		} else {
			SetCursor(LoadCursor(NULL, li >= 0 ? IDC_HAND : IDC_ARROW));
		}
		return 0;
	}
	case WM_LBUTTONUP: {
		if (E.drag >= 0) {
			int i = E.drag;
			clamp_rc(i);
			ed_save();
			E.drag = -1;
			E.dragMode = 0;
			E.gv = E.gh = -1;
			ReleaseCapture();
			InvalidateRect(h, NULL, FALSE);
			return 0;
		}
		int b = btn_hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
		if (b == 1) { ed_save(); DestroyWindow(h); }
		else if (b == 2) { ed_restore_snapshot(); ed_save(); DestroyWindow(h); }
		else if (b == 3) {
			for (int k = 0; k < MAX_MODS; k++) reset_one(k);
			ed_save();
			InvalidateRect(h, NULL, FALSE);
		}
		E.btnHot = 0;
		return 0;
	}
	case WM_RBUTTONUP: {
		int i = hit_test(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
		if (i >= 0) {
			E.sel = i;
			InvalidateRect(h, NULL, FALSE);
			POINT p;
			GetCursorPos(&p);
			popup_menu(i, p.x, p.y);
		}
		return 0;
	}
	case WM_LBUTTONDBLCLK: {
		int i = hit_test(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
		if (i >= 0) { E.on[i] = !E.on[i]; ed_save(); InvalidateRect(h, NULL, FALSE); }
		return 0;
	}
	case WM_KEYDOWN:
		if (wp == VK_ESCAPE) { DestroyWindow(h); return 0; }
		if (wp == VK_RETURN) { ed_save(); DestroyWindow(h); return 0; }
		if (wp == VK_DELETE && E.sel >= 0) { E.on[E.sel] = !E.on[E.sel]; ed_save(); InvalidateRect(h, NULL, FALSE); return 0; }
		if ((wp == VK_LEFT || wp == VK_RIGHT || wp == VK_UP || wp == VK_DOWN) && E.sel >= 0) {
			float d = (GetKeyState(VK_CONTROL) & 0x8000) ? 0.05f : 0.005f;
			if (wp == VK_LEFT) E.rc[E.sel][0] -= d;
			if (wp == VK_RIGHT) E.rc[E.sel][0] += d;
			if (wp == VK_UP) E.rc[E.sel][1] -= d;
			if (wp == VK_DOWN) E.rc[E.sel][1] += d;
			clamp_rc(E.sel);
			ed_save();
			InvalidateRect(h, NULL, FALSE);
			return 0;
		}
		return 0;
	case WM_SIZE:
		InvalidateRect(h, NULL, FALSE);
		return 0;
	case WM_DESTROY:
		if (E.f) DeleteObject(E.f);
		if (E.fb) DeleteObject(E.fb);
		E.f = E.fb = NULL;
		E.src = NULL;
		E.hwnd = NULL;
		PostQuitMessage(0);
		return 0;
	case WM_CLOSE:
		ed_restore_snapshot();
		ed_save();
		DestroyWindow(h);
		return 0;
	}
	return DefWindowProcW(h, msg, wp, lp);
}

static void run_editor(void)
{
	static int registered = 0;
	if (!registered) {
		WNDCLASSEXW wc;
		memset(&wc, 0, sizeof wc);
		wc.cbSize = sizeof wc;
		wc.style = CS_DBLCLKS;
		wc.lpfnWndProc = ed_proc;
		wc.hInstance = GetModuleHandle(NULL);
		wc.hCursor = LoadCursor(NULL, IDC_ARROW);
		wc.lpszClassName = L"PyVizLayoutEditor";
		wc.hbrBackground = NULL;
		if (!RegisterClassExW(&wc)) return;
		registered = 1;
	}

	HWND owner = GetActiveWindow();
	if (!owner) owner = GetForegroundWindow();

	int cw = S(1120), ch = S(720);
	RECT wr = {0, 0, cw, ch};
	AdjustWindowRectEx(&wr, WS_OVERLAPPEDWINDOW, FALSE, 0);
	int ww = wr.right - wr.left, wh = wr.bottom - wr.top;

	RECT orc = {0, 0, 0, 0};
	if (owner) GetWindowRect(owner, &orc);
	int x = orc.left + ((orc.right - orc.left) - ww) / 2;
	int y = orc.top + ((orc.bottom - orc.top) - wh) / 2;
	if (x < 0) x = 0;
	if (y < 0) y = 0;

	HWND h = CreateWindowExW(WS_EX_TOOLWINDOW, L"PyVizLayoutEditor",
				 L"pyviz 布局编辑器", WS_OVERLAPPEDWINDOW,
				 x, y, ww, wh, owner, NULL, GetModuleHandle(NULL),
				 NULL);
	if (!h) return;

	if (owner) EnableWindow(owner, FALSE);
	ShowWindow(h, SW_SHOW);
	SetForegroundWindow(h);
	SetFocus(h);

	MSG msg;
	while (GetMessageW(&msg, NULL, 0, 0)) {
		if (msg.hwnd == h || IsChild(h, msg.hwnd) || msg.message == WM_QUIT) {
			if (!IsDialogMessageW(h, &msg)) {
				TranslateMessage(&msg);
				DispatchMessageW(&msg);
			}
		} else {
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
		if (msg.message == WM_QUIT) break;
	}
	if (owner) {
		EnableWindow(owner, TRUE);
		SetForegroundWindow(owner);
	}
}

/* OBS 侧入口，与 pyviz.c 的声明一致 */
void pyviz_open_layout_editor(obs_source_t *src)
{
	if (!src) return;
	if (E.hwnd) return; /* 已经开着 */
	E.src = src;
	/* 吸附线初值 */
	E.gv = E.gh = -1.0f;
	E.drag = -1;
	run_editor();
}
