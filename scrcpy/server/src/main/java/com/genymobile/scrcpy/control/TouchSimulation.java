package com.genymobile.scrcpy.control;

final class TouchSimulation {

    enum OrientationMode {
        FIXED(0),
        FOLLOW_MOTION(1),
        HALF_RANGE(2);

        private final int id;

        OrientationMode(int id) {
            this.id = id;
        }

        static OrientationMode fromId(int id, OrientationMode fallback) {
            for (OrientationMode mode : values()) {
                if (mode.id == id) {
                    return mode;
                }
            }
            return fallback;
        }
    }

    enum MotionProfile {
        STABLE(0),
        NATURAL(1),
        RESPONSIVE(2),
        CUSTOM(3);

        private final int id;

        MotionProfile(int id) {
            this.id = id;
        }

        static MotionProfile fromId(int id, MotionProfile fallback) {
            for (MotionProfile profile : values()) {
                if (profile.id == id) {
                    return profile;
                }
            }
            return fallback;
        }
    }

    static final class Config {
        int sampleHz;
        int syncWindowMs;
        int releaseHoldMs;
        float positionSmoothing;
        float minMoveDistance;
        float velocityGain;
        float pressureScale;
        int touchMajorDefault;
        int touchMinorDefault;
        OrientationMode orientationMode;
        MotionProfile motionProfile;

        static Config defaults(MotionProfile profile) {
            Config config = new Config();
            switch (profile) {
                case STABLE:
                    config.sampleHz = 60;
                    config.syncWindowMs = 8;
                    config.releaseHoldMs = 4;
                    config.positionSmoothing = 0.45f;
                    config.minMoveDistance = 1.5f;
                    config.velocityGain = 0.90f;
                    config.pressureScale = 0.92f;
                    config.touchMajorDefault = 1120;
                    config.touchMinorDefault = 1520;
                    config.orientationMode = OrientationMode.FIXED;
                    config.motionProfile = MotionProfile.STABLE;
                    break;
                case RESPONSIVE:
                    config.sampleHz = 120;
                    config.syncWindowMs = 4;
                    config.releaseHoldMs = 4;
                    config.positionSmoothing = 0.20f;
                    config.minMoveDistance = 0.5f;
                    config.velocityGain = 1.20f;
                    config.pressureScale = 1.10f;
                    config.touchMajorDefault = 860;
                    config.touchMinorDefault = 1180;
                    config.orientationMode = OrientationMode.FOLLOW_MOTION;
                    config.motionProfile = MotionProfile.RESPONSIVE;
                    break;
                case CUSTOM:
                case NATURAL:
                default:
                    config.sampleHz = 90;
                    config.syncWindowMs = 6;
                    config.releaseHoldMs = 4;
                    config.positionSmoothing = 0.30f;
                    config.minMoveDistance = 1.0f;
                    config.velocityGain = 1.0f;
                    config.pressureScale = 1.0f;
                    config.touchMajorDefault = 1000;
                    config.touchMinorDefault = 1400;
                    config.orientationMode = OrientationMode.HALF_RANGE;
                    config.motionProfile = MotionProfile.NATURAL;
                    break;
            }
            return config;
        }

        static Config fromSample(TouchSample sample) {
            MotionProfile profile = MotionProfile.fromId(sample.getMotionProfile(), MotionProfile.NATURAL);
            Config config = defaults(profile);
            applyOverrides(config, sample);
            return config;
        }

        static void applyOverrides(Config config, TouchSample sample) {
            if (sample.getMotionProfile() >= 0) {
                MotionProfile profile = MotionProfile.fromId(sample.getMotionProfile(), config.motionProfile);
                if (profile != config.motionProfile && profile != MotionProfile.CUSTOM) {
                    Config defaults = defaults(profile);
                    config.sampleHz = defaults.sampleHz;
                    config.syncWindowMs = defaults.syncWindowMs;
                    config.releaseHoldMs = defaults.releaseHoldMs;
                    config.positionSmoothing = defaults.positionSmoothing;
                    config.minMoveDistance = defaults.minMoveDistance;
                    config.velocityGain = defaults.velocityGain;
                    config.pressureScale = defaults.pressureScale;
                    config.touchMajorDefault = defaults.touchMajorDefault;
                    config.touchMinorDefault = defaults.touchMinorDefault;
                    config.orientationMode = defaults.orientationMode;
                    config.motionProfile = profile;
                }
            }
            if (sample.getSampleHz() > 0) {
                config.sampleHz = sample.getSampleHz();
                config.motionProfile = MotionProfile.CUSTOM;
            }
            if (sample.getSyncWindowMs() > 0) {
                config.syncWindowMs = sample.getSyncWindowMs();
                config.motionProfile = MotionProfile.CUSTOM;
            }
            if (sample.getReleaseHoldMs() > 0) {
                config.releaseHoldMs = sample.getReleaseHoldMs();
                config.motionProfile = MotionProfile.CUSTOM;
            }
            if (sample.getPositionSmoothing() > 0f) {
                config.positionSmoothing = clamp(sample.getPositionSmoothing(), 0f, 0.95f);
                config.motionProfile = MotionProfile.CUSTOM;
            }
            if (sample.getMinMoveDistance() > 0f) {
                config.minMoveDistance = sample.getMinMoveDistance();
                config.motionProfile = MotionProfile.CUSTOM;
            }
            if (sample.getVelocityGain() > 0f) {
                config.velocityGain = sample.getVelocityGain();
                config.motionProfile = MotionProfile.CUSTOM;
            }
            if (sample.getPressureScale() > 0f) {
                config.pressureScale = clamp(sample.getPressureScale(), 0.1f, 3.0f);
                config.motionProfile = MotionProfile.CUSTOM;
            }
            if (sample.getOrientationMode() >= 0) {
                config.orientationMode = OrientationMode.fromId(sample.getOrientationMode(), config.orientationMode);
                config.motionProfile = MotionProfile.CUSTOM;
            }
        }
    }

    static final class Runtime {
        long targetIntervalUs;
        long syncWindowUs;
        long releaseHoldUs;

        Runtime(Config config) {
            int hz = config.sampleHz > 0 ? config.sampleHz : 90;
            targetIntervalUs = 1_000_000L / hz;
            syncWindowUs = (long) config.syncWindowMs * 1000L;
            releaseHoldUs = (long) config.releaseHoldMs * 1000L;
        }
    }

    static final class SlotState {
        boolean hasPosition;
        int lastX;
        int lastY;
        int lastWidth;
        int lastHeight;
        int lastAzimuth;
        float lastPressure;
        long lastEventTickUs;
        long lastEmitTickUs;
        long releaseDeadlineUs;

        void clear() {
            hasPosition = false;
            lastX = 0;
            lastY = 0;
            lastWidth = 0;
            lastHeight = 0;
            lastAzimuth = 0;
            lastPressure = 0f;
            lastEventTickUs = 0L;
            lastEmitTickUs = 0L;
            releaseDeadlineUs = 0L;
        }
    }

    private TouchSimulation() {
    }

    static long nowUs() {
        return System.nanoTime() / 1000L;
    }

    static long effectiveIntervalUs(Config config, Runtime runtime, SlotState state, int x, int y, long currentUs) {
        long baseIntervalUs = runtime.targetIntervalUs;
        if (baseIntervalUs == 0 || !state.hasPosition || state.lastEmitTickUs == 0) {
            return baseIntervalUs;
        }

        if (config.velocityGain <= 0f) {
            return baseIntervalUs;
        }

        long elapsedUs = currentUs - state.lastEmitTickUs;
        if (elapsedUs <= 0) {
            return baseIntervalUs;
        }

        double elapsedMs = elapsedUs / 1000.0;
        if (elapsedMs <= 0.0) {
            return baseIntervalUs;
        }

        double speedPxPerMs = distance(state.lastX, state.lastY, x, y) / elapsedMs;
        double normalized = clamp(speedPxPerMs / 8.0, 0.0, 2.0);
        double factor = 1.0 + config.velocityGain * normalized;
        long scaled = (long) Math.floor(baseIntervalUs / Math.max(1.0, factor));
        return Math.max(1L, scaled);
    }

    static boolean shouldEmitMove(Config config, Runtime runtime, SlotState state, int x, int y, long currentUs) {
        if (!state.hasPosition) {
            return true;
        }

        if (runtime.targetIntervalUs > 0 && state.lastEmitTickUs > 0) {
            long elapsedUs = currentUs - state.lastEmitTickUs;
            long intervalUs = effectiveIntervalUs(config, runtime, state, x, y, currentUs);
            if (elapsedUs >= intervalUs) {
                return true;
            }
        }

        if (config.minMoveDistance <= 0f) {
            return false;
        }

        return distance(state.lastX, state.lastY, x, y) >= config.minMoveDistance;
    }

    static boolean releaseReady(SlotState state, long currentUs) {
        return state.releaseDeadlineUs == 0L || currentUs >= state.releaseDeadlineUs;
    }

    static int[] applyPositionSmoothing(Config config, SlotState state, int x, int y) {
        if (!state.hasPosition) {
            return new int[]{x, y};
        }

        float smoothing = clamp(config.positionSmoothing, 0f, 0.95f);
        if (smoothing <= 0f) {
            return new int[]{x, y};
        }

        double follow = 1.0 - smoothing;
        int nextX = (int) Math.round(state.lastX + (x - state.lastX) * follow);
        int nextY = (int) Math.round(state.lastY + (y - state.lastY) * follow);
        return new int[]{Math.max(0, nextX), Math.max(0, nextY)};
    }

    static int pickOrientation(Config config, SlotState state, int x, int y, int requestedOrientation, int fallbackOrientation) {
        int fallback = clampInt(requestedOrientation != 0 ? requestedOrientation : fallbackOrientation, 0, 18000);
        switch (config.orientationMode) {
            case FIXED:
                return clampInt(fallbackOrientation, 0, 18000);
            case FOLLOW_MOTION:
                if (state.hasPosition) {
                    return mapMotionOrientation(state.lastX, state.lastY, x, y, fallback);
                }
                return fallback;
            case HALF_RANGE:
            default:
                return fallback;
        }
    }

    static int pickSize(int requested, int fallback, int max) {
        return clampInt(requested != 0 ? requested : fallback, 1, max);
    }

    static int normalizePressure(float pressure, float pressureScale) {
        float scaled = pressure * pressureScale;
        if (scaled <= 0.0f) {
            return 1;
        }
        if (scaled >= 1.0f) {
            return 100;
        }
        return Math.max(1, Math.round(scaled * 100.0f));
    }

    static void markEmit(SlotState state, int x, int y, int width, int height, int azimuth, float pressure, long currentUs) {
        state.hasPosition = true;
        state.lastX = x;
        state.lastY = y;
        state.lastWidth = width;
        state.lastHeight = height;
        state.lastAzimuth = azimuth;
        state.lastPressure = pressure;
        state.lastEventTickUs = currentUs;
        state.lastEmitTickUs = currentUs;
        state.releaseDeadlineUs = 0L;
    }

    static void markRelease(SlotState state, Runtime runtime, long currentUs) {
        state.lastEventTickUs = currentUs;
        state.releaseDeadlineUs = currentUs + runtime.releaseHoldUs;
    }

    static void clearSlot(SlotState state) {
        state.clear();
    }

    private static int mapMotionOrientation(int fromX, int fromY, int toX, int toY, int fallback) {
        int dx = toX - fromX;
        int dy = toY - fromY;
        int norm = Math.abs(dx) + Math.abs(dy);
        if (norm == 0) {
            return fallback;
        }

        int azimuth = 9000 + (int) ((long) dy * 9000L / norm);
        return clampInt(azimuth, 0, 18000);
    }

    private static double distance(int fromX, int fromY, int toX, int toY) {
        double dx = (double) toX - fromX;
        double dy = (double) toY - fromY;
        return Math.sqrt(dx * dx + dy * dy);
    }

    private static float clamp(float value, float min, float max) {
        if (value < min) {
            return min;
        }
        if (value > max) {
            return max;
        }
        return value;
    }

    private static double clamp(double value, double min, double max) {
        if (value < min) {
            return min;
        }
        if (value > max) {
            return max;
        }
        return value;
    }

    static int clampInt(int value, int min, int max) {
        if (value < min) {
            return min;
        }
        if (value > max) {
            return max;
        }
        return value;
    }
}
