#pragma once

#include <QPoint>
#include <QVector>
#include <QtGlobal>

namespace TouchRuntime {

enum OrientationMode
{
    TOM_FIXED = 0,
    TOM_FOLLOW_MOTION,
    TOM_HALF_RANGE,
};

enum MotionProfile
{
    TMP_STABLE = 0,
    TMP_NATURAL,
    TMP_RESPONSIVE,
    TMP_CUSTOM,
};

enum GestureKind
{
    TGK_UNSPECIFIED = 0,
    TGK_STEER_WHEEL = 1,
    TGK_FREE_LOOK = 2,
    TGK_ANCHORED_LOOK = 3,
    TGK_SINGLE_POINT_TAP = 4,
    TGK_MULTI_POINT_TAP = 5,
};

enum RichTouchFlags
{
    RTF_NONE = 0,
    RTF_DIRECT_SPATIAL = 1 << 0,
    RTF_RAW_CONTACT = 1 << 1,
    RTF_TRANSPORT_ONLY = 1 << 2,
};

struct SampleConfig
{
    quint16 sampleHz = 90;
    quint16 syncWindowMs = 6;
    quint16 releaseHoldMs = 4;

    float positionSmoothing = 0.30f;
    float minMoveDistance = 1.0f;
    float velocityGain = 1.0f;
    float pressureScale = 1.0f;

    quint16 touchMajorDefault = 1000;
    quint16 touchMinorDefault = 1400;

    OrientationMode orientationMode = TOM_HALF_RANGE;
    MotionProfile motionProfile = TMP_NATURAL;
    quint8 gestureKind = TGK_UNSPECIFIED;
    quint8 richTouchFlags = RTF_NONE;
    bool rawContact = false;
};

struct SamplingRuntime
{
    quint64 targetIntervalUs = 0;
    quint64 syncWindowUs = 0;
    quint64 releaseHoldUs = 0;
};

struct SlotState
{
    bool active = false;
    bool hasPosition = false;
    quint32 emitSequence = 0;
    quint32 noiseSeed = 0;

    QPoint lastPos;
    quint16 lastMajor = 0;
    quint16 lastMinor = 0;
    quint16 lastOrientation = 0;
    float lastPressure = 0.0f;

    quint64 lastEventTickUs = 0;
    quint64 lastEmitTickUs = 0;
    quint64 releaseDeadlineUs = 0;
};

struct SampleRequest
{
    float pressure = -1.0f;
    quint16 touchMajor = 0;
    quint16 touchMinor = 0;
    quint16 orientation = 0;
};

struct Sample
{
    QPoint absolutePos;
    float pressure = 0.0f;
    quint16 touchMajor = 0;
    quint16 touchMinor = 0;
    quint16 orientation = 0;
    quint16 sampleHz = 0;
};

SampleConfig defaultConfig(MotionProfile profile = TMP_NATURAL);

void applyProfile(SampleConfig *config, MotionProfile profile);

void setPressureScale(SampleConfig *config, float pressureScale);

void setDefaultContactProfile(SampleConfig *config,
                              quint16 touchMajorDefault,
                              quint16 touchMinorDefault);

void setOrientationMode(SampleConfig *config, OrientationMode orientationMode);

void buildRuntime(const SampleConfig &config, SamplingRuntime *runtime);

quint64 nowUs();

quint64 effectiveIntervalUs(const SampleConfig &config,
                            const SamplingRuntime &runtime,
                            const SlotState &state,
                            const QPoint &absolutePos,
                            quint64 currentUs);

bool releaseReady(const SlotState &state, quint64 currentUs);

qreal distance(const QPoint &from, const QPoint &to);

bool shouldEmitMove(const SampleConfig &config,
                    const SamplingRuntime &runtime,
                    const SlotState &state,
                    const QPoint &absolutePos,
                    quint64 currentUs);

QPoint applyPositionSmoothing(const SampleConfig &config,
                              const SlotState &state,
                              const QPoint &absolutePos);

quint16 pickSize(quint16 requested, quint16 fallback);

quint16 pickOrientation(const SampleConfig &config,
                        const SlotState &state,
                        const QPoint &absolutePos,
                        quint16 requestedOrientation,
                        quint16 fallbackOrientation = 9000);

Sample makeSample(const SampleConfig &config,
                  const SlotState &state,
                  const QPoint &absolutePos,
                  const SampleRequest &request);

void markEmit(SlotState *state, const Sample &sample, quint64 currentUs);

void markRelease(SlotState *state,
                 const SamplingRuntime &runtime,
                 quint64 currentUs);

void clearSlot(SlotState *state);

QVector<int> buildTapSampleTimesMs(const SampleConfig &config,
                                   qreal onsetMs,
                                   qreal riseMs,
                                   qreal holdMs,
                                   qreal fallMs = 0.0);

}
