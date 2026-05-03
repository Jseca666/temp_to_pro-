package com.genymobile.scrcpy.control;

import com.genymobile.scrcpy.device.Position;
import com.genymobile.scrcpy.util.Binary;
import com.genymobile.scrcpy.util.ServerVideoLog;

import android.os.SystemClock;

import java.io.BufferedInputStream;
import java.io.DataInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;

public class ControlMessageReader {

    private static final int MESSAGE_MAX_SIZE = 1 << 18; // 256k

    public static final int CLIPBOARD_TEXT_MAX_LENGTH = MESSAGE_MAX_SIZE - 14; // type: 1 byte; sequence: 8 bytes; paste flag: 1 byte; length: 4 bytes
    public static final int INJECT_TEXT_MAX_LENGTH = 300;

    private final DataInputStream dis;
    private long probeControlSeq;
    private long probeLastTypeReadNs = -1;

    public ControlMessageReader(InputStream rawInputStream) {
        dis = new DataInputStream(new BufferedInputStream(rawInputStream));
    }

    public ControlMessage read() throws IOException {
        boolean probe = ServerVideoLog.transportProbeEnabled();
        long readSeq = probe ? ++probeControlSeq : 0;
        long readStartNs = probe ? SystemClock.elapsedRealtimeNanos() : 0;
        if (probe) {
            ServerVideoLog.appendTransportProbe("CTRL_PROBE recv_begin seq=" + readSeq
                    + " readStartNs=" + readStartNs);
        }
        int type = dis.readUnsignedByte();
        long typeReadNs = probe ? SystemClock.elapsedRealtimeNanos() : 0;
        if (probe) {
            ServerVideoLog.appendTransportProbe("CTRL_PROBE recv_type seq=" + readSeq
                    + " type=" + type
                    + " waitTypeUs=" + ((typeReadNs - readStartNs) / 1000));
        }
        ControlMessage msg;
        switch (type) {
            case ControlMessage.TYPE_INJECT_KEYCODE:
                msg = parseInjectKeycode();
                break;
            case ControlMessage.TYPE_INJECT_TEXT:
                msg = parseInjectText();
                break;
            case ControlMessage.TYPE_INJECT_TOUCH_EVENT:
                msg = parseInjectTouchEvent(false, false);
                break;
            case ControlMessage.TYPE_INJECT_TOUCH_EVENT_RICH:
                msg = parseInjectTouchEvent(true, false);
                break;
            case ControlMessage.TYPE_INJECT_TOUCH_EVENT_RICH_PRECISE:
                msg = parseInjectTouchEvent(true, true);
                break;
            case ControlMessage.TYPE_INJECT_SCROLL_EVENT:
                msg = parseInjectScrollEvent();
                break;
            case ControlMessage.TYPE_BACK_OR_SCREEN_ON:
                msg = parseBackOrScreenOnEvent();
                break;
            case ControlMessage.TYPE_GET_CLIPBOARD:
                msg = parseGetClipboard();
                break;
            case ControlMessage.TYPE_SET_CLIPBOARD:
                msg = parseSetClipboard();
                break;
            case ControlMessage.TYPE_SET_DISPLAY_POWER:
                msg = parseSetDisplayPower();
                break;
            case ControlMessage.TYPE_EXPAND_NOTIFICATION_PANEL:
            case ControlMessage.TYPE_EXPAND_SETTINGS_PANEL:
            case ControlMessage.TYPE_COLLAPSE_PANELS:
            case ControlMessage.TYPE_ROTATE_DEVICE:
            case ControlMessage.TYPE_OPEN_HARD_KEYBOARD_SETTINGS:
            case ControlMessage.TYPE_RESET_VIDEO:
                msg = ControlMessage.createEmpty(type);
                break;
            case ControlMessage.TYPE_UHID_CREATE:
                msg = parseUhidCreate();
                break;
            case ControlMessage.TYPE_UHID_INPUT:
                msg = parseUhidInput();
                break;
            case ControlMessage.TYPE_UHID_DESTROY:
                msg = parseUhidDestroy();
                break;
            case ControlMessage.TYPE_START_APP:
                msg = parseStartApp();
                break;
            default:
                throw new ControlProtocolException("Unknown event type: " + type);
        }
        if (probe) {
            recordReadProbe(readSeq, type, msg, readStartNs, typeReadNs, SystemClock.elapsedRealtimeNanos());
        }
        return msg;
    }

    private void recordReadProbe(long readSeq, int type, ControlMessage msg, long readStartNs, long typeReadNs, long parseEndNs) {
        long interArrivalUs = probeLastTypeReadNs >= 0 ? (typeReadNs - probeLastTypeReadNs) / 1000 : -1;
        probeLastTypeReadNs = typeReadNs;

        StringBuilder line = new StringBuilder(160);
        line.append("CTRL_PROBE recv seq=").append(readSeq)
                .append(" type=").append(type)
                .append(" interArrivalUs=").append(interArrivalUs)
                .append(" waitTypeUs=").append((typeReadNs - readStartNs) / 1000)
                .append(" parseUs=").append((parseEndNs - typeReadNs) / 1000);
        if (isTouchType(type)) {
            TouchSample sample = msg.getTouchSample();
            line.append(" action=").append(msg.getAction())
                    .append(" pointerId=").append(msg.getPointerId())
                    .append(" position=").append(msg.getPosition())
                    .append(" fracX=").append(sample != null ? sample.getPositionFracX() : 0)
                    .append(" fracY=").append(sample != null ? sample.getPositionFracY() : 0)
                    .append(" sampleHz=").append(sample != null ? sample.getSampleHz() : 0)
                    .append(" gestureKind=").append(sample != null ? sample.getGestureKind() : 0)
                    .append(" richFlags=").append(sample != null ? sample.getRichTouchFlags() : 0);
        }
        ServerVideoLog.appendTransportProbe(line.toString());
    }

    private static boolean isTouchType(int type) {
        return type == ControlMessage.TYPE_INJECT_TOUCH_EVENT
                || type == ControlMessage.TYPE_INJECT_TOUCH_EVENT_RICH
                || type == ControlMessage.TYPE_INJECT_TOUCH_EVENT_RICH_PRECISE;
    }

    private ControlMessage parseInjectKeycode() throws IOException {
        int action = dis.readUnsignedByte();
        int keycode = dis.readInt();
        int repeat = dis.readInt();
        int metaState = dis.readInt();
        return ControlMessage.createInjectKeycode(action, keycode, repeat, metaState);
    }

    private int parseBufferLength(int sizeBytes) throws IOException {
        assert sizeBytes > 0 && sizeBytes <= 4;
        int value = 0;
        for (int i = 0; i < sizeBytes; ++i) {
            value = (value << 8) | dis.readUnsignedByte();
        }
        return value;
    }

    private String parseString(int sizeBytes) throws IOException {
        assert sizeBytes > 0 && sizeBytes <= 4;
        byte[] data = parseByteArray(sizeBytes);
        return new String(data, StandardCharsets.UTF_8);
    }

    private String parseString() throws IOException {
        return parseString(4);
    }

    private byte[] parseByteArray(int sizeBytes) throws IOException {
        int len = parseBufferLength(sizeBytes);
        byte[] data = new byte[len];
        dis.readFully(data);
        return data;
    }

    private ControlMessage parseInjectText() throws IOException {
        String text = parseString();
        return ControlMessage.createInjectText(text);
    }

    private ControlMessage parseInjectTouchEvent(boolean rich, boolean precise) throws IOException {
        int action = dis.readUnsignedByte();
        long pointerId = dis.readLong();
        Position position = parsePosition();
        int positionFracX = 0;
        int positionFracY = 0;
        if (precise) {
            positionFracX = dis.readUnsignedByte();
            positionFracY = dis.readUnsignedByte();
        }
        float pressure = Binary.u16FixedPointToFloat(dis.readShort());
        int actionButton = dis.readInt();
        int buttons = dis.readInt();
        if (rich) {
            int touchMajor = dis.readUnsignedShort();
            int touchMinor = dis.readUnsignedShort();
            int azimuth = dis.readUnsignedShort();
            int sampleHz = dis.readUnsignedShort();
            int syncWindowMs = dis.readUnsignedShort();
            int releaseHoldMs = dis.readUnsignedShort();
            float positionSmoothing = dis.readUnsignedShort() / 1000f;
            float minMoveDistance = dis.readUnsignedShort() / 100f;
            float velocityGain = dis.readUnsignedShort() / 1000f;
            float pressureScale = dis.readUnsignedShort() / 1000f;
            int orientationMode = dis.readUnsignedByte();
            int motionProfile = dis.readUnsignedByte();
            int gestureKind = dis.readUnsignedByte();
            int richTouchFlags = dis.readUnsignedByte();
            if (precise) {
                return ControlMessage.createInjectTouchEventRichPrecise(action, pointerId, position, positionFracX, positionFracY,
                        pressure, actionButton, buttons,
                        touchMajor, touchMinor, azimuth,
                        sampleHz, syncWindowMs, releaseHoldMs,
                        positionSmoothing, minMoveDistance, velocityGain, pressureScale,
                        orientationMode, motionProfile, gestureKind, richTouchFlags);
            }
            return ControlMessage.createInjectTouchEventRich(action, pointerId, position, pressure, actionButton, buttons,
                    touchMajor, touchMinor, azimuth,
                    sampleHz, syncWindowMs, releaseHoldMs,
                    positionSmoothing, minMoveDistance, velocityGain, pressureScale,
                    orientationMode, motionProfile, gestureKind, richTouchFlags);
        }
        return ControlMessage.createInjectTouchEvent(action, pointerId, position, pressure, actionButton, buttons);
    }

    private ControlMessage parseInjectScrollEvent() throws IOException {
        Position position = parsePosition();
        // Binary.i16FixedPointToFloat() decodes values assuming the full range is [-1, 1], but the actual range is [-16, 16].
        float hScroll = Binary.i16FixedPointToFloat(dis.readShort()) * 16;
        float vScroll = Binary.i16FixedPointToFloat(dis.readShort()) * 16;
        int buttons = dis.readInt();
        return ControlMessage.createInjectScrollEvent(position, hScroll, vScroll, buttons);
    }

    private ControlMessage parseBackOrScreenOnEvent() throws IOException {
        int action = dis.readUnsignedByte();
        return ControlMessage.createBackOrScreenOn(action);
    }

    private ControlMessage parseGetClipboard() throws IOException {
        int copyKey = dis.readUnsignedByte();
        return ControlMessage.createGetClipboard(copyKey);
    }

    private ControlMessage parseSetClipboard() throws IOException {
        long sequence = dis.readLong();
        boolean paste = dis.readByte() != 0;
        String text = parseString();
        return ControlMessage.createSetClipboard(sequence, text, paste);
    }

    private ControlMessage parseSetDisplayPower() throws IOException {
        boolean on = dis.readBoolean();
        return ControlMessage.createSetDisplayPower(on);
    }

    private ControlMessage parseUhidCreate() throws IOException {
        int id = dis.readUnsignedShort();
        int vendorId = dis.readUnsignedShort();
        int productId = dis.readUnsignedShort();
        String name = parseString(1);
        byte[] data = parseByteArray(2);
        return ControlMessage.createUhidCreate(id, vendorId, productId, name, data);
    }

    private ControlMessage parseUhidInput() throws IOException {
        int id = dis.readUnsignedShort();
        byte[] data = parseByteArray(2);
        return ControlMessage.createUhidInput(id, data);
    }

    private ControlMessage parseUhidDestroy() throws IOException {
        int id = dis.readUnsignedShort();
        return ControlMessage.createUhidDestroy(id);
    }

    private ControlMessage parseStartApp() throws IOException {
        String name = parseString(1);
        return ControlMessage.createStartApp(name);
    }

    private Position parsePosition() throws IOException {
        int x = dis.readInt();
        int y = dis.readInt();
        int screenWidth = dis.readUnsignedShort();
        int screenHeight = dis.readUnsignedShort();
        return new Position(x, y, screenWidth, screenHeight);
    }
}
