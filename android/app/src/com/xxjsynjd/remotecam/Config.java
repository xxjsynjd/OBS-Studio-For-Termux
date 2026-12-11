package com.xxjsynjd.remotecam;

import android.content.Context;
import android.content.SharedPreferences;

/** 全部可调参数的持久化 */
public class Config {
    private final SharedPreferences sp;

    public Config(Context ctx) {
        sp = ctx.getSharedPreferences("camstream", Context.MODE_PRIVATE);
    }

    public int port() { return sp.getInt("port", 8080); }
    public void setPort(int p) { sp.edit().putInt("port", p).apply(); }

    /** 0=后摄 1=前摄 */
    public int cameraId() { return sp.getInt("camera", 0); }
    public void setCameraId(int id) { sp.edit().putInt("camera", id).apply(); }

    /** 720p / 1080p / 480p / max */
    public String preset() { return sp.getString("preset", "720p"); }
    public void setPreset(String p) { sp.edit().putString("preset", p).apply(); }

    /** JPEG 质量 40~100 */
    public int quality() { return sp.getInt("quality", 80); }
    public void setQuality(int q) { sp.edit().putInt("quality", q).apply(); }

    /** yuv = App 内压 JPEG（稳）；jpeg = HAL 直出（部分机型会崩） */
    public String mode() { return sp.getString("mode", "yuv"); }
    public void setMode(String m) { sp.edit().putString("mode", m).apply(); }

    /** 画面方向：auto = 按传感器朝向自动；或 0/90/180/270 手选（顺时针） */
    public String rotation() { return sp.getString("rotation", "auto"); }
    public void setRotation(String r) { sp.edit().putString("rotation", r).apply(); }

    /** 帧率上限 */
    public int maxFps() { return sp.getInt("maxfps", 15); }
    public void setMaxFps(int f) { sp.edit().putInt("maxfps", f).apply(); }

    public static int[] presetSize(String preset) {
        if ("1080p".equals(preset)) return new int[]{1920, 1080};
        if ("480p".equals(preset)) return new int[]{640, 480};
        if ("max".equals(preset)) return new int[]{4096, 2160};
        return new int[]{1280, 720};
    }
}