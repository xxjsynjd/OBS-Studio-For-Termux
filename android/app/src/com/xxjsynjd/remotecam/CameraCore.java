package com.xxjsynjd.remotecam;

import android.content.Context;
import android.graphics.ImageFormat;
import android.graphics.Rect;
import android.graphics.YuvImage;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.params.StreamConfigurationMap;
import android.media.Image;
import android.media.ImageReader;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Log;
import android.util.Size;
import android.view.Surface;

import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Camera2 持续取帧。
 *
 * 两种模式：
 *   MODE_YUV  YUV_420_888 取帧，App 内转 NV21 再压 JPEG（默认，兼容性最好）
 *   MODE_JPEG ImageReader 直出 JPEG（部分 HAL 在重复请求里不支持，会报 ERROR_CAMERA_DEVICE=4）
 *
 * 都跑 TEMPLATE_PREVIEW 的重复请求，帧率由 minIntervalMs 限流。
 */
public class CameraCore {

    public static final String MODE_YUV = "yuv";
    public static final String MODE_JPEG = "jpeg";

    public interface Listener {
        void onFrame(byte[] jpeg);
    }

    public interface ErrorListener {
        void onCameraError(String reason);
    }

    private static final String TAG = "CamStream";

    private final Context ctx;
    private HandlerThread thread;
    private Handler handler;
    private CameraDevice device;
    private CameraCaptureSession session;
    private ImageReader reader;
    private CaptureRequest request;

    private volatile boolean running;
    private volatile boolean userStopped;
    private Listener listener;
    private ErrorListener errorListener;

    private String mode = MODE_YUV;
    private String rotationCfg = "auto";
    private int camId = 0;
    private volatile int rotation = 0;
    private int jpegQuality = 80;
    private volatile long minIntervalMs = 66;
    private long lastEmitAt;

    private volatile int frameCount;
    private volatile long lastFrameAt;
    private volatile int width, height;

    public CameraCore(Context ctx) {
        this.ctx = ctx;
    }

    public int getWidth() { return width; }
    public int getHeight() { return height; }
    public int getFrameCount() { return frameCount; }
    public long getLastFrameAt() { return lastFrameAt; }
    public boolean isUserStopped() { return userStopped; }
    public int getRotation() { return rotation; }

    public void setErrorListener(ErrorListener l) { errorListener = l; }

    private void reportError(String why) {
        Log.w(TAG, "摄像头异常: " + why);
        if (errorListener != null) errorListener.onCameraError(why);
    }

    public static int[] pickSize(Context ctx, int camId, int wantW, int wantH, String mode) {
        try {
            CameraManager cm = (CameraManager) ctx.getSystemService(Context.CAMERA_SERVICE);
            CameraCharacteristics ch = cm.getCameraCharacteristics(String.valueOf(camId));
            StreamConfigurationMap map =
                    ch.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            if (map == null) return new int[]{wantW, wantH};

            int fmt = MODE_YUV.equals(mode) ? ImageFormat.YUV_420_888 : ImageFormat.JPEG;
            Size[] sizes = map.getOutputSizes(fmt);
            if (sizes == null || sizes.length == 0) return new int[]{wantW, wantH};

            double wantRatio = (double) wantW / (double) wantH;
            Size best = null;
            double bestScore = Double.MAX_VALUE;
            for (Size s : sizes) {
                double ratio = (double) s.getWidth() / (double) s.getHeight();
                double score = Math.abs(ratio - wantRatio) * 4000.0
                        + Math.abs(s.getWidth() - wantW);
                if (score < bestScore) {
                    bestScore = score;
                    best = s;
                }
            }
            return new int[]{best.getWidth(), best.getHeight()};
        } catch (Throwable e) {
            return new int[]{wantW, wantH};
        }
    }

    public List<String> listPresetsForCamera(int camId, String mode) {
        List<String> out = new ArrayList<>();
        try {
            CameraManager cm = (CameraManager) ctx.getSystemService(Context.CAMERA_SERVICE);
            CameraCharacteristics ch = cm.getCameraCharacteristics(String.valueOf(camId));
            StreamConfigurationMap map =
                    ch.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            int fmt = MODE_YUV.equals(mode) ? ImageFormat.YUV_420_888 : ImageFormat.JPEG;
            Size[] sizes = map.getOutputSizes(fmt);
            if (sizes != null) for (Size s : sizes) out.add(s.getWidth() + "x" + s.getHeight());
        } catch (Throwable ignored) {
        }
        return out;
    }

    public void start(int camId, int w, int h, int quality, String md, int maxFps,
                      String rot, Listener l) {
        stopInternal();
        userStopped = false;
        listener = l;
        jpegQuality = quality;
        mode = md == null ? MODE_YUV : md;
        maxFps = Math.max(1, Math.min(60, maxFps));
        minIntervalMs = (long) (1000.0 / maxFps);
        width = w;
        height = h;
        this.camId = camId;
        rotationCfg = rot == null ? "auto" : rot;
        rotation = resolveRotation();
        if (!MODE_YUV.equals(mode) && rotation != 0) {
            Log.i(TAG, "JPEG 直出模式由 HAL 的 JPEG_ORIENTATION 负责旋转");
        }
        lastEmitAt = 0;
        running = true;

        thread = new HandlerThread("camera-core");
        thread.start();
        handler = new Handler(thread.getLooper());

        try {
            int fmt = MODE_YUV.equals(mode) ? ImageFormat.YUV_420_888 : ImageFormat.JPEG;
            reader = ImageReader.newInstance(w, h, fmt, 3);
            reader.setOnImageAvailableListener(new ImageReader.OnImageAvailableListener() {
                @Override
                public void onImageAvailable(ImageReader r) {
                    Image img = null;
                    try {
                        img = r.acquireLatestImage();
                        if (img == null) return;
                        long now = System.currentTimeMillis();
                        if (now - lastEmitAt < minIntervalMs) return;
                        byte[] data = MODE_YUV.equals(mode) ? yuvToJpeg(img) : jpegDirect(img);
                        if (data == null || data.length < 128) return;
                        lastEmitAt = now;
                        frameCount++;
                        lastFrameAt = now;
                        if (listener != null) listener.onFrame(data);
                    } catch (Throwable e) {
                        Log.w(TAG, "取帧异常: " + e);
                    } finally {
                        if (img != null) img.close();
                    }
                }
            }, handler);

            CameraManager cm = (CameraManager) ctx.getSystemService(Context.CAMERA_SERVICE);
            cm.openCamera(String.valueOf(camId), new CameraDevice.StateCallback() {
                @Override
                public void onOpened(CameraDevice cam) {
                    device = cam;
                    createSession();
                }

                @Override
                public void onDisconnected(CameraDevice cam) {
                    cam.close();
                    device = null;
                    running = false;
                    reportError("设备断开");
                }

                @Override
                public void onError(CameraDevice cam, int error) {
                    cam.close();
                    device = null;
                    running = false;
                    reportError("设备错误 " + error + "（" + errName(error) + "）");
                }
            }, handler);
        } catch (Throwable e) {
            running = false;
            reportError("打开摄像头抛异常: " + e);
        }
    }

    private int resolveRotation() {
        if ("auto".equals(rotationCfg)) {
            try {
                CameraManager cm = (CameraManager) ctx.getSystemService(Context.CAMERA_SERVICE);
                CameraCharacteristics ch =
                        cm.getCameraCharacteristics(String.valueOf(camId));
                Integer o = ch.get(CameraCharacteristics.SENSOR_ORIENTATION);
                return o == null ? 0 : ((o % 360) + 360) % 360;
            } catch (Throwable e) {
                return 0;
            }
        }
        try {
            int v = Integer.parseInt(rotationCfg.trim());
            return ((v % 360) + 360) % 360;
        } catch (Throwable e) {
            return 0;
        }
    }

    /** NV21 顺时针旋转，返回新缓冲（尺寸互换） */
    private static byte[] rotateNV21(byte[] src, int w, int h, int deg) {
        deg = ((deg % 360) + 360) % 360;
        if (deg == 0) return src;

        if (deg == 180) {
            byte[] dst = new byte[src.length];
            int ySize = w * h;
            for (int i = 0; i < ySize; i++) dst[ySize - 1 - i] = src[i];
            int pairs = (src.length - ySize) / 2;
            for (int k = 0; k < pairs; k++) {
                int sp = ySize + k * 2, dp = ySize + (pairs - 1 - k) * 2;
                dst[dp] = src[sp];
                dst[dp + 1] = src[sp + 1];
            }
            return dst;
        }

        int dw = h, dh = w;
        byte[] dst = new byte[src.length];

        for (int y = 0; y < h; y++) {
            int rowS = y * w;
            for (int x = 0; x < w; x++) {
                int dx, dy;
                if (deg == 90) { dx = h - 1 - y; dy = x; }
                else           { dx = y; dy = w - 1 - x; }
                dst[dy * dw + dx] = src[rowS + x];
            }
        }

        int uw = w / 2, uh = h / 2, duw = dw / 2;
        int sUv = w * h, dUv = dw * dh;
        for (int y = 0; y < uh; y++) {
            for (int x = 0; x < uw; x++) {
                int sp = sUv + (y * uw + x) * 2;
                int dx, dy;
                if (deg == 90) { dx = uh - 1 - y; dy = x; }
                else           { dx = y; dy = uw - 1 - x; }
                int dp = dUv + (dy * duw + dx) * 2;
                dst[dp] = src[sp];
                dst[dp + 1] = src[sp + 1];
            }
        }
        return dst;
    }

    private static String errName(int e) {
        switch (e) {
            case 1: return "CAMERA_IN_USE 被占用";
            case 2: return "MAX_CAMERAS_IN_USE 超上限";
            case 3: return "CAMERA_DISABLED 被禁用";
            case 4: return "CAMERA_DEVICE 设备级故障";
            case 5: return "CAMERA_SERVICE 服务异常";
            default: return "未知";
        }
    }

    /** YUV_420_888 -> NV21 -> JPEG */
    private byte[] yuvToJpeg(Image img) {
        int w = img.getWidth(), h = img.getHeight();
        Image.Plane[] planes = img.getPlanes();
        ByteBuffer yB = planes[0].getBuffer();
        ByteBuffer uB = planes[1].getBuffer();
        ByteBuffer vB = planes[2].getBuffer();

        int yRowStride = planes[0].getRowStride();
        int yPixStride = planes[0].getPixelStride();
        int uvRowStride = planes[1].getRowStride();
        int uvPixStride = planes[1].getPixelStride();

        byte[] nv21 = new byte[w * h * 3 / 2];
        int pos = 0;

        if (yPixStride == 1) {
            for (int row = 0; row < h; row++) {
                yB.position(row * yRowStride);
                yB.get(nv21, pos, w);
                pos += w;
            }
        } else {
            for (int row = 0; row < h; row++) {
                for (int col = 0; col < w; col++) {
                    nv21[pos + col] = yB.get(row * yRowStride + col * yPixStride);
                }
                pos += w;
            }
        }

        int uvH = h / 2, uvW = w / 2;
        for (int row = 0; row < uvH; row++) {
            int base = row * uvRowStride;
            for (int col = 0; col < uvW; col++) {
                int idx = base + col * uvPixStride;
                nv21[pos++] = vB.get(idx);
                nv21[pos++] = uB.get(idx);
            }
        }

        int ow = w, oh = h;
        if (rotation != 0) {
            nv21 = rotateNV21(nv21, w, h, rotation);
            if (rotation % 180 != 0) { ow = h; oh = w; }
        }

        YuvImage yuv = new YuvImage(nv21, ImageFormat.NV21, ow, oh, null);
        ByteArrayOutputStream bos = new ByteArrayOutputStream(ow * oh / 4);
        yuv.compressToJpeg(new Rect(0, 0, ow, oh), jpegQuality, bos);
        return bos.toByteArray();
    }

    private byte[] jpegDirect(Image img) {
        ByteBuffer buf = img.getPlanes()[0].getBuffer();
        byte[] data = new byte[buf.remaining()];
        buf.get(data);
        return data;
    }

    private void createSession() {
        try {
            final Surface surface = reader.getSurface();
            device.createCaptureSession(Arrays.asList(surface),
                    new CameraCaptureSession.StateCallback() {
                        @Override
                        public void onConfigured(CameraCaptureSession s) {
                            session = s;
                            try {
                                CaptureRequest.Builder b =
                                        device.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
                                b.addTarget(surface);
                                b.set(CaptureRequest.CONTROL_MODE,
                                        CaptureRequest.CONTROL_MODE_AUTO);
                                b.set(CaptureRequest.CONTROL_AF_MODE,
                                        CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE);
                                b.set(CaptureRequest.CONTROL_AE_MODE,
                                        CaptureRequest.CONTROL_AE_MODE_ON);
                                if (!MODE_YUV.equals(mode)) {
                                    b.set(CaptureRequest.JPEG_QUALITY, (byte) jpegQuality);
                                    b.set(CaptureRequest.JPEG_ORIENTATION, rotation);
                                }
                                request = b.build();
                                s.setRepeatingRequest(request, captureCallback, handler);
                                Log.i(TAG, "采集已启动 " + width + "x" + height
                                        + " 模式=" + mode);
                            } catch (Throwable e) {
                                reportError("下发请求失败: " + e);
                            }
                        }

                        @Override
                        public void onConfigureFailed(CameraCaptureSession s) {
                            reportError("会话配置失败（尺寸或格式不被支持）");
                        }
                    }, handler);
        } catch (Throwable e) {
            reportError("建会话异常: " + e);
        }
    }

    private final CameraCaptureSession.CaptureCallback captureCallback =
            new CameraCaptureSession.CaptureCallback() {
                @Override
                public void onCaptureFailed(CameraCaptureSession s, CaptureRequest req,
                                            android.hardware.camera2.CaptureFailure f) {
                    Log.w(TAG, "单帧采集失败，重设重复请求");
                    try {
                        if (request != null && session != null) {
                            session.setRepeatingRequest(request, this, handler);
                        }
                    } catch (Throwable ignored) {
                    }
                }
            };

    public void stop() {
        userStopped = true;
        stopInternal();
    }

    private void stopInternal() {
        running = false;

        try { if (session != null) session.stopRepeating(); } catch (Throwable ignored) {}
        try { if (session != null) session.close(); } catch (Throwable ignored) {}
        session = null;

        try { if (device != null) device.close(); } catch (Throwable ignored) {}
        device = null;

        try { if (reader != null) reader.close(); } catch (Throwable ignored) {}
        reader = null;

        try { if (thread != null) thread.quitSafely(); } catch (Throwable ignored) {}
        try { if (thread != null) thread.join(600); } catch (Throwable ignored) {}
        thread = null;
        handler = null;
        request = null;
    }
}
