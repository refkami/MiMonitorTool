package com.gprocontrol.ble;

import android.Manifest;
import android.app.Activity;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.NetworkInterface;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

public final class MainActivity extends Activity {
    static final String SET_TOKEN = "com.gprocontrol.preview.ACTION_SET_TOKEN";
    private static final String TOKEN_KEY = "token";
    private static final String LAN_ENABLED_KEY = "lan_enabled";
    private static final String BLE_ENABLED_KEY = "ble_enabled";
    private static final String TOKEN_ALPHABET = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    private static final int RANDOM_TOKEN_LEN = 10;
    private static final int REQUEST_PERMISSIONS = 1001;
    private static final String[] RUNTIME_PERMISSIONS = {
            Manifest.permission.BLUETOOTH_ADVERTISE,
            Manifest.permission.BLUETOOTH_CONNECT,
            Manifest.permission.BLUETOOTH_SCAN,
            Manifest.permission.POST_NOTIFICATIONS,
    };

    private final Handler ui = new Handler(Looper.getMainLooper());
    private TextView headerBadge;
    private TextView tokenValueView;
    private TextView lanAddrValueView;
    private TextView statusView;
    private MicCheck micCheck;
    private Button testMicButton;
    private Button micButton;
    private TextView micState;
    private Button grantButton;
    private Button lanToggleButton;
    private Button bleToggleButton;
    private boolean promptedPermissions;
    private boolean initialFocusSet;
    private float density = 1f;

    private final Runnable update = new Runnable() {
        @Override
        public void run() {
            refreshUi();
            ui.postDelayed(this, 1_000);
        }
    };

    private int dp(int value) {
        return Math.round(value * density);
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_SECURE);
        density = getResources().getDisplayMetrics().density;

        // Ensure a per-device random token is generated on first launch
        token(this);

        boolean landscape = getResources().getConfiguration().orientation == Configuration.ORIENTATION_LANDSCAPE
                || getResources().getDisplayMetrics().widthPixels >= getResources().getDisplayMetrics().heightPixels;

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(32), dp(22), dp(32), dp(22));
        root.setBackgroundColor(Color.parseColor("#11141A"));
        root.setClipChildren(false);
        root.setClipToPadding(false);

        // Header bar
        LinearLayout header = new LinearLayout(this);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams headerLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
        headerLp.bottomMargin = dp(18);
        header.setLayoutParams(headerLp);

        LinearLayout titleBox = new LinearLayout(this);
        titleBox.setOrientation(LinearLayout.VERTICAL);
        titleBox.setLayoutParams(new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));

        TextView title = new TextView(this);
        title.setText("GProControl 伴侣服务");
        title.setTextSize(24);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(Color.WHITE);
        titleBox.addView(title);

        TextView subtitle = new TextView(this);
        subtitle.setText(resolveModelHeader());
        subtitle.setTextSize(13);
        subtitle.setTextColor(Color.parseColor("#8B95A5"));
        titleBox.addView(subtitle);
        header.addView(titleBox);

        headerBadge = new TextView(this);
        headerBadge.setTextSize(13);
        headerBadge.setTypeface(Typeface.DEFAULT_BOLD);
        headerBadge.setPadding(dp(12), dp(6), dp(12), dp(6));
        header.addView(headerBadge);
        root.addView(header);

        // Main body: two-column dashboard on landscape, stacked on portrait
        LinearLayout body = new LinearLayout(this);
        body.setOrientation(landscape ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
        body.setClipChildren(false);
        body.setClipToPadding(false);
        body.setLayoutParams(new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT));

        // Left column: Pairing Token + LAN address + Service status cards
        LinearLayout leftCol = new LinearLayout(this);
        leftCol.setOrientation(LinearLayout.VERTICAL);
        if (landscape) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.05f);
            lp.rightMargin = dp(24);
            leftCol.setLayoutParams(lp);
        } else {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            lp.bottomMargin = dp(16);
            leftCol.setLayoutParams(lp);
        }

        // Card 1: Pairing credentials
        LinearLayout credCard = makeCard(dp(14));
        TextView tokenLabel = makeSectionLabel("配对 Token（Windows 端连接凭据）");
        credCard.addView(tokenLabel);

        tokenValueView = new TextView(this);
        tokenValueView.setTextSize(28);
        tokenValueView.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        tokenValueView.setLetterSpacing(0.12f);
        tokenValueView.setTextColor(Color.parseColor("#60A5FA"));
        tokenValueView.setPadding(0, dp(4), 0, dp(10));
        credCard.addView(tokenValueView);

        TextView lanLabel = makeSectionLabel("局域网直连地址");
        credCard.addView(lanLabel);

        lanAddrValueView = new TextView(this);
        lanAddrValueView.setTextSize(17);
        lanAddrValueView.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        lanAddrValueView.setTextColor(Color.parseColor("#E2E8F0"));
        lanAddrValueView.setPadding(0, dp(3), 0, 0);
        credCard.addView(lanAddrValueView);
        leftCol.addView(credCard);

        // Card 2: Live service status
        LinearLayout statusCard = makeCard(0);
        TextView statusTitle = makeSectionLabel("运行状态");
        statusTitle.setPadding(0, 0, 0, dp(6));
        statusCard.addView(statusTitle);

        statusView = new TextView(this);
        statusView.setTextSize(14);
        statusView.setLineSpacing(dp(4), 1.0f);
        statusView.setTextColor(Color.parseColor("#CBD5E1"));
        statusCard.addView(statusView);
        leftCol.addView(statusCard);

        body.addView(leftCol);

        // Right column: Remote-friendly action buttons
        LinearLayout rightCol = new LinearLayout(this);
        rightCol.setOrientation(LinearLayout.VERTICAL);
        rightCol.setClipChildren(false);
        rightCol.setClipToPadding(false);
        if (landscape) {
            rightCol.setLayoutParams(new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.0f));
        } else {
            rightCol.setLayoutParams(new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        }

        TextView actionHeader = makeSectionLabel("遥控器操作（方向键移动，确定键执行）");
        actionHeader.setPadding(dp(2), 0, 0, dp(10));
        rightCol.addView(actionHeader);

        grantButton = makeRemoteButton("授权蓝牙与通知权限", dp(10), true, v -> requestMissingPermissions());
        rightCol.addView(grantButton);
        micState = makeSectionLabel("");
        rightCol.addView(micState);
        testMicButton = makeRemoteButton("机身麦克风自检 · 8 秒，仅本机", dp(8), false, v -> testMic());
        rightCol.addView(testMicButton);
        LinearLayout micRow = new LinearLayout(this);
        micButton = makeGridButton("开启机身麦克风", true, v -> {
            if (MicService.armed) {
                stopService(new Intent(this, MicService.class));
            } else {
                new android.app.AlertDialog.Builder(this).setTitle("允许配对电脑使用机身麦克风？")
                    .setMessage("连接后会持续向配对电脑发送加密声音，包括切到 HDMI 或 DP 后。可随时在这里或通知中关闭。")
                    .setNegativeButton("取消", null).setPositiveButton("开启", (d, w) -> enableMic()).show();
            }
        });
        micRow.addView(micButton);
        micRow.addView(makeGridButton("麦克风配对码", false, v -> showMicCode()));
        rightCol.addView(micRow);

        // 2-column row: LAN toggle | BLE toggle
        LinearLayout toggleRow = makeButtonRow(dp(10));
        lanToggleButton = makeGridButton("局域网控制", true, v -> {
            setLanEnabled(this, !isLanEnabled(this));
            BleControlService.requestCheck(this);
            refreshUi();
        });
        bleToggleButton = makeGridButton("蓝牙控制", false, v -> {
            setBleEnabled(this, !isBleEnabled(this));
            BleControlService.requestCheck(this);
            refreshUi();
        });
        toggleRow.addView(lanToggleButton);
        toggleRow.addView(bleToggleButton);
        rightCol.addView(toggleRow);

        // 2-column row: Reset token | Restart/Check service
        LinearLayout quickRow = makeButtonRow(dp(10));
        Button resetTokenBtn = makeGridButton("重新生成随机 Token", true, v -> {
            String next = resetToken(this);
            Toast.makeText(this, "已生成新 Token：" + next, Toast.LENGTH_LONG).show();
            refreshUi();
        });
        Button checkBtn = makeGridButton("重新检测并启动服务", false, v -> {
            BleControlService.requestCheck(this);
            Toast.makeText(this, "已触发服务自检", Toast.LENGTH_SHORT).show();
            refreshUi();
        });
        quickRow.addView(resetTokenBtn);
        quickRow.addView(checkBtn);
        rightCol.addView(quickRow);

        // Full-width system settings buttons
        rightCol.addView(makeRemoteButton("打开无障碍设置（后台切源与待机保活）", dp(10), false,
                v -> openAccessibilitySettings()));
        rightCol.addView(makeRemoteButton("打开电池优化设置（可选，防止杀后台）", 0, false,
                v -> openBatterySettings()));

        rightCol.addView(makeRemoteButton("检查更新 · USB 测试版", dp(10), false,
                v -> updater.check(this)));
        rightCol.addView(makeRemoteButton("一键诊断 · 不采集声音", dp(10), false,
                v -> showDiagnostics()));
        body.addView(rightCol);
        root.addView(body);

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setBackgroundColor(Color.parseColor("#11141A"));
        scroll.setClipChildren(false);
        scroll.setClipToPadding(false);
        scroll.addView(root);
        setContentView(scroll);
    }

    private String resolveModelHeader() {
        String name = null;
        try {
            name = Settings.Global.getString(getContentResolver(), "device_name");
        } catch (RuntimeException ignored) {}
        if (name == null || name.trim().isEmpty()) name = Build.MODEL;
        if (name == null || name.trim().isEmpty()) name = "小米显示器";
        String ver = "";
        try {
            ver = " · v" + getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (Exception ignored) {}
        return name.trim() + ver;
    }

    private LinearLayout makeCard(int bottomMargin) {
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(18), dp(14), dp(18), dp(14));
        GradientDrawable bg = new GradientDrawable();
        bg.setCornerRadius(dp(12));
        bg.setColor(Color.parseColor("#1B202B"));
        bg.setStroke(dp(1), Color.parseColor("#2A3242"));
        card.setBackground(bg);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = bottomMargin;
        card.setLayoutParams(lp);
        return card;
    }

    private TextView makeSectionLabel(String text) {
        TextView tv = new TextView(this);
        tv.setText(text);
        tv.setTextSize(12);
        tv.setTextColor(Color.parseColor("#94A3B8"));
        return tv;
    }

    private LinearLayout makeButtonRow(int bottomMargin) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setClipChildren(false);
        row.setClipToPadding(false);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = bottomMargin;
        row.setLayoutParams(lp);
        return row;
    }

    private StateListDrawable makeButtonBackground(boolean warningStyle) {
        GradientDrawable normal = new GradientDrawable();
        normal.setCornerRadius(dp(10));
        normal.setColor(Color.parseColor(warningStyle ? "#452709" : "#222836"));
        normal.setStroke(dp(1), Color.parseColor(warningStyle ? "#92400E" : "#374151"));

        GradientDrawable focused = new GradientDrawable();
        focused.setCornerRadius(dp(10));
        focused.setColor(Color.parseColor(warningStyle ? "#D97706" : "#1D6FE2"));
        focused.setStroke(dp(3), Color.parseColor(warningStyle ? "#FDE68A" : "#93D5FF"));

        GradientDrawable pressed = new GradientDrawable();
        pressed.setCornerRadius(dp(10));
        pressed.setColor(Color.parseColor(warningStyle ? "#B45309" : "#1557B0"));
        pressed.setStroke(dp(3), Color.WHITE);

        StateListDrawable states = new StateListDrawable();
        states.addState(new int[]{android.R.attr.state_pressed}, pressed);
        states.addState(new int[]{android.R.attr.state_focused}, focused);
        states.addState(new int[]{android.R.attr.state_selected}, focused);
        states.addState(new int[]{}, normal);
        return states;
    }

    private void styleRemoteButton(Button button, boolean warningStyle) {
        button.setAllCaps(false);
        button.setTextSize(15);
        button.setTextColor(Color.parseColor("#E2E8F0"));
        button.setGravity(Gravity.CENTER);
        button.setPadding(dp(14), dp(12), dp(14), dp(12));
        button.setMinHeight(dp(52));
        button.setBackground(makeButtonBackground(warningStyle));
        button.setStateListAnimator(null);
        button.setFocusable(true);
        button.setFocusableInTouchMode(false);
        button.setOnFocusChangeListener((v, hasFocus) -> {
            Button b = (Button) v;
            b.setTextColor(hasFocus ? Color.WHITE : Color.parseColor("#E2E8F0"));
            b.setTypeface(hasFocus ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            b.animate()
                    .scaleX(hasFocus ? 1.03f : 1.0f)
                    .scaleY(hasFocus ? 1.03f : 1.0f)
                    .setDuration(100)
                    .start();
            b.setElevation(hasFocus ? dp(8) : 0f);
        });
    }

    private Button makeRemoteButton(String label, int bottomGap, boolean warningStyle, View.OnClickListener listener) {
        Button button = new Button(this);
        button.setText(label);
        styleRemoteButton(button, warningStyle);
        button.setOnClickListener(listener);
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
        params.bottomMargin = bottomGap;
        button.setLayoutParams(params);
        return button;
    }

    private Button makeGridButton(String label, boolean isLeft, View.OnClickListener listener) {
        Button button = new Button(this);
        button.setText(label);
        styleRemoteButton(button, false);
        button.setOnClickListener(listener);
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
        if (isLeft) params.rightMargin = dp(10);
        button.setLayoutParams(params);
        return button;
    }

    @Override
    protected void onStart() {
        super.onStart();
        nextAddressCheck = 0;
        if (isBleEnabled(this) && !BleControlService.hasBluetoothPermissions(this)) {
            if (!promptedPermissions) {
                promptedPermissions = true;
                requestMissingPermissions();
            }
        }
        BleControlService.requestCheck(this);
        refreshUi();
        if (!initialFocusSet) {
            initialFocusSet = true;
            View first = (grantButton != null && grantButton.getVisibility() == View.VISIBLE)
                    ? grantButton : lanToggleButton;
            if (first != null) first.post(first::requestFocus);
        }
        ui.postDelayed(update, 1_000);
    }

    @Override
    protected void onPause() {
        if (micCheck != null) {
            micCheck.close();
            micCheck = null;
        }
        super.onPause();
    }

    @Override
    protected void onStop() {
        ui.removeCallbacks(update);
        super.onStop();
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == 1473) {
            if (grantResults.length == 1 && grantResults[0] == PackageManager.PERMISSION_GRANTED)
                testMic();
            else Toast.makeText(this, "自检需要录音权限", Toast.LENGTH_LONG).show();
            return;
        }
        if (requestCode == 1472) {
            if (grantResults.length == 2 && grantResults[0] == 0 && grantResults[1] == 0) enableMic();
            else Toast.makeText(this, "需要录音和通知权限才能使用麦克风", Toast.LENGTH_LONG).show();
            return;
        }
        if (requestCode != REQUEST_PERMISSIONS) return;
        if (BleControlService.hasBluetoothPermissions(this)) {
            BleControlService.requestCheck(this);
        } else {
            Toast.makeText(this, "未授予蓝牙权限，仅局域网控制可用", Toast.LENGTH_LONG).show();
            BleControlService.requestCheck(this);
        }
        refreshUi();
    }

    private void requestMissingPermissions() {
        List<String> missing = new ArrayList<>();
        for (String permission : RUNTIME_PERMISSIONS) {
            if (checkSelfPermission(permission) != PackageManager.PERMISSION_GRANTED) {
                missing.add(permission);
            }
        }
        if (missing.isEmpty()) {
            BleControlService.requestCheck(this);
            refreshUi();
            return;
        }
        requestPermissions(missing.toArray(new String[0]), REQUEST_PERMISSIONS);
    }

    private void openAccessibilitySettings() {
        if (!tryStartActivity(new Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS))) {
            Toast.makeText(this, "当前系统未提供无障碍设置入口，可使用桌面端一键部署启用", Toast.LENGTH_LONG).show();
        }
    }

    private void openBatterySettings() {
        Intent direct = new Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS,
                Uri.parse("package:" + getPackageName()));
        if (tryStartActivity(direct)) return;
        if (!tryStartActivity(new Intent(Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS))) {
            Toast.makeText(this, "当前系统未提供电池优化设置入口", Toast.LENGTH_LONG).show();
        }
    }

    private boolean tryStartActivity(Intent intent) {
        try {
            startActivity(intent);
            return true;
        } catch (RuntimeException error) {
            return false;
        }
    }

    private void testMic() {
        if (MicService.armed) {
            Toast.makeText(this, "请先关闭麦克风共享", Toast.LENGTH_LONG).show();
            return;
        }
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO}, 1473);
            return;
        }
        micCheck = new MicCheck(this);
        micCheck.show();
    }

    private final TvUpdate updater = new TvUpdate();

    private void enableMic() {
        if (!isLanEnabled(this)) {
            Toast.makeText(this, "请先开启局域网控制", Toast.LENGTH_LONG).show();
            return;
        }
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED ||
                checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO, Manifest.permission.POST_NOTIFICATIONS}, 1472);
            return;
        }
        try { startForegroundService(new Intent(this, MicService.class)); }
        catch (RuntimeException e) { Toast.makeText(this, "请在显示器前台开启麦克风", Toast.LENGTH_LONG).show(); }
    }

    private void showMicCode() {
        String code = MicService.code(this, false);
        android.app.AlertDialog.Builder b = new android.app.AlertDialog.Builder(this)
                .setTitle("电脑端输入此独立配对码，请勿分享")
                .setMessage(code.isEmpty() ? "无法保存配对码" : code.replaceAll("(.{4})(?!$)", "$1 "))
                .setPositiveButton("关闭", null);
        if (!MicService.armed) b.setNeutralButton("重置并撤销旧配对", (d,w) -> {
            MicService.code(this, true);
            showMicCode();
        });
        android.app.AlertDialog dialog = b.create();
        dialog.getWindow().addFlags(WindowManager.LayoutParams.FLAG_SECURE);
        dialog.show();
    }

    private void showDiagnostics() {
        boolean permission=checkSelfPermission(Manifest.permission.RECORD_AUDIO)==PackageManager.PERMISSION_GRANTED;
        boolean builtin=false;
        try {
            for(android.media.AudioDeviceInfo d:getSystemService(android.media.AudioManager.class)
                    .getDevices(android.media.AudioManager.GET_DEVICES_INPUTS))
                if(d.getType()==android.media.AudioDeviceInfo.TYPE_BUILTIN_MIC)builtin=true;
        } catch(RuntimeException ignored){}
        String version="unknown";
        try {version=getPackageManager().getPackageInfo(getPackageName(),0).versionName;}
        catch(PackageManager.NameNotFoundException ignored){}
        boolean lan=isLanEnabled(this);
        boolean address=getLocalIpv4()!=null;
        String tip=!lan?"请开启局域网控制":!address?"请检查网络连接":!permission?"请在开启机身麦克风时授权":
                !builtin?"未检测到机身输入，请检查系统隐私开关":!MicService.armed?"共享未开启，可先运行机身麦克风自检":
                "请在电脑端检查麦克风连接和录音设备";
        String report="TV "+version+" · Android API "+Build.VERSION.SDK_INT+
                "\n局域网控制 "+(lan?"开":"关")+" · 网络地址 "+(address?"有":"无")+
                "\n录音权限 "+(permission?"已授权":"未授权")+" · 内置输入 "+(builtin?"可见":"未发现")+
                "\n麦克风共享 "+(MicService.armed?"开启":"关闭")+
                "\n无障碍保活 "+(isAccessibilityEnabled()?"开":"关")+" · 省电豁免 "+(isBatteryOptimizationIgnored()?"有":"无")+
                "\n\n"+tip;
        new android.app.AlertDialog.Builder(this).setTitle("本机诊断 · 无配对码和地址")
            .setMessage(report).setPositiveButton("关闭",null).show();
    }

    private long nextAddressCheck;
    private String cachedAddress;
    private int previousBadge = -1;
    private static void textIfChanged(TextView view, String value) {
        if (!android.text.TextUtils.equals(view.getText(),value)) view.setText(value);
    }

    private void refreshUi() {
        testMicButton.setEnabled(!MicService.armed);
        textIfChanged(micButton, MicService.armed ? "关闭机身麦克风" : "开启机身麦克风");
        textIfChanged(micState, "麦克风 · " + MicService.status);
        boolean btReady = BleControlService.hasBluetoothPermissions(this);
        boolean lanOn = isLanEnabled(this);
        boolean bleOn = isBleEnabled(this);
        boolean accEnabled = isAccessibilityEnabled();
        boolean batteryExempt = isBatteryOptimizationIgnored();

        grantButton.setVisibility((!bleOn || btReady) ? View.GONE : View.VISIBLE);
        textIfChanged(lanToggleButton, lanOn ? "局域网控制\n● 已开启" : "局域网控制\n○ 已关闭");
        textIfChanged(bleToggleButton, bleOn ? "蓝牙控制\n● 已开启" : "蓝牙控制\n○ 已关闭");

        textIfChanged(tokenValueView, token(this));
        long now = android.os.SystemClock.elapsedRealtime();
        if (now >= nextAddressCheck) {
            cachedAddress = getLocalIpv4();
            nextAddressCheck = now + 5000;
        }
        String ip = cachedAddress;
        textIfChanged(lanAddrValueView, (ip != null && !ip.isEmpty())
                ? (ip + ":" + LanControlServer.TCP_PORT)
                : "未获取到局域网 IP");

        // Header badge
        int badge = (lanOn ? 1 : 0) | (bleOn && btReady ? 2 : 0);
        if (badge != previousBadge) {
            previousBadge = badge;
            boolean anyRunning = badge != 0;
            GradientDrawable badgeBg = new GradientDrawable();
            badgeBg.setCornerRadius(dp(99));
            badgeBg.setColor(Color.parseColor(anyRunning ? "#123524" : "#372125"));
            headerBadge.setBackground(badgeBg);
            headerBadge.setTextColor(Color.parseColor(anyRunning ? "#6EE7B7" : "#FCA5A5"));
            if (badge == 3) headerBadge.setText("● 局域网 + 蓝牙运行中");
            else if (lanOn) headerBadge.setText("● 仅局域网运行中");
            else if (badge == 2) headerBadge.setText("● 仅蓝牙运行中");
            else headerBadge.setText("○ 服务已全部关闭");
        }

        StringBuilder sb = new StringBuilder();
        sb.append("局域网服务：").append(BleControlService.lanStatus).append('\n');
        sb.append("蓝牙服务：").append(BleControlService.status).append('\n');
        sb.append("蓝牙权限：").append(btReady ? "已授权" : "未授权（仅影响蓝牙）").append('\n');
        sb.append("无障碍保活：").append(accEnabled ? "已开启" : "未开启（建议开启）").append('\n');
        sb.append("电池优化：").append(batteryExempt ? "已忽略省电限制" : "默认（可选）");
        textIfChanged(statusView, sb.toString());
    }

    private boolean isAccessibilityEnabled() {
        String enabled = Settings.Secure.getString(getContentResolver(), Settings.Secure.ENABLED_ACCESSIBILITY_SERVICES);
        if (enabled == null || enabled.isEmpty()) return false;
        String pkg = getPackageName();
        String shortName = pkg + "/.KeepAliveAccessibilityService";
        String fullName = pkg + "/" + KeepAliveAccessibilityService.class.getName();
        for (String item : enabled.split(":")) {
            if (shortName.equals(item) || fullName.equals(item)) return true;
        }
        return false;
    }

    private boolean isBatteryOptimizationIgnored() {
        PowerManager pm = getSystemService(PowerManager.class);
        return pm != null && pm.isIgnoringBatteryOptimizations(getPackageName());
    }

    static String getLocalIpv4() {
        try {
            String fallback = null;
            for (NetworkInterface nif : Collections.list(NetworkInterface.getNetworkInterfaces())) {
                if (!nif.isUp() || nif.isLoopback()) continue;
                for (InetAddress addr : Collections.list(nif.getInetAddresses())) {
                    if (addr instanceof Inet4Address && !addr.isLoopbackAddress() && addr.isSiteLocalAddress()) {
                        String ip = addr.getHostAddress();
                        String name = nif.getName();
                        if (name != null && (name.startsWith("wlan") || name.startsWith("eth"))) {
                            return ip;
                        }
                        if (fallback == null) fallback = ip;
                    }
                }
            }
            return fallback;
        } catch (Exception ignored) {
            return null;
        }
    }

    static String generateRandomToken() {
        SecureRandom rng = new SecureRandom();
        StringBuilder sb = new StringBuilder(RANDOM_TOKEN_LEN);
        for (int i = 0; i < RANDOM_TOKEN_LEN; i++) {
            sb.append(TOKEN_ALPHABET.charAt(rng.nextInt(TOKEN_ALPHABET.length())));
        }
        return sb.toString();
    }

    static synchronized String token(Context context) {
        SharedPreferences prefs = preferences(context);
        String existing = prefs.getString(TOKEN_KEY, null);
        if (existing != null && !existing.isEmpty()) return existing;
        String generated = generateRandomToken();
        prefs.edit().putString(TOKEN_KEY, generated).commit();
        return generated;
    }

    static synchronized String resetToken(Context context) {
        String generated = generateRandomToken();
        preferences(context).edit().putString(TOKEN_KEY, generated).commit();
        BleControlService.requestCheck(context);
        return generated;
    }

    static boolean isLanEnabled(Context context) {
        return preferences(context).getBoolean(LAN_ENABLED_KEY, true);
    }

    static void setLanEnabled(Context context, boolean enabled) {
        preferences(context).edit().putBoolean(LAN_ENABLED_KEY, enabled).commit();
        if (!enabled) context.stopService(new Intent(context, MicService.class));
    }

    static boolean isBleEnabled(Context context) {
        return preferences(context).getBoolean(BLE_ENABLED_KEY, true);
    }

    static void setBleEnabled(Context context, boolean enabled) {
        preferences(context).edit().putBoolean(BLE_ENABLED_KEY, enabled).commit();
    }

    private static SharedPreferences preferences(Context context) {
        return context.createDeviceProtectedStorageContext()
                .getSharedPreferences("ble_control", Context.MODE_PRIVATE);
    }

    public static final class TokenReceiver extends BroadcastReceiver {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (!SET_TOKEN.equals(intent.getAction())) return;
            String token = decodeToken(intent.getStringExtra("token_hex"));
            if (token == null || !preferences(context).edit().putString(TOKEN_KEY, token).commit()) {
                setResultCode(Activity.RESULT_CANCELED);
                return;
            }
            if (intent.hasExtra("lan_enabled")) {
                setLanEnabled(context, intent.getBooleanExtra("lan_enabled", true));
            }
            if (intent.hasExtra("ble_enabled")) {
                setBleEnabled(context, intent.getBooleanExtra("ble_enabled", true));
            }
            BleControlService.requestCheck(context);
            setResultCode(Activity.RESULT_OK);
        }

        private static String decodeToken(String hex) {
            if (hex == null || hex.length() < 2 || hex.length() > 226 || hex.length() % 2 != 0) return null;
            byte[] bytes = new byte[hex.length() / 2];
            for (int i = 0; i < bytes.length; i++) {
                int high = Character.digit(hex.charAt(i * 2), 16);
                int low = Character.digit(hex.charAt(i * 2 + 1), 16);
                if (high < 0 || low < 0) return null;
                int value = (high << 4) | low;
                if (value < 32 || value == 127) return null;
                bytes[i] = (byte) value;
            }
            return new String(bytes, StandardCharsets.UTF_8);
        }
    }
}
