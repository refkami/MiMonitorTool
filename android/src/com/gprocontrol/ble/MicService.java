package com.gprocontrol.ble;

import android.app.*;
import android.content.*;
import android.content.pm.ServiceInfo;
import android.os.*;
import java.io.*;
import java.net.*;
import java.security.SecureRandom;
import java.util.*;
import java.util.concurrent.*;

public final class MicService extends Service {
    private static final String CHANNEL = "gpro_mic";
    private static final int ID = 274;
    static volatile boolean armed;
    static volatile String status = "已关闭";
    private volatile boolean closing;
    private volatile ServerSocket listener;
    private volatile Socket peer;
    private volatile long lastWrite;
    private final ScheduledExecutorService watchdog = Executors.newSingleThreadScheduledExecutor();

    // Only the local, visible activity may arm the service. No boot or LAN start path.
    static synchronized String code(Context c, boolean rotate) {
        SharedPreferences p = c.getSharedPreferences("mic", MODE_PRIVATE);
        String text = p.getString("key", "");
        if (rotate || text.isEmpty()) {
            byte[] bytes = new byte[16];
            new SecureRandom().nextBytes(bytes);
            StringBuilder b = new StringBuilder();
            for (byte x : bytes) b.append(String.format(Locale.ROOT, "%02X", x & 255));
            text = b.toString();
            if (!p.edit().putString("key", text).commit()) return "";
        }
        return text;
    }

    private Notification notice(String message) {
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class),
                PendingIntent.FLAG_IMMUTABLE);
        PendingIntent stop = PendingIntent.getService(this, 1, new Intent(this, MicService.class).setAction("stop"),
                PendingIntent.FLAG_IMMUTABLE);
        return new Notification.Builder(this, CHANNEL).setSmallIcon(android.R.drawable.ic_btn_speak_now)
                .setContentTitle("GProControl · 显示器麦克风").setContentText(message)
                .setContentIntent(open).setOngoing(true).setOnlyAlertOnce(true)
                .addAction(new Notification.Action.Builder(null, "关闭麦克风", stop).build()).build();
    }

    private synchronized void update(String message) {
        if (closing || message.equals(status)) return;
        status = message;
        getSystemService(NotificationManager.class).notify(ID, notice(message));
    }

    @Override public IBinder onBind(Intent i) { return null; }
    @Override public int onStartCommand(Intent i, int flags, int id) {
        if (i == null || "stop".equals(i.getAction()) || !MainActivity.isLanEnabled(this)) {
            stopSelf();
            return START_NOT_STICKY;
        }
        if (armed || closing) return START_NOT_STICKY;
        getSystemService(NotificationManager.class).createNotificationChannel(
                new NotificationChannel(CHANNEL, "麦克风状态", NotificationManager.IMPORTANCE_LOW));
        try {
            startForeground(ID, notice("等待配对电脑，尚未采集"),
                    ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE);
        } catch (RuntimeException denied) {
            status = "系统拒绝启动，请在前台授权麦克风";
            stopSelf();
            return START_NOT_STICKY;
        }
        armed = true;
        status = "等待配对电脑，尚未采集";
        new Thread(this::serve, "monitor-microphone").start();
        return START_NOT_STICKY;
    }

    private static void close(Closeable c) {
        if (c != null) try { c.close(); } catch (IOException ignored) {}
    }

    private void serve() {
        try (ServerSocket server = new ServerSocket()) {
            listener = server;
            if (closing) return;
            server.setReuseAddress(true);
            server.bind(new InetSocketAddress(27895), 2);
            while (!closing) {
                try (Socket s = server.accept()) {
                    peer = s;
                    if (closing) return;
                    if (!s.getInetAddress().isSiteLocalAddress()) continue;
                    s.setTcpNoDelay(true);
                    s.setSendBufferSize(8192);
                    s.setSoTimeout(2500);
                    String hex = code(this, false);
                    if (hex.length() != 32) throw new IOException();
                    byte[] key = new byte[16];
                    for (int j=0; j<16; j++) key[j]=(byte)Integer.parseInt(hex.substring(j*2,j*2+2),16);
                    MicStream stream;
                    try { stream = new MicStream(s.getInputStream(), s.getOutputStream(), key); }
                    finally { Arrays.fill(key, (byte)0); }
                    if (closing) return;
                    // Bind each watchdog to its own socket. No scheduled work while waiting.
                    ScheduledFuture<?> timeout = watchdog.scheduleWithFixedDelay(() -> {
                        long t = lastWrite;
                        if (t != 0 && SystemClock.elapsedRealtime() - t > 1800) close(s);
                    }, 500, 500, TimeUnit.MILLISECONDS);
                    try { capture(stream); }
                    finally { timeout.cancel(false); }
                } catch (javax.crypto.AEADBadTagException bad) {
                    update("配对码不匹配，未采集");
                    SystemClock.sleep(500);
                } catch (MicCapture.Unavailable problem) {
                    update(problem.getMessage());
                    SystemClock.sleep(800);
                } catch (IOException e) {
                    if (server.isClosed()) break;
                    update("已断开，等待电脑重连");
                } catch (Exception e) {
                    update("无法采集内置麦克风，请检查权限、隐私开关及系统占用");
                    SystemClock.sleep(800);
                } finally {
                    peer = null;
                    lastWrite = 0;
                }
            }
        } catch (Exception failure) {
            if (!closing) status = "无法启动麦克风服务";
        } finally {
            if (!closing) stopSelf();
        }
    }

    private void capture(MicStream stream) throws Exception {
        int source = MicCapture.selected(this);
        for (int attempt = 0; attempt < 2 && !closing; attempt++) {
            MicLevels.Startup startup = new MicLevels.Startup();
            update((attempt == 0 ? "正在采集" : "原模式连续静音，已切换") + " · " + MicCapture.name(source));
            boolean first = attempt == 0;
            MicCapture.read(this, source, () -> closing || (first && startup.empty), pcm -> {
                startup.observe(pcm);
                lastWrite = SystemClock.elapsedRealtime();
                try { stream.send(pcm); }
                finally { lastWrite = 0; }
            });
            if (closing || !startup.empty) return;
            if (getSystemService(android.media.AudioManager.class).isMicrophoneMute()) {
                throw new MicCapture.Unavailable("M07 · 机身输入全静音，请检查隐私开关和其他录音应用");
            }
            source = source == MicCapture.VOICE ? MicCapture.STANDARD : MicCapture.VOICE;
        }
    }

    @Override public synchronized void onDestroy() {
        closing = true;
        if (armed && !status.startsWith("无法启动")) status = "已关闭";
        armed = false;
        close(listener);
        close(peer);
        watchdog.shutdownNow();
        stopForeground(STOP_FOREGROUND_REMOVE);
        super.onDestroy();
    }
}
