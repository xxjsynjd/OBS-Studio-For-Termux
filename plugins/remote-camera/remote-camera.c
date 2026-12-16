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
 *
 * 作者 / Author：沈诗淳（xxjsynjd） <https://github.com/xxjsynjd>
 * 主页 / 跨平台 ID：信息技术疑难解答 · 项目：CamStream / LanCast / OBS-Studio-For-Termux
 */

#include <sys/stat.h>	/* Windows 下 util/platform.h 需要先有 struct stat */

#include <obs-module.h>
#include <util/platform.h>
#include <util/bmem.h>
/* 不用 util/threading.h：它依赖 MSVC 内建原子函数，mingw 编不过；
   本项目只用 pthread 的原语，直接用系统头即可 */
#include <pthread.h>
#include <graphics/graphics.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <jpeglib.h>

/* ---------------- 跨平台 socket shim ---------------- */

#ifdef _WIN32
#  include <winsock2.h>
#  include <ws2tcpip.h>
typedef SOCKET rc_sock_t;
typedef int rc_ssize_t;
#  define RC_CLOSE(fd) closesocket(fd)
#  define RC_INVALID_SOCK INVALID_SOCKET
#  define RC_SEND_FLAGS 0
#  define RC_EINPROGRESS WSAEWOULDBLOCK
#  define RC_EWOULDBLOCK WSAEWOULDBLOCK
#  define RC_LASTERR() WSAGetLastError()
#else
#  include <unistd.h>
#  include <errno.h>
#  include <fcntl.h>
#  include <netdb.h>
#  include <sys/socket.h>
#  include <sys/types.h>
#  include <sys/select.h>
#  include <netinet/in.h>
#  include <netinet/tcp.h>
#  include <arpa/inet.h>
typedef int rc_sock_t;
typedef ssize_t rc_ssize_t;
#  define RC_CLOSE(fd) close(fd)
#  define RC_INVALID_SOCK (-1)
#  ifdef __APPLE__
#    define RC_SEND_FLAGS 0
#  else
#    define RC_SEND_FLAGS MSG_NOSIGNAL
#  endif
#  define RC_EINPROGRESS EINPROGRESS
#  define RC_EWOULDBLOCK EWOULDBLOCK
#  define RC_LASTERR() errno
#endif

static int rc_set_nonblock(rc_sock_t fd, bool on)
{
#ifdef _WIN32
	u_long arg = on ? 1 : 0;
	return ioctlsocket(fd, FIONBIO, &arg) == 0 ? 0 : -1;
#else
	int flags = fcntl(fd, F_GETFL, 0);
	if (flags < 0)
		return -1;
	flags = on ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
	return fcntl(fd, F_SETFL, flags);
#endif
}

/* 接收超时，秒 */
static void rc_set_recv_timeout(rc_sock_t fd, int sec)
{
#ifdef _WIN32
	DWORD ms = (DWORD)sec * 1000;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof(ms));
#else
	struct timeval tv = {sec, 0};
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
}

/* 老版本 libobs（<28）没有 OBS_TEXT_INFO，退回普通说明文本 */
#ifndef LIBOBS_API_MAJOR_VER
#  define LIBOBS_API_MAJOR_VER 0
#endif
#if LIBOBS_API_MAJOR_VER < 28
#  define OBS_TEXT_INFO OBS_TEXT_DEFAULT
#endif

/* 语言判定（定义在文件后段，这里先声明，供属性面板提前调用） */
static const char *rc_tr(const char *zh);

#define RC_ID "remote_camera_source"
#define RC_MAX_BUF (8 * 1024 * 1024)

struct rc_data {
	obs_source_t *source;
	pthread_t thread;
	bool thread_valid;
	volatile bool running;
	pthread_mutex_t lock;

	char url[512];
	bool log_err_only;
	int scale_denom;
	int timeout_s;

	uint32_t width;
	uint32_t height;

	uint64_t frames;
	uint64_t bytes;
	uint64_t frames_bad;

	/* 服务端日志转发：本插件主动连 /api/log/stream，把每行打到 OBS 日志 + 终端 */
	pthread_t log_thread;
	bool log_thread_valid;

	/* 常驻线程控制：线程只在 create/destroy 建/收，UI 线程永不 join */
	volatile bool active;      /* 是否需要拉流（activate/deactivate 控制） */
	volatile bool log_wanted;  /* 是否需要日志转发 */
	uint32_t gen;              /* url 变更代数，线程据此重连 */

	/* 正在阻塞中的 socket：销毁时 shutdown 打断 recv */
	pthread_mutex_t sock_lock;
	rc_sock_t cur_fd;
	rc_sock_t cur_log_fd;

	/* 引用计数：源销毁后线程可能还在收尾（getaddrinfo/select 里），
	   用计数保证 ctx 不会在它们手里被释放，同时销毁路径不必 join 等它们。 */
	pthread_mutex_t ref_lock;
	int refs;
	volatile bool doomed;

	/* 复用缓冲：每帧 malloc/free 1.5MB RGB + 2MB 帧只会把 CPU 送进墙里 */
	uint8_t *rgb_buf;
	size_t rgb_cap;
	struct obs_source_frame frame;
	uint32_t frame_w, frame_h;

	/* 解码耗时统计 */
	uint64_t dec_ns;
	uint64_t dec_cnt;
};

/* ---------------- JPEG 解码 ---------------- */

/* ── 阻塞 socket 跟踪 ──
 * 取流/日志两个线程的 recv 都是阻塞调用（超时 5s / 30s）。OBS 退出时如果直接
 * pthread_join，主线程就要陪着等满超时，表现出来就是「OBS 退出卡死」。这里把当前
 * socket 登记进 ctx，销毁路径先 closesocket 打断 recv，再 join，可立刻返回。 */
/* ── 引用计数 ──
 * 一个 ctx 的引用方：源自身（create 时的 1 份）、取流线程、日志线程。
 * 销毁只做「停 + 打断 + 放掉源的那份」，绝不 join：线程自己退出时放掉它的那份，
 * 最后放完的人负责销毁互斥量并 free。这样 OBS 关闭时 UI 线程是毫秒级的。 */
static void rc_retain(struct rc_data *ctx)
{
	pthread_mutex_lock(&ctx->ref_lock);
	ctx->refs++;
	pthread_mutex_unlock(&ctx->ref_lock);
}

static void rc_release(struct rc_data *ctx)
{
	pthread_mutex_lock(&ctx->ref_lock);
	int left = --ctx->refs;
	pthread_mutex_unlock(&ctx->ref_lock);
	if (left > 0)
		return;
	free(ctx->rgb_buf);
	obs_source_frame_free(&ctx->frame);
	pthread_mutex_destroy(&ctx->sock_lock);
	pthread_mutex_destroy(&ctx->ref_lock);
	pthread_mutex_destroy(&ctx->lock);
	bfree(ctx);
}

static void rc_track_fd(struct rc_data *ctx, rc_sock_t fd, bool is_log)
{
	pthread_mutex_lock(&ctx->sock_lock);
	if (is_log)
		ctx->cur_log_fd = fd;
	else
		ctx->cur_fd = fd;
	pthread_mutex_unlock(&ctx->sock_lock);
}

/* true = fd 仍归本线程，由本线程 close；false = 已被销毁路径 close 过了 */
static bool rc_untrack_fd(struct rc_data *ctx, rc_sock_t fd, bool is_log)
{
	bool mine;
	pthread_mutex_lock(&ctx->sock_lock);
	if (is_log) {
		mine = (ctx->cur_log_fd == fd);
		if (mine)
			ctx->cur_log_fd = RC_INVALID_SOCK;
	} else {
		mine = (ctx->cur_fd == fd);
		if (mine)
			ctx->cur_fd = RC_INVALID_SOCK;
	}
	pthread_mutex_unlock(&ctx->sock_lock);
	return mine;
}

/* 只打断、不 close。close 永远由持有该 socket 的线程自己完成。
 *
 * 为什么不能在这里 closesocket：Windows 上从另一个线程 close 一个正在被
 * recv 使用的 SOCKET，winsock 会先释放内部结构，recv 侧再访问它就是访问
 * 已释放内存 —— 表现正好是「切摄像头一秒钟 OBS 进程直接消失」。shutdown
 * 已经足够唤醒阻塞的 recv（Linux/Android 上更是只有它才行）。 */
static void rc_kill_fd(struct rc_data *ctx, bool is_log)
{
	pthread_mutex_lock(&ctx->sock_lock);
	rc_sock_t *slot = is_log ? &ctx->cur_log_fd : &ctx->cur_fd;
	if (*slot != RC_INVALID_SOCK) {
#ifdef _WIN32
		shutdown(*slot, SD_BOTH);
#else
		shutdown(*slot, SHUT_RDWR);
#endif
	}
	pthread_mutex_unlock(&ctx->sock_lock);
}



/* ── CamManifest.xml：客户端本地的权限声明文件（插件安装目录） ── */

static void rc_b64(const char *in, size_t len, char *out, size_t out_sz)
{
	static const char *tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t i, o = 0;
	for (i = 0; i + 3 <= len && o + 4 < out_sz; i += 3) {
		unsigned v = ((unsigned char)in[i] << 16) | ((unsigned char)in[i+1] << 8) | (unsigned char)in[i+2];
		out[o++] = tbl[(v >> 18) & 63];
		out[o++] = tbl[(v >> 12) & 63];
		out[o++] = tbl[(v >> 6) & 63];
		out[o++] = tbl[v & 63];
	}
	if (o + 4 < out_sz && i < len) {
		unsigned v = (unsigned char)in[i] << 16;
		bool two = (i + 1 < len);
		if (two) v |= (unsigned char)in[i+1] << 8;
		out[o++] = tbl[(v >> 18) & 63];
		out[o++] = tbl[(v >> 12) & 63];
		out[o++] = two ? tbl[(v >> 6) & 63] : '=';
		out[o++] = '=';
	}
	out[o] = 0;
}

/** 返回 "X-Cam-Manifest: <base64>\r\n"，没有文件就返回空串。
 *
 *  两个必须注意的点（都是踩过的坑）：
 *  1) 每次调用重读文件，不缓存 —— 否则把 CamManifest.xml 放到位后必须重启 OBS 才生效。
 *  2) base64 里的 '+' 要转义成 %2B。服务端 CamManifest.decode() 会先按表单语义
 *     URLDecode，裸 '+' 会被还原成空格，base64 随即损坏解码失败，最终被判成
 *     "CamManifest.xml declares no permission"（而不是 missing）。
 */
static const char *rc_manifest_header(void)
{
	static char hdr[8192];
	hdr[0] = 0;

	char path[512];
	const char *appdata = getenv("APPDATA");
	if (!appdata || !*appdata) return hdr;
	snprintf(path, sizeof path,
		"%s\\obs-studio\\plugins\\remote-camera\\CamManifest.xml", appdata);

	FILE *f = fopen(path, "rb");
	if (!f) {
		blog(LOG_WARNING, "[remote-camera] 没找到 %s，请求将不带 CamManifest", path);
		return hdr;
	}
	char xml[4096];
	size_t n = fread(xml, 1, sizeof(xml) - 1, f);
	fclose(f);
	if (n == 0) return hdr;
	xml[n] = 0;
	if (!strstr(xml, "camstream-manifest")) {
		blog(LOG_WARNING, "[remote-camera] CamManifest.xml 内容不匹配");
		return hdr;
	}

	char b64[6144];
	rc_b64(xml, n, b64, sizeof(b64));

	size_t o = 0;
	o += (size_t)snprintf(hdr + o, sizeof(hdr) - o, "X-Cam-Manifest: ");
	for (const char *p = b64; *p && o + 5 < sizeof(hdr); p++) {
		if (*p == '+') {
			hdr[o++] = '%';
			hdr[o++] = '2';
			hdr[o++] = 'B';
		} else {
			hdr[o++] = *p;
		}
	}
	hdr[o] = 0;
	o += (size_t)snprintf(hdr + o, sizeof(hdr) - o, "\r\n");

	blog(LOG_INFO, "[remote-camera] 已加载 CamManifest.xml（%d 字节，请求头 %d 字节）",
	     (int)n, (int)strlen(hdr));
	return hdr;
}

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
	uint8_t *rgb = NULL;
	bool ok = false;
	uint64_t dec_t0 = os_gettime_ns();
	int w = 0, h = 0;

	/* 源已经隐藏/正在销毁就别再往 OBS 输出帧了 */
	if (!ctx->running || ctx->doomed)
		return false;

	memset(&cinfo, 0, sizeof(cinfo));
	memset(&jerr, 0, sizeof(jerr));

	cinfo.err = jpeg_std_error(&jerr.pub);
	jerr.pub.error_exit = rc_jpeg_error_exit;

	if (setjmp(jerr.jump)) {
		jpeg_destroy_decompress(&cinfo);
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

	size_t need = (size_t)w * h * 3;
	if (ctx->rgb_cap < need) {
		uint8_t *nb = (uint8_t *)realloc(ctx->rgb_buf, need);
		if (!nb) {
			jpeg_abort_decompress(&cinfo);
			jpeg_destroy_decompress(&cinfo);
			return false;
		}
		ctx->rgb_buf = nb;
		ctx->rgb_cap = need;
	}
	rgb = ctx->rgb_buf;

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

	struct obs_source_frame *frame = &ctx->frame;

	if (ctx->frame_w != (uint32_t)w || ctx->frame_h != (uint32_t)h) {
		obs_source_frame_free(frame);
		memset(frame, 0, sizeof(*frame));
		obs_source_frame_init(frame, VIDEO_FORMAT_BGRA, (uint32_t)w,
				      (uint32_t)h);
		ctx->frame_w = (uint32_t)w;
		ctx->frame_h = (uint32_t)h;
	}

	if (frame->data[0]) {
		for (int j = 0; j < h; j++) {
			const uint8_t *sp = rgb + (size_t)j * w * 3;
			uint8_t *dp = frame->data[0] + (size_t)j * frame->linesize[0];
			for (int i = 0; i < w; i++) {
				dp[i * 4 + 0] = sp[i * 3 + 2];
				dp[i * 4 + 1] = sp[i * 3 + 1];
				dp[i * 4 + 2] = sp[i * 3 + 0];
				dp[i * 4 + 3] = 255;
			}
		}

		frame->timestamp = os_gettime_ns();
		/* 锁只用来取指针：绝不能在持锁时调用 obs_source_output_video，
		   那是要分配帧、等 async 队列的重活，UI 线程改设置时会一起等在这里。 */
		pthread_mutex_lock(&ctx->lock);
		obs_source_t *src = ctx->source;
		if (!src || ctx->doomed)
			ok = false;
		pthread_mutex_unlock(&ctx->lock);

		if (ok)
			obs_source_output_video(src, frame);
		ctx->frames++;
		if ((ctx->frames % 100) == 1)
			blog(LOG_INFO,
			     "[remote-camera] 已收 %llu 帧，尺寸 %dx%d，累计 %.1f MB",
			     (unsigned long long)ctx->frames, w, h,
			     (double)ctx->bytes / (1024.0 * 1024.0));
		ok = true;
	}

	ctx->dec_ns += os_gettime_ns() - dec_t0;
	ctx->dec_cnt++;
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

/* 带超时的连接；ctx 非空时 socket 一创建就登记，连 select 等待期间
   也能被 rc_kill_fd 的 shutdown 打断（否则销毁时要陪它等满 timeout）。 */
static rc_sock_t rc_connect(struct rc_data *ctx, const char *host, int port,
			    int timeout_s, bool is_log)
{
	struct addrinfo hints, *res = NULL, *rp;
	struct addrinfo lit_ai;
	struct sockaddr_in sin;
	char portstr[16];
	rc_sock_t fd = RC_INVALID_SOCK;
	bool numeric = false;
	uint64_t t0 = os_gettime_ns();

	/* 字面 IP 一律自己算 sockaddr，绝不递给 getaddrinfo。
	   Windows 的 getaddrinfo 即使参数是 "172.19.77.22"，在网络栈抽风/虚拟网卡
	   半死时也可能卡几十秒，而且它是不可取消的 —— 销毁路径会被它整个拖死，
	表现出来就是「点一下摄像头，OBS 半天没反应」。 */
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_port = htons((unsigned short)port);
#ifdef _WIN32
	numeric = InetPtonA(AF_INET, host, &sin.sin_addr) == 1;
#else
	numeric = inet_pton(AF_INET, host, &sin.sin_addr) == 1;
#endif

	if (numeric) {
		memset(&lit_ai, 0, sizeof(lit_ai));
		lit_ai.ai_family = AF_INET;
		lit_ai.ai_socktype = SOCK_STREAM;
		lit_ai.ai_protocol = IPPROTO_TCP;
		lit_ai.ai_addr = (struct sockaddr *)&sin;
		lit_ai.ai_addrlen = sizeof(sin);
		rp = &lit_ai;
	} else {
		memset(&hints, 0, sizeof(hints));
		hints.ai_family = AF_UNSPEC;
		hints.ai_socktype = SOCK_STREAM;
		snprintf(portstr, sizeof(portstr), "%d", port);
		if (getaddrinfo(host, portstr, &hints, &res) != 0)
			return RC_INVALID_SOCK;
		rp = res;
	}

	for (; rp; rp = rp->ai_next) {
		/* 已被要求退出就别再尝试下一个地址了 */
		if (ctx && !ctx->running)
			break;

		fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
		if (fd == RC_INVALID_SOCK)
			continue;
		if (ctx)
			rc_track_fd(ctx, fd, is_log);

		rc_set_nonblock(fd, true);

		int rc = connect(fd, rp->ai_addr, rp->ai_addrlen);
		if (rc < 0 && RC_LASTERR() == RC_EINPROGRESS) {
			/* 200ms 一片地等，每一片前都看一眼 running：
			   这样销毁时最多 200ms 就能脱身，不用陪满整个 timeout。 */
			int waited = 0, limit = timeout_s * 1000;
			rc = -1;
			while (waited < limit) {
				if (ctx && !ctx->running)
					break;
				fd_set wfds;
				struct timeval tv;
				tv.tv_sec = 0;
				tv.tv_usec = 200 * 1000;
				FD_ZERO(&wfds);
				FD_SET(fd, &wfds);
#ifdef _WIN32
				int sel = select(0, NULL, &wfds, NULL, &tv);
#else
				int sel = select((int)fd + 1, NULL, &wfds, NULL, &tv);
#endif
				if (sel > 0) {
					int soerr = 0;
#ifdef _WIN32
					socklen_t l = sizeof(soerr);
					getsockopt(fd, SOL_SOCKET, SO_ERROR,
						   (char *)&soerr, &l);
#else
					socklen_t l = sizeof(soerr);
					getsockopt(fd, SOL_SOCKET, SO_ERROR,
						   &soerr, &l);
#endif
					rc = soerr == 0 ? 0 : -1;
					break;
				}
				if (sel < 0)
					break;
				waited += 200;
			}
		}

		if (rc == 0) {
			rc_set_nonblock(fd, false);
			int one = 1;
#ifdef _WIN32
			setsockopt(fd, IPPROTO_TCP, TCP_NODELAY,
				   (const char *)&one, sizeof(one));
#else
			setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#endif
			/* 接收窗口放大：默认 64KB 在 30fps/70KB 帧下会被卡成细碎的小包 */
			{
				int rcv = 1 << 20;
#ifdef _WIN32
				setsockopt(fd, SOL_SOCKET, SO_RCVBUF,
					   (const char *)&rcv, sizeof(rcv));
#else
				setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcv,
					   sizeof(rcv));
#endif
			}
			rc_set_recv_timeout(fd, timeout_s);
#ifdef __APPLE__
			setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
			break;
		}

		if (ctx && !rc_untrack_fd(ctx, fd, is_log)) {
			/* 已被销毁路径打断并置空，close 归对方 */
			fd = RC_INVALID_SOCK;
			break;
		}
		RC_CLOSE(fd);
		fd = RC_INVALID_SOCK;
	}

	if (!numeric && res)
		freeaddrinfo(res);
	blog(LOG_INFO,
	     "[remote-camera][NET] connect %s:%d → %s（%llu ms）", host, port,
	     fd == RC_INVALID_SOCK ? "失败" : "成功",
	     (unsigned long long)((os_gettime_ns() - t0) / 1000000));
	return fd;
}

/* ---------------- 服务端配置下发（camstream /api/config） ---------------- */

struct rc_cfg_req {
	char host[128];
	int port;
	char path[512];
};

/* 属性页连点会连续触发下发，每次一个 detached 线程。服务端正在重启采集时
 * 连不上，每个线程要等满 3 秒，几十次点击就能堆出几十上百个线程 —— 这也是
 * 「多点几下服务端设置，整个界面就卡住」里很实在的一部分。
 * 这里改成串行 + 合并：同一时刻最多一个在飞，等待期间只保留最后一次请求。 */
static pthread_mutex_t g_cfg_lock = PTHREAD_MUTEX_INITIALIZER;
static bool g_cfg_busy = false;
static bool g_cfg_pending = false;
static char g_cfg_host[128];
static int g_cfg_port = 0;
static char g_cfg_path[512];

/* 取下一个待发请求；没有就清 busy 并返回 NULL */
static struct rc_cfg_req *rc_cfg_next(void)
{
	struct rc_cfg_req *r = NULL;
	pthread_mutex_lock(&g_cfg_lock);
	if (g_cfg_pending) {
		r = (struct rc_cfg_req *)bzalloc(sizeof(*r));
		snprintf(r->host, sizeof(r->host), "%s", g_cfg_host);
		r->port = g_cfg_port;
		snprintf(r->path, sizeof(r->path), "%s", g_cfg_path);
		g_cfg_pending = false;
	} else {
		g_cfg_busy = false;
	}
	pthread_mutex_unlock(&g_cfg_lock);
	return r;
}

/* 后台线程发一次 GET，不阻塞属性面板 */
static void *rc_cfg_thread(void *param)
{
	struct rc_cfg_req *r = (struct rc_cfg_req *)param;

	while (r) {
	rc_sock_t fd = rc_connect(NULL, r->host, r->port, 3, false);
	if (fd == RC_INVALID_SOCK) {
		blog(LOG_WARNING, "[remote-camera] 配置下发失败：连不上 %s:%d",
		     r->host, r->port);
		bfree(r);
		r = rc_cfg_next();
		continue;
	}

	char req[8192];
	int n = snprintf(req, sizeof(req),
			 "GET %s HTTP/1.0\r\nHost: %s:%d\r\n"
			 "User-Agent: obs-remote-camera/1.0\r\n"
			 "%s"
			 "Connection: close\r\n\r\n",
			 r->path, r->host, r->port, rc_manifest_header());
	if (n > 0 && write(fd, req, (size_t)n) == n) {
		char resp[1024];
		rc_ssize_t got = recv(fd, resp, sizeof(resp) - 1, 0);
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
	RC_CLOSE(fd);
	bfree(r);
	r = rc_cfg_next();
	}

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

	pthread_mutex_lock(&g_cfg_lock);
	if (g_cfg_busy) {
		/* 已有请求在飞：只留最后这一个，避免线程堆积 */
		snprintf(g_cfg_host, sizeof(g_cfg_host), "%s", host);
		g_cfg_port = port;
		snprintf(g_cfg_path, sizeof(g_cfg_path), "%s", r->path);
		g_cfg_pending = true;
		pthread_mutex_unlock(&g_cfg_lock);
		bfree(r);
		blog(LOG_INFO,
		     "[remote-camera] 上一个下发还没完成，%s 合并为待发", key);
		return;
	}
	g_cfg_busy = true;
	pthread_mutex_unlock(&g_cfg_lock);

	pthread_t th;
	if (pthread_create(&th, NULL, rc_cfg_thread, r) == 0) {
		pthread_detach(th);
	} else {
		pthread_mutex_lock(&g_cfg_lock);
		g_cfg_busy = false;
		pthread_mutex_unlock(&g_cfg_lock);
		bfree(r);
	}
}

/* 通用回调：选中具体值就下发，并保留该值以便落盘 */
static bool rc_on_cfg_modified(obs_properties_t *props, obs_property_t *p,
			       obs_data_t *settings)
{
	UNUSED_PARAMETER(props);

	const char *name = obs_property_name(p);
	const char *val = obs_data_get_string(settings, name);
	blog(LOG_INFO, "[remote-camera][UI] cfg_modified 进 %s=%s", name, val ? val : "(null)");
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
	blog(LOG_INFO, "[remote-camera][UI] cfg_modified 出 %s", key ? key : "(无映射)");

	/* 关键：不再复位成空。值留在 settings 里才会被写进场景配置，
	   否则每次选完就被清空，配置文件里永远是空的。 */
	return false;
}

static obs_property_t *rc_add_cfg_list(obs_properties_t *props, const char *name,
				       const char *label)
{
	obs_property_t *p = obs_properties_add_list(
		props, name, label, OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p, rc_tr("保持不变"), "");
	obs_property_set_modified_callback(p, rc_on_cfg_modified);
	return p;
}

/* 同步拉服务端 /cameras，把内置前后摄和 USB 外接相机填进下拉。
   解析失败（旧版服务端没有这个端点）就退回前后摄两项。 */
static void rc_fill_cam_list(const char *url, obs_property_t *cam, int timeout_s)
{
	if (!cam)
		return;

	obs_property_list_clear(cam);
	obs_property_list_add_string(cam, rc_tr("保持不变"), "");

	int added = 0;
	char host[128], path[512];
	int port = 0;
	bool is_http = true;

	if (url && *url &&
	    rc_parse_url(url, &is_http, host, sizeof(host), &port, path,
			 sizeof(path)) == 0 && is_http) {
		rc_sock_t fd = rc_connect(NULL, host, port, timeout_s, false);
		if (fd != RC_INVALID_SOCK) {
			char req[1024];
			int n = snprintf(req, sizeof(req),
					 "GET /cameras HTTP/1.0\r\nHost: %s:%d\r\n"
					 "User-Agent: obs-remote-camera/1.0\r\n"
					 "%s"
					 "Connection: close\r\n\r\n",
					 host, port, rc_manifest_header());
			if (n > 0 && write(fd, req, (size_t)n) == n) {
				char resp[8192];
				size_t total = 0;
				while (total < sizeof(resp) - 1) {
					rc_ssize_t got = recv(fd, resp + total,
							      sizeof(resp) - 1 - total, 0);
					if (got <= 0)
						break;
					total += (size_t)got;
				}
				resp[total] = '\0';

				char *body = strstr(resp, "\r\n\r\n");
				body = body ? body + 4 : resp;

				/* [{"id":"0","facing":"back",...,"label":"后置摄像头"},...] */
				char *p = body;
				while ((p = strstr(p, "\"id\":\"")) != NULL) {
					p += 6;
					char idbuf[32];
					size_t il = 0;
					while (*p && *p != '"' &&
					       il < sizeof(idbuf) - 1)
						idbuf[il++] = *p++;
					idbuf[il] = '\0';
					if (!il)
						break;

					char lbuf[128];
					lbuf[0] = '\0';
					char *l = strstr(p, "\"label\":\"");
					char *brace = strchr(p, '}');
					if (l && brace && l < brace) {
						l += 9;
						size_t ll = 0;
						while (*l && *l != '"' &&
						       ll < sizeof(lbuf) - 1)
							lbuf[ll++] = *l++;
						lbuf[ll] = '\0';
					}

					char disp[192];
					if (lbuf[0])
						snprintf(disp, sizeof(disp),
							 "%s（id %s）", lbuf, idbuf);
					else
						snprintf(disp, sizeof(disp),
							 "id %s", idbuf);
					obs_property_list_add_string(cam, disp, idbuf);
					added++;
				}
			}
			RC_CLOSE(fd);
			blog(LOG_INFO, "[remote-camera] 服务端设备列表：%s:%d 共 %d 个",
			     host, port, added);
		} else {
			blog(LOG_WARNING,
			     "[remote-camera] 读取设备列表失败：连不上 %s:%d",
			     host, port);
		}
	}

	if (added == 0) {
		obs_property_list_add_string(cam, rc_tr("后摄（id 0）"), "0");
		obs_property_list_add_string(cam, rc_tr("前摄（id 1）"), "1");
	}
}

static bool rc_on_refresh_cam(obs_properties_t *props, obs_property_t *prop,
			      void *data)
{
	UNUSED_PARAMETER(prop);
	struct rc_data *ctx = (struct rc_data *)data;
	obs_property_t *cam = obs_properties_get(props, "cfg_cam");
	rc_fill_cam_list(ctx ? ctx->url : "", cam, 2);
	return true; /* 通知 OBS 重绘属性页 */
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
			const char *path, uint32_t gen)
{
	rc_sock_t fd = rc_connect(ctx, host, port, ctx->timeout_s, false);
	if (fd == RC_INVALID_SOCK) {
		blog(LOG_WARNING, "[remote-camera] 连不上 %s:%d", host, port);
		return;
	}

	char req[8192];
	int n = snprintf(req, sizeof(req),
			 "GET %s HTTP/1.0\r\n"
			 "Host: %s:%d\r\n"
			 "User-Agent: obs-remote-camera/1.0\r\n"
			 "Accept: */*\r\n"
			 "%s"
			 "Connection: close\r\n\r\n",
			 path, host, port, rc_manifest_header());
	if (send(fd, req, (size_t)n, RC_SEND_FLAGS) != n) {
		blog(LOG_WARNING, "[remote-camera] 发送 HTTP 请求失败");
		if (rc_untrack_fd(ctx, fd, false)) RC_CLOSE(fd);
		return;
	}

	blog(LOG_INFO, "[remote-camera] 已连接 http://%s:%d%s", host, port, path);

	size_t cap = 1 << 20, len = 0;
	uint8_t *buf = (uint8_t *)malloc(cap);
	if (!buf) {
		if (rc_untrack_fd(ctx, fd, false)) RC_CLOSE(fd);
		return;
	}

	uint64_t stat_t0 = os_gettime_ns();
	size_t stat_bytes = 0;
	uint64_t stat_frames = ctx->frames;

	while (ctx->running && ctx->active && ctx->gen == gen) {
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

		rc_ssize_t r = recv(fd, buf + len, cap - len, 0);
		if (r <= 0) {
			if (r < 0 && (RC_LASTERR() == RC_EWOULDBLOCK))
				blog(LOG_WARNING, "[remote-camera] 读超时 %ds，重连",
				     ctx->timeout_s);
			break;
		}
		len += (size_t)r;

		rc_drain_jpegs(ctx, buf, &len, ctx->scale_denom);

		/* 每秒一行取流速率：区分「服务端发得慢」还是「本地解码慢」 */
		stat_bytes += (size_t)r;
		uint64_t now = os_gettime_ns();
		if (now - stat_t0 >= 1000000000ULL) {
			uint64_t fr = ctx->frames - stat_frames;
			double dec_ms = ctx->dec_cnt
						? (double)ctx->dec_ns /
							  (double)ctx->dec_cnt / 1e6
						: 0.0;
			ctx->dec_ns = 0;
			ctx->dec_cnt = 0;
			blog(LOG_INFO,
			     "[remote-camera][STAT] %.1fs 读到 %.1f KB / %llu 帧（%.1f fps），解码 %.1f ms/帧，残余缓冲 %zu KB",
			     (double)(now - stat_t0) / 1e9,
			     (double)stat_bytes / 1024.0,
			     (unsigned long long)fr,
			     (double)fr * 1e9 / (double)(now - stat_t0), dec_ms,
			     len / 1024);
			stat_t0 = now;
			stat_bytes = 0;
			stat_frames = ctx->frames;
		}
	}

	free(buf);
	if (rc_untrack_fd(ctx, fd, false)) RC_CLOSE(fd);
}

/* 裸 TCP 长度前缀模式：[4 字节大端长度][JPEG] */
static void rc_run_tcp(struct rc_data *ctx, const char *host, int port,
		       uint32_t gen)
{
	rc_sock_t fd = rc_connect(ctx, host, port, ctx->timeout_s, false);
	if (fd == RC_INVALID_SOCK) {
		blog(LOG_WARNING, "[remote-camera] 连不上 %s:%d", host, port);
		return;
	}

	blog(LOG_INFO, "[remote-camera] 已连接 tcp://%s:%d", host, port);

	uint8_t *payload = NULL;
	size_t payload_cap = 0;

	while (ctx->running && ctx->active && ctx->gen == gen) {
		uint8_t hdr[4];
		size_t got = 0;
		while (got < 4 && ctx->running && ctx->active && ctx->gen == gen) {
			rc_ssize_t r = recv(fd, hdr + got, 4 - got, 0);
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
		while (off < need && ctx->running && ctx->active && ctx->gen == gen) {
			rc_ssize_t r = recv(fd, payload + off, need - off, 0);
			if (r <= 0)
				goto done;
			off += (size_t)r;
		}

		ctx->bytes += flen;
		rc_push_jpeg(ctx, payload, flen, ctx->scale_denom);
	}

done:
	free(payload);
	if (rc_untrack_fd(ctx, fd, false)) RC_CLOSE(fd);
}

/* ---------------- 服务端日志转发 ---------------- */

/*
 * 主动连服务端的 /api/log/stream（纯文本长连接），逐行转发：
 *   - 写进 OBS 日志（blog）
 *   - 同时写 stderr，OBS 从终端启动时直接滚在 Termux 里
 * 断线后每 3 秒重连一次，直到源被关闭。
 */
static bool rc_is_error_line(const char *s)
{
	static const char *kw[] = {
		"报错", "异常", "错误", "失败", "崩溃", "看门狗", "重开采集",
		"无新帧", "ERROR", "Error", "Exception", "exception", "failed",
		"FAIL", " E/", " W/"
	};
	for (size_t i = 0; i < sizeof(kw) / sizeof(kw[0]); i++)
		if (strstr(s, kw[i]))
			return true;
	return false;
}

/* 可被 running/log_wanted 打断的等待：销毁时不必干等满 3 秒 */
static void rc_nap_log(struct rc_data *ctx, int ms)
{
	int step = 100;
	for (int t = 0; t < ms && ctx->running && ctx->log_wanted; t += step)
		os_sleep_ms(step);
}

static void *rc_log_thread(void *param)
{
	struct rc_data *ctx = (struct rc_data *)param;
	char line[1024];
	size_t linelen = 0;
	char last_ts[24] = "";

	while (ctx->running) {
		if (!ctx->log_wanted) {
			/* 这里不能用 rc_nap_log：它一进来就发现 log_wanted=false 直接返回，
			   会变成 100% CPU 的空转。未开启时老老实实睡 100ms。 */
			os_sleep_ms(100);
			continue;
		}
		bool is_http = true;
		char host[256] = {0};
		char path[256] = {0};
		char url[512];
		int port = 0;

		pthread_mutex_lock(&ctx->lock);
		snprintf(url, sizeof(url), "%s", ctx->url);
		pthread_mutex_unlock(&ctx->lock);

		if (rc_parse_url(url, &is_http, host, sizeof(host), &port, path,
				 sizeof(path)) != 0 ||
		    !is_http || port <= 0) {
			rc_nap_log(ctx, 3000);
			continue;
		}

		rc_sock_t fd = rc_connect(ctx, host, port, 5, true);
		if (fd == RC_INVALID_SOCK) {
			rc_nap_log(ctx, 3000);
			continue;
		}
		rc_set_recv_timeout(fd, 30); /* 服务端只在有日志时才发数据，超时太短会一直重连 */

		const char req[] = "GET /api/log/stream HTTP/1.1\r\n"
				   "Host: camstream\r\n"
				   "Accept: text/plain\r\n"
				   "Connection: close\r\n\r\n";
		if (send(fd, req, sizeof(req) - 1, RC_SEND_FLAGS) <= 0) {
			if (rc_untrack_fd(ctx, fd, true)) RC_CLOSE(fd);
			rc_nap_log(ctx, 3000);
			continue;
		}

		blog(LOG_INFO, "[remote-camera] 日志流已连上 %s:%d", host, port);

		bool in_header = true;
		int nl = 0;
		linelen = 0;

		char buf[4096];
		while (ctx->running && ctx->log_wanted) {
			rc_ssize_t n = recv(fd, buf, sizeof(buf), 0);
			if (n <= 0)
				break;
			for (rc_ssize_t i = 0; i < n; i++) {
				char c = buf[i];
				if (in_header) {
					if (c == '\n') {
						if (++nl >= 2) {
							in_header = false;
							nl = 0;
						}
					} else if (c != '\r') {
						nl = 0;
					}
					continue;
				}
				if (c == '\n') {
					line[linelen] = '\0';
					if (linelen > 0) {
						bool dup = false;
						if (linelen >= 18 && line[2] == '-' &&
						    line[5] == ' ' && line[8] == ':') {
							char ts[24];
							memset(ts, 0, sizeof(ts));
							memcpy(ts, line, 18);
							if (last_ts[0] &&
							    strcmp(ts, last_ts) <= 0)
								dup = true;
							else
								memcpy(last_ts, ts, 19);
						}
						if (!dup && (!ctx->log_err_only ||
							     rc_is_error_line(line))) {
							blog(LOG_INFO,
							     "[camstream] %s", line);
							fprintf(stderr,
								"[camstream] %s\n",
								line);
						}
					}
					linelen = 0;
				} else if (c != '\r' &&
					   linelen < sizeof(line) - 1) {
					line[linelen++] = c;
				}
			}
		}

		if (rc_untrack_fd(ctx, fd, true)) RC_CLOSE(fd);
		if (ctx->running && ctx->log_wanted)
			blog(LOG_DEBUG, "[remote-camera] 日志流断开，1 秒后重连");
		rc_nap_log(ctx, 1000);
	}
	blog(LOG_INFO, "[remote-camera] 日志线程退出");
	rc_release(ctx);
	return NULL;
}

static void *rc_thread(void *param)
{
	struct rc_data *ctx = (struct rc_data *)param;

	while (ctx->running) {
		if (!ctx->active) {
			os_sleep_ms(100);
			continue;
		}

		char url[512];
		uint32_t gen;
		pthread_mutex_lock(&ctx->lock);
		snprintf(url, sizeof(url), "%s", ctx->url);
		gen = ctx->gen;
		pthread_mutex_unlock(&ctx->lock);

		if (url[0]) {
			bool is_http = true;
			char host[300], path[256];
			int port = 0;

			if (rc_parse_url(url, &is_http, host, sizeof(host), &port,
					 path, sizeof(path)) == 0) {
				if (is_http)
					rc_run_http(ctx, host, port, path, gen);
				else
					rc_run_tcp(ctx, host, port, gen);
			} else {
				blog(LOG_ERROR, "[remote-camera] 地址无效：%s", url);
			}
		}

		/* url 变了就跳过退避，立刻用新地址重连 */
		if (ctx->gen != gen)
			continue;

		/* 2 秒退避，避免服务端没起来时刷屏（可被 active/running 打断） */
		for (int i = 0; i < 20 && ctx->running && ctx->active; i++)
			os_sleep_ms(100);
	}

	blog(LOG_INFO, "[remote-camera] 取流线程退出");
	rc_release(ctx);
	return NULL;
}

/* 常驻线程：只在 create 时创建、destroy 时回收。
   activate/deactivate/update 一律只改标志位并把阻塞的 socket 打断，
   绝不在 UI 线程里 pthread_join —— 那是前面几轮卡死的共同根因。 */
static void rc_thread_ensure(struct rc_data *ctx)
{
	if (ctx->thread_valid || ctx->doomed)
		return;
	ctx->running = true;
	rc_retain(ctx);
	if (pthread_create(&ctx->thread, NULL, rc_thread, ctx) == 0) {
		ctx->thread_valid = true;
		blog(LOG_INFO, "[remote-camera] 取流线程已创建 url=%s", ctx->url);
	} else {
		rc_release(ctx);
		blog(LOG_ERROR, "[remote-camera] 取流线程创建失败");
	}
}

/* 让线程立刻回到主循环重读 url（不 join） */
static void rc_thread_resync(struct rc_data *ctx)
{
	rc_thread_ensure(ctx);
	rc_kill_fd(ctx, false);
	blog(LOG_INFO, "[remote-camera][UI] deactivate 出");
}

/* ---------------- obs 接口 ---------------- */

struct rc_tr_entry {
	const char *zh, *en, *ru, *fr, *ja, *de, *es, *pt;
};

/* 全部界面文案：中 / 英 / 俄 / 法 / 日 / 德 / 西 / 葡 */
static const struct rc_tr_entry RC_TR_TAB[] = {
	{"服务端地址（http://ip:8080/video 或 tcp://ip:9000）",
	 "Server URL (http://ip:8080/video or tcp://ip:9000)",
	 "Адрес сервера (http://ip:8080/video или tcp://ip:9000)",
	 "Adresse du serveur (http://ip:8080/video ou tcp://ip:9000)",
	 "サーバー URL（http://ip:8080/video または tcp://ip:9000）",
	 "Server-URL (http://ip:8080/video oder tcp://ip:9000)",
	 "Dirección del servidor (http://ip:8080/video o tcp://ip:9000)",
	 "Endereço do servidor (http://ip:8080/video ou tcp://ip:9000)"},
	{"主动抓服务端日志（/api/log/stream）→ 打到 OBS 日志和 Termux 终端",
	 "Pull server log (/api/log/stream) → OBS log and terminal",
	 "Тянуть журнал сервера (/api/log/stream) → в журнал OBS и терминал",
	 "Récupérer le journal du serveur (/api/log/stream) → journal OBS et terminal",
	 "サーバーログを取得（/api/log/stream）→ OBS ログとターミナルへ",
	 "Server-Log abrufen (/api/log/stream) → OBS-Log und Terminal",
	 "Traer el registro del servidor (/api/log/stream) → registro de OBS y terminal",
	 "Puxar o log do servidor (/api/log/stream) → log do OBS e terminal"},
	{"只输出错误（过滤掉状态类日志，只看报错/异常/失败/看门狗）",
	 "Errors only (drop status lines, keep errors/exceptions/watchdog)",
	 "Только ошибки (без статусных строк: ошибки/исключения/сбои/вотчдог)",
	 "Erreurs uniquement (sans les lignes d’état : erreurs/exceptions/échecs/watchdog)",
	 "エラーのみ（状態行を除外し、エラー/例外/失敗/ウォッチドッグだけ表示）",
	 "Nur Fehler (Statuszeilen ausblenden, nur Fehler/Ausnahmen/Abstürze/Watchdog)",
	 "Solo errores (oculta líneas de estado; errores/excepciones/fallos/watchdog)",
	 "Só erros (oculta linhas de status; erros/exceções/falhas/watchdog)"},
	{"解码缩放",
	 "Decode scale",
	 "Масштаб декодирования",
	 "Échelle de décodage",
	 "デコード倍率",
	 "Dekodier-Skalierung",
	 "Escala de decodificación",
	 "Escala de decodificação"},
	{"1/1（原尺寸，最清晰也最吃 CPU）",
	 "1/1 (native, sharpest, heaviest)",
	 "1/1 (нативно, чётче всего и тяжелее для CPU)",
	 "1/1 (native, la plus nette et la plus lourde)",
	 "1/1（原寸・最も精細／最も CPU 負荷大）",
	 "1/1 (nativ, schärfste und CPU-lastigste)",
	 "1/1 (nativa, la más nítida y la que más CPU consume)",
	 "1/1 (nativa, mais nítida e mais pesada)"},
	{"1/2（推荐）",
	 "1/2 (recommended)",
	 "1/2 (рекомендуется)",
	 "1/2 (recommandé)",
	 "1/2（推奨）",
	 "1/2 (empfohlen)",
	 "1/2 (recomendado)",
	 "1/2 (recomendado)"},
	{"1/4（省 CPU）",
	 "1/4 (lighter CPU)",
	 "1/4 (легче для CPU)",
	 "1/4 (plus léger pour le CPU)",
	 "1/4（CPU 負荷を抑える）",
	 "1/4 (weniger CPU)",
	 "1/4 (menos CPU)",
	 "1/4 (menos CPU)"},
	{"1/8（最省）",
	 "1/8 (lightest)",
	 "1/8 (самый лёгкий)",
	 "1/8 (le plus léger)",
	 "1/8（最も軽い）",
	 "1/8 (leichteste)",
	 "1/8 (la más ligera)",
	 "1/8 (mais leve)"},
	{"读超时（秒）",
	 "Read timeout (s)",
	 "Тайм-аут чтения (с)",
	 "Délai de lecture (s)",
	 "読み取りタイムアウト（秒）",
	 "Lese-Timeout (s)",
	 "Tiempo de espera de lectura (s)",
	 "Tempo limite de leitura (s)"},
	{"服务端：摄像头",
	 "Server: camera",
	 "Сервер: камера",
	 "Serveur : caméra",
	 "サーバー：カメラ",
	 "Server: Kamera",
	 "Servidor: cámara",
	 "Servidor: câmera"},
	{"后摄（id 0）",
	 "Back (id 0)",
	 "Задняя (id 0)",
	 "Arrière (id 0)",
	 "背面（id 0）",
	 "Hinten (id 0)",
	 "Trasera (id 0)",
	 "Traseira (id 0)"},
	{"前摄（id 1）",
	 "Front (id 1)",
	 "Передняя (id 1)",
	 "Avant (id 1)",
	 "前面（id 1）",
	 "Vorne (id 1)",
	 "Delantera (id 1)",
	 "Frontal (id 1)"},
	{"服务端：分辨率",
	 "Server: resolution",
	 "Сервер: разрешение",
	 "Serveur : résolution",
	 "サーバー：解像度",
	 "Server: Auflösung",
	 "Servidor: resolución",
	 "Servidor: resolução"},
	{"最高（max）",
	 "Max",
	 "Максимум (max)",
	 "Max",
	 "最大（max）",
	 "Maximum (max)",
	 "Máx.",
	 "Máx."},
	{"服务端：JPEG 质量",
	 "Server: JPEG quality",
	 "Сервер: качество JPEG",
	 "Serveur : qualité JPEG",
	 "サーバー：JPEG 品質",
	 "Server: JPEG-Qualität",
	 "Servidor: calidad JPEG",
	 "Servidor: qualidade JPEG"},
	{"服务端：采集模式",
	 "Server: capture mode",
	 "Сервер: режим захвата",
	 "Serveur : mode de capture",
	 "サーバー：撮影モード",
	 "Server: Aufnahmemodus",
	 "Servidor: modo de captura",
	 "Servidor: modo de captura"},
	{"yuv（App 内转码，稳）",
	 "yuv (in-app transcode, stable)",
	 "yuv (перекодирование в приложении, стабильно)",
	 "yuv (transcodage dans l’app, stable)",
	 "yuv（アプリ内で変換・安定）",
	 "yuv (Transkodierung in der App, stabil)",
	 "yuv (transcodificación en la app, estable)",
	 "yuv (transcodificação no app, estável)"},
	{"jpeg（HAL 直出，部分机型会崩）",
	 "jpeg (direct HAL, may crash on some phones)",
	 "jpeg (напрямую из HAL, на части телефонов падает)",
	 "jpeg (direct du HAL, plante sur certains téléphones)",
	 "jpeg（HAL 直接・一部機種で落ちる）",
	 "jpeg (direkt aus HAL, stürzt auf manchen Geräten ab)",
	 "jpeg (directo del HAL, puede fallar en algunos móviles)",
	 "jpeg (direto do HAL, pode travar em alguns aparelhos)"},
	{"服务端：帧率上限",
	 "Server: FPS limit",
	 "Сервер: предел кадр/с",
	 "Serveur : limite i/s",
	 "サーバー：fps 上限",
	 "Server: FPS-Limit",
	 "Servidor: límite de FPS",
	 "Servidor: limite de FPS"},
	{"服务端：画面方向",
	 "Server: rotation",
	 "Сервер: ориентация",
	 "Serveur : orientation",
	 "サーバー：向き",
	 "Server: Ausrichtung",
	 "Servidor: orientación",
	 "Servidor: orientação"},
	{"自动（按传感器）",
	 "Auto (sensor)",
	 "Авто (по датчику)",
	 "Auto (capteur)",
	 "自動（センサー）",
	 "Auto (Sensor)",
	 "Auto (sensor)",
	 "Auto (sensor)"},
	{"90° 顺时针",
	 "90° clockwise",
	 "90° по часовой",
	 "90° horaire",
	 "90° 時計回り",
	 "90° im Uhrzeigersinn",
	 "90° horario",
	 "90° horário"},
	{"270° 顺时针",
	 "270° clockwise",
	 "270° по часовой",
	 "270° horaire",
	 "270° 時計回り",
	 "270° im Uhrzeigersinn",
	 "270° horario",
	 "270° horário"},
	{"保持不变",
	 "Keep unchanged",
	 "Не менять",
	 "Inchangé",
	 "変更しない",
	 "Unverändert",
	 "Sin cambios",
	 "Manter"},
	{"Camera Streaming Service · 作者：沈诗淳（xxjsynjd）\ngithub.com/xxjsynjd/CamStream",
	 "Camera Streaming Service · by 沈诗淳 (xxjsynjd)\ngithub.com/xxjsynjd/CamStream",
	 "Camera Streaming Service · автор: 沈诗淳 (xxjsynjd)\ngithub.com/xxjsynjd/CamStream",
	 "Camera Streaming Service · par 沈诗淳 (xxjsynjd)\ngithub.com/xxjsynjd/CamStream",
	 "Camera Streaming Service · 作者：沈诗淳（xxjsynjd）\ngithub.com/xxjsynjd/CamStream",
	 "Camera Streaming Service · von 沈诗淳 (xxjsynjd)\ngithub.com/xxjsynjd/CamStream",
	 "Camera Streaming Service · por 沈诗淳 (xxjsynjd)\ngithub.com/xxjsynjd/CamStream",
	 "Camera Streaming Service · por 沈诗淳 (xxjsynjd)\ngithub.com/xxjsynjd/CamStream"},
	{"http:// 走 MJPEG（兼容 IP Webcam / mjpg-streamer）；tcp:// 走 [4字节长度][JPEG] 裸帧。下面几项直接调服务端的 /api/config，改完服务端会重启采集，画面断一两秒后自动重连。",
	 "http:// streams MJPEG (works with IP Webcam / mjpg-streamer); tcp:// streams [4-byte length][JPEG] raw frames. The items below post to the server's /api/config; the server restarts capture and the feed reconnects in a second or two.",
	 "http:// — MJPEG (совместимо с IP Webcam / mjpg-streamer); tcp:// — сырые кадры [4 байта длины][JPEG]. Пункты ниже пишут в /api/config сервера; сервер перезапускает захват, поток переподключается через секунду-две.",
	 "http:// diffuse du MJPEG (compatible IP Webcam / mjpg-streamer) ; tcp:// diffuse des images brutes [4 octets de longueur][JPEG]. Les réglages ci-dessous écrivent dans /api/config du serveur ; le serveur relance la capture et le flux se reconnecte en une ou deux secondes.",
	 "http:// は MJPEG（IP Webcam / mjpg-streamer 互換）、tcp:// は [4 バイト長][JPEG] の生フレーム。以下の項目はサーバーの /api/config を直接叩きます。変更後サーバーが撮影を再起動し、1〜2 秒で自動再接続します。",
	 "http:// nutzt MJPEG (kompatibel zu IP Webcam / mjpg-streamer); tcp:// nutzt rohe Frames als [4-Byte-Länge][JPEG]. Die Einträge unten schreiben in /api/config des Servers; der Server startet die Aufnahme neu, der Stream verbindet sich nach ein bis zwei Sekunden wieder.",
	 "http:// transmite MJPEG (compatible con IP Webcam / mjpg-streamer); tcp:// transmite fotogramas crudos [4 bytes de longitud][JPEG]. Los ajustes de abajo escriben en /api/config del servidor; el servidor reinicia la captura y el flujo se reconecta en uno o dos segundos.",
	 "http:// envia MJPEG (compatível com IP Webcam / mjpg-streamer); tcp:// envia quadros crus [4 bytes de tamanho][JPEG]. Os itens abaixo gravam em /api/config do servidor; o servidor reinicia a captura e o fluxo reconecta em um ou dois segundos."},
	{"Camera Streaming Service — OBS 摄像头拉流源（MJPEG over HTTP / 长度前缀 TCP）",
	 "Camera Streaming Service — OBS camera source (MJPEG over HTTP / length-prefixed TCP)",
	 "Camera Streaming Service — источник камеры для OBS (MJPEG over HTTP / TCP с префиксом длины)",
	 "Camera Streaming Service — source caméra pour OBS (MJPEG sur HTTP / TCP avec préfixe de longueur)",
	 "Camera Streaming Service — OBS 用カメラ取り込みソース（MJPEG over HTTP / 長さ前置 TCP）",
	 "Camera Streaming Service — OBS-Kameraquelle (MJPEG über HTTP / längenpräfixiertes TCP)",
	 "Camera Streaming Service — fuente de cámara para OBS (MJPEG por HTTP / TCP con prefijo de longitud)",
	 "Camera Streaming Service — fonte de câmera para OBS (MJPEG via HTTP / TCP com prefixo de tamanho)"},
};

/* 界面语言索引：0 中文 1 英文 2 俄文 3 法文 4 日文 5 德文 6 西文 7 葡文 */
static int rc_lang(void)
{
	const char *loc = obs_get_locale();
	if (!loc || !loc[0])
		loc = getenv("LANG");
	if (!loc || !loc[0])
		return 1;
	if (!strncmp(loc, "zh", 2)) return 0;
	if (!strncmp(loc, "ru", 2)) return 2;
	if (!strncmp(loc, "fr", 2)) return 3;
	if (!strncmp(loc, "ja", 2)) return 4;
	if (!strncmp(loc, "de", 2)) return 5;
	if (!strncmp(loc, "es", 2)) return 6;
	if (!strncmp(loc, "pt", 2)) return 7;
	return 1;
}

/* 按中文原文查表，取当前语言；查不到就原样返回中文。 */
static const char *rc_tr(const char *zh)
{
	int i = rc_lang();
	int n = (int)(sizeof(RC_TR_TAB) / sizeof(RC_TR_TAB[0]));
	for (int k = 0; k < n; k++) {
		if (strcmp(RC_TR_TAB[k].zh, zh) != 0)
			continue;
		const char *s = RC_TR_TAB[k].en;
		switch (i) {
		case 0: s = RC_TR_TAB[k].zh; break;
		case 2: s = RC_TR_TAB[k].ru; break;
		case 3: s = RC_TR_TAB[k].fr; break;
		case 4: s = RC_TR_TAB[k].ja; break;
		case 5: s = RC_TR_TAB[k].de; break;
		case 6: s = RC_TR_TAB[k].es; break;
		case 7: s = RC_TR_TAB[k].pt; break;
		}
		if (!s || !s[0]) s = RC_TR_TAB[k].en;
		return s;
	}
	return zh;
}

static const char *rc_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return "Camera Streaming Service";
}

static void *rc_create(obs_data_t *settings, obs_source_t *source)
{
	blog(LOG_INFO, "[remote-camera][UI] create 进");
	struct rc_data *ctx = (struct rc_data *)bzalloc(sizeof(*ctx));
	ctx->source = source;
	pthread_mutex_init(&ctx->lock, NULL);
	pthread_mutex_init(&ctx->sock_lock, NULL);
	pthread_mutex_init(&ctx->ref_lock, NULL);
	ctx->refs = 1; /* 源自己这一份 */
	ctx->cur_fd = RC_INVALID_SOCK;
	ctx->cur_log_fd = RC_INVALID_SOCK;
	ctx->scale_denom = 2;
	ctx->timeout_s = 5;

	/* create 阶段 source 还没绑定到 ctx，obs_source_update 会空转，
	   所以这里先把 url 读进来，日志开关也在这里拉起 */
	const char *u0 = obs_data_get_string(settings, "url");
	if (u0)
		snprintf(ctx->url, sizeof(ctx->url), "%s", u0);
	/* create 阶段 update 是空转的，开关必须在这里先读一次 */
	ctx->log_err_only = obs_data_get_bool(settings, "log_err_only");
	blog(LOG_INFO, "[remote-camera] create 诊断: url=%s log_feed=%d",
	     ctx->url, (int)obs_data_get_bool(settings, "log_feed"));
	/* 两个线程都在这里一次性创建、常驻到 destroy；是否真正连流由
	   active / log_wanted 决定，所以属性变更时不需要停线程、不需要 join。 */
	ctx->log_wanted = obs_data_get_bool(settings, "log_feed");
	ctx->running = true;
	rc_thread_ensure(ctx);
	rc_retain(ctx);
	if (pthread_create(&ctx->log_thread, NULL, rc_log_thread, ctx) == 0) {
		ctx->log_thread_valid = true;
		if (ctx->log_wanted)
			blog(LOG_INFO, "[remote-camera] 已开启服务端日志转发");
	} else {
		rc_release(ctx);
		blog(LOG_ERROR, "[remote-camera] 日志线程创建失败");
	}

	obs_source_update(source, settings);
	blog(LOG_INFO, "[remote-camera][UI] create 出");
	return ctx;
}

static void rc_destroy(void *data)
{
	blog(LOG_INFO, "[remote-camera][UI] destroy 进");
	struct rc_data *ctx = (struct rc_data *)data;

	/* 不 join。先停标志、打断阻塞点、把 source 摘掉，然后放掉源这一份引用。
	   线程若还卡在 getaddrinfo/select 里，它自己会带着引用退场；
	   最后放完引用的人负责 free —— UI 线程在这里是毫秒级返回的。 */
	ctx->log_wanted = false;
	ctx->active = false;
	ctx->running = false;
	rc_kill_fd(ctx, true);
	rc_kill_fd(ctx, false);

	pthread_mutex_lock(&ctx->lock);
	ctx->doomed = true;
	ctx->source = NULL;
	pthread_mutex_unlock(&ctx->lock);

	rc_release(ctx);
	blog(LOG_INFO, "[remote-camera][UI] destroy 出");
}

static void rc_update(void *data, obs_data_t *settings)
{
	blog(LOG_INFO, "[remote-camera][UI] update 进");
	struct rc_data *ctx = (struct rc_data *)data;
	const char *url = obs_data_get_string(settings, "url");
	const char *scale = obs_data_get_string(settings, "scale");
	int timeout_s = (int)obs_data_get_int(settings, "timeout");

	char old_url[512], new_url[512];
	pthread_mutex_lock(&ctx->lock);
	snprintf(old_url, sizeof(old_url), "%s", ctx->url);
	snprintf(ctx->url, sizeof(ctx->url), "%s", url ? url : "");
	ctx->timeout_s = timeout_s > 0 ? timeout_s : 5;
	if (strcmp(old_url, ctx->url) != 0)
		ctx->gen++;   /* 线程看到代数变化会重连 */
	if (!scale || strcmp(scale, "1") == 0)
		ctx->scale_denom = 1;
	else if (strcmp(scale, "4") == 0)
		ctx->scale_denom = 4;
	else if (strcmp(scale, "8") == 0)
		ctx->scale_denom = 8;
	else
		ctx->scale_denom = 2;
	snprintf(new_url, sizeof(new_url), "%s", ctx->url);
	pthread_mutex_unlock(&ctx->lock);

	/* 线程是常驻的，这里只改标志：
	   - 地址变了 → gen++ 并打断当前连接，线程自己用新地址重连
	   - 显示中 → active=true
	   - 日志开关变了 → log_wanted 跟着变，并打断日志流
	   全程没有一个 pthread_join，UI 线程不会再被拖住。 */
	bool url_changed = strcmp(old_url, new_url) != 0;

	rc_thread_ensure(ctx);
	if (obs_source_showing(ctx->source))
		ctx->active = true;
	if (url_changed)
		rc_kill_fd(ctx, false);

	ctx->log_err_only = obs_data_get_bool(settings, "log_err_only");

	bool want_log = obs_data_get_bool(settings, "log_feed");
	if (want_log != ctx->log_wanted) {
		ctx->log_wanted = want_log;
		rc_kill_fd(ctx, true);
		if (want_log)
			blog(LOG_INFO, "[remote-camera] 已开启服务端日志转发");
		else
			blog(LOG_INFO, "[remote-camera] 已关闭服务端日志转发");
	}
	blog(LOG_INFO, "[remote-camera][UI] update 出");
}

/* 显式 save/load：不实现 save 时，属性面板的改动不会被物化到场景 JSON */
static void rc_load(void *data, obs_data_t *settings)
{
	rc_update(data, settings);
}

static void rc_save(void *data, obs_data_t *settings)
{
	struct rc_data *ctx = (struct rc_data *)data;
	if (!ctx)
		return;
	obs_data_set_string(settings, "url", ctx->url);
	obs_data_set_bool(settings, "log_feed", ctx->log_wanted);
	obs_data_set_bool(settings, "log_err_only", ctx->log_err_only);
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
	obs_data_set_default_bool(settings, "log_feed", false);
	obs_data_set_default_bool(settings, "log_err_only", false);
}

static obs_properties_t *rc_get_properties(void *data)
{
	blog(LOG_INFO, "[remote-camera][UI] get_properties 进");
	struct rc_data *ctx = (struct rc_data *)data;
	obs_properties_t *props = obs_properties_create();

	obs_properties_add_text(props, "url",
				rc_tr("服务端地址（http://ip:8080/video 或 tcp://ip:9000）"),
				OBS_TEXT_DEFAULT);

	obs_properties_add_bool(
		props, "log_feed",
		rc_tr("主动抓服务端日志（/api/log/stream）→ 打到 OBS 日志和 Termux 终端"));

	obs_properties_add_bool(
		props, "log_err_only",
		rc_tr("只输出错误（过滤掉状态类日志，只看报错/异常/失败/看门狗）"));

	obs_property_t *scale = obs_properties_add_list(
		props, "scale", rc_tr("解码缩放"),
		OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(scale,
				     rc_tr("1/1（原尺寸，最清晰也最吃 CPU）"), "1");
	obs_property_list_add_string(scale, rc_tr("1/2（推荐）"), "2");
	obs_property_list_add_string(scale, rc_tr("1/4（省 CPU）"), "4");
	obs_property_list_add_string(scale, rc_tr("1/8（最省）"), "8");

	obs_properties_add_int(props, "timeout", rc_tr("读超时（秒）"), 1, 30, 1);

	obs_property_t *cam = rc_add_cfg_list(props, "cfg_cam",
					      rc_tr("服务端：摄像头"));
	/* 打开属性页时按当前地址同步读一次设备列表（含 USB 外接相机） */
	rc_fill_cam_list(ctx ? ctx->url : "", cam, 1);
	obs_properties_add_button(props, "cfg_cam_refresh",
				  rc_tr("重新读取服务端设备列表"),
				  rc_on_refresh_cam);

	obs_property_t *preset = rc_add_cfg_list(
		props, "cfg_preset", rc_tr("服务端：分辨率"));
	obs_property_list_add_string(preset, "480p", "480p");
	obs_property_list_add_string(preset, "720p", "720p");
	obs_property_list_add_string(preset, "1080p", "1080p");
	obs_property_list_add_string(preset, rc_tr("最高（max）"), "max");

	obs_property_t *quality = rc_add_cfg_list(
		props, "cfg_quality", rc_tr("服务端：JPEG 质量"));
	obs_property_list_add_string(quality, "50", "50");
	obs_property_list_add_string(quality, "60", "60");
	obs_property_list_add_string(quality, "70", "70");
	obs_property_list_add_string(quality, "80", "80");
	obs_property_list_add_string(quality, "90", "90");
	obs_property_list_add_string(quality, "100", "100");

	obs_property_t *mode = rc_add_cfg_list(props, "cfg_mode",
					       rc_tr("服务端：采集模式"));
	obs_property_list_add_string(mode, rc_tr("yuv（App 内转码，稳）"), "yuv");
	obs_property_list_add_string(mode, rc_tr("jpeg（HAL 直出，部分机型会崩）"), "jpeg");

	obs_property_t *fps = rc_add_cfg_list(props, "cfg_fps",
					      rc_tr("服务端：帧率上限"));
	obs_property_list_add_string(fps, "5 fps", "5");
	obs_property_list_add_string(fps, "10 fps", "10");
	obs_property_list_add_string(fps, "15 fps", "15");
	obs_property_list_add_string(fps, "20 fps", "20");
	obs_property_list_add_string(fps, "30 fps", "30");

	obs_property_t *rot = rc_add_cfg_list(props, "cfg_rot",
					      rc_tr("服务端：画面方向"));
	obs_property_list_add_string(rot, rc_tr("自动（按传感器）"), "auto");
	obs_property_list_add_string(rot, "0°", "0");
	obs_property_list_add_string(rot, rc_tr("90° 顺时针"), "90");
	obs_property_list_add_string(rot, "180°", "180");
	obs_property_list_add_string(rot, rc_tr("270° 顺时针"), "270");

	obs_properties_add_text(
		props, "about_author",
		rc_tr("Camera Streaming Service · 作者：沈诗淳（xxjsynjd）\n"
		      "github.com/xxjsynjd/CamStream"),
		OBS_TEXT_INFO);

	obs_properties_add_text(
		props, "hint",
		rc_tr("http:// 走 MJPEG（兼容 IP Webcam / mjpg-streamer）；"
		      "tcp:// 走 [4字节长度][JPEG] 裸帧。"
		      "下面几项直接调服务端的 /api/config，改完服务端会重启采集，"
		      "画面断一两秒后自动重连。"),
		OBS_TEXT_INFO);

	blog(LOG_INFO, "[remote-camera][UI] get_properties 出");
	return props;
}

static void rc_activate(void *data)
{
	blog(LOG_INFO, "[remote-camera][UI] activate 进");
	struct rc_data *ctx = (struct rc_data *)data;
	ctx->active = true;
	rc_thread_resync(ctx);
	/* 日志线程若被关过，重新开时立刻连上 */
	if (ctx->log_thread_valid && ctx->log_wanted)
		rc_kill_fd(ctx, true);
	blog(LOG_INFO, "[remote-camera][UI] activate 出");
}

static void rc_deactivate(void *data)
{
	blog(LOG_INFO, "[remote-camera][UI] deactivate 进");
	struct rc_data *ctx = (struct rc_data *)data;
	ctx->active = false;
	/* 不 join：只把阻塞中的 socket 打断，线程自己回到主循环等待 */
	rc_kill_fd(ctx, false);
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
	.save = rc_save,
	.load = rc_load,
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
#ifdef _WIN32
	WSADATA wsa;
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
		blog(LOG_ERROR, "[remote-camera] WSAStartup 失败");
		return false;
	}
#endif
	obs_register_source(&remote_camera_source);
	blog(LOG_INFO, "[remote-camera] 插件加载完成，源 ID: %s", RC_ID);
	return true;
}

const char *obs_module_name(void)
{
	return "Camera Streaming Service";
}

const char *obs_module_author(void)
{
	return "沈诗淳（xxjsynjd）";
}

const char *obs_module_description(void)
{
	return rc_tr("Camera Streaming Service — OBS 摄像头拉流源（MJPEG over HTTP / 长度前缀 TCP）");
}
