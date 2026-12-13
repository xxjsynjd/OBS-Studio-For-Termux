import io
p='pyviz-editor.cpp'
s=io.open(p,encoding='utf-8').read()

if 'QPoint dragStart;' not in s:
    s=s.replace('\tint drag = -1;\n\tint dragMode = 0;\n',
                '\tint drag = -1;\n\tint dragMode = 0;\n\tQPoint dragStart;\n\tfloat rc0[4] = {0, 0, 0, 0};\n',1)

a=s.index('\tvoid mousePressEvent(QMouseEvent *e) override')
b=s.index('\tvoid mouseReleaseEvent(QMouseEvent *) override')
assert a<b

new = '''	/* 像普通窗口一样：拖块内=移动，拖四个角/四条边=缩放 */
	int edgeMode(QPoint p, int i)
	{
		QRect r((int)(rc[i][0] * width()), (int)(rc[i][1] * height()),
			(int)(rc[i][2] * width()), (int)(rc[i][3] * height()));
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
		float dx = (float)(e->pos().x() - dragStart.x()) / width();
		float dy = (float)(e->pos().y() - dragStart.y()) / height();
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
		rc[drag][0] = x; rc[drag][1] = y; rc[drag][2] = w; rc[drag][3] = h;
		update();
	}

'''
s = s[:a] + new + s[b:]

s = s.replace('\t\tsetMinimumSize(360, 220);\n\t\tload();',
              '\t\tsetMinimumSize(360, 220);\n\t\tsetMouseTracking(true);\n\t\tload();',1)

io.open(p,'w',encoding='utf-8').write(s)
print('window-style resize ok')
