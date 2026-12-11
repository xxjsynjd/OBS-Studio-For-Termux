package com.xxjsynjd.remotecam;

import android.content.Context;
import android.graphics.ImageFormat;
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

import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Camera2 持续 JPEG 抓帧。
 *
 * 之所以用 ImageReader + ImageFormat.JPEG 而不是 MediaCodec：JPEG 由硬件直接编码，
 * 拿到就是完整一帧，不需要 YUV→RGB→压缩 三步转换，CPU 占用低得多。
 * 代价是码率比 H.264 高，局域网 MJPEG 完全够用。
 */
public class CameraCore {

    public interface Listener {
        void onFrame(byte[] jpeg);
    }

    private static final String TAG = "CamStream";

    private final Context ctx;
    private HandlerThread thread;
    private Handler handler;
    private CameraDevice device;
    private CameraCaptureSession session;
    private ImageReader reader;

    private volatile boolean running;
    private Listener listener;
    private int jpegQuality = 80;

    private volatile int frameCount;
    private volatile long lastFrameAt;
    private volatile int width, height;

    public CameraCore(Context ctx) {
        this.ctx = ctx;
    }

    public int getWidth() { return width; }
    public int getHeight() { return height; }
    public int getFrameCount() { return frameCount; }
    public boolean isRunning() { return running; }

    public long getLastFrameAt() { return lastFrameAt; }

    /** 在给定预设下挑一个摄像头真正支持、且长宽比最接近的分辨率 */
    public static int[] pickSize(Context ctx, int camId, int wantW, int wantH) {
        try {
            CameraManager cm = (CameraManager) ctx.getSystemService(Context.CAMERA_SERVICE);
            String id = String.valueOf(camId);
            CameraCharacteristics ch = cm.getCameraCharacteristics(id);
            StreamConfigurationMap map =
                    ch.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            if (map == null) return new int[]{wantW, wantH};
            Size[] sizes = map.getOutputSizes(ImageFormat.JPEG);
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
        } catch (Exception e) {
            Log.w(TAG, "pickSize 失败: " + e);
            return new int[]{wantW, wantH};
        }
    }

    public List<String> listPresetsForCamera(int camId) {
        List<String> out = new ArrayList<>();
        try {
            CameraManager cm = (CameraManager) ctx.getSystemService(Context.CAMERA_SERVICE);
            CameraCharacteristics ch = cm.getCameraCharacteristics(String.valueOf(camId));
            StreamConfigurationMap map =
                    ch.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            Size[] sizes = map.getOutputSizes(ImageFormat.JPEG);
            if (sizes != null) {
                for (Size s : sizes) {
                    out.add(s.getWidth() + "x" + s.getHeight());
                }
            }
        } catch (Exception ignored) {
        }
        return out;
    }

    public void start(int camId, int w, int h, int quality, Listener l) {
        stop();
        listener = l;
        jpegQuality = quality;
        width = w;
        height = h;
        running = true;

        thread = new HandlerThread("camera-core");
        thread.start();
        handler = new Handler(thread.getLooper());

        try {
            reader = ImageReader.newInstance(w, h, ImageFormat.JPEG, 4);
            reader.setOnImageAvailableListener(new ImageReader.OnImageAvailableListener() {
                @Override
                public void onImageAvailable(ImageReader r) {
                    Image img = null;
                    try {
                        img = r.acquireLatestImage();
                        if (img == null) return;
                        ByteBuffer buf = img.getPlanes()[0].getBuffer();
                        byte[] data = new byte[buf.remaining()];
                        buf.get(data);
                        frameCount++;
                        lastFrameAt = System.currentTimeMillis();
                        if (listener != null && data.length > 128) {
                            listener.onFrame(data);
                        }
                    } catch (Exception e) {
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
                    Log.w(TAG, "摄像头断开");
                    cam.close();
                    device = null;
                }

                @Override
                public void onError(CameraDevice cam, int error) {
                    Log.e(TAG, "摄像头错误 " + error);
                    cam.close();
                    device = null;
                }
            }, handler);
        } catch (Exception e) {
            Log.e(TAG, "打开摄像头失败: " + e);
            running = false;
        }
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
                                        device.createCaptureRequest(CameraDevice.TEMPLATE_RECORD);
                                b.addTarget(surface);
                                b.set(CaptureRequest.CONTROL_MODE,
                                        CaptureRequest.CONTROL_MODE_AUTO);
                                b.set(CaptureRequest.CONTROL_AF_MODE,
                                        CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE);
                                b.set(CaptureRequest.CONTROL_AE_MODE,
                                        CaptureRequest.CONTROL_AE_MODE_ON);
                                b.set(CaptureRequest.JPEG_QUALITY, (byte) jpegQuality);
                                s.setRepeatingRequest(b.build(), null, handler);
                                Log.i(TAG, "采集已启动 " + width + "x" + height);
                            } catch (Exception e) {
                                Log.e(TAG, "启动采集失败: " + e);
                            }
                        }

                        @Override
                        public void onConfigureFailed(CameraCaptureSession s) {
                            Log.e(TAG, "会话配置失败");
                        }
                    }, handler);
        } catch (Exception e) {
            Log.e(TAG, "建会话异常: " + e);
        }
    }

    public void stop() {
        running = false;
        try {
            if (session != null) {
                session.stopRepeating();
                session.close();
            }
        } catch (Exception ignored) {
        }
        session = null;

        try {
            if (device != null) device.close();
        } catch (Exception ignored) {
        }
        device = null;

        try {
            if (reader != null) reader.close();
        } catch (Exception ignored) {
        }
        reader = null;

        try {
            if (thread != null) thread.quitSafely();
            if (thread != null) thread.join(500);
        } catch (Exception ignored) {
        }
        thread = null;
        handler = null;
    }
}