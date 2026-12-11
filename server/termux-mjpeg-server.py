#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Termux 端 MJPEG 服务端：把本机摄像头变成一个 http://ip:8080/video 的视频流。

在手机上跑（不是平板）：
    pkg install python termux-api
    python termux-mjpeg-server.py            # 后摄
    CAM_ID=1 PORT=8080 python termux-mjpeg-server.py   # 前摄

然后在 OBS 里加「远端摄像头（网络取流）」，地址填：
    http://<手机IP>:8080/video

注意：termux-camera-photo 单张要 1.6~1.9 秒，所以帧率上限约 0.5fps。
这是 API 本身的限制，不是脚本的问题。
"""

import os
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

CAM_ID = os.environ.get("CAM_ID", "0")
PORT = int(os.environ.get("PORT", "8080"))
PREFIX = os.environ.get("PREFIX", "/data/data/com.termux/files/usr")
TMP = os.path.join(PREFIX, "tmp", "mjpeg_frame.jpg")

_lock = threading.Lock()
_latest = {"data": None, "ts": 0.0}


def grab_loop():
    """后台不停抓帧，永远保留最新一张"""
    while True:
        try:
            subprocess.run(
                ["termux-camera-photo", "-c", CAM_ID, TMP],
                check=True,
                capture_output=True,
                timeout=10,
            )
            with open(TMP, "rb") as f:
                data = f.read()
            if len(data) > 1024:
                with _lock:
                    _latest["data"] = data
                    _latest["ts"] = time.time()
        except Exception as e:  # noqa: BLE001
            print("[grab] 拍照失败：%s" % e, flush=True)
        time.sleep(0.2)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, fmt, *args):
        pass

    def do_GET(self):
        if self.path.rstrip("/") not in ("/video", "/stream", "/"):
            self.send_error(404)
            return

        self.send_response(200)
        self.send_header("Content-Type",
                         "multipart/x-mixed-replace; boundary=frame")
        self.send_header("Cache-Control", "no-store")
        self.end_headers()

        last_ts = 0.0
        try:
            while True:
                with _lock:
                    data = _latest["data"]
                    ts = _latest["ts"]
                if data is None or ts == last_ts:
                    time.sleep(0.05)
                    continue
                last_ts = ts
                self.wfile.write(b"--frame\r\n")
                self.wfile.write(b"Content-Type: image/jpeg\r\n")
                self.wfile.write(
                    b"Content-Length: %d\r\n\r\n" % len(data))
                self.wfile.write(data)
                self.wfile.write(b"\r\n")
                self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError):
            print("[serve] 客户端断开", flush=True)


def main():
    threading.Thread(target=grab_loop, daemon=True).start()
    # 等第一帧
    for _ in range(100):
        with _lock:
            if _latest["data"]:
                break
        time.sleep(0.1)

    srv = ThreadingHTTPServer(("0.0.0.0", PORT), Handler)
    print("MJPEG 服务已启动：http://0.0.0.0:%d/video  (cam=%s)"
          % (PORT, CAM_ID), flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        srv.shutdown()
        sys.exit(0)


if __name__ == "__main__":
    main()