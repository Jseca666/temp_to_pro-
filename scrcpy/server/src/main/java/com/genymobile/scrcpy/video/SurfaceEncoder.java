package com.genymobile.scrcpy.video;

import com.genymobile.scrcpy.AndroidVersions;
import com.genymobile.scrcpy.AsyncProcessor;
import com.genymobile.scrcpy.Options;
import com.genymobile.scrcpy.device.ConfigurationException;
import com.genymobile.scrcpy.device.Size;
import com.genymobile.scrcpy.device.Streamer;
import com.genymobile.scrcpy.util.Codec;
import com.genymobile.scrcpy.util.CodecOption;
import com.genymobile.scrcpy.util.CodecUtils;
import com.genymobile.scrcpy.util.Command;
import com.genymobile.scrcpy.util.IO;
import com.genymobile.scrcpy.util.Ln;
import com.genymobile.scrcpy.util.LogUtils;
import com.genymobile.scrcpy.util.ServerVideoLog;

import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.os.Build;
import android.os.Looper;
import android.os.Process;
import android.os.SystemClock;
import android.view.Surface;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicBoolean;

public class SurfaceEncoder implements AsyncProcessor {

    private static final int DEFAULT_I_FRAME_INTERVAL = 10; // seconds
    private static final int LOW_LATENCY_I_FRAME_INTERVAL = 2; // seconds
    private static final int DEFAULT_FRAME_RATE = 60;
    private static final int LOW_LATENCY_MIN_FPS = 60;
    private static final int HIGH_REFRESH_MIN_FPS = 90;
    private static final int REPEAT_FRAME_DELAY_US = 100_000; // repeat after 100ms
    private static final long LIVE_WRITE_STALL_MIN_US = 120_000;
    private static final long LIVE_STALE_FRAME_MIN_US = 250_000;
    private static final long LIVE_STALE_FRAME_MAX_VALID_US = 60_000_000;
    private static final long LIVE_STALE_FRAME_NEGATIVE_TOLERANCE_US = 500_000;
    private static final float LIVE_OPERATING_RATE_HEADROOM = 2.0f;
    private static final float LIVE_OPERATING_RATE_MAX = 480f;
    private static final float HIGH_FPS_AUTO_BITRATE_BPP = 0.16f;
    private static final int HIGH_FPS_AUTO_BITRATE_MAX = 240_000_000;
    private static final String KEY_MAX_FPS_TO_ENCODER = "max-fps-to-encoder";
    private static final String KEY_CAPTURE_RATE = "capture-rate";
    private static final String KEY_OPERATING_RATE = "operating-rate";
    private static final String KEY_PRIORITY = "priority";
    private static final String KEY_LOW_LATENCY = "low-latency";
    private static final String KEY_LATENCY = "latency";
    private static final String KEY_MAX_B_FRAMES = "max-bframes";
    private static final String KEY_PREPEND_HEADER_TO_SYNC_FRAMES = "prepend-sps-pps-to-idr-frames";
    private static final int ENCODER_PRIORITY_REALTIME = 0;

    // Keep the values in descending order
    private static final int[] MAX_SIZE_FALLBACK = {2560, 1920, 1600, 1280, 1024, 800};
    private static final int MAX_CONSECUTIVE_ERRORS = 3;

    private final SurfaceCapture capture;
    private final Streamer streamer;
    private final String encoderName;
    private final List<CodecOption> codecOptions;
    private final int videoBitRate;
    private final float maxFps;
    private final boolean downsizeOnError;

    private boolean firstFrameSent;
    private int consecutiveErrors;

    private Thread thread;
    private final AtomicBoolean stopped = new AtomicBoolean();
    private long lastWriteStallLogUptimeMs;
    private long lastFrameBacklogLogUptimeMs;
    private boolean outputAgeClockValid = true;
    private boolean outputAgeClockWarningLogged;
    private long probeVideoDequeueSeq;
    private long probeVideoOutputSeq;
    private long probeLastNonConfigPtsUs = -1;
    private long probeLastReleaseEndNs = -1;

    private final CaptureReset reset = new CaptureReset();

    public SurfaceEncoder(SurfaceCapture capture, Streamer streamer, Options options) {
        this.capture = capture;
        this.streamer = streamer;
        this.videoBitRate = options.getVideoBitRate();
        this.maxFps = options.getMaxFps();
        this.codecOptions = options.getVideoCodecOptions();
        this.encoderName = options.getVideoEncoder();
        this.downsizeOnError = options.getDownsizeOnError();
    }

    private void streamCapture() throws IOException, ConfigurationException {
        Codec codec = streamer.getCodec();
        MediaCodec mediaCodec = createMediaCodec(codec, encoderName);
        MediaFormat format = createFormat(codec.getMimeType(), videoBitRate, maxFps, codecOptions);
        ServerVideoLog.append("encoder config codec=" + codec.getName()
                + " bitrate=" + videoBitRate
                + " max_fps=" + maxFps
                + " encoder=" + encoderName
                + " options=" + codecOptions);
        RefreshRateController refreshRateController = RefreshRateController.apply(maxFps);
        boolean captureInitialized = false;

        try {
            capture.init(reset);
            captureInitialized = true;

            boolean alive;
            boolean headerWritten = false;

            do {
                reset.consumeReset(); // If a capture reset was requested, it is implicitly fulfilled
                capture.prepare();
                Size size = capture.getSize();
                if (!headerWritten) {
                    streamer.writeVideoHeader(size);
                    headerWritten = true;
                }

                format.setInteger(MediaFormat.KEY_WIDTH, size.getWidth());
                format.setInteger(MediaFormat.KEY_HEIGHT, size.getHeight());
                int resolvedVideoBitRate = resolveLiveBitRate(videoBitRate, size, maxFps);
                format.setInteger(MediaFormat.KEY_BIT_RATE, resolvedVideoBitRate);
                if (resolvedVideoBitRate != videoBitRate) {
                    Ln.d("Video bitrate auto-raised for high-FPS live stream: requested=" + videoBitRate
                            + ", resolved=" + resolvedVideoBitRate
                            + ", size=" + size
                            + ", max_fps=" + maxFps);
                    ServerVideoLog.append("bitrate auto_raise requested=" + videoBitRate
                            + " resolved=" + resolvedVideoBitRate
                            + " size=" + size
                            + " max_fps=" + maxFps);
                }

                Surface surface = null;
                boolean mediaCodecStarted = false;
                boolean captureStarted = false;
                try {
                    mediaCodec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
                    surface = mediaCodec.createInputSurface();
                    setSurfaceFrameRateHint(surface, maxFps);

                    capture.start(surface);
                    captureStarted = true;

                    mediaCodec.start();
                    mediaCodecStarted = true;

                    // Set the MediaCodec instance to "interrupt" (by signaling an EOS) on reset
                    reset.setRunningMediaCodec(mediaCodec);

                    if (stopped.get()) {
                        alive = false;
                    } else {
                        boolean resetRequested = reset.consumeReset();
                        if (!resetRequested) {
                            // If a reset is requested during encode(), it will interrupt the encoding by an EOS
                            encode(mediaCodec, streamer);
                        }
                        // The capture might have been closed internally (for example if the camera is disconnected)
                        alive = !stopped.get() && !capture.isClosed();
                    }
                } catch (IllegalStateException | IllegalArgumentException | IOException e) {
                    if (IO.isBrokenPipe(e)) {
                        // Do not retry on broken pipe, which is expected on close because the socket is closed by the client
                        throw e;
                    }
                    Ln.e("Capture/encoding error: " + e.getClass().getName() + ": " + e.getMessage());
                    if (!prepareRetry(size)) {
                        throw e;
                    }
                    alive = true;
                } finally {
                    reset.setRunningMediaCodec(null);
                    if (captureStarted) {
                        capture.stop();
                    }
                    if (mediaCodecStarted) {
                        try {
                            mediaCodec.stop();
                        } catch (IllegalStateException e) {
                            // ignore (just in case)
                        }
                    }
                    mediaCodec.reset();
                    if (surface != null) {
                        surface.release();
                    }
                }
            } while (alive);
        } finally {
            mediaCodec.release();
            if (captureInitialized) {
                capture.release();
            }
            refreshRateController.restore();
        }
    }

    private boolean prepareRetry(Size currentSize) {
        if (firstFrameSent) {
            ++consecutiveErrors;
            if (consecutiveErrors >= MAX_CONSECUTIVE_ERRORS) {
                // Definitively fail
                return false;
            }

            // Wait a bit to increase the probability that retrying will fix the problem
            SystemClock.sleep(50);
            return true;
        }

        if (!downsizeOnError) {
            // Must fail immediately
            return false;
        }

        // Downsizing on error is only enabled if an encoding failure occurs before the first frame (downsizing later could be surprising)

        int newMaxSize = chooseMaxSizeFallback(currentSize);
        if (newMaxSize == 0) {
            // Must definitively fail
            return false;
        }

        boolean accepted = capture.setMaxSize(newMaxSize);
        if (!accepted) {
            return false;
        }

        // Retry with a smaller size
        Ln.i("Retrying with -m" + newMaxSize + "...");
        return true;
    }

    private static int chooseMaxSizeFallback(Size failedSize) {
        int currentMaxSize = Math.max(failedSize.getWidth(), failedSize.getHeight());
        for (int value : MAX_SIZE_FALLBACK) {
            if (value < currentMaxSize) {
                // We found a smaller value to reduce the video size
                return value;
            }
        }
        // No fallback, fail definitively
        return 0;
    }

    private void encode(MediaCodec codec, Streamer streamer) throws IOException {
        MediaCodec.BufferInfo bufferInfo = new MediaCodec.BufferInfo();
        outputAgeClockValid = true;
        outputAgeClockWarningLogged = false;

        boolean eos;
        do {
            OutputBuffer outputBuffer = pollOutputBuffer(codec, bufferInfo);
            if (outputBuffer == null) {
                eos = false;
                continue;
            }

            prepareLiveOutput(outputBuffer);

            eos = writeAndReleaseOutput(codec, streamer, outputBuffer);
        } while (!eos);
    }

    private OutputBuffer pollOutputBuffer(MediaCodec codec, MediaCodec.BufferInfo bufferInfo) {
        boolean probe = ServerVideoLog.transportProbeEnabled();
        long dequeueSeq = probe ? ++probeVideoDequeueSeq : 0;
        long dequeueStartNs = probe ? SystemClock.elapsedRealtimeNanos() : 0;
        if (probe) {
            ServerVideoLog.appendTransportProbe("VID_PROBE codec_dequeue_begin seq=" + dequeueSeq
                    + " dequeueStartNs=" + dequeueStartNs);
        }
        int outputBufferId = codec.dequeueOutputBuffer(bufferInfo, -1);
        long dequeueEndNs = dequeueStartNs != 0 ? SystemClock.elapsedRealtimeNanos() : 0;
        if (dequeueStartNs != 0) {
            ServerVideoLog.appendTransportProbe("VID_PROBE codec_dequeue_end seq=" + dequeueSeq
                    + " id=" + outputBufferId
                    + " waitUs=" + ((dequeueEndNs - dequeueStartNs) / 1000));
        }
        if (outputBufferId < 0) {
            if (dequeueStartNs != 0) {
                ServerVideoLog.appendTransportProbe("VID_PROBE codec_dequeue_special seq=" + dequeueSeq
                        + " id=" + outputBufferId
                        + " waitUs=" + ((dequeueEndNs - dequeueStartNs) / 1000));
            }
            handleSpecialOutputBuffer(outputBufferId, codec);
            return null;
        }

        OutputBuffer outputBuffer = new OutputBuffer();
        outputBuffer.set(outputBufferId, bufferInfo);
        if (dequeueStartNs != 0) {
            outputBuffer.dequeueSeq = dequeueSeq;
            outputBuffer.dequeueStartNs = dequeueStartNs;
            outputBuffer.dequeueEndNs = dequeueEndNs;
            outputBuffer.dequeueWaitUs = (dequeueEndNs - dequeueStartNs) / 1000;
            outputBuffer.outputGapUs = probeLastReleaseEndNs >= 0 ? (dequeueEndNs - probeLastReleaseEndNs) / 1000 : -1;
        }
        return outputBuffer;
    }

    private void prepareLiveOutput(OutputBuffer outputBuffer) {
        if (outputBuffer.isConfig() || outputBuffer.isEos() || outputBuffer.info.size <= 0) {
            return;
        }

        long ageUs = estimateFrameAgeUs(outputBuffer.info.presentationTimeUs);
        if (isStaleFrame(ageUs)) {
            logFrameBacklog(ageUs);
        }
    }

    private long liveStaleFrameThresholdUs() {
        float effectiveFps = maxFps > 0 ? maxFps : DEFAULT_FRAME_RATE;
        long twelveFramesUs = Math.round(12_000_000f / effectiveFps);
        return Math.max(LIVE_STALE_FRAME_MIN_US, twelveFramesUs);
    }

    private boolean writeAndReleaseOutput(MediaCodec codec, Streamer streamer, OutputBuffer outputBuffer) throws IOException {
        boolean eos = outputBuffer.isEos();
        boolean wrotePacket = false;
        long writeStartNs = 0;
        long writeEndNs = 0;
        long releaseStartNs = 0;
        long releaseEndNs = 0;
        try {
            // On EOS, there might be data or not, depending on bufferInfo.size
            if (outputBuffer.info.size > 0) {
                if (outputBuffer.dequeueStartNs != 0) {
                    ServerVideoLog.appendTransportProbe("VID_PROBE codec_get_output_begin seq=" + outputBuffer.dequeueSeq
                            + " id=" + outputBuffer.index);
                }
                ByteBuffer codecBuffer = codec.getOutputBuffer(outputBuffer.index);
                if (outputBuffer.dequeueStartNs != 0) {
                    ServerVideoLog.appendTransportProbe("VID_PROBE codec_get_output_end seq=" + outputBuffer.dequeueSeq
                            + " id=" + outputBuffer.index
                            + " null=" + (codecBuffer == null ? 1 : 0));
                }

                if (!outputBuffer.isConfig()) {
                    // If this is not a config packet, then it contains a frame
                    firstFrameSent = true;
                    consecutiveErrors = 0;
                }

                if (outputBuffer.dequeueStartNs != 0) {
                    writeStartNs = SystemClock.elapsedRealtimeNanos();
                }
                streamer.writePacket(codecBuffer, outputBuffer.info);
                wrotePacket = true;
                if (outputBuffer.dequeueStartNs != 0) {
                    writeEndNs = SystemClock.elapsedRealtimeNanos();
                }
                if (outputBuffer.isMediaFrame() && !outputBuffer.isKeyFrame()) {
                    handleLiveWriteStall(codec, streamer.getLastVideoWriteUs());
                }
            }
            return eos;
        } finally {
            if (outputBuffer.dequeueStartNs != 0) {
                releaseStartNs = SystemClock.elapsedRealtimeNanos();
                ServerVideoLog.appendTransportProbe("VID_PROBE codec_release_begin seq=" + outputBuffer.dequeueSeq
                        + " id=" + outputBuffer.index
                        + " releaseStartNs=" + releaseStartNs);
            }
            codec.releaseOutputBuffer(outputBuffer.index, false);
            if (outputBuffer.dequeueStartNs != 0) {
                releaseEndNs = SystemClock.elapsedRealtimeNanos();
                recordCodecOutputProbe(outputBuffer, wrotePacket, writeStartNs, writeEndNs, releaseStartNs, releaseEndNs);
                probeLastReleaseEndNs = releaseEndNs;
            }
            outputBuffer.clear();
        }
    }

    private void recordCodecOutputProbe(OutputBuffer outputBuffer, boolean wrotePacket,
            long writeStartNs, long writeEndNs, long releaseStartNs, long releaseEndNs) {
        long ptsDeltaUs = -1;
        if (outputBuffer.isMediaFrame()) {
            if (probeLastNonConfigPtsUs >= 0) {
                ptsDeltaUs = outputBuffer.info.presentationTimeUs - probeLastNonConfigPtsUs;
            }
            probeLastNonConfigPtsUs = outputBuffer.info.presentationTimeUs;
        }

        long writeUs = wrotePacket && writeEndNs > writeStartNs ? (writeEndNs - writeStartNs) / 1000 : 0;
        long releaseUs = releaseEndNs > releaseStartNs ? (releaseEndNs - releaseStartNs) / 1000 : 0;
        long outputHoldUs = releaseStartNs > outputBuffer.dequeueEndNs ? (releaseStartNs - outputBuffer.dequeueEndNs) / 1000 : 0;
        ServerVideoLog.appendTransportProbe("VID_PROBE codec_out seq=" + (++probeVideoOutputSeq)
                + " deqSeq=" + outputBuffer.dequeueSeq
                + " id=" + outputBuffer.index
                + " size=" + outputBuffer.info.size
                + " flags=" + outputBuffer.info.flags
                + " eos=" + (outputBuffer.isEos() ? 1 : 0)
                + " config=" + (outputBuffer.isConfig() ? 1 : 0)
                + " key=" + (outputBuffer.isKeyFrame() ? 1 : 0)
                + " dequeueWaitUs=" + outputBuffer.dequeueWaitUs
                + " outputGapUs=" + outputBuffer.outputGapUs
                + " outputHoldUs=" + outputHoldUs
                + " writeUs=" + writeUs
                + " releaseUs=" + releaseUs
                + " ptsUs=" + outputBuffer.info.presentationTimeUs
                + " ptsDeltaUs=" + ptsDeltaUs
                + " dequeueStartNs=" + outputBuffer.dequeueStartNs
                + " dequeueEndNs=" + outputBuffer.dequeueEndNs
                + " releaseEndNs=" + releaseEndNs);
    }

    private void handleLiveWriteStall(MediaCodec codec, long writeUs) {
        if (writeUs <= liveWriteStallThresholdUs()) {
            return;
        }

        long now = SystemClock.uptimeMillis();
        if (now - lastWriteStallLogUptimeMs >= 250) {
            lastWriteStallLogUptimeMs = now;
            Ln.d("Video live write stall: " + writeUs + "us");
            ServerVideoLog.append("write_stall_us=" + writeUs + " no_drop=1");
        }
    }

    private void logFrameBacklog(long ageUs) {
        long now = SystemClock.uptimeMillis();
        if (now - lastFrameBacklogLogUptimeMs < 250) {
            return;
        }

        lastFrameBacklogLogUptimeMs = now;
        ServerVideoLog.append("frame_backlog age_us=" + ageUs + " no_drop=1");
    }

    private long liveWriteStallThresholdUs() {
        float effectiveFps = maxFps > 0 ? maxFps : DEFAULT_FRAME_RATE;
        long threeFramesUs = Math.round(3_000_000f / effectiveFps);
        return Math.max(LIVE_WRITE_STALL_MIN_US, threeFramesUs);
    }

    private long estimateFrameAgeUs(long presentationTimeUs) {
        if (!outputAgeClockValid || presentationTimeUs <= 0) {
            return -1;
        }

        long ageUs = System.nanoTime() / 1000L - presentationTimeUs;
        if (ageUs < -LIVE_STALE_FRAME_NEGATIVE_TOLERANCE_US || ageUs > LIVE_STALE_FRAME_MAX_VALID_US) {
            outputAgeClockValid = false;
            if (!outputAgeClockWarningLogged) {
                outputAgeClockWarningLogged = true;
                ServerVideoLog.append("frame_age disabled invalid_age_us=" + ageUs + " pts_us=" + presentationTimeUs);
            }
            return -1;
        }

        return Math.max(0, ageUs);
    }

    private boolean isStaleFrame(long ageUs) {
        return ageUs >= 0 && ageUs > liveStaleFrameThresholdUs();
    }

    private static void handleSpecialOutputBuffer(int outputBufferId, MediaCodec codec) {
        if (outputBufferId == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
            Ln.d("Video encoder output format changed: " + codec.getOutputFormat());
        }
    }

    private static final class OutputBuffer {
        private int index = -1;
        private final MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        private long dequeueSeq;
        private long dequeueStartNs;
        private long dequeueEndNs;
        private long dequeueWaitUs;
        private long outputGapUs;

        private void set(int index, MediaCodec.BufferInfo info) {
            this.index = index;
            this.info.set(info.offset, info.size, info.presentationTimeUs, info.flags);
        }

        private void clear() {
            index = -1;
            info.set(0, 0, 0, 0);
            dequeueSeq = 0;
            dequeueStartNs = 0;
            dequeueEndNs = 0;
            dequeueWaitUs = 0;
            outputGapUs = 0;
        }

        private boolean isConfig() {
            return (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0;
        }

        private boolean isKeyFrame() {
            return (info.flags & MediaCodec.BUFFER_FLAG_KEY_FRAME) != 0;
        }

        private boolean isEos() {
            return (info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0;
        }

        private boolean isMediaFrame() {
            return info.size > 0 && !isConfig() && !isEos();
        }
    }

    private static MediaCodec createMediaCodec(Codec codec, String encoderName) throws IOException, ConfigurationException {
        if (encoderName != null) {
            Ln.d("Creating encoder by name: '" + encoderName + "'");
            try {
                MediaCodec mediaCodec = MediaCodec.createByCodecName(encoderName);
                String mimeType = Codec.getMimeType(mediaCodec);
                if (!codec.getMimeType().equals(mimeType)) {
                    Ln.e("Video encoder type for \"" + encoderName + "\" (" + mimeType + ") does not match codec type (" + codec.getMimeType() + ")");
                    throw new ConfigurationException("Incorrect encoder type: " + encoderName);
                }
                return mediaCodec;
            } catch (IllegalArgumentException e) {
                Ln.e("Video encoder '" + encoderName + "' for " + codec.getName() + " not found\n" + LogUtils.buildVideoEncoderListMessage());
                throw new ConfigurationException("Unknown encoder: " + encoderName);
            } catch (IOException e) {
                Ln.e("Could not create video encoder '" + encoderName + "' for " + codec.getName() + "\n" + LogUtils.buildVideoEncoderListMessage());
                throw e;
            }
        }

        try {
            MediaCodec mediaCodec = MediaCodec.createEncoderByType(codec.getMimeType());
            Ln.d("Using video encoder: '" + mediaCodec.getName() + "'");
            return mediaCodec;
        } catch (IOException | IllegalArgumentException e) {
            Ln.e("Could not create default video encoder for " + codec.getName() + "\n" + LogUtils.buildVideoEncoderListMessage());
            throw e;
        }
    }

    private static MediaFormat createFormat(String videoMimeType, int bitRate, float maxFps, List<CodecOption> codecOptions) {
        MediaFormat format = new MediaFormat();
        int targetFrameRate = resolveFrameRate(maxFps);
        format.setString(MediaFormat.KEY_MIME, videoMimeType);
        format.setInteger(MediaFormat.KEY_BIT_RATE, bitRate);
        // must be present to configure the encoder, but does not impact the actual frame rate, which is variable
        format.setInteger(MediaFormat.KEY_FRAME_RATE, targetFrameRate);
        format.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface);
        if (Build.VERSION.SDK_INT >= AndroidVersions.API_24_ANDROID_7_0) {
            format.setInteger(MediaFormat.KEY_COLOR_RANGE, MediaFormat.COLOR_RANGE_LIMITED);
        }
        format.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, resolveIFrameInterval(targetFrameRate, maxFps));
        if (targetFrameRate < LOW_LATENCY_MIN_FPS) {
            // Display the very first frame, and recover from bad quality when no new frames.
            // In high-FPS live mode, repeated old frames can inflate queues and latency.
            format.setLong(MediaFormat.KEY_REPEAT_PREVIOUS_FRAME_AFTER, REPEAT_FRAME_DELAY_US); // µs
        }
        if (maxFps > 0) {
            // The key existed privately before Android 10:
            // <https://android.googlesource.com/platform/frameworks/base/+/625f0aad9f7a259b6881006ad8710adce57d1384%5E%21/>
            // <https://github.com/Genymobile/scrcpy/issues/488#issuecomment-567321437>
            format.setFloat(KEY_MAX_FPS_TO_ENCODER, maxFps);
        }
        applyLowLatencyFormatOptions(format, targetFrameRate, maxFps);

        if (codecOptions != null) {
            for (CodecOption option : codecOptions) {
                String key = option.getKey();
                Object value = option.getValue();
                CodecUtils.setCodecOption(format, key, value);
                Ln.d("Video codec option set: " + key + " (" + value.getClass().getSimpleName() + ") = " + value);
            }
        }

        return format;
    }

    private static int resolveFrameRate(float maxFps) {
        if (maxFps > 0) {
            return Math.max(1, Math.round(maxFps));
        }
        return DEFAULT_FRAME_RATE;
    }

    private static int resolveLiveBitRate(int requestedBitRate, Size size, float maxFps) {
        if (size == null || maxFps < HIGH_REFRESH_MIN_FPS) {
            return requestedBitRate;
        }

        double targetBitRate = (double) size.getWidth() * size.getHeight() * maxFps * HIGH_FPS_AUTO_BITRATE_BPP;
        long resolvedBitRate = Math.round(Math.min(targetBitRate, HIGH_FPS_AUTO_BITRATE_MAX));
        return (int) Math.max(requestedBitRate, resolvedBitRate);
    }

    private static int resolveIFrameInterval(int targetFrameRate, float maxFps) {
        if (targetFrameRate >= LOW_LATENCY_MIN_FPS || maxFps >= LOW_LATENCY_MIN_FPS) {
            return LOW_LATENCY_I_FRAME_INTERVAL;
        }
        return DEFAULT_I_FRAME_INTERVAL;
    }

    private static void applyLowLatencyFormatOptions(MediaFormat format, int targetFrameRate, float maxFps) {
        if (targetFrameRate < LOW_LATENCY_MIN_FPS || maxFps <= 0) {
            return;
        }

        // Best-effort encoder hints: unsupported keys are ignored by most vendor codecs.
        format.setInteger(KEY_PRIORITY, ENCODER_PRIORITY_REALTIME);
        format.setInteger(MediaFormat.KEY_BITRATE_MODE, MediaCodecInfo.EncoderCapabilities.BITRATE_MODE_CBR);
        float operatingRate = Math.min(maxFps * LIVE_OPERATING_RATE_HEADROOM, LIVE_OPERATING_RATE_MAX);
        format.setFloat(KEY_CAPTURE_RATE, maxFps);
        format.setFloat(KEY_OPERATING_RATE, operatingRate);
        format.setInteger(KEY_LATENCY, 0);
        format.setInteger(KEY_MAX_B_FRAMES, 0);
        if (Build.VERSION.SDK_INT >= AndroidVersions.API_30_ANDROID_11) {
            format.setInteger(KEY_LOW_LATENCY, 1);
        }
        format.setInteger(KEY_PREPEND_HEADER_TO_SYNC_FRAMES, 1);
        Ln.d("Video low-latency format: frame_rate=" + targetFrameRate
                + ", max_fps=" + maxFps
                + ", operating_rate=" + operatingRate);
        ServerVideoLog.append("encoder low_latency frame_rate=" + targetFrameRate
                + " capture_rate=" + maxFps
                + " operating_rate=" + operatingRate
                + " cbr=1 low_latency=" + (Build.VERSION.SDK_INT >= AndroidVersions.API_30_ANDROID_11 ? 1 : 0));
    }

    private static void setSurfaceFrameRateHint(Surface surface, float maxFps) {
        if (surface == null || maxFps <= 0 || Build.VERSION.SDK_INT < AndroidVersions.API_30_ANDROID_11) {
            return;
        }

        if (Build.VERSION.SDK_INT >= AndroidVersions.API_31_ANDROID_12) {
            try {
                int changeFrameRateAlways = Surface.class.getField("CHANGE_FRAME_RATE_ALWAYS").getInt(null);
                Surface.class.getMethod("setFrameRate", float.class, int.class, int.class)
                        .invoke(surface, maxFps, Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE, changeFrameRateAlways);
                Ln.d("Video input surface frame-rate hint(always): " + maxFps);
                return;
            } catch (ReflectiveOperationException | RuntimeException e) {
                Ln.w("Could not set strong input surface frame-rate hint: " + e.getMessage());
            }
        }

        try {
            surface.setFrameRate(maxFps, Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE);
            Ln.d("Video input surface frame-rate hint: " + maxFps);
        } catch (IllegalArgumentException | IllegalStateException | UnsupportedOperationException e) {
            Ln.w("Could not set input surface frame-rate hint: " + e.getMessage());
        }
    }

    private static final class RefreshRateController {
        private static final String SYSTEM = "system";
        private static final String GLOBAL = "global";
        private static final String MIN_REFRESH_RATE = "min_refresh_rate";
        private static final String PEAK_REFRESH_RATE = "peak_refresh_rate";
        private static final String USER_REFRESH_RATE = "user_refresh_rate";

        private final Setting[] settings;
        private boolean applied;

        private RefreshRateController(Setting[] settings) {
            this.settings = settings;
        }

        private static RefreshRateController apply(float maxFps) {
            RefreshRateController controller = new RefreshRateController(new Setting[] {
                    new Setting(SYSTEM, MIN_REFRESH_RATE),
                    new Setting(SYSTEM, PEAK_REFRESH_RATE),
                    new Setting(SYSTEM, USER_REFRESH_RATE),
                    new Setting(GLOBAL, MIN_REFRESH_RATE),
                    new Setting(GLOBAL, PEAK_REFRESH_RATE),
            });

            if (maxFps < HIGH_REFRESH_MIN_FPS) {
                return controller;
            }

            String target = String.format(Locale.US, "%.1f", maxFps);
            for (Setting setting : controller.settings) {
                setting.captureOriginal();
                setting.put(target);
            }
            controller.applied = true;
            Ln.d("Requested device refresh-rate ceiling/floor: " + target);
            return controller;
        }

        private void restore() {
            if (!applied) {
                return;
            }

            for (Setting setting : settings) {
                setting.restore();
            }
            applied = false;
            Ln.d("Restored device refresh-rate settings");
        }
    }

    private static final class Setting {
        private final String namespace;
        private final String key;
        private String originalValue;
        private boolean originalCaptured;

        private Setting(String namespace, String key) {
            this.namespace = namespace;
            this.key = key;
        }

        private void captureOriginal() {
            originalValue = get();
            originalCaptured = true;
        }

        private String get() {
            try {
                return Command.execReadLine("settings", "get", namespace, key);
            } catch (IOException | InterruptedException | RuntimeException e) {
                Ln.w("Could not read setting " + namespace + "/" + key + ": " + e.getMessage());
                return null;
            }
        }

        private void put(String value) {
            try {
                Command.exec("settings", "put", namespace, key, value);
                Ln.d("Setting " + namespace + "/" + key + "=" + value);
            } catch (IOException | InterruptedException | RuntimeException e) {
                Ln.w("Could not write setting " + namespace + "/" + key + ": " + e.getMessage());
            }
        }

        private void restore() {
            if (!originalCaptured) {
                return;
            }

            if (originalValue == null || "null".equals(originalValue)) {
                delete();
            } else {
                put(originalValue);
            }
        }

        private void delete() {
            try {
                Command.exec("settings", "delete", namespace, key);
                Ln.d("Deleted setting " + namespace + "/" + key);
            } catch (IOException | InterruptedException | RuntimeException e) {
                Ln.w("Could not delete setting " + namespace + "/" + key + ": " + e.getMessage());
            }
        }
    }

    @Override
    public void start(TerminationListener listener) {
        thread = new Thread(() -> {
            // Some devices (Meizu) deadlock if the video encoding thread has no Looper
            // <https://github.com/Genymobile/scrcpy/issues/4143>
            Looper.prepare();
            applyVideoThreadPriority();

            try {
                streamCapture();
            } catch (ConfigurationException e) {
                // Do not print stack trace, a user-friendly error-message has already been logged
            } catch (IOException e) {
                // Broken pipe is expected on close, because the socket is closed by the client
                if (!IO.isBrokenPipe(e)) {
                    Ln.e("Video encoding error", e);
                }
            } finally {
                Ln.d("Screen streaming stopped");
                listener.onTerminated(true);
            }
        }, "video");
        thread.start();
    }

    private static void applyVideoThreadPriority() {
        try {
            Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_DISPLAY);
            Ln.d("Video thread priority: urgent display");
        } catch (IllegalArgumentException | SecurityException e) {
            try {
                Process.setThreadPriority(Process.THREAD_PRIORITY_DISPLAY);
                Ln.d("Video thread priority: display");
            } catch (IllegalArgumentException | SecurityException e2) {
                Ln.w("Could not set video thread priority: " + e2.getMessage());
            }
        }
    }

    @Override
    public void stop() {
        if (thread != null) {
            stopped.set(true);
            reset.reset();
        }
    }

    @Override
    public void join() throws InterruptedException {
        if (thread != null) {
            thread.join();
        }
    }
}
