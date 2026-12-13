import io
p='pyviz-editor.cpp'
s=io.open(p,encoding='utf-8').read()
def rep(a,b):
    global s
    assert a in s, a[:70]
    s=s.replace(a,b,1)

rep('#include <QtGui/QMouseEvent>',
    '#include <QtGui/QMouseEvent>\n#include <QtGui/QContextMenuEvent>\n#include <functional>')

# Canvas: 增加右键菜单回调
rep('''	Canvas(obs_source_t *s, QWidget *parent = nullptr) : QWidget(parent), src(s)
	{
		setMinimumSize(360, 220);
		load();
	}''',
'''	std::function<void(int, QPoint)> onCtx;

	Canvas(obs_source_t *s, QWidget *parent = nullptr) : QWidget(parent), src(s)
	{
		setMinimumSize(360, 220);
		load();
	}''')

rep('''	void mouseReleaseEvent(QMouseEvent *) override
	{
		if (drag >= 0) save();
		drag = -1;
		dragMode = 0;
		unsetCursor();
	}''',
'''	void mouseReleaseEvent(QMouseEvent *) override
	{
		if (drag >= 0) save();
		drag = -1;
		dragMode = 0;
		unsetCursor();
	}

	void contextMenuEvent(QContextMenuEvent *e) override
	{
		int i = hit(e->pos());
		if (i >= 0 && onCtx)
			onCtx(i, e->globalPos());
	}''')

# LayoutDialog: popup 拆分 + 绑定 canvas 右键
rep('''	connect(en, &QCheckBox::clicked, this, [this](bool) { canvas->update(); });
		applyFromList();''',
'''	connect(en, &QCheckBox::clicked, this, [this](bool) { canvas->update(); });
		canvas->onCtx = [this](int i, QPoint gp) { popupAt(i, gp); };
		applyFromList();''')

rep('''	void popup(const QPoint &p)
	{
		auto *it = list->itemAt(p);
		if (!it) return;
		int idx = list->row(it);
		QMenu menu(this);''',
'''	void popup(const QPoint &p)
	{
		auto *it = list->itemAt(p);
		if (!it) return;
		popupAt(list->row(it), list->mapToGlobal(p));
	}

	void popupAt(int idx, QPoint gp)
	{
		if (idx < 0 || idx >= MAX_MODS) return;
		QMenu menu(this);''')

rep('''		obs_data_release(st);
		menu.exec(list->mapToGlobal(p));
	}''',
'''		obs_data_release(st);
		menu.exec(gp);
	}''')

io.open(p,'w',encoding='utf-8').write(s)
print('ctx menu on canvas ok')
