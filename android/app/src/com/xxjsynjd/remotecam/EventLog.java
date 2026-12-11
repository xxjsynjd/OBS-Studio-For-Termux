package com.xxjsynjd.remotecam;

import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;

/** 轻量环形事件日志，通过 /api/log 能看到，不用 adb */
public class EventLog {
    private static final int MAX = 60;
    private static final List<String> LINES = new ArrayList<>();
    private static final SimpleDateFormat FMT =
            new SimpleDateFormat("HH:mm:ss", Locale.US);

    public static synchronized void add(String msg) {
        LINES.add(FMT.format(new Date()) + "  " + msg);
        while (LINES.size() > MAX) LINES.remove(0);
    }

    public static synchronized String dump() {
        StringBuilder sb = new StringBuilder();
        for (String l : LINES) sb.append(l).append('\n');
        return sb.toString();
    }
}