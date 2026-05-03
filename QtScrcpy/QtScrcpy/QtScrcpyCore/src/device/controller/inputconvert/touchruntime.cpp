#include "touchruntime.h"

#include <QDateTime>
#include <QtMath>

namespace TouchRuntime {

namespace {

static quint16 clampOrientation(quint16 orientation)
{
    return orientation > 18000 ? 18000 : orientation;
}

static QPoint clampNonNegative(const QPoint &pos)
{
    return QPoint(qMax(0, pos.x()), qMax(0, pos.y()));
}

static quint16 mapMotionOrientation(const QPoint &from,
                                    const QPoint &to,
                                    quint16 fallback)
{
    const qint32 dx = to.x() - from.x();
    const qint32 dy = to.y() - from.y();
    const qint32 absDx = qAbs(dx);
    const qint32 absDy = qAbs(dy);
    const qint32 norm = absDx + absDy;
    if (!norm) {
        return fallback;
    }

    qint32 azimuth = 9000 + static_cast<qint32>((static_cast<qint64>(dy) * 9000) / norm);
    if (azimuth < 0) {
        azimuth = 0;
    } else if (azimuth > 18000) {
        azimuth = 18000;
    }
    return static_cast<quint16>(azimuth);
}

static qreal normalizedPressure(float pressure)
{
    return qPow(qBound<qreal>(0.0, pressure, 1.0), 0.62);
}

static qreal motionEnvelope(const SampleConfig &config,
                            const SlotState &state,
                            const QPoint &absolutePos)
{
    if (!state.hasPosition) {
        return 0.0;
    }

    const qreal dx = static_cast<qreal>(absolutePos.x() - state.lastPos.x());
    const qreal dy = static_cast<qreal>(absolutePos.y() - state.lastPos.y());
    const qreal delta = qSqrt(dx * dx + dy * dy);
    const qreal reference = qMax<qreal>(12.0, config.minMoveDistance * 18.0);
    return qBound<qreal>(0.0, delta / reference, 1.0);
}

}

SampleConfig defaultConfig(MotionProfile profile)
{
    switch (profile) {
    case TMP_STABLE:
        return { 60, 8, 4, 0.45f, 1.5f, 0.90f, 0.92f, 1120, 1520, TOM_FIXED, profile };
    case TMP_RESPONSIVE:
        return { 120, 4, 4, 0.20f, 0.5f, 1.20f, 1.10f, 860, 1180, TOM_FOLLOW_MOTION, profile };
    case TMP_CUSTOM:
    case TMP_NATURAL:
    default:
        return { 90, 6, 4, 0.30f, 1.0f, 1.0f, 1.0f, 1000, 1400, TOM_HALF_RANGE, TMP_NATURAL };
    }
}

void applyProfile(SampleConfig *config, MotionProfile profile)
{
    if (!config) {
        return;
    }
    *config = defaultConfig(profile);
}

void setPressureScale(SampleConfig *config, float pressureScale)
{
    if (!config) {
        return;
    }

    if (pressureScale < 0.1f) {
        pressureScale = 0.1f;
    } else if (pressureScale > 3.0f) {
        pressureScale = 3.0f;
    }

    config->pressureScale = pressureScale;
    config->motionProfile = TMP_CUSTOM;
}

void setDefaultContactProfile(SampleConfig *config,
                              quint16 touchMajorDefault,
                              quint16 touchMinorDefault)
{
    if (!config) {
        return;
    }

    if (touchMajorDefault) {
        config->touchMajorDefault = touchMajorDefault;
    }
    if (touchMinorDefault) {
        config->touchMinorDefault = touchMinorDefault;
    }
    config->motionProfile = TMP_CUSTOM;
}

void setOrientationMode(SampleConfig *config, OrientationMode orientationMode)
{
    if (!config) {
        return;
    }

    config->orientationMode = orientationMode;
    config->motionProfile = TMP_CUSTOM;
}

void buildRuntime(const SampleConfig &config, SamplingRuntime *runtime)
{
    if (!runtime) {
        return;
    }

    const quint16 hz = config.sampleHz ? config.sampleHz : 90;
    runtime->targetIntervalUs = 1000000ULL / hz;
    runtime->syncWindowUs = static_cast<quint64>(config.syncWindowMs) * 1000ULL;
    runtime->releaseHoldUs = static_cast<quint64>(config.releaseHoldMs) * 1000ULL;
}

quint64 nowUs()
{
    return static_cast<quint64>(QDateTime::currentMSecsSinceEpoch()) * 1000ULL;
}

quint64 effectiveIntervalUs(const SampleConfig &config,
                            const SamplingRuntime &runtime,
                            const SlotState &state,
                            const QPoint &absolutePos,
                            quint64 currentUs)
{
    const quint64 baseIntervalUs = runtime.targetIntervalUs;
    if (!baseIntervalUs || !state.hasPosition || !state.lastEmitTickUs) {
        return baseIntervalUs;
    }

    if (config.velocityGain <= 0.0f) {
        return baseIntervalUs;
    }

    const quint64 elapsedUs = currentUs - state.lastEmitTickUs;
    if (!elapsedUs) {
        return baseIntervalUs;
    }

    const qreal elapsedMs = static_cast<qreal>(elapsedUs) / 1000.0;
    if (elapsedMs <= 0.0) {
        return baseIntervalUs;
    }

    const qreal speedPxPerMs = distance(state.lastPos, absolutePos) / elapsedMs;
    qreal normalized = speedPxPerMs / 8.0;
    normalized = qBound<qreal>(0.0, normalized, 2.0);

    qreal factor = 1.0 + config.velocityGain * normalized;
    if (factor < 1.0) {
        factor = 1.0;
    }

    quint64 scaled = static_cast<quint64>(static_cast<qreal>(baseIntervalUs) / factor);
    if (!scaled) {
        scaled = 1;
    }
    return scaled;
}

bool releaseReady(const SlotState &state, quint64 currentUs)
{
    return !state.releaseDeadlineUs || currentUs >= state.releaseDeadlineUs;
}

qreal distance(const QPoint &from, const QPoint &to)
{
    const qreal dx = static_cast<qreal>(to.x() - from.x());
    const qreal dy = static_cast<qreal>(to.y() - from.y());
    return qSqrt(dx * dx + dy * dy);
}

bool shouldEmitMove(const SampleConfig &config,
                    const SamplingRuntime &runtime,
                    const SlotState &state,
                    const QPoint &absolutePos,
                    quint64 currentUs)
{
    if (!state.hasPosition) {
        return true;
    }

    if (runtime.targetIntervalUs && state.lastEmitTickUs) {
        const quint64 elapsedUs = currentUs - state.lastEmitTickUs;
        const quint64 intervalUs = effectiveIntervalUs(config, runtime, state, absolutePos, currentUs);
        if (elapsedUs >= intervalUs) {
            return true;
        }
    }

    if (config.minMoveDistance <= 0.0f) {
        return false;
    }

    return distance(state.lastPos, absolutePos) >= config.minMoveDistance;
}

QPoint applyPositionSmoothing(const SampleConfig &config,
                              const SlotState &state,
                              const QPoint &absolutePos)
{
    if (!state.hasPosition) {
        return absolutePos;
    }

    qreal smoothing = config.positionSmoothing;
    if (smoothing <= 0.0f) {
        return absolutePos;
    }
    if (smoothing > 0.95f) {
        smoothing = 0.95f;
    }

    const qreal follow = 1.0 - smoothing;
    const qreal nextX = state.lastPos.x() + (absolutePos.x() - state.lastPos.x()) * follow;
    const qreal nextY = state.lastPos.y() + (absolutePos.y() - state.lastPos.y()) * follow;
    return clampNonNegative(QPoint(qRound(nextX), qRound(nextY)));
}

quint16 pickSize(quint16 requested, quint16 fallback)
{
    return requested ? requested : fallback;
}

quint16 pickOrientation(const SampleConfig &config,
                        const SlotState &state,
                        const QPoint &absolutePos,
                        quint16 requestedOrientation,
                        quint16 fallbackOrientation)
{
    const quint16 fallback = clampOrientation(requestedOrientation ? requestedOrientation : fallbackOrientation);

    switch (config.orientationMode) {
    case TOM_FIXED:
        return clampOrientation(fallbackOrientation ? fallbackOrientation : fallback);
    case TOM_FOLLOW_MOTION:
        if (state.hasPosition) {
            return mapMotionOrientation(state.lastPos, absolutePos, fallback);
        }
        return fallback;
    case TOM_HALF_RANGE:
        if (state.hasPosition) {
            const quint16 motion = mapMotionOrientation(state.lastPos, absolutePos, fallback);
            const qreal distancePx = distance(state.lastPos, absolutePos);
            const qreal blend = config.motionProfile == TMP_STABLE
                ? qBound<qreal>(0.04, distancePx / 72.0, 0.12)
                : qBound<qreal>(0.18, distancePx / 24.0, 0.46);
            return clampOrientation(static_cast<quint16>(qRound(fallback * (1.0 - blend) + motion * blend)));
        }
        return fallback;
    default:
        return fallback;
    }
}

Sample makeSample(const SampleConfig &config,
                  const SlotState &state,
                  const QPoint &absolutePos,
                  const SampleRequest &request)
{
    Sample sample;
    sample.absolutePos = clampNonNegative(absolutePos);
    sample.pressure = request.pressure;
    if (sample.pressure < 0.0f) {
        sample.pressure = 0.0f;
    }
    sample.pressure = qBound(0.0f, sample.pressure, 1.0f);
    const qreal pressureShape = normalizedPressure(sample.pressure);
    const qreal motionShape = motionEnvelope(config, state, sample.absolutePos);
    const auto resolveContact = [&](quint16 requested, quint16 fallback, bool majorAxis) -> quint16 {
        const quint16 base = pickSize(requested, fallback);
        if (!base) {
            return 0;
        }

        if (config.rawContact) {
            return base;
        }

        const bool stableProfile = config.motionProfile == TMP_STABLE;
        const qreal flatten = stableProfile
            ? 0.62 + pressureShape * (majorAxis ? 0.16 : 0.14)
            : 0.82 + pressureShape * (majorAxis ? 0.24 : 0.21);
        const qreal glide = stableProfile
            ? motionShape * (majorAxis ? 0.03 : -0.015)
            : motionShape * (majorAxis ? 0.08 : -0.05);
        const qreal scaleFloor = stableProfile ? 0.30 : 0.55;
        const qreal scale = qMax<qreal>(scaleFloor, flatten + glide);
        return static_cast<quint16>(qMax(1, qRound(base * scale)));
    };
    sample.touchMajor = resolveContact(request.touchMajor, config.touchMajorDefault, true);
    sample.touchMinor = resolveContact(request.touchMinor, config.touchMinorDefault, false);
    sample.orientation = config.rawContact && request.orientation
        ? clampOrientation(request.orientation)
        : pickOrientation(config, state, sample.absolutePos, request.orientation, 9000);
    sample.sampleHz = config.sampleHz;
    return sample;
}

void markEmit(SlotState *state, const Sample &sample, quint64 currentUs)
{
    if (!state) {
        return;
    }

    state->active = true;
    state->hasPosition = true;
    state->lastPos = sample.absolutePos;
    state->lastMajor = sample.touchMajor;
    state->lastMinor = sample.touchMinor;
    state->lastOrientation = sample.orientation;
    state->lastPressure = sample.pressure;
    state->lastEventTickUs = currentUs;
    state->lastEmitTickUs = currentUs;
    state->releaseDeadlineUs = 0;
}

void markRelease(SlotState *state,
                 const SamplingRuntime &runtime,
                 quint64 currentUs)
{
    if (!state) {
        return;
    }

    state->lastEventTickUs = currentUs;
    state->releaseDeadlineUs = currentUs + runtime.releaseHoldUs;
}

void clearSlot(SlotState *state)
{
    if (!state) {
        return;
    }
    *state = SlotState();
}

QVector<int> buildTapSampleTimesMs(const SampleConfig &config,
                                   qreal onsetMs,
                                   qreal riseMs,
                                   qreal holdMs,
                                   qreal fallMs)
{
    QVector<int> schedule;

    const qreal totalMs = qMax<qreal>(0.0, onsetMs + riseMs + holdMs + qMax<qreal>(0.0, fallMs));
    if (totalMs <= 0.0) {
        return schedule;
    }

    const quint16 hz = config.sampleHz ? config.sampleHz : 90;
    const qreal intervalMs = 1000.0 / hz;
    int lastAppended = -1;

    for (qreal tMs = intervalMs; tMs < totalMs; tMs += intervalMs) {
        const int roundedMs = qMax(1, qRound(tMs));
        if (roundedMs == lastAppended) {
            continue;
        }
        schedule.push_back(roundedMs);
        lastAppended = roundedMs;
    }

    if (schedule.isEmpty()) {
        schedule.push_back(qMax(1, qRound(qMin<qreal>(totalMs, 16.0))));
    }

    return schedule;
}

}
