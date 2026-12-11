package com.xxjsynjd.remotecam;

import android.content.Context;
import android.util.Log;

import java.io.BufferedReader;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.InetAddress;
import java.net.NetworkInterface;
import java.net.ServerSocket;
import java.net.Socket;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * 管理面 + 数据面合一的 HTTP 服务。
 *
 *   GET /             管理界面（assets/index.html）
 *   GET /video        MJPEG 流（OBS 的「远端摄像头」源就拉这个）
 *   GET /snapshot     单张 JPEG
 *   GET /api/status   运行状态 JSON
 *   GET /api/config   改参数（cam / preset / quality / port）
 */
public class HttpServer {

    private static final String TAG = "CamStream";

    public interface Host {
        byte[] latestFrame();
        long frameSeq();
        String statusJson();
        String applyConfig(String cam, String preset, String quality, String port,
                          String mode, String fps, String rot);
        String logTail(int maxChars);
        Context context();
    }

    private final Host host;
    private final AtomicInteger clients = new AtomicInteger();
    private volatile boolean running;
    private ServerSocket serverSocket;
    private Thread acceptThread;

    public HttpServer(Host host) {
        this.host = host;
    }

    public int clientCount() { return clients.get(); }

    public void start(int port) {
        stop();
        running = true;
        try {
            serverSocket = new ServerSocket(port);
            serverSocket.setReuseAddress(true);
        } catch (Exception e) {
            Log.e(TAG, "监听 " + port + " 失败: " + e);
            running = false;
            return;
        }

        acceptThread = new Thread(new Runnable() {
            @Override
            public void run() {
                while (running) {
                    try {
                        final Socket s = serverSocket.accept();
                        new Thread(new Runnable() {
                            @Override
                            public void run() {
                                handle(s);
                            }
                        }, "http-client").start();
                    } catch (Exception e) {
                        if (running) Log.w(TAG, "accept 异常: " + e);
                    }
                }
            }
        }, "http-accept");
        acceptThread.start();
    }

    public void stop() {
        running = false;
        try {
            if (serverSocket != null) serverSocket.close();
        } catch (Exception ignored) {
        }
        serverSocket = null;
    }

    private void handle(Socket s) {
        clients.incrementAndGet();
        try {
            s.setTcpNoDelay(true);
            InputStream in = s.getInputStream();
            BufferedReader r = new BufferedReader(new InputStreamReader(in, "UTF-8"));
            String line = r.readLine();
            if (line == null) return;
            String[] parts = line.split(" ");
            if (parts.length < 2) return;
            String path = parts[1];

            // 把请求头读掉
            String h;
            while ((h = r.readLine()) != null && h.length() > 0) {
                // skip
            }

            String route = path;
            String query = "";
            int q = path.indexOf('?');
            if (q >= 0) {
                route = path.substring(0, q);
                query = path.substring(q + 1);
            }

            if ("/".equals(route) || "/index.html".equals(route)) {
                byte[] html = readAsset("index.html");
                send(s, "text/html; charset=utf-8", html, false);
            } else if ("/video".equals(route) || "/stream".equals(route)) {
                streamMjpeg(s);
            } else if ("/snapshot".equals(route) || "/shot.jpg".equals(route)) {
                byte[] f = host.latestFrame();
                if (f == null) {
                    send(s, "text/plain", "no frame yet".getBytes("UTF-8"), false);
                } else {
                    send(s, "image/jpeg", f, true);
                }
            } else if ("/api/status".equals(route)) {
                send(s, "application/json; charset=utf-8",
                        host.statusJson().getBytes("UTF-8"), true);
            } else if ("/api/log".equals(route)) {
                send(s, "text/plain; charset=utf-8",
                        host.logTail(24000).getBytes("UTF-8"), true);
            } else if ("/api/config".equals(route)) {
                String cam = param(query, "cam");
                String preset = param(query, "preset");
                String quality = param(query, "quality");
                String port = param(query, "port");
                String mode = param(query, "mode");
                String fps = param(query, "fps");
                String rot = param(query, "rot");
                String res = host.applyConfig(cam, preset, quality, port, mode, fps, rot);
                send(s, "application/json; charset=utf-8", res.getBytes("UTF-8"), true);
            } else {
                send(s, "text/plain; charset=utf-8",
                        "404".getBytes("UTF-8"), false);
            }
        } catch (Exception e) {
            Log.w(TAG, "处理请求异常: " + e);
        } finally {
            try {
                s.close();
            } catch (Exception ignored) {
            }
            clients.decrementAndGet();
        }
    }

    private void streamMjpeg(Socket s) throws Exception {
        OutputStream out = s.getOutputStream();
        out.write(("HTTP/1.0 200 OK\r\n"
                + "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
                + "Cache-Control: no-store\r\n"
                + "Connection: close\r\n\r\n").getBytes("UTF-8"));
        out.flush();

        long lastSeq = -1;
        while (running && !s.isClosed()) {
            byte[] frame = host.latestFrame();
            long seq = host.frameSeq();
            if (frame == null || seq == lastSeq) {
                Thread.sleep(5);
                continue;
            }
            lastSeq = seq;
            out.write("--frame\r\n".getBytes("UTF-8"));
            out.write("Content-Type: image/jpeg\r\n".getBytes("UTF-8"));
            out.write(("Content-Length: " + frame.length + "\r\n\r\n").getBytes("UTF-8"));
            out.write(frame);
            out.write("\r\n".getBytes("UTF-8"));
            out.flush();
        }
    }

    private void send(Socket s, String type, byte[] body, boolean noCache)
            throws Exception {
        OutputStream out = s.getOutputStream();
        StringBuilder sb = new StringBuilder();
        sb.append("HTTP/1.0 200 OK\r\n");
        sb.append("Content-Type: ").append(type).append("\r\n");
        sb.append("Content-Length: ").append(body.length).append("\r\n");
        if (noCache) sb.append("Cache-Control: no-store\r\n");
        sb.append("Access-Control-Allow-Origin: *\r\n");
        sb.append("Connection: close\r\n\r\n");
        out.write(sb.toString().getBytes("UTF-8"));
        out.write(body);
        out.flush();
    }

    private byte[] readAsset(String name) throws Exception {
        InputStream is = host.context().getAssets().open(name);
        java.io.ByteArrayOutputStream bos = new java.io.ByteArrayOutputStream();
        byte[] buf = new byte[8192];
        int n;
        while ((n = is.read(buf)) > 0) bos.write(buf, 0, n);
        is.close();
        return bos.toByteArray();
    }

    private static String param(String query, String key) {
        if (query == null || query.isEmpty()) return null;
        for (String kv : query.split("&")) {
            int eq = kv.indexOf('=');
            if (eq > 0 && kv.substring(0, eq).equals(key)) {
                try {
                    return java.net.URLDecoder.decode(kv.substring(eq + 1), "UTF-8");
                } catch (Exception e) {
                    return kv.substring(eq + 1);
                }
            }
        }
        return null;
    }

    /** 取本机局域网 IP，给用户看直播地址用 */
    public static String localIp() {
        try {
            List<NetworkInterface> nifs = Collections.list(NetworkInterface.getNetworkInterfaces());
            for (NetworkInterface nif : nifs) {
                if (nif.isLoopback() || !nif.isUp()) continue;
                for (InetAddress a : Collections.list(nif.getInetAddresses())) {
                    if (!a.isLoopbackAddress() && a.getHostAddress().indexOf(':') < 0) {
                        return a.getHostAddress();
                    }
                }
            }
        } catch (Exception ignored) {
        }
        return "127.0.0.1";
    }
}