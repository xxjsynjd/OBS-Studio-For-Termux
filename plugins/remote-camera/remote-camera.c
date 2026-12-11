/*
 * remote-camera —— 网络摄像头接收源
 *
 * 手机（或其他设备）当服务端推 JPEG 帧，本机 OBS 当客户端拉流、解码、送帧。
 * 支持两种取流方式：
 *
 *   1) MJPEG over HTTP：http://<ip>:<port>/video
 *      —— 兼容 IP Webcam（Android）、motion、mjpg-streamer 等一切吐
 *      multipart/x-mixed-replace 的服务端，也兼容直接吐单张 JPEG 的接口。
 *
 *   2) 裸 TCP 长度前缀：tcp://<ip>:<port>
 *      —— 每帧格式 [4 字节大端长度][JPEG 数据]，适合自写服务端。
 *
 * 解码后统一按 BGRA 送进 OBS（Termux 这套 EGL 上 I420 三平面纹理建不出来）。
 */

#include <obs-module.h>
#include <util/platform.h>
#include <util/threading.h>
#include <util/bmem.h>
#include <graphics/graphics.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <sys/select.h>
#include <setjmp.h>
#include <jpeglib.h>

#define RC_ID "remote_camera_source"
#define RC_MAX_BUF (8 * 1024 * 1024)

struct rc_data {
	obs_source_t *source;
	pthread_t thread;
	bool thread_valid;
	volatile bool running;
	pthread_mutex_t lock;

	char url[512];
	int scale_denom;
	int timeout_s;

	uint32_t width;
	uint32_t height;

	uint64_t frames;
	uint64_t bytes;
	uint64_t frames_bad;
};

/* ---------------- JPEG 解码 ---------------- */

struct rc_jpeg_err {
	struct jpeg_error_mgr pub;
	jmp_buf jump;
};

static void rc_jpeg_error_exit(j_common_ptr cinfo)
{
	struct rc_jpeg_err *err = (struct rc_jpeg_err *)cinfo->err;
	longjmp(err->jump, 1);
}

/* 把一张 JPEG 解码并作为异步视频帧送进 OBS */
static bool rc_push_jpeg(struct rc_data *ctx, const uint8_t *jpg, size_t len,
			 int scale_denom)
{
	struct jpeg_decompress_struct cinfo;
	struct rc_jpeg_err jerr;
	uint8_t *volatile rgb = NULL;
	bool ok = false;
	int w = 0, h = 0;

	memset(&cinfo, 0, sizeof(cinfo));
	memset(&jerr, 0, sizeof(jerr));

	cinfo.err = jpeg_std_error(&jerr.pub);
	jerr.pub.error_exit = rc_jpeg_error_exit;

	if (setjmp(jerr.jump)) {
		jpeg_destroy_decompress(&cinfo);
		free((void *)rgb);
		ctx->frames_bad++;
		return false;
	}

	jpeg_create_decompress(&cinfo);
	jpeg_mem_src(&cinfo, jpg, (unsigned long)len);
	jpeg_read_header(&cinfo, TRUE);
	cinfo.out_color_space = JCS_RGB;

	if (scale_denom == 2 || scale_denom == 4 || scale_denom == 8) {
		cinfo.scale_num = 1;
		cinfo.scale_denom = scale_denom;
	}

	jpeg_start_decompress(&cinfo);
	w = (int)cinfo.output_width;
	h = (int)cinfo.output_height;

	if (w <= 0 || h <= 0 || w > 8192 || h > 8192) {
		jpeg_abort_decompress(&cinfo);
		jpeg_destroy_decompress(&cinfo);
		ctx->frames_bad++;
		return false;
	}

	rgb = (uint8_t *)malloc((size_t)w * h * 3);
	if (!rgb) {
		jpeg_abort_decompress(&cinfo);
		jpeg_destroy_decompress(&cinfo);
		return false;
	}

	while (cinfo.output_scanline < cinfo.output_height) {
		uint8_t *row = rgb + (size_t)cinfo.output_scanline * w * 3;
		jpeg_read_scanlines(&cinfo, &row, 1);
	}

	jpeg_finish_decompress(&cinfo);
	jpeg_destroy_decompress(&cinfo);

	pthread_mutex_lock(&ctx->lock);
	ctx->width = (uint32_t)w;
	ctx->height = (uint32_t)h;
	pthread_mutex_unlock(&ctx->lock);

	struct obs_source_frame frame;
	memset(&frame, 0, sizeof(frame));
	obs_source_frame_init(&frame, VIDEO_FORMAT_BGRA, (uint32_t)w, (uint32_t)h);

	if (frame.data[0]) {
		for (int j = 0; j < h; j++) {
			const uint8_t *sp = rgb + (size_t)j * w * 3;
			uint8_t *dp = frame.data[0] + (size_t)j * frame.linesize[0];
			for (int i = 0; i < w; i++) {
				dp[i * 4 + 0] = sp[i * 3 + 2];
				dp[i * 4 + 1] = sp[i * 3 + 1];
				dp[i * 4 + 2] = sp[i * 3 + 0];
				dp[i * 4 + 3] = 255;
			}
		}

		frame.timestamp = os_gettime_ns();
		obs_source_output_video(ctx->source, &frame);
		ctx->frames++;
		if ((ctx->frames % 100) == 1)
			blog(LOG_INFO,
			     "[remote-camera] 已收 %llu 帧，尺寸 %dx%d，累计 %.1f MB",
			     (unsigned long long)ctx->frames, w, h,
			     (double)ctx->bytes / (1024.0 * 1024.0));
		ok = true;
	}

	obs_source_frame_free(&frame);
	free((void *)rgb);
	return ok;
}

/* ---------------- 网络 ---------------- */

/* 解析 url，返回 0=http(tcp) 1=tcp；host/port/path 均被填充 */
static int rc_parse_url(const char *url, bool *is_http, char *host, size_t hostlen,
			int *port, char *path, size_t pathlen)
{
	const char *p = url;
	*is_http = true;
	snprintf(path, pathlen, "/");

	if (strncmp(p, "http://", 7) == 0) {
		p += 7;
		*is_http = true;
	} else if (strncmp(p, "https://", 8) == 0) {
		/* 不做 TLS，避免再拖一个 mbedtls 依赖 */
		blog(LOG_ERROR, "[remote-camera] 不支持 https，请用 http 或 tcp");
		return -1;
	} else if (strncmp(p, "tcp://", 6) == 0) {
		p += 6;
		*is_http = false;
	} else {
		*is_http = true;
	}

	/* host[:port][/path] */
	const char *slash = strchr(p, '/');
	size_t hostpart_len = slash ? (size_t)(slash - p) : strlen(p);
	char hostpart[300];
	if (hostpart_len >= sizeof(hostpart))
		return -1;
	memcpy(hostpart, p, hostpart_len);
	hostpart[hostpart_len] = '\0';

	char *colon = strrchr(hostpart, ':');
	*port = *is_http ? 8080 : 9000;
	if (colon) {
		*colon = '\0';
		*port = atoi(colon + 1);
		if (*port <= 0 || *port > 65535)
			return -1;
	}

	snprintf(host, hostlen, "%s", hostpart);
	if (slash)
		snprintf(path, pathlen, "%s", slash);

	return (host[0] == '\0') ? -1 : 0;
}

/* 带超时的连接 */
static int rc_connect(const char *host, int port, int timeout_s)
{
	struct addrinfo hints, *res = NULL, *rp;
	char portstr[16];
	int fd = -1;

	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	snprintf(portstr, sizeof(portstr), "%d", port);

	if (getaddrinfo(host, portstr, &hints, &res) != 0)
		return -1;

	for (rp = res; rp; rp = rp->ai_next) {
		fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
		if (fd < 0)
			continue;

		int flags = fcntl(fd, F_GETFL, 0);
		fcntl(fd, F_SETFL, flags | O_NONBLOCK);

		int rc = connect(fd, rp->ai_addr, rp->ai_addrlen);
		if (rc < 0 && errno == EINPROGRESS) {
			fd_set wfds;
			struct timeval tv = {timeout_s, 0};
			FD_ZERO(&wfds);
			FD_SET(fd, &wfds);
			rc = select(fd + 1, NULL, &wfds, NULL, &tv);
			if (rc > 0) {
				int soerr = 0;
				socklen_t l = sizeof(soerr);
				getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &l);
				rc = soerr == 0 ? 0 : -1;
			} else {
				rc = -1;
			}
		}

		if (rc == 0) {
			fcntl(fd, F_SETFL, flags);
			int one = 1;
			setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
			struct timeval rtv = {timeout_s, 0};
			setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
			break;
		}

		close(fd);
		fd = -1;
	}

	freeaddrinfo(res);
	return fd;
}


/* ---------------- 服务端配置下发（camstream /api/config） ---------------- */

struct rc_cfg_req {
	char host[128];
	int port;
	char path[512];
};

/* 后台线程发一次 GET，不阻塞属性面板 */
static void *rc_cfg_thread(void *param)
{
	struct rc_cfg_req *r = (struct rc_cfg_req *)param;
	int fd = rc_connect(r->host, r->port, 3);
	if (fd < 0) {
		blog(LOG_WARNING, "[remote-camera] 配置下发失败：连不上 %s:%d",
		     r->host, r->port);
		bfree(r);
		return NULL;
	}

	char req[768];
	int n = snprintf(req, sizeof(req),
			 "GET %s HTTP/1.0\r\nHost: %s:%d\r\n"
			 "Connection: close\r\n\r\n",
			 r->path, r->host, r->port);
	if (n > 0 && write(fd, req, (size_t)n) == n) {
		char resp[1024];
		ssize_t got = recv(fd, resp, sizeof(resp) - 1, 0);
		if (got > 0) {
			resp[got] = '\0';
			char *body = strstr(resp, "\r\n\r\n");
			body = body ? body + 4 : resp;
			blog(LOG_INFO, "[remote-camera] 已下发 %s → %s",
			     r->path, body);
		} else {
			blog(LOG_WARNING, "[remote-camera] 下发 %s 无响应", r->path);
		}
	}
	close(fd);
	bfree(r);
	return NULL;
}

static void rc_post_config(obs_data_t *settings, const char *key, const char *val)
{
	char url[512];
	char host[128], path[512];
	int port = 0;
	bool is_http = true;

	const char *u = obs_data_get_string(settings, "url");
	snprintf(url, sizeof(url), "%s", u ? u : "");
	host[0] = '\0';
	if (rc_parse_url(url, &is_http, host, sizeof(host), &port, path,
			 sizeof(path)) != 0 || !is_http) {
		blog(LOG_WARNING, "[remote-camera] 服务端地址无效，无法下发 %s", key);
		return;
	}

	struct rc_cfg_req *r = (struct rc_cfg_req *)bzalloc(sizeof(*r));
	snprintf(r->host, sizeof(r->host), "%s", host);
	r->port = port;
	snprintf(r->path, sizeof(r->path), "/api/config?%s=%s", key, val);

	pthread_t th;
	if (pthread_create(&th, NULL, rc_cfg_thread, r) == 0)
		pthread_detach(th);
	else
		bfree(r);
}

/* 通用回调：选中具体值就下发，然后复位成「保持不变」 */
static bool rc_on_cfg_modified(obs_properties_t *props, obs_property_t *p,
			       obs_data_t *settings)
{
	UNUSED_PARAMETER(props);

	const char *name = obs_property_name(p);
	const char *val = obs_data_get_string(settings, name);
	if (!val || val[0] == '\0')
		return false;

	const char *key = NULL;
	if (strcmp(name, "cfg_cam") == 0)
		key = "cam";
	else if (strcmp(name, "cfg_preset") == 0)
		key = "preset";
	else if (strcmp(name, "cfg_quality") == 0)
		key = "quality";
	else if (strcmp(name, "cfg_mode") == 0)
		key = "mode";
	else if (strcmp(name, "cfg_fps") == 0)
		key = "fps";
	else if (strcmp(name, "cfg_rot") == 0)
		key = "rot";

	if (key)
		rc_post_config(settings, key, val);

	obs_data_set_string(settings, name, "");
	return false;
}

static obs_property_t *rc_add_cfg_list(obs_properties_t *props, const char *name,
				       const char *label)
{
	obs_property_t *p = obs_properties_add_list(
		props, name, label, OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p, "保持不变", "");
	obs_property_set_modified_callback(p, rc_on_cfg_modified);
	return p;
}

/* 从缓冲区里剥出一张完整 JPEG 并解码，循环处理黏包 */
static void rc_drain_jpegs(struct rc_data *ctx, uint8_t *buf, size_t *len,
			   int scale_denom)
{
	size_t start = 0;
	(void)start;

	while (*len >= 4) {
		/* 找 SOI */
		size_t soi = start;
		while (soi + 1 < *len &&
		       !(buf[soi] == 0xFF && buf[soi + 1] == 0xD8))
			soi++;
		if (soi + 1 >= *len) {
			/* 没有 SOI，丢掉垃圾只留最后一个字节 */
			*len = 0;
			return;
		}

		/* 找 EOI */
		size_t eoi = soi + 2;
		while (eoi + 1 < *len && !(buf[eoi] == 0xFF && buf[eoi + 1] == 0xD9))
			eoi++;
		if (eoi + 1 >= *len) {
			/* 半张图，等更多数据；把 SOI 之前的部分丢掉 */
			if (soi > 0) {
				memmove(buf, buf + soi, *len - soi);
				*len -= soi;
			}
			return;
		}

		size_t jlen = eoi + 2 - soi;
		ctx->bytes += jlen;
		rc_push_jpeg(ctx, buf + soi, jlen, scale_denom);

		memmove(buf, buf + eoi + 2, *len - (eoi + 2));
		*len -= (eoi + 2);
		start = 0;
	}
}

/* MJPEG / HTTP 模式 */
static void rc_run_http(struct rc_data *ctx, const char *host, int port,
			const char *path)
{
	int fd = rc_connect(host, port, ctx->timeout_s);
	if (fd < 0) {
		blog(LOG_WARNING, "[remote-camera] 连不上 %s:%d", host, port);
		return;
	}

	char req[1024];
	int n = snprintf(req, sizeof(req),
			 "GET %s HTTP/1.0\r\n"
			 "Host: %s:%d\r\n"
			 "User-Agent: obs-remote-camera/1.0\r\n"
			 "Accept: */*\r\n"
			 "Connection: close\r\n\r\n",
			 path, host, port);
	if (send(fd, req, (size_t)n, MSG_NOSIGNAL) != n) {
		blog(LOG_WARNING, "[remote-camera] 发送 HTTP 请求失败");
		close(fd);
		return;
	}

	blog(LOG_INFO, "[remote-camera] 已连接 http://%s:%d%s", host, port, path);

	size_t cap = 1 << 20, len = 0;
	uint8_t *buf = (uint8_t *)malloc(cap);
	if (!buf) {
		close(fd);
		return;
	}

	while (ctx->running) {
		if (len + 65536 > cap) {
			if (cap >= RC_MAX_BUF) {
				blog(LOG_WARNING, "[remote-camera] 缓冲超限，丢数据重来");
				len = 0;
			} else {
				size_t ncap = cap * 2;
				uint8_t *nb = (uint8_t *)realloc(buf, ncap);
				if (!nb)
					break;
				buf = nb;
				cap = ncap;
			}
		}

		ssize_t r = recv(fd, buf + len, cap - len, 0);
		if (r <= 0) {
			if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
				blog(LOG_WARNING, "[remote-camera] 读超时 %ds，重连",
				     ctx->timeout_s);
			break;
		}
		len += (size_t)r;

		rc_drain_jpegs(ctx, buf, &len, ctx->scale_denom);
	}

	free(buf);
	close(fd);
}

/* 裸 TCP 长度前缀模式：[4 字节大端长度][JPEG] */
static void rc_run_tcp(struct rc_data *ctx, const char *host, int port)
{
	int fd = rc_connect(host, port, ctx->timeout_s);
	if (fd < 0) {
		blog(LOG_WARNING, "[remote-camera] 连不上 %s:%d", host, port);
		return;
	}

	blog(LOG_INFO, "[remote-camera] 已连接 tcp://%s:%d", host, port);

	uint8_t *payload = NULL;
	size_t payload_cap = 0;

	while (ctx->running) {
		uint8_t hdr[4];
		size_t got = 0;
		while (got < 4 && ctx->running) {
			ssize_t r = recv(fd, hdr + got, 4 - got, 0);
			if (r <= 0)
				goto done;
			got += (size_t)r;
		}

		uint32_t flen = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16) |
				((uint32_t)hdr[2] << 8) | (uint32_t)hdr[3];
		if (flen == 0 || flen > RC_MAX_BUF) {
			blog(LOG_WARNING, "[remote-camera] 帧长度异常 %u，断线", flen);
			break;
		}

		if (flen > payload_cap) {
			uint8_t *np = (uint8_t *)realloc(payload, flen);
			if (!np)
				break;
			payload = np;
			payload_cap = flen;
		}

		size_t need = flen, off = 0;
		while (off < need && ctx->running) {
			ssize_t r = recv(fd, payload + off, need - off, 0);
			if (r <= 0)
				goto done;
			off += (size_t)r;
		}

		ctx->bytes += flen;
		rc_push_jpeg(ctx, payload, flen, ctx->scale_denom);
	}

done:
	free(payload);
	close(fd);
}

static void *rc_thread(void *param)
{
	struct rc_data *ctx = (struct rc_data *)param;

	while (ctx->running) {
		char url[512];
		int scale_denom;
		pthread_mutex_lock(&ctx->lock);
		snprintf(url, sizeof(url), "%s", ctx->url);
		scale_denom = ctx->scale_denom;
		pthread_mutex_unlock(&ctx->lock);

		if (url[0]) {
			bool is_http = true;
			char host[300], path[256];
			int port = 0;

			if (rc_parse_url(url, &is_http, host, sizeof(host), &port,
					 path, sizeof(path)) == 0) {
				if (is_http)
					rc_run_http(ctx, host, port, path);
				else
					rc_run_tcp(ctx, host, port);
			} else {
				blog(LOG_ERROR, "[remote-camera] 地址无效：%s", url);
			}
		}

		/* 2 秒退避，避免服务端没起来时刷屏 */
		for (int i = 0; i < 20 && ctx->running; i++)
			os_sleep_ms(100);
	}

	blog(LOG_INFO, "[remote-camera] 取流线程退出");
	return NULL;
}

static void rc_stop_thread(struct rc_data *ctx)
{
	if (ctx->thread_valid) {
		ctx->running = false;
		pthread_join(ctx->thread, NULL);
		ctx->thread_valid = false;
	}
}

static void rc_start_thread(struct rc_data *ctx)
{
	rc_stop_thread(ctx);
	ctx->running = true;
	if (pthread_create(&ctx->thread, NULL, rc_thread, ctx) == 0) {
		ctx->thread_valid = true;
		blog(LOG_INFO, "[remote-camera] 取流线程启动 url=%s", ctx->url);
	} else {
		ctx->running = false;
		blog(LOG_ERROR, "[remote-camera] 线程创建失败");
	}
}

/* ---------------- obs 接口 ---------------- */

static const char *rc_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return "远端摄像头（网络取流）";
}

static void *rc_create(obs_data_t *settings, obs_source_t *source)
{
	struct rc_data *ctx = (struct rc_data *)bzalloc(sizeof(*ctx));
	ctx->source = source;
	pthread_mutex_init(&ctx->lock, NULL);
	ctx->scale_denom = 2;
	ctx->timeout_s = 5;
	obs_source_update(source, settings);
	return ctx;
}

static void rc_destroy(void *data)
{
	struct rc_data *ctx = (struct rc_data *)data;
	rc_stop_thread(ctx);
	pthread_mutex_destroy(&ctx->lock);
	bfree(ctx);
}

static void rc_update(void *data, obs_data_t *settings)
{
	struct rc_data *ctx = (struct rc_data *)data;
	const char *url = obs_data_get_string(settings, "url");
	const char *scale = obs_data_get_string(settings, "scale");
	int timeout_s = (int)obs_data_get_int(settings, "timeout");

	pthread_mutex_lock(&ctx->lock);
	snprintf(ctx->url, sizeof(ctx->url), "%s", url ? url : "");
	ctx->timeout_s = timeout_s > 0 ? timeout_s : 5;
	if (!scale || strcmp(scale, "1") == 0)
		ctx->scale_denom = 1;
	else if (strcmp(scale, "4") == 0)
		ctx->scale_denom = 4;
	else if (strcmp(scale, "8") == 0)
		ctx->scale_denom = 8;
	else
		ctx->scale_denom = 2;
	pthread_mutex_unlock(&ctx->lock);

	if (obs_source_showing(ctx->source))
		rc_start_thread(ctx);
}

static void rc_get_defaults(obs_data_t *settings)
{
	obs_data_set_default_string(settings, "url", "http://192.168.1.100:8080/video");
	obs_data_set_default_string(settings, "scale", "2");
	obs_data_set_default_int(settings, "timeout", 5);
	obs_data_set_default_string(settings, "cfg_cam", "");
	obs_data_set_default_string(settings, "cfg_preset", "");
	obs_data_set_default_string(settings, "cfg_quality", "");
	obs_data_set_default_string(settings, "cfg_mode", "");
	obs_data_set_default_string(settings, "cfg_fps", "");
	obs_data_set_default_string(settings, "cfg_rot", "");
}

static obs_properties_t *rc_get_properties(void *data)
{
	UNUSED_PARAMETER(data);
	obs_properties_t *props = obs_properties_create();

	obs_properties_add_text(props, "url",
				"服务端地址（http://ip:8080/video 或 tcp://ip:9000）",
				OBS_TEXT_DEFAULT);

	obs_property_t *scale = obs_properties_add_list(
		props, "scale", "解码缩放",
		OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(scale, "1/1（原尺寸，最清晰也最吃 CPU）", "1");
	obs_property_list_add_string(scale, "1/2（推荐）", "2");
	obs_property_list_add_string(scale, "1/4（省 CPU）", "4");
	obs_property_list_add_string(scale, "1/8（最省）", "8");

	obs_properties_add_int(props, "timeout", "读超时（秒）", 1, 30, 1);

	obs_property_t *cam = rc_add_cfg_list(props, "cfg_cam", "服务端：摄像头");
	obs_property_list_add_string(cam, "后摄（id 0）", "0");
	obs_property_list_add_string(cam, "前摄（id 1）", "1");

	obs_property_t *preset =
		rc_add_cfg_list(props, "cfg_preset", "服务端：分辨率");
	obs_property_list_add_string(preset, "480p", "480p");
	obs_property_list_add_string(preset, "720p", "720p");
	obs_property_list_add_string(preset, "1080p", "1080p");
	obs_property_list_add_string(preset, "最高（max）", "max");

	obs_property_t *quality =
		rc_add_cfg_list(props, "cfg_quality", "服务端：JPEG 质量");
	obs_property_list_add_string(quality, "50", "50");
	obs_property_list_add_string(quality, "60", "60");
	obs_property_list_add_string(quality, "70", "70");
	obs_property_list_add_string(quality, "80", "80");
	obs_property_list_add_string(quality, "90", "90");
	obs_property_list_add_string(quality, "100", "100");

	obs_property_t *mode = rc_add_cfg_list(props, "cfg_mode", "服务端：采集模式");
	obs_property_list_add_string(mode, "yuv（App 内转码，稳）", "yuv");
	obs_property_list_add_string(mode, "jpeg（HAL 直出，部分机型会崩）", "jpeg");

	obs_property_t *fps = rc_add_cfg_list(props, "cfg_fps", "服务端：帧率上限");
	obs_property_list_add_string(fps, "5 fps", "5");
	obs_property_list_add_string(fps, "10 fps", "10");
	obs_property_list_add_string(fps, "15 fps", "15");
	obs_property_list_add_string(fps, "20 fps", "20");
	obs_property_list_add_string(fps, "30 fps", "30");

	obs_property_t *rot = rc_add_cfg_list(props, "cfg_rot", "服务端：画面方向");
	obs_property_list_add_string(rot, "自动（按传感器）", "auto");
	obs_property_list_add_string(rot, "0°", "0");
	obs_property_list_add_string(rot, "90° 顺时针", "90");
	obs_property_list_add_string(rot, "180°", "180");
	obs_property_list_add_string(rot, "270° 顺时针", "270");

	obs_properties_add_text(props, "hint",
				"http:// 走 MJPEG（兼容 IP Webcam / mjpg-streamer）；"
				"tcp:// 走 [4字节长度][JPEG] 裸帧。"
				"下面几项直接调 CamStream 的 /api/config，改完服务端会重启采集，"
				"画面断一两秒后自动重连；下拉框选完会自动回到「保持不变」。",
				OBS_TEXT_INFO);

	return props;
}

static void rc_activate(void *data)
{
	struct rc_data *ctx = (struct rc_data *)data;
	rc_start_thread(ctx);
}

static void rc_deactivate(void *data)
{
	struct rc_data *ctx = (struct rc_data *)data;
	rc_stop_thread(ctx);
}

static uint32_t rc_get_width(void *data)
{
	struct rc_data *ctx = (struct rc_data *)data;
	pthread_mutex_lock(&ctx->lock);
	uint32_t w = ctx->width > 0 ? ctx->width : 1280;
	pthread_mutex_unlock(&ctx->lock);
	return w;
}

static uint32_t rc_get_height(void *data)
{
	struct rc_data *ctx = (struct rc_data *)data;
	pthread_mutex_lock(&ctx->lock);
	uint32_t h = ctx->height > 0 ? ctx->height : 720;
	pthread_mutex_unlock(&ctx->lock);
	return h;
}

struct obs_source_info remote_camera_source = {
	.id = RC_ID,
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_ASYNC_VIDEO,
	.get_name = rc_get_name,
	.create = rc_create,
	.destroy = rc_destroy,
	.update = rc_update,
	.get_defaults = rc_get_defaults,
	.get_properties = rc_get_properties,
	.activate = rc_activate,
	.deactivate = rc_deactivate,
	.get_width = rc_get_width,
	.get_height = rc_get_height,
};

OBS_DECLARE_MODULE()

bool obs_module_load(void)
{
	obs_register_source(&remote_camera_source);
	blog(LOG_INFO, "[remote-camera] 插件加载完成，源 ID: %s", RC_ID);
	return true;
}

const char *obs_module_description(void)
{
	return "网络摄像头接收源（MJPEG over HTTP / 裸 TCP 长度前缀）";
}
