package com.xxjsynjd.remotecam;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.IBinder;
import android.util.Log;

/** 常驻服务：摄像头采集 + HTTP 服务端，关掉界面也继续跑 */
public class CameraServerService extends Service implements HttpServer.Host {

    private static final String TAG = "CamStream";
    private static final String CHANNEL = "camstream";
    private static final int NOTI_ID = 1001;

    public static volatile boolean running = false;

    private CameraCore camera;
    private HttpServer http;
    private Config cfg;

    private volatile byte[] latest;
    private volatile long seq;
    private volatile long startedAt;

    @Override
    public void onCreate() {
        super.onCreate();
        cfg = new Config(this);
        camera = new CameraCore(this);
        http = new HttpServer(this);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null && "stop".equals(intent.getAction())) {
            stopEverything();
            stopSelf();
            return START_NOT_STICKY;
        }
        if (!running) startEverything();
        return START_STICKY;
    }

    private void startEverything() {
        createChannel();
        startForeground(NOTI_ID, buildNotification("正在启动…"));

        startedAt = System.currentTimeMillis();
        http.start(cfg.port());
        startCamera();

        running = true;
        startForeground(NOTI_ID, buildNotification(
                "已启动 · http://" + HttpServer.localIp() + ":" + cfg.port()));
    }

    private void startCamera() {
        int[] want = Config.presetSize(cfg.preset());
        int[] size = CameraCore.pickSize(this, cfg.cameraId(), want[0], want[1]);
        camera.start(cfg.cameraId(), size[0], size[1], cfg.quality(),
                new CameraCore.Listener() {
                    @Override
                    public void onFrame(byte[] jpeg) {
                        latest = jpeg;
                        seq++;
                    }
                });
        Log.i(TAG, "摄像头启动 cam=" + cfg.cameraId()
                + " " + size[0] + "x" + size[1]);
    }

    private void stopEverything() {
        running = false;
        try { camera.stop(); } catch (Exception ignored) {}
        try { http.stop(); } catch (Exception ignored) {}
        latest = null;
        if (Build.VERSION.SDK_INT >= 24) {
            stopForeground(true);
        } else {
            stopForeground(true);
        }
    }

    @Override
    public void onDestroy() {
        stopEverything();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    // ---------------- HttpServer.Host ----------------

    @Override
    public byte[] latestFrame() { return latest; }

    @Override
    public long frameSeq() { return seq; }

    @Override
    public Context context() { return this; }

    @Override
    public String statusJson() {
        long up = (System.currentTimeMillis() - startedAt) / 1000;
        int w = camera.getWidth(), h = camera.getHeight();
        int fps = computeFps();
        return "{"
                + "\"running\":" + running + ","
                + "\"camera\":" + cfg.cameraId() + ","
                + "\"preset\":\"" + cfg.preset() + "\","
                + "\"quality\":" + cfg.quality() + ","
                + "\"width\":" + w + ","
                + "\"height\":" + h + ","
                + "\"fps\":" + fps + ","
                + "\"clients\":" + http.clientCount() + ","
                + "\"frames\":" + camera.getFrameCount() + ","
                + "\"uptime\":" + up + ","
                + "\"port\":" + cfg.port() + ","
                + "\"ip\":\"" + HttpServer.localIp() + "\","
                + "\"jpegBytes\":" + (latest == null ? 0 : latest.length) + ","
                + "\"presets\":[\"480p\",\"720p\",\"1080p\",\"max\"]"
                + "}";
    }

    private long fpsMarkAt = 0;
    private int fpsMarkCount = 0;
    private volatile int fpsValue = 0;

    private int computeFps() {
        long now = System.currentTimeMillis();
        int count = camera.getFrameCount();
        if (fpsMarkAt == 0) {
            fpsMarkAt = now;
            fpsMarkCount = count;
            return 0;
        }
        long dt = now - fpsMarkAt;
        if (dt >= 1000) {
            fpsValue = (int) ((count - fpsMarkCount) * 1000 / dt);
            fpsMarkAt = now;
            fpsMarkCount = count;
        }
        return fpsValue;
    }

    @Override
    public String applyConfig(String cam, String preset, String quality, String port) {
        boolean needRestartCam = false;
        boolean needRestartHttp = false;

        if (cam != null && !cam.isEmpty()) {
            int v = Integer.parseInt(cam.trim());
            if (v != cfg.cameraId()) {
                cfg.setCameraId(v);
                needRestartCam = true;
            }
        }
        if (preset != null && !preset.isEmpty() && !preset.equals(cfg.preset())) {
            cfg.setPreset(preset);
            needRestartCam = true;
        }
        if (quality != null && !quality.isEmpty()) {
            int q = Integer.parseInt(quality.trim());
            if (q >= 30 && q <= 100 && q != cfg.quality()) {
                cfg.setQuality(q);
                needRestartCam = true;
            }
        }
        if (port != null && !port.isEmpty()) {
            int p = Integer.parseInt(port.trim());
            if (p > 0 && p < 65536 && p != cfg.port()) {
                cfg.setPort(p);
                needRestartHttp = true;
            }
        }

        if (needRestartCam) {
            camera.stop();
            startCamera();
        }
        if (needRestartHttp) {
            http.stop();
            http.start(cfg.port());
        }

        return "{\"ok\":true,\"camera\":" + cfg.cameraId()
                + ",\"preset\":\"" + cfg.preset() + "\",\"quality\":" + cfg.quality()
                + ",\"port\":" + cfg.port() + "}";
    }

    // ---------------- 通知 ----------------

    private void createChannel() {
        if (Build.VERSION.SDK_INT >= 26) {
            NotificationManager nm =
                    (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
            if (nm.getNotificationChannel(CHANNEL) == null) {
                NotificationChannel ch = new NotificationChannel(
                        CHANNEL, "摄像头服务", NotificationManager.IMPORTANCE_LOW);
                ch.setShowBadge(false);
                nm.createNotificationChannel(ch);
            }
        }
    }

    private Notification buildNotification(String text) {
        Intent open = new Intent(this, MainActivity.class);
        int flags = Build.VERSION.SDK_INT >= 23
                ? PendingIntent.FLAG_IMMUTABLE : 0;
        PendingIntent pi = PendingIntent.getActivity(this, 0, open, flags);

        Notification.Builder b;
        if (Build.VERSION.SDK_INT >= 26) {
            b = new Notification.Builder(this, CHANNEL);
        } else {
            b = new Notification.Builder(this);
        }
        b.setContentTitle("CamStream")
                .setContentText(text)
                .setSmallIcon(android.R.drawable.ic_menu_camera)
                .setOngoing(true)
                .setContentIntent(pi);
        if (Build.VERSION.SDK_INT >= 21) {
            b.setPriority(Notification.PRIORITY_LOW);
        }
        return b.build();
    }

    public static boolean hasCameraPermission(Context ctx) {
        return ctx.checkSelfPermission(android.Manifest.permission.CAMERA)
                == PackageManager.PERMISSION_GRANTED;
    }
}