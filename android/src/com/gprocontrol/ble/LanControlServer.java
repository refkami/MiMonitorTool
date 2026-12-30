package com.gprocontrol.ble;

import android.os.Handler;
import android.os.SystemClock;
import android.util.Log;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetSocketAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.nio.charset.StandardCharsets;
import java.util.Set;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

/**
 * Local-area-network TCP control server + UDP discovery responder.
 * Shares the exact line-delimited AUTH/command/JSON-reply protocol and serial worker thread
 * with BleControlService so all hardware control paths remain single-threaded and consistent.
 */
final class LanControlServer {
    private static final String TAG = "GProControlLAN";
    static final int TCP_PORT = 27892;
    static final int UDP_DISCOVERY_PORT = 27893;
    private static final String DISCOVERY_REQUEST = "GPRO_DISCOVER_V1";
    private static final int MAX_LINE_BYTES = 2048;
    private static final int MAX_CLIENTS = 8;
    // Reply before the desktop 10 s receive deadline, even on a stalled TV worker.
    private static final int COMMAND_MS = 8000;
    private static final int CLIENT_SO_TIMEOUT_MS = 60_000;
    private static final int AUTH_MAX_FAILURES = 5;
    private static final long AUTH_COOLDOWN_MS = 15_000;

    interface CommandExecutor {
        byte[] execute(boolean[] authorizedRef, byte[] line);
    }

    private static final class AuthRateState {
        int failures;
        long blockedUntilMs;
    }

    private final Handler worker;
    private final CommandExecutor executor;
    private final String modelName;
    private final String versionName;
    private final Set<Socket> activeClients = ConcurrentHashMap.newKeySet();
    private final ConcurrentHashMap<String, AuthRateState> authFailures = new ConcurrentHashMap<>();

    private volatile boolean running;
    private volatile ServerSocket serverSocket;
    private volatile DatagramSocket udpSocket;
    private volatile Thread acceptThread;
    private volatile Thread udpThread;

    volatile String status = "未运行";

    LanControlServer(Handler worker, CommandExecutor executor, String modelName, String versionName) {
        this.worker = worker;
        this.executor = executor;
        this.modelName = (modelName != null && !modelName.isEmpty()) ? modelName : "小米显示器";
        this.versionName = versionName != null ? versionName : "1.0";
    }

    private void setStatus(String s) {
        status = s;
        BleControlService.lanStatus = s;
    }

    synchronized void start() {
        if (running) return;
        running = true;
        setStatus("正在启动");

        acceptThread = new Thread(this::runTcpAcceptLoop, "GProLAN-Accept");
        acceptThread.setDaemon(true);
        acceptThread.start();

        udpThread = new Thread(this::runUdpDiscoveryLoop, "GProLAN-Discovery");
        udpThread.setDaemon(true);
        udpThread.start();
    }

    synchronized void stop() {
        if (!running) {
            setStatus("已关闭");
            return;
        }
        running = false;
        closeQuietly(serverSocket);
        serverSocket = null;
        closeQuietly(udpSocket);
        udpSocket = null;
        disconnectAll();
        setStatus("已关闭");
    }

    synchronized void disconnectAll() {
        for (Socket s : activeClients) {
            closeQuietly(s);
        }
        activeClients.clear();
    }

    boolean isHealthy() {
        Thread at = acceptThread;
        Thread ut = udpThread;
        return running && at != null && at.isAlive() && ut != null && ut.isAlive();
    }

    private void runTcpAcceptLoop() {
        ServerSocket ss = null;
        try {
            ss = new ServerSocket();
            ss.setReuseAddress(true);
            ss.bind(new InetSocketAddress(TCP_PORT));
            serverSocket = ss;
            setStatus("监听中 :" + TCP_PORT);
            Log.i(TAG, "TCP server listening on port " + TCP_PORT);

            while (running) {
                Socket client = ss.accept();
                synchronized (this) {
                    if (!running || activeClients.size() >= MAX_CLIENTS) {
                        closeQuietly(client);
                        continue;
                    }
                    activeClients.add(client);
                }
                Thread t = new Thread(() -> handleClient(client), "GProLAN-Client");
                t.setDaemon(true);
                t.start();
            }
        } catch (IOException e) {
            if (running) {
                setStatus("启动失败: " + e.getMessage());
                Log.w(TAG, "TCP accept loop ended", e);
            }
        } finally {
            closeQuietly(ss);
            if (serverSocket == ss) serverSocket = null;
            if (!running) status = "已关闭";
        }
    }

    private void handleClient(Socket socket) {
        String remoteIp = socket.getInetAddress() != null ? socket.getInetAddress().getHostAddress() : "unknown";
        boolean[] authorized = new boolean[]{false};
        try {
            socket.setTcpNoDelay(true);
            socket.setKeepAlive(true);
            socket.setSoTimeout(CLIENT_SO_TIMEOUT_MS);
            BufferedInputStream in = new BufferedInputStream(socket.getInputStream());
            OutputStream out = socket.getOutputStream();
            ByteArrayOutputStream lineBuf = new ByteArrayOutputStream(256);
            int idleTimeouts = 0;

            while (running && !socket.isClosed()) {
                int b;
                try {
                    b = in.read();
                } catch (SocketTimeoutException timeout) {
                    if (++idleTimeouts >= 3) {
                        Log.i(TAG, "Closing idle LAN client");
                        break;
                    }
                    continue;
                }
                if (b < 0) break;
                idleTimeouts = 0;
                if (b == '\r') continue;
                if (b == '\n') {
                    if (lineBuf.size() == 0) continue;
                    byte[] line = lineBuf.toByteArray();
                    lineBuf.reset();

                    boolean[] timedOut = new boolean[]{false};
                    byte[] replyBytes = dispatchLine(socket, remoteIp, authorized, line, timedOut);
                    if (replyBytes != null) {
                        out.write(replyBytes);
                        out.flush();
                    }
                    if (timedOut[0]) break;
                    continue;
                }
                if (b < 32 || b == 127 || lineBuf.size() >= MAX_LINE_BYTES) {
                    lineBuf.reset();
                    byte[] err = "{\"ok\":false,\"cmd\":\"RAW\",\"err\":\"invalid_argument\"}\n"
                            .getBytes(StandardCharsets.UTF_8);
                    out.write(err);
                    out.flush();
                    break;
                }
                lineBuf.write(b);
            }
        } catch (IOException ignored) {
        } finally {
            activeClients.remove(socket);
            closeQuietly(socket);
        }
    }

    private byte[] dispatchLine(Socket socket, String remoteIp, boolean[] authorized, byte[] line, boolean[] timedOut) {
        boolean isAuth = line.length >= 4
                && line[0] == 'A' && line[1] == 'U' && line[2] == 'T' && line[3] == 'H'
                && (line.length == 4 || line[4] == ' ');

        if (isAuth) {
            AuthRateState rate = authFailures.computeIfAbsent(remoteIp, k -> new AuthRateState());
            long now = SystemClock.elapsedRealtime();
            synchronized (rate) {
                if (rate.blockedUntilMs > now) {
                    return "{\"ok\":false,\"cmd\":\"AUTH\",\"err\":\"rate_limited\"}\n"
                            .getBytes(StandardCharsets.UTF_8);
                }
            }
        }

        AtomicReference<byte[]> result = new AtomicReference<>();
        CountDownLatch latch = new CountDownLatch(1);
        long expires = SystemClock.elapsedRealtime() + COMMAND_MS;
        Runnable command = () -> {
            try {
                if (!running || socket.isClosed() || !activeClients.contains(socket)
                        || SystemClock.elapsedRealtime() >= expires) return;
                result.set(executor.execute(authorized, line));
            } catch (RuntimeException e) {
                Log.w(TAG, "LAN command execution error", e);
                result.set("{\"ok\":false,\"cmd\":\"INTERNAL\",\"err\":\"unavailable\"}\n"
                        .getBytes(StandardCharsets.UTF_8));
            } finally {
                latch.countDown();
            }
        };
        if (!worker.post(command)) {
            return "{\"ok\":false,\"cmd\":\"INTERNAL\",\"err\":\"unavailable\"}\n"
                    .getBytes(StandardCharsets.UTF_8);
        }
        try {
            if (!latch.await(COMMAND_MS, TimeUnit.MILLISECONDS) || result.get() == null) {
                worker.removeCallbacks(command);
                timedOut[0] = isAuth; // Close only on uncertain authentication. One worker serializes controls.
                return "{\"ok\":false,\"cmd\":\"TIMEOUT\",\"err\":\"timeout\"}\n"
                        .getBytes(StandardCharsets.UTF_8);
            }
        } catch (InterruptedException e) {
            worker.removeCallbacks(command);
            Thread.currentThread().interrupt();
            return null;
        }

        if (isAuth) {
            AuthRateState rate = authFailures.computeIfAbsent(remoteIp, k -> new AuthRateState());
            synchronized (rate) {
                if (authorized[0]) {
                    rate.failures = 0;
                    rate.blockedUntilMs = 0;
                } else {
                    rate.failures++;
                    if (rate.failures >= AUTH_MAX_FAILURES) {
                        rate.blockedUntilMs = SystemClock.elapsedRealtime() + AUTH_COOLDOWN_MS;
                        rate.failures = 0;
                    }
                }
            }
        }
        return result.get();
    }

    private void runUdpDiscoveryLoop() {
        DatagramSocket ds = null;
        try {
            ds = new DatagramSocket(null);
            ds.setReuseAddress(true);
            ds.setBroadcast(true);
            ds.bind(new InetSocketAddress(UDP_DISCOVERY_PORT));
            udpSocket = ds;
            Log.i(TAG, "UDP discovery listening on port " + UDP_DISCOVERY_PORT);

            byte[] buf = new byte[256];
            byte[] responsePayload = ("GPRO_MONITOR_V1|" + TCP_PORT + "|" + modelName + "|" + versionName)
                    .getBytes(StandardCharsets.UTF_8);

            while (running) {
                DatagramPacket pkt = new DatagramPacket(buf, buf.length);
                ds.receive(pkt);
                String msg = new String(pkt.getData(), pkt.getOffset(), pkt.getLength(), StandardCharsets.UTF_8).trim();
                if (DISCOVERY_REQUEST.equals(msg)) {
                    DatagramPacket reply = new DatagramPacket(
                            responsePayload, responsePayload.length, pkt.getAddress(), pkt.getPort());
                    try {
                        ds.send(reply);
                    } catch (IOException sendErr) {
                        Log.w(TAG, "UDP discovery reply failed", sendErr);
                    }
                }
            }
        } catch (IOException e) {
            if (running) {
                Log.w(TAG, "UDP discovery loop ended", e);
            }
        } finally {
            closeQuietly(ds);
            if (udpSocket == ds) udpSocket = null;
        }
    }

    private static void closeQuietly(ServerSocket s) {
        if (s != null) {
            try { s.close(); } catch (IOException ignored) {}
        }
    }

    private static void closeQuietly(Socket s) {
        if (s != null) {
            try { s.close(); } catch (IOException ignored) {}
        }
    }

    private static void closeQuietly(DatagramSocket s) {
        if (s != null) {
            try { s.close(); } catch (Exception ignored) {}
        }
    }
}
