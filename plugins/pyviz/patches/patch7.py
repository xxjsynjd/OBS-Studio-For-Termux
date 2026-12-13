import io
p='pyviz.c'
s=io.open(p,encoding='utf-8').read()
def rep(a,b,cnt=1):
    global s
    assert a in s, a[:60]
    s=s.replace(a,b,cnt)

# 1) 频带数组上限扩到 96（脚本 bands 参数最大 96）
rep('#define BANDS 32','#define BANDS 96')

# 2) 结构：新增 nb / sr / 参数表
rep('''	float bands[BANDS];
	float wave[256];''','''	float bands[BANDS];
	int nb;                     /* 实际分带数（spec2d.bands） */
	uint32_t sr;                /* 实际采样率（来自音频回调） */
	double mp[MAX_MODS][12];    /* 各模块脚本参数值 */
	float wave[256];''')

# 3) analyze：用真实采样率、真实分带数与 floor/gain 参数
rep('''	/* 对数分带 20Hz - 16kHz（假设 48k 采样） */
	float sr = 48000.0f;
	int nb = BANDS;''','''	/* 对数分带 20Hz - 上界（按真实采样率，避免 44.1k 素材整体偏移） */
	float sr = d->sr ? (float)d->sr : 48000.0f;
	float top = sr * 0.45f;
	if (top > 16000.0f) top = 16000.0f;
	if (top < 1000.0f) top = 1000.0f;
	int nb = d->nb > 0 ? d->nb : 32;
	if (nb > BANDS) nb = BANDS;
	float p_floor = (float)d->mp[1][1];   /* spec2d.floor，dB */
	float p_gain = (float)d->mp[1][2];    /* spec2d.gain，dB */''')

rep('''		float f0 = 20.0f * powf(16000.0f / 20.0f, (float)b / nb);
		float f1 = 20.0f * powf(16000.0f / 20.0f, (float)(b + 1) / nb);''','''		float f0 = 20.0f * powf(top / 20.0f, (float)b / nb);
		float f1 = 20.0f * powf(top / 20.0f, (float)(b + 1) / nb);''')

rep('''		float db = 20.0f * log10f(mx + 1e-9f);
		float v = (db + 80.0f) / 60.0f;   /* -80..-20 dB → 0..1 */''','''		float db = 20.0f * log10f(mx + 1e-9f) + p_gain;
		float v = (db - p_floor) / (p_floor < -1.0f ? -p_floor : 60.0f);''')

# 4) 音频回调：记录真实采样率
rep('''	pthread_mutex_lock(&d->lock);
	int frames = (int)audio->frames;''','''	pthread_mutex_lock(&d->lock);
	d->sr = audio->samples_per_sec;
	int frames = (int)audio->frames;''')

# 5) render：VU 电平改用 db_min/db_max 参数
rep('''	pthread_mutex_lock(&d->lock);
	float lvl = (d->rms_db + 54.0f) / 60.0f;
	if (lvl < 0) lvl = 0;
	if (lvl > 1) lvl = 1;
	float smooth = lvl > d->smooth ? lvl : d->smooth * 0.88f + lvl * 0.12f;
	d->smooth = smooth;
	float pk = (d->peak_db + 54.0f) / 60.0f;
	float bands[BANDS];
	memcpy(bands, d->bands, sizeof(bands));
	(void)bands;
	pthread_mutex_unlock(&d->lock);''','''	pthread_mutex_lock(&d->lock);
	float dbmin = (float)d->mp[0][0];            /* vu.db_min，默认 -54 */
	float span = (float)(d->mp[0][1] - d->mp[0][0]); /* vu.db_max - db_min */
	if (span < 1.0f) span = 60.0f;
	float lvl = (d->rms_db - dbmin) / span;
	if (lvl < 0) lvl = 0;
	if (lvl > 1) lvl = 1;
	float smooth = lvl > d->smooth ? lvl : d->smooth * 0.88f + lvl * 0.12f;
	d->smooth = smooth;
	float pk = (d->peak_db - dbmin) / span;
	if (pk < 0) pk = 0;
	if (pk > 1) pk = 1;
	pthread_mutex_unlock(&d->lock);''')

# 6) 频谱绘制用实际分带数
rep('''static void render_spectrum(struct pyviz_data *d, float x, float y, float w, float h)
{
	int nb = BANDS;''','''static void render_spectrum(struct pyviz_data *d, float x, float y, float w, float h)
{
	int nb = d->nb > 0 ? d->nb : 32;
	if (nb > BANDS) nb = BANDS;''')

# 7) 默认值：各模块脚本参数
rep('''	for (int i = 0; i < MAX_MODS; i++) {
		char k[64];
		snprintf(k, sizeof k, "on_%s", MODS[i].id);''','''	for (int i = 0; i < MAX_MODS; i++) {
	for (int q = 0; q < MODS[i].nparams /**/ && q < 12; q++) {
		char pk[96];
		snprintf(pk, sizeof pk, "%s_%s", MODS[i].id, MODS[i].params[q].key);
		if (MODS[i].params[q].is_bool)
			obs_data_set_default_bool(s, pk, MODS[i].params[q].def != 0);
		else
			obs_data_set_default_double(s, pk, MODS[i].params[q].def);
	}
	}
	for (int i = 0; i < MAX_MODS; i++) {
		char k[64];
		snprintf(k, sizeof k, "on_%s", MODS[i].id);''')

# 8) load_settings：读脚本参数 + 分带数
rep('''	for (int i = 0; i < MAX_MODS; i++) {
		char k[64];
		snprintf(k, sizeof k, "on_%s", MODS[i].id);
		d->mod_on[i] = obs_data_get_bool(s, k);''','''	for (int i = 0; i < MAX_MODS; i++) {
		for (int q = 0; q < MODS[i].nparams && q < 12; q++) {
			char pk[96];
			snprintf(pk, sizeof pk, "%s_%s", MODS[i].id, MODS[i].params[q].key);
			d->mp[i][q] = MODS[i].params[q].is_bool
				? (obs_data_get_bool(s, pk) ? 1.0 : 0.0)
				: obs_data_get_double(s, pk);
		}
	}
	int nbv = (int)d->mp[1][0];   /* spec2d.bands */
	if (nbv < 8) nbv = 8;
	if (nbv > BANDS) nbv = BANDS;
	d->nb = nbv;

	for (int i = 0; i < MAX_MODS; i++) {
		char k[64];
		snprintf(k, sizeof k, "on_%s", MODS[i].id);
		d->mod_on[i] = obs_data_get_bool(s, k);''')

io.open(p,'w',encoding='utf-8').write(s)
print('patch7 ok')
