import io
p='pyviz-editor.cpp'
s=io.open(p,encoding='utf-8').read()
def rep(a,b):
    global s
    assert a in s, a[:60]
    s=s.replace(a,b,1)

rep("\tint rot[MAX_MODS] = {0, 0, 0, 0, 0, 0, 0, 0};",
    "\tint rot[MAX_MODS] = {0, 0, 0, 0, 0, 0, 0, 0};\n\tfloat crop[MAX_MODS][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0},\n\t\t\t\t  {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}};")

rep('''			rot[i] = (int)obs_data_get_int(st, k) & 3;''',
'''			rot[i] = (int)obs_data_get_int(st, k) & 3;
			for (int c = 0; c < 4; c++) {
				snprintf(k, sizeof k, "crop_%s_%d", MODS[i].id, c);
				crop[i][c] = (float)obs_data_get_double(st, k);
			}''')

rep('''			obs_data_set_int(st, k, rot[i]);''',
'''			obs_data_set_int(st, k, rot[i]);
			for (int c = 0; c < 4; c++) {
				snprintf(k, sizeof k, "crop_%s_%d", MODS[i].id, c);
				obs_data_set_double(st, k, crop[i][c]);
			}''')

rep('''		QAction *fill = menu.addAction(QString::fromUtf8("铺满画布"));''',
'''		QAction *cr = menu.addAction(QString::fromUtf8("裁剪（左/上/右/下）…"));
		connect(cr, &QAction::triggered, this, [this, idx]() { editCrop(idx); });
		QAction *fill = menu.addAction(QString::fromUtf8("铺满画布"));''')

rep('''	void editGeometry(int idx)''',
'''	void editCrop(int idx)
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

	void editGeometry(int idx)''')

# 画布上标裁剪
rep('''			if (rot[i])
				pr.drawText(r.adjusted(6, 2, -4, -2), Qt::AlignRight | Qt::AlignVCenter,
					    QString("%1°").arg(rot[i] * 90));''',
'''			if (rot[i])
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
			}''')

io.open(p,'w',encoding='utf-8').write(s)
print('patch10 ok')
