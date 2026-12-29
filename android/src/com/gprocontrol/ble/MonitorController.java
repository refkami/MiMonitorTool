package com.gprocontrol.ble;

import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.media.AudioManager;
import android.os.Build;
import android.os.SystemClock;
import android.provider.Settings;
import android.util.Log;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.BufferedWriter;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.io.OutputStreamWriter;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;

/**
 * Full-featured on-monitor controller combining MonitorSwitch's native Android BLE
 * execution path with Mimonitor_Toolbox's complete MTK JNI / Settings / LED / Audio /
 * Game / Preset hardware mapping for Redmi G Pro 32U (2025 & 2026).
 *
 * Called exclusively on BleControlService's serial worker thread.
 */
final class MonitorController {
    private static final String TAG = "GProControlBLE";
    private static final int MUSIC = AudioManager.STREAM_MUSIC;
    private static final String LAST_SOURCE = "mitv.tvplayer.hdmi.last.source";
    private static final String TV_PLAYER = "com.xiaomi.mitv.tvplayer";
    private static final String CACHE_DIR = "/data/data/mitv.service/cache";
    private static final String MTK_JAR = CACHE_DIR + "/MtkDirectTool.jar";
    private static final String VOL_JAR = CACHE_DIR + "/VolDirectTool.jar";
    private static final String LED_JAR = CACHE_DIR + "/ColorfulLedTool.jar";
    private static final String JNI_RESULT_FILE = CACHE_DIR + "/.jni_result";
    private static final String BATCH_RESULT_DIR = "/sdcard/Download/Mimonitor_Toolbox";
    private static final String BATCH_RESULT_FILE = BATCH_RESULT_DIR + "/.mtk_batch_result.txt";
    private static final String PIC_MODE_ACTION = "com.xiaomi.mitv.action.PIC_MODE_CHANGED";
    private static final String GAME_UI_ACTION = "mitv.picture.change.picmode";
    private static final int DAEMON_PORT = 27891;
    private static final String STANDBY_MASK = "persist.appcontrol_w_mask";
    private static final String STANDBY_MASK_VALUE = "-134250497";
    private static final long STANDBY_INTERVAL_MS = 10 * 60_000L;
    private static final int SOURCE_POLL_MS = 100;
    private static final int SOURCE_TVSERVICE_WAIT_MS = 1200;
    private static final int SOURCE_ACTIVITY_WAIT_MS = 2400;

    private static final String SOUND_OUTPUT_KEY = "mitv.settings.db.sound.device.output_device";
    private static final String MEMC_SETTINGS_KEY = "tv_picture_advance_video_mjc_effect";
    private static final String MEMC_GAME_SETTINGS_KEY = "tv_picture_game_mode_with_memc_switch";
    private static final String MEMC_GAME_PREF_KEY = "tv_picture_advanced_settings_game_mode_with_memc";
    private static final String MEMC_SAVE_KEY = "com.xiaomi.mitv.settings.SAVE_MEMC_VALUE";

    private static final Set<Integer> HDR_MODES = new HashSet<>(Arrays.asList(
            4, 5, 6, 13, 15, 16, 17, 18, 19, 22,
            25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 55, 59, 61, 76));

    private static final Set<Integer> GAME_MODES = new HashSet<>(Arrays.asList(
            10, 13, 16, 25, 26, 27, 28, 29, 64, 65, 66, 67, 68));

    private static final Set<Integer> MEMC_GAME_MODES = new HashSet<>(Arrays.asList(
            4, 10, 13, 15, 16, 19, 25, 26, 27, 28, 29, 64, 65, 66, 67, 68));

    private static final Set<String> ALLOWED_KEYS = new HashSet<>(Arrays.asList(
            "KEYCODE_POWER", "KEYCODE_HOME", "KEYCODE_MENU", "KEYCODE_BACK",
            "KEYCODE_DPAD_UP", "KEYCODE_DPAD_DOWN", "KEYCODE_DPAD_LEFT",
            "KEYCODE_DPAD_RIGHT", "KEYCODE_DPAD_CENTER",
            "KEYCODE_VOLUME_UP", "KEYCODE_VOLUME_DOWN", "KEYCODE_VOLUME_MUTE"));

    private final Context context;
    private final AudioManager audio;
    private boolean mtkDeployed;
    private boolean volDeployed;
    private boolean ledDeployed;
    private long standbyAt;
    private int lastSetBacklight = -1;
    private int lastGlobalBacklightAtSet = -1;

    MonitorController(Context context) {
        this.context = context;
        this.audio = context.getSystemService(AudioManager.class);
    }

    // MARK: Asset Deployment

    boolean predeployJars() {
        boolean mtk = ensureMtkJar();
        boolean vol = ensureVolJar();
        boolean led = ensureLedJar();
        if (mtk) ensureDaemon();
        if (!mtk || !vol || !led) {
            Log.w(TAG, "Partial jar deployment: mtk=" + mtk + " vol=" + vol + " led=" + led);
        }
        return mtk && vol && led;
    }

    private boolean ensureMtkJar() {
        if (mtkDeployed) return true;
        mtkDeployed = deployJar("MtkDirectTool.jar", MTK_JAR);
        return mtkDeployed;
    }

    private boolean ensureVolJar() {
        if (volDeployed) return true;
        volDeployed = deployJar("VolDirectTool.jar", VOL_JAR);
        return volDeployed;
    }

    private boolean ensureLedJar() {
        if (ledDeployed) return true;
        ledDeployed = deployJar("ColorfulLedTool.jar", LED_JAR);
        return ledDeployed;
    }

    private File workDir() {
        File dir = context.getExternalCacheDir();
        if (dir == null) dir = context.getCacheDir();
        if (dir != null && !dir.exists()) dir.mkdirs();
        return dir;
    }

    private boolean deployJar(String asset, String remotePath) {
        if (!TvServiceBridge.isAvailable()) return false;
        File staged = stageAsset(asset);
        if (staged == null) return false;
        boolean copied = TvServiceBridge.runChain(
                new String[]{"cp", staged.getAbsolutePath(), remotePath},
                new String[]{"chmod", "644", remotePath});
        if (!copied) {
            Log.w(TAG, "Failed to deploy " + asset + " -> " + remotePath);
            return false;
        }
        SystemClock.sleep(250);
        return true;
    }

    private File stageAsset(String asset) {
        try {
            File dir = workDir();
            if (dir == null) return null;
            File target = new File(dir, asset);
            try (InputStream input = context.getAssets().open(asset);
                 OutputStream output = new FileOutputStream(target)) {
                byte[] buffer = new byte[8 * 1024];
                int read;
                while ((read = input.read(buffer)) != -1) output.write(buffer, 0, read);
            }
            target.setReadable(true, false);
            return target;
        } catch (IOException | RuntimeException error) {
            Log.w(TAG, "Unable to stage asset " + asset, error);
            return null;
        }
    }

    void ensureStandbyProtection() {
        long now = SystemClock.elapsedRealtime();
        if (standbyAt != 0 && now - standbyAt < STANDBY_INTERVAL_MS) return;
        standbyAt = now;
        TvServiceBridge.runArgs("setprop", STANDBY_MASK, STANDBY_MASK_VALUE);
    }

    // MARK: Persistent MtkDirectTool Localhost Daemon (127.0.0.1:27891, one request per TCP connection)

    private static Socket openDaemonSocket(int connectTimeoutMs) throws IOException {
        Socket sock = new Socket();
        try {
            sock.setTcpNoDelay(true);
            sock.connect(new InetSocketAddress("127.0.0.1", DAEMON_PORT), connectTimeoutMs);
            sock.setSoTimeout(3000);
            return sock;
        } catch (IOException | RuntimeException failure) {
            try { sock.close(); } catch (IOException ignored) {}
            throw failure;
        }
    }

    private static boolean pingDaemon(int connectTimeoutMs) {
        try (Socket sock = openDaemonSocket(connectTimeoutMs);
             BufferedReader in = new BufferedReader(new InputStreamReader(sock.getInputStream(), StandardCharsets.UTF_8));
             BufferedWriter out = new BufferedWriter(new OutputStreamWriter(sock.getOutputStream(), StandardCharsets.UTF_8))) {
            out.write("PING\n");
            out.flush();
            String first = in.readLine();
            boolean ok = first != null && first.startsWith("OK ");
            String line;
            while ((line = in.readLine()) != null) {
                if ("END".equals(line)) break;
            }
            return ok;
        } catch (IOException ignored) {
            return false;
        }
    }

    private boolean ensureDaemon() {
        if (pingDaemon(200)) return true;
        if (!TvServiceBridge.isAvailable() || !ensureMtkJar()) return false;
        Log.i(TAG, "Starting persistent MtkDirectTool daemon on 127.0.0.1:" + DAEMON_PORT);
        if (!TvServiceBridge.startMtkDaemon(MTK_JAR, CACHE_DIR, DAEMON_PORT)) return false;
        long deadline = SystemClock.elapsedRealtime() + 2600L;
        while (SystemClock.elapsedRealtime() < deadline) {
            SystemClock.sleep(120);
            if (pingDaemon(250)) {
                Log.i(TAG, "MtkDirectTool daemon is ready on 127.0.0.1:" + DAEMON_PORT);
                return true;
            }
        }
        Log.w(TAG, "MtkDirectTool daemon did not respond within timeout");
        return false;
    }

    private boolean daemonBatch(String... ops) {
        if (ops == null || ops.length == 0) return true;
        for (int attempt = 0; attempt < 2; attempt++) {
            if (attempt == 1 && !ensureDaemon()) return false;
            try (Socket sock = openDaemonSocket(400);
                 BufferedReader in = new BufferedReader(new InputStreamReader(sock.getInputStream(), StandardCharsets.UTF_8));
                 BufferedWriter out = new BufferedWriter(new OutputStreamWriter(sock.getOutputStream(), StandardCharsets.UTF_8))) {
                out.write("BATCH\n");
                for (String op : ops) {
                    out.write(op);
                    out.write('\n');
                }
                out.write("END\n");
                out.flush();

                boolean sawOk = false;
                boolean sawErr = false;
                String line;
                while ((line = in.readLine()) != null) {
                    if ("END".equals(line)) break;
                    if ("OK".equals(line)) sawOk = true;
                    else if (line.startsWith("ERR") || line.contains(" ERR ")) sawErr = true;
                }
                if (sawOk && !sawErr) return true;
                if (sawErr) {
                    Log.w(TAG, "Daemon BATCH returned error for op=" + ops[0]);
                    return false;
                }
            } catch (IOException error) {
                if (attempt == 1) {
                    Log.w(TAG, "Daemon BATCH IO error: " + error.getMessage());
                }
            }
        }
        return false;
    }

    private Map<String, Integer> daemonQueryJni(String... keys) {
        if (keys == null || keys.length == 0) return new HashMap<>();
        StringBuilder jniLine = new StringBuilder("JNI");
        for (String k : keys) jniLine.append(' ').append(k);
        for (int attempt = 0; attempt < 2; attempt++) {
            if (attempt == 1 && !ensureDaemon()) return null;
            Map<String, Integer> map = new HashMap<>();
            boolean sawEnd = false;
            try (Socket sock = openDaemonSocket(400);
                 BufferedReader in = new BufferedReader(new InputStreamReader(sock.getInputStream(), StandardCharsets.UTF_8));
                 BufferedWriter out = new BufferedWriter(new OutputStreamWriter(sock.getOutputStream(), StandardCharsets.UTF_8))) {
                out.write("QUERY\n");
                out.write(jniLine.toString());
                out.write("\nEND\n");
                out.flush();

                String line;
                while ((line = in.readLine()) != null) {
                    if ("END".equals(line)) {
                        sawEnd = true;
                        break;
                    }
                    if (line.startsWith("J ")) {
                        int eq = line.indexOf('=', 2);
                        if (eq > 2) {
                            String k = line.substring(2, eq).trim();
                            String v = line.substring(eq + 1).trim();
                            if (!v.startsWith("__ERR__")) {
                                try { map.put(k, Integer.parseInt(v)); } catch (NumberFormatException ignored) {}
                            }
                        }
                    }
                }
                if (sawEnd) return map;
            } catch (IOException error) {
                if (attempt == 1) {
                    Log.w(TAG, "Daemon QUERY IO error: " + error.getMessage());
                }
            }
        }
        return null;
    }

    // MARK: Low-level helpers

    private static String readFirstLine(File file) {
        try (BufferedReader br = new BufferedReader(
                new InputStreamReader(new FileInputStream(file), StandardCharsets.UTF_8))) {
            String line = br.readLine();
            return line == null ? "" : line.trim();
        } catch (IOException ignored) {
            return "";
        }
    }

    /**
     * Fallback one-shot MtkDirectTool invocation via TvService when daemon is unavailable.
     */
    private boolean runMtkSync(boolean refreshPq, String... mtkArgs) {
        if (!TvServiceBridge.isAvailable()) return false;
        for (int attempt = 0; attempt < 2; attempt++) {
            if (attempt == 1) {
                mtkDeployed = false;
                Log.w(TAG, "Retrying MtkDirectTool after re-deploying JAR");
            }
            if (!ensureMtkJar()) return false;

            File dir = workDir();
            File localDone = dir != null ? new File(dir, ".jni_done.txt") : null;
            if (localDone != null && localDone.exists()) localDone.delete();

            String[] appProc = new String[4 + mtkArgs.length];
            appProc[0] = "CLASSPATH=" + MTK_JAR;
            appProc[1] = "/system/bin/app_process";
            appProc[2] = CACHE_DIR;
            appProc[3] = "MtkDirectTool";
            System.arraycopy(mtkArgs, 0, appProc, 4, mtkArgs.length);

            boolean sent;
            if (localDone != null) {
                String donePath = localDone.getAbsolutePath();
                if (refreshPq) {
                    sent = TvServiceBridge.runChain(
                            new String[]{"rm", "-f", JNI_RESULT_FILE, donePath},
                            appProc,
                            new String[]{"am", "broadcast", "-a", PIC_MODE_ACTION, "--ei", "picmode", "7"},
                            new String[]{"cp", JNI_RESULT_FILE, donePath},
                            new String[]{"chmod", "644", donePath});
                } else {
                    sent = TvServiceBridge.runChain(
                            new String[]{"rm", "-f", JNI_RESULT_FILE, donePath},
                            appProc,
                            new String[]{"cp", JNI_RESULT_FILE, donePath},
                            new String[]{"chmod", "644", donePath});
                }
            } else if (refreshPq) {
                sent = TvServiceBridge.runChain(
                        appProc,
                        new String[]{"am", "broadcast", "-a", PIC_MODE_ACTION, "--ei", "picmode", "7"});
            } else {
                sent = TvServiceBridge.runArgs(appProc);
            }
            if (!sent) continue;
            if (localDone == null) {
                SystemClock.sleep(450);
                return true;
            }
            long deadline = SystemClock.elapsedRealtime() + 2600L;
            while (SystemClock.elapsedRealtime() < deadline) {
                if (localDone.exists() && localDone.length() > 0) {
                    String res = readFirstLine(localDone);
                    if (!res.isEmpty() && !res.startsWith("ERROR") && !res.startsWith("FATAL")) {
                        return true;
                    }
                    Log.w(TAG, "MtkDirectTool returned error: " + res);
                    break;
                }
                SystemClock.sleep(50);
            }
        }
        return false;
    }

    private boolean jniSet(String key, int value, int updateFlag, boolean refreshPq) {
        String op = "JNI_SET " + key + " " + value + " " + updateFlag;
        if (refreshPq ? daemonBatch(op, "REFRESH_PQ") : daemonBatch(op)) return true;
        return runMtkSync(refreshPq, "set", key, Integer.toString(value), Integer.toString(updateFlag));
    }

    private boolean jniSet(String key, int value, int updateFlag) {
        return jniSet(key, value, updateFlag, false);
    }

    private boolean jniSet(String key, int value) {
        return jniSet(key, value, 3, false);
    }

    private void refreshPictureMode() {
        if (daemonBatch("REFRESH_PQ")) return;
        if (TvServiceBridge.runArgs("am", "broadcast", "-a", PIC_MODE_ACTION, "--ei", "picmode", "7")) return;
        try {
            context.sendBroadcast(new Intent(PIC_MODE_ACTION).putExtra("picmode", 7));
        } catch (RuntimeException error) {
            Log.w(TAG, "Failed to broadcast PIC_MODE_CHANGED", error);
        }
    }

    private void refreshGameUi() {
        if (daemonBatch("REFRESH_GAME_UI")) return;
        if (TvServiceBridge.runArgs("am", "broadcast", "-a", GAME_UI_ACTION, "--user", "all")) return;
        try {
            context.sendBroadcast(new Intent(GAME_UI_ACTION));
        } catch (RuntimeException error) {
            Log.w(TAG, "Failed to broadcast GAME_UI_ACTION", error);
        }
    }

    private boolean putGlobalDirect(String key, int value) {
        try {
            return Settings.Global.putInt(context.getContentResolver(), key, value);
        } catch (RuntimeException ignored) {
            return false;
        }
    }

    private boolean putGlobal(String key, int value) {
        if (putGlobalDirect(key, value)) return true;
        if (daemonBatch("PUT " + key + " " + value)) return true;
        return TvServiceBridge.runArgs("settings", "put", "global", key, Integer.toString(value));
    }

    private int setting(String key, int fallback) {
        return Settings.Global.getInt(context.getContentResolver(), key, fallback);
    }

    private int setting(String key) {
        return setting(key, -1);
    }

    private Map<String, Integer> batchGetJni(String... keys) {
        Map<String, Integer> fast = daemonQueryJni(keys);
        if (fast != null) return fast;

        Map<String, Integer> map = new HashMap<>();
        if (!TvServiceBridge.isAvailable() || keys.length == 0) return map;
        File dir = workDir();
        if (dir == null) return map;
        File localResult = new File(dir, ".mtk_batch_result.txt");
        String localPath = localResult.getAbsolutePath();

        for (int attempt = 0; attempt < 2; attempt++) {
            if (attempt == 1) {
                mtkDeployed = false;
                Log.w(TAG, "Retrying batchGetJni after re-deploying MtkDirectTool.jar");
            }
            if (!ensureMtkJar()) return map;
            if (localResult.exists()) localResult.delete();

            String[] batchCmd = new String[5 + keys.length];
            batchCmd[0] = "CLASSPATH=" + MTK_JAR;
            batchCmd[1] = "/system/bin/app_process";
            batchCmd[2] = CACHE_DIR;
            batchCmd[3] = "MtkDirectTool";
            batchCmd[4] = "batchGet";
            System.arraycopy(keys, 0, batchCmd, 5, keys.length);

            boolean sent = TvServiceBridge.runChain(
                    new String[]{"mkdir", "-p", BATCH_RESULT_DIR},
                    new String[]{"rm", "-f", BATCH_RESULT_FILE, localPath},
                    batchCmd,
                    new String[]{"cp", BATCH_RESULT_FILE, localPath},
                    new String[]{"chmod", "644", localPath});
            if (!sent) continue;

            long deadline = SystemClock.elapsedRealtime() + 3000L;
            while (SystemClock.elapsedRealtime() < deadline) {
                if (localResult.exists() && localResult.length() > 0) break;
                SystemClock.sleep(60);
            }
            if (!localResult.exists() || localResult.length() == 0) continue;

            try (BufferedReader br = new BufferedReader(
                    new InputStreamReader(new FileInputStream(localResult), StandardCharsets.UTF_8))) {
                String line;
                while ((line = br.readLine()) != null) {
                    int eq = line.indexOf('=');
                    if (eq <= 0) continue;
                    String k = line.substring(0, eq).trim();
                    String v = line.substring(eq + 1).trim();
                    if (k.startsWith("__") || v.startsWith("ERROR")) continue;
                    try {
                        map.put(k, Integer.parseInt(v));
                    } catch (NumberFormatException ignored) {
                    }
                }
            } catch (IOException error) {
                Log.w(TAG, "Unable to read local batchGet result", error);
            }
            if (!map.isEmpty()) break;
        }
        return map;
    }

    // MARK: Core Mapping Tables (matching Mimonitor_Toolbox)

    static int xiaomiToMtkColorTemp(int ui) {
        switch (ui) {
            case 0: return 1; // Cool
            case 1: return 2; // Standard
            case 2: return 3; // Warm
            case 3: return 0; // Custom
            case 4: return 4;
            case 5: return 5;
            case 8: return 6; // Original
            default: return -1;
        }
    }

    static int mtkToXiaomiColorTemp(int mtk) {
        switch (mtk) {
            case 1: return 0;
            case 2: return 1;
            case 3: return 2;
            case 0: return 3;
            case 4: return 4;
            case 5: return 5;
            case 6: return 8;
            default: return 0;
        }
    }

    static int hdrToneUiToMtk(int ui) {
        switch (ui) {
            case 0: return 5;
            case 1: return 0;
            case 2: return 2;
            case 3: return 1;
            default: return -1;
        }
    }

    static int hdrToneMtkToUi(int mtk) {
        switch (mtk) {
            case 5: return 0;
            case 0: return 1;
            case 2: return 2;
            case 1: return 3;
            default: return 0;
        }
    }

    static int hdmiEdidFor(boolean mode320, boolean freesync) {
        if (!mode320 && !freesync) return 1;
        if (!mode320) return 3;
        if (!freesync) return 6;
        return 5;
    }

    static boolean isDpSource(int source) {
        return source == 29 || source == 30;
    }

    static boolean isSource(int id) {
        return id == 23 || id == 24 || id == 29 || id == 30;
    }

    static boolean isHdrMode(int mode) {
        return HDR_MODES.contains(mode);
    }

    static boolean isGameMode(int mode) {
        return GAME_MODES.contains(mode);
    }

    // MARK: Input Source

    String switchSource(int id) {
        if (!isSource(id)) return "invalid_argument";
        if (setting(LAST_SOURCE) == id) return null;
        boolean submitted = launchSourceThroughTvService(id);
        if (submitted && waitForSource(id, SOURCE_TVSERVICE_WAIT_MS)) return null;
        if (launchSourceActivity(id)) {
            return waitForSource(id, SOURCE_ACTIVITY_WAIT_MS) ? null : "not_applied";
        }
        return submitted ? "not_applied" : "unsupported";
    }

    private boolean waitForSource(int id, int timeoutMs) {
        long deadline = SystemClock.elapsedRealtime() + timeoutMs;
        while (true) {
            if (setting(LAST_SOURCE) == id) return true;
            long remaining = deadline - SystemClock.elapsedRealtime();
            if (remaining <= 0) return false;
            SystemClock.sleep(Math.min(remaining, SOURCE_POLL_MS));
        }
    }

    private boolean launchSourceThroughTvService(int id) {
        if (!TvServiceBridge.isAvailable()) return false;
        TvServiceBridge.runArgs("am", "force-stop", TV_PLAYER);
        return TvServiceBridge.runArgs("am", "start",
                "-a", TV_PLAYER + ".EXTSRC_PLAY",
                "-n", TV_PLAYER + "/.ExternalSourceActivity",
                "--ei", "input", Integer.toString(id),
                "-f", "0x10000000");
    }

    private boolean launchSourceActivity(int id) {
        Intent intent = new Intent(TV_PLAYER + ".EXTSRC_PLAY")
                .setClassName(TV_PLAYER, TV_PLAYER + ".ExternalSourceActivity")
                .putExtra("input", id)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
        try {
            context.startActivity(intent);
            return true;
        } catch (ActivityNotFoundException | SecurityException error) {
            Log.w(TAG, "Unable to start ExternalSourceActivity", error);
            return false;
        }
    }

    // MARK: Backlight & Volume

    String setBacklight(int level) {
        int value = Math.max(1, Math.min(100, level));
        if (!TvServiceBridge.isAvailable()) return "unsupported";
        if (daemonBatch(
                "JNI_SET g_disp__disp_back_light " + value + " 3",
                "PUT xiaomi_picture_backlight " + value,
                "PUT picture_backlight " + value,
                "REFRESH_PQ")) {
            lastSetBacklight = -1;
            lastGlobalBacklightAtSet = -1;
            return null;
        }
        if (!jniSet("g_disp__disp_back_light", value, 3, true)) return "unavailable";
        int prevGlobal = setting("xiaomi_picture_backlight");
        if (prevGlobal < 1 || prevGlobal > 100) prevGlobal = setting("picture_backlight");
        boolean savedA = putGlobalDirect("xiaomi_picture_backlight", value);
        boolean savedB = putGlobalDirect("picture_backlight", value);
        if (savedA || savedB) {
            lastSetBacklight = -1;
            lastGlobalBacklightAtSet = -1;
        } else {
            lastSetBacklight = value;
            lastGlobalBacklightAtSet = prevGlobal;
        }
        return null;
    }

    String setVolume(int percent) {
        if (audio == null) return "unsupported";
        int max = audio.getStreamMaxVolume(MUSIC);
        if (max <= 0) return "unsupported";
        int clamped = Math.max(0, Math.min(100, percent));
        int target = Math.round(clamped * max / 100f);
        audio.setStreamVolume(MUSIC, target, AudioManager.FLAG_SHOW_UI);
        if (target > 0 && audio.isStreamMute(MUSIC)) {
            audio.adjustStreamVolume(MUSIC, AudioManager.ADJUST_UNMUTE, AudioManager.FLAG_SHOW_UI);
        }
        if (audio.getStreamVolume(MUSIC) == target) return null;
        SystemClock.sleep(100);
        if (audio.getStreamVolume(MUSIC) == target) return null;
        if (!ensureVolJar()) return "not_applied";
        boolean invoked = TvServiceBridge.runArgs(
                "CLASSPATH=" + VOL_JAR, "/system/bin/app_process", CACHE_DIR,
                "VolDirectTool", "set", "3", Integer.toString(target));
        if (!invoked) return "not_applied";
        SystemClock.sleep(100);
        return audio.getStreamVolume(MUSIC) == target ? null : "not_applied";
    }

    String toggleMute() {
        if (audio == null) return "unsupported";
        boolean before = audio.isStreamMute(MUSIC);
        audio.adjustStreamVolume(MUSIC, AudioManager.ADJUST_TOGGLE_MUTE, AudioManager.FLAG_SHOW_UI);
        if (audio.isStreamMute(MUSIC) != before) return null;
        SystemClock.sleep(100);
        if (audio.isStreamMute(MUSIC) != before) return null;
        if (!TvServiceBridge.runArgs("input", "keyevent", "KEYCODE_VOLUME_MUTE")) return "not_applied";
        SystemClock.sleep(100);
        return audio.isStreamMute(MUSIC) != before ? null : "not_applied";
    }

    String setMuted(boolean muted) {
        if (audio == null) return "unsupported";
        if (audio.isStreamMute(MUSIC) == muted) return null;
        int dir = muted ? AudioManager.ADJUST_MUTE : AudioManager.ADJUST_UNMUTE;
        audio.adjustStreamVolume(MUSIC, dir, AudioManager.FLAG_SHOW_UI);
        if (audio.isStreamMute(MUSIC) == muted) return null;
        SystemClock.sleep(100);
        if (audio.isStreamMute(MUSIC) == muted) return null;
        return toggleMute();
    }

    // MARK: Extended Mimonitor_Toolbox Controls

    String setParam(String key, int value) {
        if (key == null || key.isEmpty()) return "invalid_argument";
        switch (key) {
            case "picture_mode":
                return putGlobal("picture_mode", value) ? null : "unavailable";

            case "light_sensor": {
                int v = value == 1 ? 1 : 0;
                if (!jniSet("g_video__light_sensor_switch", v, 1, false)) return "unavailable";
                putGlobal("tv_picture_light_sensor", v);
                return null;
            }

            case "backlight":
                return setBacklight(value);

            case "black_level":
                return (value >= 0 && value <= 100 && putGlobal("picture_brightness", value)) ? null : "invalid_argument";

            case "contrast":
                return (value >= 0 && value <= 100 && putGlobal("picture_contrast", value)) ? null : "invalid_argument";

            case "saturation":
                return (value >= 0 && value <= 100 && putGlobal("picture_saturation", value)) ? null : "invalid_argument";

            case "hue":
                return (value >= 0 && value <= 100 && putGlobal("picture_hue", value)) ? null : "invalid_argument";

            case "sharpness":
                return (value >= 0 && value <= 100 && putGlobal("picture_sharpness", value)) ? null : "invalid_argument";

            case "color_temp": {
                int mtk = xiaomiToMtkColorTemp(value);
                if (mtk < 0) return "invalid_argument";
                if (!jniSet("g_video__clr_temp", mtk, 3, true)) return "unavailable";
                putGlobal("picture_color_temperature", mtk);
                return null;
            }

            case "local_dimming": {
                if (value < 0 || value > 3) return "invalid_argument";
                if (!jniSet("g_video__vid_local_dimming", value, 3, true)) return "unavailable";
                putGlobal("picture_local_dimming", value);
                putGlobal("tv_picture_video_local_dimming", value);
                return null;
            }

            case "hdr_tone_mapping": {
                int mtk = hdrToneUiToMtk(value);
                if (mtk < 0) return "invalid_argument";
                if (daemonBatch(
                        "HDR_TM " + mtk + " 3",
                        "PUT picture_hdr_tone_mapping " + mtk,
                        "PUT settings_display_hdr_color_tone " + value,
                        "REFRESH_PQ")) {
                    return null;
                }
                if (!runMtkSync(true, "setHdrToneMapping", Integer.toString(mtk), "3")) return "unavailable";
                putGlobal("picture_hdr_tone_mapping", mtk);
                putGlobal("settings_display_hdr_color_tone", value);
                return null;
            }

            case "dynamic_definition": {
                int v = value == 1 ? 1 : 0;
                if (!jniSet("g_video__vid_insert_black", v, 3, true)) return "unavailable";
                putGlobal("picture_dynamic_definition", v);
                return null;
            }

            case "black_stretch": {
                if (value < 0 || value > 3) return "invalid_argument";
                Map<String, Integer> cur = batchGetJni("g_video__vid_gamma_mode");
                int gammaVal = cur.containsKey("g_video__vid_gamma_mode")
                        ? cur.get("g_video__vid_gamma_mode") : setting("picture_gamma_mode", 0);
                int gammaMode = gammaVal & 0xFF;
                int packed = ((value & 0xFF) << 8) | gammaMode;
                if (!jniSet("g_video__vid_gamma_mode", packed, 3, true)) return "unavailable";
                putGlobal("picture_gamma_mode", packed);
                return null;
            }

            case "memc": {
                if (value < 0 || value > 4) return "invalid_argument";
                int mode = setting("picture_mode", 14);
                if (MEMC_GAME_MODES.contains(mode)) {
                    if (!jniSet("g_video__vid_game_mode_with_memc_switch", value, 3, true)) return "unavailable";
                    putGlobal(MEMC_GAME_SETTINGS_KEY, value);
                    putGlobal(MEMC_GAME_PREF_KEY, value);
                } else {
                    if (!jniSet("g_video__vid_mjc_effect", value, 3, true)) return "unavailable";
                    putGlobal(MEMC_SETTINGS_KEY, value);
                }
                putGlobal(MEMC_SAVE_KEY, value);
                return null;
            }

            case "response_time": {
                if (value < 1 || value > 3) return "invalid_argument";
                if (!jniSet("g_video__vid_od_response_time", value, 3, true)) return "unavailable";
                putGlobal("picture_response_time", value);
                return null;
            }

            case "gamut": {
                if (value < 0 || value > 7) return "invalid_argument";
                if (!jniSet("g_video__vid_gamut_mapping_mode", value, 3, true)) return "unavailable";
                putGlobal("tv_picture_advanced_video_color_space", value);
                putGlobal("tv_picture_video_color_space", value);
                return null;
            }

            case "freesync":
                return setSyncMode(null, value == 1);

            case "mode_320":
                return setSyncMode(value == 1, null);

            case "crosshair":
                return (value >= 0 && value <= 5) ? putGameUi("front_sight_index", value) : "invalid_argument";

            case "dynamic_crosshair":
                return (value == 0 || value == 1) ? putGameUi("mt_game_dynamic_ft", value) : "invalid_argument";

            case "sniper_scope":
                return (value == 0 || value == 1 || value == 3 || value == 5 || value == 7 || value == 10)
                        ? putGameUi("mt_game_scope", value) : "invalid_argument";

            case "sniper_night":
                return (value == 0 || value == 1) ? putGameUi("mt_game_scope_night", value) : "invalid_argument";

            case "fps_counter":
                return (value >= 0 && value <= 2) ? putGameUi("monitor_menu_fps_counter", value) : "invalid_argument";

            case "fps_counter_legacy":
                return (value == 0 || value == 1) ? putGameUi("key_free_sync_frame_enable", value) : "invalid_argument";

            case "stopwatch":
                return (value == 0 || value == 1) ? putGameUi("monitor_menu_stopwatch", value) : "invalid_argument";

            case "game_timer":
                return (value == 0 || value == 60 || value == 300 || value == 1800 || value == 3600)
                        ? putGameUi("monitor_menu_timer", value) : "invalid_argument";

            case "sound_output": {
                if (value != 0 && value != 3 && value != 5 && value != 8) return "invalid_argument";
                if (daemonBatch("SOUND_OUT " + value, "PUT " + SOUND_OUTPUT_KEY + " " + value)) {
                    return null;
                }
                if (!runMtkSync(false, "setSoundOutput", Integer.toString(value))) return "unavailable";
                putGlobal(SOUND_OUTPUT_KEY, value);
                return null;
            }

            case "volume":
                return setVolume(value);

            case "muted":
                return setMuted(value == 1);

            default:
                return "unknown_command";
        }
    }

    private String putGameUi(String key, int value) {
        if (daemonBatch("PUT " + key + " " + value, "REFRESH_GAME_UI")) return null;
        if (!putGlobal(key, value)) return "unavailable";
        refreshGameUi();
        return null;
    }

    String setSyncMode(Boolean want320, Boolean wantFreesync) {
        int src = setting(LAST_SOURCE, 23);
        if (isDpSource(src)) {
            Map<String, Integer> cur = batchGetJni(
                    "g_fusion_picture__dp_edid_version",
                    "g_video__dp_adaptive_sync",
                    "g_video__freesync_switch");
            boolean needFs = false;
            int targetFs = 0;
            if (wantFreesync != null) {
                targetFs = wantFreesync ? 1 : 0;
                Integer curA = cur.get("g_video__dp_adaptive_sync");
                Integer curB = cur.get("g_video__freesync_switch");
                needFs = (curA == null || curA != targetFs || curB == null || curB != targetFs);
            }
            boolean need320 = false;
            int targetEdid = 2;
            if (want320 != null) {
                targetEdid = want320 ? 3 : 2;
                Integer curEdid = cur.get("g_fusion_picture__dp_edid_version");
                need320 = (curEdid == null || curEdid != targetEdid);
            }
            if (!needFs && !need320) return null;
            if (needFs) {
                boolean refresh = !need320;
                boolean okA = jniSet("g_video__dp_adaptive_sync", targetFs, 3, false);
                boolean okB = jniSet("g_video__freesync_switch", targetFs, 3, refresh);
                if (!okA && !okB) return "unavailable";
            }
            if (need320) {
                if (!jniSet("g_fusion_picture__dp_edid_version", targetEdid, 3, true)) return "unavailable";
            }
            return null;
        }
        Map<String, Integer> cur = batchGetJni("g_fusion_picture__hdmi_edid_version", "g_video__freesync_switch");
        int curEdid = cur.getOrDefault("g_fusion_picture__hdmi_edid_version", -1);
        int curFs = cur.getOrDefault("g_video__freesync_switch", -1);
        boolean knownEdid = (curEdid == 1 || curEdid == 3 || curEdid == 5 || curEdid == 6);
        boolean is320 = want320 != null ? want320 : (curEdid == 5 || curEdid == 6);
        boolean isFs = wantFreesync != null ? wantFreesync
                : (knownEdid ? (curEdid == 3 || curEdid == 5) : (curFs > 0));
        int targetFs = isFs ? 3 : 0;
        int targetEdid = hdmiEdidFor(is320, isFs);
        if (curEdid == targetEdid && curFs == targetFs) {
            return null; // Already at target EDID/FreeSync state — do not trigger HPD black screen
        }
        if (curFs != targetFs) {
            if (!jniSet("g_video__freesync_switch", targetFs, 3, false)) return "unavailable";
        }
        if (curEdid != targetEdid) {
            if (!jniSet("g_fusion_picture__hdmi_edid_version", targetEdid, 3, true)) return "unavailable";
        }
        return null;
    }

    String setColorGains(int r, int g, int b) {
        if (r < 524 || r > 1524 || g < 524 || g > 1524 || b < 524 || b > 1524) return "invalid_argument";
        if (daemonBatch(
                "JNI_SET g_video__clr_temp 0 3",
                "PUT picture_color_temperature 0",
                "COLOR_GAINS " + r + " " + g + " " + b,
                "PUT picture_red_gain " + r,
                "PUT picture_green_gain " + g,
                "PUT picture_blue_gain " + b,
                "REFRESH_PQ")) {
            return null;
        }
        if (!jniSet("g_video__clr_temp", 0, 3, false)) return "unavailable";
        putGlobal("picture_color_temperature", 0);
        if (!runMtkSync(true, "setColorGains",
                Integer.toString(r), Integer.toString(g), Integer.toString(b))) {
            return "unavailable";
        }
        putGlobal("picture_red_gain", r);
        putGlobal("picture_green_gain", g);
        putGlobal("picture_blue_gain", b);
        return null;
    }

    String setScreenLight(int mode, int illumination, int colorTemp, int colorValue) {
        if (mode < 0 || mode > 4 || illumination < 0 || illumination > 14
                || colorTemp < 0 || colorTemp > 2 || colorValue < 0 || colorValue > 4) {
            return "invalid_argument";
        }
        if (!ensureLedJar()) return "unavailable";
        putGlobal("atmosphere_light_switcher_pm2", mode);
        putGlobal("atmosphere_light_illumination", illumination);
        putGlobal("atmosphere_light_color_temp", colorTemp);
        putGlobal("atmosphere_light_color_value", colorValue);
        boolean ok;
        switch (mode) {
            case 0:
                ok = TvServiceBridge.runArgs("CLASSPATH=" + LED_JAR, "/system/bin/app_process", CACHE_DIR,
                        "ColorfulLedTool", "lighting", Integer.toString(illumination), Integer.toString(colorTemp));
                break;
            case 1:
                ok = TvServiceBridge.runArgs("CLASSPATH=" + LED_JAR, "/system/bin/app_process", CACHE_DIR,
                        "ColorfulLedTool", "ambient");
                break;
            case 2:
                ok = TvServiceBridge.runArgs("CLASSPATH=" + LED_JAR, "/system/bin/app_process", CACHE_DIR,
                        "ColorfulLedTool", "solid", Integer.toString(illumination), Integer.toString(colorValue));
                break;
            case 3:
                ok = TvServiceBridge.runArgs("CLASSPATH=" + LED_JAR, "/system/bin/app_process", CACHE_DIR,
                        "ColorfulLedTool", "cycle");
                break;
            default:
                ok = TvServiceBridge.runArgs("CLASSPATH=" + LED_JAR, "/system/bin/app_process", CACHE_DIR,
                        "ColorfulLedTool", "off");
                break;
        }
        return ok ? null : "unavailable";
    }

    /**
     * 2025 Redmi G Pro 27U back RGB atmosphere light:
     * mode: 0=off, 1=solid, 2=breath, 3=rainbow dream, 4=marquee, 5=screen sync
     * color: 0..11 (12 preset colors; hardware value = color + 1 for modes 1/2)
     *
     * Verified from mitvmiddlewareimpl.jar (PictureSettingsManagerImpl.setColorfulLedState):
     * - state == 5 (screen sync): sets MTK JNI g_video__pixel_report_en=1 (does NOT call bspmserver)
     * - state 0..4: must disable g_video__pixel_report_en=0 first, then call bspmserver SetColorfulLed(mode, hwColor)
     */
    String setBackLight(int mode, int color) {
        if (mode < 0 || mode > 5 || color < 0 || color > 11) {
            return "invalid_argument";
        }
        if (mode == 5) {
            putGlobal("atmosphere_light_switcher", 1);
            putGlobal("atmosphere_light_same_color", 1);
            putGlobal("picture_pixel_report_en", 1);
            boolean ok = jniSet("g_video__pixel_report_en", 1, 3, false);
            return ok ? null : "unavailable";
        }
        if (!ensureLedJar()) return "unavailable";
        // Always stop screen-sync pixel reporting first so bspmserver LED state is not overwritten
        jniSet("g_video__pixel_report_en", 0, 3, false);
        putGlobal("atmosphere_light_same_color", 0);
        putGlobal("picture_pixel_report_en", 0);
        if (mode == 0) {
            putGlobal("atmosphere_light_switcher", 0);
            boolean ok = TvServiceBridge.runArgs("CLASSPATH=" + LED_JAR, "/system/bin/app_process", CACHE_DIR,
                    "ColorfulLedTool", "raw", "0", "1");
            return ok ? null : "unavailable";
        }
        putGlobal("atmosphere_light_switcher", 1);
        putGlobal("atmosphere_light_effect", mode - 1);
        if (mode == 1 || mode == 2) {
            putGlobal("atmosphere_light_preset_color", color);
        }
        int hwColor = (mode == 1 || mode == 2) ? (color + 1) : 1;
        boolean ok = TvServiceBridge.runArgs("CLASSPATH=" + LED_JAR, "/system/bin/app_process", CACHE_DIR,
                "ColorfulLedTool", "raw", Integer.toString(mode), Integer.toString(hwColor));
        return ok ? null : "unavailable";
    }

    private int readBackLightMode() {
        if (setting("atmosphere_light_switcher", 0) == 0) return 0;
        if (setting("atmosphere_light_same_color", 0) == 1) return 5;
        int eff = setting("atmosphere_light_effect", 0);
        return Math.max(1, Math.min(4, eff + 1));
    }

    String sendKey(String keycode) {
        if (keycode == null || !ALLOWED_KEYS.contains(keycode)) return "invalid_argument";
        return TvServiceBridge.runArgs("input", "keyevent", keycode) ? null : "unavailable";
    }

    String resetPictureMode() {
        if (!jniSet("g_fusion_picture__pic_reset_def_bypicmode", 0, 3, true)) return "unavailable";
        lastSetBacklight = -1;
        lastGlobalBacklightAtSet = -1;
        return null;
    }

    // MARK: Atomic Preset Group Application (Strict Hardware Order)

    /**
     * Applies a preset group payload in verified hardware order:
     * 1. Input Source (optional)
     * 2. Display Sync (FreeSync & 320Hz — must precede picture_mode!)
     * 3. Picture Mode (resets mode defaults on firmware — must precede picture params!)
     * 4. Picture params (light_sensor, backlight, black_level..sharpness, color_temp,
     *    color_gains, local_dimming, hdr_tone_mapping, dynamic_definition, memc,
     *    response_time, gamut)
     * 5. Game Tools (crosshair, dynamic_crosshair, sniper_scope, sniper_night, fps, stopwatch, timer)
     * 6. Screen Light (4-tuple atomic)
     * 7. Audio (sound_output, volume, muted)
     */
    private static String stateKeyForPayload(String payloadKey) {
        switch (payloadKey) {
            case "picture_mode":       return "pictureMode";
            case "light_sensor":       return "lightSensor";
            case "backlight":          return "backlight";
            case "black_level":        return "blackLevel";
            case "contrast":           return "contrast";
            case "saturation":         return "saturation";
            case "hue":                return "hue";
            case "sharpness":          return "sharpness";
            case "color_temp":         return "colorTemp";
            case "local_dimming":      return "localDimming";
            case "hdr_tone_mapping":   return "hdrToneMapping";
            case "dynamic_definition": return "dynamicDefinition";
            case "black_stretch":      return "blackStretch";
            case "memc":               return "memc";
            case "response_time":      return "responseTime";
            case "gamut":              return "gamut";
            case "crosshair":          return "crosshair";
            case "dynamic_crosshair":  return "dynamicCrosshair";
            case "sniper_scope":       return "sniperScope";
            case "sniper_night":       return "sniperNight";
            case "fps_counter":        return "fpsCounter";
            case "fps_counter_legacy": return "fpsCounterLegacy";
            case "stopwatch":          return "stopwatch";
            case "game_timer":         return "gameTimer";
            case "sound_output":       return "soundOutput";
            default:                   return null;
        }
    }

    private static boolean sameInt(JSONObject cur, String key, int value) {
        return key != null && cur.has(key) && cur.optInt(key, Integer.MIN_VALUE) == value;
    }

    String applyPreset(JSONObject payload, JSONObject replyBody) throws JSONException {
        int applied = 0;
        JSONArray failed = new JSONArray();

        // Snapshot current hardware state once (~40ms via daemon) so unchanged settings are skipped
        JSONObject cur = new JSONObject();
        try {
            addFullState(cur);
        } catch (RuntimeException ignored) {}

        if (payload.has("source")) {
            int targetSrc = payload.getInt("source");
            if (setting(LAST_SOURCE, -1) != targetSrc) {
                String err = switchSource(targetSrc);
                if (err == null) {
                    applied++;
                    cur = new JSONObject();
                } else {
                    failed.put("source:" + err);
                }
            } else {
                applied++;
            }
        }

        Boolean want320 = payload.has("mode_320") ? payload.getInt("mode_320") == 1 : null;
        Boolean wantFs = payload.has("freesync") ? payload.getInt("freesync") == 1 : null;
        if (want320 != null || wantFs != null) {
            String err = setSyncMode(want320, wantFs);
            if (err == null) {
                if (wantFs != null) applied++;
                if (want320 != null) applied++;
            } else {
                failed.put("sync:" + err);
            }
        }

        int effectiveMode = cur.optInt("pictureMode", setting("picture_mode", 14));
        boolean pictureModeChanged = false;
        if (payload.has("picture_mode")) {
            int pm = payload.getInt("picture_mode");
            if (sameInt(cur, "pictureMode", pm)) {
                effectiveMode = pm;
                applied++;
            } else {
                String err = setParam("picture_mode", pm);
                if (err == null) {
                    applied++;
                    effectiveMode = pm;
                    pictureModeChanged = true;
                    SystemClock.sleep(120);
                } else {
                    failed.put("picture_mode:" + err);
                }
            }
        }

        boolean hasCustomGains = payload.has("color_temp") && payload.getInt("color_temp") == 3
                && payload.has("red_gain") && payload.has("green_gain") && payload.has("blue_gain");
        boolean effectiveHdr = isHdrMode(effectiveMode) || cur.optBoolean("isHdr", false);

        String[] pictureOrder = {
                "light_sensor", "backlight", "black_level", "contrast",
                "saturation", "hue", "sharpness", "color_temp"
        };
        for (String key : pictureOrder) {
            if (!payload.has(key)) continue;
            if ("color_temp".equals(key) && hasCustomGains) continue;
            int val = payload.getInt(key);
            if (!pictureModeChanged && sameInt(cur, stateKeyForPayload(key), val)) {
                applied++;
                continue;
            }
            String err = setParam(key, val);
            if (err == null) applied++; else failed.put(key + ":" + err);
        }

        if (hasCustomGains) {
            int r = payload.getInt("red_gain");
            int g = payload.getInt("green_gain");
            int b = payload.getInt("blue_gain");
            if (!pictureModeChanged
                    && sameInt(cur, "colorTemp", 3)
                    && sameInt(cur, "redGain", r)
                    && sameInt(cur, "greenGain", g)
                    && sameInt(cur, "blueGain", b)) {
                applied++;
            } else {
                String err = setColorGains(r, g, b);
                if (err == null) applied++; else failed.put("color_gains:" + err);
            }
        }

        String[] advancedOrder = {
                "local_dimming", "hdr_tone_mapping", "dynamic_definition", "black_stretch",
                "memc", "response_time", "gamut"
        };
        for (String key : advancedOrder) {
            if (!payload.has(key)) continue;
            if ("hdr_tone_mapping".equals(key) && !effectiveHdr) continue;
            int val = payload.getInt(key);
            if (!pictureModeChanged && sameInt(cur, stateKeyForPayload(key), val)) {
                applied++;
                continue;
            }
            String err = setParam(key, val);
            if (err == null) applied++; else failed.put(key + ":" + err);
        }

        String[] gameOrder = {
                "crosshair", "dynamic_crosshair", "sniper_scope", "sniper_night",
                "fps_counter", "fps_counter_legacy", "stopwatch", "game_timer"
        };
        for (String key : gameOrder) {
            if (!payload.has(key)) continue;
            int val = payload.getInt(key);
            if (val != 0 && ("crosshair".equals(key) || "dynamic_crosshair".equals(key)
                    || "sniper_scope".equals(key) || "sniper_night".equals(key))
                    && !isGameMode(effectiveMode)) {
                continue;
            }
            if (sameInt(cur, stateKeyForPayload(key), val)) {
                applied++;
                continue;
            }
            String err = setParam(key, val);
            if (err == null) applied++; else failed.put(key + ":" + err);
        }

        if (payload.has("back_light_mode")) {
            int blm = payload.getInt("back_light_mode");
            int blc = payload.optInt("back_light_color", 0);
            if (sameInt(cur, "backLightMode", blm) && sameInt(cur, "backLightColor", blc)) {
                applied++;
            } else {
                String err = setBackLight(blm, blc);
                if (err == null) applied++; else failed.put("back_light:" + err);
            }
        } else if (payload.has("light_mode")) {
            int lm = payload.getInt("light_mode");
            int li = payload.optInt("light_brightness", 9);
            int lt = payload.optInt("light_temp", 1);
            int lc = payload.optInt("light_color", 0);
            if (sameInt(cur, "lightMode", lm)
                    && sameInt(cur, "lightBrightness", li)
                    && sameInt(cur, "lightTemp", lt)
                    && sameInt(cur, "lightColor", lc)) {
                applied++;
            } else {
                String err = setScreenLight(lm, li, lt, lc);
                if (err == null) applied++; else failed.put("screen_light:" + err);
            }
        }

        if (payload.has("sound_output")) {
            int val = payload.getInt("sound_output");
            if (sameInt(cur, "soundOutput", val)) {
                applied++;
            } else {
                String err = setParam("sound_output", val);
                if (err == null) applied++; else failed.put("sound_output:" + err);
            }
        }
        if (payload.has("volume")) {
            int val = payload.getInt("volume");
            if (sameInt(cur, "volume", val)) {
                applied++;
            } else {
                String err = setVolume(val);
                if (err == null) applied++; else failed.put("volume:" + err);
            }
        }
        if (payload.has("muted")) {
            boolean wantMuted = payload.getInt("muted") == 1;
            if (cur.has("muted") && cur.optBoolean("muted", !wantMuted) == wantMuted) {
                applied++;
            } else {
                String err = setMuted(wantMuted);
                if (err == null) applied++; else failed.put("muted:" + err);
            }
        }

        replyBody.put("applied", applied);
        if (failed.length() > 0) replyBody.put("failed", failed);
        addState(replyBody);
        return failed.length() > 0 && applied == 0 ? "not_applied" : null;
    }

    // MARK: State Queries

    void addState(JSONObject body) throws JSONException {
        addSource(body);
        int bl = setting("xiaomi_picture_backlight");
        if (bl < 1 || bl > 100) bl = setting("picture_backlight");
        if (lastSetBacklight >= 1 && lastSetBacklight <= 100) {
            if (bl == lastGlobalBacklightAtSet) {
                bl = lastSetBacklight;
            } else if (bl >= 1 && bl <= 100) {
                // Settings.Global changed externally (e.g. monitor remote) -> adopt new value.
                lastSetBacklight = -1;
                lastGlobalBacklightAtSet = -1;
            }
        }
        if (bl >= 1 && bl <= 100) body.put("backlight", bl);
        addAudio(body);
        int pm = setting("picture_mode");
        if (pm >= 0) body.put("pictureMode", pm);
        int scenario = setting("picture_preset_scenario");
        if (scenario >= 0) body.put("pictureScenario", scenario);
        int ld = setting("picture_local_dimming");
        if (ld >= 0 && ld <= 3) body.put("localDimming", ld);
        int pOff = setting("power_picture_off", 1);
        body.put("screenOff", pOff == 0);
        body.put("isHdr", isHdrMode(scenario >= 0 ? scenario : pm));
        addDeviceIdentity(body);
    }

    private static String getSystemProp(String key) {
        try {
            Class<?> sp = Class.forName("android.os.SystemProperties");
            Object v = sp.getMethod("get", String.class, String.class).invoke(null, key, "");
            return v != null ? v.toString().trim() : "";
        } catch (Exception ignored) {
            return "";
        }
    }

    private String readMarketName() {
        String name = getSystemProp("ro.product.marketname");
        if (name.isEmpty()) name = getSystemProp("ro.product.odm.marketname");
        if (name.isEmpty()) {
            try {
                String dn = Settings.Global.getString(context.getContentResolver(), Settings.Global.DEVICE_NAME);
                if (dn != null) name = dn.trim();
            } catch (RuntimeException ignored) {}
        }
        return name;
    }

    private String detectModelId(String productModel, String deviceCode, String marketName) {
        String mn = marketName == null ? "" : marketName.toLowerCase(java.util.Locale.ROOT);
        if (mn.contains("p32uea") || mn.contains("32u")) {
            return "32u_2026";
        }
        if (mn.contains("p27uea")) {
            return "27u_2026";
        }
        if (mn.contains("p27uda")) {
            return "27u_2025";
        }
        if (mn.contains("27u")) {
            return mn.contains("2025") ? "27u_2025" : "27u_2026";
        }
        return "";
    }

    private boolean identityCached;
    private String cachedProductModel = "";
    private String cachedDeviceCode = "";
    private String cachedMarketName = "";
    private String cachedModelId = "";

    private void addDeviceIdentity(JSONObject body) throws JSONException {
        if (!identityCached) {
            cachedProductModel = Build.MODEL != null ? Build.MODEL.trim() : "";
            cachedDeviceCode = Build.DEVICE != null ? Build.DEVICE.trim() : "";
            cachedMarketName = readMarketName();
            cachedModelId = detectModelId(cachedProductModel, cachedDeviceCode, cachedMarketName);
            identityCached = true;
        }
        if (!cachedProductModel.isEmpty()) body.put("productModel", cachedProductModel);
        if (!cachedDeviceCode.isEmpty()) body.put("deviceCode", cachedDeviceCode);
        if (!cachedMarketName.isEmpty()) body.put("marketName", cachedMarketName);
        if (!cachedModelId.isEmpty()) body.put("modelId", cachedModelId);
    }

    void addFullState(JSONObject body) throws JSONException {
        addState(body);
        int source = setting(LAST_SOURCE, 23);
        Map<String, Integer> jni = batchGetJni(
                "g_disp__disp_back_light",
                "g_video__vid_local_dimming",
                "g_video__clr_temp",
                "g_video__vid_gamut_mapping_mode",
                "g_video__vid_hdr_tone_mapping_mode",
                "g_video__light_sensor_switch",
                "g_video__vid_gamma_mode",
                "g_video__vid_mjc_effect",
                "g_video__vid_game_mode_with_memc_switch",
                "g_fusion_picture__hdmi_edid_version",
                "g_video__freesync_switch",
                "g_fusion_picture__dp_edid_version",
                "g_video__dp_adaptive_sync");

        if (jni.containsKey("g_disp__disp_back_light")) {
            int hwBl = jni.get("g_disp__disp_back_light");
            if (hwBl >= 1 && hwBl <= 100) {
                body.put("backlight", hwBl);
                if (lastSetBacklight >= 1) lastSetBacklight = hwBl;
            }
        }
        int ld = jni.containsKey("g_video__vid_local_dimming")
                ? jni.get("g_video__vid_local_dimming") : setting("picture_local_dimming", 0);
        body.put("localDimming", Math.max(0, Math.min(3, ld)));

        int ctMtk = jni.containsKey("g_video__clr_temp")
                ? jni.get("g_video__clr_temp") : setting("picture_color_temperature", 2);
        body.put("colorTemp", mtkToXiaomiColorTemp(ctMtk));

        int gamut = jni.containsKey("g_video__vid_gamut_mapping_mode")
                ? jni.get("g_video__vid_gamut_mapping_mode")
                : setting("tv_picture_advanced_video_color_space", 0);
        body.put("gamut", gamut);

        int hdrToneMtk = jni.containsKey("g_video__vid_hdr_tone_mapping_mode")
                ? jni.get("g_video__vid_hdr_tone_mapping_mode") : setting("picture_hdr_tone_mapping", 5);
        body.put("hdrToneMapping", hdrToneMtkToUi(hdrToneMtk));

        int ls = jni.containsKey("g_video__light_sensor_switch")
                ? jni.get("g_video__light_sensor_switch") : setting("tv_picture_light_sensor", 0);
        body.put("lightSensor", ls == 1 ? 1 : 0);

        int pm = body.optInt("pictureMode", 14);
        boolean isMemcGame = MEMC_GAME_MODES.contains(pm);
        String memcKey = isMemcGame
                ? "g_video__vid_game_mode_with_memc_switch" : "g_video__vid_mjc_effect";
        String memcSettingFallback = isMemcGame ? MEMC_GAME_SETTINGS_KEY : MEMC_SETTINGS_KEY;
        int memc = jni.containsKey(memcKey) ? jni.get(memcKey) : setting(memcSettingFallback, 0);
        body.put("memc", Math.max(0, Math.min(4, memc)));

        if (isDpSource(source)) {
            if (jni.containsKey("g_fusion_picture__dp_edid_version")) {
                body.put("mode320", jni.get("g_fusion_picture__dp_edid_version") == 3 ? 1 : 0);
            }
            if (jni.containsKey("g_video__dp_adaptive_sync")) {
                body.put("freesync", jni.get("g_video__dp_adaptive_sync") != 0 ? 1 : 0);
            } else if (jni.containsKey("g_video__freesync_switch")) {
                body.put("freesync", jni.get("g_video__freesync_switch") != 0 ? 1 : 0);
            }
        } else {
            Integer hdmiEdid = jni.get("g_fusion_picture__hdmi_edid_version");
            Integer hdmiFs = jni.get("g_video__freesync_switch");
            if (hdmiEdid != null) {
                body.put("mode320", (hdmiEdid == 5 || hdmiEdid == 6) ? 1 : 0);
            }
            boolean knownEdid = hdmiEdid != null
                    && (hdmiEdid == 1 || hdmiEdid == 3 || hdmiEdid == 5 || hdmiEdid == 6);
            if (knownEdid || hdmiFs != null) {
                boolean fsOn = (hdmiFs != null && hdmiFs != 0)
                        || (knownEdid && (hdmiEdid == 3 || hdmiEdid == 5));
                body.put("freesync", fsOn ? 1 : 0);
            }
        }

        body.put("blackLevel", setting("picture_brightness", 50));
        body.put("contrast", setting("picture_contrast", 50));
        body.put("saturation", setting("picture_saturation", 50));
        body.put("hue", setting("picture_hue", 50));
        body.put("sharpness", setting("picture_sharpness", 50));
        body.put("redGain", setting("picture_red_gain", 1024));
        body.put("greenGain", setting("picture_green_gain", 1024));
        body.put("blueGain", setting("picture_blue_gain", 1024));
        body.put("dynamicDefinition", setting("picture_dynamic_definition", 0));
        int gammaVal = jni.containsKey("g_video__vid_gamma_mode")
                ? jni.get("g_video__vid_gamma_mode") : setting("picture_gamma_mode", 0);
        int bs = (gammaVal >> 8) & 0xFF;
        body.put("blackStretch", Math.max(0, Math.min(3, bs)));
        body.put("responseTime", setting("picture_response_time", 2));

        body.put("crosshair", setting("front_sight_index", 0));
        body.put("dynamicCrosshair", setting("mt_game_dynamic_ft", 0));
        body.put("sniperScope", setting("mt_game_scope", 0));
        body.put("sniperNight", setting("mt_game_scope_night", 0));
        body.put("fpsCounter", setting("monitor_menu_fps_counter", 0));
        body.put("fpsCounterLegacy", setting("key_free_sync_frame_enable", 0));
        body.put("stopwatch", setting("monitor_menu_stopwatch", 0));
        body.put("gameTimer", setting("monitor_menu_timer", 0));

        body.put("lightMode", setting("atmosphere_light_switcher_pm2", 4));
        body.put("lightBrightness", setting("atmosphere_light_illumination", 9));
        body.put("lightTemp", setting("atmosphere_light_color_temp", 1));
        body.put("lightColor", setting("atmosphere_light_color_value", 0));
        body.put("backLightMode", readBackLightMode());
        body.put("backLightColor", Math.max(0, Math.min(11, setting("atmosphere_light_preset_color", 0))));

        int soundOut = setting(SOUND_OUTPUT_KEY, 0);
        if (soundOut == 3) soundOut = 8;
        body.put("soundOutput", soundOut);
    }

    void addSource(JSONObject body) throws JSONException {
        int source = setting(LAST_SOURCE);
        if (isSource(source)) body.put("source", source);
    }

    void addAudio(JSONObject body) throws JSONException {
        if (audio == null) return;
        int max = audio.getStreamMaxVolume(MUSIC);
        if (max > 0) {
            int volume = Math.round(100f * audio.getStreamVolume(MUSIC) / max);
            body.put("volume", Math.min(100, Math.max(0, volume)));
            body.put("volumeMax", 100);
        }
        body.put("muted", audio.isStreamMute(MUSIC));
    }
}
