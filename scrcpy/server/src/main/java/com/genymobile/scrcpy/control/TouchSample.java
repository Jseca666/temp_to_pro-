package com.genymobile.scrcpy.control;

final class TouchSample {

    private final float pressure;
    private final int touchMajor;
    private final int touchMinor;
    private final int azimuth;
    private final int positionFracX;
    private final int positionFracY;
    private final int sampleHz;
    private final int syncWindowMs;
    private final int releaseHoldMs;
    private final float positionSmoothing;
    private final float minMoveDistance;
    private final float velocityGain;
    private final float pressureScale;
    private final int orientationMode;
    private final int motionProfile;
    private final int gestureKind;
    private final int richTouchFlags;

    static final int GESTURE_KIND_UNSPECIFIED = 0;
    static final int GESTURE_KIND_STEER_WHEEL = 1;
    static final int GESTURE_KIND_FREE_LOOK = 2;
    static final int GESTURE_KIND_ANCHORED_LOOK = 3;
    static final int GESTURE_KIND_SINGLE_POINT_TAP = 4;
    static final int GESTURE_KIND_MULTI_POINT_TAP = 5;

    static final int FLAG_DIRECT_SPATIAL = 1 << 0;
    static final int FLAG_RAW_CONTACT = 1 << 1;
    static final int FLAG_TRANSPORT_ONLY = 1 << 2;

    TouchSample(float pressure) {
        this(pressure, 0, 0, 0, 0, 0, 0, 0f, 0f, 0f, 0f, -1, -1, GESTURE_KIND_UNSPECIFIED, 0, 0, 0);
    }

    TouchSample(float pressure, int touchMajor, int touchMinor, int azimuth) {
        this(pressure, touchMajor, touchMinor, azimuth, 0, 0, 0, 0f, 0f, 0f, 0f, -1, -1, GESTURE_KIND_UNSPECIFIED, 0, 0, 0);
    }

    TouchSample(float pressure, int touchMajor, int touchMinor, int azimuth,
            int sampleHz, int syncWindowMs, int releaseHoldMs,
            float positionSmoothing, float minMoveDistance, float velocityGain, float pressureScale,
            int orientationMode, int motionProfile) {
        this(pressure, touchMajor, touchMinor, azimuth,
                sampleHz, syncWindowMs, releaseHoldMs,
                positionSmoothing, minMoveDistance, velocityGain, pressureScale,
                orientationMode, motionProfile, GESTURE_KIND_UNSPECIFIED, 0, 0, 0);
    }

    TouchSample(float pressure, int touchMajor, int touchMinor, int azimuth,
            int sampleHz, int syncWindowMs, int releaseHoldMs,
            float positionSmoothing, float minMoveDistance, float velocityGain, float pressureScale,
            int orientationMode, int motionProfile, int gestureKind, int richTouchFlags) {
        this(pressure, touchMajor, touchMinor, azimuth,
                sampleHz, syncWindowMs, releaseHoldMs,
                positionSmoothing, minMoveDistance, velocityGain, pressureScale,
                orientationMode, motionProfile, gestureKind, richTouchFlags, 0, 0);
    }

    TouchSample(float pressure, int touchMajor, int touchMinor, int azimuth,
            int sampleHz, int syncWindowMs, int releaseHoldMs,
            float positionSmoothing, float minMoveDistance, float velocityGain, float pressureScale,
            int orientationMode, int motionProfile, int gestureKind, int richTouchFlags,
            int positionFracX, int positionFracY) {
        this.pressure = pressure;
        this.touchMajor = touchMajor;
        this.touchMinor = touchMinor;
        this.azimuth = azimuth;
        this.positionFracX = positionFracX;
        this.positionFracY = positionFracY;
        this.sampleHz = sampleHz;
        this.syncWindowMs = syncWindowMs;
        this.releaseHoldMs = releaseHoldMs;
        this.positionSmoothing = positionSmoothing;
        this.minMoveDistance = minMoveDistance;
        this.velocityGain = velocityGain;
        this.pressureScale = pressureScale;
        this.orientationMode = orientationMode;
        this.motionProfile = motionProfile;
        this.gestureKind = gestureKind;
        this.richTouchFlags = richTouchFlags;
    }

    float getPressure() {
        return pressure;
    }

    int getTouchMajor() {
        return touchMajor;
    }

    int getTouchMinor() {
        return touchMinor;
    }

    int getAzimuth() {
        return azimuth;
    }

    int getPositionFracX() {
        return positionFracX;
    }

    int getPositionFracY() {
        return positionFracY;
    }

    int getSampleHz() {
        return sampleHz;
    }

    int getSyncWindowMs() {
        return syncWindowMs;
    }

    int getReleaseHoldMs() {
        return releaseHoldMs;
    }

    float getPositionSmoothing() {
        return positionSmoothing;
    }

    float getMinMoveDistance() {
        return minMoveDistance;
    }

    float getVelocityGain() {
        return velocityGain;
    }

    float getPressureScale() {
        return pressureScale;
    }

    int getOrientationMode() {
        return orientationMode;
    }

    int getMotionProfile() {
        return motionProfile;
    }

    int getGestureKind() {
        return gestureKind;
    }

    int getRichTouchFlags() {
        return richTouchFlags;
    }

    boolean hasExplicitGestureKind() {
        return gestureKind != GESTURE_KIND_UNSPECIFIED;
    }

    boolean isDirectSpatial() {
        return (richTouchFlags & FLAG_DIRECT_SPATIAL) != 0;
    }

    boolean isRawContact() {
        return (richTouchFlags & FLAG_RAW_CONTACT) != 0;
    }

    boolean isTransportOnly() {
        return (richTouchFlags & FLAG_TRANSPORT_ONLY) != 0;
    }

    boolean isTransportOnlyDirectSpatial() {
        return hasExplicitGestureKind() && isDirectSpatial() && isTransportOnly();
    }

    boolean isTransportOnlyTap() {
        if (!isTransportOnlyDirectSpatial()) {
            return false;
        }

        return gestureKind == GESTURE_KIND_SINGLE_POINT_TAP
                || gestureKind == GESTURE_KIND_MULTI_POINT_TAP;
    }

    boolean hasRuntimeConfig() {
        return sampleHz > 0
                || syncWindowMs > 0
                || releaseHoldMs > 0
                || positionSmoothing > 0f
                || minMoveDistance > 0f
                || velocityGain > 0f
                || pressureScale > 0f
                || orientationMode >= 0
                || motionProfile >= 0
                || hasExplicitGestureKind()
                || richTouchFlags != 0;
    }
}
