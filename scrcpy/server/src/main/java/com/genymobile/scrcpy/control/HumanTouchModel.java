package com.genymobile.scrcpy.control;

final class HumanTouchModel {

    enum GestureKind {
        TAP,
        DOUBLE_TAP,
        MULTI_TAP,
        DRAG,
        LOOK_DRAG,
        STEER_WHEEL,
        OMNI_WHEEL,
    }

    enum Phase {
        IDLE,
        DOWN_IMPACT,
        SETTLE,
        HOLD,
        MICRO_SLIP,
        RELEASE,
        FINALIZE_PENDING,
    }

    static final class Profile {
        final GestureKind kind;
        final int downMs;
        final int settleMs;
        final int holdCadenceHz;
        final int releaseMs;
        final float impactPressureBoost;
        final float holdPressureRatio;
        final float pressureTremorAmp;
        final float pressureTremorHz;
        final float majorImpactScale;
        final float minorImpactScale;
        final float majorBreathAmp;
        final float minorBreathAmp;
        final float sizeBreathHz;
        final float microSlipPxX;
        final float microSlipPxY;
        final float microSlipHz;
        final int microSlipDecayMs;
        final int orientationJitter;
        final int orientationLagMs;
        final float releaseRecoilPx;
        final float cadenceBoostOnImpact;

        private Profile(GestureKind kind, int downMs, int settleMs, int holdCadenceHz, int releaseMs,
                float impactPressureBoost, float holdPressureRatio,
                float pressureTremorAmp, float pressureTremorHz,
                float majorImpactScale, float minorImpactScale,
                float majorBreathAmp, float minorBreathAmp, float sizeBreathHz,
                float microSlipPxX, float microSlipPxY, float microSlipHz, int microSlipDecayMs,
                int orientationJitter, int orientationLagMs, float releaseRecoilPx, float cadenceBoostOnImpact) {
            this.kind = kind;
            this.downMs = downMs;
            this.settleMs = settleMs;
            this.holdCadenceHz = holdCadenceHz;
            this.releaseMs = releaseMs;
            this.impactPressureBoost = impactPressureBoost;
            this.holdPressureRatio = holdPressureRatio;
            this.pressureTremorAmp = pressureTremorAmp;
            this.pressureTremorHz = pressureTremorHz;
            this.majorImpactScale = majorImpactScale;
            this.minorImpactScale = minorImpactScale;
            this.majorBreathAmp = majorBreathAmp;
            this.minorBreathAmp = minorBreathAmp;
            this.sizeBreathHz = sizeBreathHz;
            this.microSlipPxX = microSlipPxX;
            this.microSlipPxY = microSlipPxY;
            this.microSlipHz = microSlipHz;
            this.microSlipDecayMs = microSlipDecayMs;
            this.orientationJitter = orientationJitter;
            this.orientationLagMs = orientationLagMs;
            this.releaseRecoilPx = releaseRecoilPx;
            this.cadenceBoostOnImpact = cadenceBoostOnImpact;
        }

        static Profile defaultsFor(TouchSimulation.MotionProfile motionProfile, GestureKind kind) {
            TouchSimulation.MotionProfile resolvedProfile = motionProfile != null
                    ? motionProfile
                    : TouchSimulation.MotionProfile.NATURAL;

            boolean tapLike = kind == GestureKind.TAP || kind == GestureKind.DOUBLE_TAP || kind == GestureKind.MULTI_TAP;
            boolean dragLike = kind == GestureKind.DRAG;
            boolean lookLike = kind == GestureKind.LOOK_DRAG;
            boolean steerLike = kind == GestureKind.STEER_WHEEL;
            boolean omniLike = kind == GestureKind.OMNI_WHEEL;
            boolean highSlip = dragLike || lookLike || steerLike || omniLike;

            int holdCadenceHz;
            float impactPressureBoost;
            float holdPressureRatio;
            switch (resolvedProfile) {
                case STABLE:
                    holdCadenceHz = tapLike ? 72 : 60;
                    impactPressureBoost = tapLike ? 0.18f : 0.08f;
                    holdPressureRatio = tapLike ? 0.72f : 0.84f;
                    break;
                case RESPONSIVE:
                    holdCadenceHz = tapLike ? 144 : 120;
                    impactPressureBoost = tapLike ? 0.30f : 0.16f;
                    holdPressureRatio = tapLike ? 0.76f : 0.88f;
                    break;
                case CUSTOM:
                case NATURAL:
                default:
                    holdCadenceHz = tapLike ? 96 : 90;
                    impactPressureBoost = tapLike ? 0.24f : 0.12f;
                    holdPressureRatio = tapLike ? 0.74f : 0.86f;
                    break;
            }

            int downMs = tapLike ? 18 : 24;
            int settleMs = tapLike ? 22 : 28;
            int releaseMs = tapLike ? 26 : 20;
            float pressureTremorAmp = tapLike ? 0.018f : 0.012f;
            float pressureTremorHz = tapLike ? 28f : 18f;
            float majorBreathAmp = highSlip ? 0.08f : 0.05f;
            float minorBreathAmp = highSlip ? 0.07f : 0.04f;
            float sizeBreathHz = highSlip ? 7.0f : 4.0f;
            float microSlipPxX = highSlip ? 1.8f : 0.7f;
            float microSlipPxY = highSlip ? 2.1f : 0.9f;
            float microSlipHz = highSlip ? 5.5f : 2.8f;
            int microSlipDecayMs = highSlip ? 180 : 110;
            int orientationJitter = highSlip ? 160 : 90;
            int orientationLagMs = highSlip ? 18 : 10;
            float releaseRecoilPx = highSlip ? 0.8f : 0.4f;
            float cadenceBoostOnImpact = tapLike ? 1.35f : 1.12f;
            float majorImpactScale = 1.10f;
            float minorImpactScale = 1.06f;

            if (kind == GestureKind.DOUBLE_TAP) {
                holdCadenceHz += 12;
                downMs = 16;
                settleMs = 18;
                releaseMs = 22;
                pressureTremorAmp *= 0.82f;
                cadenceBoostOnImpact += 0.04f;
            } else if (kind == GestureKind.MULTI_TAP) {
                holdCadenceHz += 10;
                downMs = 14;
                settleMs = 16;
                releaseMs = 18;
                impactPressureBoost = clamp(impactPressureBoost - 0.03f, 0.04f, 0.36f);
                holdPressureRatio = clamp(holdPressureRatio - 0.05f, 0.28f, 0.98f);
                pressureTremorAmp *= 0.80f;
                orientationJitter = Math.round(orientationJitter * 0.82f);
                releaseRecoilPx *= 0.72f;
                majorImpactScale = 1.02f;
                minorImpactScale = 0.99f;
                cadenceBoostOnImpact += 0.05f;
            } else if (dragLike) {
                holdCadenceHz += resolvedProfile == TouchSimulation.MotionProfile.RESPONSIVE ? 10 : 4;
                pressureTremorAmp *= 0.78f;
                pressureTremorHz *= 0.90f;
                holdPressureRatio = clamp(holdPressureRatio + 0.06f, 0.30f, 0.98f);
                majorBreathAmp += 0.01f;
                minorBreathAmp += 0.01f;
                sizeBreathHz *= 0.88f;
                microSlipPxX += 0.18f;
                microSlipPxY += 0.28f;
                microSlipHz *= 0.90f;
                microSlipDecayMs += 22;
                orientationJitter += 6;
                releaseRecoilPx += 0.10f;
                majorImpactScale = 1.16f;
                minorImpactScale = 1.05f;
            } else if (lookLike) {
                holdCadenceHz += resolvedProfile == TouchSimulation.MotionProfile.RESPONSIVE ? 42 : 28;
                downMs = 16;
                settleMs = 16;
                releaseMs = 12;
                impactPressureBoost = clamp(impactPressureBoost - 0.02f, 0.03f, 0.36f);
                holdPressureRatio = clamp(holdPressureRatio - 0.14f, 0.26f, 0.86f);
                pressureTremorAmp *= 0.58f;
                pressureTremorHz *= 1.10f;
                majorBreathAmp *= 0.46f;
                minorBreathAmp *= 0.58f;
                sizeBreathHz *= 1.22f;
                microSlipPxX *= 0.60f;
                microSlipPxY *= 0.66f;
                microSlipHz *= 1.18f;
                microSlipDecayMs = Math.max(64, microSlipDecayMs - 76);
                orientationJitter = Math.round(orientationJitter * 0.60f + 14f);
                orientationLagMs = Math.max(4, orientationLagMs - 7);
                releaseRecoilPx *= 0.14f;
                cadenceBoostOnImpact += 0.10f;
                majorImpactScale = 0.95f;
                minorImpactScale = 0.94f;
            } else if (steerLike) {
                downMs = 16;
                settleMs = 28;
                releaseMs = 18;
                holdCadenceHz += resolvedProfile == TouchSimulation.MotionProfile.STABLE ? 8 : 4;
                impactPressureBoost += 0.12f;
                holdPressureRatio = clamp(holdPressureRatio + 0.28f, 0.30f, 0.98f);
                pressureTremorAmp *= 0.14f;
                pressureTremorHz *= 0.72f;
                majorBreathAmp *= 0.24f;
                minorBreathAmp *= 0.22f;
                sizeBreathHz *= 0.62f;
                microSlipPxX *= 0.12f;
                microSlipPxY *= 0.11f;
                microSlipHz *= 0.46f;
                microSlipDecayMs += 116;
                orientationJitter = Math.round(orientationJitter * 0.12f + 4f);
                orientationLagMs += 14;
                releaseRecoilPx *= 0.16f;
                cadenceBoostOnImpact += 0.01f;
                majorImpactScale = 1.34f;
                minorImpactScale = 1.18f;
            } else if (omniLike) {
                downMs = 22;
                settleMs = 28;
                releaseMs = 22;
                holdCadenceHz += 12;
                impactPressureBoost += 0.06f;
                holdPressureRatio = clamp(holdPressureRatio + 0.12f, 0.32f, 0.98f);
                pressureTremorAmp *= 0.50f;
                pressureTremorHz *= 0.90f;
                majorBreathAmp *= 0.58f;
                minorBreathAmp *= 0.56f;
                sizeBreathHz *= 0.84f;
                microSlipPxX *= 0.38f;
                microSlipPxY *= 0.34f;
                microSlipHz *= 0.76f;
                microSlipDecayMs += 40;
                orientationJitter *= 0.34f;
                orientationLagMs += 4;
                releaseRecoilPx *= 0.48f;
                cadenceBoostOnImpact += 0.04f;
                majorImpactScale = 1.10f;
                minorImpactScale = 1.05f;
            }

            return new Profile(kind, downMs, settleMs, holdCadenceHz, releaseMs,
                    impactPressureBoost, holdPressureRatio,
                    pressureTremorAmp, pressureTremorHz,
                    majorImpactScale, minorImpactScale,
                    majorBreathAmp, minorBreathAmp, sizeBreathHz,
                    microSlipPxX, microSlipPxY, microSlipHz, microSlipDecayMs,
                    orientationJitter, orientationLagMs, releaseRecoilPx, cadenceBoostOnImpact);
        }

        static Profile fromSample(TouchSample sample, GestureKind kind) {
            TouchSimulation.MotionProfile motionProfile = sample != null
                    ? TouchSimulation.MotionProfile.fromId(sample.getMotionProfile(), TouchSimulation.MotionProfile.NATURAL)
                    : TouchSimulation.MotionProfile.NATURAL;
            Profile defaults = defaultsFor(motionProfile, kind);
            if (sample == null) {
                return defaults;
            }

            TouchSimulation.Config config = TouchSimulation.Config.fromSample(sample);
            int holdCadenceHz = config.sampleHz > 0 ? config.sampleHz : defaults.holdCadenceHz;
            int releaseMs = Math.max(defaults.releaseMs, config.releaseHoldMs);
            float holdPressureRatio = clamp(defaults.holdPressureRatio * Math.max(0.6f, config.pressureScale), 0.30f, 0.98f);

            return new Profile(defaults.kind, defaults.downMs, defaults.settleMs, holdCadenceHz, releaseMs,
                    defaults.impactPressureBoost, holdPressureRatio,
                    defaults.pressureTremorAmp, defaults.pressureTremorHz,
                    defaults.majorImpactScale, defaults.minorImpactScale,
                    defaults.majorBreathAmp, defaults.minorBreathAmp, defaults.sizeBreathHz,
                    defaults.microSlipPxX, defaults.microSlipPxY, defaults.microSlipHz, defaults.microSlipDecayMs,
                    defaults.orientationJitter, defaults.orientationLagMs, defaults.releaseRecoilPx, defaults.cadenceBoostOnImpact);
        }
    }

    static final class State {
        Phase phase = Phase.IDLE;
        long phaseStartUs;
        long nextTickUs;
        int anchorX;
        int anchorY;
        int targetX;
        int targetY;
        int lastSynthX;
        int lastSynthY;
        float basePressure;
        int baseMajor;
        int baseMinor;
        int baseAzimuth;
        float slipVx;
        float slipVy;
        float recoilVx;
        float recoilVy;
        long seedA;
        long seedB;
        boolean releaseRequested;
        boolean finalized;

        void reset() {
            phase = Phase.IDLE;
            phaseStartUs = 0L;
            nextTickUs = 0L;
            anchorX = 0;
            anchorY = 0;
            targetX = 0;
            targetY = 0;
            lastSynthX = 0;
            lastSynthY = 0;
            basePressure = 0f;
            baseMajor = 0;
            baseMinor = 0;
            baseAzimuth = 0;
            slipVx = 0f;
            slipVy = 0f;
            recoilVx = 0f;
            recoilVy = 0f;
            seedA = 0L;
            seedB = 0L;
            releaseRequested = false;
            finalized = false;
        }
    }

    static final class Frame {
        int x;
        int y;
        int major;
        int minor;
        int azimuth;
        float pressure;
        boolean tipSwitch;
        boolean inRange;
        boolean emitNow;
        boolean phaseAdvanced;
    }

    void onDown(State state, Profile profile, TouchSample sample, int x, int y, long nowUs) {
        if (state == null) {
            return;
        }

        state.phase = Phase.DOWN_IMPACT;
        state.phaseStartUs = nowUs;
        state.nextTickUs = nowUs;
        state.anchorX = x;
        state.anchorY = y;
        state.targetX = x;
        state.targetY = y;
        state.lastSynthX = x;
        state.lastSynthY = y;
        state.basePressure = sample != null && sample.getPressure() > 0f ? sample.getPressure() : 0.18f;
        state.baseMajor = sample != null && sample.getTouchMajor() > 0 ? sample.getTouchMajor() : 1000;
        state.baseMinor = sample != null && sample.getTouchMinor() > 0 ? sample.getTouchMinor() : 1400;
        state.baseAzimuth = sample != null && sample.getAzimuth() > 0 ? sample.getAzimuth() : 9000;
        state.slipVx = 0f;
        state.slipVy = 0f;
        state.recoilVx = 0f;
        state.recoilVy = 0f;
        state.seedA = mixSeed((((long) x) << 32) ^ y ^ nowUs);
        state.seedB = mixSeed(state.seedA ^ 0x9E3779B97F4A7C15L);
        state.releaseRequested = false;
        state.finalized = false;
        scheduleNextTick(state, profile, nowUs);
    }

    void onMoveIntent(State state, Profile profile, TouchSample sample, int x, int y, long nowUs) {
        if (state == null || profile == null || state.phase == Phase.IDLE || state.phase == Phase.FINALIZE_PENDING) {
            return;
        }

        float slipBlend = 0.55f;
        float pressureBlend = 0.68f;
        float majorBlend = 0.56f;
        float minorBlend = 0.54f;
        float azimuthBlend = 0.48f;
        if (profile.kind == GestureKind.LOOK_DRAG) {
            slipBlend = 0.70f;
            pressureBlend = 0.76f;
            majorBlend = 0.62f;
            minorBlend = 0.60f;
            azimuthBlend = 0.72f;
        } else if (profile.kind == GestureKind.OMNI_WHEEL) {
            slipBlend = 0.38f;
            pressureBlend = 0.42f;
            majorBlend = 0.32f;
            minorBlend = 0.30f;
            azimuthBlend = 0.28f;
        } else if (profile.kind == GestureKind.STEER_WHEEL) {
            slipBlend = 0.24f;
            pressureBlend = 0.20f;
            majorBlend = 0.14f;
            minorBlend = 0.12f;
            azimuthBlend = 0.14f;
        }

        float dx = x - state.lastSynthX;
        float dy = y - state.lastSynthY;
        float magnitude = (float) Math.sqrt(dx * dx + dy * dy);
        if (magnitude > 0.001f) {
            float nextVx = dx / magnitude;
            float nextVy = dy / magnitude;
            state.slipVx = lerp(state.slipVx, nextVx, slipBlend);
            state.slipVy = lerp(state.slipVy, nextVy, slipBlend);
        }

        state.targetX = x;
        state.targetY = y;
        float moveDistance = distance(state.lastSynthX, state.lastSynthY, x, y);
        if (shouldEnterMicroSlip(state, profile, moveDistance)) {
            state.phase = Phase.MICRO_SLIP;
            state.phaseStartUs = nowUs;
            state.releaseRequested = false;
        }
        if (sample != null && sample.getPressure() > 0f) {
            state.basePressure = blendPositive(state.basePressure, sample.getPressure(), pressureBlend);
        }
        if (sample != null && sample.getTouchMajor() > 0) {
            state.baseMajor = blendPositiveInt(state.baseMajor, sample.getTouchMajor(), majorBlend);
        }
        if (sample != null && sample.getTouchMinor() > 0) {
            state.baseMinor = blendPositiveInt(state.baseMinor, sample.getTouchMinor(), minorBlend);
        }
        if (sample != null && sample.getAzimuth() > 0) {
            state.baseAzimuth = blendPositiveInt(state.baseAzimuth, sample.getAzimuth(), azimuthBlend);
        }
        scheduleNextTick(state, profile, nowUs);
    }

    void onUp(State state, Profile profile, TouchSample sample, int x, int y, long nowUs) {
        if (state == null || state.phase == Phase.IDLE) {
            return;
        }

        state.targetX = x;
        state.targetY = y;
        state.releaseRequested = true;
        state.phase = Phase.RELEASE;
        state.phaseStartUs = nowUs;
        if (sample != null && sample.getPressure() > 0f) {
            float samplePressure = sample.getPressure();
            float anchoredPressure = state.basePressure > 0f ? state.basePressure : samplePressure;
            state.basePressure = samplePressure < anchoredPressure * 0.45f ? anchoredPressure : samplePressure;
        }
        scheduleNextTick(state, profile, nowUs);
    }

    Frame synthesize(State state, Profile profile, TouchSimulation.Config simConfig, long nowUs) {
        Frame frame = new Frame();
        if (state == null || profile == null) {
            return frame;
        }

        advancePhase(state, profile, nowUs);

        float phaseMs = (nowUs - state.phaseStartUs) / 1000f;
        float pressure = resolvePressure(state, profile, phaseMs);
        float major = state.baseMajor * resolveSizeScale(state, profile, phaseMs, true, pressure);
        float minor = state.baseMinor * resolveSizeScale(state, profile, phaseMs, false, pressure);
        int[] point = resolvePoint(state, profile, phaseMs);

        frame.x = point[0];
        frame.y = point[1];
        frame.major = Math.max(1, Math.round(major));
        frame.minor = Math.max(1, Math.round(minor));
        frame.azimuth = resolveAzimuth(state, profile, phaseMs, simConfig);
        frame.pressure = clamp(pressure, 0f, 1f);
        frame.tipSwitch = state.phase != Phase.RELEASE && state.phase != Phase.FINALIZE_PENDING && frame.pressure > 0f;
        frame.inRange = state.phase != Phase.IDLE;
        frame.emitNow = true;
        frame.phaseAdvanced = state.phase == Phase.SETTLE || state.phase == Phase.HOLD || state.phase == Phase.RELEASE || state.phase == Phase.FINALIZE_PENDING;

        state.lastSynthX = frame.x;
        state.lastSynthY = frame.y;
        if (state.phase == Phase.FINALIZE_PENDING) {
            state.finalized = true;
        }

        scheduleNextTick(state, profile, nowUs);
        return frame;
    }

    long nextTickDelayUs(State state, Profile profile, TouchSimulation.Runtime runtime, long nowUs) {
        if (state == null || profile == null || state.phase == Phase.IDLE) {
            return Long.MAX_VALUE;
        }
        return Math.max(0L, state.nextTickUs - nowUs);
    }

    boolean shouldEmit(Frame previous, Frame current, TouchSimulation.Config config, TouchSimulation.Runtime runtime, long nowUs) {
        if (current == null) {
            return false;
        }
        if (previous == null) {
            return true;
        }
        if (current.tipSwitch != previous.tipSwitch || current.inRange != previous.inRange) {
            return true;
        }

        float minMoveDistance = config != null ? Math.max(0.2f, config.minMoveDistance) : 0.8f;
        if (distance(previous.x, previous.y, current.x, current.y) >= minMoveDistance) {
            return true;
        }
        if (Math.abs(previous.pressure - current.pressure) >= 0.01f) {
            return true;
        }
        if (Math.abs(previous.major - current.major) >= 2 || Math.abs(previous.minor - current.minor) >= 2) {
            return true;
        }
        if (Math.abs(previous.azimuth - current.azimuth) >= 8) {
            return true;
        }

        long cadenceUs = runtime != null ? runtime.targetIntervalUs : 0L;
        return cadenceUs > 0L && nowUs >= cadenceUs;
    }

    private void advancePhase(State state, Profile profile, long nowUs) {
        float elapsedMs = (nowUs - state.phaseStartUs) / 1000f;
        switch (state.phase) {
            case DOWN_IMPACT:
                if (elapsedMs >= profile.downMs) {
                    state.phase = Phase.SETTLE;
                    state.phaseStartUs = nowUs;
                }
                break;
            case SETTLE:
                if (elapsedMs >= profile.settleMs) {
                    state.phase = state.releaseRequested ? Phase.RELEASE : Phase.HOLD;
                    state.phaseStartUs = nowUs;
                }
                break;
            case MICRO_SLIP:
                if (elapsedMs >= profile.microSlipDecayMs || distance(state.lastSynthX, state.lastSynthY, state.targetX, state.targetY) < 0.5f) {
                    state.phase = state.releaseRequested ? Phase.RELEASE : Phase.HOLD;
                    state.phaseStartUs = nowUs;
                }
                break;
            case RELEASE:
                if (elapsedMs >= profile.releaseMs) {
                    state.phase = Phase.FINALIZE_PENDING;
                    state.phaseStartUs = nowUs;
                }
                break;
            default:
                break;
        }
    }

    private float resolvePressure(State state, Profile profile, float phaseMs) {
        float peakPressure = state.basePressure * (1.0f + profile.impactPressureBoost);
        switch (state.phase) {
            case DOWN_IMPACT: {
                float progress = smoothStep(normalizedProgress(phaseMs, profile.downMs));
                float overshoot = gaussianPulse(normalizedProgress(phaseMs, profile.downMs), 0.78f, 0.18f) * peakPressure * 0.10f;
                return clamp(lerp(state.basePressure * 0.22f, peakPressure, progress) + overshoot, 0f, 1f);
            }
            case SETTLE: {
                float progress = smoothStep(normalizedProgress(phaseMs, profile.settleMs));
                float rebound = compositeNoise(state.seedB ^ 0x17L, phaseMs,
                        profile.pressureTremorAmp * 0.45f, profile.pressureTremorHz * 0.55f) * (1.0f - progress);
                return clamp(lerp(peakPressure, peakPressure * profile.holdPressureRatio, progress) + rebound, 0f, 1f);
            }
            case HOLD:
            case MICRO_SLIP: {
                float base = peakPressure * profile.holdPressureRatio;
                float sagDepth = 0.07f;
                float motionLiftGain = 0.20f;
                float tremorAmp = profile.pressureTremorAmp;
                float pressureCeiling = 1.0f;
                if (profile.kind == GestureKind.DRAG) {
                    base *= 1.05f;
                    sagDepth = 0.045f;
                    motionLiftGain = 0.16f;
                    tremorAmp *= state.phase == Phase.MICRO_SLIP ? 0.76f : 0.84f;
                } else if (profile.kind == GestureKind.LOOK_DRAG) {
                    base *= 1.04f;
                    sagDepth = 0.050f;
                    motionLiftGain = 0.32f;
                    tremorAmp *= state.phase == Phase.MICRO_SLIP ? 0.66f : 0.62f;
                    pressureCeiling = peakPressure * clamp(profile.holdPressureRatio + 0.15f, 0.30f, 0.95f);
                } else if (profile.kind == GestureKind.OMNI_WHEEL) {
                    base *= 1.03f;
                    sagDepth = 0.04f;
                    motionLiftGain = 0.11f;
                    tremorAmp *= 0.70f;
                } else if (profile.kind == GestureKind.STEER_WHEEL) {
                    base *= 1.08f;
                    sagDepth = 0.025f;
                    motionLiftGain = 0.04f;
                    tremorAmp *= state.phase == Phase.MICRO_SLIP ? 0.40f : 0.28f;
                }
                float sag = 1.0f - sagDepth * smoothStep(Math.min(1.0f, phaseMs / Math.max(28.0f, profile.settleMs * 3.0f)));
                float motionLift = motionTension(state) * profile.impactPressureBoost * motionLiftGain;
                float resolvedPressure = base * sag + motionLift
                        + compositeNoise(state.seedA, phaseMs, tremorAmp, profile.pressureTremorHz);
                return clamp(Math.min(pressureCeiling, resolvedPressure), 0f, 1f);
            }
            case RELEASE: {
                float progress = normalizedProgress(phaseMs, profile.releaseMs);
                float shoulderDrop = 0.18f;
                float tail = 1.0f - smoothStep(progress);
                float releaseStart = Math.max(0.02f, peakPressure * profile.holdPressureRatio);
                if (profile.kind == GestureKind.DRAG) {
                    shoulderDrop = 0.14f;
                    releaseStart *= 1.04f;
                } else if (profile.kind == GestureKind.LOOK_DRAG) {
                    shoulderDrop = 0.18f;
                    releaseStart *= 0.97f;
                } else if (profile.kind == GestureKind.OMNI_WHEEL) {
                    shoulderDrop = 0.14f;
                    releaseStart *= 1.02f;
                } else if (profile.kind == GestureKind.STEER_WHEEL) {
                    shoulderDrop = 0.08f;
                    releaseStart *= 1.07f;
                }
                float shoulder = 1.0f - shoulderDrop * smoothStep(Math.min(1.0f, progress / 0.34f));
                return clamp(releaseStart * shoulder * tail, 0f, 1f);
            }
            case FINALIZE_PENDING:
            case IDLE:
            default:
                return 0f;
        }
    }

    private float resolveSizeScale(State state, Profile profile, float phaseMs, boolean majorAxis, float currentPressure) {
        float impactScale = majorAxis ? profile.majorImpactScale : profile.minorImpactScale;
        float breathAmp = majorAxis ? profile.majorBreathAmp : profile.minorBreathAmp;
        float pressureShape = (float) Math.pow(normalizedPressure(state, profile, currentPressure), 0.62f);
        float motionShape = motionTension(state);
        float flattenScale = 0.78f + pressureShape * (majorAxis ? 0.34f : 0.28f);
        float glide = motionShape * (majorAxis ? 0.10f : -0.06f);
        if (profile.kind == GestureKind.DRAG) {
            impactScale *= majorAxis ? 1.02f : 0.98f;
            breathAmp *= majorAxis ? 0.74f : 0.70f;
            flattenScale += majorAxis ? 0.04f : 0.00f;
            glide += motionShape * (majorAxis ? 0.04f : -0.02f);
        } else if (profile.kind == GestureKind.LOOK_DRAG) {
            impactScale *= majorAxis ? 0.91f : 0.93f;
            breathAmp *= majorAxis ? 0.50f : 0.58f;
            flattenScale -= majorAxis ? 0.12f : 0.09f;
            glide += motionShape * (majorAxis ? -0.04f : -0.02f);
        } else if (profile.kind == GestureKind.OMNI_WHEEL) {
            impactScale *= majorAxis ? 0.97f : 0.95f;
            breathAmp *= majorAxis ? 0.50f : 0.48f;
            flattenScale += majorAxis ? 0.01f : 0.00f;
            glide += motionShape * (majorAxis ? -0.02f : -0.03f);
        } else if (profile.kind == GestureKind.STEER_WHEEL) {
            impactScale *= majorAxis ? 1.04f : 1.02f;
            breathAmp *= majorAxis ? 0.28f : 0.24f;
            flattenScale += majorAxis ? 0.09f : 0.07f;
            glide += motionShape * (majorAxis ? 0.00f : -0.02f);
        }
        switch (state.phase) {
            case DOWN_IMPACT:
                return clamp(lerp(1.0f, impactScale + pressureShape * 0.05f,
                        smoothStep(normalizedProgress(phaseMs, profile.downMs))), 0.55f, 1.45f);
            case SETTLE:
                return clamp(lerp(impactScale + motionShape * 0.04f, flattenScale + glide,
                        smoothStep(normalizedProgress(phaseMs, profile.settleMs))), 0.55f, 1.45f);
            case HOLD:
            case MICRO_SLIP:
                return clamp(flattenScale + glide
                        + compositeNoise(state.seedB, phaseMs, breathAmp, profile.sizeBreathHz), 0.55f, 1.45f);
            case RELEASE:
                float releaseTarget = 0.58f;
                if (profile.kind == GestureKind.DRAG) {
                    releaseTarget = majorAxis ? 0.62f : 0.56f;
                } else if (profile.kind == GestureKind.OMNI_WHEEL) {
                    releaseTarget = majorAxis ? 0.64f : 0.60f;
                } else if (profile.kind == GestureKind.STEER_WHEEL) {
                    releaseTarget = majorAxis ? 0.74f : 0.70f;
                }
                return clamp(lerp(flattenScale + glide * 0.5f, releaseTarget,
                        smoothStep(normalizedProgress(phaseMs, profile.releaseMs))), 0.40f, 1.30f);
            case FINALIZE_PENDING:
            case IDLE:
            default:
                return 0.4f;
        }
    }

    private int[] resolvePoint(State state, Profile profile, float phaseMs) {
        int[] point = new int[] {state.targetX, state.targetY};
        switch (state.phase) {
            case DOWN_IMPACT:
                point[0] = Math.round(lerp(state.anchorX, state.targetX, normalizedProgress(phaseMs, profile.downMs)));
                point[1] = Math.round(lerp(state.anchorY, state.targetY, normalizedProgress(phaseMs, profile.downMs)));
                break;
            case SETTLE: {
                float settle = smoothStep(normalizedProgress(phaseMs, profile.settleMs));
                float settleX = compositeNoise(state.seedA ^ 0x51L, phaseMs, 0.28f, 5.0f) * (1.0f - settle * 0.7f);
                float settleY = compositeNoise(state.seedB ^ 0x33L, phaseMs, 0.36f, 5.4f) * (1.0f - settle * 0.7f);
                point[0] = state.targetX + Math.round(settleX + state.slipVx * 0.35f * (1.0f - settle));
                point[1] = state.targetY + Math.round(settleY + state.slipVy * 0.42f * (1.0f - settle));
                break;
            }
            case HOLD:
                point[0] = state.targetX + Math.round(state.slipVx * profile.microSlipPxX * 0.16f
                        + compositeNoise(state.seedA, phaseMs, profile.microSlipPxX * 0.18f, profile.microSlipHz));
                point[1] = state.targetY + Math.round(state.slipVy * profile.microSlipPxY * 0.16f
                        + compositeNoise(state.seedB, phaseMs, profile.microSlipPxY * 0.18f, profile.microSlipHz * 0.92f));
                break;
            case MICRO_SLIP: {
                float progress = smoothStep(normalizedProgress(phaseMs, profile.microSlipDecayMs));
                point[0] = Math.round(lerp(state.lastSynthX, state.targetX, progress)
                        + state.slipVx * profile.microSlipPxX * (1.0f - progress) * 0.35f
                        + compositeNoise(state.seedA, phaseMs,
                                profile.microSlipPxX * (0.55f - progress * 0.35f), profile.microSlipHz));
                point[1] = Math.round(lerp(state.lastSynthY, state.targetY, progress)
                        + state.slipVy * profile.microSlipPxY * (1.0f - progress) * 0.35f
                        + compositeNoise(state.seedB, phaseMs,
                                profile.microSlipPxY * (0.55f - progress * 0.35f), profile.microSlipHz * 0.92f));
                break;
            }
            case RELEASE: {
                float progress = smoothStep(normalizedProgress(phaseMs, profile.releaseMs));
                point[0] = Math.round(lerp(state.targetX, state.targetX - state.recoilVx, progress)
                        + compositeNoise(state.seedA ^ 0x9BL, phaseMs,
                                profile.releaseRecoilPx * 0.16f * (1.0f - progress), 8.0f));
                point[1] = Math.round(lerp(state.targetY, state.targetY - state.recoilVy, progress)
                        + compositeNoise(state.seedB ^ 0xC3L, phaseMs,
                                profile.releaseRecoilPx * 0.14f * (1.0f - progress), 8.6f));
                break;
            }
            default:
                break;
        }
        return point;
    }

    private int resolveAzimuth(State state, Profile profile, float phaseMs, TouchSimulation.Config config) {
        int base = state.baseAzimuth > 0 ? state.baseAzimuth : 9000;
        int orientation = base;
        float motionShape = motionTension(state);
        if (config != null && config.orientationMode == TouchSimulation.OrientationMode.FOLLOW_MOTION) {
            float dx = state.targetX - state.lastSynthX;
            float dy = state.targetY - state.lastSynthY;
            if (Math.abs(dx) > 0.001f || Math.abs(dy) > 0.001f) {
                double angle = Math.atan2(dy, dx);
                int motionOrientation = clampInt((int) Math.round(angle * 18000.0 / Math.PI), -18000, 18000);
                float lagBlend = clamp(0.24f + motionShape * 0.56f
                        + normalizedProgress(phaseMs, Math.max(1, profile.orientationLagMs)) * 0.20f, 0f, 1f);
                orientation = Math.round(lerp(base, motionOrientation, lagBlend));
            }
        }
        float jitterAmp = profile.orientationJitter * (state.phase == Phase.RELEASE ? 0.55f : 1.0f)
                * (0.35f + motionShape * 0.65f);
        orientation += Math.round(compositeNoise(state.seedA ^ 0x5BL, phaseMs, jitterAmp, 5.8f));
        return clampInt(orientation, -18000, 18000);
    }

    private void scheduleNextTick(State state, Profile profile, long nowUs) {
        if (state == null || profile == null || state.phase == Phase.IDLE) {
            return;
        }

        int cadenceHz = profile.holdCadenceHz;
        if (state.phase == Phase.DOWN_IMPACT) {
            cadenceHz = Math.max(cadenceHz, Math.round(profile.holdCadenceHz * profile.cadenceBoostOnImpact));
        }
        long intervalUs = 1_000_000L / Math.max(1, cadenceHz);
        state.nextTickUs = nowUs + Math.max(1L, intervalUs);

        if (state.phase == Phase.RELEASE) {
            float directionX = state.targetX - state.anchorX;
            float directionY = state.targetY - state.anchorY;
            float magnitude = (float) Math.sqrt(directionX * directionX + directionY * directionY);
            if (magnitude > 0.001f) {
                state.recoilVx = (directionX / magnitude) * profile.releaseRecoilPx;
                state.recoilVy = (directionY / magnitude) * profile.releaseRecoilPx;
            } else {
                state.recoilVx = 0f;
                state.recoilVy = 0f;
            }
        }
    }

    private boolean shouldEnterMicroSlip(State state, Profile profile, float moveDistance) {
        float triggerDistance = microSlipTriggerDistance(profile);
        if (moveDistance < triggerDistance) {
            return false;
        }
        if (state.phase != Phase.MICRO_SLIP) {
            return true;
        }
        return moveDistance >= microSlipRearmDistance(profile, triggerDistance);
    }

    private float microSlipTriggerDistance(Profile profile) {
        float triggerDistance = 0.75f;
        if (profile.kind == GestureKind.STEER_WHEEL) {
            float steerSlack = Math.max(profile.microSlipPxX, profile.microSlipPxY) * 1.8f;
            triggerDistance = Math.max(triggerDistance, steerSlack);
        }
        return triggerDistance;
    }

    private float microSlipRearmDistance(Profile profile, float triggerDistance) {
        if (profile.kind == GestureKind.STEER_WHEEL) {
            return triggerDistance * 1.55f;
        }
        return triggerDistance;
    }

    private static float normalizedProgress(float elapsedMs, int durationMs) {
        if (durationMs <= 0) {
            return 1.0f;
        }
        return clamp(elapsedMs / durationMs, 0f, 1f);
    }

    private static float smoothStep(float value) {
        float clamped = clamp(value, 0f, 1f);
        return clamped * clamped * (3.0f - 2.0f * clamped);
    }

    private static float gaussianPulse(float value, float center, float width) {
        if (width <= 0f) {
            return 0f;
        }
        float normalized = (value - center) / width;
        return (float) Math.exp(-0.5f * normalized * normalized);
    }

    private static float periodicNoise(long seed, float phaseMs, float amplitude, float hz) {
        if (amplitude == 0f || hz == 0f) {
            return 0f;
        }
        double phase = ((seed & 0xffffL) / 65535.0) * (Math.PI * 2.0);
        double radians = phase + phaseMs * hz * (Math.PI * 2.0 / 1000.0);
        return (float) (Math.sin(radians) * amplitude);
    }

    private static float compositeNoise(long seed, float phaseMs, float amplitude, float hz) {
        if (amplitude == 0f || hz == 0f) {
            return 0f;
        }
        return periodicNoise(seed, phaseMs, amplitude * 0.68f, hz)
                + periodicNoise(seed ^ 0xA5L, phaseMs, amplitude * 0.32f, hz * 1.73f);
    }

    private static float motionTension(State state) {
        if (state == null) {
            return 0f;
        }
        return clamp(distance(state.lastSynthX, state.lastSynthY, state.targetX, state.targetY) / 18.0f, 0f, 1f);
    }

    private static float normalizedPressure(State state, Profile profile, float currentPressure) {
        if (state == null || profile == null) {
            return clamp(currentPressure, 0f, 1f);
        }
        float peakPressure = Math.max(0.05f, state.basePressure * (1.0f + profile.impactPressureBoost));
        return clamp(currentPressure / peakPressure, 0f, 1.2f);
    }

    private static long mixSeed(long value) {
        long x = value + 0x9E3779B97F4A7C15L;
        x = (x ^ (x >>> 30)) * 0xBF58476D1CE4E5B9L;
        x = (x ^ (x >>> 27)) * 0x94D049BB133111EBL;
        return x ^ (x >>> 31);
    }

    private static float distance(int x1, int y1, int x2, int y2) {
        float dx = x2 - x1;
        float dy = y2 - y1;
        return (float) Math.sqrt(dx * dx + dy * dy);
    }

    private static float lerp(float start, float end, float progress) {
        return start + (end - start) * progress;
    }

    private static float blendPositive(float current, float target, float progress) {
        if (target <= 0f) {
            return current;
        }
        if (current <= 0f) {
            return target;
        }
        return lerp(current, target, clamp(progress, 0f, 1f));
    }

    private static int blendPositiveInt(int current, int target, float progress) {
        if (target <= 0) {
            return current;
        }
        if (current <= 0) {
            return target;
        }
        return Math.round(lerp(current, target, clamp(progress, 0f, 1f)));
    }

    private static float clamp(float value, float min, float max) {
        return Math.max(min, Math.min(max, value));
    }

    private static int clampInt(int value, int min, int max) {
        return Math.max(min, Math.min(max, value));
    }
}
