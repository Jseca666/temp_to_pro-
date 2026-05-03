#include <QDebug>
#include <QCoreApplication>
#include <QCursor>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QLineF>
#include <QMetaObject>
#include <QScreen>
#include <QThread>
#include <QTime>
#include <QTimer>
#include <QTextStream>
#include <QtGlobal>
#include <QtMath>
#include <cmath>
#include <limits>

#include "diagnosticsloggate.h"
#include "inputconvertgame.h"
#include "tapmodel.h"
#include "../../../../../diagnostics/asyncboundedlogwriter.h"
#define CURSOR_POS_CHECK 50

namespace {

constexpr qreal kTau = 6.28318530717958647692;
constexpr qreal kHighCadenceDefaultSampleHz = 336.0;
constexpr qreal kHighCadenceMinSampleHz = 288.0;
constexpr qreal kHighCadenceMaxSampleHz = 480.0;
constexpr int kSteerWheelTouchToken = (std::numeric_limits<int>::min)() + 0x145;
constexpr qreal kSteerTargetRadiusMinFactorDefault = 0.153125;
constexpr qreal kSteerTargetRadiusMaxFactorDefault = 0.214375;
constexpr quint64 kFreeLookLatentHandoffWindowUs = 150000ULL;
constexpr int kSinglePointTimerIntervalMs = 5;
constexpr quint16 kSinglePointSampleHzFloor = 200;
constexpr quint16 kSinglePointReleaseMs = 2;
constexpr qreal kSinglePointReleaseDurationMsExact = 2.0;
constexpr int kSinglePointReuseGraceMs = 96;
constexpr quint64 kSinglePointRestartGuardUs = 4000ULL;
constexpr quint64 kMouseMoveHandoffQuarantineUs = 12000ULL;
constexpr int kMouseMoveOwnerSwitchRawDropCount = 2;
constexpr int kWheelClickSequenceStepDelta = 120;

void setCursorPosOnGuiThread(const QPoint &globalPos)
{
    if (QCoreApplication::instance()
        && QThread::currentThread() != QCoreApplication::instance()->thread()) {
        QMetaObject::invokeMethod(QCoreApplication::instance(), [globalPos]() {
            QCursor::setPos(globalPos);
        }, Qt::QueuedConnection);
        return;
    }

    QCursor::setPos(globalPos);
}

void applyOverrideCursorOnGuiThread(bool hide)
{
    const auto apply = [hide]() {
        if (hide) {
#ifdef QT_NO_DEBUG
            QGuiApplication::setOverrideCursor(QCursor(Qt::BlankCursor));
#else
            QGuiApplication::setOverrideCursor(QCursor(Qt::CrossCursor));
#endif
        } else {
            QGuiApplication::restoreOverrideCursor();
        }
    };

    if (QCoreApplication::instance()
        && QThread::currentThread() != QCoreApplication::instance()->thread()) {
        QMetaObject::invokeMethod(QCoreApplication::instance(), apply, Qt::QueuedConnection);
        return;
    }

    apply();
}

bool transportProbeEnabled()
{
    return qsc::diagnostics::systemLogEnabled();
}

bool aiControlProbeOutputEnabled()
{
    return qsc::diagnostics::systemLogEnabled()
        && !QString::fromLocal8Bit(qgetenv("QTSCRCPY_AI_CONTROL_PROBE_OUTPUT")).trimmed().isEmpty();
}

bool touchLifecycleMoveProbeEnabled()
{
    if (!qsc::diagnostics::systemLogEnabled()) {
        return false;
    }
    static const bool enabled = []() {
        const QString value = QString::fromLocal8Bit(qgetenv("QTSCRCPY_TOUCH_LIFECYCLE_PROBE")).trimmed().toLower();
        if (value == QLatin1String("full") || value == QLatin1String("moves")) {
            return true;
        }
        const QString moves = QString::fromLocal8Bit(qgetenv("QTSCRCPY_TOUCH_LIFECYCLE_PROBE_MOVES")).trimmed().toLower();
        return moves == QLatin1String("1")
            || moves == QLatin1String("true")
            || moves == QLatin1String("yes")
            || moves == QLatin1String("on");
    }();
    return enabled;
}

QString touchActionText(AndroidMotioneventAction action)
{
    switch (action) {
    case AMOTION_EVENT_ACTION_DOWN:
        return QStringLiteral("DOWN");
    case AMOTION_EVENT_ACTION_UP:
        return QStringLiteral("UP");
    case AMOTION_EVENT_ACTION_MOVE:
        return QStringLiteral("MOVE");
    case AMOTION_EVENT_ACTION_CANCEL:
        return QStringLiteral("CANCEL");
    default:
        return QString::number(static_cast<int>(action));
    }
}

void appendTransportProbeLog(const QString &line)
{
    if (!transportProbeEnabled()) {
        return;
    }
    qsc::diagnostics::enqueueLine(QCoreApplication::applicationDirPath() + QStringLiteral("/transport_probe_live.log"),
                                  QDateTime::currentDateTime().toString(Qt::ISODateWithMs) + QLatin1Char(' ') + line);
}

qreal probePointNorm(const QPointF &point)
{
    return qSqrt(point.x() * point.x() + point.y() * point.y());
}

void recordFreeLookEnqueueProbe(int ownerKind,
                                const QPointF &delta,
                                const QPointF &pendingDelta,
                                bool timerActive,
                                bool startedTimer,
                                qint64 costUs)
{
    if (!transportProbeEnabled()) {
        return;
    }

    static QElapsedTimer clock;
    static qint64 samples = 0;
    static qint64 timerActiveSamples = 0;
    static qint64 timerStartedSamples = 0;
    static qint64 costTotalUs = 0;
    static qint64 costMaxUs = 0;
    static qreal deltaTotal = 0.0;
    static qreal deltaMax = 0.0;
    static qreal pendingMax = 0.0;
    static int lastOwnerKind = 0;

    if (!clock.isValid()) {
        clock.start();
    }

    const qreal deltaNorm = probePointNorm(delta);
    const qreal pendingNorm = probePointNorm(pendingDelta);
    ++samples;
    timerActiveSamples += timerActive ? 1 : 0;
    timerStartedSamples += startedTimer ? 1 : 0;
    costTotalUs += costUs;
    costMaxUs = qMax(costMaxUs, costUs);
    deltaTotal += deltaNorm;
    deltaMax = qMax(deltaMax, deltaNorm);
    pendingMax = qMax(pendingMax, pendingNorm);
    lastOwnerKind = ownerKind;

    if (clock.elapsed() < 1000) {
        return;
    }

    const double denom = qMax<qint64>(1, samples);
    appendTransportProbeLog(QStringLiteral("FREELOOK_ENQUEUE_PROBE samples=%1 owner=%2 timerActive=%3 timerStarted=%4 deltaAvg=%5 deltaMax=%6 pendingMax=%7 costAvgUs=%8 costMaxUs=%9")
                                .arg(samples)
                                .arg(lastOwnerKind)
                                .arg(timerActiveSamples)
                                .arg(timerStartedSamples)
                                .arg(deltaTotal / denom, 0, 'f', 6)
                                .arg(deltaMax, 0, 'f', 6)
                                .arg(pendingMax, 0, 'f', 6)
                                .arg(costTotalUs / denom, 0, 'f', 1)
                                .arg(costMaxUs));

    clock.restart();
    samples = 0;
    timerActiveSamples = 0;
    timerStartedSamples = 0;
    costTotalUs = 0;
    costMaxUs = 0;
    deltaTotal = 0.0;
    deltaMax = 0.0;
    pendingMax = 0.0;
}

void recordFreeLookTimerProbe(int ownerKind,
                              qreal gapMs,
                              qreal modelElapsedMs,
                              qreal pendingNorm,
                              qreal targetDist,
                              qreal stepNorm,
                              bool emittedMove,
                              bool hitBoundary,
                              qint64 costUs)
{
    if (!transportProbeEnabled()) {
        return;
    }

    static QElapsedTimer clock;
    static qint64 samples = 0;
    static qint64 emittedSamples = 0;
    static qint64 boundarySamples = 0;
    static qint64 gapSamples = 0;
    static qreal gapTotalMs = 0.0;
    static qreal gapMaxMs = 0.0;
    static qreal modelElapsedTotalMs = 0.0;
    static qreal modelElapsedMaxMs = 0.0;
    static qreal pendingMax = 0.0;
    static qreal targetDistMax = 0.0;
    static qreal stepMax = 0.0;
    static qint64 costTotalUs = 0;
    static qint64 costMaxUs = 0;
    static int lastOwnerKind = 0;

    if (!clock.isValid()) {
        clock.start();
    }

    ++samples;
    emittedSamples += emittedMove ? 1 : 0;
    boundarySamples += hitBoundary ? 1 : 0;
    if (gapMs >= 0.0) {
        ++gapSamples;
        gapTotalMs += gapMs;
        gapMaxMs = qMax(gapMaxMs, gapMs);
    }
    modelElapsedTotalMs += modelElapsedMs;
    modelElapsedMaxMs = qMax(modelElapsedMaxMs, modelElapsedMs);
    pendingMax = qMax(pendingMax, pendingNorm);
    targetDistMax = qMax(targetDistMax, targetDist);
    stepMax = qMax(stepMax, stepNorm);
    costTotalUs += costUs;
    costMaxUs = qMax(costMaxUs, costUs);
    lastOwnerKind = ownerKind;

    if (clock.elapsed() < 1000) {
        return;
    }

    const double denom = qMax<qint64>(1, samples);
    const double gapDenom = qMax<qint64>(1, gapSamples);
    appendTransportProbeLog(QStringLiteral("FREELOOK_TIMER_PROBE samples=%1 owner=%2 emitted=%3 boundary=%4 gapAvgMs=%5 gapMaxMs=%6 modelElapsedAvgMs=%7 modelElapsedMaxMs=%8 pendingMax=%9 targetDistMax=%10 stepMax=%11 costAvgUs=%12 costMaxUs=%13")
                                .arg(samples)
                                .arg(lastOwnerKind)
                                .arg(emittedSamples)
                                .arg(boundarySamples)
                                .arg(gapTotalMs / gapDenom, 0, 'f', 2)
                                .arg(gapMaxMs, 0, 'f', 2)
                                .arg(modelElapsedTotalMs / denom, 0, 'f', 2)
                                .arg(modelElapsedMaxMs, 0, 'f', 2)
                                .arg(pendingMax, 0, 'f', 6)
                                .arg(targetDistMax, 0, 'f', 6)
                                .arg(stepMax, 0, 'f', 6)
                                .arg(costTotalUs / denom, 0, 'f', 1)
                                .arg(costMaxUs));

    clock.restart();
    samples = 0;
    emittedSamples = 0;
    boundarySamples = 0;
    gapSamples = 0;
    gapTotalMs = 0.0;
    gapMaxMs = 0.0;
    modelElapsedTotalMs = 0.0;
    modelElapsedMaxMs = 0.0;
    pendingMax = 0.0;
    targetDistMax = 0.0;
    stepMax = 0.0;
    costTotalUs = 0;
    costMaxUs = 0;
}

enum class SteerIntentMode {
    SustainedHold = 0,
    MicroCorrection = 1,
    CommittedTurn = 2,
    PanicAlternation = 3,
};

struct SteerPostureField {
    qreal reachScale = 1.0;
    qreal pressureBias = 0.0;
    qreal majorScale = 1.0;
    qreal minorScale = 1.0;
    qreal orientationBias = 0.0;
    qreal rollMix = 1.0;
};

static int encodeSteerIntentMode(SteerIntentMode mode)
{
    return static_cast<int>(mode);
}

static SteerIntentMode decodeSteerIntentMode(int value)
{
    switch (value) {
        case 1:
            return SteerIntentMode::MicroCorrection;
        case 2:
            return SteerIntentMode::CommittedTurn;
        case 3:
            return SteerIntentMode::PanicAlternation;
        case 0:
        default:
            return SteerIntentMode::SustainedHold;
    }
}

static int soleActiveTouchSlot(const TouchRuntime::SlotState (&touchSlots)[MULTI_TOUCH_MAX_NUM])
{
    int activeSlot = -1;
    for (int i = 0; i < MULTI_TOUCH_MAX_NUM; ++i) {
        if (!touchSlots[i].hasPosition) {
            continue;
        }
        if (activeSlot >= 0) {
            return -1;
        }
        activeSlot = i;
    }
    return activeSlot;
}

static int wrapSequenceIndex(int index, int count)
{
    if (count <= 0) {
        return 0;
    }
    int normalized = index % count;
    if (normalized < 0) {
        normalized += count;
    }
    return normalized;
}

struct PreciseTouchPosition {
    QPoint whole;
    quint8 fracX = 0;
    quint8 fracY = 0;
};

static PreciseTouchPosition encodePreciseTouchPosition(const QPointF &point)
{
    const auto encodeAxis = [](qreal value, int *whole, quint8 *frac) {
        const qreal base = std::floor(value);
        qreal fracPart = value - base;
        if (fracPart < 0.0) {
            fracPart = 0.0;
        }

        int wholePart = static_cast<int>(base);
        int fracPart256 = qRound(fracPart * 256.0);
        if (fracPart256 >= 256) {
            ++wholePart;
            fracPart256 = 0;
        } else if (fracPart256 < 0) {
            fracPart256 = 0;
        }

        *whole = wholePart;
        *frac = static_cast<quint8>(fracPart256);
    };

    PreciseTouchPosition encoded;
    int wholeX = 0;
    int wholeY = 0;
    encodeAxis(point.x(), &wholeX, &encoded.fracX);
    encodeAxis(point.y(), &wholeY, &encoded.fracY);
    encoded.whole = QPoint(wholeX, wholeY);
    return encoded;
}

static QString normalizedToken(const char token[32])
{
    return QString::fromLatin1(token).trimmed().toLower();
}

static TouchRuntime::MotionProfile resolveMotionProfile(const KeyMap::TouchProfile *profile)
{
    if (!profile) {
        return TouchRuntime::TMP_NATURAL;
    }

    const QString token = normalizedToken(profile->motionProfile);
    if (token == QLatin1String("stable")) {
        return TouchRuntime::TMP_STABLE;
    }
    if (token == QLatin1String("responsive")) {
        return TouchRuntime::TMP_RESPONSIVE;
    }
    if (token == QLatin1String("custom")) {
        return TouchRuntime::TMP_CUSTOM;
    }
    return token.isEmpty() ? TouchRuntime::TMP_NATURAL : TouchRuntime::TMP_CUSTOM;
}

static bool applyOrientationModeToken(const KeyMap::TouchProfile *profile, TouchRuntime::SampleConfig *config)
{
    if (!profile || !config) {
        return false;
    }

    const QString token = normalizedToken(profile->orientationMode);
    if (token.isEmpty()) {
        return false;
    }

    if (token == QLatin1String("fixed")) {
        TouchRuntime::setOrientationMode(config, TouchRuntime::TOM_FIXED);
        return true;
    }
    if (token == QLatin1String("follow_motion")
        || token == QLatin1String("followmotion")
        || token == QLatin1String("velocity")) {
        TouchRuntime::setOrientationMode(config, TouchRuntime::TOM_FOLLOW_MOTION);
        return true;
    }
    if (token == QLatin1String("half_range")
        || token == QLatin1String("halfrange")) {
        TouchRuntime::setOrientationMode(config, TouchRuntime::TOM_HALF_RANGE);
        return true;
    }

    return false;
}

static TouchRuntime::SampleConfig buildTouchConfig(const KeyMap::TouchProfile *profile)
{
    const TouchRuntime::MotionProfile requestedProfile = resolveMotionProfile(profile);
    TouchRuntime::SampleConfig config = TouchRuntime::defaultConfig(requestedProfile);
    if (!profile) {
        return config;
    }

    const QString explicitMotionProfile = normalizedToken(profile->motionProfile);
    const bool preserveSemanticProfile = !explicitMotionProfile.isEmpty()
        && requestedProfile != TouchRuntime::TMP_CUSTOM;

    if (requestedProfile == TouchRuntime::TMP_CUSTOM && !normalizedToken(profile->motionProfile).isEmpty()) {
        config.motionProfile = TouchRuntime::TMP_CUSTOM;
    }

    bool customized = false;
    if (profile->sampleHz > 0.0) {
        config.sampleHz = static_cast<quint16>(qBound<qreal>(1.0, profile->sampleHz, 1000.0));
        customized = true;
    }
    if (profile->syncWindowMs > 0.0) {
        config.syncWindowMs = static_cast<quint16>(qBound<qreal>(0.0, profile->syncWindowMs, 1000.0));
        customized = true;
    }
    if (profile->releaseHoldMs > 0.0) {
        config.releaseHoldMs = static_cast<quint16>(qBound<qreal>(0.0, profile->releaseHoldMs, 1000.0));
        customized = true;
    }
    if (profile->smoothing > 0.0) {
        config.positionSmoothing = static_cast<float>(qBound<qreal>(0.0, profile->smoothing, 0.95));
        customized = true;
    }
    if (profile->moveThreshold > 0.0) {
        config.minMoveDistance = static_cast<float>(profile->moveThreshold);
        customized = true;
    }
    if (profile->velocityGain > 0.0) {
        config.velocityGain = static_cast<float>(profile->velocityGain);
        customized = true;
    }
    if (profile->pressureScale > 0.0) {
        TouchRuntime::setPressureScale(&config, static_cast<float>(profile->pressureScale));
        customized = true;
    }
    if (profile->majorDefault > 0 || profile->minorDefault > 0) {
        TouchRuntime::setDefaultContactProfile(&config,
                                               static_cast<quint16>(qMax(0, profile->majorDefault)),
                                               static_cast<quint16>(qMax(0, profile->minorDefault)));
        customized = true;
    }
    if (applyOrientationModeToken(profile, &config)) {
        customized = true;
    }
    if (customized) {
        config.motionProfile = preserveSemanticProfile ? requestedProfile : TouchRuntime::TMP_CUSTOM;
    }
    return config;
}

static TouchRuntime::SampleConfig buildSinglePointTapConfig(const KeyMap::DelayClickNode::TouchTapParams &touch)
{
    TouchRuntime::SampleConfig config = buildTouchConfig(&touch.profile);
    config.sampleHz = qMax<quint16>(config.sampleHz, kSinglePointSampleHzFloor);
    config.releaseHoldMs = kSinglePointReleaseMs;
    config.gestureKind = TouchRuntime::TGK_SINGLE_POINT_TAP;
    config.richTouchFlags = static_cast<quint8>(TouchRuntime::RTF_DIRECT_SPATIAL
                                                | TouchRuntime::RTF_RAW_CONTACT
                                                | TouchRuntime::RTF_TRANSPORT_ONLY);
    config.rawContact = true;
    return config;
}

static TouchRuntime::SampleConfig buildMultiPointTapConfig(const KeyMap::DelayClickNode::TouchTapParams &touch)
{
    TouchRuntime::SampleConfig config = buildTouchConfig(&touch.profile);
    config.sampleHz = qMax<quint16>(config.sampleHz, kSinglePointSampleHzFloor);
    config.releaseHoldMs = kSinglePointReleaseMs;
    config.gestureKind = TouchRuntime::TGK_MULTI_POINT_TAP;
    config.richTouchFlags = static_cast<quint8>(TouchRuntime::RTF_DIRECT_SPATIAL
                                                | TouchRuntime::RTF_RAW_CONTACT
                                                | TouchRuntime::RTF_TRANSPORT_ONLY);
    config.rawContact = true;
    return config;
}

static TouchRuntime::SampleConfig buildDirectSpatialConfig(const TouchRuntime::SampleConfig &baseConfig,
                                                           quint8 gestureKind,
                                                           quint16 defaultHz,
                                                           quint16 minHz,
                                                           quint16 maxHz)
{
    TouchRuntime::SampleConfig config = baseConfig;
    const quint16 requestedHz = config.sampleHz ? config.sampleHz : defaultHz;
    config.sampleHz = qBound(minHz, requestedHz, maxHz);
    config.positionSmoothing = 0.0f;
    config.minMoveDistance = qMin<float>(config.minMoveDistance, 0.02f);
    config.gestureKind = gestureKind;
    config.richTouchFlags = static_cast<quint8>(TouchRuntime::RTF_DIRECT_SPATIAL
                                                | TouchRuntime::RTF_RAW_CONTACT
                                                | TouchRuntime::RTF_TRANSPORT_ONLY);
    config.rawContact = true;
    return config;
}

static TouchRuntime::SampleConfig buildSteerDirectConfig(const TouchRuntime::SampleConfig &baseConfig)
{
    return buildDirectSpatialConfig(baseConfig,
                                    TouchRuntime::TGK_STEER_WHEEL,
                                    static_cast<quint16>(kHighCadenceDefaultSampleHz),
                                    static_cast<quint16>(kHighCadenceMinSampleHz),
                                    static_cast<quint16>(kHighCadenceMaxSampleHz));
}

static int steerEmitIntervalMs(const TouchRuntime::SampleConfig &config)
{
    const qreal sampleHz = qBound<qreal>(kHighCadenceMinSampleHz,
                                         config.sampleHz ? config.sampleHz : kHighCadenceDefaultSampleHz,
                                         kHighCadenceMaxSampleHz);
    return qMax(1, qRound(1000.0 / sampleHz));
}

static TapModel::TapStyle buildTapStyle(const TouchRuntime::SampleConfig &config,
                                        const KeyMap::DelayClickNode::TouchTapParams &touch)
{
    TapModel::TapStyle style;
    switch (config.motionProfile) {
        case TouchRuntime::TMP_STABLE:
            style.timingVariance = 0.72;
            style.impactBoost = 0.88;
            style.holdSagGain = 0.72;
            style.holdTremorGain = 0.64;
            style.releaseSoftness = 1.10;
            style.driftGain = 0.72;
            style.fineTremorGain = 0.60;
            style.recoilGain = 0.74;
            break;
        case TouchRuntime::TMP_RESPONSIVE:
            style.timingVariance = 1.12;
            style.impactBoost = 1.14;
            style.holdSagGain = 1.08;
            style.holdTremorGain = 1.04;
            style.releaseSoftness = 0.92;
            style.driftGain = 0.94;
            style.fineTremorGain = 0.96;
            style.recoilGain = 1.06;
            break;
        case TouchRuntime::TMP_CUSTOM:
        case TouchRuntime::TMP_NATURAL:
        default:
            style.timingVariance = 0.94;
            style.impactBoost = 1.0;
            style.holdSagGain = 0.92;
            style.holdTremorGain = 0.88;
            style.releaseSoftness = 1.0;
            style.driftGain = 0.86;
            style.fineTremorGain = 0.82;
            style.recoilGain = 0.92;
            break;
    }

    if (config.orientationMode == TouchRuntime::TOM_FIXED) {
        style.driftGain *= 0.82;
        style.fineTremorGain *= 0.86;
        style.recoilGain *= 0.84;
        style.releaseSoftness *= 1.08;
    } else if (config.orientationMode == TouchRuntime::TOM_FOLLOW_MOTION) {
        style.driftGain *= 1.08;
        style.fineTremorGain *= 1.06;
        style.recoilGain *= 1.04;
    }

    if (touch.holdMs >= 36.0) {
        style.holdSagGain *= 0.88;
        style.releaseSoftness *= 1.06;
    }
    if (touch.peak >= 0.94) {
        style.impactBoost *= 1.05;
    }

    return style;
}

static bool nearlyEqual(qreal left, qreal right, qreal epsilon = 0.0001)
{
    return qAbs(left - right) <= epsilon;
}

static KeyMap::DelayClickNode::TouchTapParams deriveMultiTapTouch(const KeyMap::DelayClickNode::TouchTapParams &base,
                                                                  const KeyMap::DelayClickNode::TouchTapParams &sharedTouch,
                                                                  int tapIndex,
                                                                  int tapCount)
{
    KeyMap::DelayClickNode::TouchTapParams derived = base;
    if (tapIndex <= 0 || tapCount <= 1) {
        return derived;
    }

    const qreal repeatBias = qBound<qreal>(0.0, static_cast<qreal>(tapIndex) / qMax(1, tapCount - 1), 1.0);
    const qreal sequenceBias = qBound<qreal>(0.0, (static_cast<qreal>(tapCount) - 1.0) / 3.0, 1.0);
    const qreal pressureDrop = 0.05 + repeatBias * (0.05 + sequenceBias * 0.02);
    const qreal sizeDrop = 0.03 + repeatBias * (0.03 + sequenceBias * 0.015);
    const qreal holdDrop = 0.10 + repeatBias * (0.12 + sequenceBias * 0.05);
    const qreal peakDrop = 0.015 + repeatBias * (0.025 + sequenceBias * 0.01);
    const qreal jitterDrop = 0.02 + repeatBias * 0.05;
    const qreal lateTapBias = repeatBias * repeatBias;
    const qreal releaseDrop = 0.05 + repeatBias * 0.05 + lateTapBias * (0.03 + sequenceBias * 0.02);
    const qreal upTailDrop = 0.03 + repeatBias * 0.04 + lateTapBias * (0.05 + sequenceBias * 0.02);
    const qreal riseDrop = 0.035 + repeatBias * (0.05 + sequenceBias * 0.02) + lateTapBias * 0.01;

    if (base.profile.majorDefault > 0 && base.profile.majorDefault == sharedTouch.profile.majorDefault) {
        derived.profile.majorDefault = qMax(1, qRound(base.profile.majorDefault * (1.0 - sizeDrop)));
    }
    if (base.profile.minorDefault > 0 && base.profile.minorDefault == sharedTouch.profile.minorDefault) {
        derived.profile.minorDefault = qMax(1, qRound(base.profile.minorDefault * (1.0 - (sizeDrop + 0.01))));
    }
    if (nearlyEqual(base.downPressure, sharedTouch.downPressure, 0.0005)) {
        derived.downPressure = static_cast<float>(qBound<qreal>(0.04, base.downPressure * (1.0 - pressureDrop), 1.0));
    }
    if (nearlyEqual(base.peak, sharedTouch.peak, 0.0005)) {
        derived.peak = qBound<qreal>(0.35, base.peak - peakDrop, 1.0);
    }
    if (nearlyEqual(base.holdMs, sharedTouch.holdMs, 0.001)) {
        derived.holdMs = qMax<qreal>(12.0, base.holdMs * (1.0 - holdDrop));
    }
    if (nearlyEqual(base.riseMs, sharedTouch.riseMs, 0.001)) {
        derived.riseMs = qMax<qreal>(10.0, base.riseMs * (1.0 - riseDrop));
    }
    if (nearlyEqual(base.fallMs, sharedTouch.fallMs, 0.001)) {
        derived.fallMs = qMax<qreal>(13.0, base.fallMs * (1.0 - releaseDrop * 0.68));
    }
    if (nearlyEqual(base.upPressure, sharedTouch.upPressure, 0.0005)) {
        derived.upPressure = static_cast<float>(qBound<qreal>(0.0085, base.upPressure * (1.0 - upTailDrop), 1.0));
    }
    if (nearlyEqual(base.jitterAmp, sharedTouch.jitterAmp, 0.0005)) {
        derived.jitterAmp = qMax<qreal>(0.002, base.jitterAmp * (1.0 - jitterDrop));
    }
    return derived;
}

static KeyMap::DelayClickNode::TouchTapParams buildTransientMultiTapTouch(
    const KeyMap::DelayClickNode::TouchTapParams &base)
{
    KeyMap::DelayClickNode::TouchTapParams touch = base;
    touch.holdMs = 0.0;
    touch.onsetMs = qMax<qreal>(8.0, touch.onsetMs);
    touch.riseMs = qMax<qreal>(10.0, touch.riseMs);
    touch.fallMs = qMax<qreal>(12.0, touch.fallMs);
    return touch;
}

static float boundedPressure(float pressure, AndroidMotioneventAction action)
{
    if (pressure >= 0.0f) {
        return qBound(0.0f, pressure, 1.0f);
    }
    return action == AMOTION_EVENT_ACTION_DOWN ? 1.0f : 0.0f;
}

static qreal clampUnit(qreal value)
{
    return qBound<qreal>(0.0, value, 1.0);
}

static qreal steerReadoutLoad(qreal load)
{
    return qLn(1.0 + qMax<qreal>(0.0, load));
}

static qreal steerReadoutSizeLoadGain(qreal load)
{
    return 1.0 + qBound<qreal>(0.0, 0.22 * steerReadoutLoad(load), 0.68);
}

static qreal smoothStep01(qreal t)
{
    const qreal x = clampUnit(t);
    return x * x * (3.0 - 2.0 * x);
}

static qreal easeInOutSine(qreal t)
{
    return 0.5 - qCos(M_PI * clampUnit(t)) * 0.5;
}

static qreal gaussianPulse(qreal value, qreal center, qreal width)
{
    if (width <= 0.0) {
        return 0.0;
    }
    const qreal normalized = (value - center) / width;
    return qExp(-0.5 * normalized * normalized);
}

static quint32 mixStrokeSeed(quint32 seed, quint32 value)
{
    seed ^= value + 0x9e3779b9u + (seed << 6) + (seed >> 2);
    return seed;
}

static quint32 buildStrokeSeed(const QPointF &start, const QPointF &end,
                               quint32 lowestTimer, quint32 highestTimer)
{
    quint32 seed = 0x811c9dc5u;
    seed = mixStrokeSeed(seed, static_cast<quint32>(qRound64(start.x() * 1000000.0)));
    seed = mixStrokeSeed(seed, static_cast<quint32>(qRound64(start.y() * 1000000.0)));
    seed = mixStrokeSeed(seed, static_cast<quint32>(qRound64(end.x() * 1000000.0)));
    seed = mixStrokeSeed(seed, static_cast<quint32>(qRound64(end.y() * 1000000.0)));
    seed = mixStrokeSeed(seed, lowestTimer);
    seed = mixStrokeSeed(seed, highestTimer);
    return seed ? seed : 0xA341316Cu;
}

static quint32 buildTouchNoiseSeed(int id, const QPointF &pos, quint64 currentUs)
{
    quint32 seed = 0xC2B2AE35u;
    seed = mixStrokeSeed(seed, static_cast<quint32>(id));
    seed = mixStrokeSeed(seed, static_cast<quint32>(qRound64(pos.x() * 1000000.0)));
    seed = mixStrokeSeed(seed, static_cast<quint32>(qRound64(pos.y() * 1000000.0)));
    seed = mixStrokeSeed(seed, static_cast<quint32>(currentUs & 0xffffffffu));
    return seed ? seed : 0x27D4EB2Fu;
}

static qreal configResponsivenessBias(const TouchRuntime::SampleConfig &config)
{
    qreal bias = qBound<qreal>(0.0, (config.velocityGain - 1.0f) / 0.45f, 1.0);
    bias += qBound<qreal>(0.0, (static_cast<qreal>(config.sampleHz) - 120.0) / 220.0, 1.0) * 0.45;
    if (config.orientationMode == TouchRuntime::TOM_FOLLOW_MOTION) {
        bias += 0.30;
    }
    if (config.motionProfile == TouchRuntime::TMP_RESPONSIVE) {
        bias += 0.22;
    }
    if (config.pressureScale < 1.0f) {
        bias += qBound<qreal>(0.0, (1.0f - config.pressureScale) / 0.28f, 1.0) * 0.25;
    }
    return clampUnit(bias / 2.0);
}

static qreal configAnchorBias(const TouchRuntime::SampleConfig &config)
{
    qreal bias = qBound<qreal>(0.0, (1.05 - config.minMoveDistance) / 0.85, 1.0) * 0.42;
    bias += qBound<qreal>(0.0, (0.24 - config.positionSmoothing) / 0.24, 1.0) * 0.16;
    if (config.orientationMode != TouchRuntime::TOM_FOLLOW_MOTION) {
        bias += 0.24;
    }
    if (config.motionProfile == TouchRuntime::TMP_STABLE) {
        bias += 0.24;
    }
    if (config.pressureScale > 0.95f) {
        bias += qBound<qreal>(0.0, (config.pressureScale - 0.95f) / 0.25f, 1.0) * 0.26;
    }
    return clampUnit(bias);
}

static qreal configLookBias(const TouchRuntime::SampleConfig &config)
{
    if (config.orientationMode != TouchRuntime::TOM_FOLLOW_MOTION) {
        return 0.0;
    }

    qreal bias = configResponsivenessBias(config) * 0.68;
    bias += qBound<qreal>(0.0, (1.0f - config.pressureScale) / 0.25f, 1.0) * 0.32;
    bias += qBound<qreal>(0.0, (config.minMoveDistance - 0.80f) / 0.55f, 1.0) * 0.18;
    return clampUnit(bias);
}

static qreal harmonicNoise(quint32 seed, qreal progress, qreal amplitude, qreal phaseOffset = 0.0)
{
    if (amplitude <= 0.0) {
        return 0.0;
    }

    const qreal basePhase = ((seed & 0xffffu) / 65535.0) * kTau + phaseOffset;
    const qreal frequency = 1.15 + (((seed >> 16) & 0xffu) / 255.0) * 1.35;
    const qreal angle = basePhase + progress * kTau * frequency;
    const qreal wobble = qSin(angle) * 0.72 + qSin(angle * 1.79 + 0.61) * 0.28;
    return wobble * amplitude;
}

static qreal sampleNoise(quint32 seed, quint32 sampleIndex, qreal amplitude, qreal phaseOffset = 0.0)
{
    return harmonicNoise(seed, static_cast<qreal>(sampleIndex) * 0.137, amplitude, phaseOffset);
}

static QPointF normalizedTangent(const QPointF &start, const QPointF &end)
{
    const qreal distance = QLineF(start, end).length();
    if (distance <= 0.0) {
        return QPointF(1.0, 0.0);
    }

    return QPointF((end.x() - start.x()) / distance, (end.y() - start.y()) / distance);
}

static QPointF perpendicular(const QPointF &tangent)
{
    return QPointF(-tangent.y(), tangent.x());
}

enum class SteerTransientKind {
    None = 0,
    Engage = 1,
    Regrip = 2,
    MicroCorrection = 3,
    PanicAlternation = 4,
};

static QPointF pointFromAngle(qreal angle);
static qreal wrapRadians(qreal angle);
static QPointF normalizedPixelOffset(const QPointF &pixelOffset, const QSize &basisSize);
static qreal steerSeedUnit(quint32 seed, quint32 salt);
static float buildContinuousMovePressure(const QPointF &distanceRaw,
                                         const QSize &showSize,
                                         const KeyMap::TouchDragParams &touch,
                                         const TouchRuntime::SampleConfig &config);
static qreal leakyIntegrator(qreal integral, qreal error, qreal h, qreal leak, qreal maxAbs);

static bool shouldRememberPreferredTouchSlot(int key)
{
    return key > 0;
}

static bool singlePointDebugEnabled()
{
    if (!qsc::diagnostics::systemLogEnabled()) {
        return false;
    }
    static const bool enabled = []() {
        const QByteArray raw = qgetenv("QTSCRCPY_SINGLE_POINT_DEBUG");
        if (raw.isEmpty()) {
            return false;
        }
        const QString value = QString::fromLatin1(raw).trimmed().toLower();
        return !(value.isEmpty() || value == QLatin1String("0") || value == QLatin1String("false"));
    }();
    return enabled;
}

static QString singlePointTraceFilePath()
{
    if (!qsc::diagnostics::systemLogEnabled()) {
        return QString();
    }
    static const QString path = QString::fromLocal8Bit(qgetenv("QTSCRCPY_SINGLE_POINT_TRACE_FILE")).trimmed();
    return path;
}

static void appendSinglePointTrace(const QString &message)
{
    const QString path = singlePointTraceFilePath();
    if (path.isEmpty()) {
        return;
    }

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        return;
    }

    const QByteArray line = QStringLiteral("[%1] %2\n")
                                .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs), message)
                                .toUtf8();
    file.write(line);
    file.close();
}

static QSize effectiveSteerBasisSize(const QSize &frameSize, const QSize &showSize)
{
    return frameSize.isValid() ? frameSize : showSize;
}

static qreal steerBasisRadiusPx(const QSize &basisSize)
{
    return qMax<qreal>(1.0, qMin(basisSize.width(), basisSize.height()));
}

static qreal steerTargetRadiusLoPx(const KeyMap::KeyMapNode &node, const QSize &basisSize)
{
    const qreal radiusFactor = qBound<qreal>(0.01,
                                             node.data.steerWheel.radiusMin > 0.0
                                                 ? node.data.steerWheel.radiusMin
                                                 : kSteerTargetRadiusMinFactorDefault,
                                             1.0);
    return steerBasisRadiusPx(basisSize) * radiusFactor;
}

static qreal steerTargetRadiusHiPx(const KeyMap::KeyMapNode &node, const QSize &basisSize)
{
    const qreal radiusLoPx = steerTargetRadiusLoPx(node, basisSize);
    const qreal radiusLoFactor = qBound<qreal>(0.01,
                                               node.data.steerWheel.radiusMin > 0.0
                                                   ? node.data.steerWheel.radiusMin
                                                   : kSteerTargetRadiusMinFactorDefault,
                                               1.0);
    const qreal radiusFactor = qBound<qreal>(radiusLoFactor,
                                             node.data.steerWheel.radiusMax >= node.data.steerWheel.radiusMin
                                                 ? node.data.steerWheel.radiusMax
                                                 : kSteerTargetRadiusMaxFactorDefault,
                                             1.0);
    return qMax(radiusLoPx, steerBasisRadiusPx(basisSize) * radiusFactor);
}

static qreal steerRepresentativeRadiusPx(const KeyMap::KeyMapNode &node, const QSize &basisSize)
{
    return 0.5 * (steerTargetRadiusLoPx(node, basisSize) + steerTargetRadiusHiPx(node, basisSize));
}

static QPointF steerOffsetToLocal(const QPointF &offset, const QSize &basisSize)
{
    const qreal radiusPx = steerBasisRadiusPx(basisSize);
    return QPointF(offset.x() * radiusPx, offset.y() * radiusPx);
}

static QPointF steerLocalToNormalized(const QPointF &local, const QSize &basisSize)
{
    if (!basisSize.isValid()) {
        return QPointF();
    }

    return QPointF(local.x() / qMax(1, basisSize.width()),
                   local.y() / qMax(1, basisSize.height()));
}

static QPointF normalizeSteerInputToCircle(const QPointF &offset, const QSize &basisSize)
{
    if (!basisSize.isValid()) {
        return offset;
    }

    const QPointF local = steerOffsetToLocal(offset, basisSize);
    const qreal length = QLineF(QPointF(), local).length();
    if (length <= 0.0) {
        return QPointF();
    }

    const qreal maxComponent = qMax(qAbs(local.x()), qAbs(local.y()));
    if (maxComponent <= 0.0) {
        return QPointF();
    }

    return local * (maxComponent / length);
}

static qreal offsetLengthInPixels(const QPointF &offset, const QSize &basisSize)
{
    if (!basisSize.isValid()) {
        return QLineF(QPointF(), offset).length();
    }

    return QLineF(QPointF(), steerOffsetToLocal(offset, basisSize)).length();
}

static QPointF scaleOffsetToPixelRadius(const QPointF &offset, qreal radiusPx, const QSize &basisSize)
{
    if (!basisSize.isValid()) {
        return offset;
    }

    const QPointF local = steerOffsetToLocal(offset, basisSize);
    const qreal length = QLineF(QPointF(), local).length();
    if (length <= 0.0 || radiusPx <= 0.0) {
        return QPointF();
    }

    return steerLocalToNormalized(local * (radiusPx / length), basisSize);
}

static QPointF rotateOffsetByAngle(const QPointF &offset, qreal angle, const QSize &basisSize)
{
    if (!basisSize.isValid()) {
        return offset;
    }

    const QPointF local = steerOffsetToLocal(offset, basisSize);
    const qreal rotatedX = local.x() * qCos(angle) - local.y() * qSin(angle);
    const qreal rotatedY = local.x() * qSin(angle) + local.y() * qCos(angle);
    return steerLocalToNormalized(QPointF(rotatedX, rotatedY), basisSize);
}

static QPointF clampUnitPoint(const QPointF &point)
{
    return QPointF(qBound<qreal>(0.0, point.x(), 1.0),
                   qBound<qreal>(0.0, point.y(), 1.0));
}

static qreal pointNormSq(const QPointF &point)
{
    return point.x() * point.x() + point.y() * point.y();
}

static qreal pointNorm(const QPointF &point)
{
    return qSqrt(pointNormSq(point));
}

static QPointF unitPoint(const QPointF &point, const QPointF &fallback = QPointF(1.0, 0.0))
{
    const qreal length = pointNorm(point);
    if (length < 1e-8) {
        return fallback;
    }
    return point / length;
}

static QPointF clampPointNorm(const QPointF &point, qreal maxLength)
{
    const qreal length = pointNorm(point);
    if (length <= qMax<qreal>(0.0, maxLength) || length < 1e-8) {
        return point;
    }
    return point * (maxLength / length);
}

static qreal pointCross(const QPointF &a, const QPointF &b)
{
    return a.x() * b.y() - a.y() * b.x();
}

static QPointF projectPointToDisk(const QPointF &point, qreal radius)
{
    const qreal length = pointNorm(point);
    if (length <= radius || length < 1e-8) {
        return point;
    }
    return point * (radius / length);
}

static QPointF projectPointToAnnulus(const QPointF &point, qreal radiusMin, qreal radiusMax)
{
    const qreal hi = qMax<qreal>(0.0, radiusMax);
    const qreal lo = qBound<qreal>(0.0, radiusMin, hi);
    const qreal length = pointNorm(point);
    if (length < 1e-8) {
        return lo > 0.0 ? QPointF(lo, 0.0) : point;
    }
    if (length > hi) {
        return point * (hi / length);
    }
    if (length < lo) {
        return point * (lo / length);
    }
    return point;
}

static QPointF polarToLocalPoint(qreal radius, qreal theta)
{
    return QPointF(radius * qCos(theta), radius * qSin(theta));
}

static void exactDecayCoefficients(qreal h, qreal damping, qreal *lambda, qreal *phi, qreal *nu)
{
    if (!lambda || !phi || !nu) {
        return;
    }

    if (damping > 0.0) {
        *lambda = qExp(-damping * h);
        *phi = (1.0 - *lambda) / damping;
        *nu = (h - *phi) / damping;
        return;
    }

    *lambda = 1.0;
    *phi = h;
    *nu = 0.5 * h * h;
}

static QPointF steerDiskToNormalized(const QPointF &diskPoint, const QSize &basisSize)
{
    return steerLocalToNormalized(diskPoint * steerBasisRadiusPx(basisSize), basisSize);
}

static SteerPostureField sampleSteerPostureField(const SteerHumanStyle &style,
                                                 const QPointF &direction,
                                                 qreal fastLoad,
                                                 qreal slowLoad,
                                                 qreal combatFactor);

static QPointF steerThumbRollOffset(const QPointF &offset,
                                    const QSize &basisSize,
                                    qreal anchorBias)
{
    if (!basisSize.isValid()) {
        return QPointF();
    }

    const QPointF local = steerOffsetToLocal(offset, basisSize);
    const qreal dx = local.x();
    const qreal dy = local.y();
    const qreal length = qSqrt(dx * dx + dy * dy);
    if (length <= 0.0) {
        return QPointF();
    }

    const QPointF direction(dx / length, dy / length);
    const qreal basisShortEdge = steerBasisRadiusPx(basisSize);
    const qreal inwardBiasPx = basisShortEdge * (0.020 + anchorBias * 0.008) * (0.26 + (1.0 - qAbs(direction.x())) * 0.74);
    const qreal upwardBiasPx = basisShortEdge * (0.010 + anchorBias * 0.004)
        * qMax<qreal>(0.0, direction.x()) * (0.35 + (1.0 - qAbs(direction.y())) * 0.65);
    const qreal leftCurlPx = basisShortEdge * (0.005 + anchorBias * 0.003)
        * qMax<qreal>(0.0, -direction.x()) * (0.30 + (1.0 - qAbs(direction.y())) * 0.70);

    return steerLocalToNormalized(QPointF(inwardBiasPx, -upwardBiasPx + leftCurlPx), basisSize);
}

static qreal sampleSteerAngleGaussianJitterRad(quint32 sessionSeed,
                                               quint32 targetSerial,
                                               qreal baseAngle)
{
    // 80% of samples within +/-5 deg for a zero-mean normal distribution.
    constexpr qreal kSteerAngleStdDevDeg = 5.0 / 1.2815515655446004;
    const quint32 angleKey = static_cast<quint32>(qRound((wrapRadians(baseAngle) + M_PI) * 1000.0));
    const quint32 salt0 = 0x6E624EB7u
        ^ (targetSerial * 0x9E3779B9u)
        ^ (angleKey * 0x45D9F3Bu);
    const quint32 salt1 = salt0 ^ 0xA511E9B3u;
    const qreal u1 = qBound<qreal>(1e-6, steerSeedUnit(sessionSeed, salt0), 1.0 - 1e-6);
    const qreal u2 = qBound<qreal>(1e-6, steerSeedUnit(sessionSeed, salt1), 1.0 - 1e-6);
    const qreal z0 = qSqrt(-2.0 * qLn(u1)) * qCos(kTau * u2);
    return z0 * qDegreesToRadians(kSteerAngleStdDevDeg);
}

static qreal sampleSteerRadiusBandPhase(quint32 sessionSeed,
                                        quint32 targetSerial,
                                        qreal baseAngle,
                                        qreal fastLoad)
{
    const quint32 angleKey = static_cast<quint32>(qRound((wrapRadians(baseAngle) + M_PI) * 1000.0));
    qreal serialPhase = static_cast<qreal>(targetSerial) * 0.6180339887498949;
    serialPhase -= qFloor(serialPhase);

    qreal mixedPhase = steerSeedUnit(sessionSeed, 0x5315A4D3u ^ angleKey ^ 0x7F4A7C15u) * 0.42
        + serialPhase * 0.58
        + qBound<qreal>(0.0, fastLoad, 1.0) * 0.137;
    mixedPhase -= qFloor(mixedPhase);

    const qreal jitter = (steerSeedUnit(sessionSeed,
        0x165667B1u ^ (targetSerial * 0x27D4EB2Du) ^ angleKey) * 2.0 - 1.0) * 0.10;
    return qBound<qreal>(0.0, mixedPhase + jitter, 1.0);
}

static SteerPolarGoal buildSteerPolarGoal(const KeyMap::KeyMapNode &node,
                                          const QPointF &offset,
                                          const QSize &basisSize,
                                          const TouchRuntime::SampleConfig &touchConfig,
                                          const SteerHumanStyle &style,
                                          quint32 sessionSeed,
                                          quint32 targetSerial,
                                          qreal fastLoad,
                                          qreal slowLoad,
                                          qreal combatFactor)
{
    SteerPolarGoal goal;
    if (offset.isNull()) {
        return goal;
    }

    const qreal basisShortEdge = steerBasisRadiusPx(basisSize);
    const QPointF localIntent = normalizeSteerInputToCircle(offset, basisSize);
    const qreal anchorBias = configAnchorBias(touchConfig);
    const qreal length = QLineF(QPointF(), localIntent).length();
    const QPointF direction = length > 0.0 ? QPointF(localIntent.x() / length, localIntent.y() / length) : QPointF();
    const QPointF postureAxis = pointFromAngle(style.mountAngleRad);
    const qreal postureProjection = QPointF::dotProduct(direction, postureAxis);
    const qreal postureOrtho = QPointF::dotProduct(direction, perpendicular(postureAxis));
    const qreal baseAngle = qAtan2(direction.y(), direction.x());
    const QPointF tangentialUnit = perpendicular(pointFromAngle(baseAngle));
    const QPointF thumbRollOffset = steerThumbRollOffset(offset, basisSize, anchorBias)
        * style.thumbRollBias;
    const QPointF mountOffset = normalizedPixelOffset(postureAxis * style.mountOffsetPx * (0.92 + slowLoad * 0.14),
                                                      basisSize);
    const QPointF localBias = steerOffsetToLocal(thumbRollOffset * 0.18 + mountOffset * 0.14, basisSize);
    const qreal thetaReferenceRadiusPx = qMax<qreal>(basisShortEdge * 0.32, 1.0);
    goal.thetaBias = qBound<qreal>(-0.14,
        QPointF::dotProduct(localBias, tangentialUnit) / thetaReferenceRadiusPx
            + postureProjection * 0.020
            - postureOrtho * 0.006
            + combatFactor * 0.008 * (direction.x() >= 0.0 ? 1.0 : -1.0),
        0.14);
    goal.radiusBiasPx = 0.0;

    const qreal randomRadiusLoPx = steerTargetRadiusLoPx(node, basisSize);
    const qreal randomRadiusHiPx = steerTargetRadiusHiPx(node, basisSize);
    const qreal radiusPhase = sampleSteerRadiusBandPhase(sessionSeed,
                                                         targetSerial,
                                                         baseAngle,
                                                         fastLoad);
    const qreal randomRadiusPx = randomRadiusLoPx
        + (randomRadiusHiPx - randomRadiusLoPx) * radiusPhase;
    const qreal angleJitter = sampleSteerAngleGaussianJitterRad(sessionSeed, targetSerial, baseAngle);

    goal.thetaTarget = wrapRadians(baseAngle + angleJitter + goal.thetaBias);
    goal.radiusBiasPx = randomRadiusPx - 0.5 * (randomRadiusLoPx + randomRadiusHiPx);
    goal.radiusTargetPx = qBound<qreal>(randomRadiusLoPx, randomRadiusPx, randomRadiusHiPx);
    return goal;
}

static qreal wrapPiDelta(qreal angle)
{
    while (angle <= -0.5 * M_PI) {
        angle += M_PI;
    }
    while (angle > 0.5 * M_PI) {
        angle -= M_PI;
    }
    return angle;
}

static qreal steerSigmoid(qreal value)
{
    return 1.0 / (1.0 + qExp(-value));
}

static qreal expLerp(qreal current, qreal target, qreal h, qreal timeConstant)
{
    if (timeConstant <= 0.0) {
        return target;
    }
    const qreal lambda = qExp(-h / timeConstant);
    return lambda * current + (1.0 - lambda) * target;
}

static QPointF expLerpPoint(const QPointF &current,
                            const QPointF &target,
                            qreal h,
                            qreal timeConstant)
{
    return QPointF(expLerp(current.x(), target.x(), h, timeConstant),
                   expLerp(current.y(), target.y(), h, timeConstant));
}

static qreal expLerpWrapped(qreal current, qreal target, qreal h, qreal timeConstant)
{
    if (timeConstant <= 0.0) {
        return wrapRadians(target);
    }
    const qreal blend = 1.0 - qExp(-h / timeConstant);
    return wrapRadians(current + wrapRadians(target - current) * blend);
}

static qreal freeLookAlpha(qreal timeConstant, qreal h)
{
    if (timeConstant <= 0.0) {
        return 0.0;
    }
    const qreal denom = timeConstant + qMax<qreal>(0.0, h);
    if (denom <= 1e-8) {
        return 0.0;
    }
    return qBound<qreal>(0.0, timeConstant / denom, 1.0);
}

static qreal freeLookBaseNormalLoad(const FreeLookContinuousParams &params)
{
    return qBound<qreal>(params.n_min, params.n_b, params.n_max);
}

static qreal freeLookBaseArea(const FreeLookContinuousParams &params, qreal normalLoad)
{
    return qBound<qreal>(params.A_min,
                         params.A0 + params.a_n * normalLoad,
                         params.A_max);
}

static quint64 freeLookNominalIntervalUs(const FreeLookContinuousParams &params)
{
    return static_cast<quint64>(qMax<qreal>(1000.0, qRound64(qMax(params.eps_h, params.h_nom) * 1000000.0)));
}

static QScreen *currentCursorScreen()
{
    if (QScreen *screen = QGuiApplication::screenAt(QCursor::pos())) {
        return screen;
    }
    return QGuiApplication::primaryScreen();
}

static qreal fallbackLogicalDpiX()
{
    if (QScreen *screen = currentCursorScreen()) {
        return qMax<qreal>(1.0, screen->logicalDotsPerInchX());
    }
    return 96.0;
}

static qreal fallbackLogicalDpiY()
{
    if (QScreen *screen = currentCursorScreen()) {
        return qMax<qreal>(1.0, screen->logicalDotsPerInchY());
    }
    return 96.0;
}

static qreal normalizeMouseMoveSensitivityAxis(qreal configured, int basisPx)
{
    const qreal value = qMax<qreal>(0.0, configured);
    if (value <= 0.02) {
        return value;
    }

    return value / qMax<qreal>(1.0, static_cast<qreal>(qMax(1, basisPx)));
}

static QSize envNativeDeviceBasisSize(const QSize &frameSize)
{
    bool widthOk = false;
    bool heightOk = false;
    const int width = qEnvironmentVariableIntValue("QTSCRCPY_DEVICE_NATIVE_WIDTH_PX", &widthOk);
    const int height = qEnvironmentVariableIntValue("QTSCRCPY_DEVICE_NATIVE_HEIGHT_PX", &heightOk);
    if (!widthOk || !heightOk || width <= 0 || height <= 0) {
        return QSize();
    }

    if (!frameSize.isValid()) {
        return QSize(width, height);
    }

    const int longSide = qMax(width, height);
    const int shortSide = qMin(width, height);
    return frameSize.width() >= frameSize.height()
        ? QSize(longSide, shortSide)
        : QSize(shortSide, longSide);
}

static QSize mouseMoveSensitivityBasisSize(const QSize &explicitBasisSize,
                                           const QSize &frameSize,
                                           const QSize &showSize)
{
    if (explicitBasisSize.isValid()) {
        return explicitBasisSize;
    }
    const QSize nativeSize = envNativeDeviceBasisSize(frameSize);
    if (nativeSize.isValid()) {
        return nativeSize;
    }
    if (frameSize.isValid()) {
        return frameSize;
    }
    return showSize;
}

static QPointF effectiveMouseMoveSensitivity(const QPointF &configured,
                                             const QSize &explicitBasisSize,
                                             const QSize &frameSize,
                                             const QSize &showSize,
                                             bool autoEnabled,
                                             qreal mouseDpi,
                                             qreal desktopDpiX,
                                             qreal desktopDpiY)
{
    const QSize basisSize = mouseMoveSensitivityBasisSize(explicitBasisSize, frameSize, showSize);
    const int basisWidth = qMax(1, basisSize.width());
    const int basisHeight = qMax(1, basisSize.height());
    if (autoEnabled && mouseDpi > 0.0) {
        const qreal resolvedDesktopDpiX = desktopDpiX > 0.0 ? desktopDpiX : fallbackLogicalDpiX();
        const qreal resolvedDesktopDpiY = desktopDpiY > 0.0 ? desktopDpiY : fallbackLogicalDpiY();
        return QPointF(resolvedDesktopDpiX / (mouseDpi * qMax<qreal>(1.0, basisWidth)),
                       resolvedDesktopDpiY / (mouseDpi * qMax<qreal>(1.0, basisHeight)));
    }

    return QPointF(normalizeMouseMoveSensitivityAxis(configured.x(), basisWidth),
                   normalizeMouseMoveSensitivityAxis(configured.y(), basisHeight));
}

static QPointF legacyMouseMoveSensitivity(const QPointF &configured, const QSize &showSize)
{
    return QPointF(normalizeMouseMoveSensitivityAxis(configured.x(), showSize.width()),
                   normalizeMouseMoveSensitivityAxis(configured.y(), showSize.height()));
}

static QPointF aiAimEnvelopeSensitivity(const QSize &showSize)
{
    const QPointF base(normalizeMouseMoveSensitivityAxis(0.25, showSize.width()),
                       normalizeMouseMoveSensitivityAxis(0.25, showSize.height()));
    const qreal verticalCompensation = qMax<qreal>(1.0,
        static_cast<qreal>(qMax(1, showSize.width()))
            / qMax<qreal>(1.0, static_cast<qreal>(qMax(1, showSize.height()))));
    return QPointF(base.x(), base.y() * verticalCompensation);
}

static FreeLookContinuousParams buildFreeLookContinuousParams(const KeyMap::TouchDragParams &touch,
                                                             const TouchRuntime::SampleConfig &config,
                                                             const QSize &showSize)
{
    FreeLookContinuousParams params;
    const qreal sampleHz = qBound<qreal>(kHighCadenceMinSampleHz,
        config.sampleHz ? config.sampleHz : kHighCadenceDefaultSampleHz,
        kHighCadenceMaxSampleHz);
    params.h_nom = 1.0 / sampleHz;
    params.h_min = 1.0 / kHighCadenceMaxSampleHz;
    params.h_max = 1.0 / kHighCadenceMinSampleHz;
    switch (config.motionProfile) {
    case TouchRuntime::TMP_STABLE:
        params.T_pos *= 1.12;
        params.low_delta_tau_gain *= 1.08;
        params.low_delta_range_scale *= 1.08;
        params.T_v *= 1.14;
        params.T_conf *= 1.08;
        params.T_phi *= 1.14;
        params.T_xi *= 1.08;
        params.T_psi *= 1.10;
        params.c_xi *= 0.92;
        params.c_chi *= 0.94;
        break;
    case TouchRuntime::TMP_RESPONSIVE:
        params.T_pos *= 0.92;
        params.low_delta_tau_gain *= 0.96;
        params.low_delta_range_scale *= 0.96;
        params.T_v *= 0.92;
        params.T_conf *= 0.94;
        params.T_phi *= 0.94;
        params.T_xi *= 0.95;
        params.T_psi *= 0.96;
        params.c_xi *= 1.08;
        params.c_chi *= 1.05;
        params.c_f *= 1.04;
        params.c_s *= 1.04;
        break;
    case TouchRuntime::TMP_CUSTOM:
    case TouchRuntime::TMP_NATURAL:
    default:
        break;
    }

    const qreal defaultMajor = qMax<qreal>(1.0, qMax(config.touchMajorDefault, config.touchMinorDefault));
    const qreal defaultMinor = qMax<qreal>(1.0, qMin(config.touchMajorDefault, config.touchMinorDefault));
    params.chi0 = qBound<qreal>(0.0,
        qSqrt(defaultMajor / qMax<qreal>(1.0, defaultMinor)) - 1.0,
        params.chi_max * 0.96);
    params.chi_max = qMax(params.chi_max, params.chi0 + 0.16);

    const qreal nRef = freeLookBaseNormalLoad(params);
    const qreal areaRef = freeLookBaseArea(params, nRef);
    const qreal targetPressure = qBound<qreal>(0.12,
        qMax<qreal>(buildContinuousMovePressure(QPointF(), showSize, touch, config),
                    qMax<qreal>(clampUnit(touch.movePressure),
                                clampUnit(touch.downPressure) * 0.94)),
        0.96);
    params.p0 = targetPressure - params.p_n * nRef - params.p_a * areaRef;
    params.sA = qMax<qreal>(1.0,
        params.area_scale_ratio
            * qSqrt((defaultMajor * defaultMinor) / qMax<qreal>(areaRef, params.eps_h)));
    return params;
}

static FreeLookContinuousState buildInitialFreeLookContinuousState(const QPointF &offsetPos,
                                                                   const FreeLookContinuousParams &params)
{
    FreeLookContinuousState state;
    state.phi = pointNorm(offsetPos) > params.eps_d
        ? qAtan2(offsetPos.y(), offsetPos.x())
        : params.delta0;
    state.n = freeLookBaseNormalLoad(params);
    state.area = freeLookBaseArea(params, state.n);
    state.chi = params.chi0;
    state.psi = wrapPiDelta(state.phi + params.delta0);
    return state;
}

static FreeLookContinuousState preserveFreeLookContinuousState(const FreeLookContinuousState &current,
                                                              const FreeLookContinuousParams &params)
{
    FreeLookContinuousState next = current;
    next.vHat *= params.handoff_velocity_keep;
    next.conf = clampUnit(current.conf * params.handoff_conf_keep);
    next.Lf *= params.handoff_load_keep;
    next.Ls *= params.handoff_load_keep;
    next.xi *= params.handoff_xi_keep;
    const qreal baseN = freeLookBaseNormalLoad(params);
    const qreal baseArea = freeLookBaseArea(params, baseN);
    next.n = qBound<qreal>(params.n_min,
                           baseN + (current.n - baseN) * params.handoff_n_keep,
                           params.n_max);
    next.area = qBound<qreal>(params.A_min,
                              baseArea + (current.area - baseArea) * params.handoff_area_keep,
                              params.A_max);
    next.rho = qBound<qreal>(0.0,
                             1.0 - (1.0 - current.rho) * params.handoff_rho_keep,
                             1.0);
    next.chi = qBound<qreal>(0.0,
                             params.chi0 + (current.chi - params.chi0) * params.handoff_chi_keep,
                             params.chi_max);
    next.phi = wrapRadians(current.phi);
    next.psi = wrapPiDelta(current.psi);
    return next;
}

static FreeLookContinuousState stepFreeLookCore(const FreeLookContinuousState &current,
                                                const QPointF &pGeoPrev,
                                                const QPointF &pGeoCurr,
                                                qreal h,
                                                const FreeLookContinuousParams &params)
{
    if (h <= 0.0) {
        return current;
    }

    const qreal stepH = qMax(params.eps_h, h);
    FreeLookContinuousState next = current;
    const QPointF u((pGeoCurr.x() - pGeoPrev.x()) / stepH,
                    (pGeoCurr.y() - pGeoPrev.y()) / stepH);

    const qreal aV = freeLookAlpha(params.T_v, h);
    next.vHat = current.vHat * aV + u * (1.0 - aV);
    const qreal speed = pointNorm(next.vHat);

    const qreal confDenom = qMax<qreal>(params.v_on - params.v_off, params.eps_h);
    const qreal confStar = clampUnit((speed - params.v_off) / confDenom);
    const qreal aConf = freeLookAlpha(params.T_conf, h);
    next.conf = current.conf * aConf + confStar * (1.0 - aConf);

    const qreal phiObs = speed > params.v_dir
        ? qAtan2(next.vHat.y(), next.vHat.x())
        : current.phi;
    const qreal aPhi = freeLookAlpha(params.T_phi, h);
    next.phi = wrapRadians(current.phi
        + (1.0 - aPhi) * next.conf * wrapRadians(phiObs - current.phi));

    const QPointF dv = u - next.vHat;
    const qreal q = qSqrt(pointNormSq(next.vHat) + params.lambda_j * pointNormSq(dv));

    const qreal aLf = freeLookAlpha(params.T_Lf, h);
    next.Lf = current.Lf * aLf + q * (1.0 - aLf);
    const qreal aLs = freeLookAlpha(params.T_Ls, h);
    next.Ls = current.Ls * aLs + next.Lf * (1.0 - aLs);

    const qreal nStar = qBound<qreal>(params.n_min,
                                      params.n_b
                                          + params.c_f * next.Lf
                                          + params.c_s * next.Ls
                                          + params.c_r * pointNorm(pGeoCurr),
                                      params.n_max);
    const qreal aN = freeLookAlpha(params.T_n, h);
    next.n = current.n * aN + nStar * (1.0 - aN);

    const qreal areaStar = qBound<qreal>(params.A_min,
                                         params.A0 + params.a_n * next.n + params.a_s * next.Ls,
                                         params.A_max);
    const qreal aArea = freeLookAlpha(params.T_A, h);
    next.area = current.area * aArea + areaStar * (1.0 - aArea);

    const QPointF xiStar = next.vHat * (params.c_xi * next.conf);
    const qreal xiKeep = freeLookAlpha(params.T_xi, h)
        * qBound<qreal>(params.rho_min,
                        params.rho_min + (1.0 - params.rho_min) * current.rho,
                        1.0);
    next.xi = current.xi * xiKeep + xiStar * (1.0 - xiKeep);
    const qreal xiNorm = pointNorm(next.xi);

    const qreal xiC = params.xi0 + params.xi_n * next.n + params.xi_A * next.area;
    const qreal rhoStar = clampUnit(1.0 - xiNorm / qMax<qreal>(xiC + params.eps_xi, params.eps_xi));
    const qreal aRho = freeLookAlpha(params.T_rho, h);
    next.rho = clampUnit(current.rho * aRho + rhoStar * (1.0 - aRho));

    const qreal chiStar = qBound<qreal>(0.0,
        params.chi0 + params.c_chi * next.conf * xiNorm / qMax<qreal>(next.n + params.n_eps, params.eps_h),
        params.chi_max);
    const qreal aChi = freeLookAlpha(params.T_chi, h);
    next.chi = qBound<qreal>(0.0, current.chi * aChi + chiStar * (1.0 - aChi), params.chi_max);

    const qreal psiPose = wrapRadians(next.phi + params.delta0);
    const qreal psiShear = xiNorm > params.xi_dir
        ? qAtan2(next.xi.y(), next.xi.x())
        : current.psi;
    const qreal shearRatio = xiNorm / qMax<qreal>(next.n + params.n_eps, params.eps_h);
    qreal wStar = 0.0;
    if (params.eta_w > params.eps_h) {
        wStar = next.conf * clampUnit((shearRatio - params.eta0) / params.eta_w);
    } else if (shearRatio > params.eta0) {
        wStar = next.conf;
    }
    const QPointF poseMoment(qCos(2.0 * psiPose), qSin(2.0 * psiPose));
    const QPointF shearMoment(qCos(2.0 * psiShear), qSin(2.0 * psiShear));
    const QPointF mixedMoment = poseMoment * (1.0 - wStar) + shearMoment * wStar;
    const qreal psiStar = 0.5 * qAtan2(mixedMoment.y(), mixedMoment.x());
    const qreal aPsi = freeLookAlpha(params.T_psi, h);
    next.psi = wrapPiDelta(current.psi + (1.0 - aPsi) * wrapPiDelta(psiStar - current.psi));
    return next;
}

static FreeLookContinuousState stepFreeLookContinuousState(const FreeLookContinuousState &current,
                                                           const QPointF &pGeoPrev,
                                                           const QPointF &pGeoCurr,
                                                           qreal h,
                                                           const FreeLookContinuousParams &params)
{
    if (h <= 0.0) {
        return current;
    }
    return stepFreeLookCore(current, pGeoPrev, pGeoCurr, h, params);
}

static qreal leakyIntegrator(qreal integral, qreal error, qreal h, qreal leak, qreal maxAbs)
{
    qreal lambda = 1.0;
    qreal phi = h;
    if (leak > 0.0) {
        lambda = qExp(-leak * h);
        phi = (1.0 - lambda) / leak;
    }
    return qBound(-maxAbs, lambda * integral + phi * error, maxAbs);
}

static void syncSteerContinuousDerived(SteerContinuousState *state, qreal thetaFallback = 0.0)
{
    if (!state) {
        return;
    }

    const qreal radius = pointNorm(state->p);
    qreal theta = thetaFallback;
    qreal radialVelocity = 0.0;
    qreal angularVelocity = 0.0;
    if (radius > 1e-8) {
        theta = qAtan2(state->p.y(), state->p.x());
        const QPointF radial = state->p * (1.0 / radius);
        radialVelocity = QPointF::dotProduct(radial, state->v);
        angularVelocity = pointCross(state->p, state->v) / qMax<qreal>(1e-8, radius * radius);
    } else {
        radialVelocity = QPointF::dotProduct(pointFromAngle(thetaFallback), state->v);
    }

    state->theta = wrapRadians(theta);
    state->r = radius;
    state->omega = angularVelocity;
    state->v_r = radialVelocity;
}

static qreal steerPidPercentScale(qreal percent)
{
    return qBound<qreal>(10.0, percent, 500.0) / 100.0;
}

static void applySteerTuningEntry(qreal *target, const SteerTuningEntry &entry)
{
    if (!target) {
        return;
    }

    if (entry.useAbsoluteValue) {
        *target = entry.absoluteValue;
        return;
    }

    *target *= steerPidPercentScale(entry.percent);
}

static SteerContinuousParams applySteerPidTuning(const SteerContinuousParams &baseParams,
                                                 const SteerPidTuningProfile &tuningProfile)
{
    const SteerPidTuningProfile sanitized = sanitizeSteerPidTuningProfile(tuningProfile);
    SteerContinuousParams params = baseParams;

#define APPLY_STEER_TUNING_FIELD(name, defaultValue, minValue, maxValue) \
    applySteerTuningEntry(&params.name, sanitized.name);
    STEER_PID_TUNING_PARAM_LIST(APPLY_STEER_TUNING_FIELD)
#undef APPLY_STEER_TUNING_FIELD

    return params;
}

static SteerContinuousParams compileSteerContinuousParams(const SteerContinuousParams &baseParams,
                                                          qreal representativeRadiusPx)
{
    SteerContinuousParams params = baseParams;
    params.R_js_px = qMax<qreal>(1.0, representativeRadiusPx);
    params.sA = params.area_scale_ratio * params.R_js_px;
    return params;
}

static qreal clampSteerGoalRadius(qreal radiusGoal, const SteerContinuousParams &params)
{
    if (radiusGoal <= 0.0) {
        return 0.0;
    }
    const qreal hi = qBound<qreal>(0.0, params.r_ui_hi, qMin(params.r_safe_hi, params.r_max));
    const qreal lo = qBound<qreal>(0.0, params.r_ui_lo, hi);
    return qBound(lo, radiusGoal, hi);
}

struct SteerBoundaryPolicyRefs
{
    qreal radiusRef = 0.0;
    qreal normalLoadRef = 0.0;
    qreal areaRef = 0.0;
};

static void applySteerSamplingPolicy(SteerContinuousParams *params,
                                     const TouchRuntime::SampleConfig &steerDirectConfig)
{
    if (!params) {
        return;
    }

    const qreal sampleHz = qBound<qreal>(kHighCadenceMinSampleHz,
        steerDirectConfig.sampleHz ? steerDirectConfig.sampleHz : kHighCadenceDefaultSampleHz,
        kHighCadenceMaxSampleHz);
    params->h_nom = 1.0 / sampleHz;
    params->h_min = 1.0 / kHighCadenceMaxSampleHz;
    params->h_max = 1.0 / kHighCadenceMinSampleHz;
}

static SteerBoundaryPolicyRefs applySteerRadiusPolicy(SteerContinuousParams *params,
                                                      const KeyMap::KeyMapNode &node,
                                                      const QSize &basisSize)
{
    SteerBoundaryPolicyRefs refs;
    if (!params) {
        return refs;
    }

    const qreal basisRadiusPx = qMax<qreal>(1.0, steerBasisRadiusPx(basisSize));
    params->r_ui_lo = qBound<qreal>(0.0,
        steerTargetRadiusLoPx(node, basisSize) / basisRadiusPx,
        qMin(params->r_safe_hi, params->r_max));
    params->r_ui_hi = qBound<qreal>(0.0,
        steerTargetRadiusHiPx(node, basisSize) / basisRadiusPx,
        qMin(params->r_safe_hi, params->r_max));
    params->r_ui_lo = qMin(params->r_ui_lo, params->r_ui_hi);

    refs.radiusRef = qBound<qreal>(params->r_ui_lo,
        steerRepresentativeRadiusPx(node, basisSize) / basisRadiusPx,
        params->r_ui_hi);
    refs.normalLoadRef = qBound(params->n_min,
                                params->n_b + params->c_r * refs.radiusRef,
                                params->n_max);
    refs.areaRef = qBound(params->A_min,
                          params->A0 + params->a_n * refs.normalLoadRef,
                          params->A_max);
    params->area_readout_ref = refs.areaRef;
    return refs;
}

static void calibrateSteerReadoutPolicy(SteerContinuousParams *params,
                                        const KeyMap::TouchDragParams &touch,
                                        const TouchRuntime::SampleConfig &touchConfig,
                                        const TouchRuntime::SampleConfig &steerDirectConfig,
                                        const QSize &showSize,
                                        const SteerBoundaryPolicyRefs &refs)
{
    if (!params) {
        return;
    }

    const qreal radiusLatent = qSqrt(qMax(refs.areaRef, params->A_min));
    const qreal nominalMajor = qMax<qreal>(1.0,
        params->sA * radiusLatent * (1.0 + params->chi0));
    const qreal nominalMinor = qMax<qreal>(1.0,
        params->sA * radiusLatent / qMax<qreal>(1.0 + params->chi0, 1e-6));
    const qreal targetMajor = touchConfig.touchMajorDefault > 0
        ? static_cast<qreal>(touchConfig.touchMajorDefault)
        : nominalMajor;
    const qreal targetMinor = touchConfig.touchMinorDefault > 0
        ? static_cast<qreal>(touchConfig.touchMinorDefault)
        : nominalMinor;
    const qreal contactScale = qBound<qreal>(0.35,
        qSqrt((targetMajor / nominalMajor) * (targetMinor / nominalMinor)),
        10.0);
    const qreal targetPressure = qBound<qreal>(0.10,
        qMax<qreal>(buildContinuousMovePressure(QPointF(), showSize, touch, steerDirectConfig),
                    qMax<qreal>(clampUnit(touch.movePressure),
                                clampUnit(touch.downPressure) * 0.94)),
        0.88);

    params->p0 = targetPressure - params->p_n * refs.normalLoadRef - params->p_a * refs.areaRef;
    params->sA *= contactScale;
}

static SteerContinuousParams buildSteerContinuousParams(const KeyMap::KeyMapNode &node,
                                                        const KeyMap::TouchDragParams &touch,
                                                        const TouchRuntime::SampleConfig &touchConfig,
                                                        const SteerHumanStyle &style,
                                                        const SteerPidTuningProfile &tuningProfile,
                                                        const QSize &basisSize,
                                                        const QSize &showSize)
{
    SteerContinuousParams params;
    const TouchRuntime::SampleConfig steerDirectConfig = buildSteerDirectConfig(touchConfig);
    params.delta0 += style.mountAngleRad * 0.18;
    params = applySteerPidTuning(params, tuningProfile);
    params = compileSteerContinuousParams(params, steerRepresentativeRadiusPx(node, basisSize));
    params.sA *= qBound<qreal>(0.90, style.padSoftness, 1.08);
    applySteerSamplingPolicy(&params, steerDirectConfig);
    const SteerBoundaryPolicyRefs refs = applySteerRadiusPolicy(&params, node, basisSize);
    calibrateSteerReadoutPolicy(&params, touch, touchConfig, steerDirectConfig, showSize, refs);
    return params;
}

static SteerContinuousState buildInitialSteerContinuousState(const QPointF &centerPos,
                                                             const QPointF &anchorPos,
                                                             const QSize &basisSize,
                                                             const SteerContinuousParams &params)
{
    SteerContinuousState state;
    if (!basisSize.isValid()) {
        return state;
    }

    const qreal basisRadiusPx = qMax<qreal>(1.0, steerBasisRadiusPx(basisSize));
    const QPointF local = steerOffsetToLocal(anchorPos - centerPos, basisSize);
    state.p = projectPointToDisk(local * (1.0 / basisRadiusPx), params.r_ui_hi);
    state.phi_mem = pointNorm(local) > 1e-8 ? qAtan2(local.y(), local.x()) : 0.0;
    syncSteerContinuousDerived(&state, state.phi_mem);
    state.p_goal_prev = state.p;
    state.ell0 = qMax<qreal>(state.r, params.ell0_min);

    state.n = qBound(params.n_min,
                     params.n_b + params.c_r * state.r,
                     params.n_max);
    state.A = qBound(params.A_min,
                     params.A0 + params.a_n * state.n,
                     params.A_max);
    state.rho = 1.0;
    state.chi = params.chi0;
    state.psi = wrapPiDelta(state.phi_mem + params.delta0);
    return state;
}

static SteerSegmentCtx startSteerContinuousSegment(SteerContinuousState *state,
                                                   qreal radiusGoal,
                                                   qreal thetaGoal,
                                                   const SteerContinuousParams &params)
{
    SteerSegmentCtx segment;
    if (!state) {
        return segment;
    }

    segment.r_goal = clampSteerGoalRadius(radiusGoal, params);
    segment.Theta_goal = state->theta + wrapRadians(thetaGoal - state->theta);
    segment.p_goal = polarToLocalPoint(segment.r_goal, segment.Theta_goal);
    segment.active = true;
    return segment;
}

static void clearSteerGoalArrivedOverlay(SteerContinuousState *state);
static void captureSteerGoalArrivedOverlay(SteerContinuousState *state);
static SteerContinuousState stepSteerSettledOverlay(const SteerContinuousState &state,
                                                    const SteerSegmentCtx &segment,
                                                    qreal h,
                                                    const SteerContinuousParams &params,
                                                    quint32 noiseSeed);

static void applySteerReleaseFadeState(SteerContinuousState *state,
                                       const SteerContinuousParams &params,
                                       quint32 sessionSeed,
                                       quint32 targetSerial)
{
    if (!state) {
        return;
    }

    const qreal keepRatio = 0.20
        + 0.10 * steerSeedUnit(sessionSeed,
                               0x24Du ^ (targetSerial * 0x9E3779B9u) ^ 0xA511E9B3u);
    clearSteerGoalArrivedOverlay(state);
    state->p *= keepRatio;
    state->v *= keepRatio;
    state->I *= keepRatio;
    state->p_goal_prev = state->p;
    state->phi_rate *= keepRatio;
    state->I_phi *= keepRatio;
    state->sigma *= keepRatio;
    state->beta *= keepRatio;
    state->ell0 = qMax<qreal>(params.ell0_min, state->ell0 * keepRatio);
    state->Lf *= keepRatio;
    state->Ls *= keepRatio;
    state->n = qBound(params.n_min, state->n * keepRatio, params.n_max);
    state->A = qBound(params.A_min, state->A * keepRatio, params.A_max);
    state->xi *= keepRatio;
    state->rho = qBound<qreal>(0.0, state->rho * keepRatio, 1.0);
    state->chi *= keepRatio;
    if (pointNorm(state->v) > params.eps_v) {
        state->phi_mem = qAtan2(state->v.y(), state->v.x());
    } else if (pointNorm(state->p) > params.eps_r) {
        state->phi_mem = qAtan2(state->p.y(), state->p.x());
    }
    syncSteerContinuousDerived(state, state->phi_mem);
}

static SteerContinuousState stepSteerCore(const SteerContinuousState &state,
                                          const SteerSegmentCtx &segment,
                                          qreal h,
                                          const SteerContinuousParams &params,
                                          quint32 noiseSeed)
{
    if (h <= 0.0) {
        return state;
    }

    const QPointF pStar = segment.active ? segment.p_goal : state.p;
    const qreal thetaStar = segment.active ? segment.Theta_goal : state.theta;
    if (state.goal_arrived && segment.active) {
        return stepSteerSettledOverlay(state, segment, h, params, noiseSeed);
    }

    const QPointF d = pStar - state.p;
    const qreal ell = pointNorm(d);
    const QPointF headingMem = pointFromAngle(state.phi_mem);
    const QPointF dHat = ell > params.eps_d ? d * (1.0 / ell) : headingMem;

    qreal ell0 = qMax<qreal>(state.ell0, params.ell0_min);
    if (pointNorm(pStar - state.p_goal_prev) > params.goal_reset_eps) {
        ell0 = qMax<qreal>(ell, params.ell0_min);
    }

    const qreal speed = pointNorm(state.v);
    const QPointF vHat = speed > params.eps_v ? state.v * (1.0 / speed) : headingMem;
    const qreal blendAlpha = speed / qMax<qreal>(speed + params.s0, params.eps_h);
    const QPointF blend = vHat * blendAlpha + dHat * (1.0 - blendAlpha);
    const QPointF motionHat = unitPoint(blend, headingMem);

    const QPointF nChord = perpendicular(dHat);
    const QPointF mid = (state.p + pStar) * 0.5;
    qreal sigmaStar = state.sigma;
    if (pointNorm(mid) > params.eps_m) {
        sigmaStar = QPointF::dotProduct(nChord, -mid) >= 0.0 ? 1.0 : -1.0;
    }
    const qreal aSigma = freeLookAlpha(params.T_sigma, h);
    const qreal sigma = qBound<qreal>(-1.0,
                                      state.sigma * aSigma + sigmaStar * (1.0 - aSigma),
                                      1.0);

    const qreal thetaCur = state.r > params.eps_r ? state.theta : state.phi_mem;
    const qreal dTheta = wrapRadians(thetaStar - thetaCur);
    const qreal rAvg = 0.5 * (state.r + pointNorm(pStar));
    const qreal rScaleDen = qMax<qreal>(qMin(params.r_ui_hi, params.r_max), params.eps_r);
    const qreal piProg = qBound<qreal>(0.0,
        1.0 - ell / qMax<qreal>(ell0, params.eps_ell),
        1.0);
    const qreal gArc = params.g0_arc + (1.0 - params.g0_arc) * (4.0 * piProg * (1.0 - piProg));
    const qreal angleGain = static_cast<qreal>(std::pow(qSin(0.5 * qAbs(dTheta)),
                                                        qBound<qreal>(1.0, params.nu_curve, 2.0)));
    const qreal betaStar = params.beta_max
        * (rAvg / rScaleDen)
        * gArc
        * angleGain;
    const qreal aBeta = freeLookAlpha(params.T_beta, h);
    const qreal beta = state.beta * aBeta + betaStar * (1.0 - aBeta);
    const QPointF headingStar = unitPoint(dHat * qCos(beta) + nChord * (sigma * qSin(beta)), dHat);
    const qreal phiStar = qAtan2(headingStar.y(), headingStar.x());

    const qreal ePhi = wrapRadians(phiStar - state.phi_mem);
    const qreal Iphi = leakyIntegrator(state.I_phi, ePhi, h, params.leak_Iphi, params.Iphi_max);
    const qreal uPhi = params.Kp_phi * ePhi
        - params.Kd_phi * state.phi_rate
        + params.Ki_phi * Iphi;
    qreal phiRate = state.phi_rate + h * uPhi;
    qreal phiNew = wrapRadians(state.phi_mem + 0.5 * h * (state.phi_rate + phiRate));

    const QPointF tHat = pointFromAngle(phiNew);
    const QPointF nHat = perpendicular(tHat);
    const qreal eT = QPointF::dotProduct(tHat, d);
    const qreal eN = QPointF::dotProduct(nHat, d);
    const qreal vT = QPointF::dotProduct(tHat, state.v);
    const qreal vN = QPointF::dotProduct(nHat, state.v);

    const qreal ellStop = params.ell_stop_ratio * ell0 + params.ell_stop_min;
    const qreal gStop = qBound<qreal>(0.0, ell / qMax<qreal>(ellStop, params.eps_ell), 1.0);
    const qreal gPhi = qExp(-params.k_phi * ePhi * ePhi);
    const qreal uParallelStar = params.rho_path * ell0 / qMax<qreal>(params.T_goal, params.eps_h)
        * gStop * gPhi;

    const QPointF I(
        leakyIntegrator(state.I.x(), eT, h, params.leak_It, params.It_max),
        leakyIntegrator(state.I.y(), eN, h, params.leak_In, params.In_max));

    const qreal aT = params.Kp_t * eT
        + params.Kd_t * (uParallelStar - vT)
        + params.Ki_t * I.x();
    const qreal aN = vT * phiRate
        + params.Kp_n * eN
        - params.Kd_n * vN
        + params.Ki_n * I.y();
    const QPointF aCmd = tHat * aT + nHat * aN;

    QPointF vFree = state.v + aCmd * h;
    if (params.v_clip > 0.0) {
        const qreal vNorm = pointNorm(vFree);
        if (vNorm > params.v_clip && vNorm > 1e-8) {
            vFree *= params.v_clip / vNorm;
        }
    }
    const QPointF pFree = state.p + state.v * h + aCmd * (0.5 * h * h);

    QPointF pNew = pFree;
    QPointF vNew = vFree;
    if (pointNorm(pFree) > params.r_ui_hi) {
        pNew = projectPointToDisk(pFree, params.r_ui_hi);
        const QPointF outward = unitPoint(pNew, QPointF(1.0, 0.0));
        const qreal outwardVelocity = QPointF::dotProduct(vFree, outward);
        if (outwardVelocity > 0.0) {
            vNew = vFree - outward * outwardVelocity;
        }
    }

    if (segment.active && ell < params.goal_snap_dist && pointNorm(vNew) < params.goal_snap_speed) {
        pNew = projectPointToDisk(pStar, params.r_ui_hi);
        vNew = QPointF();
        phiRate = 0.0;
    }

    const QPointF pMid = (state.p + pNew) * 0.5;
    const QPointF vMid = (state.v + vNew) * 0.5;
    const QPointF aMid = aCmd;
    const qreal rMid = pointNorm(pMid);
    const qreal speedMid = pointNorm(vMid);
    const qreal accelMid = pointNorm(aMid);

    const qreal aLf = freeLookAlpha(params.T_Lf, h);
    const qreal LfStar = params.l_v * speedMid + params.l_a * accelMid;
    const qreal Lf = state.Lf * aLf + LfStar * (1.0 - aLf);

    const qreal aLs = freeLookAlpha(params.T_Ls, h);
    const qreal Ls = state.Ls * aLs + Lf * (1.0 - aLs);

    const qreal aNormal = freeLookAlpha(params.T_n, h);
    const qreal nStar = qBound(params.n_min,
                               params.n_b + params.c_r * rMid + params.c_f * Lf + params.c_s * Ls,
                               params.n_max);
    const qreal nNew = state.n * aNormal + nStar * (1.0 - aNormal);

    const qreal aArea = freeLookAlpha(params.T_A, h);
    const qreal areaStar = qBound(params.A_min,
                                  params.A0 + params.a_n * nNew + params.a_s * Ls,
                                  params.A_max);
    const qreal area = state.A * aArea + areaStar * (1.0 - aArea);

    const qreal xiKeep = freeLookAlpha(params.T_xi, h)
        * (params.rho_min + (1.0 - params.rho_min) * state.rho);
    const QPointF xiStar = vMid * params.c_xi;
    const QPointF xi = state.xi * xiKeep + xiStar * (1.0 - xiKeep);
    const qreal xiNorm = pointNorm(xi);

    const qreal xiCapacity = params.xi0 + params.xi_n * nNew + params.xi_A * area;
    const qreal aRho = freeLookAlpha(params.T_rho, h);
    const qreal rhoStar = qBound<qreal>(0.0, 1.0 - xiNorm / (xiCapacity + params.eps_xi), 1.0);
    const qreal rho = state.rho * aRho + rhoStar * (1.0 - aRho);

    const qreal aChi = freeLookAlpha(params.T_chi, h);
    const qreal chiStar = qBound<qreal>(0.0,
                                        params.chi0 + params.c_chi * xiNorm / (nNew + params.n_eps)
                                            + params.c_arc * gArc,
                                        params.chi_max);
    const qreal chi = state.chi * aChi + chiStar * (1.0 - aChi);

    const qreal psiPose = speedMid > params.eps_v
        ? qAtan2(vMid.y(), vMid.x()) + params.delta0
        : state.psi;
    const qreal psiShear = xiNorm > params.xi_dir ? qAtan2(xi.y(), xi.x()) : state.psi;
    const qreal wStar = qBound<qreal>(0.0,
                                      (xiNorm / (nNew + params.n_eps) - params.eta0) / qMax<qreal>(params.eta_w, 1e-6),
                                      1.0);
    const QPointF poseMix(qCos(2.0 * psiPose), qSin(2.0 * psiPose));
    const QPointF shearMix(qCos(2.0 * psiShear), qSin(2.0 * psiShear));
    const QPointF psiMix = poseMix * (1.0 - wStar) + shearMix * wStar;
    const qreal psiStar = 0.5 * qAtan2(psiMix.y(), psiMix.x());
    const qreal aPsi = freeLookAlpha(params.T_psi, h);
    const qreal psi = wrapPiDelta(state.psi + (1.0 - aPsi) * wrapPiDelta(psiStar - state.psi));

    SteerContinuousState next = state;
    next.p = pNew;
    next.v = vNew;
    next.I = I;
    next.p_goal_prev = pStar;
    next.phi_mem = phiNew;
    next.phi_rate = phiRate;
    next.I_phi = Iphi;
    next.sigma = sigma;
    next.beta = beta;
    next.ell0 = qMax<qreal>(state.ell0, params.ell0_min);
    if (pointNorm(pStar - state.p_goal_prev) > params.goal_reset_eps) {
        next.ell0 = ell0;
    }
    next.Lf = Lf;
    next.Ls = Ls;
    next.n = nNew;
    next.A = area;
    next.xi = xi;
    next.rho = rho;
    next.chi = chi;
    next.psi = psi;
    if (segment.active && ell < params.goal_snap_dist && pointNorm(vNew) < params.goal_snap_speed) {
        captureSteerGoalArrivedOverlay(&next);
    } else {
        clearSteerGoalArrivedOverlay(&next);
    }
    syncSteerContinuousDerived(&next, next.phi_mem);
    return next;
}

static SteerContinuousState stepSteerVariableH(const SteerContinuousState &state,
                                               const SteerSegmentCtx &segment,
                                               qreal h,
                                               const SteerContinuousParams &params,
                                               quint32 noiseSeed)
{
    if (h <= 0.0) {
        return state;
    }

    const qreal hMax = qMax<qreal>(params.h_max, 1e-6);
    if (h <= hMax) {
        return stepSteerCore(state, segment, h, params, noiseSeed);
    }

    const int substeps = qMax(1, qCeil(h / hMax));
    const qreal subH = h / static_cast<qreal>(substeps);
    SteerContinuousState next = state;
    for (int i = 0; i < substeps; ++i) {
        next = stepSteerCore(next, segment, subH, params, noiseSeed);
    }
    return next;
}

static qreal steerSeedGaussian(quint32 seed, quint32 salt0, quint32 salt1);

static void clearSteerGoalArrivedOverlay(SteerContinuousState *state)
{
    if (!state) {
        return;
    }
    state->goal_arrived = false;
    state->goal_arrived_age = 0.0;
    state->settle_noise_index = 0;
    state->settle_pos_x = 0.0;
    state->settle_pos_y = 0.0;
    state->settle_Lf_delta = 0.0;
    state->settle_Ls_delta = 0.0;
    state->settle_n_delta = 0.0;
    state->settle_A_delta = 0.0;
    state->settle_xi_delta_x = 0.0;
    state->settle_xi_delta_y = 0.0;
    state->settle_rho_delta = 0.0;
    state->settle_chi_delta = 0.0;
    state->settle_psi_delta = 0.0;
}

static void captureSteerGoalArrivedOverlay(SteerContinuousState *state)
{
    if (!state) {
        return;
    }
    state->goal_arrived = true;
    state->goal_arrived_age = 0.0;
    state->settle_noise_index = 0;
    state->settle_pos_x = 0.0;
    state->settle_pos_y = 0.0;
    state->settle_Lf_base = state->Lf;
    state->settle_Ls_base = state->Ls;
    state->settle_n_base = state->n;
    state->settle_A_base = state->A;
    state->settle_xi_base_x = state->xi.x();
    state->settle_xi_base_y = state->xi.y();
    state->settle_rho_base = state->rho;
    state->settle_chi_base = state->chi;
    state->settle_psi_base = state->psi;
    state->settle_Lf_delta = 0.0;
    state->settle_Ls_delta = 0.0;
    state->settle_n_delta = 0.0;
    state->settle_A_delta = 0.0;
    state->settle_xi_delta_x = 0.0;
    state->settle_xi_delta_y = 0.0;
    state->settle_rho_delta = 0.0;
    state->settle_chi_delta = 0.0;
    state->settle_psi_delta = 0.0;
}

static qreal advanceSteerOrnsteinUhlenbeck(qreal current,
                                           qreal dtSeconds,
                                           qreal timeConstantSeconds,
                                           qreal stationaryStddev,
                                           quint32 noiseSeed,
                                           quint32 *noiseIndex,
                                           quint32 salt)
{
    if (dtSeconds <= 0.0 || timeConstantSeconds <= 1e-6 || stationaryStddev <= 0.0) {
        return current;
    }

    quint32 localIndex = noiseIndex ? *noiseIndex : 0u;
    const quint32 salt0 = salt ^ ((localIndex + 1u) * 0x9E3779B9u);
    const quint32 salt1 = (salt + 0x85EBCA6Bu) ^ ((localIndex + 1u) * 0xC2B2AE35u);
    if (noiseIndex) {
        *noiseIndex = localIndex + 1u;
    }

    const qreal lambda = qExp(-dtSeconds / timeConstantSeconds);
    const qreal noiseGain = qSqrt(qMax<qreal>(0.0, 1.0 - lambda * lambda));
    return lambda * current + noiseGain * stationaryStddev * steerSeedGaussian(noiseSeed, salt0, salt1);
}

static SteerContinuousState stepSteerSettledOverlay(const SteerContinuousState &state,
                                                    const SteerSegmentCtx &segment,
                                                    qreal h,
                                                    const SteerContinuousParams &params,
                                                    quint32 noiseSeed)
{
    SteerContinuousState next = state;
    quint32 noiseIndex = state.settle_noise_index;

    const qreal posX = advanceSteerOrnsteinUhlenbeck(state.settle_pos_x, h, params.settle_pos_tau,
                                                     params.settle_pos_std, noiseSeed, &noiseIndex, 0x11u);
    const qreal posY = advanceSteerOrnsteinUhlenbeck(state.settle_pos_y, h, params.settle_pos_tau,
                                                     params.settle_pos_std, noiseSeed, &noiseIndex, 0x23u);
    QPointF posDelta(posX, posY);
    const qreal posDeltaNorm = pointNorm(posDelta);
    if (posDeltaNorm > params.settle_pos_clip && posDeltaNorm > 1e-8) {
        posDelta *= params.settle_pos_clip / posDeltaNorm;
    }

    const QPointF pGoal = segment.active ? segment.p_goal : state.p;
    const QPointF pNew = projectPointToAnnulus(pGoal + posDelta, params.r_ui_lo, params.r_ui_hi);
    const QPointF settleVelocityTarget = h > 1e-6 ? (pNew - state.p) * (1.0 / h) : QPointF();
    const qreal settleVelBlend = params.settle_v_tau > 1e-6 ? qExp(-h / params.settle_v_tau) : 0.0;
    QPointF vNew = state.v * settleVelBlend + settleVelocityTarget * (1.0 - settleVelBlend);
    const qreal vNorm = pointNorm(vNew);
    if (params.settle_v_clip > 0.0 && vNorm > params.settle_v_clip) {
        vNew *= params.settle_v_clip / vNorm;
    }

    const QPointF accelApprox = h > 1e-6 ? (vNew - state.v) * (1.0 / h) : QPointF();
    const qreal speedMid = pointNorm(vNew);
    const qreal accelMid = pointNorm(accelApprox);

    const qreal LfBaseStd = qMax<qreal>(0.001, params.settle_Lf_std);
    const qreal settleLfDelta = advanceSteerOrnsteinUhlenbeck(state.settle_Lf_delta, h, params.settle_Lf_tau,
                                                              LfBaseStd, noiseSeed, &noiseIndex, 0x35u);
    const qreal LsBaseStd = qMax<qreal>(0.001, params.settle_Ls_std);
    const qreal settleLsDelta = advanceSteerOrnsteinUhlenbeck(state.settle_Ls_delta, h, params.settle_Ls_tau,
                                                              LsBaseStd, noiseSeed, &noiseIndex, 0x47u);
    const qreal nDelta = advanceSteerOrnsteinUhlenbeck(state.settle_n_delta, h, params.settle_n_tau,
                                                       params.settle_n_std, noiseSeed, &noiseIndex, 0x59u);
    const qreal areaStd = qMax<qreal>(params.A_min * 0.05, state.settle_A_base * params.settle_A_rel_std);
    const qreal areaDelta = advanceSteerOrnsteinUhlenbeck(state.settle_A_delta, h, params.settle_A_tau,
                                                          areaStd, noiseSeed, &noiseIndex, 0x6Bu);
    const qreal xiDeltaX = advanceSteerOrnsteinUhlenbeck(state.settle_xi_delta_x, h, params.settle_xi_tau,
                                                         params.settle_xi_std, noiseSeed, &noiseIndex, 0x7Du);
    const qreal xiDeltaY = advanceSteerOrnsteinUhlenbeck(state.settle_xi_delta_y, h, params.settle_xi_tau,
                                                         params.settle_xi_std, noiseSeed, &noiseIndex, 0x8Fu);
    const qreal rhoDelta = advanceSteerOrnsteinUhlenbeck(state.settle_rho_delta, h, params.settle_rho_tau,
                                                         params.settle_rho_std, noiseSeed, &noiseIndex, 0xA1u);
    const qreal chiDelta = advanceSteerOrnsteinUhlenbeck(state.settle_chi_delta, h, params.settle_chi_tau,
                                                         params.settle_chi_std, noiseSeed, &noiseIndex, 0xB3u);
    const qreal psiDelta = advanceSteerOrnsteinUhlenbeck(state.settle_psi_delta, h, params.settle_psi_tau,
                                                         params.settle_psi_std, noiseSeed, &noiseIndex, 0xC5u);

    const qreal aLf = freeLookAlpha(params.T_Lf, h);
    const qreal LfMotionStar = params.l_v * speedMid + params.l_a * accelMid;
    const qreal LfStar = qMax<qreal>(0.0, state.settle_Lf_base + settleLfDelta + LfMotionStar * 0.20);
    const qreal Lf = state.Lf * aLf + LfStar * (1.0 - aLf);

    const qreal aLs = freeLookAlpha(params.T_Ls, h);
    const qreal LsStar = qMax<qreal>(0.0, state.settle_Ls_base + settleLsDelta + Lf * 0.10);
    const qreal Ls = state.Ls * aLs + LsStar * (1.0 - aLs);

    const qreal nStar = qBound(params.n_min,
                               state.settle_n_base + nDelta + params.c_f * Lf * 0.12 + params.c_s * Ls * 0.08,
                               params.n_max);
    const qreal aN = freeLookAlpha(params.T_n, h);
    const qreal nNew = state.n * aN + nStar * (1.0 - aN);

    const qreal areaStar = qBound(params.A_min,
                                  state.settle_A_base + areaDelta + params.a_n * (nNew - state.settle_n_base),
                                  params.A_max);
    const qreal aArea = freeLookAlpha(params.T_A, h);
    const qreal area = state.A * aArea + areaStar * (1.0 - aArea);

    const QPointF xiBase(state.settle_xi_base_x, state.settle_xi_base_y);
    const QPointF xiStar = xiBase + QPointF(xiDeltaX, xiDeltaY);
    const qreal xiKeep = freeLookAlpha(params.T_xi, h)
        * (params.rho_min + (1.0 - params.rho_min) * state.rho);
    const QPointF xi = state.xi * xiKeep + xiStar * (1.0 - xiKeep);
    const qreal xiNorm = pointNorm(xi);

    const qreal xiCapacity = params.xi0 + params.xi_n * nNew + params.xi_A * area;
    Q_UNUSED(xiCapacity);
    const qreal rhoStar = qBound<qreal>(0.0, state.settle_rho_base + rhoDelta, 1.0);
    const qreal aRho = freeLookAlpha(params.T_rho, h);
    const qreal rho = state.rho * aRho + rhoStar * (1.0 - aRho);

    const qreal chiStar = qBound<qreal>(0.0, state.settle_chi_base + chiDelta, params.chi_max);
    const qreal aChi = freeLookAlpha(params.T_chi, h);
    const qreal chi = state.chi * aChi + chiStar * (1.0 - aChi);

    const qreal psiStar = wrapPiDelta(state.settle_psi_base + psiDelta);
    const qreal aPsi = freeLookAlpha(params.T_psi, h);
    const qreal psi = wrapPiDelta(state.psi + (1.0 - aPsi) * wrapPiDelta(psiStar - state.psi));
    const qreal phiRateKeep = freeLookAlpha(params.T_sigma, h);
    const qreal betaKeep = freeLookAlpha(params.T_beta, h);
    const qreal phiMem = pointNorm(vNew) > params.eps_v ? qAtan2(vNew.y(), vNew.x()) : state.phi_mem;

    next.p = pNew;
    next.v = vNew;
    next.I = QPointF(leakyIntegrator(state.I.x(), 0.0, h, params.leak_It, params.It_max),
                     leakyIntegrator(state.I.y(), 0.0, h, params.leak_In, params.In_max));
    next.p_goal_prev = pGoal;
    next.phi_mem = phiMem;
    next.phi_rate = state.phi_rate * phiRateKeep;
    next.I_phi = leakyIntegrator(state.I_phi, 0.0, h, params.leak_Iphi, params.Iphi_max);
    next.sigma = qBound<qreal>(-1.0, state.sigma * phiRateKeep, 1.0);
    next.beta = qBound<qreal>(0.0, state.beta * betaKeep, params.beta_max);
    next.ell0 = qMax<qreal>(state.ell0, params.ell0_min);
    next.Lf = Lf;
    next.Ls = Ls;
    next.n = nNew;
    next.A = area;
    next.xi = xi;
    next.rho = rho;
    next.chi = chi;
    next.psi = psi;
    next.goal_arrived = true;
    next.goal_arrived_age = state.goal_arrived_age + h;
    next.settle_noise_index = noiseIndex;
    next.settle_pos_x = posDelta.x();
    next.settle_pos_y = posDelta.y();
    next.settle_Lf_delta = settleLfDelta;
    next.settle_Ls_delta = settleLsDelta;
    next.settle_n_delta = nDelta;
    next.settle_A_delta = areaDelta;
    next.settle_xi_delta_x = xiDeltaX;
    next.settle_xi_delta_y = xiDeltaY;
    next.settle_rho_delta = rhoDelta;
    next.settle_chi_delta = chiDelta;
    next.settle_psi_delta = psiDelta;
    syncSteerContinuousDerived(&next, next.phi_mem);
    return next;
}

static quint32 buildStrokeDelay(qreal progress, quint32 lowestTimer, quint32 highestTimer);
static float buildStrokePressure(qreal progress, float downPressure, float movePressure,
                                 const TouchRuntime::SampleConfig &config);

static quint32 buildSteerWheelSessionSeed(const QPointF &centerPos,
                                          const QPointF &offset,
                                          const QSize &basisSize,
                                          quint32 salt)
{
    quint32 seed = buildStrokeSeed(centerPos, centerPos + offset,
                                   static_cast<quint32>(qMax(1, basisSize.width())),
                                   static_cast<quint32>(qMax(1, basisSize.height())));
    seed = mixStrokeSeed(seed, salt);
    return seed ? seed : 0x6D2B79F5u;
}

static quint32 scrambleSteerSeed(quint32 seed, quint32 salt)
{
    quint32 mixed = seed ^ (salt + 0x9E3779B9u + (seed << 6) + (seed >> 2));
    mixed ^= mixed >> 16;
    mixed *= 0x7feb352du;
    mixed ^= mixed >> 15;
    mixed *= 0x846ca68bu;
    mixed ^= mixed >> 16;
    return mixed;
}

static qreal steerSeedUnit(quint32 seed, quint32 salt)
{
    return (scrambleSteerSeed(seed, salt) & 0xffffu) / 65535.0;
}

static qreal steerSeedSigned(quint32 seed, quint32 salt)
{
    return steerSeedUnit(seed, salt) * 2.0 - 1.0;
}

static qreal steerSeedGaussian(quint32 seed, quint32 salt0, quint32 salt1)
{
    const qreal u1 = qBound<qreal>(1e-6, steerSeedUnit(seed, salt0), 1.0 - 1e-6);
    const qreal u2 = qBound<qreal>(1e-6, steerSeedUnit(seed, salt1), 1.0 - 1e-6);
    return qSqrt(-2.0 * qLn(u1)) * qCos(kTau * u2);
}

static QPointF sampleSinglePointLandingAnchor(const QPointF &centerPos,
                                              const KeyMap::TouchProfile &profile,
                                              quint32 seed)
{
    const qreal radiusX = qMax<qreal>(0.0, qAbs(profile.positionJitter.x()));
    const qreal radiusY = qMax<qreal>(0.0, qAbs(profile.positionJitter.y()));
    if (radiusX <= 0.0 && radiusY <= 0.0) {
        return clampUnitPoint(centerPos);
    }

    const qreal radius = qSqrt(steerSeedUnit(seed, 0x41Bu));
    const qreal theta = kTau * steerSeedUnit(seed, 0x47Du);
    const QPointF offset(radiusX * radius * qCos(theta),
                         radiusY * radius * qSin(theta));
    return clampUnitPoint(centerPos + offset);
}

static QPointF sampleSteerWheelSessionCenter(const QPointF &defaultCenterPos,
                                             const QSize &basisSize,
                                             quint32 sessionSeed)
{
    if (!basisSize.isValid()) {
        return clampUnitPoint(defaultCenterPos);
    }

    const qreal basisShortEdge = steerBasisRadiusPx(basisSize);
    const qreal centerStdPx = qBound<qreal>(4.0, basisShortEdge * 0.0055, 11.0);
    const qreal centerClipPx = qBound<qreal>(9.0, basisShortEdge * 0.0120, 22.0);
    QPointF offsetPx(steerSeedGaussian(sessionSeed, 0x1D3u, 0x1E7u) * centerStdPx,
                     steerSeedGaussian(sessionSeed, 0x1F5u, 0x20Bu) * centerStdPx);
    const qreal offsetNorm = QLineF(QPointF(), offsetPx).length();
    if (offsetNorm > centerClipPx && offsetNorm > 1e-8) {
        offsetPx *= centerClipPx / offsetNorm;
    }

    return clampUnitPoint(defaultCenterPos + normalizedPixelOffset(offsetPx, basisSize));
}

static SteerHumanStyle buildSteerWheelHumanStyle(quint32 sessionSeed,
                                                 const TouchRuntime::SampleConfig &touchConfig,
                                                 const QSize &basisSize)
{
    SteerHumanStyle style;
    if (!basisSize.isValid()) {
        return style;
    }

    const qreal basisShortEdge = qMax(1, qMin(basisSize.width(), basisSize.height()));
    const qreal anchorBias = configAnchorBias(touchConfig);
    const qreal responsivenessBias = configResponsivenessBias(touchConfig);

    style.anchorRadialPx = basisShortEdge
        * qBound<qreal>(0.0012,
                        0.0021 + anchorBias * 0.0005 + steerSeedUnit(sessionSeed, 0x11u) * 0.0010,
                        0.0042);
    style.anchorTangentialPx = basisShortEdge
        * qBound<qreal>(-0.0034,
                        steerSeedSigned(sessionSeed, 0x23u) * (0.0012 + responsivenessBias * 0.0010),
                        0.0034);
    style.engageMidRatio = qBound<qreal>(0.60,
                                         0.64 + responsivenessBias * 0.05 + steerSeedUnit(sessionSeed, 0x37u) * 0.05,
                                         0.72);
    style.engageFinalRatio = qBound<qreal>(0.90,
                                           0.92 + responsivenessBias * 0.015 + steerSeedUnit(sessionSeed, 0x41u) * 0.03,
                                           0.95);
    style.seatPressureGain = qBound<qreal>(0.98,
                                           1.00 + steerSeedSigned(sessionSeed, 0x53u) * 0.02,
                                           1.05);
    style.turnThresholdRad = qDegreesToRadians(qBound<qreal>(25.0,
                                                             28.0 + steerSeedUnit(sessionSeed, 0x67u) * 7.0,
                                                             35.0));
    style.turnLagPx = qBound<qreal>(0.20,
                                    0.28 + steerSeedUnit(sessionSeed, 0x79u) * 0.30,
                                    0.60);
    style.turnCatchupRatio = qBound<qreal>(0.90,
                                           0.92 + steerSeedUnit(sessionSeed, 0x83u) * 0.03,
                                           0.95);
    style.holdPressureBias = steerSeedSigned(sessionSeed, 0x97u) * 0.006;
    style.reachBiasX = steerSeedSigned(sessionSeed, 0xA1u) * 0.045;
    style.reachBiasY = steerSeedSigned(sessionSeed, 0xB3u) * 0.055;
    style.diagonalReachBias = steerSeedSigned(sessionSeed, 0xC5u) * 0.030;
    style.thumbRollBias = qBound<qreal>(0.86, 1.0 + steerSeedSigned(sessionSeed, 0xD7u) * 0.10, 1.14);
    style.turnAggression = qBound<qreal>(0.88, 1.0 + steerSeedSigned(sessionSeed, 0xE9u) * 0.12, 1.16);
    style.padSoftness = qBound<qreal>(0.92, 1.0 + steerSeedSigned(sessionSeed, 0xFBu) * 0.08, 1.10);
    style.mountAngleRad = qDegreesToRadians(steerSeedSigned(sessionSeed, 0x10Du) * 11.0);
    style.mountOffsetPx = basisShortEdge
        * qBound<qreal>(0.0028,
                        0.0042 + steerSeedUnit(sessionSeed, 0x11Fu) * 0.0032,
                        0.0076);
    style.rollPreference = qBound<qreal>(0.84, 1.0 + steerSeedSigned(sessionSeed, 0x131u) * 0.12, 1.18);
    style.reachEllipseX = qBound<qreal>(0.92, 1.0 + steerSeedSigned(sessionSeed, 0x143u) * 0.08, 1.10);
    style.reachEllipseY = qBound<qreal>(0.90, 1.0 + steerSeedSigned(sessionSeed, 0x155u) * 0.10, 1.10);
    style.releaseCrispness = qBound<qreal>(0.90, 1.0 + steerSeedSigned(sessionSeed, 0x167u) * 0.10, 1.12);
    style.creepPx = basisShortEdge
        * qBound<qreal>(0.00010,
                        0.00018 + steerSeedUnit(sessionSeed, 0x179u) * 0.00012,
                        0.00035);
    style.loadRiseUs = static_cast<quint32>(qBound<qreal>(6000.0,
        8200.0 + steerSeedSigned(sessionSeed, 0x18Bu) * 1800.0
            + (style.padSoftness - 1.0) * 1800.0,
        12000.0));
    style.loadDecayUs = static_cast<quint32>(qBound<qreal>(18000.0,
        26000.0 + steerSeedSigned(sessionSeed, 0x19Du) * 5000.0
            + (style.padSoftness - 1.0) * 5000.0,
        35000.0));
    style.turnDecayUs = static_cast<quint32>(qBound<qreal>(8000.0,
        12000.0 + steerSeedSigned(sessionSeed, 0x1AFu) * 2500.0
            + (style.turnAggression - 1.0) * 2500.0,
        16000.0));
    return style;
}

static QPointF normalizedPixelOffset(const QPointF &pixelOffset, const QSize &basisSize)
{
    if (!basisSize.isValid()) {
        return QPointF();
    }

    return QPointF(pixelOffset.x() / qMax(1, basisSize.width()),
                   pixelOffset.y() / qMax(1, basisSize.height()));
}

static QPointF buildSteerWheelAnchorPos(const QPointF &centerPos,
                                        const QPointF &offset,
                                        const QSize &basisSize,
                                        const TouchRuntime::SampleConfig &touchConfig,
                                        const SteerHumanStyle &style,
                                        quint32 sessionSeed)
{
    if (!basisSize.isValid()) {
        return centerPos;
    }

    const qreal basisShortEdge = steerBasisRadiusPx(basisSize);
    const qreal anchorBias = configAnchorBias(touchConfig);
    const qreal responsivenessBias = configResponsivenessBias(touchConfig);
    const QPointF localIntent = normalizeSteerInputToCircle(offset.isNull() ? QPointF(0.0, -1.0) : offset, basisSize);
    const QPointF direction = normalizedTangent(QPointF(), localIntent.isNull() ? QPointF(0.0, -1.0) : localIntent);
    const QPointF normal = perpendicular(direction);

    // Game joysticks want a near-center down point so the stick reliably locks,
    // with only a very small contact scatter to avoid a perfectly repeated trace.
    QPointF restOffsetPx(
        basisShortEdge * (0.004 + anchorBias * 0.002),
        -basisShortEdge * (0.003 + anchorBias * 0.0015));
    restOffsetPx += direction * (basisShortEdge * (0.003 + anchorBias * 0.0015));
    restOffsetPx += normal * (basisShortEdge * (0.002 + responsivenessBias * 0.0010));

    const QPointF scatterPx =
        direction * style.anchorRadialPx
        + normal * style.anchorTangentialPx;
    const QPointF normalizedOffset = steerLocalToNormalized(restOffsetPx + scatterPx, basisSize);
    return clampUnitPoint(centerPos + normalizedOffset);
}

static qreal wrapRadians(qreal angle)
{
    while (angle > M_PI) {
        angle -= kTau;
    }
    while (angle < -M_PI) {
        angle += kTau;
    }
    return angle;
}

static QPointF pointFromAngleAndRadius(qreal angle, qreal radiusPx, const QSize &basisSize)
{
    if (!basisSize.isValid()) {
        return QPointF();
    }

    return steerLocalToNormalized(QPointF(qCos(angle) * radiusPx,
                                          qSin(angle) * radiusPx),
                                  basisSize);
}

static qreal angleFromOffset(const QPointF &offset, const QSize &basisSize)
{
    if (!basisSize.isValid()) {
        return qAtan2(offset.y(), offset.x());
    }

    const QPointF local = steerOffsetToLocal(offset, basisSize);
    return qAtan2(local.y(), local.x());
}

static QPointF pointFromAngle(qreal angle)
{
    return QPointF(qCos(angle), qSin(angle));
}

static qreal steerTransientProgress(quint64 currentUs, const SteerPolarTransient &transient)
{
    if (!transient.active || transient.durationUs == 0 || currentUs <= transient.startUs) {
        return 0.0;
    }
    return qBound<qreal>(0.0,
                         static_cast<qreal>(currentUs - transient.startUs)
                             / qMax<qreal>(1.0, transient.durationUs),
                         1.0);
}

static qreal steerTransientThetaEase(qreal tau, qreal gamma)
{
    const qreal clamped = clampUnit(tau);
    const qreal exponent = qBound<qreal>(1.0, gamma, 3.4);
    return 1.0 - qPow(1.0 - clamped, exponent);
}

static qreal steerTransientRadiusEase(qreal tau, qreal gamma)
{
    const qreal clamped = clampUnit(tau);
    const qreal smooth = clamped * clamped * (3.0 - 2.0 * clamped);
    return qPow(smooth, qBound<qreal>(0.85, gamma, 2.2));
}

static qreal steerTransientPulse(qreal tau)
{
    const qreal clamped = clampUnit(tau);
    return qMax<qreal>(0.0, 4.0 * clamped * (1.0 - clamped));
}

static SteerPolarTransient buildSteerPolarTransient(bool newTouch,
                                                    SteerIntentMode intent,
                                                    qreal theta0,
                                                    qreal theta1,
                                                    qreal r0Px,
                                                    qreal r1Px,
                                                    qreal angleDelta,
                                                    qreal radiusSeverity,
                                                    qreal combatFactor,
                                                    const SteerHumanStyle &style,
                                                    quint64 nowUs,
                                                    int emitIntervalMs)
{
    SteerPolarTransient transient;
    const qreal angleAbsDeg = qRadiansToDegrees(qAbs(angleDelta));
    if (!newTouch && angleAbsDeg < 1.2 && qAbs(r1Px - r0Px) < 0.8) {
        transient.theta0 = theta0;
        transient.theta1 = theta1;
        transient.r0Px = r0Px;
        transient.r1Px = r1Px;
        return transient;
    }

    transient.active = true;
    transient.theta0 = theta0;
    transient.theta1 = theta1;
    transient.r0Px = r0Px;
    transient.r1Px = r1Px;
    transient.startUs = nowUs > static_cast<quint64>(qMax(1, emitIntervalMs) * 1000)
        ? nowUs - static_cast<quint64>(qMax(1, emitIntervalMs) * 1000)
        : nowUs;
    transient.rGamma = 1.0;

    if (newTouch) {
        transient.kind = static_cast<int>(SteerTransientKind::Engage);
        transient.durationUs = static_cast<quint32>(qBound<qreal>(8000.0,
            9000.0 + (style.padSoftness - 1.0) * 2200.0,
            12000.0));
        transient.thetaGamma = qBound<qreal>(1.8, 2.0 + style.turnAggression * 0.18, 2.5);
        transient.rDipPx = 0.0;
        transient.seatGain = qBound<qreal>(0.75, style.seatPressureGain * 0.92, 1.15);
        return transient;
    }

    switch (intent) {
        case SteerIntentMode::MicroCorrection:
            transient.kind = static_cast<int>(SteerTransientKind::MicroCorrection);
            transient.durationUs = static_cast<quint32>(qBound<qreal>(3000.0,
                3600.0 + angleAbsDeg * 70.0 + radiusSeverity * 1800.0,
                6000.0));
            transient.thetaGamma = qBound<qreal>(1.08, 1.20 + style.turnAggression * 0.12, 1.55);
            transient.rDipPx = 0.0;
            transient.seatGain = qBound<qreal>(0.16, 0.20 + style.turnAggression * 0.08, 0.36);
            break;
        case SteerIntentMode::PanicAlternation:
            transient.kind = static_cast<int>(SteerTransientKind::PanicAlternation);
            transient.durationUs = static_cast<quint32>(qBound<qreal>(2000.0,
                2600.0 + angleAbsDeg * 36.0 + radiusSeverity * 1200.0,
                4200.0));
            transient.thetaGamma = qBound<qreal>(1.0, 1.08 + style.turnAggression * 0.08, 1.26);
            transient.rDipPx = qMax<qreal>(0.0, r1Px * (0.010 + radiusSeverity * 0.010)) * (1.0 - combatFactor * 0.35);
            transient.seatGain = qBound<qreal>(0.18, 0.26 + style.turnAggression * 0.12, 0.44);
            break;
        case SteerIntentMode::CommittedTurn:
            transient.kind = static_cast<int>(SteerTransientKind::Regrip);
            transient.durationUs = static_cast<quint32>(qBound<qreal>(6000.0,
                7200.0 + angleAbsDeg * 95.0 + radiusSeverity * 2600.0,
                12000.0));
            transient.thetaGamma = qBound<qreal>(1.8, 2.0 + style.turnAggression * 0.22, 2.6);
            transient.rDipPx = qMax<qreal>(0.0, r1Px * (0.020 + radiusSeverity * 0.030)) * (1.0 - combatFactor * 0.22);
            transient.seatGain = qBound<qreal>(0.42, 0.55 + style.turnAggression * 0.18, 0.86);
            break;
        case SteerIntentMode::SustainedHold:
        default:
            transient.kind = static_cast<int>(SteerTransientKind::Regrip);
            transient.durationUs = static_cast<quint32>(qBound<qreal>(4000.0,
                4600.0 + angleAbsDeg * 64.0 + radiusSeverity * 1400.0,
                7000.0));
            transient.thetaGamma = qBound<qreal>(1.25, 1.38 + style.turnAggression * 0.10, 1.75);
            transient.rDipPx = qMax<qreal>(0.0, r1Px * 0.012);
            transient.seatGain = qBound<qreal>(0.22, 0.28 + style.turnAggression * 0.08, 0.46);
            break;
    }

    return transient;
}

static SteerEvalState evalSteerPolarTransient(const SteerPolarTransient &transient,
                                              quint64 currentUs,
                                              qreal thetaFallback,
                                              qreal radiusFallback)
{
    SteerEvalState state;
    if (!transient.active) {
        state.theta = thetaFallback;
        state.rPx = radiusFallback;
        return state;
    }

    const qreal tau = steerTransientProgress(currentUs, transient);
    const qreal thetaEase = steerTransientThetaEase(tau, transient.thetaGamma);
    const qreal radiusEase = steerTransientRadiusEase(tau, transient.rGamma);
    const qreal pulse = steerTransientPulse(tau) * qMax<qreal>(0.0, transient.seatGain);
    state.theta = wrapRadians(transient.theta0 + wrapRadians(transient.theta1 - transient.theta0) * thetaEase);
    state.rPx = qMax<qreal>(0.0,
        transient.r0Px
            + (transient.r1Px - transient.r0Px) * radiusEase
            - transient.rDipPx * steerTransientPulse(tau));
    if (transient.kind == static_cast<int>(SteerTransientKind::Engage)) {
        state.seatPulse = pulse;
        state.regripPulse = 0.0;
    } else {
        state.seatPulse = 0.0;
        state.regripPulse = pulse;
    }
    return state;
}

static SteerPostureField sampleSteerPostureField(const SteerHumanStyle &style,
                                                 const QPointF &direction,
                                                 qreal fastLoad,
                                                 qreal slowLoad,
                                                 qreal combatFactor)
{
    SteerPostureField field;
    if (qFuzzyIsNull(direction.x()) && qFuzzyIsNull(direction.y())) {
        return field;
    }
    const QPointF postureAxis = pointFromAngle(style.mountAngleRad);
    const QPointF postureNormal = perpendicular(postureAxis);
    const qreal loadBlend = clampUnit(fastLoad * 0.58 + slowLoad * 0.42);
    const qreal combatBlend = clampUnit(combatFactor);
    const qreal directionAngle = wrapRadians(qAtan2(direction.y(), direction.x()));

    qreal reachSamples[8] = {};
    qreal pressureSamples[8] = {};
    qreal majorSamples[8] = {};
    qreal minorSamples[8] = {};
    qreal orientationSamples[8] = {};
    for (int i = 0; i < 8; ++i) {
        const qreal sectorAngle = -M_PI + (kTau / 8.0) * i;
        const QPointF sectorDirection = pointFromAngle(sectorAngle);
        const qreal projection = QPointF::dotProduct(sectorDirection, postureAxis);
        const qreal orthogonal = QPointF::dotProduct(sectorDirection, postureNormal);
        const qreal diagonal = qAbs(sectorDirection.x() * sectorDirection.y());
        const qreal ellipseReach = qSqrt(qPow(sectorDirection.x() * style.reachEllipseX, 2.0)
            + qPow(sectorDirection.y() * style.reachEllipseY, 2.0));
        reachSamples[i] = qBound<qreal>(0.88,
            (1.0
                + style.reachBiasX * sectorDirection.x() * 0.72
                + style.reachBiasY * sectorDirection.y() * 0.80
                + style.diagonalReachBias * diagonal * 1.10
                + projection * 0.040
                - qAbs(orthogonal) * 0.014)
            * qBound<qreal>(0.94, ellipseReach, 1.12),
            1.18);
        pressureSamples[i] = qBound<qreal>(-0.018,
            projection * 0.010 - qAbs(orthogonal) * 0.002,
            0.022);
        majorSamples[i] = qBound<qreal>(0.86,
            1.0 + (style.padSoftness - 1.0) * 0.16 + projection * 0.030,
            1.16);
        minorSamples[i] = qBound<qreal>(0.84,
            1.0 + (style.rollPreference - 1.0) * 0.14 + orthogonal * 0.055,
            1.16);
        orientationSamples[i] = qBound<qreal>(-520.0,
            projection * 210.0 + orthogonal * 280.0 * style.rollPreference,
            520.0);
    }

    const qreal sectorPosition = (directionAngle + M_PI) / (kTau / 8.0);
    const int lowerIndex = static_cast<int>(qFloor(sectorPosition)) & 7;
    const int upperIndex = (lowerIndex + 1) & 7;
    const qreal interp = clampUnit(sectorPosition - qFloor(sectorPosition));
    auto lerpSector = [&](const qreal (&values)[8]) {
        return values[lowerIndex] * (1.0 - interp) + values[upperIndex] * interp;
    };

    field.reachScale = qBound<qreal>(0.88,
        lerpSector(reachSamples)
        * (0.98 + slowLoad * 0.05)
        * (1.0 - combatBlend * 0.025),
        1.18);
    field.pressureBias = qBound<qreal>(-0.018,
        lerpSector(pressureSamples) + slowLoad * 0.012 - combatBlend * 0.006,
        0.022);
    field.majorScale = qBound<qreal>(0.86,
        lerpSector(majorSamples) + loadBlend * 0.05 - combatBlend * 0.035,
        1.16);
    field.minorScale = qBound<qreal>(0.84,
        lerpSector(minorSamples) + loadBlend * 0.04 - combatBlend * 0.028,
        1.16);
    field.orientationBias = qBound<qreal>(-520.0,
        lerpSector(orientationSamples) + slowLoad * 90.0 - combatBlend * 70.0,
        520.0);
    field.rollMix = qBound<qreal>(0.82,
        1.0 + (style.rollPreference - 1.0) * 0.50
            + QPointF::dotProduct(direction, postureAxis) * 0.10
            - combatBlend * 0.06,
        1.18);
    return field;
}

static QPointF quadraticBezierPoint(const QPointF &start,
                                    const QPointF &control,
                                    const QPointF &end,
                                    qreal progress)
{
    const qreal t = clampUnit(progress);
    const qreal inv = 1.0 - t;
    return start * (inv * inv) + control * (2.0 * inv * t) + end * (t * t);
}

static void buildSteerWheelQueue(const QPointF &start,
                                 const QPointF &end,
                                 const QPointF &centerPos,
                                 const QSize &basisSize,
                                 qreal distanceStep,
                                 quint32 lowestTimer,
                                 quint32 highestTimer,
                                 const KeyMap::TouchDragParams &touch,
                                 const TouchRuntime::SampleConfig &touchConfig,
                                 QQueue<QPointF> &queuePos,
                                 QQueue<quint32> &queueTimer,
                                 QQueue<float> &queuePressure,
                                 bool append,
                                 bool settling)
{
    if (!append) {
        queuePos.clear();
        queueTimer.clear();
        queuePressure.clear();
    }
    if (distanceStep <= 0.0) {
        return;
    }

    const qreal pathDistance = QLineF(start, end).length();
    if (pathDistance <= 0.0) {
        return;
    }

    const qreal basisShortEdge = qMax(1, qMin(basisSize.width(), basisSize.height()));
    const int sampleCount = qMax(settling ? 4 : 6, qCeil(pathDistance / distanceStep));
    const qreal startRadiusPx = offsetLengthInPixels(start - centerPos, basisSize);
    const qreal endRadiusPx = offsetLengthInPixels(end - centerPos, basisSize);
    const bool leavingCenter = startRadiusPx <= basisShortEdge * 0.06;
    const qreal anchorBias = configAnchorBias(touchConfig);
    const qreal responsivenessBias = configResponsivenessBias(touchConfig);
    const quint32 seed = buildStrokeSeed(start, end, lowestTimer, highestTimer);
    const QPointF rollOffset = steerThumbRollOffset(end - centerPos, basisSize, anchorBias);
    const qreal gripDriftPx = basisShortEdge
        * (settling ? 0.0010 : 0.0018)
        * (0.84 + responsivenessBias * 0.14 - anchorBias * 0.10);
    const qreal arcDriftPx = basisShortEdge
        * (settling ? 0.0016 : 0.0034)
        * (0.76 + responsivenessBias * 0.18 + anchorBias * 0.08);
    const float downPressure = qBound(0.0f, touch.downPressure, 1.0f);
    const float movePressure = qBound(0.0f, touch.movePressure, 1.0f);
    const QPointF startFromCenter = normalizedTangent(centerPos, start);
    const QPointF endFromCenter = normalizedTangent(centerPos, end);
    const qreal turnSeverity = clampUnit((1.0 - qBound<qreal>(-1.0,
        QPointF::dotProduct(startFromCenter, endFromCenter), 1.0)) * 0.5);
    const QPointF pathTangent = normalizedTangent(start, end);
    const QPointF pathNormal = perpendicular(pathTangent);

    for (int index = 1; index <= sampleCount; ++index) {
        const qreal progress = static_cast<qreal>(index) / sampleCount;
        const qreal eased = settling ? smoothStep01(progress) : easeInOutSine(progress);
        QPointF pos;
        if (leavingCenter) {
            const QPointF control = start
                + (end - start) * (settling ? 0.56 : 0.34)
                + rollOffset * (settling ? 0.44 : 0.82);
            pos = quadraticBezierPoint(start, control, end, eased);
        } else {
            const qreal inwardPx = basisShortEdge
                * (settling ? 0.010 : 0.017)
                * (0.58 + turnSeverity * 0.72 + anchorBias * 0.10);
            const qreal lateralPx = basisShortEdge
                * (settling ? 0.009 : 0.015)
                * (0.42 + turnSeverity * 0.66 + responsivenessBias * 0.14);
            const qreal leadPx = basisShortEdge
                * (settling ? 0.004 : 0.008)
                * (0.38 + responsivenessBias * 0.18);
            const QPointF controlOffset = normalizedPixelOffset(
                (-endFromCenter) * inwardPx
                + pathNormal * harmonicNoise(seed ^ 0x85EBCA6Bu, 0.23 + progress * 0.21, lateralPx, 0.37)
                + pathTangent * harmonicNoise(seed ^ 0xC2B2AE35u, 0.31 + progress * 0.17, leadPx, 0.89),
                basisSize);
            const QPointF control = start
                + (end - start) * (settling ? 0.54 : 0.46)
                + controlOffset
                + rollOffset * (settling ? 0.10 : 0.18);
            pos = quadraticBezierPoint(start, control, end, eased);
        }

        const qreal driftFade = settling
            ? qBound<qreal>(0.10, 0.34 - smoothStep01(progress) * 0.22, 0.34)
            : qBound<qreal>(0.18, 0.62 - smoothStep01(progress) * 0.30, 0.62);
        const QPointF radial = endFromCenter;
        const QPointF normal = perpendicular(radial);
        const qreal gripDrift = harmonicNoise(seed ^ 0xA341316Cu, progress, gripDriftPx * driftFade, 0.21)
            / basisShortEdge;
        const qreal arcDrift = harmonicNoise(seed ^ 0xC8013EA4u, progress, arcDriftPx * driftFade, 0.67)
            / basisShortEdge;
        const qreal microShake = harmonicNoise(seed ^ 0x3C6EF372u,
                                               progress * (settling ? 1.25 : 1.65),
                                               arcDriftPx * (settling ? 0.24 : 0.34) * driftFade,
                                               1.37) / basisShortEdge;
        pos += radial * gripDrift;
        pos += normal * (arcDrift + microShake);
        pos = clampUnitPoint(pos);

        const qreal pressureProgress = settling
            ? qBound<qreal>(0.58, 0.68 + progress * 0.32, 1.0)
            : qBound<qreal>(0.0, progress * 0.82, 1.0);
        const float pressure = settling
            ? qMax(movePressure * 0.97f, buildStrokePressure(pressureProgress, downPressure, movePressure, touchConfig))
            : buildStrokePressure(pressureProgress, downPressure, movePressure, touchConfig);

        queuePos.enqueue(pos);
        queueTimer.enqueue(buildStrokeDelay(progress, lowestTimer, highestTimer));
        queuePressure.enqueue(pressure);
    }
}

static float buildStrokePressure(qreal progress, float downPressure, float movePressure,
                                 const TouchRuntime::SampleConfig &config)
{
    const qreal baseDown = clampUnit(downPressure);
    const qreal baseMove = clampUnit(movePressure);
    const qreal progress01 = clampUnit(progress);
    const qreal settle = smoothStep01(progress01 / 0.32);
    const qreal responsivenessBias = configResponsivenessBias(config);
    const qreal anchorBias = configAnchorBias(config);
    const bool anchoredStroke = anchorBias >= 0.78 && config.orientationMode != TouchRuntime::TOM_FOLLOW_MOTION;
    qreal impactWeight = 0.42;
    qreal accentWeight = 0.18;
    qreal sustainDrop = 0.06;
    switch (config.motionProfile) {
        case TouchRuntime::TMP_STABLE:
            impactWeight = 0.28;
            accentWeight = 0.08;
            sustainDrop = 0.03;
            break;
        case TouchRuntime::TMP_RESPONSIVE:
            impactWeight = 0.54;
            accentWeight = 0.14;
            sustainDrop = 0.05;
            break;
        case TouchRuntime::TMP_CUSTOM:
        case TouchRuntime::TMP_NATURAL:
        default:
            break;
    }
    if (config.orientationMode == TouchRuntime::TOM_FIXED) {
        impactWeight *= 0.88;
        accentWeight *= 0.70;
        sustainDrop *= 0.75;
    } else if (config.orientationMode == TouchRuntime::TOM_FOLLOW_MOTION) {
        accentWeight *= 1.12;
    }
    impactWeight = qMax<qreal>(0.16, impactWeight + responsivenessBias * 0.10 - anchorBias * 0.06);
    accentWeight = qMax<qreal>(0.04, accentWeight + responsivenessBias * 0.06 - anchorBias * 0.05);
    sustainDrop = qBound<qreal>(0.02, sustainDrop + responsivenessBias * 0.02 - anchorBias * 0.025, 0.14);
    if (anchoredStroke) {
        impactWeight *= 0.72;
        accentWeight *= 0.48;
        sustainDrop *= 0.48;
    } else {
        impactWeight *= 1.08;
        accentWeight *= 1.12;
        sustainDrop *= 0.84;
    }
    const qreal anchorFloor = anchoredStroke
        ? qMin<qreal>(1.0, qMax(baseMove * (0.94 + anchorBias * 0.05), baseDown + 0.04))
        : qMin<qreal>(1.0, qMax(baseMove * (0.88 + responsivenessBias * 0.06), baseDown + 0.02));
    const qreal target = qMax(baseDown + (baseMove - baseDown) * settle, anchorFloor);
    qreal peak = qMin<qreal>(1.0,
        qMax(baseDown, baseMove) + (anchoredStroke ? 0.08 : 0.11)
        + responsivenessBias * (anchoredStroke ? 0.02 : 0.05)
        + anchorBias * (anchoredStroke ? 0.04 : 0.02));
    peak = qMax<qreal>(peak, qMin<qreal>(1.0, target + (anchoredStroke ? 0.03 : 0.06)));
    const qreal impact = gaussianPulse(progress01,
                                       anchoredStroke ? 0.10 : 0.12,
                                       anchoredStroke ? 0.12 : 0.10);
    const qreal sustain = 1.0 - sustainDrop * smoothStep01(progress01);
    const qreal accent = anchoredStroke
        ? qSin(M_PI * progress01) * accentWeight
        : qSin(M_PI * progress01) * accentWeight
            + qSin(2.0 * M_PI * progress01 + 0.45) * (accentWeight * 0.28);
    const qreal enriched = target * sustain + (peak - target) * (impactWeight * impact + accent);
    return static_cast<float>(clampUnit(enriched));
}

static quint32 buildStrokeDelay(qreal progress, quint32 lowestTimer, quint32 highestTimer)
{
    if (highestTimer <= lowestTimer) {
        return qMax<quint32>(1, lowestTimer);
    }

    const qreal centerWeight = 1.0 - qAbs(clampUnit(progress) * 2.0 - 1.0);
    const qreal eased = 1.0 - qPow(centerWeight, 1.35);
    return qMax<quint32>(1, static_cast<quint32>(qRound(lowestTimer + (highestTimer - lowestTimer) * eased)));
}

static float buildContinuousMovePressure(const QPointF &distanceRaw,
                                         const QSize &showSize,
                                         const KeyMap::TouchDragParams &touch,
                                         const TouchRuntime::SampleConfig &config)
{
    const qreal reference = qMax(1, qMax(showSize.width(), showSize.height()));
    const bool freeLookGesture = config.gestureKind == TouchRuntime::TGK_FREE_LOOK
        || config.gestureKind == TouchRuntime::TGK_ANCHORED_LOOK;
    const qreal verticalCompensation = freeLookGesture
        ? qMax<qreal>(1.0, static_cast<qreal>(qMax(1, showSize.width()))
            / qMax<qreal>(1.0, static_cast<qreal>(qMax(1, showSize.height()))))
        : 1.0;
    const QPointF weightedDistance(distanceRaw.x(), distanceRaw.y() * verticalCompensation);
    const qreal distanceGain = freeLookGesture ? 34.0 : 18.0;
    const qreal normalizedDistance = qBound<qreal>(0.0, QLineF(QPointF(), weightedDistance).length() / reference * distanceGain, 1.0);
    const qreal impulse = smoothStep01(normalizedDistance);
    const qreal responsivenessBias = configResponsivenessBias(config);
    const qreal anchorBias = configAnchorBias(config);
    const qreal lookBias = configLookBias(config);
    const qreal baseDown = clampUnit(touch.downPressure);
    const qreal baseMove = clampUnit(touch.movePressure);
    qreal peak = qMin<qreal>(1.0,
        qMax(baseMove, baseDown) + 0.08 + anchorBias * 0.10 - lookBias * 0.04);
    qreal sustainFloor = 0.88 + anchorBias * 0.10 - lookBias * 0.10;
    qreal impulseGain = 0.92 + responsivenessBias * 0.18 + lookBias * 0.10 - anchorBias * 0.14;
    switch (config.motionProfile) {
        case TouchRuntime::TMP_STABLE:
            sustainFloor = 0.95;
            impulseGain = 0.72;
            break;
        case TouchRuntime::TMP_RESPONSIVE:
            sustainFloor = 0.86;
            impulseGain = 1.14;
            break;
        case TouchRuntime::TMP_CUSTOM:
        case TouchRuntime::TMP_NATURAL:
        default:
            break;
    }
    if (freeLookGesture) {
        sustainFloor += 0.035 + lookBias * 0.045 + responsivenessBias * 0.018;
        peak += 0.065 + lookBias * 0.050 + responsivenessBias * 0.024;
        impulseGain *= 1.18 + responsivenessBias * 0.08 + lookBias * 0.04;
    }
    if (config.orientationMode == TouchRuntime::TOM_FIXED) {
        sustainFloor += 0.04;
        impulseGain *= 0.82;
    } else if (config.orientationMode == TouchRuntime::TOM_FOLLOW_MOTION) {
        impulseGain *= 1.09;
    }
    if (lookBias > 0.01) {
        sustainFloor += 0.065 + lookBias * 0.09 - anchorBias * 0.02;
        peak += 0.05 + lookBias * 0.06;
        impulseGain *= 1.05;
    }
    sustainFloor = clampUnit(sustainFloor);
    peak = clampUnit(qMax(peak, qMax(baseMove, baseDown) + 0.02));
    impulseGain = qMax<qreal>(0.40, impulseGain);
    const qreal sustainCurve = qBound<qreal>(0.56, 0.70 + anchorBias * 0.16 - lookBias * 0.12, 0.90);
    const qreal sustain = sustainFloor + (1.0 - sustainFloor) * qPow(impulse, sustainCurve);
    qreal baseFloor = baseMove * sustain;
    if (lookBias > 0.01) {
        qreal seatLift = qBound<qreal>(0.0, 0.030 + lookBias * 0.042 - anchorBias * 0.008, 0.070);
        qreal microSettleGain = 1.60 + lookBias * 0.70;
        if (freeLookGesture) {
            seatLift = qBound<qreal>(0.0,
                                     seatLift + 0.016 + responsivenessBias * 0.020,
                                     0.110);
            microSettleGain += 0.85 + responsivenessBias * 0.30;
        }
        const qreal microSettle = smoothStep01(qMin<qreal>(1.0, normalizedDistance * microSettleGain));
        baseFloor = clampUnit(baseFloor + seatLift * (0.58 + 0.42 * microSettle));
    }
    return static_cast<float>(clampUnit(baseFloor + (peak - qMax(baseMove, baseFloor)) * impulse * impulseGain));
}

static float buildContinuousMovePressure(const QPointF &distanceRaw,
                                         const QSize &showSize,
                                         const KeyMap::DelayClickNode::TouchTapParams &touch,
                                         const TouchRuntime::SampleConfig &config)
{
    const qreal reference = qMax(1, qMax(showSize.width(), showSize.height()));
    const qreal normalizedDistance = qBound<qreal>(0.0, QLineF(QPointF(), distanceRaw).length() / reference * 18.0, 1.0);
    const qreal impulse = smoothStep01(normalizedDistance);
    const qreal responsivenessBias = configResponsivenessBias(config);
    const qreal anchorBias = configAnchorBias(config);
    const qreal baseMove = qMin<qreal>(1.0, qMax(clampUnit(touch.downPressure), clampUnit(touch.peak * 0.78)));
    const qreal peak = qMin<qreal>(1.0, qMax(baseMove, clampUnit(touch.peak)) + 0.04 + anchorBias * 0.05);
    qreal sustainFloor = 0.90 + anchorBias * 0.08 - responsivenessBias * 0.04;
    qreal impulseGain = 0.82 + responsivenessBias * 0.10 - anchorBias * 0.08;
    switch (config.motionProfile) {
        case TouchRuntime::TMP_STABLE:
            sustainFloor = 0.96;
            impulseGain = 0.68;
            break;
        case TouchRuntime::TMP_RESPONSIVE:
            sustainFloor = 0.90;
            impulseGain = 0.92;
            break;
        case TouchRuntime::TMP_CUSTOM:
        case TouchRuntime::TMP_NATURAL:
        default:
            break;
    }
    if (config.orientationMode == TouchRuntime::TOM_FIXED) {
        sustainFloor += 0.02;
        impulseGain *= 0.84;
    }
    sustainFloor = clampUnit(sustainFloor);
    impulseGain = qMax<qreal>(0.32, impulseGain);
    const qreal sustain = sustainFloor + (1.0 - sustainFloor) * qPow(impulse, qBound<qreal>(0.60, 0.70 + anchorBias * 0.14, 0.88));
    return static_cast<float>(clampUnit(baseMove * sustain + (peak - baseMove) * impulse * impulseGain));
}

static float buildStrokeStartPressure(const QSize &showSize,
                                      const KeyMap::TouchDragParams &touch,
                                      const TouchRuntime::SampleConfig &config)
{
    const qreal down = clampUnit(touch.downPressure);
    const qreal seated = buildContinuousMovePressure(QPointF(), showSize, touch, config);
    const qreal lookBias = configLookBias(config);
    const qreal blend = qBound<qreal>(0.40,
                                      0.52 + configAnchorBias(config) * 0.10 - lookBias * 0.03,
                                      0.74);
    qreal startPressure = down + (seated - down) * blend;
    if (lookBias > 0.01) {
        startPressure += qBound<qreal>(0.0, 0.020 + lookBias * 0.028, 0.052);
    }
    return static_cast<float>(clampUnit(startPressure));
}

static qreal normalizedMotionEnvelope(const TouchRuntime::SlotState &slotState,
                                      const QPoint &absolutePos,
                                      const TouchRuntime::SampleConfig &config)
{
    if (!slotState.hasPosition) {
        return 0.0;
    }

    const qreal delta = TouchRuntime::distance(slotState.lastPos, absolutePos);
    const qreal reference = qMax<qreal>(12.0, config.minMoveDistance * 18.0);
    return clampUnit(delta / reference);
}

static QPointF applyPositionJitter(const QPointF &relativePos,
                                    const KeyMap::TouchProfile *profile,
                                    quint32 noiseSeed,
                                    quint32 sampleIndex)
{
    if (!profile) {
        return relativePos;
    }

    const qreal slowX = harmonicNoise(noiseSeed ^ 0x4CF5AD43u, static_cast<qreal>(sampleIndex) * 0.041,
                                      profile->positionJitter.x() * 0.62, 0.19);
    const qreal fastX = harmonicNoise(noiseSeed ^ 0x7F4A7C15u, static_cast<qreal>(sampleIndex) * 0.173,
                                      profile->positionJitter.x() * 0.28, 1.07);
    const qreal slowY = harmonicNoise(noiseSeed ^ 0x9E3779B9u, static_cast<qreal>(sampleIndex) * 0.039,
                                      profile->positionJitter.y() * 0.64, 0.63);
    const qreal fastY = harmonicNoise(noiseSeed ^ 0x68E31DA4u, static_cast<qreal>(sampleIndex) * 0.167,
                                      profile->positionJitter.y() * 0.26, 1.41);

    QPointF pos = relativePos;
    pos.rx() = qBound<qreal>(0.0, pos.x() + slowX + fastX, 1.0);
    pos.ry() = qBound<qreal>(0.0, pos.y() + slowY + fastY, 1.0);
    return pos;
}

static quint16 buildOrientationRequest(const KeyMap::TouchProfile *profile,
                                        const TouchRuntime::SampleConfig &config,
                                        const TouchRuntime::SlotState &slotState,
                                        const QPoint &absolutePos,
                                        qreal pressureShape,
                                        qreal motionShape,
                                        quint32 noiseSeed,
                                        quint32 sampleIndex)
{
    if (!profile) {
        return 0;
    }

    if (config.orientationMode == TouchRuntime::TOM_FOLLOW_MOTION) {
        return 0;
    }

    const qreal responsivenessBias = configResponsivenessBias(config);
    const qreal anchorBias = configAnchorBias(config);
    const bool stableProfile = config.motionProfile == TouchRuntime::TMP_STABLE;
    const int base = profile->azimuthDefault > 0
        ? profile->azimuthDefault
        : (stableProfile ? 0 : 9000);
    const qreal jitter = profile->azimuthJitter
        * (stableProfile
            ? qMax<qreal>(0.08, 0.12 + pressureShape * 0.14 + motionShape * (0.06 + responsivenessBias * 0.04) - anchorBias * 0.04)
            : qMax<qreal>(0.18, 0.30 + pressureShape * 0.42 + motionShape * (0.18 + responsivenessBias * 0.12) - anchorBias * 0.10));
    int orientation = base;
    if (config.orientationMode == TouchRuntime::TOM_HALF_RANGE && slotState.hasPosition) {
        const quint16 motionOrientation = TouchRuntime::pickOrientation(config, slotState, absolutePos, 0, static_cast<quint16>(base));
        const qreal motionBlend = stableProfile
            ? qBound<qreal>(0.02, 0.03 + 0.05 * motionShape + responsivenessBias * 0.03 - anchorBias * 0.02, 0.10)
            : qBound<qreal>(0.12, 0.16 + 0.16 * motionShape + responsivenessBias * 0.08 - anchorBias * 0.06, 0.42);
        orientation = qRound(base * (1.0 - motionBlend) + motionOrientation * motionBlend);
    }
    orientation += qRound(sampleNoise(noiseSeed ^ 0x7F4A7C15u, sampleIndex, jitter, 0.41));
    return static_cast<quint16>(qBound(0, orientation, 18000));
}

static TouchRuntime::SampleRequest buildSampleRequest(const KeyMap::TouchProfile *profile,
                                                      const TouchRuntime::SampleConfig &config,
                                                      const TouchRuntime::SlotState &slotState,
                                                      const QPoint &absolutePos,
                                                      float pressure,
                                                      quint32 noiseSeed,
                                                      quint32 sampleIndex)
{
    TouchRuntime::SampleRequest request;
    request.pressure = pressure;
    const qreal pressureShape = qPow(clampUnit(pressure), 0.62);
    const qreal motionShape = normalizedMotionEnvelope(slotState, absolutePos, config);
    const qreal settleShape = smoothStep01(qMin<qreal>(1.0, static_cast<qreal>(sampleIndex) / 5.0));
    const qreal responsivenessBias = configResponsivenessBias(config);
    const qreal anchorBias = configAnchorBias(config);
    const qreal lookBias = configLookBias(config);
    const bool freeLookGesture = config.gestureKind == TouchRuntime::TGK_FREE_LOOK
        || config.gestureKind == TouchRuntime::TGK_ANCHORED_LOOK;
    const qreal lookContactBoost = freeLookGesture
        ? qBound<qreal>(0.0,
                        0.08 + pressureShape * 0.08 + motionShape * 0.18 + responsivenessBias * 0.05,
                        0.34)
        : 0.0;
    const bool freshContact = !slotState.hasPosition || sampleIndex <= 2;

    if (config.touchMajorDefault > 0) {
        const qreal jitter = profile
            ? profile->majorJitter * qMax<qreal>(0.14,
                0.22 + pressureShape * (0.38 - lookBias * 0.10)
                + motionShape * (0.10 + responsivenessBias * 0.08 - lookBias * 0.06 + lookContactBoost * 0.55)
                - anchorBias * 0.08)
            : 0.0;
        qreal scale = qMax<qreal>(freeLookGesture ? 0.62 : 0.50,
            0.78 + pressureShape * (0.16 + anchorBias * 0.08 - lookBias * 0.10)
            + motionShape * (anchorBias * 0.05 - lookBias * 0.08 + lookContactBoost * 0.72)
            + settleShape * (0.02 + anchorBias * 0.02 - lookBias * 0.02 + lookContactBoost * 0.22)
            + lookContactBoost * (0.26 + responsivenessBias * 0.08));
        if (lookBias > 0.01 && !freeLookGesture) {
            scale -= lookBias * (freshContact ? 0.18 : 0.09);
        } else if (lookBias > 0.01) {
            scale += lookBias * (freshContact ? 0.05 : 0.025);
        }
        request.touchMajor = static_cast<quint16>(qMax(1, qRound(config.touchMajorDefault * scale
            + sampleNoise(noiseSeed ^ 0xB5297A4Du, sampleIndex, jitter, 0.11))));
    }
    if (config.touchMinorDefault > 0) {
        const qreal jitter = profile
            ? profile->minorJitter * qMax<qreal>(0.14,
                0.24 + pressureShape * (0.36 - lookBias * 0.08)
                + motionShape * (0.10 + responsivenessBias * 0.06 + lookContactBoost * 0.48)
                - anchorBias * 0.07)
            : 0.0;
        qreal scale = qMax<qreal>(freeLookGesture ? 0.66 : 0.54,
            0.82 + pressureShape * (0.12 + anchorBias * 0.04 - lookBias * 0.06)
            + motionShape * (lookBias * 0.04 - anchorBias * 0.08 + lookContactBoost * 0.58)
            + settleShape * (0.02 + responsivenessBias * 0.01 - lookBias * 0.01 + lookContactBoost * 0.18)
            + lookContactBoost * (0.22 + responsivenessBias * 0.06));
        if (lookBias > 0.01 && !freeLookGesture) {
            scale -= lookBias * (freshContact ? 0.12 : 0.06);
        } else if (lookBias > 0.01) {
            scale += lookBias * (freshContact ? 0.035 : 0.018);
        }
        request.touchMinor = static_cast<quint16>(qMax(1, qRound(config.touchMinorDefault * scale
            + sampleNoise(noiseSeed ^ 0x68E31DA4u, sampleIndex, jitter, 0.77))));
    }
    request.orientation = buildOrientationRequest(profile, config, slotState, absolutePos,
                                                  pressureShape, motionShape, noiseSeed, sampleIndex);
    return request;
}

}

InputConvertGame::InputConvertGame(Controller *controller) : InputConvertNormal(controller) {
    m_defaultTouchSampleConfig = TouchRuntime::defaultConfig(TouchRuntime::TMP_NATURAL);
    for (int i = 0; i < MULTI_TOUCH_MAX_NUM; ++i) {
        m_touchSlotConfigs[i] = m_defaultTouchSampleConfig;
        TouchRuntime::buildRuntime(m_touchSlotConfigs[i], &m_touchSlotRuntimes[i]);
        m_touchSlotConfigured[i] = false;
    }

    m_ctrlSteerWheel.delayData.timer = new QTimer(this);
    m_ctrlSteerWheel.delayData.timer->setSingleShot(true);
    m_ctrlSteerWheel.delayData.timer->setTimerType(Qt::PreciseTimer);
    connect(m_ctrlSteerWheel.delayData.timer, &QTimer::timeout, this, &InputConvertGame::onSteerWheelTimer);
    m_ctrlSteerWheel.delayData.releaseTimer = new QTimer(this);
    m_ctrlSteerWheel.delayData.releaseTimer->setSingleShot(true);
    m_ctrlSteerWheel.delayData.releaseTimer->setTimerType(Qt::PreciseTimer);
    connect(m_ctrlSteerWheel.delayData.releaseTimer, &QTimer::timeout, this, &InputConvertGame::onSteerWheelReleaseTimer);

    m_dragDelayData.timer = new QTimer(this);
    m_dragDelayData.timer->setSingleShot(true);
    connect(m_dragDelayData.timer, &QTimer::timeout, this, &InputConvertGame::onDragTimer);

    m_ctrlMouseMove.continuousTimer = new QTimer(this);
    m_ctrlMouseMove.continuousTimer->setSingleShot(true);
    m_ctrlMouseMove.continuousTimer->setTimerType(Qt::PreciseTimer);
    connect(m_ctrlMouseMove.continuousTimer, &QTimer::timeout, this, &InputConvertGame::onFreeLookTimer);

    m_singlePointTimer = new QTimer(this);
    m_singlePointTimer->setSingleShot(false);
    m_singlePointTimer->setTimerType(Qt::PreciseTimer);
    m_singlePointTimer->setInterval(kSinglePointTimerIntervalMs);
    connect(m_singlePointTimer, &QTimer::timeout, this, &InputConvertGame::onSinglePointTimer);
}

InputConvertGame::~InputConvertGame() {}

void InputConvertGame::releaseAllTouchesForReset()
{
    appendTransportProbeLog(QStringLiteral("TOUCH_LIFECYCLE_PROBE reset-begin active=%1 gameMap=%2 aiSession=%3")
                                .arg(activeTouchContactCount())
                                .arg(m_gameMap ? 1 : 0)
                                .arg(QString::number(m_aiAimSessionId)));
    cancelAllTouchesForRecovery();
    m_gameMap = false;
    m_needBackMouseMove = false;
    hideMouseCursor(false);
    emit grabCursor(false);
    appendTransportProbeLog(QStringLiteral("TOUCH_LIFECYCLE_PROBE reset-end active=%1 gameMap=%2 aiSession=%3")
                                .arg(activeTouchContactCount())
                                .arg(m_gameMap ? 1 : 0)
                                .arg(QString::number(m_aiAimSessionId)));
}

void InputConvertGame::mouseEvent(const qsc::MouseInputSnapshot &snapshot, const qsc::ControlSemanticsContext &context)
{
    const qsc::MouseInputSnapshot *from = &snapshot;
    const QSize frameSize = context.controlFrameSize;

    // 处理开关按键
    if (m_keyMap.isSwitchOnKeyboard() == false && m_keyMap.getSwitchKey() == static_cast<int>(from->button())) {
        if (from->type() != QEvent::MouseButtonPress) {
            return;
        }
        updateContext(context);
        if (!switchGameMap()) {
            m_needBackMouseMove = false;
        }
        return;
    }

    if (!m_needBackMouseMove && m_gameMap) {
        updateContext(context);
        // mouse move
        if (m_keyMap.isValidMouseMoveMap()) {
            if (from->type() == QEvent::MouseMove
                    && hasRecentRawMouseMoveInput(TouchRuntime::nowUs())) {
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
                m_ctrlMouseMove.lastPos = from->localPos();
#else
                m_ctrlMouseMove.lastPos = from->position();
#endif
                return;
            }
            if (processMouseMove(from)) {
                return;
            }
        }
        // mouse click
        if (processMouseClick(from)) {
            return;
        }
    }
    InputConvertNormal::mouseEvent(*from, context);
}

void InputConvertGame::mouseRawRelativeEvent(const QPointF &delta, const qsc::ControlSemanticsContext &context)
{
    if (qAbs(delta.x()) < 1e-9 && qAbs(delta.y()) < 1e-9) {
        return;
    }

    if (m_needBackMouseMove || !m_gameMap || !m_keyMap.isValidMouseMoveMap()) {
        return;
    }

    updateContext(context);

    const quint64 currentUs = TouchRuntime::nowUs();
    m_ctrlMouseMove.lastRawMoveUs = currentUs;
    if (m_aiAimSuppressMouseMove && !m_aiAimCoexistWithManualView) {
        return;
    }
    if (isMouseMoveInputQuarantined(currentUs)) {
        return;
    }
    if (m_ctrlMouseMove.rawPacketsToDrop > 0) {
        --m_ctrlMouseMove.rawPacketsToDrop;
        m_ctrlMouseMove.lastPos = QPointF();
        return;
    }
    if (m_aiAimSuppressMouseMove) {
        m_aiAimManualInputWhileActive = true;
    }
    processMouseMoveDelta(delta, currentUs);
}

void InputConvertGame::postAiViewControlDelta(const QPointF &deltaNorm,
                                              const qsc::ControlSemanticsContext &context,
                                              quint64 sessionId)
{
    if (qAbs(deltaNorm.x()) < 1e-9 && qAbs(deltaNorm.y()) < 1e-9) {
        return;
    }

    if (m_needBackMouseMove || !m_gameMap || !m_keyMap.isValidMouseMoveMap()) {
        return;
    }

    updateContext(context);
    if (!m_aiAimSuppressMouseMove) {
        if (!m_aiAimCoexistWithManualView) {
            stopIndependentAiAimTouch(true);
            if (m_ctrlMouseMove.touching && m_ctrlMouseMove.ownerKind == MouseMoveOwnerKind::AiAim) {
                stopMouseMoveTimer();
                stopFreeLookContinuousTimer();
                mouseMoveStopTouch(false, true);
            }
        }
        return;
    }
    if (m_aiAimSessionId != sessionId) {
        return;
    }
    if (m_aiAimCoexistWithManualView) {
        postIndependentAiAimViewDelta(deltaNorm);
        return;
    }
    if (!m_aiAimCoexistWithManualView
        && m_ctrlMouseMove.touching
        && m_ctrlMouseMove.ownerKind != MouseMoveOwnerKind::AiAim) {
        const quint64 currentUs = TouchRuntime::nowUs();
        const bool preserveLatents = m_ctrlMouseMove.freeLookContinuousReady
            && isViewMouseMoveOwner(m_ctrlMouseMove.ownerKind);
        stopMouseMoveTimer();
        stopFreeLookContinuousTimer();
        mouseMoveStopTouch(preserveLatents, true);
        if (preserveLatents) {
            armFreeLookLatentHandoff(currentUs);
        }
        resetMouseMoveInputBoundary(currentUs, true, kMouseMoveOwnerSwitchRawDropCount);
    }
    enqueueMouseMoveDeltaNorm(deltaNorm, TouchRuntime::nowUs());
}

void InputConvertGame::wheelEvent(const qsc::WheelInputSnapshot &snapshot, const qsc::ControlSemanticsContext &context)
{
    const qsc::WheelInputSnapshot *from = &snapshot;

    if (m_gameMap) {
        updateContext(context);
        if (processWheelClickSequence(from)) {
            return;
        }
    } else {
        InputConvertNormal::wheelEvent(*from, context);
    }
}

void InputConvertGame::keyEvent(const qsc::KeyInputSnapshot &snapshot, const qsc::ControlSemanticsContext &context)
{
    const qsc::KeyInputSnapshot *from = &snapshot;

    // 处理开关按键
    if (m_keyMap.isSwitchOnKeyboard() && m_keyMap.getSwitchKey() == from->key()) {
        if (QEvent::KeyPress != from->type()) {
            return;
        }
        updateContext(context);
        if (!switchGameMap()) {
            m_needBackMouseMove = false;
        }
        return;
    }

    const KeyMap::KeyMapNode &node = m_keyMap.getKeyMapNodeKey(from->key());
    // 处理特殊按键：可以释放出鼠标的按键
    if (m_needBackMouseMove && KeyMap::KMT_CLICK == node.type && node.data.click.switchMap) {
        updateContext(context);
        // Qt::Key_Tab Qt::Key_M for PUBG mobile
        processKeyClick(node.data.click.keyNode.pos, false, node.data.click.switchMap, from, node.data.click.keyNode.touch);
        return;
    }

    if (m_gameMap) {
        updateContext(context);
        if (!from || from->isAutoRepeat()) {
            return;
        }

        if (m_keyMap.isValidMouseMoveMap()) {
            const auto &anchoredLook = m_keyMap.getMouseMoveMap().data.mouseMove.anchoredLook;
            if (anchoredLook.type == KeyMap::AT_KEY && from->key() == anchoredLook.key) {
                const quint64 currentUs = TouchRuntime::nowUs();
                if (m_aiAimSuppressMouseMove && !m_aiAimCoexistWithManualView) {
                    m_ctrlMouseMove.anchoredPressed = QEvent::KeyPress == from->type();
                    resetMouseMoveInputBoundary(currentUs, true, kMouseMoveOwnerSwitchRawDropCount);
                    return;
                }
                if (QEvent::KeyPress == from->type()) {
                    mouseMoveStopTouch(false, true);
                    resetMouseMoveInputBoundary(currentUs, true, kMouseMoveOwnerSwitchRawDropCount);
                    m_ctrlMouseMove.anchoredPressed = true;
                    m_ctrlMouseMove.ownerKind = MouseMoveOwnerKind::None;
                    mouseMoveStartTouchAt(anchoredLook.anchorPos);
                    stopMouseMoveTimer();
                } else {
                    stopMouseMoveTimer();
                    mouseMoveStopTouch(false, true);
                    resetMouseMoveInputBoundary(currentUs, true, kMouseMoveOwnerSwitchRawDropCount);
                    m_ctrlMouseMove.anchoredPressed = false;
                    m_ctrlMouseMove.ownerKind = MouseMoveOwnerKind::None;
                    mouseMoveStartTouchAt(m_keyMap.getMouseMoveMap().data.mouseMove.freeLook.centerPos);
                }
                return;
            }
        }

        switch (node.type) {
        // 处理方向盘
        case KeyMap::KMT_STEER_WHEEL:
            processSteerWheel(node, from);
            return;
        // 处理普通按键
        case KeyMap::KMT_CLICK:
            processKeyClick(node.data.click.keyNode.pos, false, node.data.click.switchMap, from, node.data.click.keyNode.touch);
            processAndroidKey(node.data.click.keyNode.androidKey, from);
            return;
        case KeyMap::KMT_CLICK_TWICE:
            processKeyClick(node.data.clickTwice.keyNode.pos, true, false, from, node.data.clickTwice.keyNode.touch);
            processAndroidKey(node.data.clickTwice.keyNode.androidKey, from);
            return;
        case KeyMap::KMT_CLICK_MULTI:
            processKeyClickMulti(node.data.clickMulti.keyNode.delayClickNodes,
                                 node.data.clickMulti.keyNode.delayClickNodesCount,
                                 node.data.clickMulti.keyNode.touch,
                                 from);
            return;
        case KeyMap::KMT_DRAG:
            processKeyDrag(node.data.drag.keyNode.pos, node.data.drag.keyNode.extendPos,
                         node.data.drag.startDelay, node.data.drag.dragSpeed, node.data.drag.touch, from);
            return;
        case KeyMap::KMT_ANDROID_KEY:
            processAndroidKey(node.data.androidKey.keyNode.androidKey, from);
        default:
            break;
        }
    } else {
        InputConvertNormal::keyEvent(*from, context);
    }
}

bool InputConvertGame::isCurrentCustomKeymap()
{
    return m_gameMap;
}

void InputConvertGame::setCustomKeymapActive(bool active)
{
    if (m_gameMap != active) {
        switchGameMap();
    }
}

void InputConvertGame::loadKeyMap(const QString &json)
{
    m_keyMap.loadKeyMap(json);
    resetWheelClickSequenceState();
}

void InputConvertGame::setSteerPidTuningProfile(const SteerPidTuningProfile &profile)
{
    m_steerPidTuningProfile = sanitizeSteerPidTuningProfile(profile);
    if (!m_ctrlSteerWheel.delayData.continuousReady) {
        return;
    }

    const QSize steerBasisSize = effectiveSteerBasisSize(m_frameSize, m_showSize);
    if (!steerBasisSize.isValid()) {
        return;
    }

    const TouchRuntime::SampleConfig touchConfig =
        buildTouchConfig(&m_ctrlSteerWheel.delayData.touch.profile);
    refreshSteerContinuousParams(m_keyMap.getSteerWheelMap(), touchConfig, steerBasisSize);
    m_ctrlSteerWheel.delayData.continuousState.p =
        projectPointToDisk(m_ctrlSteerWheel.delayData.continuousState.p,
                           m_ctrlSteerWheel.delayData.continuousParams.r_ui_hi);
    m_ctrlSteerWheel.delayData.continuousState.I.setX(qBound<qreal>(
        -m_ctrlSteerWheel.delayData.continuousParams.It_max,
        m_ctrlSteerWheel.delayData.continuousState.I.x(),
        m_ctrlSteerWheel.delayData.continuousParams.It_max));
    m_ctrlSteerWheel.delayData.continuousState.I.setY(qBound<qreal>(
        -m_ctrlSteerWheel.delayData.continuousParams.In_max,
        m_ctrlSteerWheel.delayData.continuousState.I.y(),
        m_ctrlSteerWheel.delayData.continuousParams.In_max));
    m_ctrlSteerWheel.delayData.continuousState.I_phi = qBound<qreal>(
        -m_ctrlSteerWheel.delayData.continuousParams.Iphi_max,
        m_ctrlSteerWheel.delayData.continuousState.I_phi,
        m_ctrlSteerWheel.delayData.continuousParams.Iphi_max);
    m_ctrlSteerWheel.delayData.continuousState.sigma = qBound<qreal>(
        -1.0,
        m_ctrlSteerWheel.delayData.continuousState.sigma,
        1.0);
    m_ctrlSteerWheel.delayData.continuousState.beta = qBound<qreal>(
        0.0,
        m_ctrlSteerWheel.delayData.continuousState.beta,
        m_ctrlSteerWheel.delayData.continuousParams.beta_max);
    m_ctrlSteerWheel.delayData.continuousState.ell0 = qMax<qreal>(
        m_ctrlSteerWheel.delayData.continuousState.ell0,
        m_ctrlSteerWheel.delayData.continuousParams.ell0_min);
    syncSteerContinuousDerived(&m_ctrlSteerWheel.delayData.continuousState,
                               m_ctrlSteerWheel.delayData.continuousState.phi_mem);

    const qreal normalizedTargetRadius = clampSteerGoalRadius(
        m_ctrlSteerWheel.delayData.targetRadiusPx
            / qMax<qreal>(1.0, m_ctrlSteerWheel.delayData.radiusReferencePx),
        m_ctrlSteerWheel.delayData.continuousParams);
    m_ctrlSteerWheel.delayData.continuousSegment = startSteerContinuousSegment(
        &m_ctrlSteerWheel.delayData.continuousState,
        normalizedTargetRadius,
        m_ctrlSteerWheel.delayData.targetAngle,
        m_ctrlSteerWheel.delayData.continuousParams);

    if (m_ctrlSteerWheel.delayData.timer && m_ctrlSteerWheel.delayData.timer->isActive()) {
        onSteerWheelTimer();
    }
}

void InputConvertGame::updateContext(const qsc::ControlSemanticsContext &context)
{
    if (!context.isValid()) {
        return;
    }

    m_controlGeneration = context.controlGeneration;
    m_inputEpoch = context.inputEpoch;
    m_hostInputSize = context.effectiveHostInputSize();
    m_sensitivityBasisSize = context.sensitivityBasisSize;
    updateSize(context.controlFrameSize, context.effectiveGestureBasisSize());
}

void InputConvertGame::updateSize(const QSize &frameSize, const QSize &showSize)
{
    if (showSize != m_showSize) {
        if (m_gameMap && !m_needBackMouseMove && m_keyMap.isValidMouseMoveMap()) {
#ifdef QT_NO_DEBUG
            // show size change, resize grab cursor
            emit grabCursor(true);
#endif
        }
    }
    m_frameSize = frameSize;
    m_showSize = showSize;
}

void InputConvertGame::sendTouchDownEvent(int id, QPointF pos, float pressure, const KeyMap::TouchProfile *profile)
{
    sendTouchEvent(id, pos, AMOTION_EVENT_ACTION_DOWN, pressure, profile);
}

void InputConvertGame::sendTouchMoveEvent(int id, QPointF pos, float pressure, const KeyMap::TouchProfile *profile)
{
    sendTouchEvent(id, pos, AMOTION_EVENT_ACTION_MOVE, pressure, profile);
}

void InputConvertGame::sendTouchMoveEventWithConfig(int id, QPointF pos, float pressure,
                                                    const KeyMap::TouchProfile *profile,
                                                    const TouchRuntime::SampleConfig *sampleConfig)
{
    sendTouchEventWithConfig(id, pos, AMOTION_EVENT_ACTION_MOVE, pressure, profile, sampleConfig);
}

void InputConvertGame::sendTouchUpEvent(int id, QPointF pos, float pressure, const KeyMap::TouchProfile *profile)
{
    sendTouchEvent(id, pos, AMOTION_EVENT_ACTION_UP, pressure, profile);
}

void InputConvertGame::sendTouchEvent(int id, QPointF pos, AndroidMotioneventAction action, float pressure,
                                      const KeyMap::TouchProfile *profile)
{
    sendTouchEventWithConfig(id, pos, action, pressure, profile, nullptr);
}

void InputConvertGame::sendTouchEventWithConfig(int id, QPointF pos, AndroidMotioneventAction action, float pressure,
                                                const KeyMap::TouchProfile *profile,
                                                const TouchRuntime::SampleConfig *sampleConfig)
{
    if (0 > id || MULTI_TOUCH_MAX_NUM - 1 < id) {
        Q_ASSERT(0);
        return;
    }

    TouchRuntime::SampleConfig &slotConfig = m_touchSlotConfigs[id];
    TouchRuntime::SamplingRuntime &slotRuntime = m_touchSlotRuntimes[id];
    if (!m_touchSlotConfigured[id] || profile) {
        slotConfig = profile ? buildTouchConfig(profile) : m_defaultTouchSampleConfig;
        if (sampleConfig) {
            slotConfig = *sampleConfig;
        }
        TouchRuntime::buildRuntime(slotConfig, &slotRuntime);
        m_touchSlotConfigured[id] = true;
    }

    const quint64 currentUs = TouchRuntime::nowUs();
    TouchRuntime::SlotState &slotState = m_touchSlotStates[id];
    if (!slotState.noiseSeed) {
        slotState.noiseSeed = buildTouchNoiseSeed(id, pos, currentUs);
    }
    const quint32 sampleIndex = slotState.emitSequence + 1;
    const bool directSpatialTransport = isDirectSpatialTransportConfig(slotConfig);
    const bool preciseTouchProtocol = directSpatialTransport;
    const bool steerSamplePath = directSpatialTransport
        && slotConfig.gestureKind == TouchRuntime::TGK_STEER_WHEEL
        && isSteerTouchSlot(id);
    const bool freeLookSamplePath = directSpatialTransport
        && (slotConfig.gestureKind == TouchRuntime::TGK_FREE_LOOK
            || slotConfig.gestureKind == TouchRuntime::TGK_ANCHORED_LOOK)
        && isMouseMoveTouchSlot(id);
    const QPointF absolutePosF = directSpatialTransport
        ? calcFrameAbsolutePos(pos)
        : calcFrameAbsolutePos(applyPositionJitter(pos, profile, slotState.noiseSeed, sampleIndex));
    PreciseTouchPosition precisePos;
    QPoint absolutePos = absolutePosF.toPoint();
    if (preciseTouchProtocol) {
        precisePos = encodePreciseTouchPosition(absolutePosF);
        absolutePos = precisePos.whole;
    }

    const float finalPressure = boundedPressure(pressure, action);
    TouchRuntime::SampleRequest request = steerSamplePath
        ? buildSteerTouchSampleRequest(slotConfig, slotState, absolutePos, finalPressure, action, currentUs)
        : freeLookSamplePath
        ? buildFreeLookTouchSampleRequest(slotConfig, finalPressure, action, currentUs)
        : buildSampleRequest(profile, slotConfig, slotState,
                             absolutePos, finalPressure,
                             slotState.noiseSeed, sampleIndex);

    if (AMOTION_EVENT_ACTION_MOVE == action && !directSpatialTransport) {
        const bool useSinglePointerSampling = soleActiveTouchSlot(m_touchSlotStates) == id;
        if (useSinglePointerSampling) {
            const bool pressureChanged = !slotState.hasPosition
                || qAbs(slotState.lastPressure - qBound(0.0f, request.pressure, 1.0f)) >= 0.01f;
            if (!pressureChanged
                && !TouchRuntime::shouldEmitMove(slotConfig, slotRuntime,
                                                 slotState, absolutePos, currentUs)) {
                return;
            }
            absolutePos = TouchRuntime::applyPositionSmoothing(slotConfig, slotState, absolutePos);
        }
    }

    const TouchRuntime::Sample sample =
        TouchRuntime::makeSample(slotConfig, slotState, absolutePos, request);
    const bool reportFreeLookViewControl =
        false;
    const QPoint previousFreeLookAbsPos = slotState.lastPos;
    const quint64 previousFreeLookEmitUs = slotState.lastEmitTickUs;
    const bool samePrecisePosition = !preciseTouchProtocol
        || (m_touchSlotLastPreciseValid[id]
            && m_touchSlotLastPreciseAbsPos[id] == sample.absolutePos
            && m_touchSlotLastPreciseFracX[id] == precisePos.fracX
            && m_touchSlotLastPreciseFracY[id] == precisePos.fracY);

    if (AMOTION_EVENT_ACTION_MOVE == action
        && slotState.hasPosition
        && slotState.lastPos == sample.absolutePos
        && samePrecisePosition
        && qAbs(slotState.lastPressure - sample.pressure) < 0.0001f
        && slotState.lastMajor == sample.touchMajor
        && slotState.lastMinor == sample.touchMinor
        && slotState.lastOrientation == sample.orientation) {
        return;
    }

    const ControlMsg::ControlMsgType controlMsgType = preciseTouchProtocol
        ? ControlMsg::CMT_INJECT_TOUCH_SAMPLE_PRECISE
        : ControlMsg::CMT_INJECT_TOUCH_SAMPLE;
    ControlMsg *controlMsg = new ControlMsg(controlMsgType);
    if (!controlMsg) {
        return;
    }

    const quint64 pointerId = touchPointerIdForSlot(id);
    const QString lifecycleOwner = touchOwnerForSlot(id, slotConfig);
    controlMsg->setInjectTouchSampleMsgData(
        pointerId,
        action,
        static_cast<AndroidMotioneventButtons>(0),
        static_cast<AndroidMotioneventButtons>(0),
        QRect(sample.absolutePos, m_frameSize),
        sample,
        slotConfig,
        precisePos.fracX,
        precisePos.fracY);

    TouchRuntime::markEmit(&slotState, sample, currentUs);
    slotState.emitSequence = sampleIndex;
    if (preciseTouchProtocol
        && action != AMOTION_EVENT_ACTION_UP
        && action != AMOTION_EVENT_ACTION_CANCEL) {
        m_touchSlotLastPreciseAbsPos[id] = sample.absolutePos;
        m_touchSlotLastPreciseFracX[id] = precisePos.fracX;
        m_touchSlotLastPreciseFracY[id] = precisePos.fracY;
        m_touchSlotLastPreciseValid[id] = true;
    } else {
        m_touchSlotLastPreciseAbsPos[id] = QPoint();
        m_touchSlotLastPreciseFracX[id] = 0;
        m_touchSlotLastPreciseFracY[id] = 0;
        m_touchSlotLastPreciseValid[id] = false;
    }
    if (action == AMOTION_EVENT_ACTION_UP || action == AMOTION_EVENT_ACTION_CANCEL) {
        TouchRuntime::markRelease(&slotState, slotRuntime, currentUs);
        TouchRuntime::clearSlot(&slotState);
        slotConfig = m_defaultTouchSampleConfig;
        TouchRuntime::buildRuntime(slotConfig, &slotRuntime);
        m_touchSlotConfigured[id] = false;
    }

    recordTouchLifecycleProbe(lifecycleOwner,
                              pointerId,
                              action,
                              id,
                              clampUnitPoint(pos),
                              sample.absolutePos,
                              activeTouchContactCount());
    sendControlMsg(controlMsg);

    if (reportFreeLookViewControl) {
        const QSize frameSize = m_frameSize;
        const QPointF touchDeltaNorm(
            static_cast<qreal>(sample.absolutePos.x() - previousFreeLookAbsPos.x())
                / qMax<qreal>(1.0, frameSize.width()),
            static_cast<qreal>(sample.absolutePos.y() - previousFreeLookAbsPos.y())
                / qMax<qreal>(1.0, frameSize.height()));
        if (qIsFinite(touchDeltaNorm.x()) && qIsFinite(touchDeltaNorm.y())
            && (qAbs(touchDeltaNorm.x()) + qAbs(touchDeltaNorm.y()) > 1e-9)) {
            const quint64 elapsedUs = currentUs > previousFreeLookEmitUs
                ? currentUs - previousFreeLookEmitUs
                : freeLookNominalIntervalUs(m_ctrlMouseMove.freeLookParams);
            emit viewControlTouchDelta(touchDeltaNorm, qMax<quint64>(1ULL, elapsedUs));
        }
    }
}

void InputConvertGame::sendKeyEvent(AndroidKeyeventAction action, AndroidKeycode keyCode) {
    ControlMsg *controlMsg = new ControlMsg(ControlMsg::CMT_INJECT_KEYCODE);
    if (!controlMsg) {
        return;
    }

    controlMsg->setInjectKeycodeMsgData(action, keyCode, 0, AMETA_NONE);
    sendControlMsg(controlMsg);
}

QPointF InputConvertGame::calcFrameAbsolutePos(QPointF relativePos)
{
    QPointF absolutePos;
    absolutePos.setX(m_frameSize.width() * relativePos.x());
    absolutePos.setY(m_frameSize.height() * relativePos.y());
    return absolutePos;
}

QPointF InputConvertGame::calcScreenAbsolutePos(QPointF relativePos)
{
    QPointF absolutePos;
    absolutePos.setX(m_showSize.width() * relativePos.x());
    absolutePos.setY(m_showSize.height() * relativePos.y());
    return absolutePos;
}

int InputConvertGame::attachTouchID(int key)
{
    const int existingId = getTouchID(key);
    if (existingId >= 0) {
        m_pendingSinglePointSlotDetaches.remove(existingId);
        appendSinglePointTrace(QStringLiteral("attach key=%1 existingSlot=%2 token=%3")
                                   .arg(key)
                                   .arg(existingId)
                                   .arg(QString::number(touchPointerIdForSlot(existingId))));
        return existingId;
    }

    if (shouldRememberPreferredTouchSlot(key)) {
        const int preferredId = m_touchPreferredSlots.value(key, -1);
        if (preferredId >= 0
            && preferredId < MULTI_TOUCH_MAX_NUM
            && 0 == m_multiTouchID[preferredId]) {
            m_pendingSinglePointSlotDetaches.remove(preferredId);
            m_multiTouchID[preferredId] = key;
            m_touchPointerTokens[preferredId] = nextTouchPointerToken();
            appendSinglePointTrace(QStringLiteral("attach key=%1 preferredSlot=%2 token=%3")
                                       .arg(key)
                                       .arg(preferredId)
                                       .arg(QString::number(touchPointerIdForSlot(preferredId))));
            return preferredId;
        }
    }

    for (int i = 0; i < MULTI_TOUCH_MAX_NUM; i++) {
        if (0 == m_multiTouchID[i]) {
            m_pendingSinglePointSlotDetaches.remove(i);
            m_multiTouchID[i] = key;
            m_touchPointerTokens[i] = nextTouchPointerToken();
            if (shouldRememberPreferredTouchSlot(key)) {
                m_touchPreferredSlots.insert(key, i);
            }
            appendSinglePointTrace(QStringLiteral("attach key=%1 newSlot=%2 token=%3")
                                       .arg(key)
                                       .arg(i)
                                       .arg(QString::number(touchPointerIdForSlot(i))));
            return i;
        }
    }
    appendSinglePointTrace(QStringLiteral("attach key=%1 failed").arg(key));
    return -1;
}

void InputConvertGame::detachTouchIDBySlot(int id)
{
    if (id < 0 || id >= MULTI_TOUCH_MAX_NUM || 0 == m_multiTouchID[id]) {
        return;
    }

    const int key = m_multiTouchID[id];
    const quint64 token = touchPointerIdForSlot(id);
    appendSinglePointTrace(QStringLiteral("detach slot=%1 key=%2 token=%3")
                               .arg(id)
                               .arg(key)
                               .arg(QString::number(token)));
    if (shouldRememberPreferredTouchSlot(key)) {
        m_touchPreferredSlots.insert(key, id);
    }
    m_pendingSinglePointSlotDetaches.remove(id);
    m_multiTouchID[id] = 0;
    m_touchPointerTokens[id] = 0;
    TouchRuntime::clearSlot(&m_touchSlotStates[id]);
    m_touchSlotConfigs[id] = m_defaultTouchSampleConfig;
    TouchRuntime::buildRuntime(m_touchSlotConfigs[id], &m_touchSlotRuntimes[id]);
    m_touchSlotConfigured[id] = false;
    m_touchSlotLastPreciseAbsPos[id] = QPoint();
    m_touchSlotLastPreciseFracX[id] = 0;
    m_touchSlotLastPreciseFracY[id] = 0;
    m_touchSlotLastPreciseValid[id] = false;
}

qint64 InputConvertGame::nextTouchPointerToken()
{
    if (m_nextTouchPointerToken <= 0 || m_nextTouchPointerToken == (std::numeric_limits<qint64>::max)()) {
        m_nextTouchPointerToken = 1;
    }

    return m_nextTouchPointerToken++;
}

quint64 InputConvertGame::touchPointerIdForSlot(int id) const
{
    if (id < 0 || id >= MULTI_TOUCH_MAX_NUM) {
        return 0;
    }

    const qint64 token = m_touchPointerTokens[id] > 0
        ? m_touchPointerTokens[id]
        : static_cast<qint64>(id);
    return static_cast<quint64>(token);
}

void InputConvertGame::deferSinglePointSlotDetach(int touchKey, int slot, quint64 pointerId)
{
    if (slot < 0 || slot >= MULTI_TOUCH_MAX_NUM) {
        return;
    }

    if (m_multiTouchID[slot] != touchKey || touchPointerIdForSlot(slot) != pointerId) {
        appendSinglePointTrace(QStringLiteral("defer-detach skip slot=%1 key=%2 token=%3 currentKey=%4 currentToken=%5")
                                   .arg(slot)
                                   .arg(touchKey)
                                   .arg(QString::number(pointerId))
                                   .arg(m_multiTouchID[slot])
                                   .arg(QString::number(touchPointerIdForSlot(slot))));
        m_pendingSinglePointSlotDetaches.remove(slot);
        return;
    }

    PendingSinglePointDetach pending;
    pending.touchKey = touchKey;
    pending.touchId = slot;
    pending.pointerId = pointerId;
    pending.releasedUs = TouchRuntime::nowUs();
    pending.deadlineUs = pending.releasedUs + static_cast<quint64>(kSinglePointReuseGraceMs) * 1000ULL;
    m_pendingSinglePointSlotDetaches.insert(slot, pending);

    appendSinglePointTrace(QStringLiteral("defer-detach grace slot=%1 key=%2 token=%3 delayMs=%4")
                               .arg(slot)
                               .arg(touchKey)
                               .arg(QString::number(pointerId))
                               .arg(kSinglePointReuseGraceMs));
    if (m_singlePointTimer && !m_singlePointTimer->isActive()) {
        m_singlePointTimer->start();
    }
}

void InputConvertGame::detachTouchID(int key)
{
    for (int i = 0; i < MULTI_TOUCH_MAX_NUM; i++) {
        if (key == m_multiTouchID[i]) {
            detachTouchIDBySlot(i);
            return;
        }
    }
}

int InputConvertGame::getTouchID(int key) const
{
    for (int i = 0; i < MULTI_TOUCH_MAX_NUM; i++) {
        if (key == m_multiTouchID[i]) {
            return i;
        }
    }
    return -1;
}

void InputConvertGame::cancelAllTouchesForRecovery()
{
    resetWheelClickSequenceState();

    const QList<qint64> singlePointKeys = m_singlePointTouches.keys();
    for (qint64 stateKey : singlePointKeys) {
        stopSinglePointTouch(stateKey, true);
    }
    if (m_singlePointTimer) {
        m_singlePointTimer->stop();
    }
    m_singlePointTouches.clear();
    const QList<int> pendingSinglePointSlots = m_pendingSinglePointSlotDetaches.keys();
    for (int slot : pendingSinglePointSlots) {
        detachTouchIDBySlot(slot);
    }
    m_pendingSinglePointSlotDetaches.clear();

    for (auto it = m_keyClickPressure.begin(); it != m_keyClickPressure.end(); ++it) {
        it->active = false;
    }
    m_keyClickPressure.clear();

    if (m_dragDelayData.timer && m_dragDelayData.timer->isActive()) {
        m_dragDelayData.timer->stop();
    }
    if (m_dragDelayData.pressKey != 0) {
        const int dragId = getTouchID(m_dragDelayData.pressKey);
        if (dragId >= 0) {
            sendTouchUpEvent(dragId,
                             m_dragDelayData.currentPos,
                             qBound(0.0f, m_dragDelayData.upPressure, 1.0f),
                             &m_dragDelayData.profile);
            detachTouchIDBySlot(dragId);
        }
    }
    m_dragDelayData.currentPos = QPointF();
    m_dragDelayData.queuePos.clear();
    m_dragDelayData.queueTimer.clear();
    m_dragDelayData.queuePressure.clear();
    m_dragDelayData.pressKey = 0;
    m_dragDelayData.movePressure = 0.0f;
    m_dragDelayData.upPressure = 0.0f;
    m_dragDelayData.profile = KeyMap::TouchProfile();

    resetSteerWheelState(true);
    const bool aiAimStopped = stopIndependentAiAimTouch(true);
    mouseMoveStopTouch();

    sendTouchEventWithConfig(0,
                             QPointF(0.5, 0.5),
                             AMOTION_EVENT_ACTION_CANCEL,
                             0.0f,
                             nullptr,
                             nullptr);

    stopMouseMoveTimer();
    stopFreeLookContinuousTimer();
    resetFreeLookContinuousState();
    m_ctrlMouseMove.lastPos = QPointF();
    m_ctrlMouseMove.currentPos = QPointF();
    m_ctrlMouseMove.freeLookLocalPos = QPointF();
    m_ctrlMouseMove.freeLookInputPos = QPointF();
    m_ctrlMouseMove.freeLookStepInputPos = QPointF();
    m_ctrlMouseMove.freeLookPendingDelta = QPointF();
    m_ctrlMouseMove.touching = false;
    m_ctrlMouseMove.lastModelUs = 0;
    m_ctrlMouseMove.lastInputUs = 0;
    m_ctrlMouseMove.lastRawMoveUs = 0;
    m_ctrlMouseMove.inputQuarantineUntilUs = 0;
    m_ctrlMouseMove.rawPacketsToDrop = 0;
    m_ctrlMouseMove.anchoredPressed = false;
    m_ctrlMouseMove.ownerKind = MouseMoveOwnerKind::None;
    if (aiAimStopped) {
        m_aiAimSuppressMouseMove = false;
        m_aiAimManualInputWhileActive = false;
        m_aiAimSessionId = 0;
        m_aiAimTouch.touching = false;
        m_aiAimTouch.currentPos = QPointF();
    }

    for (int i = 0; i < MULTI_TOUCH_MAX_NUM; ++i) {
        detachTouchIDBySlot(i);
    }
}

void InputConvertGame::clearSteerWheelQueues()
{
    if (m_ctrlSteerWheel.delayData.timer && m_ctrlSteerWheel.delayData.timer->isActive()) {
        m_ctrlSteerWheel.delayData.timer->stop();
    }
    m_ctrlSteerWheel.delayData.queuePos.clear();
    m_ctrlSteerWheel.delayData.queueTimer.clear();
    m_ctrlSteerWheel.delayData.queuePressure.clear();
}

void InputConvertGame::stopSteerWheelReleaseTimer()
{
    if (m_ctrlSteerWheel.delayData.releaseTimer && m_ctrlSteerWheel.delayData.releaseTimer->isActive()) {
        m_ctrlSteerWheel.delayData.releaseTimer->stop();
    }
    m_ctrlSteerWheel.delayData.releaseFading = false;
}

void InputConvertGame::scheduleSteerWheelRelease()
{
    const int id = getTouchID(m_ctrlSteerWheel.touchKey);
    if (id < 0) {
        resetSteerWheelState();
        return;
    }

    if (!m_ctrlSteerWheel.delayData.releaseTimer) {
        releaseSteerWheelTouch();
        return;
    }

    if (!m_ctrlSteerWheel.delayData.releaseTimer->isActive()) {
        m_ctrlSteerWheel.delayData.releaseTimer->start(qMax(0, m_ctrlSteerWheel.delayData.releaseGraceMs));
    }
}

void InputConvertGame::releaseSteerWheelTouch()
{
    stopSteerWheelReleaseTimer();
    const int id = getTouchID(m_ctrlSteerWheel.touchKey);
    if (id >= 0) {
        const TouchRuntime::SampleConfig steerDirectConfig =
            buildSteerDirectConfig(buildTouchConfig(&m_ctrlSteerWheel.delayData.touch.profile));
        sendTouchEventWithConfig(id,
                                 m_ctrlSteerWheel.delayData.currentPos,
                                 AMOTION_EVENT_ACTION_UP,
                                 qBound(0.0f, m_ctrlSteerWheel.delayData.touch.upPressure, 1.0f),
                                 &m_ctrlSteerWheel.delayData.touch.profile,
                                 &steerDirectConfig);
        detachTouchIDBySlot(id);
    }

    m_ctrlSteerWheel.touchKey = Qt::Key_unknown;
    m_ctrlSteerWheel.delayData.centerPos = QPointF();
    m_ctrlSteerWheel.delayData.currentPos = QPointF();
    m_ctrlSteerWheel.delayData.anchorPos = QPointF();
    m_ctrlSteerWheel.delayData.holdPos = QPointF();
    m_ctrlSteerWheel.delayData.sessionSeed = 0;
    m_ctrlSteerWheel.delayData.targetSerial = 0;
    m_ctrlSteerWheel.delayData.holdCycle = 0;
    m_ctrlSteerWheel.delayData.currentAngle = 0.0;
    m_ctrlSteerWheel.delayData.currentRadiusPx = 0.0;
    m_ctrlSteerWheel.delayData.targetAngle = 0.0;
    m_ctrlSteerWheel.delayData.targetRadiusPx = 0.0;
    m_ctrlSteerWheel.delayData.restRadiusPx = 0.0;
    m_ctrlSteerWheel.delayData.angularVelocity = 0.0;
    m_ctrlSteerWheel.delayData.radialVelocityPx = 0.0;
    m_ctrlSteerWheel.delayData.transitionKick = 0.0;
    m_ctrlSteerWheel.delayData.engageStartUs = 0;
    m_ctrlSteerWheel.delayData.lastTurnUs = 0;
    m_ctrlSteerWheel.delayData.turnCarryAngle = 0.0;
    m_ctrlSteerWheel.delayData.turnCarryMagnitude = 0.0;
    m_ctrlSteerWheel.delayData.recentTurnEnergy = 0.0;
    m_ctrlSteerWheel.delayData.lastTurnSign = 0;
    m_ctrlSteerWheel.delayData.lastLoadUs = 0;
    m_ctrlSteerWheel.delayData.highLoadStartUs = 0;
    m_ctrlSteerWheel.delayData.retargetSeatUs = 0;
    m_ctrlSteerWheel.delayData.combatUntilUs = 0;
    m_ctrlSteerWheel.delayData.lastCombatUs = 0;
    m_ctrlSteerWheel.delayData.loadLevel = 0.0;
    m_ctrlSteerWheel.delayData.loadTarget = 0.0;
    m_ctrlSteerWheel.delayData.fastLoadLevel = 0.0;
    m_ctrlSteerWheel.delayData.slowLoadLevel = 0.0;
    m_ctrlSteerWheel.delayData.fastLoadTarget = 0.0;
    m_ctrlSteerWheel.delayData.slowLoadTarget = 0.0;
    m_ctrlSteerWheel.delayData.combatIntensity = 0.0;
    m_ctrlSteerWheel.delayData.combatTarget = 0.0;
    m_ctrlSteerWheel.delayData.lastEvalUs = 0;
    m_ctrlSteerWheel.delayData.lastModelUs = 0;
    m_ctrlSteerWheel.delayData.lastIntentUs = 0;
    m_ctrlSteerWheel.delayData.intentMode = encodeSteerIntentMode(SteerIntentMode::SustainedHold);
    m_ctrlSteerWheel.delayData.microCorrectionStreak = 0;
    m_ctrlSteerWheel.delayData.phase = 0;
    m_ctrlSteerWheel.delayData.polarReady = false;
    m_ctrlSteerWheel.delayData.continuousReady = false;
    m_ctrlSteerWheel.delayData.radiusReferencePx = 1.0;
    m_ctrlSteerWheel.delayData.polarGoal = SteerPolarGoal();
    m_ctrlSteerWheel.delayData.polarTransient = SteerPolarTransient();
    m_ctrlSteerWheel.delayData.evalState = SteerEvalState();
    m_ctrlSteerWheel.delayData.continuousSegment = SteerSegmentCtx();
    m_ctrlSteerWheel.delayData.continuousState = SteerContinuousState();
    m_ctrlSteerWheel.delayData.continuousParams = SteerContinuousParams();
    m_ctrlSteerWheel.delayData.style = SteerHumanStyle();
}

void InputConvertGame::resetSteerWheelState(bool resetPressedState)
{
    clearSteerWheelQueues();
    stopSteerWheelReleaseTimer();
    releaseSteerWheelTouch();
    m_ctrlSteerWheel.delayData.pressedNum = 0;
    if (resetPressedState) {
        m_ctrlSteerWheel.pressedUp = false;
        m_ctrlSteerWheel.pressedRight = false;
        m_ctrlSteerWheel.pressedDown = false;
        m_ctrlSteerWheel.pressedLeft = false;
    }
}

// Steer outer-shell helpers keep cadence/radius/arrival/release-link policy
// separated from the interchangeable continuous kernel implementation.
void InputConvertGame::refreshSteerContinuousParams(const KeyMap::KeyMapNode &node,
                                                    const TouchRuntime::SampleConfig &touchConfig,
                                                    const QSize &steerBasisSize)
{
    m_ctrlSteerWheel.delayData.radiusReferencePx = qMax<qreal>(1.0, steerBasisRadiusPx(steerBasisSize));
    m_ctrlSteerWheel.delayData.continuousParams = buildSteerContinuousParams(node,
                                                                             m_ctrlSteerWheel.delayData.touch,
                                                                             touchConfig,
                                                                             m_ctrlSteerWheel.delayData.style,
                                                                             m_steerPidTuningProfile,
                                                                             steerBasisSize,
                                                                             m_showSize);
}

void InputConvertGame::primeSteerContinuousKernel(const QPointF &centerPos,
                                                  const QPointF &initialPos,
                                                  const QSize &steerBasisSize)
{
    m_ctrlSteerWheel.delayData.continuousState = buildInitialSteerContinuousState(centerPos,
                                                                                  initialPos,
                                                                                  steerBasisSize,
                                                                                  m_ctrlSteerWheel.delayData.continuousParams);
    m_ctrlSteerWheel.delayData.continuousSegment = startSteerContinuousSegment(
        &m_ctrlSteerWheel.delayData.continuousState,
        m_ctrlSteerWheel.delayData.continuousState.r,
        m_ctrlSteerWheel.delayData.continuousState.theta,
        m_ctrlSteerWheel.delayData.continuousParams);
    m_ctrlSteerWheel.delayData.continuousState.ell0 = qMax<qreal>(
        pointNorm(m_ctrlSteerWheel.delayData.continuousSegment.p_goal
                  - m_ctrlSteerWheel.delayData.continuousState.p),
        m_ctrlSteerWheel.delayData.continuousParams.ell0_min);
    m_ctrlSteerWheel.delayData.continuousReady = true;
}

void InputConvertGame::syncSteerTouchPoseFromContinuousState(const QSize &steerBasisSize)
{
    const qreal basisRadiusPx = qMax<qreal>(1.0, m_ctrlSteerWheel.delayData.radiusReferencePx);
    m_ctrlSteerWheel.delayData.currentAngle = m_ctrlSteerWheel.delayData.continuousState.theta;
    m_ctrlSteerWheel.delayData.currentRadiusPx = m_ctrlSteerWheel.delayData.continuousState.r * basisRadiusPx;
    m_ctrlSteerWheel.delayData.angularVelocity = m_ctrlSteerWheel.delayData.continuousState.omega;
    m_ctrlSteerWheel.delayData.radialVelocityPx = m_ctrlSteerWheel.delayData.continuousState.v_r * basisRadiusPx;
    if (steerBasisSize.isValid() && !m_ctrlSteerWheel.delayData.centerPos.isNull()) {
        const QPointF nextOffset = steerDiskToNormalized(m_ctrlSteerWheel.delayData.continuousState.p, steerBasisSize);
        m_ctrlSteerWheel.delayData.currentPos = clampUnitPoint(m_ctrlSteerWheel.delayData.centerPos + nextOffset);
    }
}

void InputConvertGame::retargetSteerContinuousKernel(qreal targetRadiusPx,
                                                     qreal targetAngle,
                                                     const QSize &steerBasisSize,
                                                     bool newTouch)
{
    const qreal basisRadiusPx = qMax<qreal>(1.0, m_ctrlSteerWheel.delayData.radiusReferencePx);
    const qreal normalizedTargetRadius = clampSteerGoalRadius(
        targetRadiusPx / basisRadiusPx,
        m_ctrlSteerWheel.delayData.continuousParams);
    const QPointF previousGoal = m_ctrlSteerWheel.delayData.continuousSegment.p_goal;
    clearSteerGoalArrivedOverlay(&m_ctrlSteerWheel.delayData.continuousState);
    m_ctrlSteerWheel.delayData.continuousSegment = startSteerContinuousSegment(
        &m_ctrlSteerWheel.delayData.continuousState,
        normalizedTargetRadius,
        targetAngle,
        m_ctrlSteerWheel.delayData.continuousParams);
    if (!m_ctrlSteerWheel.delayData.continuousReady
            || pointNorm(m_ctrlSteerWheel.delayData.continuousSegment.p_goal - previousGoal)
                > m_ctrlSteerWheel.delayData.continuousParams.goal_reset_eps) {
        m_ctrlSteerWheel.delayData.continuousState.ell0 = qMax<qreal>(
            pointNorm(m_ctrlSteerWheel.delayData.continuousSegment.p_goal
                      - m_ctrlSteerWheel.delayData.continuousState.p),
            m_ctrlSteerWheel.delayData.continuousParams.ell0_min);
    }
    m_ctrlSteerWheel.delayData.targetAngle = m_ctrlSteerWheel.delayData.continuousSegment.Theta_goal;
    m_ctrlSteerWheel.delayData.targetRadiusPx = m_ctrlSteerWheel.delayData.continuousSegment.r_goal * basisRadiusPx;
    m_ctrlSteerWheel.delayData.polarGoal.thetaTarget = m_ctrlSteerWheel.delayData.targetAngle;
    m_ctrlSteerWheel.delayData.polarGoal.radiusTargetPx = m_ctrlSteerWheel.delayData.targetRadiusPx;
    if (steerBasisSize.isValid() && !m_ctrlSteerWheel.delayData.centerPos.isNull()) {
        m_ctrlSteerWheel.delayData.holdPos = clampUnitPoint(
            m_ctrlSteerWheel.delayData.centerPos
            + pointFromAngleAndRadius(m_ctrlSteerWheel.delayData.targetAngle,
                                      m_ctrlSteerWheel.delayData.targetRadiusPx,
                                      steerBasisSize));
    }
    m_ctrlSteerWheel.delayData.phase = newTouch ? 1 : 2;
    m_ctrlSteerWheel.delayData.polarTransient = SteerPolarTransient();
    m_ctrlSteerWheel.delayData.polarReady = false;
}

bool InputConvertGame::isSteerTouchSlot(int id) const
{
    return m_ctrlSteerWheel.touchKey == kSteerWheelTouchToken
        && id >= 0
        && id == getTouchID(m_ctrlSteerWheel.touchKey);
}

bool InputConvertGame::isMouseMoveTouchSlot(int id) const
{
    return id >= 0 && id == getTouchID(Qt::ExtraButton24);
}

bool InputConvertGame::isDirectSpatialTransportConfig(const TouchRuntime::SampleConfig &config) const
{
    const quint8 requiredFlags = static_cast<quint8>(TouchRuntime::RTF_DIRECT_SPATIAL | TouchRuntime::RTF_TRANSPORT_ONLY);
    return config.gestureKind != TouchRuntime::TGK_UNSPECIFIED
        && (config.richTouchFlags & requiredFlags) == requiredFlags;
}

int InputConvertGame::activeTouchContactCount() const
{
    int count = 0;
    for (int i = 0; i < MULTI_TOUCH_MAX_NUM; ++i) {
        if (m_touchSlotStates[i].active) {
            ++count;
        }
    }
    if (m_aiAimTouch.touching || m_aiAimTouch.slotState.active) {
        ++count;
    }
    return count;
}

QString InputConvertGame::touchOwnerForSlot(int id, const TouchRuntime::SampleConfig &config) const
{
    if (isMouseMoveTouchSlot(id)) {
        switch (m_ctrlMouseMove.ownerKind) {
        case MouseMoveOwnerKind::FreeLook:
            return QStringLiteral("free_look");
        case MouseMoveOwnerKind::AnchoredLook:
            return QStringLiteral("anchored_look");
        case MouseMoveOwnerKind::AiAim:
            return QStringLiteral("ai_view_slot");
        case MouseMoveOwnerKind::None:
        default:
            break;
        }
        if (config.gestureKind == TouchRuntime::TGK_FREE_LOOK) {
            return QStringLiteral("free_look");
        }
        if (config.gestureKind == TouchRuntime::TGK_ANCHORED_LOOK) {
            return QStringLiteral("anchored_look");
        }
    }
    if (isSteerTouchSlot(id) || config.gestureKind == TouchRuntime::TGK_STEER_WHEEL) {
        return QStringLiteral("steer_wheel");
    }
    if (m_dragDelayData.pressKey != 0 && id == getTouchID(m_dragDelayData.pressKey)) {
        return QStringLiteral("drag");
    }
    if (hasSinglePointStateOnSlot(id)) {
        return QStringLiteral("script_tap");
    }
    return QStringLiteral("script");
}

void InputConvertGame::recordTouchLifecycleProbe(const QString &owner,
                                                 quint64 pointerId,
                                                 AndroidMotioneventAction action,
                                                 int slot,
                                                 const QPointF &normPos,
                                                 const QPoint &absolutePos,
                                                 int activeCount,
                                                 const QString &reason) const
{
    if (!transportProbeEnabled()) {
        return;
    }
    if (action == AMOTION_EVENT_ACTION_MOVE && !touchLifecycleMoveProbeEnabled()) {
        return;
    }

    QString line = QStringLiteral("TOUCH_LIFECYCLE_PROBE owner=%1 pointerId=%2 action=%3 slot=%4 active=%5 posNorm=%6,%7 posAbs=%8,%9 gameMap=%10 aiSession=%11")
        .arg(owner)
        .arg(QString::number(pointerId))
        .arg(touchActionText(action))
        .arg(slot)
        .arg(activeCount)
        .arg(normPos.x(), 0, 'f', 6)
        .arg(normPos.y(), 0, 'f', 6)
        .arg(absolutePos.x())
        .arg(absolutePos.y())
        .arg(m_gameMap ? 1 : 0)
        .arg(QString::number(m_aiAimSessionId));
    if (!reason.isEmpty()) {
        line += QStringLiteral(" reason=%1").arg(reason);
    }
    appendTransportProbeLog(line);
}

TouchRuntime::SampleConfig InputConvertGame::buildMouseMoveDirectConfig(const KeyMap::TouchDragParams &touch,
                                                                        TouchRuntime::GestureKind gestureKind) const
{
    const bool freeLookGesture = gestureKind == TouchRuntime::TGK_FREE_LOOK
        || gestureKind == TouchRuntime::TGK_ANCHORED_LOOK;
    return buildDirectSpatialConfig(buildTouchConfig(&touch.profile),
                                    static_cast<quint8>(gestureKind),
                                    static_cast<quint16>(freeLookGesture ? 336 : 156),
                                    static_cast<quint16>(freeLookGesture ? 288 : 120),
                                    static_cast<quint16>(freeLookGesture ? 480 : 240));
}

InputConvertGame::MouseMoveOwnerKind InputConvertGame::manualMouseMoveOwnerKind() const
{
    if (!m_keyMap.isValidMouseMoveMap()) {
        return MouseMoveOwnerKind::None;
    }

    const auto &anchoredLook = m_keyMap.getMouseMoveMap().data.mouseMove.anchoredLook;
    if (m_ctrlMouseMove.anchoredPressed && anchoredLook.type != KeyMap::AT_INVALID) {
        return MouseMoveOwnerKind::AnchoredLook;
    }
    return MouseMoveOwnerKind::FreeLook;
}

InputConvertGame::MouseMoveOwnerKind InputConvertGame::activeMouseMoveOwnerKind() const
{
    if (m_ctrlMouseMove.touching && m_ctrlMouseMove.ownerKind != MouseMoveOwnerKind::None) {
        return m_ctrlMouseMove.ownerKind;
    }

    if (!m_keyMap.isValidMouseMoveMap()) {
        return MouseMoveOwnerKind::None;
    }

    if (m_aiAimSuppressMouseMove && !m_aiAimCoexistWithManualView) {
        return MouseMoveOwnerKind::AiAim;
    }

    const MouseMoveOwnerKind manualOwner = manualMouseMoveOwnerKind();
    if (manualOwner == MouseMoveOwnerKind::None) {
        return MouseMoveOwnerKind::None;
    }
    if (manualOwner == MouseMoveOwnerKind::AnchoredLook) {
        return manualOwner;
    }
    return manualOwner;
}

TouchRuntime::GestureKind InputConvertGame::activeMouseMoveGestureKind() const
{
    switch (activeMouseMoveOwnerKind()) {
    case MouseMoveOwnerKind::AnchoredLook:
        return TouchRuntime::TGK_ANCHORED_LOOK;
    case MouseMoveOwnerKind::AiAim:
    case MouseMoveOwnerKind::FreeLook:
        return TouchRuntime::TGK_FREE_LOOK;
    case MouseMoveOwnerKind::None:
    default:
        return TouchRuntime::TGK_UNSPECIFIED;
    }
}

const KeyMap::TouchDragParams *InputConvertGame::activeMouseMoveTouch() const
{
    if (!m_keyMap.isValidMouseMoveMap()) {
        return nullptr;
    }

    const auto &mouseMove = m_keyMap.getMouseMoveMap().data.mouseMove;
    switch (activeMouseMoveOwnerKind()) {
    case MouseMoveOwnerKind::AnchoredLook:
        return mouseMove.anchoredLook.type == KeyMap::AT_INVALID ? nullptr : &mouseMove.anchoredLook.touch;
    case MouseMoveOwnerKind::AiAim:
    case MouseMoveOwnerKind::FreeLook:
        return &mouseMove.freeLook.touch;
    case MouseMoveOwnerKind::None:
    default:
        return nullptr;
    }
}

QPointF InputConvertGame::activeMouseMoveOrigin() const
{
    if (!m_keyMap.isValidMouseMoveMap()) {
        return QPointF(0.5, 0.5);
    }

    const auto &mouseMove = m_keyMap.getMouseMoveMap().data.mouseMove;
    switch (activeMouseMoveOwnerKind()) {
    case MouseMoveOwnerKind::AnchoredLook:
        return clampUnitPoint(mouseMove.anchoredLook.anchorPos);
    case MouseMoveOwnerKind::AiAim:
    case MouseMoveOwnerKind::FreeLook:
        return clampUnitPoint(mouseMove.freeLook.centerPos);
    case MouseMoveOwnerKind::None:
    default:
        return clampUnitPoint(mouseMove.freeLook.centerPos);
    }
}

bool InputConvertGame::isViewMouseMoveOwner(MouseMoveOwnerKind ownerKind)
{
    return ownerKind == MouseMoveOwnerKind::FreeLook
        || ownerKind == MouseMoveOwnerKind::AnchoredLook
        || ownerKind == MouseMoveOwnerKind::AiAim;
}

qsc::AiAimTouchConfig InputConvertGame::aiAimTouchConfig() const
{
    qsc::AiAimTouchConfig config;
    if (!m_keyMap.isValidMouseMoveMap()) {
        return config;
    }

    const auto &mouseMove = m_keyMap.getMouseMoveMap().data.mouseMove;
    config.valid = true;
    config.anchor = clampUnitPoint(mouseMove.freeLook.centerPos);
    config.width = qBound<qreal>(0.01, mouseMove.freeLook.width, 1.0);
    config.height = qBound<qreal>(0.01, mouseMove.freeLook.height, 1.0);
    config.sensitivity = aiAimEnvelopeSensitivity(m_showSize);
    if (m_ctrlMouseMove.freeLookContinuousReady) {
        const FreeLookContinuousState &state = m_ctrlMouseMove.freeLookState;
        config.sidecar.valid = true;
        config.sidecar.active = m_ctrlMouseMove.touching
            && isViewMouseMoveOwner(m_ctrlMouseMove.ownerKind);
        const quint64 currentUs = TouchRuntime::nowUs();
        config.sidecar.handoffPending = m_ctrlMouseMove.freeLookLatentHandoffPending
            && m_ctrlMouseMove.freeLookLatentHandoffUntilUs > 0
            && currentUs <= m_ctrlMouseMove.freeLookLatentHandoffUntilUs;
        config.sidecar.vHat = state.vHat;
        config.sidecar.xi = state.xi;
        config.sidecar.phi = state.phi;
        config.sidecar.conf = state.conf;
        config.sidecar.Lf = state.Lf;
        config.sidecar.Ls = state.Ls;
        config.sidecar.n = state.n;
        config.sidecar.area = state.area;
        config.sidecar.rho = state.rho;
        config.sidecar.chi = state.chi;
        config.sidecar.psi = state.psi;
    }
    return config;
}

void InputConvertGame::setAiAimCoexistWithManualView(bool coexist)
{
    if (m_aiAimCoexistWithManualView == coexist) {
        return;
    }

    const bool wasAiAimActive = m_aiAimSuppressMouseMove;
    if (m_aiAimTouch.touching) {
        stopIndependentAiAimTouch(true);
    }
    if (wasAiAimActive
        && m_ctrlMouseMove.touching
        && m_ctrlMouseMove.ownerKind == MouseMoveOwnerKind::AiAim) {
        stopMouseMoveTimer();
        stopFreeLookContinuousTimer();
        const bool preserveLatents = m_ctrlMouseMove.freeLookContinuousReady;
        mouseMoveStopTouch(preserveLatents, true);
        if (preserveLatents) {
            armFreeLookLatentHandoff(TouchRuntime::nowUs());
        }
    }

    m_aiAimCoexistWithManualView = coexist;
    m_aiAimSuppressMouseMove = wasAiAimActive;
    m_aiAimManualInputWhileActive = false;
    if (!coexist && wasAiAimActive) {
        setAiAimTouchActive(true, m_aiAimSessionId);
    }
}

void InputConvertGame::setAiAimTouchActive(bool active,
                                           quint64 sessionId,
                                           const qsc::ControlSemanticsContext &context)
{
    const quint64 currentUs = TouchRuntime::nowUs();
    if (context.isValid()) {
        updateContext(context);
    }
    // sessionId==0 is the cleanup/teardown path. It must be allowed to release
    // any lingering AI contact even if the last arm used a nonzero session id.
    if (!active && sessionId != 0 && m_aiAimSessionId != sessionId) {
        return;
    }

    if (m_aiAimCoexistWithManualView) {
        if (active) {
            if (m_aiAimSessionId != sessionId
                && m_aiAimSuppressMouseMove
                && m_ctrlMouseMove.touching
                && m_ctrlMouseMove.ownerKind == MouseMoveOwnerKind::AiAim) {
                stopMouseMoveTimer();
                stopFreeLookContinuousTimer();
                mouseMoveStopTouch(false, true);
            }
            m_aiAimSessionId = sessionId;
            m_aiAimSuppressMouseMove = true;
            m_aiAimManualInputWhileActive = false;
            if (!m_aiAimTouch.touching) {
                startIndependentAiAimTouch();
            }
            return;
        }

        m_aiAimSuppressMouseMove = false;
        m_aiAimManualInputWhileActive = false;
        m_aiAimSessionId = 0;

        const bool preserveLatents = m_ctrlMouseMove.freeLookContinuousReady
            && m_ctrlMouseMove.ownerKind == MouseMoveOwnerKind::AiAim;
        if (m_ctrlMouseMove.touching && m_ctrlMouseMove.ownerKind == MouseMoveOwnerKind::AiAim) {
            stopMouseMoveTimer();
            stopFreeLookContinuousTimer();
            mouseMoveStopTouch(preserveLatents, true);
        }
        if (preserveLatents) {
            armFreeLookLatentHandoff(currentUs);
        }
        m_ctrlMouseMove.lastPos = QPointF();
        // The relay object can be reused on the next arm, but the Android
        // contact itself must be released now. Keeping it physically down
        // pollutes the next manual free-look gesture as a two-finger gesture.
        if (!stopIndependentAiAimTouch(true)) {
            return;
        }
        return;
    }

    if (active) {
        if (m_aiAimSessionId != sessionId) {
            if (!stopIndependentAiAimTouch(true)) {
                return;
            }
            if (m_aiAimSuppressMouseMove
                && m_ctrlMouseMove.touching
                && m_ctrlMouseMove.ownerKind == MouseMoveOwnerKind::AiAim) {
                stopMouseMoveTimer();
                stopFreeLookContinuousTimer();
                mouseMoveStopTouch(false, true);
            }
            m_aiAimSuppressMouseMove = false;
            m_aiAimManualInputWhileActive = false;
            m_ctrlMouseMove.ownerKind = MouseMoveOwnerKind::None;
        }
        m_aiAimSessionId = sessionId;
    }
    if (active) {
        if (m_aiAimSuppressMouseMove
            && (!m_ctrlMouseMove.touching || m_ctrlMouseMove.ownerKind == MouseMoveOwnerKind::AiAim)) {
            return;
        }
        const bool preserveLatents = m_ctrlMouseMove.freeLookContinuousReady
            && isViewMouseMoveOwner(m_ctrlMouseMove.ownerKind);
        stopMouseMoveTimer();
        stopFreeLookContinuousTimer();
        mouseMoveStopTouch(preserveLatents, true);
        if (preserveLatents) {
            armFreeLookLatentHandoff(currentUs);
        }
        m_aiAimSuppressMouseMove = true;
        m_aiAimManualInputWhileActive = false;
        m_ctrlMouseMove.ownerKind = MouseMoveOwnerKind::None;
        resetMouseMoveInputBoundary(currentUs, true, kMouseMoveOwnerSwitchRawDropCount);
        return;
    }

    if (!m_aiAimSuppressMouseMove
        && !(m_ctrlMouseMove.touching && m_ctrlMouseMove.ownerKind == MouseMoveOwnerKind::AiAim)) {
        m_aiAimSessionId = 0;
        return;
    }
    stopMouseMoveTimer();
    stopFreeLookContinuousTimer();
    const bool preserveLatents = m_ctrlMouseMove.freeLookContinuousReady
        && (m_aiAimSuppressMouseMove
            || m_ctrlMouseMove.ownerKind == MouseMoveOwnerKind::AiAim);
    if (m_ctrlMouseMove.touching && m_ctrlMouseMove.ownerKind == MouseMoveOwnerKind::AiAim) {
        mouseMoveStopTouch(preserveLatents, true);
    }
    m_aiAimSuppressMouseMove = false;
    m_aiAimManualInputWhileActive = false;
    m_aiAimSessionId = 0;
    if (preserveLatents) {
        armFreeLookLatentHandoff(currentUs);
    } else {
        resetFreeLookContinuousState();
    }
    m_ctrlMouseMove.ownerKind = MouseMoveOwnerKind::None;
    m_ctrlMouseMove.lastPos = QPointF();
    resetMouseMoveInputBoundary(currentUs, true, kMouseMoveOwnerSwitchRawDropCount);
}

qreal InputConvertGame::currentSteerCombatFactor(quint64 currentUs)
{
    if (m_ctrlSteerWheel.delayData.lastCombatUs == 0) {
        m_ctrlSteerWheel.delayData.lastCombatUs = currentUs;
        m_ctrlSteerWheel.delayData.combatIntensity = clampUnit(m_ctrlSteerWheel.delayData.combatTarget);
        return clampUnit(m_ctrlSteerWheel.delayData.combatIntensity);
    }

    const qreal elapsedUs = qMax<qreal>(0.0, static_cast<qreal>(currentUs - m_ctrlSteerWheel.delayData.lastCombatUs));
    qreal target = clampUnit(m_ctrlSteerWheel.delayData.combatTarget);
    const qreal holdWindowUs = 40000.0 + target * 80000.0;
    if (elapsedUs > holdWindowUs) {
        const qreal fadeProgress = qBound<qreal>(0.0, (elapsedUs - holdWindowUs) / qMax<qreal>(20000.0, holdWindowUs * 1.3), 1.0);
        target *= (1.0 - smoothStep01(fadeProgress));
    }

    const qreal timeConstantUs = target >= m_ctrlSteerWheel.delayData.combatIntensity ? 6000.0 : 28000.0;
    const qreal alpha = clampUnit(elapsedUs / qMax<qreal>(1000.0, timeConstantUs));
    const qreal blend = qBound<qreal>(0.06, 0.18 + 0.70 * smoothStep01(alpha), 1.0);
    m_ctrlSteerWheel.delayData.combatIntensity += (target - m_ctrlSteerWheel.delayData.combatIntensity) * blend;
    m_ctrlSteerWheel.delayData.combatTarget = target;
    m_ctrlSteerWheel.delayData.lastCombatUs = currentUs;

    if (m_ctrlSteerWheel.delayData.combatIntensity < 0.001 && m_ctrlSteerWheel.delayData.combatTarget < 0.001) {
        m_ctrlSteerWheel.delayData.combatIntensity = 0.0;
        m_ctrlSteerWheel.delayData.combatTarget = 0.0;
    }

    return clampUnit(m_ctrlSteerWheel.delayData.combatIntensity);
}

qreal InputConvertGame::updateSteerLoadLevel(quint64 currentUs, qreal tension)
{
    const qreal clampedTension = clampUnit(tension);
    const qreal elapsedUs = m_ctrlSteerWheel.delayData.lastLoadUs > 0
        ? qMax<qreal>(0.0, static_cast<qreal>(currentUs - m_ctrlSteerWheel.delayData.lastLoadUs))
        : 0.0;
    const qreal turnDecayUs = qMax<qreal>(12000.0, m_ctrlSteerWheel.delayData.style.turnDecayUs * 1.35);
    if (elapsedUs > 0.0 && m_ctrlSteerWheel.delayData.recentTurnEnergy > 0.0) {
        const qreal decay = 1.0 - smoothStep01(qBound<qreal>(0.0, elapsedUs / turnDecayUs, 1.0));
        m_ctrlSteerWheel.delayData.recentTurnEnergy *= decay;
    }

    const qreal fastTarget = clampUnit(clampedTension * 0.92
        + m_ctrlSteerWheel.delayData.recentTurnEnergy * 0.24);
    const qreal slowTarget = clampUnit(clampedTension * 0.54
        + m_ctrlSteerWheel.delayData.recentTurnEnergy * 0.10
        + m_ctrlSteerWheel.delayData.slowLoadLevel * 0.08);
    m_ctrlSteerWheel.delayData.fastLoadTarget = fastTarget;
    m_ctrlSteerWheel.delayData.slowLoadTarget = slowTarget;
    if (m_ctrlSteerWheel.delayData.lastLoadUs == 0) {
        m_ctrlSteerWheel.delayData.fastLoadLevel = fastTarget;
        m_ctrlSteerWheel.delayData.slowLoadLevel = slowTarget;
    } else {
        const qreal fastTimeConstantUs = fastTarget >= m_ctrlSteerWheel.delayData.fastLoadLevel
            ? qMax<qreal>(1000.0, m_ctrlSteerWheel.delayData.style.loadRiseUs)
            : qMax<qreal>(1000.0, m_ctrlSteerWheel.delayData.style.loadDecayUs);
        const qreal slowRiseUs = qMax<qreal>(fastTimeConstantUs * 3.2, 22000.0);
        const qreal slowDecayUs = qMax<qreal>(m_ctrlSteerWheel.delayData.style.loadDecayUs * 2.6, 42000.0);
        const qreal slowTimeConstantUs = slowTarget >= m_ctrlSteerWheel.delayData.slowLoadLevel
            ? slowRiseUs
            : slowDecayUs;
        const qreal fastAlpha = clampUnit(elapsedUs / fastTimeConstantUs);
        const qreal slowAlpha = clampUnit(elapsedUs / slowTimeConstantUs);
        const qreal fastBlend = qBound<qreal>(0.08, 0.22 + 0.78 * smoothStep01(fastAlpha), 1.0);
        const qreal slowBlend = qBound<qreal>(0.03, 0.10 + 0.55 * smoothStep01(slowAlpha), 0.72);
        m_ctrlSteerWheel.delayData.fastLoadLevel += (fastTarget - m_ctrlSteerWheel.delayData.fastLoadLevel) * fastBlend;
        m_ctrlSteerWheel.delayData.slowLoadLevel += (slowTarget - m_ctrlSteerWheel.delayData.slowLoadLevel) * slowBlend;
    }
    m_ctrlSteerWheel.delayData.loadLevel = clampUnit(
        m_ctrlSteerWheel.delayData.fastLoadLevel * 0.64
        + m_ctrlSteerWheel.delayData.slowLoadLevel * 0.36);
    m_ctrlSteerWheel.delayData.loadTarget = clampUnit(fastTarget * 0.64 + slowTarget * 0.36);
    m_ctrlSteerWheel.delayData.lastLoadUs = currentUs;

    if (m_ctrlSteerWheel.delayData.fastLoadLevel >= 0.84 || m_ctrlSteerWheel.delayData.slowLoadLevel >= 0.72) {
        if (m_ctrlSteerWheel.delayData.highLoadStartUs == 0) {
            m_ctrlSteerWheel.delayData.highLoadStartUs = currentUs;
        }
    } else {
        m_ctrlSteerWheel.delayData.highLoadStartUs = 0;
    }

    return clampUnit(m_ctrlSteerWheel.delayData.loadLevel);
}

QPointF InputConvertGame::currentSteerHoldCreep(quint64 currentUs, qreal tension, const QSize &basisSize)
{
    Q_UNUSED(tension);
    if (!basisSize.isValid()
        || m_ctrlSteerWheel.delayData.slowLoadLevel < 0.60
        || m_ctrlSteerWheel.delayData.highLoadStartUs == 0
        || m_ctrlSteerWheel.delayData.recentTurnEnergy > 0.05
        || currentSteerCombatFactor(currentUs) > 0.01) {
        return QPointF();
    }

    const qreal heldUs = qMax<qreal>(0.0, static_cast<qreal>(currentUs - m_ctrlSteerWheel.delayData.highLoadStartUs));
    if (heldUs < 70000.0) {
        return QPointF();
    }

    const qreal progress = clampUnit((heldUs - 70000.0) / 120000.0);
    const qreal forward = progress < 0.58
        ? smoothStep01(progress / 0.58)
        : 1.0 - smoothStep01((progress - 0.58) / 0.42) * 0.28;
    const qreal counter = progress > 0.64
        ? smoothStep01((progress - 0.64) / 0.36) * 0.18
        : 0.0;
    const qreal loadGain = qBound<qreal>(0.62, 0.76 + m_ctrlSteerWheel.delayData.slowLoadLevel * 0.36, 1.12);
    const qreal amplitudePx = m_ctrlSteerWheel.delayData.style.creepPx * qMax<qreal>(0.0, forward - counter) * loadGain;
    const QPointF radial = pointFromAngle(m_ctrlSteerWheel.delayData.targetAngle);
    const QPointF posture = pointFromAngle(m_ctrlSteerWheel.delayData.style.mountAngleRad);
    const QPointF creepDirection = normalizedTangent(QPointF(), radial * 0.72 + posture * 0.28);
    return steerLocalToNormalized(creepDirection * amplitudePx, basisSize);
}

TouchRuntime::SampleRequest InputConvertGame::buildSteerTouchSampleRequest(const TouchRuntime::SampleConfig &config,
                                                                           const TouchRuntime::SlotState &slotState,
                                                                           const QPoint &absolutePos,
                                                                           float pressure,
                                                                           AndroidMotioneventAction action,
                                                                           quint64 currentUs)
{
    TouchRuntime::SampleRequest request;
    Q_UNUSED(pressure);
    const SteerContinuousParams &params = m_ctrlSteerWheel.delayData.continuousParams;
    const SteerContinuousState &state = m_ctrlSteerWheel.delayData.continuousState;
    const qreal loadReadout = steerReadoutLoad(state.Lf);
    qreal pressureValue = qBound<qreal>(0.0,
        params.p0 + params.p_n * state.n + params.p_f * loadReadout + params.p_a * state.A,
        1.0);
    const qreal explicitPressure = qBound<qreal>(0.0, pressure, 1.0);
    if (action == AMOTION_EVENT_ACTION_DOWN) {
        pressureValue = qMax(pressureValue, explicitPressure * 0.82);
    } else if (explicitPressure > 0.0) {
        pressureValue = qMax(pressureValue, explicitPressure * 0.94);
    }

    const qreal areaRef = qMax(params.area_readout_ref, params.A_min);
    const qreal areaRatio = qMax<qreal>(0.25, qMax(state.A, params.A_min) / areaRef);
    const qreal radiusValue = qSqrt(areaRef)
        * qPow(areaRatio, params.area_readout_exp)
        * steerReadoutSizeLoadGain(state.Lf);
    const qreal shapeGain = qMax<qreal>(1.0, 1.0 + state.chi);
    qreal majorValue = params.sA * radiusValue * shapeGain;
    qreal minorValue = params.sA * radiusValue / shapeGain;
    if (majorValue < minorValue) {
        qSwap(majorValue, minorValue);
    }

    qreal psi = wrapPiDelta(state.psi);
    if (config.orientationMode == TouchRuntime::TOM_FIXED) {
        psi = 0.0;
    }

    if (action == AMOTION_EVENT_ACTION_UP) {
        const qreal heldMs = m_ctrlSteerWheel.delayData.engageStartUs > 0
            ? qMax<qreal>(0.0, static_cast<qreal>(currentUs - m_ctrlSteerWheel.delayData.engageStartUs) / 1000.0)
            : 0.0;
        const qreal speedNorm = pointNorm(state.v) / qMax<qreal>(0.001, params.v_clip);
        const qreal unload = qBound<qreal>(0.10,
            0.14 + clampUnit(speedNorm) * 0.04 + qMin<qreal>(0.04, heldMs / 1000.0 * 0.08),
            0.24);
        pressureValue = qBound<qreal>(0.0, pressureValue * (1.0 - unload), 1.0);
        majorValue = qMax<qreal>(1.0, majorValue * (0.90 - unload * 0.08));
        minorValue = qMax<qreal>(1.0, minorValue * (0.92 - unload * 0.05));
        psi = wrapPiDelta(psi * 0.40);
    }

    request.pressure = static_cast<float>(pressureValue);
    request.touchMajor = static_cast<quint16>(qMax(1, qRound(majorValue)));
    request.touchMinor = static_cast<quint16>(qMax(1, qRound(minorValue)));
    const int orientation = qRound(9000.0 + psi * (18000.0 / M_PI));
    request.orientation = static_cast<quint16>(qBound(0, orientation, 18000));

    Q_UNUSED(slotState);
    Q_UNUSED(absolutePos);
    return request;
}

TouchRuntime::SampleRequest InputConvertGame::buildFreeLookTouchSampleRequest(const TouchRuntime::SampleConfig &config,
                                                                              float pressure,
                                                                              AndroidMotioneventAction action,
                                                                              quint64 currentUs)
{
    TouchRuntime::SampleRequest request;
    Q_UNUSED(currentUs);
    if (!m_ctrlMouseMove.freeLookContinuousReady) {
        request.pressure = qBound(0.0f, pressure, 1.0f);
        request.touchMajor = qMax(config.touchMajorDefault, config.touchMinorDefault);
        request.touchMinor = qMax<quint16>(1, qMin(config.touchMajorDefault, config.touchMinorDefault));
        request.orientation = 9000;
        return request;
    }

    const FreeLookContinuousParams &params = m_ctrlMouseMove.freeLookParams;
    const FreeLookContinuousState &state = m_ctrlMouseMove.freeLookState;
    qreal pressureValue = clampUnit(params.p0
        + params.p_n * state.n
        + params.p_f * state.Lf
        + params.p_a * state.area);
    const qreal explicitPressure = qBound<qreal>(0.0, pressure, 1.0);
    if (action == AMOTION_EVENT_ACTION_DOWN) {
        pressureValue = qMax(pressureValue, explicitPressure);
    } else if (explicitPressure > 0.0) {
        pressureValue = qMax(pressureValue, explicitPressure * 0.96);
    }

    const qreal radiusValue = qSqrt(qMax(state.area, params.A_min));
    const qreal shapeGain = qMax<qreal>(1.0, 1.0 + state.chi);
    qreal majorValue = params.sA * radiusValue * shapeGain;
    qreal minorValue = params.sA * radiusValue / shapeGain;
    if (majorValue < minorValue) {
        qSwap(majorValue, minorValue);
    }

    qreal psi = wrapPiDelta(state.psi);
    if (config.orientationMode == TouchRuntime::TOM_FIXED) {
        psi = 0.0;
    }

    if (action == AMOTION_EVENT_ACTION_UP) {
        pressureValue = qBound<qreal>(0.0, pressureValue * 0.80, 1.0);
        majorValue = qMax<qreal>(1.0, majorValue * 0.88);
        minorValue = qMax<qreal>(1.0, minorValue * 0.86);
    }

    request.pressure = static_cast<float>(pressureValue);
    request.touchMajor = static_cast<quint16>(qMax(1, qRound(majorValue)));
    request.touchMinor = static_cast<quint16>(qMax(1, qRound(minorValue)));
    request.orientation = static_cast<quint16>(qBound(0, qRound(9000.0 + psi * (18000.0 / M_PI)), 18000));
    return request;
}

// -------- steer wheel event --------

void InputConvertGame::buildStrokeQueue(const QPointF& start, const QPointF& end,
                                        const double& distanceStep, const double& posStepconst,
                                        quint32 lowestTimer, quint32 highestTimer,
                                        const KeyMap::TouchDragParams &touch,
                                        const TouchRuntime::SampleConfig &touchConfig,
                                        QQueue<QPointF>& queuePos, QQueue<quint32>& queueTimer, QQueue<float> &queuePressure,
                                        bool append) {
    if (!append) {
        queuePos.clear();
        queueTimer.clear();
        queuePressure.clear();
    }
    if (distanceStep <= 0.0) {
        return;
    }

    const qreal pathDistance = QLineF(start, end).length();
    if (pathDistance <= 0.0) {
        return;
    }

    const int sampleCount = qMax(1, qCeil(pathDistance / distanceStep));
    const QPointF delta = end - start;
    const QPointF tangent = normalizedTangent(start, end);
    const QPointF normal = perpendicular(tangent);
    const quint32 seed = buildStrokeSeed(start, end, lowestTimer, highestTimer);
    const qreal anchorBias = configAnchorBias(touchConfig);
    const qreal responsivenessBias = configResponsivenessBias(touchConfig);
    const bool anchoredStroke = anchorBias >= 0.78 && touchConfig.orientationMode != TouchRuntime::TOM_FOLLOW_MOTION;
    const qreal lateralAmplitude = qMax<qreal>(0.0,
        posStepconst * (1.0 - anchorBias * 0.45 + responsivenessBias * 0.18) * (anchoredStroke ? 0.62 : 1.14));
    const qreal tangentialAmplitude = lateralAmplitude
        * (anchoredStroke
            ? qMax<qreal>(0.08, 0.18 + responsivenessBias * 0.06 - anchorBias * 0.05)
            : qMax<qreal>(0.18, 0.36 + responsivenessBias * 0.12 - anchorBias * 0.06));
    const float downPressure = qBound(0.0f, touch.downPressure, 1.0f);
    const float movePressure = qBound(0.0f, touch.movePressure, 1.0f);

    for (int index = 1; index <= sampleCount; ++index) {
        const qreal progress = static_cast<qreal>(index) / sampleCount;
        const qreal eased = easeInOutSine(progress);
        const qreal fadeDrop = anchoredStroke
            ? qBound<qreal>(0.20, 0.28 + anchorBias * 0.10 - responsivenessBias * 0.04, 0.42)
            : qBound<qreal>(0.10, 0.18 + anchorBias * 0.06 - responsivenessBias * 0.02, 0.28);
        const qreal fade = 1.0 - fadeDrop * smoothStep01(progress);
        QPointF pos = start + delta * eased;
        pos += tangent * harmonicNoise(seed ^ 0xB5297A4Du, progress, tangentialAmplitude * fade, 0.31);
        pos += normal * harmonicNoise(seed ^ 0x68E31DA4u, progress, lateralAmplitude * fade, 0.83);
        pos.rx() = qBound<qreal>(0.0, pos.x(), 1.0);
        pos.ry() = qBound<qreal>(0.0, pos.y(), 1.0);

        queuePos.enqueue(pos);
        queueTimer.enqueue(buildStrokeDelay(progress, lowestTimer, highestTimer));
        queuePressure.enqueue(buildStrokePressure(progress, downPressure, movePressure, touchConfig));
    }
}

void InputConvertGame::onSteerWheelTimer() {
    int id = getTouchID(m_ctrlSteerWheel.touchKey);
    if (id < 0) {
        resetSteerWheelState();
        return;
    }

    if (m_ctrlSteerWheel.delayData.pressedNum <= 0) {
        scheduleSteerWheelRelease();
        return;
    }

    const TouchRuntime::SampleConfig touchConfig =
        buildTouchConfig(&m_ctrlSteerWheel.delayData.touch.profile);
    const QSize steerBasisSize = effectiveSteerBasisSize(m_frameSize, m_showSize);
    if (!steerBasisSize.isValid()) {
        return;
    }

    const TouchRuntime::SampleConfig steerDirectConfig = buildSteerDirectConfig(touchConfig);
    const quint64 holdNowUs = TouchRuntime::nowUs();
    const qreal basisRadiusPx = qMax<qreal>(1.0, steerBasisRadiusPx(steerBasisSize));
    int emitIntervalMs = 7;
    if (!m_ctrlSteerWheel.delayData.continuousReady) {
        refreshSteerContinuousParams(m_keyMap.getSteerWheelMap(), touchConfig, steerBasisSize);
        primeSteerContinuousKernel(m_ctrlSteerWheel.delayData.centerPos,
                                   m_ctrlSteerWheel.delayData.currentPos,
                                   steerBasisSize);
        syncSteerTouchPoseFromContinuousState(steerBasisSize);
        m_ctrlSteerWheel.delayData.targetAngle = m_ctrlSteerWheel.delayData.currentAngle;
        m_ctrlSteerWheel.delayData.targetRadiusPx = m_ctrlSteerWheel.delayData.currentRadiusPx;
        m_ctrlSteerWheel.delayData.restRadiusPx =
            offsetLengthInPixels(m_ctrlSteerWheel.delayData.anchorPos - m_ctrlSteerWheel.delayData.centerPos, steerBasisSize);
        m_ctrlSteerWheel.delayData.lastModelUs = holdNowUs > static_cast<quint64>(emitIntervalMs * 1000)
            ? holdNowUs - static_cast<quint64>(emitIntervalMs * 1000)
            : holdNowUs;
        m_ctrlSteerWheel.delayData.lastEvalUs = holdNowUs;
        m_ctrlSteerWheel.delayData.continuousReady = true;
    }
    emitIntervalMs = qMax(1, qRound(m_ctrlSteerWheel.delayData.continuousParams.h_nom * 1000.0));

    if (m_ctrlSteerWheel.delayData.lastTurnUs == 0
        || holdNowUs - qMax(m_ctrlSteerWheel.delayData.lastTurnUs, m_ctrlSteerWheel.delayData.engageStartUs) >= 90000) {
        const SteerIntentMode previousIntent = decodeSteerIntentMode(m_ctrlSteerWheel.delayData.intentMode);
        if (previousIntent != SteerIntentMode::SustainedHold || m_ctrlSteerWheel.delayData.lastIntentUs == 0) {
            m_ctrlSteerWheel.delayData.lastIntentUs = holdNowUs;
        }
        m_ctrlSteerWheel.delayData.intentMode = encodeSteerIntentMode(SteerIntentMode::SustainedHold);
    }

    ++m_ctrlSteerWheel.delayData.holdCycle;
    const quint64 previousModelUs = m_ctrlSteerWheel.delayData.lastModelUs > 0
        ? m_ctrlSteerWheel.delayData.lastModelUs
        : holdNowUs;
    const qreal dtSeconds = qMax<qreal>(0.0,
        static_cast<qreal>(holdNowUs - previousModelUs) / 1000000.0);
    SteerSegmentCtx effectiveSegment = m_ctrlSteerWheel.delayData.continuousSegment;
    const qreal preStepTension = clampUnit(
        m_ctrlSteerWheel.delayData.continuousState.r
        / qMax<qreal>(0.001, m_ctrlSteerWheel.delayData.continuousParams.r_safe_hi));
    const QPointF creep = currentSteerHoldCreep(holdNowUs, preStepTension, steerBasisSize);
    SteerContinuousState stepState = m_ctrlSteerWheel.delayData.continuousState;
    if (!creep.isNull()) {
        const QPointF baseTargetOffset = pointFromAngleAndRadius(
            m_ctrlSteerWheel.delayData.continuousSegment.Theta_goal,
            m_ctrlSteerWheel.delayData.continuousSegment.r_goal * basisRadiusPx,
            steerBasisSize);
        const QPointF effectiveOffset = baseTargetOffset + creep;
        const qreal effectiveTheta = angleFromOffset(effectiveOffset, steerBasisSize);
        const qreal effectiveRadius = clampSteerGoalRadius(
            offsetLengthInPixels(effectiveOffset, steerBasisSize) / basisRadiusPx,
            m_ctrlSteerWheel.delayData.continuousParams);
        effectiveSegment = startSteerContinuousSegment(
            &stepState,
            effectiveRadius,
            effectiveTheta,
            m_ctrlSteerWheel.delayData.continuousParams);
    }
    m_ctrlSteerWheel.delayData.continuousState = stepSteerVariableH(
        stepState,
        effectiveSegment,
        dtSeconds,
        m_ctrlSteerWheel.delayData.continuousParams,
        m_ctrlSteerWheel.delayData.sessionSeed);
    m_ctrlSteerWheel.delayData.lastModelUs = holdNowUs;

    SteerEvalState evalState;
    evalState.theta = m_ctrlSteerWheel.delayData.continuousState.theta;
    evalState.rPx = m_ctrlSteerWheel.delayData.continuousState.r * basisRadiusPx;
    evalState.omega = m_ctrlSteerWheel.delayData.continuousState.omega;
    evalState.vrPx = m_ctrlSteerWheel.delayData.continuousState.v_r * basisRadiusPx;
    evalState.tension = clampUnit(m_ctrlSteerWheel.delayData.continuousState.r
                                  / qMax<qreal>(0.001, m_ctrlSteerWheel.delayData.continuousParams.r_safe_hi));
    evalState.turnEnergy = clampUnit(
        pointNorm(m_ctrlSteerWheel.delayData.continuousState.v)
        / qMax<qreal>(0.001, m_ctrlSteerWheel.delayData.continuousParams.v_clip));
    updateSteerLoadLevel(holdNowUs,
                         clampUnit(evalState.tension + evalState.turnEnergy * 0.12));

    m_ctrlSteerWheel.delayData.evalState = evalState;
    m_ctrlSteerWheel.delayData.currentAngle = evalState.theta;
    m_ctrlSteerWheel.delayData.currentRadiusPx = evalState.rPx;
    m_ctrlSteerWheel.delayData.targetAngle = m_ctrlSteerWheel.delayData.continuousSegment.Theta_goal;
    m_ctrlSteerWheel.delayData.targetRadiusPx = m_ctrlSteerWheel.delayData.continuousSegment.r_goal * basisRadiusPx;
    m_ctrlSteerWheel.delayData.lastEvalUs = holdNowUs;
    syncSteerTouchPoseFromContinuousState(steerBasisSize);
    sendTouchMoveEventWithConfig(id, m_ctrlSteerWheel.delayData.currentPos,
                                 qBound(0.0f, m_ctrlSteerWheel.delayData.touch.movePressure, 1.0f),
                                 &m_ctrlSteerWheel.delayData.touch.profile,
                                 &steerDirectConfig);

    if (m_ctrlSteerWheel.delayData.timer) {
        m_ctrlSteerWheel.delayData.timer->start(emitIntervalMs);
    }
}

void InputConvertGame::onSteerWheelReleaseTimer()
{
    if (m_ctrlSteerWheel.delayData.pressedNum != 0) {
        return;
    }
    if (!m_ctrlSteerWheel.delayData.releaseFading) {
        const int id = getTouchID(m_ctrlSteerWheel.touchKey);
        const QSize steerBasisSize = effectiveSteerBasisSize(m_frameSize, m_showSize);
        if (id >= 0 && steerBasisSize.isValid() && !m_ctrlSteerWheel.delayData.centerPos.isNull()) {
            const TouchRuntime::SampleConfig touchConfig =
                buildTouchConfig(&m_ctrlSteerWheel.delayData.touch.profile);
            const TouchRuntime::SampleConfig steerDirectConfig = buildSteerDirectConfig(touchConfig);
            m_ctrlSteerWheel.delayData.releaseFading = true;
            applySteerReleaseFadeState(&m_ctrlSteerWheel.delayData.continuousState,
                                       m_ctrlSteerWheel.delayData.continuousParams,
                                       m_ctrlSteerWheel.delayData.sessionSeed,
                                       m_ctrlSteerWheel.delayData.targetSerial);
            syncSteerTouchPoseFromContinuousState(steerBasisSize);
            sendTouchMoveEventWithConfig(id, m_ctrlSteerWheel.delayData.currentPos,
                                         0.0f,
                                         &m_ctrlSteerWheel.delayData.touch.profile,
                                         &steerDirectConfig);
            if (m_ctrlSteerWheel.delayData.releaseTimer) {
                m_ctrlSteerWheel.delayData.releaseTimer->start(qMax(1, m_ctrlSteerWheel.delayData.releaseFadeMs));
                return;
            }
        }
    }
    releaseSteerWheelTouch();
}

void InputConvertGame::processSteerWheel(const KeyMap::KeyMapNode &node, const qsc::KeyInputSnapshot *from)
{
    int key = from->key();
    bool flag = from->type() == QEvent::KeyPress;
    bool *pressedState = nullptr;
    // identify keys
    if (key == node.data.steerWheel.up.key) {
        pressedState = &m_ctrlSteerWheel.pressedUp;
    } else if (key == node.data.steerWheel.right.key) {
        pressedState = &m_ctrlSteerWheel.pressedRight;
    } else if (key == node.data.steerWheel.down.key) {
        pressedState = &m_ctrlSteerWheel.pressedDown;
    } else { // left
        pressedState = &m_ctrlSteerWheel.pressedLeft;
    }

    bool previousState = pressedState ? *pressedState : false;
    if (flag && previousState) {
        const bool hasActiveTouch = m_ctrlSteerWheel.touchKey != Qt::Key_unknown
            && getTouchID(m_ctrlSteerWheel.touchKey) >= 0;
        const bool timerActive = m_ctrlSteerWheel.delayData.timer
            && m_ctrlSteerWheel.delayData.timer->isActive();
        if (!hasActiveTouch && !timerActive) {
            resetSteerWheelState(true);
            previousState = false;
        }
    }

    if (previousState == flag) {
        return;
    }
    if (pressedState) {
        *pressedState = flag;
    }
    if (flag) {
        stopSteerWheelReleaseTimer();
    }

    // calc offset and pressed number
    QPointF offset(0.0, 0.0);
    int pressedNum = 0;
    if (m_ctrlSteerWheel.pressedUp) {
        ++pressedNum;
        offset.ry() -= node.data.steerWheel.up.extendOffset;
    }
    if (m_ctrlSteerWheel.pressedRight) {
        ++pressedNum;
        offset.rx() += node.data.steerWheel.right.extendOffset;
    }
    if (m_ctrlSteerWheel.pressedDown) {
        ++pressedNum;
        offset.ry() += node.data.steerWheel.down.extendOffset;
    }
    if (m_ctrlSteerWheel.pressedLeft) {
        ++pressedNum;
        offset.rx() -= node.data.steerWheel.left.extendOffset;
    }
    m_ctrlSteerWheel.delayData.pressedNum = pressedNum;
    m_ctrlSteerWheel.delayData.touch = node.data.steerWheel.touch;

    // last key release and timer no active, active timer to detouch
    if (pressedNum == 0) {
        scheduleSteerWheelRelease();
        return;
    }

    const TouchRuntime::SampleConfig touchConfig = buildTouchConfig(&node.data.steerWheel.touch.profile);
    const TouchRuntime::SampleConfig steerDirectConfig = buildSteerDirectConfig(touchConfig);
    const QSize steerBasisSize = effectiveSteerBasisSize(m_frameSize, m_showSize);
    const quint64 nowUs = TouchRuntime::nowUs();
    const quint32 sessionSalt = static_cast<quint32>(nowUs ^ (nowUs >> 32));

    int id = m_ctrlSteerWheel.touchKey != Qt::Key_unknown ? getTouchID(m_ctrlSteerWheel.touchKey) : -1;
    bool newTouch = false;
    if (id < 0) {
        m_ctrlSteerWheel.touchKey = kSteerWheelTouchToken;
        id = attachTouchID(m_ctrlSteerWheel.touchKey);
        if (id < 0) {
            resetSteerWheelState();
            return;
        }
        m_ctrlSteerWheel.delayData.sessionSeed = buildSteerWheelSessionSeed(node.data.steerWheel.centerPos,
                                                                            offset,
                                                                            steerBasisSize,
                                                                            sessionSalt);
        m_ctrlSteerWheel.delayData.style = buildSteerWheelHumanStyle(m_ctrlSteerWheel.delayData.sessionSeed,
                                                                     touchConfig,
                                                                     steerBasisSize);
        m_ctrlSteerWheel.delayData.centerPos = sampleSteerWheelSessionCenter(node.data.steerWheel.centerPos,
                                                                             steerBasisSize,
                                                                             m_ctrlSteerWheel.delayData.sessionSeed);
        m_ctrlSteerWheel.delayData.targetSerial = 1;
        m_ctrlSteerWheel.delayData.holdCycle = 0;
        m_ctrlSteerWheel.delayData.anchorPos = buildSteerWheelAnchorPos(m_ctrlSteerWheel.delayData.centerPos,
                                                                        offset,
                                                                        steerBasisSize,
                                                                        touchConfig,
                                                                        m_ctrlSteerWheel.delayData.style,
                                                                        m_ctrlSteerWheel.delayData.sessionSeed);
        const QPointF anchorPos = m_ctrlSteerWheel.delayData.anchorPos;
        m_ctrlSteerWheel.delayData.currentPos = anchorPos;
        m_ctrlSteerWheel.delayData.holdPos = anchorPos;
        const QPointF restOffset = anchorPos - m_ctrlSteerWheel.delayData.centerPos;
        m_ctrlSteerWheel.delayData.currentAngle = angleFromOffset(restOffset, steerBasisSize);
        m_ctrlSteerWheel.delayData.currentRadiusPx = offsetLengthInPixels(restOffset, steerBasisSize);
        m_ctrlSteerWheel.delayData.targetAngle = m_ctrlSteerWheel.delayData.currentAngle;
        m_ctrlSteerWheel.delayData.targetRadiusPx = m_ctrlSteerWheel.delayData.currentRadiusPx;
        m_ctrlSteerWheel.delayData.restRadiusPx = m_ctrlSteerWheel.delayData.currentRadiusPx;
        m_ctrlSteerWheel.delayData.angularVelocity = 0.0;
        m_ctrlSteerWheel.delayData.radialVelocityPx = 0.0;
        m_ctrlSteerWheel.delayData.transitionKick = 1.0;
        m_ctrlSteerWheel.delayData.engageStartUs = nowUs;
        m_ctrlSteerWheel.delayData.lastTurnUs = 0;
        m_ctrlSteerWheel.delayData.turnCarryAngle = 0.0;
        m_ctrlSteerWheel.delayData.turnCarryMagnitude = 0.0;
        m_ctrlSteerWheel.delayData.recentTurnEnergy = 0.0;
        m_ctrlSteerWheel.delayData.lastTurnSign = 0;
        m_ctrlSteerWheel.delayData.lastLoadUs = 0;
        m_ctrlSteerWheel.delayData.highLoadStartUs = 0;
        m_ctrlSteerWheel.delayData.retargetSeatUs = 0;
        m_ctrlSteerWheel.delayData.combatUntilUs = 0;
        m_ctrlSteerWheel.delayData.lastCombatUs = nowUs;
        m_ctrlSteerWheel.delayData.loadLevel = 0.0;
        m_ctrlSteerWheel.delayData.loadTarget = 0.0;
        m_ctrlSteerWheel.delayData.fastLoadLevel = 0.0;
        m_ctrlSteerWheel.delayData.slowLoadLevel = 0.0;
        m_ctrlSteerWheel.delayData.fastLoadTarget = 0.0;
        m_ctrlSteerWheel.delayData.slowLoadTarget = 0.0;
        m_ctrlSteerWheel.delayData.combatIntensity = 0.0;
        m_ctrlSteerWheel.delayData.combatTarget = 0.0;
        m_ctrlSteerWheel.delayData.lastIntentUs = nowUs;
        m_ctrlSteerWheel.delayData.intentMode = encodeSteerIntentMode(SteerIntentMode::CommittedTurn);
        m_ctrlSteerWheel.delayData.microCorrectionStreak = 0;
        m_ctrlSteerWheel.delayData.lastEvalUs = nowUs;
        m_ctrlSteerWheel.delayData.lastModelUs = nowUs;
        refreshSteerContinuousParams(node, touchConfig, steerBasisSize);
        primeSteerContinuousKernel(m_ctrlSteerWheel.delayData.centerPos, anchorPos, steerBasisSize);
        syncSteerTouchPoseFromContinuousState(steerBasisSize);
        m_ctrlSteerWheel.delayData.phase = 1;
        m_ctrlSteerWheel.delayData.polarReady = false;
        m_ctrlSteerWheel.delayData.polarGoal.thetaTarget = m_ctrlSteerWheel.delayData.currentAngle;
        m_ctrlSteerWheel.delayData.polarGoal.radiusTargetPx = m_ctrlSteerWheel.delayData.currentRadiusPx;
        m_ctrlSteerWheel.delayData.polarTransient = SteerPolarTransient();
        m_ctrlSteerWheel.delayData.evalState.theta = m_ctrlSteerWheel.delayData.currentAngle;
        m_ctrlSteerWheel.delayData.evalState.rPx = m_ctrlSteerWheel.delayData.currentRadiusPx;
        m_ctrlSteerWheel.delayData.evalState.tension = clampUnit(
            m_ctrlSteerWheel.delayData.currentRadiusPx / qMax<qreal>(1.0, m_ctrlSteerWheel.delayData.restRadiusPx));
        sendTouchEventWithConfig(id,
                                 anchorPos,
                                 AMOTION_EVENT_ACTION_DOWN,
                                 buildStrokeStartPressure(m_showSize, node.data.steerWheel.touch, touchConfig),
                                 &node.data.steerWheel.touch.profile,
                                 &steerDirectConfig);
        newTouch = true;
    } else if (!m_ctrlSteerWheel.delayData.sessionSeed) {
        m_ctrlSteerWheel.delayData.sessionSeed = buildSteerWheelSessionSeed(node.data.steerWheel.centerPos,
                                                                            offset,
                                                                            steerBasisSize,
                                                                            sessionSalt);
        m_ctrlSteerWheel.delayData.style = buildSteerWheelHumanStyle(m_ctrlSteerWheel.delayData.sessionSeed,
                                                                     touchConfig,
                                                                     steerBasisSize);
        if (m_ctrlSteerWheel.delayData.centerPos.isNull()) {
            m_ctrlSteerWheel.delayData.centerPos = sampleSteerWheelSessionCenter(node.data.steerWheel.centerPos,
                                                                                 steerBasisSize,
                                                                                 m_ctrlSteerWheel.delayData.sessionSeed);
        }
    }

    if (m_ctrlSteerWheel.delayData.anchorPos.isNull()) {
        const QPointF steerCenterPos = m_ctrlSteerWheel.delayData.centerPos.isNull()
            ? node.data.steerWheel.centerPos
            : m_ctrlSteerWheel.delayData.centerPos;
        m_ctrlSteerWheel.delayData.anchorPos = buildSteerWheelAnchorPos(steerCenterPos,
                                                                        offset,
                                                                        steerBasisSize,
                                                                        touchConfig,
                                                                        m_ctrlSteerWheel.delayData.style,
                                                                        m_ctrlSteerWheel.delayData.sessionSeed);
    }

    const qreal preCombatFactor = currentSteerCombatFactor(nowUs);
    const SteerPolarGoal polarGoal = buildSteerPolarGoal(node,
                                                         offset,
                                                         steerBasisSize,
                                                         touchConfig,
                                                         m_ctrlSteerWheel.delayData.style,
                                                         m_ctrlSteerWheel.delayData.sessionSeed,
                                                         m_ctrlSteerWheel.delayData.targetSerial + 1,
                                                         m_ctrlSteerWheel.delayData.fastLoadLevel,
                                                         m_ctrlSteerWheel.delayData.slowLoadLevel,
                                                         preCombatFactor);
    const QPointF steerCenterPos = m_ctrlSteerWheel.delayData.centerPos.isNull()
        ? node.data.steerWheel.centerPos
        : m_ctrlSteerWheel.delayData.centerPos;
    const qreal previousAngle = m_ctrlSteerWheel.delayData.polarReady
        ? m_ctrlSteerWheel.delayData.currentAngle
        : angleFromOffset(m_ctrlSteerWheel.delayData.currentPos - steerCenterPos, steerBasisSize);
    const qreal previousRadiusPx = m_ctrlSteerWheel.delayData.polarReady
        ? m_ctrlSteerWheel.delayData.currentRadiusPx
        : offsetLengthInPixels(m_ctrlSteerWheel.delayData.currentPos - steerCenterPos, steerBasisSize);
    const qreal baseTargetAngle = polarGoal.thetaTarget;
    const qreal baseTargetRadiusPx = polarGoal.radiusTargetPx;
    const qreal angleDelta = wrapRadians(baseTargetAngle - previousAngle);
    if (!newTouch) {
        const qreal angleAbsDeg = qRadiansToDegrees(qAbs(angleDelta));
        const qreal radiusSeverity = qMin<qreal>(1.0,
            qAbs(baseTargetRadiusPx - m_ctrlSteerWheel.delayData.targetRadiusPx) / qMax<qreal>(1.0, baseTargetRadiusPx));
        const qreal elapsedTurnMs = m_ctrlSteerWheel.delayData.lastTurnUs > 0
            ? qMax<qreal>(1.0, static_cast<qreal>(nowUs - m_ctrlSteerWheel.delayData.lastTurnUs) / 1000.0)
            : 8.0;
        const qreal angleSpeed = angleAbsDeg / elapsedTurnMs;
        const qreal continuousTurnEnergy = qBound<qreal>(0.0,
            qMax<qreal>(0.0, (angleAbsDeg - 8.0) / 24.0)
                + qMax<qreal>(0.0, (angleSpeed - 1.2) / 6.5)
                + radiusSeverity * 0.55,
            1.0);
        const int turnSign = angleDelta >= 0.0 ? 1 : -1;
        const bool oppositeAlternation = m_ctrlSteerWheel.delayData.lastTurnSign != 0
            && turnSign != m_ctrlSteerWheel.delayData.lastTurnSign
            && m_ctrlSteerWheel.delayData.lastTurnUs > 0
            && (nowUs - m_ctrlSteerWheel.delayData.lastTurnUs) <= 120000;
        const bool sameDirectionMicroCorrection = !oppositeAlternation
            && angleAbsDeg >= 8.0
            && angleAbsDeg < 16.0
            && radiusSeverity < 0.045
            && elapsedTurnMs >= 20.0
            && elapsedTurnMs <= 90.0
            && turnSign == m_ctrlSteerWheel.delayData.lastTurnSign;
        if (m_ctrlSteerWheel.delayData.turnCarryMagnitude > 0.0 && m_ctrlSteerWheel.delayData.lastTurnUs > 0) {
            const qreal decayElapsedUs = qMax<qreal>(0.0, static_cast<qreal>(nowUs - m_ctrlSteerWheel.delayData.lastTurnUs));
            if (decayElapsedUs >= m_ctrlSteerWheel.delayData.style.turnDecayUs) {
                m_ctrlSteerWheel.delayData.turnCarryMagnitude = 0.0;
            } else if (decayElapsedUs >= 4000.0) {
                m_ctrlSteerWheel.delayData.turnCarryMagnitude *= qBound<qreal>(0.42,
                    1.0 - decayElapsedUs / qMax<qreal>(1.0, m_ctrlSteerWheel.delayData.style.turnDecayUs * 1.35),
                    0.86);
            }
        }
        if (m_ctrlSteerWheel.delayData.recentTurnEnergy > 0.0 && m_ctrlSteerWheel.delayData.lastTurnUs > 0) {
            const qreal decayElapsedUs = qMax<qreal>(0.0, static_cast<qreal>(nowUs - m_ctrlSteerWheel.delayData.lastTurnUs));
            const qreal decayWindowUs = qMax<qreal>(12000.0, m_ctrlSteerWheel.delayData.style.turnDecayUs * 1.5);
            const qreal decay = 1.0 - smoothStep01(qBound<qreal>(0.0, decayElapsedUs / decayWindowUs, 1.0));
            m_ctrlSteerWheel.delayData.recentTurnEnergy *= decay;
        }
        if (sameDirectionMicroCorrection) {
            m_ctrlSteerWheel.delayData.microCorrectionStreak = qMin(4, m_ctrlSteerWheel.delayData.microCorrectionStreak + 1);
        } else if (m_ctrlSteerWheel.delayData.microCorrectionStreak > 0) {
            m_ctrlSteerWheel.delayData.microCorrectionStreak = qMax(0,
                m_ctrlSteerWheel.delayData.microCorrectionStreak - (oppositeAlternation ? 2 : 1));
        }
        if (continuousTurnEnergy > 0.0) {
            const SteerIntentMode nextIntent = oppositeAlternation
                ? SteerIntentMode::PanicAlternation
                : (sameDirectionMicroCorrection && m_ctrlSteerWheel.delayData.microCorrectionStreak >= 1
                    ? SteerIntentMode::MicroCorrection
                    : (continuousTurnEnergy >= 0.48 || angleAbsDeg >= 22.0 || radiusSeverity >= 0.05
                    ? SteerIntentMode::CommittedTurn
                    : SteerIntentMode::SustainedHold));
            const qreal severity = qBound<qreal>(0.0,
                qMax<qreal>(continuousTurnEnergy,
                    (qAbs(angleDelta) - m_ctrlSteerWheel.delayData.style.turnThresholdRad)
                        / qMax<qreal>(0.05, qDegreesToRadians(55.0))),
                1.0);
            qreal carry = qBound<qreal>(0.18,
                0.34 + severity * 0.34 * m_ctrlSteerWheel.delayData.style.turnAggression,
                0.82);
            const qreal tangentAngle = wrapRadians(baseTargetAngle + (turnSign >= 0 ? M_PI * 0.5 : -M_PI * 0.5));
            if (!oppositeAlternation
                && turnSign == m_ctrlSteerWheel.delayData.lastTurnSign
                && m_ctrlSteerWheel.delayData.lastTurnUs > 0
                && (nowUs - m_ctrlSteerWheel.delayData.lastTurnUs) <= 16000) {
                carry = qMax(carry, m_ctrlSteerWheel.delayData.turnCarryMagnitude * 0.62);
                m_ctrlSteerWheel.delayData.turnCarryAngle = wrapRadians(
                    m_ctrlSteerWheel.delayData.turnCarryAngle * 0.38 + tangentAngle * 0.62);
            } else {
                carry = qMax(carry, m_ctrlSteerWheel.delayData.turnCarryMagnitude * 0.35);
                m_ctrlSteerWheel.delayData.turnCarryAngle = tangentAngle;
            }
            m_ctrlSteerWheel.delayData.turnCarryMagnitude = qBound<qreal>(0.0, carry, 1.0);
            m_ctrlSteerWheel.delayData.recentTurnEnergy = qBound<qreal>(0.0,
                m_ctrlSteerWheel.delayData.recentTurnEnergy * (oppositeAlternation ? 0.28 : 0.45)
                    + carry * (oppositeAlternation ? 0.92 : 0.72),
                1.0);
            m_ctrlSteerWheel.delayData.intentMode = encodeSteerIntentMode(nextIntent);
            m_ctrlSteerWheel.delayData.lastIntentUs = nowUs;
            m_ctrlSteerWheel.delayData.lastTurnSign = turnSign;
            m_ctrlSteerWheel.delayData.lastTurnUs = nowUs;
            if (angleAbsDeg >= 20.0 || radiusSeverity >= 0.05) {
                m_ctrlSteerWheel.delayData.retargetSeatUs = nowUs;
            }
            m_ctrlSteerWheel.delayData.highLoadStartUs = 0;
            const qreal alternationContribution = oppositeAlternation
                ? qBound<qreal>(0.42, 0.54 + angleSpeed * 0.035 + angleAbsDeg / 65.0, 1.0)
                : 0.0;
            const qreal sameDirectionContribution = sameDirectionMicroCorrection
                ? qBound<qreal>(0.14,
                    0.16 + m_ctrlSteerWheel.delayData.microCorrectionStreak * 0.08
                        + angleSpeed * 0.010 + angleAbsDeg / 120.0,
                    0.58)
                : 0.0;
            const qreal radiusContribution = qBound<qreal>(0.0, radiusSeverity * 0.42, 0.26);
            const qreal angleSpeedContribution = qBound<qreal>(0.0, (angleSpeed - 2.6) / 9.0, 0.30);
            const qreal combatContribution = qBound<qreal>(0.0,
                qMax(alternationContribution, sameDirectionContribution)
                    + radiusContribution + angleSpeedContribution,
                1.0);
            m_ctrlSteerWheel.delayData.combatTarget = qMax(
                m_ctrlSteerWheel.delayData.combatTarget * (oppositeAlternation ? 0.72 : 0.64),
                combatContribution);
            m_ctrlSteerWheel.delayData.lastCombatUs = nowUs;
        }
    }
    m_ctrlSteerWheel.delayData.targetSerial++;
    m_ctrlSteerWheel.delayData.polarGoal = polarGoal;
    m_ctrlSteerWheel.delayData.holdPos = clampUnitPoint(
        steerCenterPos
        + pointFromAngleAndRadius(polarGoal.thetaTarget, polarGoal.radiusTargetPx, steerBasisSize));
    clearSteerWheelQueues();

    if (id < 0) {
        resetSteerWheelState();
        return;
    }

    if (m_ctrlSteerWheel.delayData.currentPos.isNull()) {
        m_ctrlSteerWheel.delayData.currentPos = m_ctrlSteerWheel.delayData.anchorPos.isNull()
            ? steerCenterPos
            : m_ctrlSteerWheel.delayData.anchorPos;
    }

    const qreal newTargetAngle = polarGoal.thetaTarget;
    const qreal newTargetRadiusPx = polarGoal.radiusTargetPx;
    if (!m_ctrlSteerWheel.delayData.polarReady) {
        m_ctrlSteerWheel.delayData.currentAngle = previousAngle;
        m_ctrlSteerWheel.delayData.currentRadiusPx = previousRadiusPx;
        m_ctrlSteerWheel.delayData.restRadiusPx = offsetLengthInPixels(
            m_ctrlSteerWheel.delayData.anchorPos - steerCenterPos, steerBasisSize);
        m_ctrlSteerWheel.delayData.angularVelocity = 0.0;
        m_ctrlSteerWheel.delayData.radialVelocityPx = 0.0;
        m_ctrlSteerWheel.delayData.lastEvalUs = nowUs;
        m_ctrlSteerWheel.delayData.evalState.theta = previousAngle;
        m_ctrlSteerWheel.delayData.evalState.rPx = previousRadiusPx;
        m_ctrlSteerWheel.delayData.polarReady = true;
    }
    const qreal radiusSeverity = qMin<qreal>(1.0,
        qAbs(newTargetRadiusPx - previousRadiusPx) / qMax<qreal>(1.0, qMax(newTargetRadiusPx, previousRadiusPx)));
    m_ctrlSteerWheel.delayData.polarGoal = polarGoal;
    if (!m_ctrlSteerWheel.delayData.continuousReady) {
        refreshSteerContinuousParams(node, touchConfig, steerBasisSize);
        primeSteerContinuousKernel(steerCenterPos, m_ctrlSteerWheel.delayData.currentPos, steerBasisSize);
    }
    retargetSteerContinuousKernel(newTargetRadiusPx, newTargetAngle, steerBasisSize, newTouch);

    if (!m_ctrlSteerWheel.delayData.timer) {
        return;
    }
    if (m_ctrlSteerWheel.delayData.timer->isActive()) {
        m_ctrlSteerWheel.delayData.timer->stop();
    }
    onSteerWheelTimer();
    return;
}

// -------- key event --------
int InputConvertGame::tapDurationMs(const KeyMap::DelayClickNode::TouchTapParams &touch, bool includeFallPhase) const
{
    const qreal totalMs = touch.onsetMs + touch.riseMs + touch.holdMs + (includeFallPhase ? touch.fallMs : 0.0);
    return qMax(20, qRound(totalMs));
}

qreal InputConvertGame::singlePointDownDurationMs(const KeyMap::DelayClickNode::TouchTapParams &touch) const
{
    return qMax<qreal>(12.0, touch.onsetMs + touch.riseMs);
}

qreal InputConvertGame::singlePointReleaseDurationMs(const KeyMap::DelayClickNode::TouchTapParams &touch) const
{
    Q_UNUSED(touch)
    return kSinglePointReleaseDurationMsExact;
}

int InputConvertGame::tapRecoveryMs(const KeyMap::DelayClickNode::TouchTapParams &touch) const
{
    const qreal releaseWindowMs = qMax<qreal>(touch.profile.releaseHoldMs, touch.fallMs * 0.75);
    return qMax(8, qRound(releaseWindowMs));
}

qint64 InputConvertGame::nextSyntheticTapStateId()
{
    if (m_nextSyntheticTapStateId == std::numeric_limits<qint64>::max()) {
        m_nextSyntheticTapStateId = 1;
    } else {
        ++m_nextSyntheticTapStateId;
    }
    return m_nextSyntheticTapStateId;
}

int InputConvertGame::nextSyntheticTapTouchKey()
{
    if (m_nextSyntheticTapTouchKey == std::numeric_limits<int>::min()) {
        m_nextSyntheticTapTouchKey = -1;
    }

    const int touchKey = m_nextSyntheticTapTouchKey;
    --m_nextSyntheticTapTouchKey;
    return touchKey;
}

void InputConvertGame::processClickTwiceCompat(const QPointF &clickPos,
                                               const KeyMap::DelayClickNode::TouchTapParams &touch,
                                               QEvent::Type triggerType,
                                               int sourceKey)
{
    if (triggerType != QEvent::KeyPress
        && triggerType != QEvent::MouseButtonPress
        && triggerType != QEvent::MouseButtonDblClick) {
        return;
    }

    KeyMap::DelayClickNode nodes[2];
    const int interTapDelayMs = qMax(24, tapRecoveryMs(touch) + qRound(qMin<qreal>(touch.riseMs + touch.holdMs * 0.5, 36.0)));
    nodes[0].delay = 24;
    nodes[0].pos = clickPos;
    nodes[0].touch = touch;
    nodes[1].delay = interTapDelayMs;
    nodes[1].pos = clickPos;
    nodes[1].touch = touch;

    processClickMultiNodes(nodes, 2, touch, triggerType, sourceKey, false);
}

qint64 InputConvertGame::mouseButtonTapStateKey(Qt::MouseButton button) const
{
    return -0x100000LL - static_cast<qint64>(button);
}

void InputConvertGame::startPressuredTapGesture(qint64 stateKey, int touchKey, const QPointF &clickPos,
                                                const KeyMap::DelayClickNode::TouchTapParams &touch)
{
    appendSinglePointTrace(QStringLiteral("tap-start-request stateKey=%1 key=%2 pos=(%3,%4)")
                               .arg(stateKey)
                               .arg(touchKey)
                               .arg(clickPos.x(), 0, 'f', 4)
                               .arg(clickPos.y(), 0, 'f', 4));
    startSinglePointTouch(stateKey, touchKey, clickPos, touch);
}

void InputConvertGame::stopPressuredTapGesture(qint64 stateKey, int touchKey, const QPointF &clickPos,
                                               const KeyMap::DelayClickNode::TouchTapParams &touch)
{
    appendSinglePointTrace(QStringLiteral("tap-stop-request stateKey=%1 key=%2 pos=(%3,%4) hasState=%5")
                               .arg(stateKey)
                               .arg(touchKey)
                               .arg(clickPos.x(), 0, 'f', 4)
                               .arg(clickPos.y(), 0, 'f', 4)
                               .arg(m_singlePointTouches.contains(stateKey) ? 1 : 0));
    if (m_singlePointTouches.contains(stateKey)) {
        // Physical release should tear the tap down immediately.
        // Keeping a timer-owned release tail here makes rapid repeat taps much
        // more likely to overlap with the next press and leave stale fingers.
        stopSinglePointTouch(stateKey, true);
        return;
    }

    stopKeyClickPressureEnvelope(stateKey);
    appendSinglePointTrace(QStringLiteral("tap-stop-stale-ignored stateKey=%1 key=%2")
                               .arg(stateKey)
                               .arg(touchKey));
}

void InputConvertGame::startSinglePointTouch(qint64 stateKey,
                                             int touchKey,
                                             const QPointF &clickPos,
                                             const KeyMap::DelayClickNode::TouchTapParams &touch)
{
    auto existing = m_singlePointTouches.find(stateKey);
    if (existing != m_singlePointTouches.end()) {
        appendSinglePointTrace(QStringLiteral("tap-down-ignore stateKey=%1 key=%2 phase=%3 slot=%4")
                                   .arg(stateKey)
                                   .arg(touchKey)
                                   .arg(static_cast<int>(existing.value().phase))
                                   .arg(existing.value().touchId));
        if (singlePointDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[single-point] down-ignore stateKey=%1 touchKey=%2 phase=%3 slot=%4")
                                     .arg(stateKey)
                                     .arg(touchKey)
                                     .arg(static_cast<int>(existing.value().phase))
                                     .arg(existing.value().touchId);
        }
        return;
    }

    stopSinglePointTouch(stateKey, true);

    const quint64 nowUs = TouchRuntime::nowUs();
    SinglePointTouchState state;
    initSinglePointTouchState(state, touchKey, clickPos, touch, nowUs);
    m_singlePointTouches.insert(stateKey, state);
    auto it = m_singlePointTouches.find(stateKey);
    if (it == m_singlePointTouches.end()) {
        return;
    }

    PendingSinglePointDetach pending;
    const bool hasPendingDetach = findPendingSinglePointDetachForKey(touchKey, &pending);
    const quint64 earliestStartUs = hasPendingDetach ? pending.releasedUs + kSinglePointRestartGuardUs : 0ULL;
    if (hasPendingDetach && pending.releasedUs > 0 && nowUs < earliestStartUs) {
        it.value().phase = SinglePointPhase::PendingStart;
        it.value().pressed = true;
        it.value().scheduledStartUs = earliestStartUs;
        appendSinglePointTrace(QStringLiteral("tap-down-defer stateKey=%1 key=%2 untilUs=%3 waitMs=%4")
                                   .arg(stateKey)
                                   .arg(touchKey)
                                   .arg(QString::number(earliestStartUs))
                                   .arg(static_cast<qreal>(earliestStartUs - nowUs) / 1000.0, 0, 'f', 3));
        if (singlePointDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[single-point] down-defer stateKey=%1 touchKey=%2 waitMs=%3")
                                     .arg(stateKey)
                                     .arg(touchKey)
                                     .arg(static_cast<qreal>(earliestStartUs - nowUs) / 1000.0, 0, 'f', 3);
        }
        if (m_singlePointTimer && !m_singlePointTimer->isActive()) {
            m_singlePointTimer->start();
        }
        return;
    }

    if (!armSinglePointTouchState(stateKey, it.value(), nowUs)) {
        m_singlePointTouches.erase(it);
        return;
    }

    if (m_singlePointTimer && !m_singlePointTimer->isActive()) {
        m_singlePointTimer->start();
    }
}

void InputConvertGame::requestSinglePointRelease(qint64 stateKey)
{
    stopSinglePointTouch(stateKey, true);
}

void InputConvertGame::stopSinglePointTouch(qint64 stateKey, bool sendUp)
{
    auto it = m_singlePointTouches.find(stateKey);
    if (it == m_singlePointTouches.end()) {
        appendSinglePointTrace(QStringLiteral("tap-stop-miss stateKey=%1 sendUp=%2 states=%3")
                                   .arg(stateKey)
                                   .arg(sendUp ? 1 : 0)
                                   .arg(m_singlePointTouches.size()));
        if (singlePointDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[single-point] stop-miss stateKey=%1 sendUp=%2 activeStates=%3")
                                     .arg(stateKey)
                                     .arg(sendUp ? 1 : 0)
                                     .arg(m_singlePointTouches.size());
        }
        return;
    }

    const SinglePointTouchState state = it.value();
    const quint64 pointerId = state.touchId >= 0 ? touchPointerIdForSlot(state.touchId) : 0;
    appendSinglePointTrace(QStringLiteral("tap-up stateKey=%1 key=%2 slot=%3 token=%4 sendUp=%5")
                               .arg(stateKey)
                               .arg(state.touchKey)
                               .arg(state.touchId)
                               .arg(QString::number(pointerId))
                               .arg(sendUp ? 1 : 0));
    if (state.touchId >= 0) {
        if (sendUp) {
            const QPointF finalPos = clampUnitPoint(state.anchorPos + state.currentOffset);
            sendTouchEventWithConfig(state.touchId,
                                     finalPos,
                                     AMOTION_EVENT_ACTION_UP,
                                     qBound(0.0f, state.touch.upPressure, 1.0f),
                                     &state.touch.profile,
                                     &state.sampleConfig);
        }
        deferSinglePointSlotDetach(state.touchKey, state.touchId, pointerId);
    }

    m_singlePointTouches.erase(it);
    if (singlePointDebugEnabled()) {
        qInfo().noquote() << QStringLiteral("[single-point] up stateKey=%1 touchKey=%2 slot=%3 pointer=%4 sendUp=%5 remainingStates=%6")
                                 .arg(stateKey)
                                 .arg(state.touchKey)
                                 .arg(state.touchId)
                                 .arg(QString::number(pointerId))
                                 .arg(sendUp ? 1 : 0)
                                 .arg(m_singlePointTouches.size());
    }
    if (m_singlePointTimer) {
        if (m_singlePointTouches.isEmpty() && m_pendingSinglePointSlotDetaches.isEmpty()) {
            m_singlePointTimer->stop();
        } else if (!m_singlePointTimer->isActive()
                   && !m_pendingSinglePointSlotDetaches.isEmpty()) {
            m_singlePointTimer->start();
        }
    }
}

void InputConvertGame::initSinglePointTouchState(SinglePointTouchState &state,
                                                 int touchKey,
                                                 const QPointF &clickPos,
                                                 const KeyMap::DelayClickNode::TouchTapParams &touch,
                                                 quint64 nowUs) const
{
    state = SinglePointTouchState();
    state.touchKey = touchKey;
    state.touch = touch;
    state.sampleConfig = buildSinglePointTapConfig(touch);
    state.style = buildTapStyle(state.sampleConfig, touch);
    state.pressureSeed = TapModel::makePressureSeed(state.style);
    state.offsetSeed = TapModel::makeOffsetSeed(state.style);
    state.anchorPos = sampleSinglePointLandingAnchor(clickPos,
                                                     touch.profile,
                                                     buildTouchNoiseSeed(touchKey, clickPos, nowUs));
    const quint16 sampleHz = state.sampleConfig.sampleHz ? state.sampleConfig.sampleHz : 90;
    state.sampleIntervalUs = 1000000.0 / qMax<quint16>(1, sampleHz);
}

bool InputConvertGame::armSinglePointTouchState(qint64 stateKey, SinglePointTouchState &state, quint64 nowUs)
{
    const int id = attachTouchID(state.touchKey);
    if (id < 0) {
        appendSinglePointTrace(QStringLiteral("tap-down-abort stateKey=%1 key=%2 reason=no-slot")
                                   .arg(stateKey)
                                   .arg(state.touchKey));
        return false;
    }

    state.touchId = id;
    state.phase = SinglePointPhase::Hold;
    state.pressed = true;
    state.pressStartUs = nowUs;
    state.phaseStartUs = nowUs;
    state.scheduledStartUs = 0;
    state.lastEmitUs = nowUs;
    const qreal holdStartMs = singlePointDownDurationMs(state.touch);
    const qreal holdPressure = TapModel::pressureAt(holdStartMs,
                                                    state.pressureSeed,
                                                    state.style,
                                                    state.touch.onsetMs,
                                                    state.touch.riseMs,
                                                    qMax<qreal>(state.touch.holdMs, 18.0),
                                                    qMax<qreal>(state.touch.fallMs, 16.0),
                                                    state.touch.peak,
                                                    state.touch.jitterAmp,
                                                    state.touch.jitterHz);
    state.currentPressure = qBound<qreal>(0.0,
                                          qMax<qreal>(state.touch.downPressure, holdPressure),
                                          1.0);
    state.currentOffset = TapModel::offsetAt(holdStartMs, state.offsetSeed, state.style);
    state.holdBasePressure = state.currentPressure;
    state.holdBaseOffset = state.currentOffset;
    state.releaseStartPressure = state.currentPressure;
    state.releaseStartOffset = state.currentOffset;
    state.holdNoiseSeed = buildTouchNoiseSeed(id, state.anchorPos, nowUs);

    appendSinglePointTrace(QStringLiteral("tap-down stateKey=%1 key=%2 slot=%3 token=%4 states=%5")
                               .arg(stateKey)
                               .arg(state.touchKey)
                               .arg(id)
                               .arg(QString::number(touchPointerIdForSlot(id)))
                               .arg(m_singlePointTouches.size()));
    if (singlePointDebugEnabled()) {
        qInfo().noquote() << QStringLiteral("[single-point] down stateKey=%1 touchKey=%2 slot=%3 pointer=%4 activeStates=%5 pos=(%6,%7)")
                                 .arg(stateKey)
                                 .arg(state.touchKey)
                                 .arg(id)
                                 .arg(QString::number(touchPointerIdForSlot(id)))
                                 .arg(m_singlePointTouches.size())
                                 .arg(state.anchorPos.x(), 0, 'f', 4)
                                 .arg(state.anchorPos.y(), 0, 'f', 4);
    }
    sendTouchEventWithConfig(id,
                             state.anchorPos,
                             AMOTION_EVENT_ACTION_DOWN,
                             state.currentPressure,
                             &state.touch.profile,
                             &state.sampleConfig);
    return true;
}

void InputConvertGame::scheduleAutoTapGesture(qint64 stateKey,
                                              int touchKey,
                                              const QPointF &clickPos,
                                              const KeyMap::DelayClickNode::TouchTapParams &touch,
                                              int delayMs,
                                              bool includeFallPhase)
{
    const int startDelayMs = qMax(0, delayMs);
    const int totalDurationMs = tapDurationMs(touch, includeFallPhase);
    const float downPressure = qBound(0.0f, touch.downPressure, 1.0f);
    const float upPressure = qBound(0.0f, touch.upPressure, 1.0f);

    auto startTap = [this, stateKey, touchKey, clickPos, downPressure, touch, includeFallPhase]() {
        const int id = attachTouchID(touchKey);
        if (id < 0) {
            return;
        }

        const TouchRuntime::SampleConfig touchConfig = buildMultiPointTapConfig(touch);
        const TapModel::TapStyle tapStyle = buildTapStyle(touchConfig, touch);
        const TapModel::OffsetSeed downSeed = TapModel::makeOffsetSeed(tapStyle);
        sendTouchEventWithConfig(id,
                                 clickPos + TapModel::offsetAt(0.0, downSeed, tapStyle),
                                 AMOTION_EVENT_ACTION_DOWN,
                                 downPressure,
                                 &touch.profile,
                                 &touchConfig);
        startKeyClickPressureEnvelope(stateKey, id, clickPos, touch, touchConfig, includeFallPhase);
    };

    if (startDelayMs == 0) {
        startTap();
    } else {
        QTimer::singleShot(startDelayMs, this, startTap);
    }

    QTimer::singleShot(startDelayMs + totalDurationMs, this, [this, stateKey, touchKey, clickPos, upPressure, touch]() {
        int id = -1;
        TouchRuntime::SampleConfig touchConfig = buildMultiPointTapConfig(touch);
        auto it = m_keyClickPressure.find(stateKey);
        if (it != m_keyClickPressure.end()) {
            id = it->touchId;
            touchConfig = it->sampleConfig;
        }

        stopKeyClickPressureEnvelope(stateKey);
        if (id < 0) {
            id = getTouchID(touchKey);
        }
        if (id >= 0) {
            sendTouchEventWithConfig(id,
                                     clickPos,
                                     AMOTION_EVENT_ACTION_UP,
                                     upPressure,
                                     &touch.profile,
                                     &touchConfig);
            detachTouchIDBySlot(id);
        }
    });
}

void InputConvertGame::startKeyClickPressureEnvelope(qint64 sourceKey, int touchId, const QPointF &pos,
                                                     const KeyMap::DelayClickNode::TouchTapParams &touch,
                                                     const TouchRuntime::SampleConfig &sampleConfig,
                                                     bool includeFallPhase)
{
    ClickPressureState state;
    state.touchId = touchId;
    state.pos = pos;
    state.active = true;
    state.sampleConfig = sampleConfig;
    state.style = buildTapStyle(sampleConfig, touch);
    state.pressureSeed = TapModel::makePressureSeed(state.style);
    state.offsetSeed = TapModel::makeOffsetSeed(state.style);
    m_keyClickPressure[sourceKey] = state;

    const QVector<int> sampleTimesMs = TouchRuntime::buildTapSampleTimesMs(
        sampleConfig,
        touch.onsetMs,
        touch.riseMs,
        touch.holdMs,
        includeFallPhase ? touch.fallMs : 0.0);

    for (int tMs : sampleTimesMs) {
        QTimer::singleShot(tMs, this, [this, sourceKey, tMs, touch]() {
            auto it = m_keyClickPressure.find(sourceKey);
            if (it == m_keyClickPressure.end() || !it->active) {
                return;
            }
            const float p = static_cast<float>(TapModel::pressureAt(static_cast<qreal>(tMs),
                                                                     it->pressureSeed,
                                                                     it->style,
                                                                     touch.onsetMs,
                                                                     touch.riseMs,
                                                                     touch.holdMs,
                                                                     touch.fallMs,
                                                                     touch.peak,
                                                                     touch.jitterAmp,
                                                                     touch.jitterHz));
            const QPointF offset = TapModel::offsetAt(static_cast<qreal>(tMs), it->offsetSeed, it->style);
            const QPointF samplePos = it->pos + offset;
            sendTouchMoveEventWithConfig(it->touchId,
                                         samplePos,
                                         p,
                                         &touch.profile,
                                         &it->sampleConfig);
        });
    }
}
void InputConvertGame::stopKeyClickPressureEnvelope(qint64 sourceKey)
{
    auto it = m_keyClickPressure.find(sourceKey);
    if (it != m_keyClickPressure.end()) {
        it->active = false;
        m_keyClickPressure.erase(it);
    }
}

void InputConvertGame::onSinglePointTimer()
{
    const quint64 nowUs = TouchRuntime::nowUs();
    if (m_singlePointTouches.isEmpty() && m_pendingSinglePointSlotDetaches.isEmpty()) {
        if (m_singlePointTimer) {
            m_singlePointTimer->stop();
        }
        return;
    }

    bool needsTimer = !m_pendingSinglePointSlotDetaches.isEmpty();
    for (auto it = m_singlePointTouches.begin(); it != m_singlePointTouches.end();) {
        SinglePointTouchState &state = it.value();
        if (state.phase == SinglePointPhase::PendingStart) {
            if (state.scheduledStartUs > nowUs) {
                needsTimer = true;
                ++it;
                continue;
            }

            if (!armSinglePointTouchState(it.key(), state, nowUs)) {
                state.scheduledStartUs = nowUs + static_cast<quint64>(kSinglePointTimerIntervalMs) * 1000ULL;
                needsTimer = true;
                ++it;
                continue;
            }

            ++it;
            continue;
        }

        if (state.touchId < 0) {
            it = m_singlePointTouches.erase(it);
            continue;
        }

        if (state.phase != SinglePointPhase::Down
            && state.phase != SinglePointPhase::Hold
            && state.phase != SinglePointPhase::Release) {
            ++it;
            continue;
        }

        needsTimer = true;

        const qreal phaseElapsedMs = qMax<qreal>(0.0,
            static_cast<qreal>(nowUs - state.phaseStartUs) / 1000.0);
        const qreal dtSeconds = qBound<qreal>(0.001,
            state.lastEmitUs > 0 && nowUs > state.lastEmitUs
                ? static_cast<qreal>(nowUs - state.lastEmitUs) / 1000000.0
                : state.sampleIntervalUs / 1000000.0,
            0.050);

        switch (state.phase) {
        case SinglePointPhase::PendingStart:
            break;
        case SinglePointPhase::Down: {
            const qreal downDurationMs = singlePointDownDurationMs(state.touch);
            const qreal pressureCurve = TapModel::pressureAt(phaseElapsedMs,
                                                             state.pressureSeed,
                                                             state.style,
                                                             state.touch.onsetMs,
                                                             state.touch.riseMs,
                                                             qMax<qreal>(state.touch.holdMs, 18.0),
                                                             qMax<qreal>(state.touch.fallMs, 16.0),
                                                             state.touch.peak,
                                                             state.touch.jitterAmp,
                                                             state.touch.jitterHz);
            state.currentPressure = qBound<qreal>(0.0,
                                                  qMax<qreal>(state.touch.downPressure, pressureCurve),
                                                  1.0);
            if (phaseElapsedMs >= state.touch.onsetMs) {
                state.currentOffset = TapModel::offsetAt(phaseElapsedMs, state.offsetSeed, state.style);
            } else {
                state.currentOffset = QPointF();
            }
            if (phaseElapsedMs >= downDurationMs) {
                state.phase = SinglePointPhase::Hold;
                state.phaseStartUs = nowUs;
                state.holdBasePressure = state.currentPressure;
                state.holdBaseOffset = state.currentOffset;
                state.holdNoiseIndex = 0;
                state.holdOffsetX = 0.0;
                state.holdOffsetY = 0.0;
                state.holdPressureDelta = 0.0;
            }
            break;
        }
        case SinglePointPhase::Hold: {
            const qreal holdAgeMs = phaseElapsedMs;
            const qreal sag = 1.0 - 0.045 * state.style.holdSagGain
                * TapModel::smoothStep(qMin<qreal>(1.0, holdAgeMs / qMax<qreal>(220.0, state.touch.holdMs * 4.0)));
            const qreal tremorAmp = qMax<qreal>(0.0015, state.touch.jitterAmp * 0.24 * state.style.holdTremorGain);
            const qreal tremorFreq = qMax<qreal>(2.0, state.touch.jitterHz * state.style.holdTremorGain);
            const qreal tSec = holdAgeMs / 1000.0;
            const qreal tremorPressure = tremorAmp
                * (0.68 * qSin(kTau * tremorFreq * tSec + state.offsetSeed.phaseX)
                   + 0.32 * qSin(kTau * tremorFreq * 0.47 * tSec + state.offsetSeed.phaseY));

            state.holdOffsetX = advanceSteerOrnsteinUhlenbeck(state.holdOffsetX,
                                                              dtSeconds,
                                                              0.140,
                                                              0.00065 * qMax<qreal>(0.6, state.style.driftGain),
                                                              state.holdNoiseSeed,
                                                              &state.holdNoiseIndex,
                                                              0x11u);
            state.holdOffsetY = advanceSteerOrnsteinUhlenbeck(state.holdOffsetY,
                                                              dtSeconds,
                                                              0.155,
                                                              0.00058 * qMax<qreal>(0.6, state.style.driftGain),
                                                              state.holdNoiseSeed,
                                                              &state.holdNoiseIndex,
                                                              0x23u);
            state.holdPressureDelta = advanceSteerOrnsteinUhlenbeck(state.holdPressureDelta,
                                                                    dtSeconds,
                                                                    0.165,
                                                                    qMax<qreal>(0.0020, tremorAmp * 0.55),
                                                                    state.holdNoiseSeed,
                                                                    &state.holdNoiseIndex,
                                                                    0x35u);

            const QPointF fineOffset(
                0.00070 * state.style.fineTremorGain * qSin(kTau * 4.2 * tSec + state.offsetSeed.phaseX),
                0.00056 * state.style.fineTremorGain * qSin(kTau * 3.7 * tSec + state.offsetSeed.phaseY));
            state.currentOffset = state.holdBaseOffset
                + QPointF(state.holdOffsetX, state.holdOffsetY)
                + fineOffset;
            state.currentPressure = qBound<qreal>(0.0,
                                                  state.holdBasePressure * sag
                                                      + state.holdPressureDelta
                                                      + tremorPressure,
                                                  1.0);
            state.releaseStartPressure = state.currentPressure;
            state.releaseStartOffset = state.currentOffset;
            break;
        }
        case SinglePointPhase::Release: {
            const qreal releaseDurationMs = singlePointReleaseDurationMs(state.touch);
            const qreal progress = qBound<qreal>(0.0, phaseElapsedMs / releaseDurationMs, 1.0);
            const qreal shoulder = 1.0
                - 0.16 * state.style.releaseSoftness
                    * TapModel::smoothStep(qMin<qreal>(1.0, progress / 0.34));
            const qreal tail = 1.0 - TapModel::smoothStep(progress);
            const qreal releaseMix = qMax<qreal>(0.0, shoulder * tail);
            const QPointF recoil(-state.offsetSeed.biasX * state.offsetSeed.recoilScale * 0.0012 * progress,
                                 -state.offsetSeed.biasY * state.offsetSeed.recoilScale * 0.0010 * progress);
            state.currentOffset = state.releaseStartOffset * (1.0 - 0.28 * progress) + recoil;
            state.currentPressure = qBound<qreal>(0.0,
                                                  state.touch.upPressure
                                                      + (state.releaseStartPressure - state.touch.upPressure) * releaseMix,
                                                  1.0);

            if (progress >= 1.0) {
                const QPointF finalPos = clampUnitPoint(state.anchorPos + state.currentOffset);
                sendTouchEventWithConfig(state.touchId,
                                         finalPos,
                                         AMOTION_EVENT_ACTION_UP,
                                         qBound(0.0f, state.touch.upPressure, 1.0f),
                                         &state.touch.profile,
                                         &state.sampleConfig);
                detachTouchIDBySlot(state.touchId);
                if (singlePointDebugEnabled()) {
                    qInfo().noquote() << QStringLiteral("[single-point] timer-up stateKey=%1 touchKey=%2 slot=%3")
                                             .arg(it.key())
                                             .arg(state.touchKey)
                                             .arg(state.touchId);
                }
                it = m_singlePointTouches.erase(it);
                continue;
            }
            break;
        }
        }

        const QPointF emitPos = clampUnitPoint(state.anchorPos + state.currentOffset);
        sendTouchMoveEventWithConfig(state.touchId,
                                     emitPos,
                                     static_cast<float>(state.currentPressure),
                                     &state.touch.profile,
                                     &state.sampleConfig);
        state.lastEmitUs = nowUs;
        ++it;
    }

    flushExpiredSinglePointSlotDetaches(nowUs);

    if (!needsTimer && m_singlePointTimer) {
        m_singlePointTimer->stop();
    }
}

void InputConvertGame::flushExpiredSinglePointSlotDetaches(quint64 nowUs)
{
    const QList<int> pendingSlots = m_pendingSinglePointSlotDetaches.keys();
    for (int slot : pendingSlots) {
        const PendingSinglePointDetach pending = m_pendingSinglePointSlotDetaches.value(slot);
        if (pending.touchId != slot) {
            m_pendingSinglePointSlotDetaches.remove(slot);
            continue;
        }

        if (nowUs < pending.deadlineUs) {
            continue;
        }

        if (slot < 0 || slot >= MULTI_TOUCH_MAX_NUM) {
            m_pendingSinglePointSlotDetaches.remove(slot);
            continue;
        }

        if (m_multiTouchID[slot] != pending.touchKey || touchPointerIdForSlot(slot) != pending.pointerId) {
            appendSinglePointTrace(QStringLiteral("defer-detach stale slot=%1 key=%2 token=%3 currentKey=%4 currentToken=%5")
                                       .arg(slot)
                                       .arg(pending.touchKey)
                                       .arg(QString::number(pending.pointerId))
                                       .arg(slot >= 0 && slot < MULTI_TOUCH_MAX_NUM ? m_multiTouchID[slot] : -1)
                                       .arg(QString::number(slot >= 0 && slot < MULTI_TOUCH_MAX_NUM ? touchPointerIdForSlot(slot) : 0)));
            m_pendingSinglePointSlotDetaches.remove(slot);
            continue;
        }

        if (hasSinglePointStateOnSlot(slot)) {
            m_pendingSinglePointSlotDetaches.remove(slot);
            continue;
        }

        appendSinglePointTrace(QStringLiteral("defer-detach expire slot=%1 key=%2 token=%3")
                                   .arg(slot)
                                   .arg(pending.touchKey)
                                   .arg(QString::number(pending.pointerId)));
        detachTouchIDBySlot(slot);
    }
}

bool InputConvertGame::findPendingSinglePointDetachForKey(int touchKey, PendingSinglePointDetach *pending) const
{
    bool found = false;
    PendingSinglePointDetach latest;
    for (auto it = m_pendingSinglePointSlotDetaches.constBegin(); it != m_pendingSinglePointSlotDetaches.constEnd(); ++it) {
        const PendingSinglePointDetach candidate = it.value();
        if (candidate.touchKey != touchKey) {
            continue;
        }

        if (!found || candidate.releasedUs > latest.releasedUs) {
            latest = candidate;
            found = true;
        }
    }

    if (found && pending) {
        *pending = latest;
    }
    return found;
}

bool InputConvertGame::hasSinglePointStateOnSlot(int slot) const
{
    for (auto it = m_singlePointTouches.constBegin(); it != m_singlePointTouches.constEnd(); ++it) {
        if (it.value().touchId == slot) {
            return true;
        }
    }
    return false;
}


void InputConvertGame::processKeyClick(const QPointF &clickPos, bool clickTwice, bool switchMap, const qsc::KeyInputSnapshot *from,
                                       const KeyMap::DelayClickNode::TouchTapParams &touch)
{
    const bool usePressureEnvelope = !clickTwice;

    if (QEvent::KeyPress == from->type()) {

        if (usePressureEnvelope) {
            // 第一帧不要直接打满，先给一个较小接触压力
            startPressuredTapGesture(from->key(), from->key(), clickPos, touch);
        } else {
            // 双击先保持原逻辑
            processClickTwiceCompat(clickPos, touch, from->type(), from->key());
        }

        if (clickTwice) {
            return;
        }
    } else if (QEvent::KeyRelease == from->type()) {
        if (clickTwice) {
            return;
        }

        if (usePressureEnvelope) {
            stopPressuredTapGesture(from->key(), from->key(), clickPos, touch);
        }

        if (switchMap) {
            if (m_needBackMouseMove) {
                restoreManualMouseCapture("switch-map-restore");
            } else {
                releaseManualMouseCapture(true, "switch-map-release");
            }
        }
    }
}


void InputConvertGame::processKeyClickMulti(const KeyMap::DelayClickNode *nodes, const int count,
                                            const KeyMap::DelayClickNode::TouchTapParams &sharedTouch, const qsc::KeyInputSnapshot *from)
{
    processClickMultiNodes(nodes, count, sharedTouch, from->type(), from->key(), false);
}

void InputConvertGame::processClickMultiNodes(const KeyMap::DelayClickNode *nodes, int count,
                                              const KeyMap::DelayClickNode::TouchTapParams &sharedTouch,
                                              QEvent::Type triggerType, int sourceKey,
                                              bool applyOrdinalDecay)
{
    Q_UNUSED(sourceKey)
    if (QEvent::KeyPress != triggerType && QEvent::MouseButtonPress != triggerType
        && QEvent::MouseButtonDblClick != triggerType) {
        return;
    }

    for (int i = 0; i < count; i++) {
        const QPointF clickPos = nodes[i].pos;
        const KeyMap::DelayClickNode::TouchTapParams &baseTouch = nodes[i].touch.profile.sampleHz > 0.0
            ? nodes[i].touch
            : sharedTouch;
        const KeyMap::DelayClickNode::TouchTapParams touch = buildTransientMultiTapTouch(applyOrdinalDecay
            ? deriveMultiTapTouch(baseTouch, sharedTouch, i, count)
            : baseTouch);
        scheduleAutoTapGesture(nextSyntheticTapStateId(),
                               nextSyntheticTapTouchKey(),
                               clickPos,
                               touch,
                               qMax(0, nodes[i].delay),
                               true);
    }
}

bool InputConvertGame::processWheelClickSequence(const qsc::WheelInputSnapshot *from)
{
    if (!from || !m_keyMap.isValidWheelClickSequenceMap()) {
        return false;
    }

    const int delta = from->angleDelta().y();
    if (delta == 0) {
        return false;
    }

    m_wheelClickSequence.accumulatedDelta += delta;
    while (m_wheelClickSequence.accumulatedDelta >= kWheelClickSequenceStepDelta) {
        triggerWheelClickSequenceAction(1);
        m_wheelClickSequence.accumulatedDelta -= kWheelClickSequenceStepDelta;
    }
    while (m_wheelClickSequence.accumulatedDelta <= -kWheelClickSequenceStepDelta) {
        triggerWheelClickSequenceAction(-1);
        m_wheelClickSequence.accumulatedDelta += kWheelClickSequenceStepDelta;
    }

    return true;
}

bool InputConvertGame::triggerWheelClickSequenceAction(int action)
{
    if (!m_keyMap.isValidWheelClickSequenceMap()) {
        return false;
    }

    const KeyMap::KeyMapNode &node = m_keyMap.getWheelClickSequenceMap();
    const int count = node.data.wheelClickSequence.sequenceNodesCount;
    if (count <= 0) {
        return false;
    }

    const int wheelAction = action > 0
        ? node.data.wheelClickSequence.wheelUpAction
        : node.data.wheelClickSequence.wheelDownAction;
    if (wheelAction == 0) {
        return false;
    }

    if (!m_wheelClickSequence.initialized) {
        m_wheelClickSequence.currentIndex = wrapSequenceIndex(node.data.wheelClickSequence.startIndex, count);
        m_wheelClickSequence.initialized = true;
    }

    int nextIndex = m_wheelClickSequence.currentIndex;
    if (count > 1) {
        nextIndex += wheelAction;
        if (node.data.wheelClickSequence.wrap) {
            nextIndex = wrapSequenceIndex(nextIndex, count);
        } else if (nextIndex < 0 || nextIndex >= count) {
            return false;
        }
    } else {
        nextIndex = 0;
    }

    m_wheelClickSequence.currentIndex = nextIndex;
    const KeyMap::DelayClickNode &targetNode = node.data.wheelClickSequence.sequenceNodes[nextIndex];
    scheduleAutoTapGesture(nextSyntheticTapStateId(),
                           nextSyntheticTapTouchKey(),
                           targetNode.pos,
                           buildTransientMultiTapTouch(targetNode.touch),
                           0,
                           true);
    return true;
}

void InputConvertGame::resetWheelClickSequenceState()
{
    m_wheelClickSequence.currentIndex = 0;
    m_wheelClickSequence.accumulatedDelta = 0;
    m_wheelClickSequence.initialized = false;
}

void InputConvertGame::onDragTimer() {
    if(m_dragDelayData.queuePos.empty()) {
        return;
    }
    int id = getTouchID(m_dragDelayData.pressKey);
    m_dragDelayData.currentPos = m_dragDelayData.queuePos.dequeue();
    const float pressure = m_dragDelayData.queuePressure.empty()
        ? qBound(0.0f, m_dragDelayData.movePressure, 1.0f)
        : qBound(0.0f, m_dragDelayData.queuePressure.dequeue(), 1.0f);
    sendTouchMoveEvent(id, m_dragDelayData.currentPos, pressure,
                       &m_dragDelayData.profile);

    if(m_dragDelayData.queuePos.empty()) {
        m_dragDelayData.timer->stop();

        sendTouchUpEvent(id, m_dragDelayData.currentPos, qBound(0.0f, m_dragDelayData.upPressure, 1.0f),
                         &m_dragDelayData.profile);
        detachTouchID(m_dragDelayData.pressKey);

        m_dragDelayData.currentPos = QPointF();
        m_dragDelayData.pressKey = 0;
        m_dragDelayData.movePressure = 0.0f;
        m_dragDelayData.upPressure = 0.0f;
        m_dragDelayData.profile = KeyMap::TouchProfile();
        m_dragDelayData.queuePressure.clear();
        return;
    }

    if(!m_dragDelayData.queuePos.empty()) {
        m_dragDelayData.timer->start(m_dragDelayData.queueTimer.dequeue());
    }
}

void InputConvertGame::processKeyDrag(const QPointF &startPos, QPointF endPos, quint32 startDelay, float dragSpeed,
                                      const KeyMap::TouchDragParams &touch, const qsc::KeyInputSnapshot *from)
{
    if (QEvent::KeyPress == from->type()) {
        // stop last
        if (m_dragDelayData.timer && m_dragDelayData.timer->isActive()) {
            m_dragDelayData.timer->stop();
            m_dragDelayData.queuePos.clear();
            m_dragDelayData.queueTimer.clear();
            m_dragDelayData.queuePressure.clear();

            sendTouchUpEvent(getTouchID(m_dragDelayData.pressKey), m_dragDelayData.currentPos,
                             qBound(0.0f, m_dragDelayData.upPressure, 1.0f),
                             &m_dragDelayData.profile);
            detachTouchID(m_dragDelayData.pressKey);

            m_dragDelayData.currentPos = QPointF();
            m_dragDelayData.pressKey = 0;
            m_dragDelayData.movePressure = 0.0f;
            m_dragDelayData.upPressure = 0.0f;
            m_dragDelayData.profile = KeyMap::TouchProfile();
        }

        // start this
        int id = attachTouchID(from->key());
        const TouchRuntime::SampleConfig touchConfig = buildTouchConfig(&touch.profile);
        sendTouchDownEvent(id, startPos, buildStrokeStartPressure(m_showSize, touch, touchConfig), &touch.profile);

        m_dragDelayData.pressKey = from->key();
        m_dragDelayData.currentPos = startPos;
        m_dragDelayData.movePressure = touch.movePressure;
        m_dragDelayData.upPressure = touch.upPressure;
        m_dragDelayData.profile = touch.profile;
        m_dragDelayData.queuePos.clear();
        m_dragDelayData.queueTimer.clear();
        m_dragDelayData.queuePressure.clear();

        // Clamp dragSpeed to 0-1 range
        const float speed = qBound(0.0f, static_cast<float>(dragSpeed), 1.0f);
        
        // Calculate delays based on dragSpeed
        // dragSpeed = 1 -> minDelay = 1, maxDelay = 2 (fastest)
        // dragSpeed = 0 -> minDelay = 30, maxDelay = 40 (slowest)
        const quint32 minDelay = static_cast<quint32>(1 + (1.0f - speed) * 29);  // 1 to 30
        const quint32 maxDelay = minDelay + static_cast<quint32>((1.0f - speed) * 9) + 1;  // // min + (0 to 9) + 1

        buildStrokeQueue(startPos, endPos,
                         0.0085f, 0.00065f,
                         minDelay,
                         maxDelay,
                         touch,
                         touchConfig,
                         m_dragDelayData.queuePos,
                         m_dragDelayData.queueTimer,
                         m_dragDelayData.queuePressure);

        if (m_dragDelayData.queuePos.empty()) {
            sendTouchUpEvent(id, startPos, qBound(0.0f, m_dragDelayData.upPressure, 1.0f),
                             &m_dragDelayData.profile);
            detachTouchID(m_dragDelayData.pressKey);
            m_dragDelayData.currentPos = QPointF();
            m_dragDelayData.pressKey = 0;
            m_dragDelayData.movePressure = 0.0f;
            m_dragDelayData.upPressure = 0.0f;
            m_dragDelayData.profile = KeyMap::TouchProfile();
            m_dragDelayData.queuePressure.clear();
            return;
        }

        if (startDelay == 0) {
            onDragTimer();
        } else {
            m_dragDelayData.timer->start(startDelay);
        }
    }
}

void InputConvertGame::processAndroidKey(AndroidKeycode androidKey, const qsc::KeyInputSnapshot *from)
{
    if (AKEYCODE_UNKNOWN == androidKey) {
        return;
    }

    AndroidKeyeventAction action;
    switch (from->type()) {
    case QEvent::KeyPress:
        action = AKEY_EVENT_ACTION_DOWN;
        break;
    case QEvent::KeyRelease:
        action = AKEY_EVENT_ACTION_UP;
        break;
    default:
        return;
    }

    sendKeyEvent(action, androidKey);
}

// -------- mouse event --------

bool InputConvertGame::processMouseClick(const qsc::MouseInputSnapshot *from)
{
    const KeyMap::KeyMapNode &node = m_keyMap.getKeyMapNodeMouse(from->button());
    if (KeyMap::KMT_INVALID == node.type) {
        return false;
    }

    const qint64 stateKey = mouseButtonTapStateKey(from->button());
    const int sourceKey = static_cast<int>(from->button());
    switch (node.type) {
    case KeyMap::KMT_CLICK:
        if (QEvent::MouseButtonPress == from->type() || QEvent::MouseButtonDblClick == from->type()) {
            startPressuredTapGesture(stateKey, sourceKey, node.data.click.keyNode.pos,
                                     node.data.click.keyNode.touch);
            return true;
        }
        if (QEvent::MouseButtonRelease == from->type()) {
            stopPressuredTapGesture(stateKey, sourceKey, node.data.click.keyNode.pos,
                                    node.data.click.keyNode.touch);
            return true;
        }
        return false;
    case KeyMap::KMT_CLICK_TWICE:
        if (QEvent::MouseButtonPress == from->type() || QEvent::MouseButtonDblClick == from->type()) {
            processClickTwiceCompat(node.data.clickTwice.keyNode.pos,
                                    node.data.clickTwice.keyNode.touch,
                                    from->type(),
                                    sourceKey);
            return true;
        }
        if (QEvent::MouseButtonRelease == from->type()) {
            return true;
        }
        return false;
    case KeyMap::KMT_CLICK_MULTI:
        processClickMultiNodes(node.data.clickMulti.keyNode.delayClickNodes,
                               node.data.clickMulti.keyNode.delayClickNodesCount,
                               node.data.clickMulti.keyNode.touch,
                               from->type(),
                               sourceKey);
        return true;
    default:
        return false;
    }
}

bool InputConvertGame::processMouseMove(const qsc::MouseInputSnapshot *from)
{
    if (QEvent::MouseMove != from->type()) {
        return false;
    }

    const quint64 currentUs = TouchRuntime::nowUs();
    if (m_aiAimSuppressMouseMove && !m_aiAimCoexistWithManualView) {
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
        m_ctrlMouseMove.lastPos = from->localPos();
#else
        m_ctrlMouseMove.lastPos = from->position();
#endif
        return true;
    }
    if (isMouseMoveInputQuarantined(currentUs)) {
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
        m_ctrlMouseMove.lastPos = from->localPos();
#else
        m_ctrlMouseMove.lastPos = from->position();
#endif
        return true;
    }

    if (checkCursorPos(from)) {
        m_ctrlMouseMove.lastPos = QPointF(0.0, 0.0);
        return true;
    }

    auto lastPos = m_ctrlMouseMove.lastPos;
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
    m_ctrlMouseMove.lastPos = from->localPos();
#else
    m_ctrlMouseMove.lastPos = from->position();
#endif

    if (!lastPos.isNull() && m_processMouseMove) {
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
        QPointF distance_raw{from->localPos() - lastPos};
#else
        QPointF distance_raw{from->position() - lastPos};
#endif
        processMouseMoveDelta(distance_raw);
    }

    return true;
}

bool InputConvertGame::processMouseMoveDelta(const QPointF &distanceRaw, quint64 currentUs)
{
    if (!currentUs) {
        currentUs = TouchRuntime::nowUs();
    }
    if (m_aiAimSuppressMouseMove && !m_aiAimCoexistWithManualView) {
        return true;
    }
    if (isMouseMoveInputQuarantined(currentUs)) {
        return true;
    }
    if (m_aiAimSuppressMouseMove) {
        m_aiAimManualInputWhileActive = true;
    }
    const MouseMoveOwnerKind ownerKind = activeMouseMoveOwnerKind();
    const KeyMap::TouchDragParams *touch = activeMouseMoveTouch();
    if (ownerKind == MouseMoveOwnerKind::None || !touch) {
        return true;
    }

    const auto &mouseMove = m_keyMap.getMouseMoveMap().data.mouseMove;
    const MouseMoveOwnerKind sensitivityOwner = ownerKind == MouseMoveOwnerKind::AiAim
        ? manualMouseMoveOwnerKind()
        : ownerKind;
    const QPointF sensitivity = sensitivityOwner == MouseMoveOwnerKind::AiAim
        ? aiAimEnvelopeSensitivity(m_showSize)
        : effectiveMouseMoveSensitivity(mouseMove.sensitivity,
                                        m_sensitivityBasisSize,
                                        m_frameSize,
                                        m_showSize,
                                        mouseMove.autoSensitivity.enabled,
                                        mouseMove.autoSensitivity.mouseDpi,
                                        mouseMove.autoSensitivity.desktopDpiX,
                                        mouseMove.autoSensitivity.desktopDpiY);
    const QPointF delta(distanceRaw.x() * qMax<qreal>(0.0, sensitivity.x()),
                        distanceRaw.y() * qMax<qreal>(0.0, sensitivity.y()));

    if (qAbs(delta.x()) < 1e-9 && qAbs(delta.y()) < 1e-9) {
        return true;
    }

    return enqueueMouseMoveDeltaNorm(delta, currentUs);
}

bool InputConvertGame::enqueueMouseMoveDeltaNorm(const QPointF &delta, quint64 currentUs)
{
    QElapsedTimer probeTimer;
    if (transportProbeEnabled()) {
        probeTimer.start();
    }
    if (!currentUs) {
        currentUs = TouchRuntime::nowUs();
    }
    if (qAbs(delta.x()) < 1e-9 && qAbs(delta.y()) < 1e-9) {
        return true;
    }

    const MouseMoveOwnerKind ownerKind = activeMouseMoveOwnerKind();
    const KeyMap::TouchDragParams *touch = activeMouseMoveTouch();
    if (ownerKind == MouseMoveOwnerKind::None || !touch) {
        return true;
    }

    bool startedNewTouch = false;
    if (!m_ctrlMouseMove.touching || m_ctrlMouseMove.ownerKind != ownerKind) {
        const bool preserveLatents = takeFreeLookLatentHandoff(ownerKind, currentUs);
        mouseMoveStartTouchAt(activeMouseMoveOrigin(), preserveLatents);
        startedNewTouch = true;
    }

    const TouchRuntime::SampleConfig touchConfig =
        buildMouseMoveDirectConfig(*touch, activeMouseMoveGestureKind());

    stopMouseMoveTimer();
    if (!m_ctrlMouseMove.touching || m_ctrlMouseMove.ownerKind != ownerKind) {
        const bool preserveLatents = takeFreeLookLatentHandoff(ownerKind, currentUs);
        mouseMoveStartTouchAt(activeMouseMoveOrigin(), preserveLatents);
        startedNewTouch = true;
    }

    if (!m_ctrlMouseMove.freeLookContinuousReady) {
        m_ctrlMouseMove.freeLookParams = buildFreeLookContinuousParams(*touch, touchConfig, m_showSize);
        m_ctrlMouseMove.freeLookState = buildInitialFreeLookContinuousState(m_ctrlMouseMove.freeLookInputPos,
                                                                            m_ctrlMouseMove.freeLookParams);
        m_ctrlMouseMove.freeLookContinuousReady = true;
    }

    const qreal restartGapUs = qMax<qreal>(1000.0,
        m_ctrlMouseMove.freeLookParams.restart_center_gap_s * 1000000.0);
    const qreal maxTouchLifeUs = qMax<qreal>(restartGapUs,
        m_ctrlMouseMove.freeLookParams.max_touch_life_s * 1000000.0);
    const bool periodicRegrab = m_ctrlMouseMove.touching
        && m_ctrlMouseMove.touchStartUs > 0
        && currentUs > m_ctrlMouseMove.touchStartUs
        && static_cast<qreal>(currentUs - m_ctrlMouseMove.touchStartUs) >= maxTouchLifeUs;
    if (periodicRegrab) {
        mouseMoveRestartFreshSessionAt(activeMouseMoveOrigin(), currentUs, false);
    }
    const bool restartFromCenter = m_ctrlMouseMove.touching
        && m_ctrlMouseMove.lastInputUs > 0
        && currentUs > m_ctrlMouseMove.lastInputUs
        && static_cast<qreal>(currentUs - m_ctrlMouseMove.lastInputUs) >= restartGapUs;
    if (restartFromCenter) {
        mouseMoveStopTouch();
        resetFreeLookContinuousState();
        mouseMoveStartTouchAt(activeMouseMoveOrigin());
    }

    m_ctrlMouseMove.freeLookPendingDelta += delta;
    m_ctrlMouseMove.lastInputUs = currentUs;
    if (!m_ctrlMouseMove.lastModelUs || startedNewTouch) {
        m_ctrlMouseMove.lastModelUs = currentUs;
    }
    const bool timerActive = m_ctrlMouseMove.continuousTimer && m_ctrlMouseMove.continuousTimer->isActive();
    bool startedTimer = false;
    if (!timerActive) {
        startFreeLookContinuousTimer();
        startedTimer = true;
    }

    if (probeTimer.isValid()) {
        recordFreeLookEnqueueProbe(static_cast<int>(ownerKind),
                                   delta,
                                   m_ctrlMouseMove.freeLookPendingDelta,
                                   timerActive,
                                   startedTimer,
                                   probeTimer.nsecsElapsed() / 1000);
    }

    return true;
}

bool InputConvertGame::checkCursorPos(const qsc::MouseInputSnapshot *from)
{
    bool moveCursor = false;
    QPoint pos = from->pos();
    if (pos.x() < CURSOR_POS_CHECK) {
        pos.setX(m_showSize.width() - CURSOR_POS_CHECK);
        moveCursor = true;
    } else if (pos.x() > m_showSize.width() - CURSOR_POS_CHECK) {
        pos.setX(CURSOR_POS_CHECK);
        moveCursor = true;
    } else if (pos.y() < CURSOR_POS_CHECK) {
        pos.setY(m_showSize.height() - CURSOR_POS_CHECK);
        moveCursor = true;
    } else if (pos.y() > m_showSize.height() - CURSOR_POS_CHECK) {
        pos.setY(CURSOR_POS_CHECK);
        moveCursor = true;
    }

    if (moveCursor) {
        moveCursorTo(from, pos);
    }

    return moveCursor;
}

void InputConvertGame::resetMouseMoveInputBoundary(quint64 currentUs,
                                                   bool clearPendingDelta,
                                                   int rawPacketDropCount)
{
    if (!currentUs) {
        currentUs = TouchRuntime::nowUs();
    }

    m_ctrlMouseMove.lastPos = QPointF();
    m_ctrlMouseMove.lastRawMoveUs = 0;
    m_ctrlMouseMove.lastInputUs = 0;
    m_ctrlMouseMove.lastModelUs = 0;
    m_ctrlMouseMove.freeLookProbeLastTimerUs = 0;
    if (clearPendingDelta) {
        m_ctrlMouseMove.freeLookPendingDelta = QPointF();
    }
    m_ctrlMouseMove.rawPacketsToDrop = qMax(0, rawPacketDropCount);
    m_ctrlMouseMove.inputQuarantineUntilUs = currentUs + kMouseMoveHandoffQuarantineUs;
}

bool InputConvertGame::isMouseMoveInputQuarantined(quint64 currentUs) const
{
    return m_ctrlMouseMove.inputQuarantineUntilUs > 0
        && currentUs > 0
        && currentUs < m_ctrlMouseMove.inputQuarantineUntilUs;
}

bool InputConvertGame::hasRecentRawMouseMoveInput(quint64 currentUs) const
{
    if (!m_ctrlMouseMove.lastRawMoveUs || currentUs < m_ctrlMouseMove.lastRawMoveUs) {
        return false;
    }

    static constexpr quint64 kRawMouseMoveFallbackUs = 200000;
    return currentUs - m_ctrlMouseMove.lastRawMoveUs <= kRawMouseMoveFallbackUs;
}

void InputConvertGame::moveCursorTo(const qsc::MouseInputSnapshot *from, const QPoint &localPosPixel)
{
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
    QPoint posOffset = from->pos() - localPosPixel;
    QPoint globalPos = from->globalPos();
#else
    QPoint posOffset = from->position().toPoint() - localPosPixel;
    QPoint globalPos = from->globalPosition().toPoint();
#endif
    globalPos -= posOffset;
    //qDebug()<<"move cursor to "<<globalPos<<" offset "<<posOffset;
    setCursorPosOnGuiThread(globalPos);
}

void InputConvertGame::mouseMoveStartTouchAt(const QPointF &startPos, bool preserveFreeLookLatents)
{
    const KeyMap::TouchDragParams *touch = activeMouseMoveTouch();
    const MouseMoveOwnerKind ownerKind = activeMouseMoveOwnerKind();
    if (!touch || ownerKind == MouseMoveOwnerKind::None) {
        return;
    }

    const quint64 currentUs = TouchRuntime::nowUs();
    const QPointF clampedStartPos = clampUnitPoint(startPos);
    const TouchRuntime::SampleConfig touchConfig =
        buildMouseMoveDirectConfig(*touch, activeMouseMoveGestureKind());
    m_ctrlMouseMove.ownerKind = ownerKind;
    m_ctrlMouseMove.currentPos = clampedStartPos;
    if ((ownerKind == MouseMoveOwnerKind::FreeLook
            || ownerKind == MouseMoveOwnerKind::AnchoredLook
            || ownerKind == MouseMoveOwnerKind::AiAim)
        && m_keyMap.isValidMouseMoveMap()) {
        const auto &freeLook = m_keyMap.getMouseMoveMap().data.mouseMove.freeLook;
        const QPointF originPos = activeMouseMoveOrigin();
        const qreal width = qBound<qreal>(0.01, freeLook.width, 1.0);
        const qreal height = qBound<qreal>(0.01, freeLook.height, 1.0);
        const QPointF topLeft = originPos - QPointF(width * 0.5, height * 0.5);
        const QPointF localPos(clampedStartPos.x() - topLeft.x(),
                               clampedStartPos.y() - topLeft.y());
        const QPointF centerLocal(width * 0.5, height * 0.5);
        const QPointF offsetPos = localPos - centerLocal;
        m_ctrlMouseMove.freeLookLocalPos = localPos;
        m_ctrlMouseMove.freeLookInputPos = offsetPos;
        m_ctrlMouseMove.freeLookStepInputPos = offsetPos;
        if (!preserveFreeLookLatents) {
            m_ctrlMouseMove.freeLookPendingDelta = QPointF();
        }
        m_ctrlMouseMove.freeLookParams = buildFreeLookContinuousParams(*touch, touchConfig, m_showSize);
        m_ctrlMouseMove.freeLookState = preserveFreeLookLatents && m_ctrlMouseMove.freeLookContinuousReady
            ? preserveFreeLookContinuousState(m_ctrlMouseMove.freeLookState, m_ctrlMouseMove.freeLookParams)
            : buildInitialFreeLookContinuousState(offsetPos, m_ctrlMouseMove.freeLookParams);
        m_ctrlMouseMove.freeLookContinuousReady = true;
        m_ctrlMouseMove.lastModelUs = currentUs;
    } else {
        stopFreeLookContinuousTimer();
        if (!preserveFreeLookLatents) {
            resetFreeLookContinuousState();
        }
        m_ctrlMouseMove.freeLookLocalPos = QPointF();
    }

    if (!m_ctrlMouseMove.touching) {
        const int id = attachTouchID(Qt::ExtraButton24);
        sendTouchEventWithConfig(id, clampedStartPos, AMOTION_EVENT_ACTION_DOWN,
                                 buildStrokeStartPressure(m_showSize, *touch, touchConfig),
                                 &touch->profile,
                                 &touchConfig);
        m_ctrlMouseMove.touching = true;
        m_ctrlMouseMove.touchStartUs = currentUs;
    }

    if (ownerKind == MouseMoveOwnerKind::FreeLook
        || ownerKind == MouseMoveOwnerKind::AnchoredLook
        || ownerKind == MouseMoveOwnerKind::AiAim) {
        startFreeLookContinuousTimer();
    }
}

void InputConvertGame::mouseMoveStopTouch(bool preserveFreeLookState, bool detachSlot)
{
    if (!m_ctrlMouseMove.touching) {
        stopFreeLookContinuousTimer();
        m_ctrlMouseMove.ownerKind = MouseMoveOwnerKind::None;
        m_ctrlMouseMove.touchStartUs = 0;
        m_ctrlMouseMove.lastInputUs = 0;
        m_ctrlMouseMove.freeLookPendingDelta = QPointF();
        if (!preserveFreeLookState) {
            resetFreeLookContinuousState();
        }
        return;
    }

    const MouseMoveOwnerKind previousOwner = m_ctrlMouseMove.ownerKind;
    const KeyMap::TouchDragParams *touch = activeMouseMoveTouch();
    if (touch) {
        const TouchRuntime::SampleConfig touchConfig =
            buildMouseMoveDirectConfig(*touch, activeMouseMoveGestureKind());
        sendTouchEventWithConfig(getTouchID(Qt::ExtraButton24), m_ctrlMouseMove.currentPos,
                                 AMOTION_EVENT_ACTION_UP,
                                 qBound(0.0f, touch->upPressure, 1.0f),
                                 &touch->profile,
                                 &touchConfig);
    }
    if (detachSlot) {
        detachTouchID(Qt::ExtraButton24);
    }
    m_ctrlMouseMove.touching = false;
    m_ctrlMouseMove.touchStartUs = 0;
    m_ctrlMouseMove.lastInputUs = 0;
    m_ctrlMouseMove.freeLookPendingDelta = QPointF();
    m_ctrlMouseMove.ownerKind = MouseMoveOwnerKind::None;
    const bool wasViewOwner = previousOwner == MouseMoveOwnerKind::FreeLook
        || previousOwner == MouseMoveOwnerKind::AnchoredLook
        || previousOwner == MouseMoveOwnerKind::AiAim;
    if (wasViewOwner) {
        stopFreeLookContinuousTimer();
        if (!preserveFreeLookState) {
            resetFreeLookContinuousState();
        }
    } else if (!preserveFreeLookState) {
        stopFreeLookContinuousTimer();
        resetFreeLookContinuousState();
    }
}

void InputConvertGame::mouseMoveHandoffTouch(const QPointF &releasePos, const QPointF &nextPos)
{
    if (m_ctrlMouseMove.touching) {
        m_ctrlMouseMove.currentPos = clampUnitPoint(releasePos);
        mouseMoveStopTouch(true, false);
    }
    mouseMoveStartTouchAt(nextPos);
}

void InputConvertGame::mouseMoveRestartFreshSessionAt(const QPointF &startPos,
                                                      quint64 currentUs,
                                                      bool preserveFreeLookLatents)
{
    if (!currentUs) {
        currentUs = TouchRuntime::nowUs();
    }

    stopMouseMoveTimer();
    stopFreeLookContinuousTimer();
    mouseMoveStopTouch(preserveFreeLookLatents, true);
    resetMouseMoveInputBoundary(currentUs, true);
    mouseMoveStartTouchAt(startPos, preserveFreeLookLatents);
}

void InputConvertGame::releaseManualMouseCapture(bool temporaryRelease, const char *reason)
{
    const quint64 currentUs = TouchRuntime::nowUs();
    m_needBackMouseMove = temporaryRelease && m_gameMap;
    stopMouseMoveTimer();
    stopFreeLookContinuousTimer();
    mouseMoveStopTouch(false, true);
    stopIndependentAiAimTouch(true);
    resetMouseMoveInputBoundary(currentUs, true, kMouseMoveOwnerSwitchRawDropCount);
    m_ctrlMouseMove.anchoredPressed = false;
    m_ctrlMouseMove.ownerKind = MouseMoveOwnerKind::None;
    hideMouseCursor(false);
#ifdef QT_NO_DEBUG
    emit grabCursor(false);
#endif
    appendTransportProbeLog(QStringLiteral("MANUAL_CAPTURE_PROBE state=released temp=%1 gameMap=%2 needBack=%3 reason=%4")
                                .arg(temporaryRelease ? 1 : 0)
                                .arg(m_gameMap ? 1 : 0)
                                .arg(m_needBackMouseMove ? 1 : 0)
                                .arg(QString::fromLatin1(reason ? reason : "")));
}

void InputConvertGame::restoreManualMouseCapture(const char *reason)
{
    const quint64 currentUs = TouchRuntime::nowUs();
    m_needBackMouseMove = false;
    if (!m_gameMap || !m_keyMap.isValidMouseMoveMap()) {
        hideMouseCursor(false);
#ifdef QT_NO_DEBUG
        emit grabCursor(false);
#endif
        appendTransportProbeLog(QStringLiteral("MANUAL_CAPTURE_PROBE state=restore-skipped gameMap=%1 validMouseMap=%2 reason=%3")
                                    .arg(m_gameMap ? 1 : 0)
                                    .arg(m_keyMap.isValidMouseMoveMap() ? 1 : 0)
                                    .arg(QString::fromLatin1(reason ? reason : "")));
        return;
    }

    stopMouseMoveTimer();
    stopFreeLookContinuousTimer();
    mouseMoveStopTouch(false, true);
    resetMouseMoveInputBoundary(currentUs, true, kMouseMoveOwnerSwitchRawDropCount);
    m_ctrlMouseMove.anchoredPressed = false;
    m_ctrlMouseMove.ownerKind = MouseMoveOwnerKind::None;
#ifdef QT_NO_DEBUG
    emit grabCursor(true);
#endif
    hideMouseCursor(true);
    if (!m_aiAimSuppressMouseMove || m_aiAimCoexistWithManualView) {
        mouseMoveStartTouchAt(m_keyMap.getMouseMoveMap().data.mouseMove.freeLook.centerPos);
    }

    appendTransportProbeLog(QStringLiteral("MANUAL_CAPTURE_PROBE state=restored gameMap=%1 needBack=%2 touching=%3 reason=%4")
                                .arg(m_gameMap ? 1 : 0)
                                .arg(m_needBackMouseMove ? 1 : 0)
                                .arg(m_ctrlMouseMove.touching ? 1 : 0)
                                .arg(QString::fromLatin1(reason ? reason : "")));
}

void InputConvertGame::armFreeLookLatentHandoff(quint64 currentUs)
{
    if (!m_ctrlMouseMove.freeLookContinuousReady) {
        return;
    }
    if (!currentUs) {
        currentUs = TouchRuntime::nowUs();
    }

    m_ctrlMouseMove.freeLookLatentHandoffPending = true;
    m_ctrlMouseMove.freeLookLatentHandoffUntilUs =
        currentUs + kFreeLookLatentHandoffWindowUs;
}

bool InputConvertGame::takeFreeLookLatentHandoff(MouseMoveOwnerKind ownerKind, quint64 currentUs)
{
    if (!currentUs) {
        currentUs = TouchRuntime::nowUs();
    }
    if (!m_ctrlMouseMove.freeLookLatentHandoffPending) {
        return false;
    }
    if (m_ctrlMouseMove.freeLookLatentHandoffUntilUs == 0
        || currentUs > m_ctrlMouseMove.freeLookLatentHandoffUntilUs) {
        clearFreeLookLatentHandoff();
        return false;
    }
    if (!m_ctrlMouseMove.freeLookContinuousReady
        || !isViewMouseMoveOwner(ownerKind)) {
        return false;
    }

    clearFreeLookLatentHandoff();
    return true;
}

void InputConvertGame::clearFreeLookLatentHandoff()
{
    m_ctrlMouseMove.freeLookLatentHandoffPending = false;
    m_ctrlMouseMove.freeLookLatentHandoffUntilUs = 0;
}

quint64 InputConvertGame::effectiveFreeLookIdleStartUs(quint64 currentUs) const
{
    if (m_ctrlMouseMove.lastInputUs > 0 && currentUs >= m_ctrlMouseMove.lastInputUs) {
        return m_ctrlMouseMove.lastInputUs;
    }
    if (m_ctrlMouseMove.touchStartUs > 0 && currentUs >= m_ctrlMouseMove.touchStartUs) {
        return m_ctrlMouseMove.touchStartUs;
    }
    if (m_ctrlMouseMove.lastModelUs > 0 && currentUs >= m_ctrlMouseMove.lastModelUs) {
        return m_ctrlMouseMove.lastModelUs;
    }
    return currentUs;
}

void InputConvertGame::startMouseMoveTimer()
{
    stopMouseMoveTimer();
    m_ctrlMouseMove.timer = startTimer(500);
}

void InputConvertGame::stopMouseMoveTimer()
{
    if (0 != m_ctrlMouseMove.timer) {
        killTimer(m_ctrlMouseMove.timer);
        m_ctrlMouseMove.timer = 0;
    }
}

void InputConvertGame::startFreeLookContinuousTimer()
{
    if (!m_ctrlMouseMove.continuousTimer
        || !m_keyMap.isValidMouseMoveMap()
        || !m_ctrlMouseMove.touching
        || !isViewMouseMoveOwner(m_ctrlMouseMove.ownerKind)) {
        return;
    }

    const int intervalMs = qMax(1, qRound(m_ctrlMouseMove.freeLookParams.h_nom * 1000.0));
    m_ctrlMouseMove.continuousTimer->start(intervalMs);
}

void InputConvertGame::stopFreeLookContinuousTimer()
{
    if (m_ctrlMouseMove.continuousTimer && m_ctrlMouseMove.continuousTimer->isActive()) {
        m_ctrlMouseMove.continuousTimer->stop();
    }
    m_ctrlMouseMove.freeLookProbeLastTimerUs = 0;
}

void InputConvertGame::resetFreeLookContinuousState()
{
    m_ctrlMouseMove.freeLookLocalPos = QPointF();
    m_ctrlMouseMove.freeLookInputPos = QPointF();
    m_ctrlMouseMove.freeLookStepInputPos = QPointF();
    m_ctrlMouseMove.freeLookPendingDelta = QPointF();
    m_ctrlMouseMove.touchStartUs = 0;
    m_ctrlMouseMove.lastModelUs = 0;
    m_ctrlMouseMove.lastInputUs = 0;
    m_ctrlMouseMove.freeLookProbeLastTimerUs = 0;
    m_ctrlMouseMove.freeLookContinuousReady = false;
    clearFreeLookLatentHandoff();
    m_ctrlMouseMove.freeLookState = FreeLookContinuousState();
    m_ctrlMouseMove.freeLookParams = FreeLookContinuousParams();
}

const KeyMap::TouchDragParams *InputConvertGame::aiAimFreeLookTouch() const
{
    if (!m_keyMap.isValidMouseMoveMap()) {
        return nullptr;
    }
    return &m_keyMap.getMouseMoveMap().data.mouseMove.freeLook.touch;
}

QPointF InputConvertGame::aiAimFreeLookOrigin() const
{
    if (!m_keyMap.isValidMouseMoveMap()) {
        return QPointF(0.5, 0.5);
    }
    return clampUnitPoint(m_keyMap.getMouseMoveMap().data.mouseMove.freeLook.centerPos);
}

bool InputConvertGame::startIndependentAiAimTouch()
{
    const KeyMap::TouchDragParams *touch = aiAimFreeLookTouch();
    if (!touch) {
        return false;
    }
    if (m_aiAimTouch.touching) {
        return true;
    }

    const TouchRuntime::SampleConfig touchConfig =
        buildMouseMoveDirectConfig(*touch, TouchRuntime::TGK_FREE_LOOK);
    const QPointF originPos = aiAimFreeLookOrigin();
    resetIndependentAiAimTouchState();
    m_aiAimTouch.config = touchConfig;
    TouchRuntime::buildRuntime(m_aiAimTouch.config, &m_aiAimTouch.runtime);
    if (!sendIndependentAiAimTouchEvent(originPos,
                                        AMOTION_EVENT_ACTION_DOWN,
                                        buildStrokeStartPressure(m_showSize, *touch, touchConfig),
                                        *touch,
                                        touchConfig)) {
        resetIndependentAiAimTouchState();
        return false;
    }
    m_aiAimTouch.touching = true;
    m_aiAimTouch.currentPos = originPos;
    return true;
}

bool InputConvertGame::restartIndependentAiAimTouch()
{
    if (!stopIndependentAiAimTouch(true)) {
        return false;
    }
    if (!startIndependentAiAimTouch()) {
        return false;
    }
    return true;
}

bool InputConvertGame::stopIndependentAiAimTouch(bool detachSlot)
{
    Q_UNUSED(detachSlot);
    bool releaseSent = true;
    if (m_aiAimTouch.touching) {
        const KeyMap::TouchDragParams *touch = aiAimFreeLookTouch();
        if (touch) {
            const TouchRuntime::SampleConfig touchConfig =
                buildMouseMoveDirectConfig(*touch, TouchRuntime::TGK_FREE_LOOK);
            releaseSent = sendIndependentAiAimTouchEvent(clampUnitPoint(m_aiAimTouch.currentPos),
                                                         AMOTION_EVENT_ACTION_UP,
                                                         qBound(0.0f, touch->upPressure, 1.0f),
                                                         *touch,
                                                         touchConfig);
        } else {
            releaseSent = false;
            ControlMsg *controlMsg = new ControlMsg(ControlMsg::CMT_INJECT_TOUCH);
            if (controlMsg && m_frameSize.isValid()) {
                const QPoint bounded(qBound(0, qRound(calcFrameAbsolutePos(clampUnitPoint(m_aiAimTouch.currentPos)).x()), qMax(0, m_frameSize.width() - 1)),
                                     qBound(0, qRound(calcFrameAbsolutePos(clampUnitPoint(m_aiAimTouch.currentPos)).y()), qMax(0, m_frameSize.height() - 1)));
                controlMsg->setInjectTouchMsgData(POINTER_ID_AI_AIM,
                                                  AMOTION_EVENT_ACTION_UP,
                                                  AMOTION_EVENT_BUTTON_PRIMARY,
                                                  static_cast<AndroidMotioneventButtons>(0),
                                                  QRect(bounded, m_frameSize),
                                                  0.0f);
                sendControlMsg(controlMsg);
                releaseSent = true;
            } else {
                delete controlMsg;
            }
        }
    }

    if (m_aiAimTouch.touching && !releaseSent) {
        return false;
    }
    m_aiAimTouch.touching = false;
    m_aiAimTouch.currentPos = QPointF();
    resetIndependentAiAimTouchState();
    return true;
}

bool InputConvertGame::postIndependentAiAimViewDelta(const QPointF &deltaNorm)
{
    const KeyMap::TouchDragParams *touch = aiAimFreeLookTouch();
    if (!touch) {
        stopIndependentAiAimTouch(true);
        return true;
    }
    if (!m_aiAimTouch.touching && !startIndependentAiAimTouch()) {
        return true;
    }

    const auto &freeLook = m_keyMap.getMouseMoveMap().data.mouseMove.freeLook;
    const QPointF originPos = aiAimFreeLookOrigin();
    const qreal width = qBound<qreal>(0.01, freeLook.width, 1.0);
    const qreal height = qBound<qreal>(0.01, freeLook.height, 1.0);
    const QPointF topLeft = originPos - QPointF(width * 0.5, height * 0.5);
    const QPointF targetPos = clampUnitPoint(m_aiAimTouch.currentPos + deltaNorm);
    const QPointF localPos(targetPos.x() - topLeft.x(), targetPos.y() - topLeft.y());
    const bool hitBoundary = localPos.x() < 0.0 || localPos.x() > width
        || localPos.y() < 0.0 || localPos.y() > height;
    const QPointF boundedLocal(qBound<qreal>(0.0, localPos.x(), width),
                               qBound<qreal>(0.0, localPos.y(), height));
    const QPointF nextPos = clampUnitPoint(topLeft + boundedLocal);

    const TouchRuntime::SampleConfig touchConfig =
        buildMouseMoveDirectConfig(*touch, TouchRuntime::TGK_FREE_LOOK);
    if (!sendIndependentAiAimTouchEvent(nextPos,
                                        AMOTION_EVENT_ACTION_MOVE,
                                        qMax<qreal>(clampUnit(touch->movePressure), 0.0),
                                        *touch,
                                        touchConfig)) {
        return true;
    }
    m_aiAimTouch.currentPos = nextPos;

    if (hitBoundary) {
        restartIndependentAiAimTouch();
    }
    return true;
}

void InputConvertGame::resetIndependentAiAimTouchState()
{
    TouchRuntime::clearSlot(&m_aiAimTouch.slotState);
    m_aiAimTouch.config = m_defaultTouchSampleConfig;
    TouchRuntime::buildRuntime(m_aiAimTouch.config, &m_aiAimTouch.runtime);
    m_aiAimTouch.lastPreciseAbsPos = QPoint();
    m_aiAimTouch.lastPreciseFracX = 0;
    m_aiAimTouch.lastPreciseFracY = 0;
    m_aiAimTouch.lastPreciseValid = false;
}

bool InputConvertGame::sendIndependentAiAimTouchEvent(const QPointF &pos,
                                                      AndroidMotioneventAction action,
                                                      float pressure,
                                                      const KeyMap::TouchDragParams &touch,
                                                      const TouchRuntime::SampleConfig &sampleConfig)
{
    if (!m_frameSize.isValid()) {
        return false;
    }

    m_aiAimTouch.config = sampleConfig;
    TouchRuntime::buildRuntime(m_aiAimTouch.config, &m_aiAimTouch.runtime);

    const quint64 currentUs = TouchRuntime::nowUs();
    TouchRuntime::SlotState &slotState = m_aiAimTouch.slotState;
    if (!slotState.noiseSeed) {
        slotState.noiseSeed = buildTouchNoiseSeed(0x41A1, pos, currentUs);
    }

    const quint32 sampleIndex = slotState.emitSequence + 1;
    const QPointF absolutePosF = calcFrameAbsolutePos(clampUnitPoint(pos));
    const PreciseTouchPosition precisePos = encodePreciseTouchPosition(absolutePosF);
    const QPoint absolutePos = precisePos.whole;
    const float finalPressure = boundedPressure(pressure, action);
    const TouchRuntime::SampleRequest request =
        buildSampleRequest(&touch.profile,
                           m_aiAimTouch.config,
                           slotState,
                           absolutePos,
                           finalPressure,
                           slotState.noiseSeed,
                           sampleIndex);
    const TouchRuntime::Sample sample =
        TouchRuntime::makeSample(m_aiAimTouch.config, slotState, absolutePos, request);

    ControlMsg *controlMsg = new ControlMsg(ControlMsg::CMT_INJECT_TOUCH_SAMPLE_PRECISE);
    if (!controlMsg) {
        return false;
    }

    const AndroidMotioneventButtons actionButtons =
        (action == AMOTION_EVENT_ACTION_DOWN || action == AMOTION_EVENT_ACTION_UP)
            ? AMOTION_EVENT_BUTTON_PRIMARY
            : static_cast<AndroidMotioneventButtons>(0);
    const AndroidMotioneventButtons buttons =
        action == AMOTION_EVENT_ACTION_UP
            ? static_cast<AndroidMotioneventButtons>(0)
            : AMOTION_EVENT_BUTTON_PRIMARY;

    controlMsg->setInjectTouchSampleMsgData(
        POINTER_ID_AI_AIM,
        action,
        actionButtons,
        buttons,
        QRect(sample.absolutePos, m_frameSize),
        sample,
        m_aiAimTouch.config,
        precisePos.fracX,
        precisePos.fracY);

    TouchRuntime::markEmit(&slotState, sample, currentUs);
    slotState.emitSequence = sampleIndex;
    if (action != AMOTION_EVENT_ACTION_UP && action != AMOTION_EVENT_ACTION_CANCEL) {
        m_aiAimTouch.lastPreciseAbsPos = sample.absolutePos;
        m_aiAimTouch.lastPreciseFracX = precisePos.fracX;
        m_aiAimTouch.lastPreciseFracY = precisePos.fracY;
        m_aiAimTouch.lastPreciseValid = true;
    } else {
        TouchRuntime::markRelease(&slotState, m_aiAimTouch.runtime, currentUs);
        m_aiAimTouch.lastPreciseAbsPos = QPoint();
        m_aiAimTouch.lastPreciseFracX = 0;
        m_aiAimTouch.lastPreciseFracY = 0;
        m_aiAimTouch.lastPreciseValid = false;
    }

    int activeCount = activeTouchContactCount();
    if (action == AMOTION_EVENT_ACTION_UP || action == AMOTION_EVENT_ACTION_CANCEL) {
        activeCount = qMax(0, activeCount - 1);
    }
    recordTouchLifecycleProbe(QStringLiteral("ai_aim"),
                              POINTER_ID_AI_AIM,
                              action,
                              -1,
                              clampUnitPoint(pos),
                              sample.absolutePos,
                              activeCount);
    sendControlMsg(controlMsg);

    if (transportProbeEnabled()
        && (action == AMOTION_EVENT_ACTION_DOWN || action == AMOTION_EVENT_ACTION_UP)) {
        appendTransportProbeLog(QStringLiteral("AI_AIM_TOUCH pointerId=%1 action=%2 pos=(%3,%4) frame=%5x%6")
                                    .arg(QString::number(POINTER_ID_AI_AIM))
                                    .arg(static_cast<int>(action))
                                    .arg(sample.absolutePos.x())
                                    .arg(sample.absolutePos.y())
                                    .arg(m_frameSize.width())
                                    .arg(m_frameSize.height()));
    }
    return true;
}

void InputConvertGame::onFreeLookTimer()
{
    QElapsedTimer probeTimer;
    if (transportProbeEnabled()) {
        probeTimer.start();
    }

    if (!m_gameMap
        || !m_keyMap.isValidMouseMoveMap()
        || !m_ctrlMouseMove.touching
        || !isViewMouseMoveOwner(m_ctrlMouseMove.ownerKind)) {
        stopFreeLookContinuousTimer();
        return;
    }

    const MouseMoveOwnerKind ownerKind = m_ctrlMouseMove.ownerKind;
    const KeyMap::TouchDragParams *touch = activeMouseMoveTouch();
    if (!touch) {
        stopFreeLookContinuousTimer();
        return;
    }
    const auto &mouseMove = m_keyMap.getMouseMoveMap().data.mouseMove;

    const TouchRuntime::SampleConfig touchConfig =
        buildMouseMoveDirectConfig(*touch, activeMouseMoveGestureKind());
    if (!m_ctrlMouseMove.freeLookContinuousReady) {
        m_ctrlMouseMove.freeLookParams = buildFreeLookContinuousParams(*touch, touchConfig, m_showSize);
        m_ctrlMouseMove.freeLookState = buildInitialFreeLookContinuousState(m_ctrlMouseMove.freeLookInputPos,
                                                                            m_ctrlMouseMove.freeLookParams);
        m_ctrlMouseMove.freeLookContinuousReady = true;
    }

    const qreal width = qBound<qreal>(0.01, mouseMove.freeLook.width, 1.0);
    const qreal height = qBound<qreal>(0.01, mouseMove.freeLook.height, 1.0);
    const QPointF originPos = activeMouseMoveOrigin();
    const QPointF topLeft = originPos - QPointF(width * 0.5, height * 0.5);
    const QPointF centerLocal(width * 0.5, height * 0.5);
    const quint64 currentUs = TouchRuntime::nowUs();
    const quint64 previousProbeTimerUs = m_ctrlMouseMove.freeLookProbeLastTimerUs;
    const qreal probeGapMs = previousProbeTimerUs > 0 && currentUs >= previousProbeTimerUs
        ? static_cast<qreal>(currentUs - previousProbeTimerUs) / 1000.0
        : -1.0;
    m_ctrlMouseMove.freeLookProbeLastTimerUs = currentUs;
    const quint64 previousModelUs = m_ctrlMouseMove.lastModelUs > 0
        ? m_ctrlMouseMove.lastModelUs
        : (currentUs > freeLookNominalIntervalUs(m_ctrlMouseMove.freeLookParams)
            ? currentUs - freeLookNominalIntervalUs(m_ctrlMouseMove.freeLookParams)
            : 0);
    if (!m_ctrlMouseMove.lastModelUs) {
        m_ctrlMouseMove.lastModelUs = previousModelUs;
    }
    const qreal elapsed = qMax<qreal>(0.0,
        static_cast<qreal>(qMax<quint64>(0, currentUs - previousModelUs)) / 1000000.0);
    const qreal stepH = qMax(m_ctrlMouseMove.freeLookParams.eps_h,
                             elapsed > 0.0 ? elapsed : m_ctrlMouseMove.freeLookParams.h_nom);
    const QPointF inputPrev = m_ctrlMouseMove.freeLookStepInputPos;
    const QPointF pendingBefore = m_ctrlMouseMove.freeLookPendingDelta;
    if (pointNorm(m_ctrlMouseMove.freeLookPendingDelta) > m_ctrlMouseMove.freeLookParams.eps_d) {
        m_ctrlMouseMove.freeLookInputPos += m_ctrlMouseMove.freeLookPendingDelta;
        m_ctrlMouseMove.freeLookPendingDelta = QPointF();
    }
    const QPointF inputTarget = m_ctrlMouseMove.freeLookInputPos;
    QPointF geoOffset = inputPrev;
    bool boundaryHandoff = false;
    QPointF geoNext = inputPrev;
    const QPointF sensitivity = ownerKind == MouseMoveOwnerKind::AiAim
        ? aiAimEnvelopeSensitivity(m_showSize)
        : effectiveMouseMoveSensitivity(mouseMove.sensitivity,
                                        m_sensitivityBasisSize,
                                        m_frameSize,
                                        m_showSize,
                                        mouseMove.autoSensitivity.enabled,
                                        mouseMove.autoSensitivity.mouseDpi,
                                        mouseMove.autoSensitivity.desktopDpiX,
                                        mouseMove.autoSensitivity.desktopDpiY);
    const qreal sensitivityStep = qMax(sensitivity.x(), sensitivity.y());
    const QPointF targetDelta = inputTarget - inputPrev;
    const qreal targetDist = pointNorm(targetDelta);
    const qreal microRange = qMax(sensitivityStep,
                                  sensitivityStep * qMax<qreal>(1.0,
                                      m_ctrlMouseMove.freeLookParams.low_delta_range_scale));
    const qreal microWeight = clampUnit(1.0 - targetDist / qMax(microRange, m_ctrlMouseMove.freeLookParams.eps_d));
    const qreal effectiveTau = m_ctrlMouseMove.freeLookParams.T_pos
        * (1.0 + microWeight * qMax<qreal>(0.0, m_ctrlMouseMove.freeLookParams.low_delta_tau_gain));
    const qreal effectiveSnapRatio =
        m_ctrlMouseMove.freeLookParams.pos_snap_ratio * (1.0 - microWeight)
        + qMax<qreal>(0.01, m_ctrlMouseMove.freeLookParams.low_delta_snap_ratio) * microWeight;
    const qreal snapDist = qMax(m_ctrlMouseMove.freeLookParams.eps_d * 4.0,
                                sensitivityStep * qMax<qreal>(0.02, effectiveSnapRatio));
    if (targetDist > m_ctrlMouseMove.freeLookParams.eps_d) {
        const qreal posKeep = freeLookAlpha(effectiveTau, stepH);
        geoNext = inputPrev + targetDelta * (1.0 - posKeep);
        if (pointNorm(inputTarget - geoNext) <= snapDist) {
            geoNext = inputTarget;
        }
    }
    const bool hasFreshInput = pointNorm(geoNext - inputPrev) > m_ctrlMouseMove.freeLookParams.eps_d;
    const QPointF local = centerLocal + geoNext;
    const bool hitBoundary = local.x() < 0.0 || local.x() > width || local.y() < 0.0 || local.y() > height;
    const QPointF stepLocal(qBound<qreal>(0.0, local.x(), width),
                            qBound<qreal>(0.0, local.y(), height));
    const QPointF stepOffset = stepLocal - centerLocal;
    const QPointF modelStepDelta = stepOffset - inputPrev;
    bool emittedMove = false;
    const int ownerKindForProbe = static_cast<int>(ownerKind);
    const auto recordProbe = [&]() {
        if (!probeTimer.isValid()) {
            return;
        }
        recordFreeLookTimerProbe(ownerKindForProbe,
                                 probeGapMs,
                                 elapsed * 1000.0,
                                 pointNorm(pendingBefore),
                                 targetDist,
                                 pointNorm(modelStepDelta),
                                 emittedMove,
                                 hitBoundary,
                                 probeTimer.nsecsElapsed() / 1000);
    };
    const auto emitFreeLookViewControl = [this, currentUs, previousModelUs](const QPointF &delta) {
        if (!aiControlProbeOutputEnabled()
            || !m_frameSize.isValid()
            || !qIsFinite(delta.x())
            || !qIsFinite(delta.y())
            || qAbs(delta.x()) + qAbs(delta.y()) <= 1e-9) {
            return;
        }
        const quint64 elapsedUs = currentUs > previousModelUs
            ? currentUs - previousModelUs
            : freeLookNominalIntervalUs(m_ctrlMouseMove.freeLookParams);
        emit viewControlTouchDelta(delta, qMax<quint64>(1ULL, elapsedUs));
    };
    m_ctrlMouseMove.freeLookState = stepFreeLookContinuousState(m_ctrlMouseMove.freeLookState,
                                                                geoOffset,
                                                                stepOffset,
                                                                elapsed,
                                                                m_ctrlMouseMove.freeLookParams);
    geoOffset = stepOffset;
    if (hitBoundary) {
        const QPointF boundaryPos = clampUnitPoint(topLeft + stepLocal);
        m_ctrlMouseMove.freeLookLocalPos = stepLocal;
        m_ctrlMouseMove.currentPos = boundaryPos;
        const int touchId = getTouchID(Qt::ExtraButton24);
        if (touchId >= 0) {
            sendTouchMoveEventWithConfig(touchId,
                                         boundaryPos,
                                         qMax<qreal>(clampUnit(touch->movePressure), 0.0),
                                         &touch->profile,
                                         &touchConfig);
            emittedMove = true;
        }

        mouseMoveStopTouch(true, false);
        m_ctrlMouseMove.freeLookLocalPos = centerLocal;
        m_ctrlMouseMove.freeLookInputPos = QPointF();
        m_ctrlMouseMove.freeLookStepInputPos = QPointF();
        m_ctrlMouseMove.currentPos = clampUnitPoint(originPos);
        mouseMoveStartTouchAt(originPos, true);
        boundaryHandoff = true;
    }

    m_ctrlMouseMove.lastModelUs = currentUs;
    if (boundaryHandoff) {
        recordProbe();
        startFreeLookContinuousTimer();
        return;
    }

    m_ctrlMouseMove.freeLookInputPos = inputTarget;
    m_ctrlMouseMove.freeLookStepInputPos = geoOffset;
    const QPointF actualLocal = centerLocal + geoOffset;
    m_ctrlMouseMove.freeLookLocalPos = QPointF(qBound<qreal>(0.0, actualLocal.x(), width),
                                               qBound<qreal>(0.0, actualLocal.y(), height));
    m_ctrlMouseMove.currentPos = clampUnitPoint(originPos + geoOffset);

    const int touchId = getTouchID(Qt::ExtraButton24);
    if (touchId >= 0) {
        sendTouchMoveEventWithConfig(touchId,
                                     m_ctrlMouseMove.currentPos,
                                     qMax<qreal>(clampUnit(touch->movePressure), 0.0),
                                     &touch->profile,
                                     &touchConfig);
        emittedMove = true;
    }
    emitFreeLookViewControl(modelStepDelta);

    const qreal baseN = freeLookBaseNormalLoad(m_ctrlMouseMove.freeLookParams);
    const qreal baseArea = freeLookBaseArea(m_ctrlMouseMove.freeLookParams, baseN);
    const bool hasBufferedInput = pointNorm(m_ctrlMouseMove.freeLookPendingDelta) > m_ctrlMouseMove.freeLookParams.eps_d
        || pointNorm(m_ctrlMouseMove.freeLookInputPos - m_ctrlMouseMove.freeLookStepInputPos) > snapDist;
    const qreal restartGapUs = qMax<qreal>(1000.0,
        m_ctrlMouseMove.freeLookParams.restart_center_gap_s * 1000000.0);
    const quint64 idleStartUs = effectiveFreeLookIdleStartUs(currentUs);
    const bool timedOut = !hasFreshInput
        && !hasBufferedInput
        && idleStartUs > 0
        && currentUs >= idleStartUs
        && static_cast<qreal>(currentUs - idleStartUs) >= restartGapUs;
    if (timedOut) {
        recordProbe();
        mouseMoveStopTouch();
        return;
    }

    const bool settled = !hasFreshInput
        && !hasBufferedInput
        && pointNorm(m_ctrlMouseMove.freeLookState.vHat) < m_ctrlMouseMove.freeLookParams.settle_speed_thr
        && m_ctrlMouseMove.freeLookState.conf < m_ctrlMouseMove.freeLookParams.settle_conf_thr
        && pointNorm(m_ctrlMouseMove.freeLookState.xi) < qMax<qreal>(m_ctrlMouseMove.freeLookParams.settle_xi_thr,
                                                                      0.5 * m_ctrlMouseMove.freeLookParams.xi_dir)
        && m_ctrlMouseMove.freeLookState.Lf < m_ctrlMouseMove.freeLookParams.settle_load_thr
        && m_ctrlMouseMove.freeLookState.Ls < m_ctrlMouseMove.freeLookParams.settle_load_thr * 1.2
        && qAbs(m_ctrlMouseMove.freeLookState.n - baseN) < m_ctrlMouseMove.freeLookParams.settle_n_thr
        && qAbs(m_ctrlMouseMove.freeLookState.area - baseArea) < m_ctrlMouseMove.freeLookParams.settle_area_thr;
    if (settled) {
        recordProbe();
        mouseMoveStopTouch(true, true);
        armFreeLookLatentHandoff(currentUs);
        return;
    }

    recordProbe();
    startFreeLookContinuousTimer();
}

bool InputConvertGame::switchGameMap()
{
    m_gameMap = !m_gameMap;
    qInfo() << QString("current keymap mode: %1").arg(m_gameMap ? "custom" : "normal");

    m_needBackMouseMove = false;
    cancelAllTouchesForRecovery();

    if (!m_keyMap.isValidMouseMoveMap()) {
        if (!m_gameMap) {
            releaseManualMouseCapture(false, "switch-exit-invalid-map");
        }
        return m_gameMap;
    }

    if (m_gameMap) {
        restoreManualMouseCapture("switch-enter");
    } else {
        stopIndependentAiAimTouch(true);
        stopMouseMoveTimer();
        stopFreeLookContinuousTimer();
        mouseMoveStopTouch();
        releaseManualMouseCapture(false, "switch-exit");
        m_ctrlMouseMove.anchoredPressed = false;
        m_ctrlMouseMove.ownerKind = MouseMoveOwnerKind::None;
    }

    return m_gameMap;
}

void InputConvertGame::hideMouseCursor(bool hide)
{
    if (hide == m_mouseCursorHidden) {
        return;
    }

    applyOverrideCursorOnGuiThread(hide);
    m_mouseCursorHidden = hide;
}

void InputConvertGame::timerEvent(QTimerEvent *event)
{
    if (m_ctrlMouseMove.timer == event->timerId()) {
        stopMouseMoveTimer();
        mouseMoveStopTouch();
    }
}
