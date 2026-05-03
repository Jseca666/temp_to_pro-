package com.genymobile.scrcpy.control;

import com.genymobile.scrcpy.device.Point;
import com.genymobile.scrcpy.device.Size;

import android.view.MotionEvent;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

final class TouchscreenUhid {

    static final int HID_ID = 10;
    static final int CONTACTS = 10;
    static final int REPORT_FINGER_BLOCK_SIZE = 14;
    static final int REPORT_SIZE = 1 + CONTACTS * REPORT_FINGER_BLOCK_SIZE + 1 + 2;
    static final int REPORT_CONTACT_COUNT_OFFSET = 1 + CONTACTS * REPORT_FINGER_BLOCK_SIZE;
    static final int REPORT_SCAN_TIME_OFFSET = REPORT_CONTACT_COUNT_OFFSET + 1;

    private static final int VENDOR_ID = 0x06cb;
    private static final int PRODUCT_ID = 0x0006;
    private static final String NAME = "Synaptics_ts";

    private static final int X_MAX = 20639;
    private static final int Y_MAX = 30959;
    private static final int SIZE_MAX = 1023;
    private static final int DEFAULT_TOUCH_MAJOR = 1000;
    private static final int DEFAULT_TOUCH_MINOR = 1400;
    private static final int DEFAULT_AZIMUTH = 9000;

    private static final byte[] REPORT_DESC = buildReportDesc();
    private static final List<byte[]> NO_REPORTS = Collections.emptyList();

    private static final class HidContact {
        private boolean present;
        private boolean tipSwitch;
        private boolean inRange;
        private boolean confidence;
        private int contactId;
        private int x;
        private int y;
        private int width;
        private int height;
        private int pressure;
        private int azimuth;

        private void clear() {
            present = false;
            tipSwitch = false;
            inRange = false;
            confidence = false;
            contactId = 0;
            x = 0;
            y = 0;
            width = 0;
            height = 0;
            pressure = 0;
            azimuth = 0;
        }
    }

    private static final class PointerSlot {
        private boolean active;
        private boolean pendingRelease;
        private boolean finalizePendingCommit;
        private long pointerId;
        private int contactId;
        private double directResidualX;
        private double directResidualY;
        private int gestureKind = TouchSample.GESTURE_KIND_UNSPECIFIED;
        private int richTouchFlags;
        private TouchSimulation.Config config = TouchSimulation.Config.defaults(TouchSimulation.MotionProfile.NATURAL);
        private TouchSimulation.Runtime runtime = new TouchSimulation.Runtime(config);
        private final TouchSimulation.SlotState sampling = new TouchSimulation.SlotState();

        private void resetConfig(TouchSample sample) {
            TouchSample effectiveSample = sample != null ? sample : new TouchSample(0f);
            config = TouchSimulation.Config.fromSample(effectiveSample);
            runtime = new TouchSimulation.Runtime(config);
            gestureKind = effectiveSample.getGestureKind();
            richTouchFlags = effectiveSample.getRichTouchFlags();
        }

        private void applyConfig(TouchSample sample) {
            if (sample != null && sample.hasRuntimeConfig()) {
                TouchSimulation.Config.applyOverrides(config, sample);
                runtime = new TouchSimulation.Runtime(config);
                gestureKind = sample.getGestureKind();
                richTouchFlags = sample.getRichTouchFlags();
            }
        }

        private boolean isTransportOnlyTap() {
            boolean directSpatial = (richTouchFlags & TouchSample.FLAG_DIRECT_SPATIAL) != 0;
            boolean transportOnly = (richTouchFlags & TouchSample.FLAG_TRANSPORT_ONLY) != 0;
            return directSpatial
                    && transportOnly
                    && (gestureKind == TouchSample.GESTURE_KIND_SINGLE_POINT_TAP
                    || gestureKind == TouchSample.GESTURE_KIND_MULTI_POINT_TAP);
        }

        private boolean isTransportOnlyDirectSpatial() {
            boolean directSpatial = (richTouchFlags & TouchSample.FLAG_DIRECT_SPATIAL) != 0;
            boolean transportOnly = (richTouchFlags & TouchSample.FLAG_TRANSPORT_ONLY) != 0;
            return directSpatial && transportOnly && gestureKind != TouchSample.GESTURE_KIND_UNSPECIFIED;
        }

        private void clear() {
            active = false;
            pendingRelease = false;
            finalizePendingCommit = false;
            pointerId = 0;
            contactId = 0;
            directResidualX = 0.0;
            directResidualY = 0.0;
            gestureKind = TouchSample.GESTURE_KIND_UNSPECIFIED;
            richTouchFlags = 0;
            config = TouchSimulation.Config.defaults(TouchSimulation.MotionProfile.NATURAL);
            runtime = new TouchSimulation.Runtime(config);
            sampling.clear();
        }
    }

    private static final class MappedAxis {
        private final int value;
        private final double residual;

        private MappedAxis(int value, double residual) {
            this.value = value;
            this.residual = residual;
        }
    }

    private static final class MappedPoint {
        private final int x;
        private final int y;

        private MappedPoint(int x, int y) {
            this.x = x;
            this.y = y;
        }
    }

    private final HidContact[] contacts = new HidContact[CONTACTS];
    private final PointerSlot[] slots = new PointerSlot[CONTACTS];

    private int nextContactId = 1;
    private int scanTime;
    private int activePointerCount;
    private int soleActiveSlot = -1;
    private int lastPointerSlot = -1;
    private long lastPointerId;
    private long syncTickUs;

    TouchscreenUhid() {
        for (int i = 0; i < CONTACTS; ++i) {
            contacts[i] = new HidContact();
            slots[i] = new PointerSlot();
        }
    }

    static boolean isTouchscreen(int id) {
        return id == HID_ID;
    }

    static boolean ensureOpen(UhidManager uhidManager) throws IOException {
        if (!uhidManager.isOpen(HID_ID)) {
            uhidManager.open(HID_ID, VENDOR_ID, PRODUCT_ID, NAME, REPORT_DESC);
            return true;
        }
        return false;
    }

    static void close(UhidManager uhidManager) {
        if (uhidManager.isOpen(HID_ID)) {
            uhidManager.close(HID_ID);
        }
    }

    static boolean matchesCreate(int vendorId, int productId, String name, byte[] reportDesc) {
        return vendorId == VENDOR_ID
                && productId == PRODUCT_ID
                && NAME.equals(name)
                && Arrays.equals(REPORT_DESC, reportDesc);
    }

    static byte[] getReportDesc() {
        return REPORT_DESC.clone();
    }

    synchronized void reset() {
        for (int i = 0; i < CONTACTS; ++i) {
            contacts[i].clear();
            slots[i].clear();
        }
        nextContactId = 1;
        scanTime = 0;
        activePointerCount = 0;
        soleActiveSlot = -1;
        lastPointerSlot = -1;
        lastPointerId = 0;
        syncTickUs = 0L;
    }

    synchronized byte[] buildIdleReport() {
        return buildReport();
    }

    synchronized List<byte[]> update(int action, long pointerId, Point point, float pressure, Size displaySize) {
        return update(action, pointerId, point, new TouchSample(pressure), displaySize);
    }

    synchronized List<byte[]> update(int action, long pointerId, Point point, TouchSample touchSample, Size displaySize) {
        TouchSample sample = touchSample != null ? touchSample : new TouchSample(0f);
        long currentUs = TouchSimulation.nowUs();
        List<byte[]> reports = new ArrayList<>(3);
        reports.addAll(flushPendingReleasesInternal(currentUs));

        if (point == null || displaySize == null) {
            return reports.isEmpty() ? NO_REPORTS : reports;
        }

        int maskedAction = action & MotionEvent.ACTION_MASK;
        switch (maskedAction) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                reports.addAll(handleDown(pointerId, point, sample, displaySize, currentUs));
                break;
            case MotionEvent.ACTION_MOVE:
                reports.addAll(handleMove(pointerId, point, sample, displaySize, currentUs));
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                reports.addAll(handleUp(pointerId, point, sample, displaySize, currentUs));
                break;
            case MotionEvent.ACTION_CANCEL:
                reports.addAll(handleCancel(currentUs));
                break;
            default:
                break;
        }

        return reports.isEmpty() ? NO_REPORTS : reports;
    }

    synchronized List<byte[]> update(int action, long pointerId, PrecisePoint point, TouchSample touchSample, Size displaySize) {
        TouchSample sample = touchSample != null ? touchSample : new TouchSample(0f);
        long currentUs = TouchSimulation.nowUs();
        List<byte[]> reports = new ArrayList<>(3);
        reports.addAll(flushPendingReleasesInternal(currentUs));

        if (point == null || displaySize == null) {
            return reports.isEmpty() ? NO_REPORTS : reports;
        }

        int maskedAction = action & MotionEvent.ACTION_MASK;
        switch (maskedAction) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                reports.addAll(handleDown(pointerId, point, sample, displaySize, currentUs));
                break;
            case MotionEvent.ACTION_MOVE:
                reports.addAll(handleMove(pointerId, point, sample, displaySize, currentUs));
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                reports.addAll(handleUp(pointerId, point, sample, displaySize, currentUs));
                break;
            case MotionEvent.ACTION_CANCEL:
                reports.addAll(handleCancel(currentUs));
                break;
            default:
                break;
        }

        return reports.isEmpty() ? NO_REPORTS : reports;
    }

    synchronized long nextPendingReleaseDelayUs(long currentUs) {
        long nextDelayUs = Long.MAX_VALUE;
        for (PointerSlot slot : slots) {
            if (!slot.active || !slot.pendingRelease || slot.sampling.releaseDeadlineUs == 0L) {
                continue;
            }

            long delayUs = slot.sampling.releaseDeadlineUs - currentUs;
            if (delayUs <= 0L) {
                return 0L;
            }
            if (delayUs < nextDelayUs) {
                nextDelayUs = delayUs;
            }
        }
        return nextDelayUs == Long.MAX_VALUE ? -1L : nextDelayUs;
    }

    synchronized List<byte[]> flushPendingReleases(long currentUs) {
        return flushPendingReleasesInternal(currentUs);
    }

    private List<byte[]> handleDown(long pointerId, Point point, TouchSample touchSample, Size displaySize, long currentUs) {
        List<byte[]> reports = new ArrayList<>(2);
        int slot = acquireSlotForDown(pointerId, touchSample, reports);
        if (slot == -1) {
            return reports.isEmpty() ? NO_REPORTS : reports;
        }

        PointerSlot slotState = slots[slot];
        boolean directSpatialTransport = touchSample != null && touchSample.isTransportOnlyDirectSpatial();
        MappedPoint mappedPoint = directSpatialTransport
                ? mapDirectSpatialPoint(slotState, point, touchSample, displaySize, true)
                : new MappedPoint(
                        mapCoordinate(point.getX(), displaySize.getWidth(), X_MAX),
                        mapCoordinate(point.getY(), displaySize.getHeight(), Y_MAX));
        int mappedX = mappedPoint.x;
        int mappedY = mappedPoint.y;
        int width = resolveTouchMajor(slotState.config, touchSample);
        int height = resolveTouchMinor(slotState.config, touchSample);
        int azimuth = resolveAzimuth(slotState, touchSample, mappedX, mappedY);
        int pressure = TouchSimulation.normalizePressure(touchSample.getPressure(), slotState.config.pressureScale);

        if (!updateContact(slot, mappedX, mappedY, pressure, width, height, azimuth)) {
            return reports.isEmpty() ? NO_REPORTS : reports;
        }

        TouchSimulation.markEmit(slotState.sampling, mappedX, mappedY, width, height, azimuth, touchSample.getPressure(),
                pickSyncTickUs(slotState, currentUs));
        reports.add(buildReport());
        return reports;
    }

    private List<byte[]> handleDown(long pointerId, PrecisePoint point, TouchSample touchSample, Size displaySize, long currentUs) {
        List<byte[]> reports = new ArrayList<>(2);
        int slot = acquireSlotForDown(pointerId, touchSample, reports);
        if (slot == -1) {
            return reports.isEmpty() ? NO_REPORTS : reports;
        }

        PointerSlot slotState = slots[slot];
        MappedPoint mappedPoint = mapDirectSpatialPoint(slotState, point, displaySize, true);
        int mappedX = mappedPoint.x;
        int mappedY = mappedPoint.y;
        int width = resolveTouchMajor(slotState.config, touchSample);
        int height = resolveTouchMinor(slotState.config, touchSample);
        int azimuth = resolveAzimuth(slotState, touchSample, mappedX, mappedY);
        int pressure = TouchSimulation.normalizePressure(touchSample.getPressure(), slotState.config.pressureScale);

        if (!updateContact(slot, mappedX, mappedY, pressure, width, height, azimuth)) {
            return reports.isEmpty() ? NO_REPORTS : reports;
        }

        TouchSimulation.markEmit(slotState.sampling, mappedX, mappedY, width, height, azimuth, touchSample.getPressure(),
                pickSyncTickUs(slotState, currentUs));
        reports.add(buildReport());
        return reports;
    }

    private List<byte[]> handleMove(long pointerId, Point point, TouchSample touchSample, Size displaySize, long currentUs) {
        int slot = findSlot(pointerId, false);
        if (slot == -1) {
            return NO_REPORTS;
        }

        PointerSlot slotState = slots[slot];
        slotState.applyConfig(touchSample);
        boolean directSpatialTransportMove = activePointerCount == 1 && soleActiveSlot == slot
                && touchSample != null && touchSample.isTransportOnlyDirectSpatial();
        MappedPoint mappedPoint = directSpatialTransportMove
                ? mapDirectSpatialPoint(slotState, point, touchSample, displaySize, false)
                : new MappedPoint(
                        mapCoordinate(point.getX(), displaySize.getWidth(), X_MAX),
                        mapCoordinate(point.getY(), displaySize.getHeight(), Y_MAX));
        int mappedX = mappedPoint.x;
        int mappedY = mappedPoint.y;
        int width = resolveTouchMajor(slotState.config, touchSample);
        int height = resolveTouchMinor(slotState.config, touchSample);
        int azimuth = resolveAzimuth(slotState, touchSample, mappedX, mappedY);

        if (activePointerCount == 1 && soleActiveSlot == slot) {
            boolean pressureChanged = !slotState.sampling.hasPosition
                    || Math.abs(slotState.sampling.lastPressure - touchSample.getPressure()) >= 0.01f;
            boolean shapeChanged = !slotState.sampling.hasPosition
                    || slotState.sampling.lastWidth != width
                    || slotState.sampling.lastHeight != height;
            boolean orientationChanged = !slotState.sampling.hasPosition
                    || slotState.sampling.lastAzimuth != azimuth;
            if (!directSpatialTransportMove
                    && !pressureChanged && !shapeChanged && !orientationChanged
                    && !TouchSimulation.shouldEmitMove(slotState.config, slotState.runtime, slotState.sampling, mappedX, mappedY, currentUs)) {
                return NO_REPORTS;
            }

            if (!directSpatialTransportMove) {
                int[] smoothed = TouchSimulation.applyPositionSmoothing(slotState.config, slotState.sampling, mappedX, mappedY);
                mappedX = smoothed[0];
                mappedY = smoothed[1];
                azimuth = resolveAzimuth(slotState, touchSample, mappedX, mappedY);
            }
        }

        int pressure = TouchSimulation.normalizePressure(touchSample.getPressure(), slotState.config.pressureScale);
        if (!updateContact(slot, mappedX, mappedY, pressure, width, height, azimuth)) {
            return NO_REPORTS;
        }

        TouchSimulation.markEmit(slotState.sampling, mappedX, mappedY, width, height, azimuth, touchSample.getPressure(),
                pickSyncTickUs(slotState, currentUs));
        return Collections.singletonList(buildReport());
    }

    private List<byte[]> handleMove(long pointerId, PrecisePoint point, TouchSample touchSample, Size displaySize, long currentUs) {
        int slot = findSlot(pointerId, false);
        if (slot == -1) {
            return NO_REPORTS;
        }

        PointerSlot slotState = slots[slot];
        slotState.applyConfig(touchSample);
        MappedPoint mappedPoint = mapDirectSpatialPoint(slotState, point, displaySize, false);
        int mappedX = mappedPoint.x;
        int mappedY = mappedPoint.y;
        int width = resolveTouchMajor(slotState.config, touchSample);
        int height = resolveTouchMinor(slotState.config, touchSample);
        int azimuth = resolveAzimuth(slotState, touchSample, mappedX, mappedY);

        int pressure = TouchSimulation.normalizePressure(touchSample.getPressure(), slotState.config.pressureScale);
        if (!updateContact(slot, mappedX, mappedY, pressure, width, height, azimuth)) {
            return NO_REPORTS;
        }

        TouchSimulation.markEmit(slotState.sampling, mappedX, mappedY, width, height, azimuth, touchSample.getPressure(),
                pickSyncTickUs(slotState, currentUs));
        return Collections.singletonList(buildReport());
    }

    private List<byte[]> handleUp(long pointerId, Point point, TouchSample touchSample, Size displaySize, long currentUs) {
        int slot = findSlot(pointerId, false);
        if (slot == -1) {
            return NO_REPORTS;
        }

        PointerSlot slotState = slots[slot];
        slotState.applyConfig(touchSample);
        boolean directSpatialTransport = touchSample != null && touchSample.isTransportOnlyDirectSpatial();
        MappedPoint mappedPoint = directSpatialTransport
                ? mapDirectSpatialPoint(slotState, point, touchSample, displaySize, false)
                : new MappedPoint(
                        mapCoordinate(point.getX(), displaySize.getWidth(), X_MAX),
                        mapCoordinate(point.getY(), displaySize.getHeight(), Y_MAX));
        int mappedX = mappedPoint.x;
        int mappedY = mappedPoint.y;
        int width = resolveTouchMajor(slotState.config, touchSample);
        int height = resolveTouchMinor(slotState.config, touchSample);
        int azimuth = resolveAzimuth(slotState, touchSample, mappedX, mappedY);

        HidContact contact = contacts[slot];
        contact.present = true;
        contact.tipSwitch = false;
        contact.inRange = false;
        contact.confidence = true;
        contact.contactId = slotState.contactId;
        contact.x = mappedX;
        contact.y = mappedY;
        contact.width = width;
        contact.height = height;
        contact.pressure = 0;
        contact.azimuth = azimuth;

        if (slotState.isTransportOnlyDirectSpatial()) {
            TouchSimulation.markRelease(slotState.sampling, slotState.runtime, pickSyncTickUs(slotState, currentUs));
            trackPointerLeftActive(slot);
            return buildImmediateFinalizeReports(slot);
        }

        TouchSimulation.markRelease(slotState.sampling, slotState.runtime, pickSyncTickUs(slotState, currentUs));
        slotState.pendingRelease = true;
        slotState.finalizePendingCommit = false;
        trackPointerLeftActive(slot);
        return Collections.singletonList(buildReport());
    }

    private List<byte[]> handleUp(long pointerId, PrecisePoint point, TouchSample touchSample, Size displaySize, long currentUs) {
        int slot = findSlot(pointerId, false);
        if (slot == -1) {
            return NO_REPORTS;
        }

        PointerSlot slotState = slots[slot];
        slotState.applyConfig(touchSample);
        MappedPoint mappedPoint = mapDirectSpatialPoint(slotState, point, displaySize, false);
        int mappedX = mappedPoint.x;
        int mappedY = mappedPoint.y;
        int width = resolveTouchMajor(slotState.config, touchSample);
        int height = resolveTouchMinor(slotState.config, touchSample);
        int azimuth = resolveAzimuth(slotState, touchSample, mappedX, mappedY);

        HidContact contact = contacts[slot];
        contact.present = true;
        contact.tipSwitch = false;
        contact.inRange = false;
        contact.confidence = true;
        contact.contactId = slotState.contactId;
        contact.x = mappedX;
        contact.y = mappedY;
        contact.width = width;
        contact.height = height;
        contact.pressure = 0;
        contact.azimuth = azimuth;

        if (slotState.isTransportOnlyDirectSpatial()) {
            TouchSimulation.markRelease(slotState.sampling, slotState.runtime, pickSyncTickUs(slotState, currentUs));
            trackPointerLeftActive(slot);
            return buildImmediateFinalizeReports(slot);
        }

        TouchSimulation.markRelease(slotState.sampling, slotState.runtime, pickSyncTickUs(slotState, currentUs));
        slotState.pendingRelease = true;
        slotState.finalizePendingCommit = false;
        trackPointerLeftActive(slot);
        return Collections.singletonList(buildReport());
    }

    private List<byte[]> handleCancel(long currentUs) {
        boolean changed = false;
        List<Integer> immediateFinalizeSlots = new ArrayList<>();
        for (int i = 0; i < CONTACTS; ++i) {
            PointerSlot slotState = slots[i];
            HidContact contact = contacts[i];
            if (!slotState.active || slotState.pendingRelease || !contact.present) {
                continue;
            }

            contact.tipSwitch = false;
            contact.inRange = false;
            contact.pressure = 0;
            changed = true;
            trackPointerLeftActive(i);
            if (slotState.isTransportOnlyDirectSpatial()) {
                immediateFinalizeSlots.add(i);
                continue;
            }

            TouchSimulation.markRelease(slotState.sampling, slotState.runtime, pickSyncTickUs(slotState, currentUs));
            slotState.pendingRelease = true;
            slotState.finalizePendingCommit = false;
        }

        if (!changed) {
            return NO_REPORTS;
        }

        if (immediateFinalizeSlots.isEmpty()) {
            return Collections.singletonList(buildReport());
        }

        return buildImmediateFinalizeReports(immediateFinalizeSlots);
    }

    private List<byte[]> flushPendingReleasesInternal(long currentUs) {
        boolean changed = false;
        for (int i = 0; i < CONTACTS; ++i) {
            PointerSlot slotState = slots[i];
            if (!slotState.active || !slotState.pendingRelease || !TouchSimulation.releaseReady(slotState.sampling, currentUs)) {
                continue;
            }

            contacts[i].clear();
            slotState.pendingRelease = false;
            slotState.finalizePendingCommit = true;
            TouchSimulation.clearSlot(slotState.sampling);
            changed = true;
        }

        if (!changed) {
            return NO_REPORTS;
        }

        List<byte[]> reports = Collections.singletonList(buildReport());
        releaseFinalizedSlots();
        return reports;
    }

    private void releaseFinalizedSlots() {
        for (int i = 0; i < CONTACTS; ++i) {
            PointerSlot slotState = slots[i];
            if (slotState.active && slotState.finalizePendingCommit && !slotState.pendingRelease && !contacts[i].present) {
                clearSlot(i);
            }
        }
    }

    private List<byte[]> buildImmediateFinalizeReports(int slot) {
        List<Integer> singleSlot = new ArrayList<>(1);
        singleSlot.add(slot);
        return buildImmediateFinalizeReports(singleSlot);
    }

    private List<byte[]> buildImmediateFinalizeReports(List<Integer> slotsToFinalize) {
        List<byte[]> reports = new ArrayList<>(2);
        reports.add(buildReport());

        for (int slot : slotsToFinalize) {
            PointerSlot slotState = slots[slot];
            TouchSimulation.clearSlot(slotState.sampling);
            contacts[slot].clear();
        }

        reports.add(buildReport());

        for (int slot : slotsToFinalize) {
            clearSlot(slot);
        }

        return reports;
    }

    private boolean updateContact(int slot, int x, int y, int pressure, int width, int height, int azimuth) {
        HidContact contact = contacts[slot];
        if (contact.present
                && contact.tipSwitch
                && contact.inRange
                && contact.contactId == slots[slot].contactId
                && contact.x == x
                && contact.y == y
                && contact.width == width
                && contact.height == height
                && contact.pressure == pressure
                && contact.azimuth == azimuth) {
            return false;
        }

        contact.present = true;
        contact.tipSwitch = true;
        contact.inRange = true;
        contact.confidence = true;
        contact.contactId = slots[slot].contactId;
        contact.x = x;
        contact.y = y;
        contact.width = width;
        contact.height = height;
        contact.pressure = pressure;
        contact.azimuth = azimuth;
        return true;
    }

    private int acquireSlotForDown(long pointerId, TouchSample touchSample, List<byte[]> prefixReports) {
        int slot = findSlot(pointerId, false);
        if (slot != -1) {
            slots[slot].applyConfig(touchSample);
            return slot;
        }

        int releasingSlot = findSlot(pointerId, true);
        if (releasingSlot != -1) {
            PointerSlot releasingState = slots[releasingSlot];
            boolean forceClearBoundary = releasingState.pendingRelease
                    && (releasingState.isTransportOnlyDirectSpatial()
                    || (touchSample != null && touchSample.isTransportOnlyDirectSpatial()));
            if (forceClearBoundary) {
                byte[] clearReport = finalizePendingReleaseSlotNow(releasingSlot);
                if (clearReport != null) {
                    prefixReports.add(clearReport);
                }
                return allocateFreshSlot(pointerId, touchSample, releasingSlot);
            }

            reactivateReleasingSlot(releasingSlot, touchSample);
            rememberSlotHint(releasingSlot, pointerId);
            return releasingSlot;
        }

        return allocateFreshSlot(pointerId, touchSample, -1);
    }

    private int allocateFreshSlot(long pointerId, TouchSample touchSample, int preferredSlot) {
        if (preferredSlot >= 0 && preferredSlot < CONTACTS && !slots[preferredSlot].active) {
            activateFreshSlot(preferredSlot, pointerId, touchSample);
            return preferredSlot;
        }

        for (int i = 0; i < CONTACTS; ++i) {
            PointerSlot slotState = slots[i];
            if (slotState.active) {
                continue;
            }

            activateFreshSlot(i, pointerId, touchSample);
            return i;
        }

        return -1;
    }

    private void activateFreshSlot(int slot, long pointerId, TouchSample touchSample) {
        PointerSlot slotState = slots[slot];
        slotState.active = true;
        slotState.pendingRelease = false;
        slotState.finalizePendingCommit = false;
        slotState.pointerId = pointerId;
        slotState.contactId = nextContactId++;
        if (slotState.contactId == 0) {
            slotState.contactId = nextContactId++;
        }
        slotState.resetConfig(touchSample);
        trackPointerBecameActive(slot);
        rememberSlotHint(slot, pointerId);
    }

    private void reactivateReleasingSlot(int slot, TouchSample touchSample) {
        PointerSlot slotState = slots[slot];
        boolean wasInactiveForCounters = slotState.pendingRelease || slotState.finalizePendingCommit;
        slotState.pendingRelease = false;
        slotState.finalizePendingCommit = false;
        slotState.contactId = nextContactId++;
        if (slotState.contactId == 0) {
            slotState.contactId = nextContactId++;
        }
        slotState.resetConfig(touchSample);
        if (wasInactiveForCounters) {
            trackPointerBecameActive(slot);
        }
    }

    private byte[] finalizePendingReleaseSlotNow(int slot) {
        if (slot < 0 || slot >= CONTACTS) {
            return null;
        }

        PointerSlot slotState = slots[slot];
        if (!slotState.active || !slotState.pendingRelease) {
            return null;
        }

        contacts[slot].clear();
        slotState.pendingRelease = false;
        slotState.finalizePendingCommit = true;
        TouchSimulation.clearSlot(slotState.sampling);
        byte[] clearReport = buildReport();
        clearSlot(slot);
        return clearReport;
    }

    private int findSlot(long pointerId, boolean includeReleasing) {
        if (lastPointerId == pointerId && isMatchingSlot(lastPointerSlot, pointerId, includeReleasing)) {
            return lastPointerSlot;
        }

        for (int i = 0; i < CONTACTS; ++i) {
            if (isMatchingSlot(i, pointerId, includeReleasing)) {
                rememberSlotHint(i, pointerId);
                return i;
            }
        }

        return -1;
    }

    private boolean isMatchingSlot(int slot, long pointerId, boolean includeReleasing) {
        if (slot < 0 || slot >= CONTACTS) {
            return false;
        }

        PointerSlot slotState = slots[slot];
        return slotState.active
                && slotState.pointerId == pointerId
                && (includeReleasing || (!slotState.pendingRelease && !slotState.finalizePendingCommit));
    }

    private void rememberSlotHint(int slot, long pointerId) {
        lastPointerSlot = slot;
        lastPointerId = pointerId;
    }

    private void invalidateSlotHint(int slot) {
        if (lastPointerSlot == slot) {
            lastPointerSlot = -1;
            lastPointerId = 0;
        }
    }

    private void trackPointerBecameActive(int slot) {
        ++activePointerCount;
        soleActiveSlot = activePointerCount == 1 ? slot : -1;
    }

    private void trackPointerLeftActive(int slot) {
        if (activePointerCount > 0) {
            --activePointerCount;
        }

        if (activePointerCount == 0) {
            soleActiveSlot = -1;
        } else if (activePointerCount == 1) {
            recomputeSoleActiveSlot();
        } else {
            soleActiveSlot = -1;
        }

        invalidateSlotHint(slot);
    }

    private void recomputeSoleActiveSlot() {
        if (activePointerCount != 1) {
            soleActiveSlot = -1;
            return;
        }

        for (int i = 0; i < CONTACTS; ++i) {
            PointerSlot slotState = slots[i];
            if (slotState.active && !slotState.pendingRelease && !slotState.finalizePendingCommit) {
                soleActiveSlot = i;
                return;
            }
        }

        soleActiveSlot = -1;
    }

    private void clearSlot(int slot) {
        if (slot < 0 || slot >= CONTACTS) {
            return;
        }

        slots[slot].clear();
        contacts[slot].clear();
        invalidateSlotHint(slot);
        if (activePointerCount == 0 && nextPendingReleaseDelayUs(TouchSimulation.nowUs()) < 0) {
            syncTickUs = 0L;
        }
    }

    private int resolveTouchMajor(TouchSimulation.Config config, TouchSample sample) {
        int fallback = config.touchMajorDefault != 0 ? config.touchMajorDefault : DEFAULT_TOUCH_MAJOR;
        return TouchSimulation.pickSize(sample.getTouchMajor(), fallback, SIZE_MAX);
    }

    private int resolveTouchMinor(TouchSimulation.Config config, TouchSample sample) {
        int fallback = config.touchMinorDefault != 0 ? config.touchMinorDefault : DEFAULT_TOUCH_MINOR;
        return TouchSimulation.pickSize(sample.getTouchMinor(), fallback, SIZE_MAX);
    }

    private int resolveAzimuth(PointerSlot slotState, TouchSample sample, int x, int y) {
        if (sample != null && sample.isRawContact()) {
            int requested = sample.getAzimuth() != 0 ? sample.getAzimuth() : DEFAULT_AZIMUTH;
            return TouchSimulation.clampInt(requested, 0, 18000);
        }
        return TouchSimulation.pickOrientation(slotState.config, slotState.sampling, x, y,
                sample.getAzimuth(), DEFAULT_AZIMUTH);
    }

    private long pickSyncTickUs(PointerSlot slotState, long currentUs) {
        if (slotState.runtime.syncWindowUs == 0L) {
            return currentUs;
        }

        if (syncTickUs == 0L || currentUs - syncTickUs > slotState.runtime.syncWindowUs) {
            syncTickUs = currentUs;
        }
        return syncTickUs;
    }

    private byte[] buildReport() {
        byte[] report = new byte[REPORT_SIZE];
        report[0] = 0x01;

        int contactCount = 0;
        for (int i = 0; i < CONTACTS; ++i) {
            HidContact contact = contacts[i];
            if (!contact.present) {
                continue;
            }

            writeFinger(report, contactCount, contact);
            ++contactCount;
        }

        report[REPORT_CONTACT_COUNT_OFFSET] = (byte) contactCount;
        write16le(report, REPORT_SCAN_TIME_OFFSET, scanTime);
        scanTime = (scanTime + 1) & 0xFFFF;
        return report;
    }

    private static void writeFinger(byte[] report, int index, HidContact contact) {
        int offset = 1 + index * REPORT_FINGER_BLOCK_SIZE;
        report[offset] = buildFlags(contact);
        write16le(report, offset + 1, contact.contactId);
        write16le(report, offset + 3, contact.x);
        write16le(report, offset + 5, contact.y);
        write16le(report, offset + 7, contact.width);
        write16le(report, offset + 9, contact.height);
        report[offset + 11] = (byte) contact.pressure;
        write16le(report, offset + 12, contact.azimuth);
    }

    private static byte buildFlags(HidContact contact) {
        int flags = 0;
        if (contact.tipSwitch) {
            flags |= 0x01;
        }
        if (contact.inRange) {
            flags |= 0x02;
        }
        if (contact.confidence) {
            flags |= 0x04;
        }
        return (byte) flags;
    }

    private static void write16le(byte[] buffer, int offset, int value) {
        buffer[offset] = (byte) (value & 0xFF);
        buffer[offset + 1] = (byte) ((value >> 8) & 0xFF);
    }

    private static int mapCoordinate(int value, int size, int max) {
        if (size <= 1) {
            return TouchSimulation.clampInt(value, 0, max);
        }
        long mapped = Math.round((double) value * max / (size - 1));
        return TouchSimulation.clampInt((int) mapped, 0, max);
    }

    private static MappedAxis mapCoordinateWithResidual(double value, int size, int max, double residual, boolean resetResidual) {
        if (size <= 1) {
            int mapped = TouchSimulation.clampInt((int) Math.round(value), 0, max);
            return new MappedAxis(mapped, 0.0);
        }

        double desired = value * max / (size - 1);
        if (!resetResidual) {
            desired += residual;
        }
        int mapped = TouchSimulation.clampInt((int) Math.round(desired), 0, max);
        double nextResidual = desired - mapped;
        if (mapped == 0 || mapped == max) {
            nextResidual = 0.0;
        }
        return new MappedAxis(mapped, nextResidual);
    }

    private static MappedPoint mapDirectSpatialPoint(PointerSlot slotState, Point point, TouchSample touchSample, Size displaySize,
            boolean resetResidual) {
        double preciseX = point.getX() + (touchSample != null ? touchSample.getPositionFracX() / 256.0 : 0.0);
        double preciseY = point.getY() + (touchSample != null ? touchSample.getPositionFracY() / 256.0 : 0.0);
        return mapDirectSpatialPoint(slotState, preciseX, preciseY, displaySize, resetResidual);
    }

    private static MappedPoint mapDirectSpatialPoint(PointerSlot slotState, PrecisePoint point, Size displaySize, boolean resetResidual) {
        return mapDirectSpatialPoint(slotState, point.getX(), point.getY(), displaySize, resetResidual);
    }

    private static MappedPoint mapDirectSpatialPoint(PointerSlot slotState, double preciseX, double preciseY, Size displaySize,
            boolean resetResidual) {
        MappedAxis axisX = mapCoordinateWithResidual(preciseX, displaySize.getWidth(), X_MAX,
                slotState != null ? slotState.directResidualX : 0.0, resetResidual);
        MappedAxis axisY = mapCoordinateWithResidual(preciseY, displaySize.getHeight(), Y_MAX,
                slotState != null ? slotState.directResidualY : 0.0, resetResidual);
        if (slotState != null) {
            slotState.directResidualX = axisX.residual;
            slotState.directResidualY = axisY.residual;
        }
        return new MappedPoint(axisX.value, axisY.value);
    }

    private static byte[] buildReportDesc() {
        ByteArrayOutputStream out = new ByteArrayOutputStream();

        append(out, 0x05, 0x0D, 0x09, 0x04, 0xA1, 0x01, 0x85, 0x01);
        for (int i = 0; i < CONTACTS; ++i) {
            appendFingerBlock(out);
        }
        append(out, 0x05, 0x0D, 0x09, 0x54, 0x15, 0x00, 0x25, CONTACTS, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02);
        append(out, 0x09, 0x56, 0x16, 0x00, 0x00, 0x26, 0xFF, 0xFF, 0x75, 0x10, 0x95, 0x01, 0x81, 0x02);
        append(out, 0xC0);

        return out.toByteArray();
    }

    private static void appendFingerBlock(ByteArrayOutputStream out) {
        append(out,
                0x09, 0x22, 0xA1, 0x02,
                0x09, 0x42, 0x09, 0x32, 0x09, 0x47,
                0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x03, 0x81, 0x02,
                0x75, 0x05, 0x95, 0x01, 0x81, 0x03,
                0x09, 0x51, 0x16, 0x00, 0x00, 0x26, 0xFF, 0xFF, 0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
                0x05, 0x01, 0x09, 0x30, 0x16, 0x00, 0x00, 0x26, 0x9F, 0x50, 0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
                0x09, 0x31, 0x16, 0x00, 0x00, 0x26, 0xEF, 0x78, 0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
                0x05, 0x0D, 0x09, 0x48, 0x16, 0x00, 0x00, 0x26, lowByte(SIZE_MAX), highByte(SIZE_MAX), 0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
                0x09, 0x49, 0x16, 0x00, 0x00, 0x26, lowByte(SIZE_MAX), highByte(SIZE_MAX), 0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
                0x09, 0x30, 0x15, 0x00, 0x25, 0x64, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
                0x09, 0x3F, 0x16, 0x00, 0x00, 0x26, 0x50, 0x46, 0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
                0xC0);
    }

    private static int lowByte(int value) {
        return value & 0xFF;
    }

    private static int highByte(int value) {
        return (value >> 8) & 0xFF;
    }

    private static void append(ByteArrayOutputStream out, int... bytes) {
        for (int value : bytes) {
            out.write((byte) value);
        }
    }
}
