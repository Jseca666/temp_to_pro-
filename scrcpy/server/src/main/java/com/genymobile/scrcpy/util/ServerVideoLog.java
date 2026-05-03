package com.genymobile.scrcpy.util;

import android.os.SystemClock;

import java.io.File;
import java.io.FileWriter;
import java.io.IOException;

public final class ServerVideoLog {

    private static final String VIDEO_PATH = "/data/local/tmp/qtscrcpy_video_live.log";
    private static final String VIDEO_FLAG_PATH = "/data/local/tmp/qtscrcpy_video_log_on";
    private static final String TRANSPORT_PATH = "/data/local/tmp/qtscrcpy_transport_probe.log";
    private static final String TRANSPORT_FLAG_PATH = "/data/local/tmp/qtscrcpy_transport_probe_on";
    private static final long VIDEO_FLAG_CHECK_MS = 500;
    private static final long TRANSPORT_FLAG_CHECK_MS = 500;
    private static final long TRANSPORT_FLUSH_INTERVAL_MS = 250;
    private static final long TRANSPORT_HEARTBEAT_MS = 1000;
    private static final int TRANSPORT_FLUSH_CHARS = 16 * 1024;

    private static boolean failed;
    private static boolean videoEnabled;
    private static long lastVideoFlagCheckMs;
    private static boolean transportFailed;
    private static boolean transportEnabled;
    private static long lastTransportFlagCheckMs;
    private static long lastTransportFlushMs;
    private static long lastTransportHeartbeatMs;
    private static boolean transportFlushThreadStarted;
    private static final StringBuilder TRANSPORT_BUFFER = new StringBuilder(TRANSPORT_FLUSH_CHARS * 2);

    private ServerVideoLog() {
        // not instantiable
    }

    public static synchronized void reset() {
        failed = false;
        videoEnabled = false;
        lastVideoFlagCheckMs = 0;
        transportFailed = false;
        transportEnabled = false;
        lastTransportFlagCheckMs = 0;
        lastTransportFlushMs = 0;
        lastTransportHeartbeatMs = 0;
        TRANSPORT_BUFFER.setLength(0);
        deleteFile(VIDEO_PATH);
        deleteFile(TRANSPORT_PATH);
    }

    public static synchronized void append(String line) {
        if (!videoLogEnabled() || failed) {
            return;
        }

        try (FileWriter writer = new FileWriter(VIDEO_PATH, true)) {
            writer.write(Long.toString(nowMs()));
            writer.write(' ');
            writer.write(line);
            writer.write('\n');
        } catch (IOException | RuntimeException e) {
            failed = true;
        }
    }

    private static synchronized boolean videoLogEnabled() {
        long nowMs = nowMs();
        if (nowMs - lastVideoFlagCheckMs >= VIDEO_FLAG_CHECK_MS) {
            lastVideoFlagCheckMs = nowMs;
            videoEnabled = new File(VIDEO_FLAG_PATH).exists();
        }
        return videoEnabled;
    }

    public static synchronized boolean transportProbeEnabled() {
        long nowMs = nowMs();
        if (nowMs - lastTransportFlagCheckMs >= TRANSPORT_FLAG_CHECK_MS) {
            lastTransportFlagCheckMs = nowMs;
            transportEnabled = new File(TRANSPORT_FLAG_PATH).exists();
            if (transportEnabled) {
                ensureTransportFlushThreadStartedLocked();
            }
        }
        return transportEnabled && !transportFailed;
    }

    public static synchronized void appendTransportProbe(String line) {
        if (!transportProbeEnabled()) {
            return;
        }

        long nowMs = nowMs();
        TRANSPORT_BUFFER.append(nowMs).append(' ').append(line).append('\n');
        if (TRANSPORT_BUFFER.length() >= TRANSPORT_FLUSH_CHARS
                || nowMs - lastTransportFlushMs >= TRANSPORT_FLUSH_INTERVAL_MS) {
            flushTransportProbeLocked(nowMs);
        }
    }

    public static synchronized void flushTransportProbe() {
        flushTransportProbeLocked(nowMs());
    }

    private static void flushTransportProbeLocked(long nowMs) {
        if (transportFailed || TRANSPORT_BUFFER.length() == 0) {
            return;
        }

        try (FileWriter writer = new FileWriter(TRANSPORT_PATH, true)) {
            writer.write(TRANSPORT_BUFFER.toString());
            TRANSPORT_BUFFER.setLength(0);
            lastTransportFlushMs = nowMs;
        } catch (IOException | RuntimeException e) {
            transportFailed = true;
            TRANSPORT_BUFFER.setLength(0);
        }
    }

    private static void ensureTransportFlushThreadStartedLocked() {
        if (transportFlushThreadStarted) {
            return;
        }

        transportFlushThreadStarted = true;
        Thread thread = new Thread(() -> {
            while (true) {
                try {
                    Thread.sleep(TRANSPORT_FLUSH_INTERVAL_MS);
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                    return;
                }

                synchronized (ServerVideoLog.class) {
                    if (!transportEnabled || transportFailed) {
                        continue;
                    }

                    long nowMs = nowMs();
                    if (nowMs - lastTransportHeartbeatMs >= TRANSPORT_HEARTBEAT_MS) {
                        lastTransportHeartbeatMs = nowMs;
                        TRANSPORT_BUFFER.append(nowMs).append(" TRANSPORT_PROBE heartbeat").append('\n');
                    }
                    flushTransportProbeLocked(nowMs);
                }
            }
        }, "transport-probe-flush");
        thread.setDaemon(true);
        thread.start();
    }

    private static long nowMs() {
        try {
            return SystemClock.uptimeMillis();
        } catch (RuntimeException e) {
            return System.nanoTime() / 1_000_000L;
        }
    }

    private static void deleteFile(String path) {
        File file = new File(path);
        if (file.exists() && !file.delete()) {
            failed = VIDEO_PATH.equals(path);
            transportFailed = TRANSPORT_PATH.equals(path);
        }
    }
}
