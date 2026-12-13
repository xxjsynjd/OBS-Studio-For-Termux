/* 布局编辑器：模块列表 + 画布拖拽 + 模块右键参数菜单 */
#include <obs-module.h>
#include <dlfcn.h>
#include <QtWidgets/QDialog>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QListWidgetItem>
#include <QtWidgets/QWidget>
#include <QtWidgets/QMenu>
#include <QtWidgets/QInputDialog>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QFrame>
#include <QtWidgets/QPushButton>
#include <QtCore/QSignalBlocker>
#include <QtWidgets/QApplication>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QMouseEvent>
#include <QtGui/QContextMenuEvent>
#include <functional>
#include <QtCore/QStringList>

#define MAX_MODS 13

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
	param_def params[12];
};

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

static const mod_def MODS[MAX_MODS] = {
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
};

class Canvas : public QWidget {
public:
	obs_source_t *src;
	float rc[MAX_MODS][4];
	bool on[MAX_MODS];
	int drag = -1;
	int dragMode = 0;
	QPoint dragStart;
	float rc0[4] = {0, 0, 0, 0};
	QPoint dragAt;

	bool snapOn = true;    /* 吸附总开关（含吸附线） */
	bool dockOn = false;   /* 停靠吸附：其他模块的边也参与吸附（无缝对接） */
	float gvPos = -1.0f;   /* 当前吸附参考线（归一，<0 无） */
	float ghPos = -1.0f;

	std::function<void(int, QPoint)> onCtx;
	int rot[MAX_MODS] = {};
	int mlayer[MAX_MODS] = {};   /* 模块叠放次序，默认 = 索引 */
	float crop[MAX_MODS][4] = {};

	Canvas(obs_source_t *s, QWidget *parent = nullptr) : QWidget(parent), src(s)
	{
		setMinimumSize(560, 320);
		setMouseTracking(true);
		load();
	}

	void load()
	{
		obs_data_t *st = obs_source_get_settings(src);
		for (int i = 0; i < MAX_MODS; i++) {
			char k[64];
			snprintf(k, sizeof k, "on_%s", MODS[i].id);
			on[i] = obs_data_get_bool(st, k);
			snprintf(k, sizeof k, "rot_%s", MODS[i].id);
			rot[i] = (int)obs_data_get_int(st, k) & 3;
			for (int c = 0; c < 4; c++) {
				snprintf(k, sizeof k, "crop_%s_%d", MODS[i].id, c);
				crop[i][c] = (float)obs_data_get_double(st, k);
			}
			for (int r = 0; r < 4; r++) {
				char rk[64];
				snprintf(rk, sizeof rk, "rect_%s_%d", MODS[i].id, r);
				rc[i][r] = (float)obs_data_get_double(st, rk);
			}
		 {
				char lk[64];
				snprintf(lk, sizeof lk, "layer_%s", MODS[i].id);
				mlayer[i] = (int)obs_data_get_int(st, lk);
			}
			if (rc[i][2] <= 0.0f || rc[i][3] <= 0.0f) {
				for (int q = 0; q < 4; q++) rc[i][q] = DEF_RECT[i][q];
			}
		}
		obs_data_release(st);
		update();
	}

	/* 画布按 1920:1080 显示（letterbox），避免方块比例失真、拖动换算错位 */
	QRect vp() const
	{
		int w = width(), h = height();
		double ar = 1920.0 / 1080.0;
		int vw = w, vh = (int)(w / ar);
		if (vh > h) {
			vh = h;
			vw = (int)(h * ar);
		}
		return QRect((w - vw) / 2, (h - vh) / 2, vw, vh);
	}

	QRect modRect(int i) const
	{
		QRect b = vp();
		return QRect(b.x() + (int)(rc[i][0] * b.width()),
			     b.y() + (int)(rc[i][1] * b.height()),
			     (int)(rc[i][2] * b.width()),
			     (int)(rc[i][3] * b.height()));
	}

	float rcV(int i, int k) const { return rc[i][k]; }
	void setRect(int i, float x, float y, float w, float h)
	{
		rc[i][0] = x; rc[i][1] = y; rc[i][2] = w; rc[i][3] = h;
		update();
	}

	void save()
	{
		obs_data_t *st = obs_source_get_settings(src);
		for (int i = 0; i < MAX_MODS; i++) {
			char k[64];
			snprintf(k, sizeof k, "on_%s", MODS[i].id);
			obs_data_set_bool(st, k, on[i]);
			snprintf(k, sizeof k, "rot_%s", MODS[i].id);
			obs_data_set_int(st, k, rot[i]);
			snprintf(k, sizeof k, "layer_%s", MODS[i].id);
			obs_data_set_int(st, k, mlayer[i]);
			for (int c = 0; c < 4; c++) {
				snprintf(k, sizeof k, "crop_%s_%d", MODS[i].id, c);
				obs_data_set_double(st, k, crop[i][c]);
			}
			for (int r = 0; r < 4; r++) {
				char rk[64];
				snprintf(rk, sizeof rk, "rect_%s_%d", MODS[i].id, r);
				obs_data_set_double(st, rk, rc[i][r]);
			}
		}
		obs_source_update(src, st);
		obs_data_release(st);
		/* 让 OBS 立刻把改动写进场景集合，避免"拖完重启就丢" */
		typedef void (*save_fn)(void);
		static save_fn sf = (save_fn)dlsym(RTLD_DEFAULT, "obs_frontend_save");
		if (!sf) sf = (save_fn)dlsym(RTLD_DEFAULT, "obs_frontend_save_scene");
		if (sf) sf();
		update();
	}

	int hit(QPoint p)
	{
		for (int i = MAX_MODS - 1; i >= 0; i--) {
			if (!on[i]) continue;
			QRect r = modRect(i);
			if (r.contains(p)) return i;
		}
		return -1;
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter pr(this);
		pr.fillRect(rect(), QColor(12, 13, 17));
		QRect b = vp();
		pr.fillRect(b, QColor(24, 26, 30));
		pr.setPen(QColor(60, 66, 76));
		for (int y = b.top(); y <= b.bottom(); y += 20)
			pr.drawLine(b.left(), y, b.right(), y);
		for (int x = b.left(); x <= b.right(); x += 20)
			pr.drawLine(x, b.top(), x, b.bottom());
		pr.setPen(QColor(90, 100, 120));
		pr.drawRect(b.adjusted(0, 0, -1, -1));

		int ord[MAX_MODS];
		for (int i = 0; i < MAX_MODS; i++) ord[i] = i;
		for (int i = 1; i < MAX_MODS; i++) {
			int v = ord[i], j = i - 1;
			while (j >= 0 && mlayer[ord[j]] > mlayer[v]) { ord[j + 1] = ord[j]; j--; }
			ord[j + 1] = v;
		}
		for (int oi = 0; oi < MAX_MODS; oi++) {
			int i = ord[oi];
			if (!on[i]) continue;
			QRect r = modRect(i);
			r = r.intersected(b);
			QColor c((int)(90 + i * 18), (int)(150 - i * 10), 220, 90);
			pr.fillRect(r, c);
			pr.setPen(QColor(230, 235, 245));
			pr.drawRect(r.adjusted(0, 0, -1, -1));
			/* 名字按绘制次序错行，块完全重叠时也能看出是几层、谁在谁上面 */
			pr.drawText(r.adjusted(6, 2 + (oi % 3) * 14, -4, -2),
				    Qt::AlignLeft | Qt::AlignVCenter,
				    QString::fromUtf8(MODS[i].name));
			if (rot[i])
				pr.drawText(r.adjusted(6, 2, -4, -2), Qt::AlignRight | Qt::AlignVCenter,
					    QString("%1°").arg(rot[i] * 90));
			float cl = crop[i][0], ct = crop[i][1], cr = crop[i][2], cb = crop[i][3];
			if (cl + ct + cr + cb > 0.0001f) {
				QRectF inner = r.adjusted(r.width() * cl, r.height() * ct,
							  -r.width() * cr, -r.height() * cb);
				pr.setPen(QPen(QColor(255, 190, 60), 1, Qt::DashLine));
				pr.drawRect(inner);
				pr.setPen(QPen(QColor(255, 190, 60, 40), 1));
				pr.setBrush(QColor(0, 0, 0, 90));
				pr.drawRect(r.adjusted(0, 0, 0, 0));
				pr.setBrush(Qt::NoBrush);
				pr.setPen(QPen(QColor(120, 140, 170), 1));
			}
			pr.setPen(QColor(210, 220, 235, 180));
			QPainterPath hp;
			hp.moveTo(r.right() - 10, r.bottom() - 2);
			hp.lineTo(r.right() - 2, r.bottom() - 2);
			hp.lineTo(r.right() - 2, r.bottom() - 10);
			pr.drawPath(hp);
		}
		/* 吸附参考线：跟块一样的青色虚线，贯穿整个画布视口 */
		if (snapOn && drag >= 0) {
			pr.setPen(QPen(QColor(90, 225, 255), 1, Qt::DashLine));
			if (gvPos >= 0.0f) {
				int gx = b.x() + (int)(gvPos * (float)b.width());
				pr.drawLine(gx, b.top(), gx, b.bottom());
			}
			if (ghPos >= 0.0f) {
				int gy = b.y() + (int)(ghPos * (float)b.height());
				pr.drawLine(b.left(), gy, b.right(), gy);
			}
			pr.setPen(Qt::NoPen);
		}
	}

	/* 像普通窗口一样：拖块内=移动，拖四个角/四条边=缩放 */
	int edgeMode(QPoint p, int i)
	{
		QRect r = modRect(i);
		const int cw = 18, ew = 7;
		bool L = p.x() - r.left() <= ew;
		bool R = r.right() - p.x() <= ew;
		bool T = p.y() - r.top() <= ew;
		bool B = r.bottom() - p.y() <= ew;
		bool cL = p.x() - r.left() <= cw;
		bool cR = r.right() - p.x() <= cw;
		bool cT = p.y() - r.top() <= cw;
		bool cB = r.bottom() - p.y() <= cw;
		if (cL && cT) return 3;
		if (cR && cT) return 4;
		if (cL && cB) return 5;
		if (cR && cB) return 2;
		if (T) return 6;
		if (B) return 7;
		if (L) return 8;
		if (R) return 9;
		return 1;
	}

	Qt::CursorShape curFor(int m)
	{
		switch (m) {
		case 2: case 3: return Qt::SizeFDiagCursor;
		case 4: case 5: return Qt::SizeBDiagCursor;
		case 6: case 7: return Qt::SizeVerCursor;
		case 8: case 9: return Qt::SizeHorCursor;
		default: return Qt::ClosedHandCursor;
		}
	}

	void mousePressEvent(QMouseEvent *e) override
	{
		drag = hit(e->pos());
		if (drag >= 0) {
			for (int k = 0; k < 4; k++)
				rc0[k] = rc[drag][k];
			dragMode = edgeMode(e->pos(), drag);
			setCursor(curFor(dragMode));
		}
		dragStart = e->pos();
		update();
	}

	void mouseMoveEvent(QMouseEvent *e) override
	{
		if (drag < 0) {
			int hh = hit(e->pos());
			if (hh >= 0) setCursor(curFor(edgeMode(e->pos(), hh)));
			else unsetCursor();
			return;
		}
		/* 死区：按下后 3px 内不动就当点击，避免轻点一下就把块缩成窄条 */
		if ((e->pos() - dragStart).manhattanLength() < 3)
			return;
		QRect b = vp();
		float dx = (float)(e->pos().x() - dragStart.x()) / (float)(b.width() ? b.width() : 1);
		float dy = (float)(e->pos().y() - dragStart.y()) / (float)(b.height() ? b.height() : 1);
		float x = rc0[0], y = rc0[1], w = rc0[2], h = rc0[3];
		switch (dragMode) {
		case 2: w += dx; h += dy; break;
		case 3: x += dx; y += dy; w -= dx; h -= dy; break;
		case 4: y += dy; w += dx; h -= dy; break;
		case 5: x += dx; w -= dx; h += dy; break;
		case 6: y += dy; h -= dy; break;
		case 7: h += dy; break;
		case 8: x += dx; w -= dx; break;
		case 9: w += dx; break;
		default: x += dx; y += dy; break;
		}
		if (w < 0.02f) {
			if (dragMode == 3 || dragMode == 5 || dragMode == 8) x -= (0.02f - w);
			w = 0.02f;
		}
		if (h < 0.02f) {
			if (dragMode == 3 || dragMode == 4 || dragMode == 6) y -= (0.02f - h);
			h = 0.02f;
		}
		if (x < 0) { if (dragMode == 3 || dragMode == 5 || dragMode == 8) w += x; x = 0; }
		if (y < 0) { if (dragMode == 3 || dragMode == 4 || dragMode == 6) h += y; y = 0; }
		if (x + w > 1.0f) w = 1.0f - x;
		if (y + h > 1.0f) h = 1.0f - y;

		/* 吸附：拖整块时把左/中/右、上/中/下吸到画布中线边线或别的模块边 */
		gvPos = ghPos = -1.0f;
		if (snapOn && dragMode <= 1) {
			float thr = 8.0f / (float)(b.width() ? b.width() : 1);
			float thry = 8.0f / (float)(b.height() ? b.height() : 1);
			float vx[3] = {x, x + w * 0.5f, x + w};
			float hy[3] = {y, y + h * 0.5f, y + h};
			float tg[64];
			int nt = 0;
			tg[nt++] = 0.0f;
			tg[nt++] = 0.5f;
			tg[nt++] = 1.0f;
			if (dockOn) {
				for (int i = 0; i < MAX_MODS && nt + 3 < 64; i++) {
					if (!on[i] || i == drag) continue;
					tg[nt++] = rc[i][0];
					tg[nt++] = rc[i][0] + rc[i][2] * 0.5f;
					tg[nt++] = rc[i][0] + rc[i][2];
				}
			}
			float best = thr, bx = 0, bp = -1;
			for (int a = 0; a < 3; a++)
				for (int t = 0; t < nt; t++) {
					float d = fabsf(vx[a] - tg[t]);
					if (d < best) { best = d; bx = tg[t] - vx[a]; bp = tg[t]; }
				}
			if (bp >= 0) { x += bx; gvPos = bp; }

			float tgy[64];
			int ny = 0;
			tgy[ny++] = 0.0f;
			tgy[ny++] = 0.5f;
			tgy[ny++] = 1.0f;
			if (dockOn) {
				for (int i = 0; i < MAX_MODS && ny + 3 < 64; i++) {
					if (!on[i] || i == drag) continue;
					tgy[ny++] = rc[i][1];
					tgy[ny++] = rc[i][1] + rc[i][3] * 0.5f;
					tgy[ny++] = rc[i][1] + rc[i][3];
				}
			}
			float besty = thry, by = 0, bpy = -1;
			for (int a = 0; a < 3; a++)
				for (int t = 0; t < ny; t++) {
					float d = fabsf(hy[a] - tgy[t]);
					if (d < besty) { besty = d; by = tgy[t] - hy[a]; bpy = tgy[t]; }
				}
			if (bpy >= 0) { y += by; ghPos = bpy; }

			if (x < 0) x = 0;
			if (y < 0) y = 0;
			if (x + w > 1.0f) x = 1.0f - w;
			if (y + h > 1.0f) y = 1.0f - h;
			if (x < 0) x = 0;
			if (y < 0) y = 0;
		}
		rc[drag][0] = x; rc[drag][1] = y; rc[drag][2] = w; rc[drag][3] = h;
		update();
	}

	void mouseReleaseEvent(QMouseEvent *) override
	{
		if (drag >= 0) save();
		drag = -1;
		dragMode = 0;
		gvPos = ghPos = -1.0f;
		unsetCursor();
		update();
	}

	void contextMenuEvent(QContextMenuEvent *e) override
	{
		int i = hit(e->pos());
		if (i >= 0 && onCtx)
			onCtx(i, e->globalPos());
	}
};

class LayoutDialog : public QDialog {
public:
	obs_source_t *src;
	Canvas *canvas;
	QListWidget *list;
	QCheckBox *en;
	QCheckBox *snapChk = nullptr;
	QCheckBox *dockChk = nullptr;
	QListWidgetItem *items[MAX_MODS];

	LayoutDialog(obs_source_t *s) : src(s)
	{
		setWindowTitle(QString::fromUtf8("界面编辑器"));
		resize(1000, 660);
		if (qApp) setStyleSheet(qApp->styleSheet());

		auto *root = new QHBoxLayout(this);

		/* 左栏放进滚动区：窗口被拖小或屏幕矮时，底部的三个开关不会被裁掉 */
		auto *leftHost = new QWidget(this);
		auto *left = new QVBoxLayout(leftHost);
		left->setContentsMargins(0, 0, 0, 0);
		left->setSpacing(6);
		list = new QListWidget(leftHost);
		list->setContextMenuPolicy(Qt::CustomContextMenu);
		list->setMinimumHeight(120);
		obs_data_t *st0 = obs_source_get_settings(s);
		{
			QSignalBlocker blk(list);
			for (int i = 0; i < MAX_MODS; i++) {
				char k[64];
				snprintf(k, sizeof k, "on_%s", MODS[i].id);
				items[i] = new QListWidgetItem(QString::fromUtf8(MODS[i].name));
				items[i]->setFlags(items[i]->flags() | Qt::ItemIsUserCheckable);
				items[i]->setCheckState(obs_data_get_bool(st0, k) ? Qt::Checked
										 : Qt::Unchecked);
				list->addItem(items[i]);
			}
		}
		obs_data_release(st0);
		left->addWidget(new QLabel(QString::fromUtf8("模块（右键改参数）"), leftHost));
		left->addWidget(list, 1);
		en = new QCheckBox(QString::fromUtf8("显示选中模块"), leftHost);
		left->addWidget(en);

		/* 左下角：吸附线 / 停靠吸附 */
		snapChk = new QCheckBox(QString::fromUtf8("开启吸附线"), leftHost);
		snapChk->setChecked(true);
		snapChk->setToolTip(QString::fromUtf8(
			"拖动模块时把左/中/右、上/中/下吸到画布边线和 1/2 中线，命中位置画青色虚线"));
		left->addWidget(snapChk);
		dockChk = new QCheckBox(QString::fromUtf8("停靠吸附"), leftHost);
		dockChk->setChecked(false);
		dockChk->setToolTip(QString::fromUtf8(
			"除画布边线外，其他模块的左/中/右、上/中/下也作为吸附目标，松手即无缝贴靠"));
		left->addWidget(dockChk);

		auto *lscroll = new QScrollArea(this);
		lscroll->setWidget(leftHost);
		lscroll->setWidgetResizable(true);
		lscroll->setFrameShape(QFrame::NoFrame);
		lscroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		root->addWidget(lscroll, 1);

		canvas = new Canvas(s, this);
		root->addWidget(canvas, 2);

		connect(list, &QListWidget::customContextMenuRequested, this,
			[this](const QPoint &p) { popup(p); });
		connect(list, &QListWidget::itemChanged, this, [this](QListWidgetItem *) {
			applyFromList();
			canvas->save();
		});
		connect(en, &QCheckBox::clicked, this, [this](bool) { canvas->update(); });
		connect(snapChk, &QCheckBox::toggled, this, [this](bool v) {
			canvas->snapOn = v;
			if (!v) { canvas->gvPos = canvas->ghPos = -1.0f; }
			canvas->update();
		});
		connect(dockChk, &QCheckBox::toggled, this, [this](bool v) {
			canvas->dockOn = v;
			canvas->update();
		});
		canvas->onCtx = [this](int i, QPoint gp) { popupAt(i, gp); };
		applyFromList();
	}

	void applyFromList()
	{
		for (int i = 0; i < MAX_MODS; i++)
			canvas->on[i] = items[i]->checkState() == Qt::Checked;
		canvas->update();
	}

	void popup(const QPoint &p)
	{
		auto *it = list->itemAt(p);
		if (!it) return;
		popupAt(list->row(it), list->mapToGlobal(p));
	}

	void popupAt(int idx, QPoint gp)
	{
		if (idx < 0 || idx >= MAX_MODS) return;
		QMenu menu(this);
		obs_data_t *st = obs_source_get_settings(src);
		for (int q = 0; q < MODS[idx].nparams; q++) {
			const param_def &pd = MODS[idx].params[q];
			char key[96];
			snprintf(key, sizeof key, "%s_%s", MODS[idx].id, pd.key);
			QString text;
			if (pd.is_bool) {
				text = QString("%1: %2").arg(QString::fromUtf8(pd.label))
					.arg(obs_data_get_bool(st, key) ? "开" : "关");
			} else {
				text = QString("%1: %2").arg(QString::fromUtf8(pd.label))
					.arg(obs_data_get_double(st, key));
			}
			QAction *a = menu.addAction(text);
			connect(a, &QAction::triggered, this, [this, idx, q, key]() {
				editParam(idx, q, key);
			});
		}
		QAction *lay = menu.addAction(QString::fromUtf8("层级：%1（点击修改）")
						      .arg(canvas->mlayer[idx]));
		connect(lay, &QAction::triggered, this, [this, idx]() { editLayer(idx); });
		const char *lops[4] = {"向上一级", "向下一级", "置为顶级", "置为底级"};
		for (int q = 0; q < 4; q++) {
			QAction *a = menu.addAction(QString::fromUtf8(lops[q]));
			connect(a, &QAction::triggered, this, [this, idx, q]() { shiftRank(idx, q); });
		}

		QAction *rst = menu.addAction(QString::fromUtf8("恢复默认位置与尺寸"));
		connect(rst, &QAction::triggered, this, [this, idx]() {
			for (int q = 0; q < 4; q++) canvas->rc[idx][q] = DEF_RECT[idx][q];
			canvas->update();
			canvas->save();
		});

		QAction *geo = menu.addAction(QString::fromUtf8("位置与尺寸…"));
		connect(geo, &QAction::triggered, this, [this, idx]() { editGeometry(idx); });
		QAction *vis = menu.addAction(QString::fromUtf8("显示 / 隐藏该模块"));
		connect(vis, &QAction::triggered, this, [this, idx]() { toggleVisible(idx); });
		QMenu *rm = menu.addMenu(QString::fromUtf8("旋转"));
		const char *deg[4] = {"0°", "90°", "180°", "270°"};
		for (int k = 0; k < 4; k++) {
			QAction *a = rm->addAction(QString::fromUtf8(deg[k]));
			a->setCheckable(true);
			a->setChecked(canvas->rot[idx] == k);
			connect(a, &QAction::triggered, this, [this, idx, k]() {
				canvas->rot[idx] = k;
				canvas->update();
				canvas->save();
			});
		}
		QMenu *am = menu.addMenu(QString::fromUtf8("对齐到画布"));
		const char *grid[9] = {"左上", "上", "右上", "左", "居中", "右", "左下", "下", "右下"};
		for (int k = 0; k < 9; k++) {
			QAction *a = am->addAction(QString::fromUtf8(grid[k]));
			connect(a, &QAction::triggered, this, [this, idx, k]() {
				float mg = 0.02f;
				float w = canvas->rcV(idx, 2), h = canvas->rcV(idx, 3);
				int cx = k % 3, cy = k / 3;
				float x = cx == 0 ? mg : (cx == 1 ? (1.0f - w) * 0.5f : 1.0f - w - mg);
				float y = cy == 0 ? mg : (cy == 1 ? (1.0f - h) * 0.5f : 1.0f - h - mg);
				if (x < 0) x = 0;
				if (y < 0) y = 0;
				canvas->setRect(idx, x, y, w, h);
				canvas->save();
			});
		}
		QAction *cr = menu.addAction(QString::fromUtf8("裁剪（左/上/右/下）…"));
		connect(cr, &QAction::triggered, this, [this, idx]() { editCrop(idx); });
		QAction *fill = menu.addAction(QString::fromUtf8("铺满画布"));
		connect(fill, &QAction::triggered, this, [this, idx]() {
			canvas->setRect(idx, 0.0f, 0.0f, 1.0f, 1.0f);
			canvas->save();
		});
		menu.addSeparator();
		QAction *all = menu.addAction(QString::fromUtf8("全部复位为默认"));
		connect(all, &QAction::triggered, this, [this, idx]() { reset(idx); });
		obs_data_release(st);
		menu.exec(gp);
	}

	void editCrop(int idx)
	{
		Canvas *c = canvas;
		const char *lbl[4] = {"左边", "上边", "右边", "下边"};
		for (int k = 0; k < 4; k++) {
			bool ok = false;
			double v = QInputDialog::getDouble(this, QString::fromUtf8("裁剪比例"),
				QString::fromUtf8(lbl[k]) + QString::fromUtf8("（0~0.45，0=不裁）"),
				c->crop[idx][k], 0.0, 0.45, 3, &ok);
			if (!ok) return;
			c->crop[idx][k] = (float)v;
		}
		c->update();
		c->save();
	}

	/* 按"级"移动：先把已开启模块按 (层级, 索引) 排出顺序，再移动一格/挪到两端，
	   最后把这条序列重新编成连续层号，保证"一级"就真的越过一个模块 */
	void shiftRank(int idx, int mode)
	{
		int order[MAX_MODS], n = 0;
		for (int i = 0; i < MAX_MODS; i++)
			if (canvas->on[i]) order[n++] = i;
		for (int i = 1; i < n; i++) {
			int v = order[i], j = i - 1;
			while (j >= 0 && (canvas->mlayer[order[j]] > canvas->mlayer[v] ||
			       (canvas->mlayer[order[j]] == canvas->mlayer[v] && order[j] > v))) {
				order[j + 1] = order[j];
				j--;
			}
			order[j + 1] = v;
		}
		int from = -1;
		for (int i = 0; i < n; i++)
			if (order[i] == idx) { from = i; break; }
		if (from < 0) return;
		int to = from;
		if (mode == 0) to = from + 1;     /* 向上一级 = 更靠前 */
		else if (mode == 1) to = from - 1;
		else if (mode == 2) to = n - 1;   /* 顶级 = 最后画 */
		else to = 0;
		if (to < 0 || to >= n || to == from) return;
		if (to > from)
			for (int i = from; i < to; i++) order[i] = order[i + 1];
		else
			for (int i = from; i > to; i--) order[i] = order[i - 1];
		order[to] = idx;
		for (int i = 0; i < n; i++) canvas->mlayer[order[i]] = i;
		canvas->update();
		canvas->save();
	}

	void editLayer(int idx)
	{
		bool ok = false;
		int v = QInputDialog::getInt(this,
			QString::fromUtf8("模块层级"),
			QString::fromUtf8("层级（-50..50，越大越靠前；默认按模块顺序）"),
			canvas->mlayer[idx], -50, 50, 1, &ok);
		if (!ok) return;
		canvas->mlayer[idx] = v;
		canvas->update();
		canvas->save();
	}

	void editGeometry(int idx)
	{
		Canvas *c = canvas;
		auto ask = [&](const char *t, float cur, float lo, float hi) {
			bool ok = false;
			double v = QInputDialog::getDouble(this, QString::fromUtf8("位置与尺寸"),
				QString::fromUtf8(t), cur, lo, hi, 4, &ok);
			return ok ? (float)v : cur;
		};
		float x = ask("X（0~1）", c->rcV(idx, 0), 0.0f, 1.0f);
		float y = ask("Y（0~1）", c->rcV(idx, 1), 0.0f, 1.0f);
		float w = ask("宽（0~1）", c->rcV(idx, 2), 0.02f, 1.0f);
		float h = ask("高（0~1）", c->rcV(idx, 3), 0.02f, 1.0f);
		if (x + w > 1.0f) w = 1.0f - x;
		if (y + h > 1.0f) h = 1.0f - y;
		c->setRect(idx, x, y, w, h);
		items[idx]->setCheckState(Qt::Checked);
		applyFromList();
		c->save();
	}

	void toggleVisible(int idx)
	{
		items[idx]->setCheckState(items[idx]->checkState() == Qt::Checked ? Qt::Unchecked
										 : Qt::Checked);
	}

	void editParam(int idx, int q, const char *key)
	{
		const param_def &pd = MODS[idx].params[q];
		obs_data_t *st = obs_source_get_settings(src);
		if (pd.is_bool) {
			bool v = !obs_data_get_bool(st, key);
			obs_data_set_bool(st, key, v);
		} else {
			bool ok = false;
			double v = QInputDialog::getDouble(this, QString::fromUtf8(pd.label),
				QString::fromUtf8(pd.label),
				obs_data_get_double(st, key), pd.min, pd.max, 2, &ok);
			if (ok) obs_data_set_double(st, key, v);
		}
		obs_source_update(src, st);
		obs_data_release(st);
	}

	void reset(int idx)
	{
		obs_data_t *st = obs_source_get_settings(src);
		for (int q = 0; q < MODS[idx].nparams; q++) {
			const param_def &pd = MODS[idx].params[q];
			char key[96];
			snprintf(key, sizeof key, "%s_%s", MODS[idx].id, pd.key);
			if (pd.is_bool) obs_data_set_bool(st, key, pd.def != 0);
			else obs_data_set_double(st, key, pd.def);
		}
		obs_source_update(src, st);
		obs_data_release(st);
	}
};

extern "C" __attribute__((visibility("default"))) void pyviz_open_layout_editor(obs_source_t *src)
{
	if (!src) return;
	LayoutDialog dlg(src);
	dlg.exec();
}
