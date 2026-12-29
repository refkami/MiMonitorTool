package com.gprocontrol.ble;

import android.app.*;
import android.content.*;
import android.content.pm.ServiceInfo;
import android.media.*;
import android.media.audiofx.*;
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
    static String code(Context c, boolean rotate) {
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
        if (closing) return;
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
        watchdog.scheduleAtFixedRate(() -> {
            Socket s = peer;
            long t = lastWrite;
            if (t != 0 && SystemClock.elapsedRealtime() - t > 1800) close(s);
        }, 500, 500, TimeUnit.MILLISECONDS);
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
                    MicStream stream = new MicStream(s.getInputStream(), s.getOutputStream(), key);
                    if (!closing) capture(stream);
                } catch (javax.crypto.AEADBadTagException bad) {
                    update("配对码不匹配，未采集");
                    SystemClock.sleep(500);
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
        AudioDeviceInfo mic = null;
        for (AudioDeviceInfo d : getSystemService(AudioManager.class).getDevices(AudioManager.GET_DEVICES_INPUTS))
            if (d.getType() == AudioDeviceInfo.TYPE_BUILTIN_MIC) { mic = d; break; }
        if (mic == null) throw new IllegalStateException();
        AudioRecord record = new AudioRecord.Builder()
                .setAudioSource(MediaRecorder.AudioSource.VOICE_COMMUNICATION)
                .setAudioFormat(new AudioFormat.Builder().setSampleRate(MicStream.RATE)
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT).setChannelMask(AudioFormat.CHANNEL_IN_MONO).build())
                .setBufferSizeInBytes(Math.max(MicStream.FRAME*6, AudioRecord.getMinBufferSize(MicStream.RATE,
                        AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT))).build();
        List<AudioEffect> fx = new ArrayList<>();
        try {
            if (!record.setPreferredDevice(mic)) throw new IllegalStateException();
            int session = record.getAudioSessionId();
            try { if (AcousticEchoCanceler.isAvailable()) fx.add(AcousticEchoCanceler.create(session)); } catch (RuntimeException ignored) {}
            try { if (NoiseSuppressor.isAvailable()) fx.add(NoiseSuppressor.create(session)); } catch (RuntimeException ignored) {}
            try { if (AutomaticGainControl.isAvailable()) fx.add(AutomaticGainControl.create(session)); } catch (RuntimeException ignored) {}
            for (AudioEffect effect : fx) if (effect != null) try { effect.setEnabled(true); } catch (RuntimeException ignored) {}
            if (closing) return;
            update("正在使用机身麦克风 · 点击关闭可停止");
            record.startRecording();
            if (record.getRecordingState() != AudioRecord.RECORDSTATE_RECORDING) throw new IllegalStateException();
            byte[] pcm = new byte[MicStream.FRAME];
            int filled = 0;
            long nextCheck = 0;
            long lastSample = SystemClock.elapsedRealtime();
            while (!closing) {
                int n = record.read(pcm, filled, pcm.length-filled, AudioRecord.READ_NON_BLOCKING);
                if (n < 0) throw new IllegalStateException();
                if (n == 0) {
                    if (SystemClock.elapsedRealtime() - lastSample > 1500) throw new IllegalStateException();
                    SystemClock.sleep(2);
                    continue;
                }
                lastSample = SystemClock.elapsedRealtime();
                filled += n;
                if (filled < pcm.length) continue;
                filled = 0;
                AudioDeviceInfo route = record.getRoutedDevice();
                if (route == null || route.getType() != AudioDeviceInfo.TYPE_BUILTIN_MIC) throw new IllegalStateException();
                long now = SystemClock.elapsedRealtime();
                if (now >= nextCheck) {
                    AudioRecordingConfiguration config = record.getActiveRecordingConfiguration();
                    if (config != null && config.isClientSilenced()) throw new IllegalStateException();
                    nextCheck = now + 500;
                }
                if (closing) return;
                lastWrite = now;
                stream.send(pcm);
                lastWrite = 0;
            }
        } finally {
            for (AudioEffect effect : fx) if (effect != null) try { effect.release(); } catch (RuntimeException ignored) {}
            record.release();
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
