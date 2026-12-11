package com.xxjsynjd.remotecam;

import android.content.Context;
import android.os.Build;
import android.os.Environment;
import android.util.Log;

import java.io.File;
import java.io.FileWriter;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/**
 * 统一日志：优先写 SD 卡可见目录 /sdcard/CamStream/camstream.log，
 * 没拿到「所有文件访问权限」时退回应用专属外部目录。
 * 顺带接管未捕获异常，崩溃堆栈也会落在同一个文件里。
 */
public class DiagLog {

    private static final String TAG = "CamStream";
    private static final Object LOCK = new Object();
    private static final long MAX_BYTES = 1024 * 1024;

    private static File logFile;
    private static String where = "未初始化";

    public static synchronized void init(Context ctx) {
        if (logFile != null) return;

        File dir = null;
        if (canWriteSd()) {
            dir = new File(Environment.getExternalStorageDirectory(), "CamStream");
            where = "SD 卡 /sdcard/CamStream/";
        }
        if (dir == null) {
            dir = ctx.getExternalFilesDir(null);
            if (dir != null) where = "应用目录 " + dir.getAbsolutePath();
        }
        if (dir == null) {
            dir = ctx.getFilesDir();
            if (dir != null) where = "内部目录 " + dir.getAbsolutePath();
        }
        if (dir == null) return;

        if (!dir.exists()) dir.mkdirs();

        logFile = new File(dir, "camstream.log");
        rotateIfNeeded();
        log("日志初始化，位置：" + logFile.getAbsolutePath());
        installCrashHandler();
    }

    public static boolean canWriteSd() {
        try {
            if (Build.VERSION.SDK_INT >= 30) {
                return Environment.isExternalStorageManager();
            }
            return true;   // API 29 以下带 WRITE_EXTERNAL_STORAGE 即可
        } catch (Throwable t) {
            return false;
        }
    }

    private static void rotateIfNeeded() {
        try {
            if (logFile != null && logFile.exists() && logFile.length() > MAX_BYTES) {
                File old = new File(logFile.getParentFile(), "camstream.log.1");
                if (old.exists()) old.delete();
                logFile.renameTo(old);
            }
        } catch (Throwable ignored) {
        }
    }

    public static void log(String msg) {
        Log.i(TAG, msg);
        synchronized (LOCK) {
            if (logFile == null) return;
            try {
                String t = new SimpleDateFormat("MM-dd HH:mm:ss.SSS", Locale.US)
                        .format(new Date());
                FileWriter w = new FileWriter(logFile, true);
                w.write(t + "  " + msg + "\n");
                w.close();
            } catch (Throwable ignored) {
            }
        }
    }

    public static String tail(int maxChars) {
        synchronized (LOCK) {
            try {
                if (logFile == null || !logFile.exists()) return "(还没有日志)";
                java.io.RandomAccessFile f = new java.io.RandomAccessFile(logFile, "r");
                long len = f.length();
                long from = Math.max(0, len - maxChars);
                f.seek(from);
                byte[] buf = new byte[(int) (len - from)];
                f.readFully(buf);
                f.close();
                return new String(buf, "UTF-8");
            } catch (Throwable e) {
                return "(读日志失败: " + e + ")";
            }
        }
    }

    public static String where() {
        return where + (logFile == null ? "" : "  " + logFile.getAbsolutePath());
    }

    public static String path() {
        return logFile == null ? "未就绪" : logFile.getAbsolutePath();
    }

    /** 崩了也要留证据 */
    public static void installCrashHandler() {
        final Thread.UncaughtExceptionHandler old =
                Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler(new Thread.UncaughtExceptionHandler() {
            @Override
            public void uncaughtException(Thread t, Throwable e) {
                try {
                    log("!!! 未捕获异常 线程=" + t.getName() + " : " + e);
                    StackTraceElement[] st = e.getStackTrace();
                    for (int i = 0; i < st.length && i < 40; i++) {
                        log("    at " + st[i].toString());
                    }
                    Throwable c = e.getCause();
                    if (c != null) log("    原因: " + c);
                } catch (Throwable ignored) {
                }
                if (old != null) old.uncaughtException(t, e);
            }
        });
    }
}