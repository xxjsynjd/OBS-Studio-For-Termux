import io
p='pyviz.c'
s=io.open(p,encoding='utf-8').read()

old = '''	pthread_mutex_unlock(&d->lock);
}

static void on_audio(void *param, obs_source_t *src, const struct audio_data *audio, bool muted)'''
assert old in s

new = r'''	/* --- 噪声门：open/close 滞回 + hold --- */
	{
		float open_db = (float)par(d, "noisegate", "open_db");
		float close_db = (float)par(d, "noisegate", "close_db");
		if (close_db > open_db) close_db = open_db - 1.0f;
		int hold_fr = (int)((float)par(d, "noisegate", "hold_ms") / 1000.0f * 60.0f);
		if (!d->gate_open) {
			if (d->rms_db > open_db) {
				d->gate_open = true;
				d->gate_cnt = 0;
			}
		} else if (d->rms_db < close_db) {
			if (++d->gate_cnt > hold_fr) d->gate_open = false;
		} else {
			d->gate_cnt = 0;
		}
	}

	/* --- 相位相关度：相邻样本归一化相关（-1..1） --- */
	{
		float xy = 0.0f, xx = 0.0f, yy = 0.0f;
		for (int i = 1; i < FFT_N; i++) {
			xy += d->pcm[i] * d->pcm[i - 1];
			xx += d->pcm[i] * d->pcm[i];
			yy += d->pcm[i - 1] * d->pcm[i - 1];
		}
		float den = sqrtf(xx * yy);
		float c = den > 1e-12f ? xy / den : 0.0f;
		float decay = (float)par(d, "phase", "decay");
		if (decay < 0.0f) decay = 0.0f;
		if (decay > 0.95f) decay = 0.95f;
		d->phase_corr = d->phase_corr * decay + c * (1.0f - decay);
	}

	/* --- 音高：4× 降采样自相关，取归一化相关最大滞后 --- */
	{
		int nd = FFT_N / 4;
		float ds[FFT_N / 4];
		for (int i = 0; i < nd; i++) ds[i] = d->pcm[i * 4];
		int srq = (int)(sr * 0.25f);
		int fmin = (int)par(d, "pitch", "fmin");
		int fmax = (int)par(d, "pitch", "fmax");
		if (fmin < 40) fmin = 40;
		if (fmax > srq / 2) fmax = srq / 2;
		int lmin = srq / (fmax > 1 ? fmax : 1);
		int lmax = srq / (fmin > 1 ? fmin : 1);
		if (lmin < 2) lmin = 2;
		if (lmax > nd / 2) lmax = nd / 2;
		float e0 = 0.0f;
		for (int i = 0; i < nd; i++) e0 += ds[i] * ds[i];
		float best = 0.0f;
		int bl = 0;
		for (int lag = lmin; lag <= lmax; lag++) {
			float xy = 0.0f, e1 = 0.0f;
			int n = nd - lag;
			for (int i = 0; i < n; i++) {
				xy += ds[i] * ds[i + lag];
				e1 += ds[i + lag] * ds[i + lag];
			}
			float den = sqrtf(e0 * e1);
			float r = den > 1e-12f ? xy / den : 0.0f;
			if (r > best) {
				best = r;
				bl = lag;
			}
		}
		float thr = (float)par(d, "pitch", "threshold");
		if (thr < 0.01f) thr = 0.01f;
		if (bl > 0 && best > thr && d->rms_db > (float)par(d, "pitch", "energy_gate")) {
			d->pitch_hz = (float)srq / (float)bl;
			d->pitch_conf = best;
		} else {
			d->pitch_conf *= 0.85f;
			if (d->pitch_conf < 0.02f) d->pitch_conf = 0.0f;
		}
	}

	/* --- 振动表：低于 lowpass 的能量 --- */
	{
		float lpf = (float)par(d, "vibration", "lowpass");
		if (lpf <= 0.0f) lpf = 120.0f;
		float e = 0.0f, cnt2 = 0.0f;
		for (int b = 0; b < nb; b++) {
			float f1 = 20.0f * powf(top / 20.0f, (float)(b + 1) / (float)nb);
			if (f1 <= lpf) {
				e += d->bands[b];
				cnt2 += 1.0f;
			}
		}
		if (cnt2 > 0.0f) e /= cnt2;
		float rel = (float)par(d, "vibration", "release");
		float k = 0.18f - 0.04f * rel;
		if (k < 0.03f) k = 0.03f;
		if (k > 0.3f) k = 0.3f;
		d->vib_r += (e - d->vib_r) * k;
	}

	pthread_mutex_unlock(&d->lock);
}

static void on_audio(void *param, obs_source_t *src, const struct audio_data *audio, bool muted)'''

s = s.replace(old, new, 1)
io.open(p,'w',encoding='utf-8').write(s)
print('patch13 ok')
