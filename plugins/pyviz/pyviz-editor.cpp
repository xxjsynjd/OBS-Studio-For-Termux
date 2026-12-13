/* 布局编辑器：模块列表 + 画布拖拽 + 模块右键参数菜单 */
#include <obs-module.h>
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
#include <QtWidgets/QPushButton>
#include <QtCore/QSignalBlocker>
#include <QtWidgets/QApplication>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QMouseEvent>
#include <QtCore/QStringList>

#define MAX_MODS 8

struct param_def {
	const char *key;
	const char *label;
	double def, min, max;
	bool is_bool;
};

struct mod_def {
	const char *id;
	const char *name;
	int nparams;
	param_def params[12];
};

static const float DEF_RECT[MAX_MODS][4] = {
	{0.03f, 0.86f, 0.94f, 0.09f},
	{0.03f, 0.52f, 0.94f, 0.30f},
	{0.03f, 0.22f, 0.94f, 0.26f},
	{0.03f, 0.40f, 0.94f, 0.10f},
	{0.03f, 0.62f, 0.30f, 0.08f},
	{0.34f, 0.62f, 0.30f, 0.08f},
	{0.03f, 0.05f, 0.94f, 0.06f},
	{0.03f, 0.94f, 0.94f, 0.04f},
};

static const mod_def MODS[MAX_MODS] = {
	{"vu", "VU_Meter", 6, {
		{"db_min", "最低电平 (dB)", -54, -90, 0, false},
		{"db_max", "最高电平 (dB)", 6, 0, 24, false},
		{"release", "回落速度", 0.5, 0, 3, false},
		{"release_db", "回落 dB/s", 20, 0, 80, false},
		{"window", "窗口 (ms)", 35, 5, 200, false},
		{"peak_hold", "峰值保持", 1, 0, 1, true},
	}},
	{"spec2d", "Spectrum_2d", 4, {
		{"bands", "频段数", 32, 8, 96, false},
		{"floor", "地板 (dB)", -80, -120, -20, false},
		{"gain", "增益 (dB)", 6, -20, 40, false},
		{"legend", "显示刻度", 0, 0, 1, true},
	}},
	{"spec3d", "Spectrum3DAudacious", 3, {
		{"depth", "纵深", 0.6, 0, 1, false},
		{"grid", "底盘网格", 1, 0, 1, true},
		{"gradient", "渐变档", 0, 0, 4, false},
	}},
	{"osc", "Oscilloscope", 3, {
		{"points", "采样点数", 512, 64, 2048, false},
		{"trail", "余晖拖尾", 0.35, 0, 1, false},
		{"peak_line", "峰谷线", 0, 0, 1, true},
	}},
	{"loud", "LoudMeter", 2, {
		{"target", "目标 LUFS", -14, -30, 0, false},
		{"range", "显示范围", 20, 5, 60, false},
	}},
	{"thrust", "ThrustMeter", 2, {
		{"low_hz", "低频上限 (Hz)", 120, 40, 400, false},
		{"attack", "起振", 0.2, 0, 1, false},
	}},
	{"title", "TitleLineBar", 2, {
		{"show_album", "显示专辑", 1, 0, 1, true},
		{"show_time", "显示时长", 1, 0, 1, true},
	}},
	{"progress", "ProgressBar", 2, {
		{"thick", "条厚", 0.08, 0.01, 0.5, false},
		{"show_dot", "端点圆点", 1, 0, 1, true},
	}},
};

class Canvas : public QWidget {
public:
	obs_source_t *src;
	float rc[MAX_MODS][4];
	bool on[MAX_MODS];
	int drag = -1;
	int dragMode = 0;
	QPoint dragAt;

	Canvas(obs_source_t *s, QWidget *parent = nullptr) : QWidget(parent), src(s)
	{
		setMinimumSize(360, 220);
		load();
	}

	void load()
	{
		obs_data_t *st = obs_source_get_settings(src);
		for (int i = 0; i < MAX_MODS; i++) {
			char k[64];
			snprintf(k, sizeof k, "on_%s", MODS[i].id);
			on[i] = obs_data_get_bool(st, k);
			for (int r = 0; r < 4; r++) {
				char rk[64];
				snprintf(rk, sizeof rk, "rect_%s_%d", MODS[i].id, r);
				rc[i][r] = (float)obs_data_get_double(st, rk);
			if (rc[i][2] <= 0.0f || rc[i][3] <= 0.0f)
				for (int q = 0; q < 4; q++) rc[i][q] = DEF_RECT[i][q];
			}
		}
		obs_data_release(st);
		update();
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
			for (int r = 0; r < 4; r++) {
				char rk[64];
				snprintf(rk, sizeof rk, "rect_%s_%d", MODS[i].id, r);
				obs_data_set_double(st, rk, rc[i][r]);
			}
		}
		obs_source_update(src, st);
		obs_data_release(st);
		update();
	}

	int hit(QPoint p)
	{
		for (int i = MAX_MODS - 1; i >= 0; i--) {
			if (!on[i]) continue;
			QRect r((int)(rc[i][0] * width()), (int)(rc[i][1] * height()),
				(int)(rc[i][2] * width()), (int)(rc[i][3] * height()));
			if (r.contains(p)) return i;
		}
		return -1;
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter pr(this);
		pr.fillRect(rect(), QColor(24, 26, 30));
		pr.setPen(QColor(60, 66, 76));
		for (int y = 0; y < height(); y += 20)
			pr.drawLine(0, y, width(), y);
		for (int x = 0; x < width(); x += 20)
			pr.drawLine(x, 0, x, height());

		for (int i = 0; i < MAX_MODS; i++) {
			if (!on[i]) continue;
			QRect r((int)(rc[i][0] * width()), (int)(rc[i][1] * height()),
				(int)(rc[i][2] * width()), (int)(rc[i][3] * height()));
			QColor c((int)(90 + i * 18), (int)(150 - i * 10), 220, 90);
			pr.fillRect(r, c);
			pr.setPen(QColor(230, 235, 245));
			pr.drawRect(r.adjusted(0, 0, -1, -1));
			pr.drawText(r.adjusted(6, 2, -4, -2), Qt::AlignLeft | Qt::AlignVCenter,
				    QString::fromUtf8(MODS[i].name));
			pr.setPen(QColor(210, 220, 235, 180));
			QPainterPath hp;
			hp.moveTo(r.right() - 10, r.bottom() - 2);
			hp.lineTo(r.right() - 2, r.bottom() - 2);
			hp.lineTo(r.right() - 2, r.bottom() - 10);
			pr.drawPath(hp);
		}
	}

	void mousePressEvent(QMouseEvent *e) override
	{
		drag = hit(e->pos());
		if (drag >= 0) {
			QRect r((int)(rc[drag][0] * width()), (int)(rc[drag][1] * height()),
				(int)(rc[drag][2] * width()), (int)(rc[drag][3] * height()));
			dragMode = (e->pos().x() > r.right() - 18 &&
				    e->pos().y() > r.bottom() - 18) ? 2 : 1;
			setCursor(dragMode == 2 ? Qt::SizeFDiagCursor : Qt::ClosedHandCursor);
		}
		dragAt = e->pos();
		update();
	}

	void mouseMoveEvent(QMouseEvent *e) override
	{
		if (drag < 0) return;
		float dx = (float)(e->pos().x() - dragAt.x()) / width();
		float dy = (float)(e->pos().y() - dragAt.y()) / height();
		if (dragMode == 2) {
			rc[drag][2] += dx;
			rc[drag][3] += dy;
			if (rc[drag][2] < 0.02f) rc[drag][2] = 0.02f;
			if (rc[drag][3] < 0.02f) rc[drag][3] = 0.02f;
			if (rc[drag][0] + rc[drag][2] > 1.0f) rc[drag][2] = 1.0f - rc[drag][0];
			if (rc[drag][1] + rc[drag][3] > 1.0f) rc[drag][3] = 1.0f - rc[drag][1];
		} else {
			rc[drag][0] += dx;
			rc[drag][1] += dy;
			if (rc[drag][0] < 0) rc[drag][0] = 0;
			if (rc[drag][1] < 0) rc[drag][1] = 0;
			if (rc[drag][0] + rc[drag][2] > 1.0f) rc[drag][0] = 1.0f - rc[drag][2];
			if (rc[drag][1] + rc[drag][3] > 1.0f) rc[drag][1] = 1.0f - rc[drag][3];
		}
		dragAt = e->pos();
		update();
	}

	void mouseReleaseEvent(QMouseEvent *) override
	{
		if (drag >= 0) save();
		drag = -1;
		dragMode = 0;
		unsetCursor();
	}
};

class LayoutDialog : public QDialog {
public:
	obs_source_t *src;
	Canvas *canvas;
	QListWidget *list;
	QCheckBox *en;
	QListWidgetItem *items[MAX_MODS];

	LayoutDialog(obs_source_t *s) : src(s)
	{
		setWindowTitle(QString::fromUtf8("编辑界面布局"));
		resize(760, 460);
		if (qApp) setStyleSheet(qApp->styleSheet());

		auto *root = new QHBoxLayout(this);

		auto *left = new QVBoxLayout();
		list = new QListWidget(this);
		list->setContextMenuPolicy(Qt::CustomContextMenu);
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
		left->addWidget(new QLabel(QString::fromUtf8("模块（右键改参数）"), this));
		left->addWidget(list);
		en = new QCheckBox(QString::fromUtf8("显示选中模块"), this);
		left->addWidget(en);
		root->addLayout(left, 1);

		canvas = new Canvas(s, this);
		root->addWidget(canvas, 2);

		connect(list, &QListWidget::customContextMenuRequested, this,
			[this](const QPoint &p) { popup(p); });
		connect(list, &QListWidget::itemChanged, this, [this](QListWidgetItem *) {
			applyFromList();
			canvas->save();
		});
		connect(en, &QCheckBox::clicked, this, [this](bool) { canvas->update(); });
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
		int idx = list->row(it);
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
		QAction *geo = menu.addAction(QString::fromUtf8("位置与尺寸…"));
		connect(geo, &QAction::triggered, this, [this, idx]() { editGeometry(idx); });
		QAction *vis = menu.addAction(QString::fromUtf8("显示 / 隐藏该模块"));
		connect(vis, &QAction::triggered, this, [this, idx]() { toggleVisible(idx); });
		menu.addSeparator();
		QAction *all = menu.addAction(QString::fromUtf8("全部复位为默认"));
		connect(all, &QAction::triggered, this, [this, idx]() { reset(idx); });
		obs_data_release(st);
		menu.exec(list->mapToGlobal(p));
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
