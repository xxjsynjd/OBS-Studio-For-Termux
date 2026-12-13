import io
p='pyviz-editor.cpp'
s=io.open(p,encoding='utf-8').read()
def rep(a,b):
    global s
    assert a in s, a[:60]
    s=s.replace(a,b,1)

# 1 Canvas 增加 resize 模式与句柄
rep("\tint drag = -1;\n", "\tint drag = -1;\n\tint dragMode = 0; /* 1=移动 2=缩放 */\n")

rep('''	void mousePressEvent(QMouseEvent *e) override
	{
		drag = hit(e->pos());
		if (drag >= 0) {
			QRect r((int)(rc[drag][0] * width()), (int)(rc[drag][1] * height()),
				(int)(rc[drag][2] * width()), (int)(rc[drag][3] * height()));
			dragMode = (e->pos().x() > r.right() - 18 && e->pos().y() > r.bottom() - 18) ? 2 : 1;
			setCursor(dragMode == 2 ? Qt::SizeFDiagCursor : Qt::ClosedHandCursor);
		}
		dragAt = e->pos();
		update();
	}''',
'''	void mousePressEvent(QMouseEvent *e) override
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
	}''')

rep('''		float dx = (float)(e->pos().x() - dragAt.x()) / width();
		float dy = (float)(e->pos().y() - dragAt.y()) / height();
		rc[drag][0] += dx;
		rc[drag][1] += dy;
		if (rc[drag][0] < 0) rc[drag][0] = 0;
		if (rc[drag][1] < 0) rc[drag][1] = 0;
		dragAt = e->pos();
		update();''',
'''		float dx = (float)(e->pos().x() - dragAt.x()) / width();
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
		update();''' )

rep('''	void mouseReleaseEvent(QMouseEvent *) override
	{
		if (drag >= 0) save();
		drag = -1;
	}''',
'''	void mouseReleaseEvent(QMouseEvent *) override
	{
		if (drag >= 0) save();
		drag = -1;
		dragMode = 0;
		unsetCursor();
	}''')

# 2 右下角手柄绘制
rep('''			pr.drawText(r.adjusted(6, 2, -4, -2), Qt::AlignLeft | Qt::AlignVCenter,
				    QString::fromUtf8(MODS[i].name));''',
'''			pr.drawText(r.adjusted(6, 2, -4, -2), Qt::AlignLeft | Qt::AlignVCenter,
				    QString::fromUtf8(MODS[i].name));
			/* 右下角缩放手柄 */
			pr.setPen(QColor(210, 220, 235, 180));
			QPainterPath hp;
			hp.moveTo(r.right() - 10, r.bottom() - 2);
			hp.lineTo(r.right() - 2, r.bottom() - 2);
			hp.lineTo(r.right() - 2, r.bottom() - 10);
			pr.drawPath(hp);''')

# 3 主题跟随 OBS
rep("\t\tresize(760, 460);\n", "\t\tresize(760, 460);\n\t\tif (qApp) setStyleSheet(qApp->styleSheet());\n")

# 4 右键菜单加 位置/尺寸 编辑
rep('''		menu.addSeparator();
		QAction *all = menu.addAction(QString::fromUtf8("全部复位为默认"));''',
'''		QAction *geo = menu.addAction(QString::fromUtf8("位置与尺寸…"));
		connect(geo, &QAction::triggered, this, [this, idx]() { editGeometry(idx); });
		QAction *vis = menu.addAction(QString::fromUtf8("显示 / 隐藏该模块"));
		connect(vis, &QAction::triggered, this, [this, idx]() { toggleVisible(idx); });
		menu.addSeparator();
		QAction *all = menu.addAction(QString::fromUtf8("全部复位为默认"));''')

# 5 新增 editGeometry / toggleVisible
rep("\tvoid editParam(int idx, int q, const char *key)",
'''	void editGeometry(int idx)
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
		Qt::CheckState st = items[idx]->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked;
		items[idx]->setCheckState(st);
	}

	void editParam(int idx, int q, const char *key)''')

rep('''	void save()
	{''','''	float rcV(int i, int k) const { return rc[i][k]; }
	void setRect(int i, float x, float y, float w, float h)
	{
		rc[i][0] = x; rc[i][1] = y; rc[i][2] = w; rc[i][3] = h;
		update();
	}

	void save()
	{''')

io.open(p,'w',encoding='utf-8').write(s)
print('editor done')
