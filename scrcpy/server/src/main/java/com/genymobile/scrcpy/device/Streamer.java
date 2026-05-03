package com.genymobile.scrcpy.device;

import com.genymobile.scrcpy.audio.AudioCodec;
import com.genymobile.scrcpy.util.Codec;
import com.genymobile.scrcpy.util.IO;
import com.genymobile.scrcpy.util.Ln;
import com.genymobile.scrcpy.util.ServerVideoLog;
import com.genymobile.scrcpy.video.VideoCodec;

import android.media.MediaCodec;
import android.os.SystemClock;

import java.io.FileDescriptor;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Arrays;

public final class Streamer {

    private static final long PACKET_FLAG_CONFIG = 1L << 63;
    private static final long PACKET_FLAG_KEY_FRAME = 1L << 62;
    private static final long VIDEO_STATS_INTERVAL_MS = 1000;

    private final FileDescriptor fd;
    private final Codec codec;
    private final boolean sendCodecMeta;
    private final boolean sendFrameMeta;

    private final ByteBuffer headerBuffer = ByteBuffer.allocate(12);
    private long videoStatsStartMs;
    private int videoStatsFrames;
    private long videoStatsBytes;
    private long videoStatsWriteUs;
    private long videoStatsMaxWriteUs;
    private long lastVideoWriteUs;
    private long probePacketSeq;
    private long probeLastNonConfigPtsUs = -1;
    private long probeLastPacketWriteEndNs = -1;

    public Streamer(FileDescriptor fd, Codec codec, boolean sendCodecMeta, boolean sendFrameMeta) {
        this.fd = fd;
        this.codec = codec;
        this.sendCodecMeta = sendCodecMeta;
        this.sendFrameMeta = sendFrameMeta;
    }

    public Codec getCodec() {
        return codec;
    }

    public long getLastVideoWriteUs() {
        return lastVideoWriteUs;
    }

    public void writeAudioHeader() throws IOException {
        if (sendCodecMeta) {
            ByteBuffer buffer = ByteBuffer.allocate(4);
            buffer.putInt(codec.getId());
            buffer.flip();
            IO.writeFully(fd, buffer);
        }
    }

    public void writeVideoHeader(Size videoSize) throws IOException {
        if (sendCodecMeta) {
            ByteBuffer buffer = ByteBuffer.allocate(12);
            buffer.putInt(codec.getId());
            buffer.putInt(videoSize.getWidth());
            buffer.putInt(videoSize.getHeight());
            buffer.flip();
            IO.writeFully(fd, buffer);
        }
    }

    public void writeDisableStream(boolean error) throws IOException {
        // Writing a specific code as codec-id means that the device disables the stream
        //   code 0: it explicitly disables the stream (because it could not capture audio), scrcpy should continue mirroring video only
        //   code 1: a configuration error occurred, scrcpy must be stopped
        byte[] code = new byte[4];
        if (error) {
            code[3] = 1;
        }
        IO.writeFully(fd, code, 0, code.length);
    }

    public void writePacket(ByteBuffer buffer, long pts, boolean config, boolean keyFrame) throws IOException {
        boolean videoPacket = codec instanceof VideoCodec;
        boolean probe = videoPacket && ServerVideoLog.transportProbeEnabled();
        long writeStartNs = videoPacket ? SystemClock.elapsedRealtimeNanos() : 0;
        long headerStartNs = 0;
        long headerEndNs = 0;
        long payloadStartNs = 0;
        long payloadEndNs = 0;

        if (config) {
            if (codec == AudioCodec.OPUS) {
                fixOpusConfigPacket(buffer);
            } else if (codec == AudioCodec.FLAC) {
                fixFlacConfigPacket(buffer);
            }
        }

        int packetSize = buffer.remaining();
        long probeSeq = probe ? ++probePacketSeq : 0;
        if (probe) {
            ServerVideoLog.appendTransportProbe("VID_PROBE packet_write_begin seq=" + probeSeq
                    + " codec=" + codec.getName()
                    + " bytes=" + packetSize
                    + " ptsUs=" + pts
                    + " config=" + (config ? 1 : 0)
                    + " key=" + (keyFrame ? 1 : 0)
                    + " writeStartNs=" + writeStartNs);
        }
        if (sendFrameMeta) {
            if (probe) {
                headerStartNs = SystemClock.elapsedRealtimeNanos();
            }
            writeFrameMeta(fd, buffer.remaining(), pts, config, keyFrame);
            if (probe) {
                headerEndNs = SystemClock.elapsedRealtimeNanos();
            }
        }

        if (probe) {
            payloadStartNs = SystemClock.elapsedRealtimeNanos();
        }
        IO.writeFully(fd, buffer);
        if (probe) {
            payloadEndNs = SystemClock.elapsedRealtimeNanos();
        }
        if (videoPacket && !config) {
            long writeUs = (SystemClock.elapsedRealtimeNanos() - writeStartNs) / 1000;
            lastVideoWriteUs = writeUs;
            recordVideoStats(packetSize, writeUs);
        }
        if (probe) {
            recordTransportProbe(probeSeq, packetSize, pts, config, keyFrame, writeStartNs,
                    headerStartNs, headerEndNs, payloadStartNs, payloadEndNs);
        }
    }

    private void recordTransportProbe(long probeSeq, int packetSize, long pts, boolean config, boolean keyFrame,
            long writeStartNs, long headerStartNs, long headerEndNs, long payloadStartNs, long payloadEndNs) {
        long ptsDeltaUs = -1;
        if (!config) {
            if (probeLastNonConfigPtsUs >= 0) {
                ptsDeltaUs = pts - probeLastNonConfigPtsUs;
            }
            probeLastNonConfigPtsUs = pts;
        }

        long writeEndNs = payloadEndNs > 0 ? payloadEndNs : SystemClock.elapsedRealtimeNanos();
        long outputGapUs = probeLastPacketWriteEndNs >= 0 ? (writeStartNs - probeLastPacketWriteEndNs) / 1000 : -1;
        probeLastPacketWriteEndNs = writeEndNs;

        long headerUs = headerEndNs > headerStartNs ? (headerEndNs - headerStartNs) / 1000 : 0;
        long payloadUs = payloadEndNs > payloadStartNs ? (payloadEndNs - payloadStartNs) / 1000 : 0;
        long totalUs = (writeEndNs - writeStartNs) / 1000;
        ServerVideoLog.appendTransportProbe("VID_PROBE packet_write seq=" + probeSeq
                + " codec=" + codec.getName()
                + " bytes=" + packetSize
                + " headerUs=" + headerUs
                + " payloadUs=" + payloadUs
                + " totalUs=" + totalUs
                + " ptsUs=" + pts
                + " ptsDeltaUs=" + ptsDeltaUs
                + " outputGapUs=" + outputGapUs
                + " config=" + (config ? 1 : 0)
                + " key=" + (keyFrame ? 1 : 0)
                + " writeStartNs=" + writeStartNs
                + " writeEndNs=" + writeEndNs);
    }

    private void recordVideoStats(int packetSize, long writeUs) {
        long nowMs = SystemClock.uptimeMillis();
        if (videoStatsStartMs == 0) {
            videoStatsStartMs = nowMs;
        }

        ++videoStatsFrames;
        videoStatsBytes += packetSize;
        videoStatsWriteUs += writeUs;
        videoStatsMaxWriteUs = Math.max(videoStatsMaxWriteUs, writeUs);

        long elapsedMs = nowMs - videoStatsStartMs;
        if (elapsedMs < VIDEO_STATS_INTERVAL_MS) {
            return;
        }

        long fps = videoStatsFrames * 1000L / Math.max(1, elapsedMs);
        long mbpsX10 = videoStatsBytes * 8L * 10L / Math.max(1, elapsedMs) / 1000L;
        long avgWriteUs = videoStatsWriteUs / Math.max(1, videoStatsFrames);
        String line = "Video stream stats: fps=" + fps
                + " bitrate=" + (mbpsX10 / 10) + "." + (mbpsX10 % 10) + "Mbps"
                + " avg_write=" + avgWriteUs + "us"
                + " max_write=" + videoStatsMaxWriteUs + "us";
        Ln.d(line);
        ServerVideoLog.append("stream fps=" + fps
                + " bitrate=" + (mbpsX10 / 10) + "." + (mbpsX10 % 10) + "Mbps"
                + " avg_write_us=" + avgWriteUs
                + " max_write_us=" + videoStatsMaxWriteUs);

        videoStatsStartMs = nowMs;
        videoStatsFrames = 0;
        videoStatsBytes = 0;
        videoStatsWriteUs = 0;
        videoStatsMaxWriteUs = 0;
    }

    public void writePacket(ByteBuffer codecBuffer, MediaCodec.BufferInfo bufferInfo) throws IOException {
        long pts = bufferInfo.presentationTimeUs;
        boolean config = (bufferInfo.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0;
        boolean keyFrame = (bufferInfo.flags & MediaCodec.BUFFER_FLAG_KEY_FRAME) != 0;
        writePacket(codecBuffer, pts, config, keyFrame);
    }

    private void writeFrameMeta(FileDescriptor fd, int packetSize, long pts, boolean config, boolean keyFrame) throws IOException {
        headerBuffer.clear();

        long ptsAndFlags;
        if (config) {
            ptsAndFlags = PACKET_FLAG_CONFIG; // non-media data packet
        } else {
            ptsAndFlags = pts;
            if (keyFrame) {
                ptsAndFlags |= PACKET_FLAG_KEY_FRAME;
            }
        }

        headerBuffer.putLong(ptsAndFlags);
        headerBuffer.putInt(packetSize);
        headerBuffer.flip();
        IO.writeFully(fd, headerBuffer);
    }

    private static void fixOpusConfigPacket(ByteBuffer buffer) throws IOException {
        // Here is an example of the config packet received for an OPUS stream:
        //
        // 00000000  41 4f 50 55 53 48 44 52  13 00 00 00 00 00 00 00  |AOPUSHDR........|
        // -------------- BELOW IS THE PART WE MUST PUT AS EXTRADATA  -------------------
        // 00000010  4f 70 75 73 48 65 61 64  01 01 38 01 80 bb 00 00  |OpusHead..8.....|
        // 00000020  00 00 00                                          |...             |
        // ------------------------------------------------------------------------------
        // 00000020           41 4f 50 55 53  44 4c 59 08 00 00 00 00  |   AOPUSDLY.....|
        // 00000030  00 00 00 a0 2e 63 00 00  00 00 00 41 4f 50 55 53  |.....c.....AOPUS|
        // 00000040  50 52 4c 08 00 00 00 00  00 00 00 00 b4 c4 04 00  |PRL.............|
        // 00000050  00 00 00                                          |...|
        //
        // Each "section" is prefixed by a 64-bit ID and a 64-bit length.
        //
        // <https://developer.android.com/reference/android/media/MediaCodec#CSD>

        if (buffer.remaining() < 16) {
            throw new IOException("Not enough data in OPUS config packet");
        }

        final byte[] opusHeaderId = {'A', 'O', 'P', 'U', 'S', 'H', 'D', 'R'};
        byte[] idBuffer = new byte[8];
        buffer.get(idBuffer);
        if (!Arrays.equals(idBuffer, opusHeaderId)) {
            throw new IOException("OPUS header not found");
        }

        // The size is in native byte-order
        long sizeLong = buffer.getLong();
        if (sizeLong < 0 || sizeLong >= 0x7FFFFFFF) {
            throw new IOException("Invalid block size in OPUS header: " + sizeLong);
        }

        int size = (int) sizeLong;
        if (buffer.remaining() < size) {
            throw new IOException("Not enough data in OPUS header (invalid size: " + size + ")");
        }

        // Set the buffer to point to the OPUS header slice
        buffer.limit(buffer.position() + size);
    }

    private static void fixFlacConfigPacket(ByteBuffer buffer) throws IOException {
        // 00000000  66 4c 61 43 00 00 00 22                           |fLaC..."        |
        // -------------- BELOW IS THE PART WE MUST PUT AS EXTRADATA  -------------------
        // 00000000                           10 00 10 00 00 00 00 00  |        ........|
        // 00000010  00 00 0b b8 02 f0 00 00  00 00 00 00 00 00 00 00  |................|
        // 00000020  00 00 00 00 00 00 00 00  00 00                    |..........      |
        // ------------------------------------------------------------------------------
        // 00000020                                 84 00 00 28 20 00  |          ...( .|
        // 00000030  00 00 72 65 66 65 72 65  6e 63 65 20 6c 69 62 46  |..reference libF|
        // 00000040  4c 41 43 20 31 2e 33 2e  32 20 32 30 32 32 31 30  |LAC 1.3.2 202210|
        // 00000050  32 32 00 00 00 00                                 |22....|
        //
        // <https://developer.android.com/reference/android/media/MediaCodec#CSD>

        if (buffer.remaining() < 8) {
            throw new IOException("Not enough data in FLAC config packet");
        }

        final byte[] flacHeaderId = {'f', 'L', 'a', 'C'};
        byte[] idBuffer = new byte[4];
        buffer.get(idBuffer);
        if (!Arrays.equals(idBuffer, flacHeaderId)) {
            throw new IOException("FLAC header not found");
        }

        // The size is in big-endian
        buffer.order(ByteOrder.BIG_ENDIAN);

        int size = buffer.getInt();
        if (buffer.remaining() < size) {
            throw new IOException("Not enough data in FLAC header (invalid size: " + size + ")");
        }

        // Set the buffer to point to the FLAC header slice
        buffer.limit(buffer.position() + size);
    }
}
