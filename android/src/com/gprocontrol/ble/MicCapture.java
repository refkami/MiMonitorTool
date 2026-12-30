package com.gprocontrol.ble;

import android.content.Context;
import android.media.*;
import android.media.audiofx.*;
import android.os.SystemClock;
import java.util.*;
import java.util.function.BooleanSupplier;

final class MicCapture {
    static final int VOICE = MediaRecorder.AudioSource.VOICE_COMMUNICATION;
    static final int STANDARD = MediaRecorder.AudioSource.MIC;
    static String name(int source) { return source == VOICE ? "通话模式" : "标准模式"; }
    static int selected(Context c) {
        return c.getSharedPreferences("mic", Context.MODE_PRIVATE).getInt("source", VOICE);
    }
    static class Unavailable extends Exception {
        Unavailable(String message) { super(message); }
    }
    interface Sink { void accept(byte[] frame) throws Exception; }

    static void read(Context context, int source, BooleanSupplier stop, Sink sink) throws Exception {
        AudioDeviceInfo mic = null;
        for (AudioDeviceInfo d : context.getSystemService(AudioManager.class).getDevices(AudioManager.GET_DEVICES_INPUTS))
            if (d.getType() == AudioDeviceInfo.TYPE_BUILTIN_MIC) { mic = d; break; }
        if (stop.getAsBoolean()) return;
        if (mic == null) throw new Unavailable("M01 · 系统未提供机身麦克风");
        AudioRecord record;
        try {
            record = new AudioRecord.Builder()
                .setAudioSource(source)
                .setAudioFormat(new AudioFormat.Builder().setSampleRate(MicStream.RATE)
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT).setChannelMask(AudioFormat.CHANNEL_IN_MONO).build())
                .setBufferSizeInBytes(Math.max(MicStream.FRAME*6, AudioRecord.getMinBufferSize(MicStream.RATE,
                        AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT))).build();
        } catch (IllegalArgumentException | UnsupportedOperationException e) {
            throw new Unavailable("M08 · 不支持此音频源或 48 kHz 格式");
        }
        List<AudioEffect> fx = new ArrayList<>();
        try {
            // Firmware can decline a preference but still route to the built-in mic.
            // The actual route is checked before delivering every frame.
            record.setPreferredDevice(mic);
            int session = record.getAudioSessionId();
            // Keep standard capture independent of the communication processing chain.
            if (source == VOICE) {
                try { if (AcousticEchoCanceler.isAvailable()) fx.add(AcousticEchoCanceler.create(session)); } catch (RuntimeException ignored) {}
                try { if (NoiseSuppressor.isAvailable()) fx.add(NoiseSuppressor.create(session)); } catch (RuntimeException ignored) {}
                try { if (AutomaticGainControl.isAvailable()) fx.add(AutomaticGainControl.create(session)); } catch (RuntimeException ignored) {}
            }
            for (AudioEffect effect : fx) if (effect != null) try { effect.setEnabled(true); } catch (RuntimeException ignored) {}
            if (stop.getAsBoolean()) return;
            record.startRecording();
            if (record.getRecordingState() != AudioRecord.RECORDSTATE_RECORDING) throw new Unavailable("M03 · 录音未启动");
            byte[] pcm = new byte[MicStream.FRAME];
            int filled = 0;
            long nextCheck = 0;
            long lastSample = SystemClock.elapsedRealtime();
            while (!stop.getAsBoolean()) {
                int n = record.read(pcm, filled, pcm.length-filled, AudioRecord.READ_NON_BLOCKING);
                if (n < 0) throw new Unavailable("M04 · 系统读取失败");
                if (n == 0) {
                    if (SystemClock.elapsedRealtime() - lastSample > 1500) throw new Unavailable("M05 · 未收到音频帧");
                    // Wait for the outstanding PCM samples, capped for prompt cancellation.
                    int pendingMs = (pcm.length-filled)*1000/(MicStream.RATE*2);
                    SystemClock.sleep(Math.max(1,Math.min(6,pendingMs)));
                    continue;
                }
                lastSample = SystemClock.elapsedRealtime();
                filled += n;
                if (filled < pcm.length) continue;
                filled = 0;
                AudioDeviceInfo route = record.getRoutedDevice();
                if (route == null || route.getType() != AudioDeviceInfo.TYPE_BUILTIN_MIC) throw new Unavailable("M06 · 输入路由并非机身麦克风");
                long now = SystemClock.elapsedRealtime();
                if (now >= nextCheck) {
                    AudioRecordingConfiguration config = record.getActiveRecordingConfiguration();
                    if (config != null && config.isClientSilenced()) throw new Unavailable("M07 · 系统将本应用静音，请检查占用");
                    nextCheck = now + 500;
                }
                if (stop.getAsBoolean()) return;
                sink.accept(pcm);
            }
        } finally {
            for (AudioEffect effect : fx) if (effect != null) try { effect.release(); } catch (RuntimeException ignored) {}
            record.release();
        }
    }

}
