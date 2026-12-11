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
import android.os.PowerManager;
import android.util.Log;


/** 常驻服务：摄像头采集 + HTTP 服务端，关掉界面也继续跑 */
public class CameraServerService extends Service implements HttpServer.Host {

    private static final String TAG = "CamStream";
    private static final String CHANNEL = "camstream";
    private static final int NOTI_ID = 1001;

    /** 多久没新帧就判定卡死并重开采集 */
    private static final long STALL_MS = 6000;

    public static volatile boolean running = false;

    private CameraCore camera;
    private HttpServer http;
    private Config cfg;
    private PowerManager.WakeLock wakeLock;
    private Thread watchdog;
    private volatile boolean watchRun;

    private volatile byte[] latest;
    private volatile long seq;
    private volatile long startedAt;
    private volatile long lastRestartAt;
    private volatile int consecutiveErrors;
    private volatile boolean stopping;


    @Override
    public void onCreate() {
        super.onCreate();
        cfg = new Config(this);
        camera = new CameraCore(this);
        http = new HttpServer(this);
        DiagLog.init(this);
        DiagLog.log("服务创建");
    }

    // ---------------- 生命周期 ----------------

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null && "stop".equals(intent.getAction())) {
            DiagLog.log("收到停止指令");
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

        PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
        if (pm != null) {
            wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "CamStream:camera");
            wakeLock.setReferenceCounted(false);
            wakeLock.acquire();
        }

        stopping = false;
        consecutiveErrors = 0;
        startedAt = System.currentTimeMillis();
        http.start(cfg.port());
        DiagLog.log("HTTP 服务启动 port=" + cfg.port() + " ip=" + HttpServer.localIp());

        camera.setErrorListener(new CameraCore.ErrorListener() {
            @Override
            public void onCameraError(final String reason) {
                consecutiveErrors++;
                long delay = Math.min(15000, 1000L * (1L << Math.min(4, consecutiveErrors - 1)));
                DiagLog.log("采集层报错：" + reason + "，第 " + consecutiveErrors
                        + " 次，等 " + delay + "ms 后重开");
                new Thread(new Runnable() {
                    @Override
                    public void run() {
                        try { Thread.sleep(delay); } catch (Exception ignored) {}
                        if (running && !stopping) restartCamera("错误恢复");
                    }
                }).start();
            }
        });

        startCamera();

        running = true;
        startWatchdog();
        startForeground(NOTI_ID, buildNotification(
                "已启动 · http://" + HttpServer.localIp() + ":" + cfg.port()));
    }

    private void startCamera() {
        int[] want = Config.presetSize(cfg.preset());
        int[] size = CameraCore.pickSize(this, cfg.cameraId(), want[0], want[1], cfg.mode());
        DiagLog.log("启动采集 cam=" + cfg.cameraId() + " 请求 " + want[0] + "x" + want[1]
                + " → 实际 " + size[0] + "x" + size[1]
                + " 质量 " + cfg.quality() + " 模式 " + cfg.mode()
                + " 帧率上限 " + cfg.maxFps() + " 方向 " + cfg.rotation());
        camera.start(cfg.cameraId(), size[0], size[1], cfg.quality(),
                cfg.mode(), cfg.maxFps(), cfg.rotation(),
                new CameraCore.Listener() {
                    @Override
                    public void onFrame(byte[] jpeg) {
                        latest = jpeg;
                        seq++;
                        if (consecutiveErrors != 0) {
                            consecutiveErrors = 0;
                            DiagLog.log("已恢复正常出帧");
                        }
                    }
                });
    }

    private synchronized void restartCamera(String why) {
        if (!running) return;
        long now = System.currentTimeMillis();
        if (now - lastRestartAt < 1500) return;   // 防抖
        lastRestartAt = now;
        DiagLog.log("重启采集： " + why);
        try { camera.stop(); } catch (Exception ignored) {}
        latest = null;
        startCamera();
    }

    private void startWatchdog() {
        watchRun = true;
        watchdog = new Thread(new Runnable() {
            @Override
            public void run() {
                while (watchRun) {
                    try {
                        Thread.sleep(2000);
                    } catch (InterruptedException e) {
                        break;
                    }
                    if (!running || stopping || camera.isUserStopped()) continue;
                    long last = camera.getLastFrameAt();
                    long idle = System.currentTimeMillis() - Math.max(last, startedAt);
                    if (idle > STALL_MS && consecutiveErrors == 0) {
                        DiagLog.log("看门狗：已 " + (idle / 1000) + " 秒无新帧，重开采集");
                        restartCamera("无帧超时");
                    }
                }
            }
        }, "watchdog");
        watchdog.start();
    }

    private void stopEverything() {
        if (stopping) return;
        stopping = true;
        running = false;
        watchRun = false;
        try { camera.stop(); } catch (Exception ignored) {}
        try { http.stop(); } catch (Exception ignored) {}
        if (wakeLock != null && wakeLock.isHeld()) {
            try { wakeLock.release(); } catch (Exception ignored) {}
        }
        latest = null;
        DiagLog.log("服务停止");
        stopForeground(true);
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
    public String statusJson() {
        long up = (System.currentTimeMillis() - startedAt) / 1000;
        int w = camera.getWidth(), h = camera.getHeight();
        return "{"
                + "\"running\":" + running + ","
                + "\"camera\":" + cfg.cameraId() + ","
                + "\"preset\":\"" + cfg.preset() + "\","
                + "\"quality\":" + cfg.quality() + ","
                + "\"width\":" + w + ","
                + "\"height\":" + h + ","
                + "\"fps\":" + computeFps() + ","
                + "\"clients\":" + http.clientCount() + ","
                + "\"frames\":" + camera.getFrameCount() + ","
                + "\"uptime\":" + up + ","
                + "\"port\":" + cfg.port() + ","
                + "\"ip\":\"" + HttpServer.localIp() + "\","
                + "\"jpegBytes\":" + (latest == null ? 0 : latest.length) + ","
                + "\"mode\":\"" + cfg.mode() + "\","
                + "\"maxfps\":" + cfg.maxFps() + ","
                + "\"rotation\":\"" + cfg.rotation() + "\","
                + "\"appliedRotation\":" + camera.getRotation() + ","
                + "\"presets\":[\"480p\",\"720p\",\"1080p\",\"max\"]"
                + "}";
    }

    @Override
    public String logTail(int maxChars) {
        return "日志文件：" + DiagLog.path() + "\n\n" + DiagLog.tail(maxChars);
    }

    @Override
    public String applyConfig(String cam, String preset, String quality, String port,
                              String mode, String fps, String rot) {
        DiagLog.log("改配置 cam=" + cam + " preset=" + preset + " quality=" + quality
                + " port=" + port + " mode=" + mode + " fps=" + fps + " rot=" + rot);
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
        if (mode != null && !mode.isEmpty() && !mode.equals(cfg.mode())) {
            cfg.setMode(mode);
            needRestartCam = true;
        }
        if (fps != null && !fps.isEmpty()) {
            int f = Integer.parseInt(fps.trim());
            if (f >= 1 && f <= 60 && f != cfg.maxFps()) {
                cfg.setMaxFps(f);
                needRestartCam = true;
            }
        }
        if (rot != null && !rot.isEmpty() && !rot.equals(cfg.rotation())) {
            cfg.setRotation(rot);
            needRestartCam = true;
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
            DiagLog.log("HTTP 服务改端口 → " + cfg.port());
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