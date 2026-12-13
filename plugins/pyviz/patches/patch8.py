import io
p='pyviz-editor.cpp'
s=io.open(p,encoding='utf-8').read()
def rep(a,b):
    global s
    assert a in s, a[:60]
    s=s.replace(a,b,1)

# Canvas 成员
rep("\tstd::function<void(int, QPoint)> onCtx;",
    "\tstd::function<void(int, QPoint)> onCtx;\n\tint rot[MAX_MODS] = {0, 0, 0, 0, 0, 0, 0, 0};")

# load 读 rot
rep('''			on[i] = obs_data_get_bool(st, k);''',
'''			on[i] = obs_data_get_bool(st, k);
			snprintf(k, sizeof k, "rot_%s", MODS[i].id);
			rot[i] = (int)obs_data_get_int(st, k) & 3;''')

# save 写 rot
rep('''			obs_data_set_bool(st, k, on[i]);''',
'''			obs_data_set_bool(st, k, on[i]);
			snprintf(k, sizeof k, "rot_%s", MODS[i].id);
			obs_data_set_int(st, k, rot[i]);''')

# paint 显示旋转角标
rep('''			pr.drawText(r.adjusted(6, 2, -4, -2), Qt::AlignLeft | Qt::AlignVCenter,
				    QString::fromUtf8(MODS[i].name));''',
'''			pr.drawText(r.adjusted(6, 2, -4, -2), Qt::AlignLeft | Qt::AlignVCenter,
				    QString::fromUtf8(MODS[i].name));
			if (rot[i])
				pr.drawText(r.adjusted(6, 2, -4, -2), Qt::AlignRight | Qt::AlignVCenter,
					    QString("%1°").arg(rot[i] * 90));''')

# 右键菜单：旋转 + 对齐到画布
rep('''		menu.addSeparator();
		QAction *all = menu.addAction(QString::fromUtf8("全部复位为默认"));''',
'''		QMenu *rm = menu.addMenu(QString::fromUtf8("旋转"));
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
		QAction *fill = menu.addAction(QString::fromUtf8("铺满画布"));
		connect(fill, &QAction::triggered, this, [this, idx]() {
			canvas->setRect(idx, 0.0f, 0.0f, 1.0f, 1.0f);
			canvas->save();
		});
		menu.addSeparator();
		QAction *all = menu.addAction(QString::fromUtf8("全部复位为默认"));''')

io.open(p,'w',encoding='utf-8').write(s)
print('editor rot/align ok')
