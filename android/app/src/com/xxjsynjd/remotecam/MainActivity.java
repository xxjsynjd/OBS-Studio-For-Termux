package com.xxjsynjd.remotecam;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

public class MainActivity extends Activity {

    private TextView status;
    private Button toggle;
    private Config cfg;
    private static final int REQ_PERM = 100;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        cfg = new Config(this);
        DiagLog.init(this);
        DiagLog.log("界面打开");

        int pad = (int) (getResources().getDisplayMetrics().density * 16);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(pad, pad, pad, pad);
        root.setBackgroundColor(Color.parseColor("#111318"));

        TextView title = new TextView(this);
        title.setText("CamStream");
        title.setTextColor(Color.WHITE);
        title.setTextSize(26);
        root.addView(title);

        TextView sub = new TextView(this);
        sub.setText("手机摄像头 → 局域网 MJPEG 服务\nOBS 的「远端摄像头」源直接拉这个地址");
        sub.setTextColor(Color.parseColor("#9AA3B2"));
        sub.setTextSize(13);
        sub.setPadding(0, pad / 2, 0, pad);
        root.addView(sub);

        status = new TextView(this);
        status.setTextColor(Color.parseColor("#6EE7A8"));
        status.setTextSize(15);
        status.setLineSpacing(6, 1);
        status.setPadding(0, pad / 2, 0, pad);
        root.addView(status);

        toggle = new Button(this);
        toggle.setText("启动服务");
        toggle.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (CameraServerService.running) {
                    Intent i = new Intent(MainActivity.this, CameraServerService.class);
                    i.setAction("stop");
                    startService(i);
                    updateUi();
                } else {
                    if (!CameraServerService.hasCameraPermission(MainActivity.this)) {
                        requestPermissions(new String[]{android.Manifest.permission.CAMERA},
                                REQ_PERM);
                        return;
                    }
                    startCamService();
                }
            }
        });
        root.addView(toggle);

        Button open = new Button(this);
        open.setText("在浏览器打开管理界面");
        open.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                String url = "http://127.0.0.1:" + cfg.port() + "/";
                startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
            }
        });
        root.addView(open);

        final TextView sdStatus = new TextView(this);
        sdStatus.setTextColor(Color.parseColor("#F0B429"));
        sdStatus.setTextSize(12);
        sdStatus.setPadding(0, pad / 2, 0, pad / 2);
        sdStatusView = sdStatus;
        root.addView(sdStatus);

        Button sdBtn = new Button(this);
        sdBtn.setText("授权写入 SD 卡");
        sdBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (Build.VERSION.SDK_INT >= 30) {
                    try {
                        Intent i = new Intent(
                                Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                                Uri.parse("package:" + getPackageName()));
                        startActivity(i);
                    } catch (Exception e) {
                        startActivity(new Intent(
                                Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
                    }
                } else {
                    Toast.makeText(MainActivity.this,
                            "该版本系统不需要单独授权，日志已在 /sdcard/CamStream/",
                            Toast.LENGTH_LONG).show();
                }
            }
        });
        root.addView(sdBtn);

        TextView hint = new TextView(this);
        hint.setText("\n管理界面里可以改分辨率、切前后摄、看实时帧率和在线客户端；"
                + "参数改完立刻生效，不用重启。"
                + "\n日志与崩溃堆栈会写到 /sdcard/CamStream/camstream.log，"
                + "没授权时退回应用目录。");
        hint.setTextColor(Color.parseColor("#6B7280"));
        hint.setTextSize(12);
        root.addView(hint);

        setContentView(root);
    }

    private void startCamService() {
        Intent i = new Intent(this, CameraServerService.class);
        if (Build.VERSION.SDK_INT >= 26) {
            startForegroundService(i);
        } else {
            startService(i);
        }
        status.postDelayed(new Runnable() {
            @Override
            public void run() {
                updateUi();
            }
        }, 1200);
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] perms, int[] res) {
        super.onRequestPermissionsResult(code, perms, res);
        if (code == REQ_PERM) {
            if (res.length > 0 && res[0] == 0) {
                startCamService();
            } else {
                Toast.makeText(this, "没有相机权限没法干活", Toast.LENGTH_LONG).show();
            }
        }
    }

    private void updateUi() {
        boolean on = CameraServerService.running;
        toggle.setText(on ? "停止服务" : "启动服务");
        if (on) {
            String ip = HttpServer.localIp();
            status.setText("● 运行中\n\nOBS 地址：http://" + ip + ":" + cfg.port() + "/video"
                    + "\n管理界面：http://" + ip + ":" + cfg.port() + "/");
        } else {
            status.setText("○ 未启动");
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        DiagLog.init(this);
        updateUi();
        TextView sd = sdStatusView;
        if (sd != null) {
            boolean ok = DiagLog.canWriteSd();
            sd.setText((ok ? "● SD 卡可写：" : "○ 未授权 SD 卡，日志现在写 ")
                    + DiagLog.path());
            sd.setTextColor(Color.parseColor(ok ? "#6EE7A8" : "#F0B429"));
        }
    }

    private TextView sdStatusView;
}