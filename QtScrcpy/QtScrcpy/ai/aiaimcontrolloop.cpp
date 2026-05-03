#include "aiaimcontrolloop.h"

#include "aicontrolsettings.h"
#include "asyncboundedlogwriter.h"
#include "diagnosticsloggate.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QMetaObject>
#include <QThread>
#include <QtGlobal>

namespace {

bool isControlImageStale(const AiControlDryRunState &control)
{
    if (!control.hasTarget) {
        return false;
    }
    return !qIsFinite(control.imageAgeMs)
        || control.imageAgeMs > static_cast<qreal>(AiControlSettings::kAiTouchFreshStateTimeoutMs);
}

bool transportProbeEnabled()
{
    return qsc::diagnostics::systemLogEnabled();
}

void appendTransportProbeLog(const QString &line, bool force = false)
{
    if (!transportProbeEnabled()) {
        return;
    }
    qsc::diagnostics::enqueueLine(QCoreApplication::applicationDirPath() + QStringLiteral("/transport_probe_live.log"),
                                  QDateTime::currentDateTime().toString(Qt::ISODateWithMs) + QLatin1Char(' ') + line,
                                  force);
}

void recordAiTickCostProbe(qint64 advanceUs,
                           qint64 driveUs,
                           qint64 logUs,
                           qint64 intervalUs,
                           qint64 totalUs)
{
    if (!transportProbeEnabled()) {
        return;
    }

    static QElapsedTimer clock;
    static qint64 samples = 0;
    static qint64 advanceTotalUs = 0;
    static qint64 driveTotalUs = 0;
    static qint64 logTotalUs = 0;
    static qint64 intervalTotalUs = 0;
    static qint64 totalTotalUs = 0;
    static qint64 advanceMaxUs = 0;
    static qint64 driveMaxUs = 0;
    static qint64 logMaxUs = 0;
    static qint64 intervalMaxUs = 0;
    static qint64 totalMaxUs = 0;

    if (!clock.isValid()) {
        clock.start();
    }

    ++samples;
    advanceTotalUs += advanceUs;
    driveTotalUs += driveUs;
    logTotalUs += logUs;
    intervalTotalUs += intervalUs;
    totalTotalUs += totalUs;
    advanceMaxUs = qMax(advanceMaxUs, advanceUs);
    driveMaxUs = qMax(driveMaxUs, driveUs);
    logMaxUs = qMax(logMaxUs, logUs);
    intervalMaxUs = qMax(intervalMaxUs, intervalUs);
    totalMaxUs = qMax(totalMaxUs, totalUs);

    if (clock.elapsed() < 1000) {
        return;
    }

    const double denom = qMax<qint64>(1, samples);
    appendTransportProbeLog(QStringLiteral("AI_TICK_COST samples=%1 advanceAvgUs=%2 advanceMaxUs=%3 driveAvgUs=%4 driveMaxUs=%5 logAvgUs=%6 logMaxUs=%7 intervalAvgUs=%8 intervalMaxUs=%9 totalAvgUs=%10 totalMaxUs=%11")
                                .arg(samples)
                                .arg(advanceTotalUs / denom, 0, 'f', 1)
                                .arg(advanceMaxUs)
                                .arg(driveTotalUs / denom, 0, 'f', 1)
                                .arg(driveMaxUs)
                                .arg(logTotalUs / denom, 0, 'f', 1)
                                .arg(logMaxUs)
                                .arg(intervalTotalUs / denom, 0, 'f', 1)
                                .arg(intervalMaxUs)
                                .arg(totalTotalUs / denom, 0, 'f', 1)
                                .arg(totalMaxUs));

    clock.restart();
    samples = 0;
    advanceTotalUs = 0;
    driveTotalUs = 0;
    logTotalUs = 0;
    intervalTotalUs = 0;
    totalTotalUs = 0;
    advanceMaxUs = 0;
    driveMaxUs = 0;
    logMaxUs = 0;
    intervalMaxUs = 0;
    totalMaxUs = 0;
}

void recordAiDriveCostProbe(bool hasDelta,
                            qint64 configUs,
                            qint64 tuningUs,
                            qint64 driverUs,
                            qint64 callbackUs,
                            qint64 postUs,
                            qint64 totalUs)
{
    if (!transportProbeEnabled()) {
        return;
    }

    static QElapsedTimer clock;
    static qint64 samples = 0;
    static qint64 deltaSamples = 0;
    static qint64 configTotalUs = 0;
    static qint64 tuningTotalUs = 0;
    static qint64 driverTotalUs = 0;
    static qint64 callbackTotalUs = 0;
    static qint64 postTotalUs = 0;
    static qint64 totalTotalUs = 0;
    static qint64 configMaxUs = 0;
    static qint64 tuningMaxUs = 0;
    static qint64 driverMaxUs = 0;
    static qint64 callbackMaxUs = 0;
    static qint64 postMaxUs = 0;
    static qint64 totalMaxUs = 0;

    if (!clock.isValid()) {
        clock.start();
    }

    ++samples;
    if (hasDelta) {
        ++deltaSamples;
    }
    configTotalUs += configUs;
    tuningTotalUs += tuningUs;
    driverTotalUs += driverUs;
    callbackTotalUs += callbackUs;
    postTotalUs += postUs;
    totalTotalUs += totalUs;
    configMaxUs = qMax(configMaxUs, configUs);
    tuningMaxUs = qMax(tuningMaxUs, tuningUs);
    driverMaxUs = qMax(driverMaxUs, driverUs);
    callbackMaxUs = qMax(callbackMaxUs, callbackUs);
    postMaxUs = qMax(postMaxUs, postUs);
    totalMaxUs = qMax(totalMaxUs, totalUs);

    if (clock.elapsed() < 1000) {
        return;
    }

    const double denom = qMax<qint64>(1, samples);
    appendTransportProbeLog(QStringLiteral("AI_DRIVE_COST samples=%1 delta=%2 configAvgUs=%3 configMaxUs=%4 tuningAvgUs=%5 tuningMaxUs=%6 driverAvgUs=%7 driverMaxUs=%8 callbackAvgUs=%9 callbackMaxUs=%10 postAvgUs=%11 postMaxUs=%12 totalAvgUs=%13 totalMaxUs=%14")
                                .arg(samples)
                                .arg(deltaSamples)
                                .arg(configTotalUs / denom, 0, 'f', 1)
                                .arg(configMaxUs)
                                .arg(tuningTotalUs / denom, 0, 'f', 1)
                                .arg(tuningMaxUs)
                                .arg(driverTotalUs / denom, 0, 'f', 1)
                                .arg(driverMaxUs)
                                .arg(callbackTotalUs / denom, 0, 'f', 1)
                                .arg(callbackMaxUs)
                                .arg(postTotalUs / denom, 0, 'f', 1)
                                .arg(postMaxUs)
                                .arg(totalTotalUs / denom, 0, 'f', 1)
                                .arg(totalMaxUs));

    clock.restart();
    samples = 0;
    deltaSamples = 0;
    configTotalUs = 0;
    tuningTotalUs = 0;
    driverTotalUs = 0;
    callbackTotalUs = 0;
    postTotalUs = 0;
    totalTotalUs = 0;
    configMaxUs = 0;
    tuningMaxUs = 0;
    driverMaxUs = 0;
    callbackMaxUs = 0;
    postMaxUs = 0;
    totalMaxUs = 0;
}

} // namespace

AiAimControlLoop::AiAimControlLoop(QObject *parent)
    : QObject(parent)
{
    m_touchTimer.setParent(this);
    m_touchTimer.setTimerType(Qt::PreciseTimer);
    m_touchTimer.setInterval(m_touchDriver.prepareTimerInterval());
    connect(&m_touchTimer, &QTimer::timeout, this, [this]() {
        onTimer();
    });
}

void AiAimControlLoop::setDeviceProvider(DeviceProvider provider)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, provider]() {
            setDeviceProvider(provider);
        }, Qt::QueuedConnection);
        return;
    }
    m_deviceProvider = std::move(provider);
}

void AiAimControlLoop::setFrameSizeProvider(FrameSizeProvider provider)
{
    Q_UNUSED(provider);
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this]() {
            setFrameSizeProvider(FrameSizeProvider());
        }, Qt::QueuedConnection);
        return;
    }
}

void AiAimControlLoop::setShowSizeProvider(ShowSizeProvider provider)
{
    Q_UNUSED(provider);
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this]() {
            setShowSizeProvider(ShowSizeProvider());
        }, Qt::QueuedConnection);
        return;
    }
}

void AiAimControlLoop::setTuningProvider(TuningProvider provider)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, provider]() {
            setTuningProvider(provider);
        }, Qt::QueuedConnection);
        return;
    }
    m_tuningProvider = std::move(provider);
}

void AiAimControlLoop::setLogCallback(LogCallback callback)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, callback]() {
            setLogCallback(callback);
        }, Qt::QueuedConnection);
        return;
    }
    m_logCallback = std::move(callback);
}

void AiAimControlLoop::setViewDeltaCallback(ViewDeltaCallback callback)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, callback]() {
            setViewDeltaCallback(callback);
        }, Qt::QueuedConnection);
        return;
    }
    m_viewDeltaCallback = std::move(callback);
}

void AiAimControlLoop::setSettings(const AiControlRuntime::Settings &settings)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, settings]() {
            setSettings(settings);
        }, Qt::QueuedConnection);
        return;
    }
    m_runtime.setSettings(settings);
    if (!settings.controlEnabled || settings.dryRun) {
        release(currentFrameSize());
    } else if (m_aimHeld) {
        startTimer();
    }
}

void AiAimControlLoop::setAimTouchConfig(const qsc::AiAimTouchConfig &config)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, config]() {
            setAimTouchConfig(config);
        }, Qt::QueuedConnection);
        return;
    }
    m_cachedAimTouchConfig = config;
}

void AiAimControlLoop::resetRuntime()
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this]() {
            resetRuntime();
        }, Qt::QueuedConnection);
        return;
    }
    m_runtime.reset();
}

AiControlSemanticPacket AiAimControlLoop::updateOverlayState(const AiControlSemanticPacket &packet)
{
    if (thread() != QThread::currentThread()) {
        AiControlSemanticPacket result;
        QMetaObject::invokeMethod(this, [this, packet, &result]() {
            result = updateOverlayState(packet);
        }, Qt::BlockingQueuedConnection);
        return result;
    }

    AiControlSemanticPacket displayPacket = packet;
    displayPacket.controlContext = normalizeControlContext(packet);
    if (displayPacket.controlContext.controlFrameSize.isValid()) {
        displayPacket.overlayState.frameSize = displayPacket.controlContext.controlFrameSize;
    }
    displayPacket.overlayState = m_runtime.updateOverlayState(displayPacket.overlayState);
    if (!m_overlayFreshClock.isValid()) {
        m_overlayFreshClock.start();
    }
    m_lastOverlayStateMs = m_overlayFreshClock.elapsed();
    if (!isControlImageStale(displayPacket.overlayState.control)) {
        m_touchDriver.setStaleHoldLogged(false);
    }
    m_lastDisplayPacket = displayPacket;
    m_lastControlContext = displayPacket.controlContext;
    if (m_aimHeld
        && displayPacket.overlayState.control.controlEnabled
        && !displayPacket.overlayState.control.dryRun
        && displayPacket.overlayState.control.hasTarget
        && !isControlImageStale(displayPacket.overlayState.control)) {
        startTimer();
    }
    logState(displayPacket.overlayState);
    return displayPacket;
}

AiOverlayState AiAimControlLoop::updateOverlayState(const AiOverlayState &state)
{
    AiControlSemanticPacket packet;
    packet.overlayState = state;
    packet.controlContext.controlFrameSize = state.frameSize;
    return updateOverlayState(packet).overlayState;
}

void AiAimControlLoop::clear(const QSize &fallbackFrameSize)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, fallbackFrameSize]() {
            clear(fallbackFrameSize);
        }, Qt::BlockingQueuedConnection);
        return;
    }
    m_aimHeld = false;
    m_aimHeldSnapshot.store(false, std::memory_order_release);
    release(fallbackFrameSize);
    m_aimHoldClock.invalidate();
    m_lastDisplayPacket = AiControlSemanticPacket();
    m_lastControlContext = qsc::ControlSemanticsContext();
    m_lastOverlayStateMs = -1;
    m_touchDriver.setStaleHoldLogged(false);
    m_runtime.reset();
}

void AiAimControlLoop::arm(qsc::IDevice *device)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, device]() {
            arm(device);
        }, Qt::QueuedConnection);
        return;
    }
    if (m_aimHeld) {
        startTimer();
        return;
    }

    m_aimHeld = true;
    m_aimHeldSnapshot.store(true, std::memory_order_release);
    m_aimHoldClock.restart();
    m_runtime.reset();
    if (m_lastDisplayPacket.overlayState.frameSize.isValid()
        || !m_lastDisplayPacket.overlayState.detections.isEmpty()) {
        m_lastDisplayPacket.overlayState = m_runtime.updateOverlayState(m_lastDisplayPacket.overlayState);
    } else {
        m_lastDisplayPacket.overlayState.control = AiControlDryRunState();
    }
    if (device) {
        // The trigger still passes through to the game. InputConvertGame
        // decides whether AI aim shares manual view input or takes the old
        // exclusive free-look slot.
        ensureHandoffSessionActive(device);
    }
    m_runtime.resetControlMotion();
    startTimer();
}

bool AiAimControlLoop::disarm(const QSize &fallbackFrameSize)
{
    if (thread() != QThread::currentThread()) {
        bool result = false;
        QMetaObject::invokeMethod(this, [this, fallbackFrameSize, &result]() {
            result = disarm(fallbackFrameSize);
        }, Qt::BlockingQueuedConnection);
        return result;
    }

    const bool wasHeld = m_aimHeld;
    const bool resetTimingHistory = wasHeld
        && m_aimHoldClock.isValid()
        && m_aimHoldClock.elapsed() >= AiControlSettings::kAiTimingHistoryRetentionMs;
    m_aimHeld = false;
    m_aimHeldSnapshot.store(false, std::memory_order_release);
    release(fallbackFrameSize);
    if (resetTimingHistory) {
        m_runtime.reset();
        m_lastDisplayPacket.overlayState.control = AiControlDryRunState();
    } else {
        m_runtime.resetControlMotion();
    }
    m_aimHoldClock.invalidate();
    return wasHeld;
}

void AiAimControlLoop::release(const QSize &fallbackFrameSize)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, fallbackFrameSize]() {
            release(fallbackFrameSize);
        }, Qt::BlockingQueuedConnection);
        return;
    }
    stopTimer();
    const QSize frameSize = fallbackFrameSize.isValid() ? fallbackFrameSize : currentFrameSize();
    m_touchDriver.release(frameSize);
    pauseHandoffSession();
}

bool AiAimControlLoop::aimHeld() const
{
    if (thread() != QThread::currentThread()) {
        return m_aimHeldSnapshot.load(std::memory_order_acquire);
    }
    return m_aimHeld;
}

void AiAimControlLoop::startTimer()
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this]() {
            startTimer();
        }, Qt::QueuedConnection);
        return;
    }
    if (m_calibrationActive) {
        return;
    }
    const int intervalMs = m_touchDriver.prepareTimerInterval();
    if (m_touchTimer.interval() != intervalMs) {
        m_touchTimer.setInterval(intervalMs);
    }
    if (!m_touchTimer.isActive()) {
        m_loopProbeLastTickMs = -1;
        m_touchTimer.start(intervalMs);
    }
}

void AiAimControlLoop::stopTimer()
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this]() {
            stopTimer();
        }, Qt::BlockingQueuedConnection);
        return;
    }
    if (m_touchTimer.isActive()) {
        m_touchTimer.stop();
    }
    m_touchDriver.resetTimerCadence();
}

void AiAimControlLoop::setCalibrationActive(bool active)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, active]() {
            setCalibrationActive(active);
        }, Qt::QueuedConnection);
        return;
    }
    m_calibrationActive = active;
    if (m_calibrationActive) {
        stopTimer();
    }
}

QSize AiAimControlLoop::lastFrameSize() const
{
    if (thread() != QThread::currentThread()) {
        QSize result;
        AiAimControlLoop *self = const_cast<AiAimControlLoop *>(this);
        QMetaObject::invokeMethod(self, [self, &result]() {
            result = self->lastFrameSize();
        }, Qt::BlockingQueuedConnection);
        return result;
    }
    return m_touchDriver.lastFrameSize();
}

AiAimTouchDriver::Snapshot AiAimControlLoop::touchSnapshot() const
{
    if (thread() != QThread::currentThread()) {
        AiAimTouchDriver::Snapshot result;
        AiAimControlLoop *self = const_cast<AiAimControlLoop *>(this);
        QMetaObject::invokeMethod(self, [self, &result]() {
            result = self->touchSnapshot();
        }, Qt::BlockingQueuedConnection);
        return result;
    }
    return m_touchDriver.snapshot();
}

void AiAimControlLoop::onTimer()
{
    if (m_tickRunning) {
        return;
    }
    m_tickRunning = true;
    struct TickScope
    {
        bool *running = nullptr;
        ~TickScope()
        {
            if (running) {
                *running = false;
            }
        }
    } tickScope{&m_tickRunning};

    AiControlSemanticPacket tickPacket = m_lastDisplayPacket;
    AiOverlayState tickState = tickPacket.overlayState;
    const bool controlAllowed = m_aimHeld
        && tickState.control.controlEnabled
        && !tickState.control.dryRun;

    if (!controlAllowed) {
        recordLoopProbe(false, false, false, !tickState.control.hasTarget, false, 0);
        driveTouchControl(tickState.control, tickPacket.controlContext, tickState.frameSize);
        logState(tickState);
        return;
    }

    if (!m_overlayFreshClock.isValid()) {
        m_overlayFreshClock.start();
    }
    const qint64 nowMs = m_overlayFreshClock.elapsed();
    const qint64 overlayAgeMs = m_lastOverlayStateMs >= 0 ? nowMs - m_lastOverlayStateMs : -1;
    const bool staleOverlayCallback = m_lastOverlayStateMs < 0
        || overlayAgeMs > AiControlSettings::kAiTouchFreshStateTimeoutMs;
    const bool staleControlImage = isControlImageStale(tickState.control);
    if (staleOverlayCallback || staleControlImage) {
        recordLoopProbe(true,
                        staleOverlayCallback,
                        staleControlImage,
                        !tickState.control.hasTarget,
                        false,
                        overlayAgeMs);
        m_touchDriver.clearStaleFrameStep();
        m_runtime.resetControlMotion();
        const QString holdEvent = staleControlImage
            ? QStringLiteral("ai stale-image hold")
            : QStringLiteral("ai stale-frame hold");
        logState(tickState, holdEvent, QPointF(-1.0, -1.0), true);
        stopTimer();
        return;
    }
    if (!tickState.control.hasTarget) {
        recordLoopProbe(true, false, false, true, false, overlayAgeMs);
        m_touchDriver.clearOutputStep();
        m_runtime.resetControlMotion();
        stopTimer();
        logState(tickState, QStringLiteral("ai no-target pause"), QPointF(-1.0, -1.0), true);
        return;
    }

    m_touchDriver.setStaleHoldLogged(false);
    recordLoopProbe(true, false, false, false, true, overlayAgeMs);
    QElapsedTimer tickCostTimer;
    QElapsedTimer stageTimer;
    tickCostTimer.start();
    stageTimer.start();
    tickState.control = m_runtime.advanceControlTick(tickState.control);
    const qint64 advanceUs = stageTimer.nsecsElapsed() / 1000;
    tickPacket.overlayState.control = tickState.control;
    m_lastDisplayPacket = tickPacket;
    stageTimer.restart();
    driveTouchControl(tickState.control, tickPacket.controlContext, tickState.frameSize);
    const qint64 driveUs = stageTimer.nsecsElapsed() / 1000;
    stageTimer.restart();
    logState(tickState);
    const qint64 logUs = stageTimer.nsecsElapsed() / 1000;

    stageTimer.restart();
    if (!m_touchTimer.isActive()) {
        recordAiTickCostProbe(advanceUs, driveUs, logUs, stageTimer.nsecsElapsed() / 1000, tickCostTimer.nsecsElapsed() / 1000);
        return;
    }
    const int intervalMs = m_touchDriver.advanceTimerInterval();
    if (m_touchTimer.interval() != intervalMs) {
        m_touchTimer.setInterval(intervalMs);
    }
    const qint64 intervalUs = stageTimer.nsecsElapsed() / 1000;
    recordAiTickCostProbe(advanceUs, driveUs, logUs, intervalUs, tickCostTimer.nsecsElapsed() / 1000);
}

void AiAimControlLoop::driveTouchControl(const AiControlDryRunState &control,
                                         const qsc::ControlSemanticsContext &context,
                                         const QSize &stateFrameSize)
{
    if (m_calibrationActive) {
        return;
    }

    qsc::ControlSemanticsContext handoffContext = context;
    if (!handoffContext.controlFrameSize.isValid()) {
        handoffContext.controlFrameSize = stateFrameSize.isValid()
            ? stateFrameSize
            : currentControlContext().controlFrameSize;
    }
    if (!handoffContext.hostInputSize.isValid() && !handoffContext.gestureBasisSize.isValid()) {
        const QSize fallbackHostSize = currentControlContext().effectiveHostInputSize();
        const QSize hostSize = fallbackHostSize.isValid() ? fallbackHostSize : handoffContext.controlFrameSize;
        handoffContext.hostInputSize = hostSize;
        handoffContext.gestureBasisSize = hostSize;
    }
    if (!handoffContext.controlGeneration) {
        handoffContext.controlGeneration = 1;
    }
    if (!handoffContext.inputEpoch) {
        handoffContext.inputEpoch = 1;
    }

    if (!m_aimHeld || !control.controlEnabled || control.dryRun) {
        release(handoffContext.controlFrameSize);
        return;
    }

    const QSize frameSize = handoffContext.controlFrameSize;
    if (!frameSize.isValid()) {
        release(frameSize);
        return;
    }

    if (!control.hasTarget) {
        m_touchDriver.clearEstimateMismatch();
        return;
    }

    qsc::IDevice *target = device();
    if (!target) {
        release(frameSize);
        return;
    }

    QElapsedTimer totalTimer;
    QElapsedTimer stageTimer;
    totalTimer.start();
    stageTimer.start();
    const qsc::AiAimTouchConfig aimConfig = m_cachedAimTouchConfig.valid
        ? m_cachedAimTouchConfig
        : target->aiAimTouchConfig();
    const qint64 configUs = stageTimer.nsecsElapsed() / 1000;
    m_touchDriver.setSidecarState(aimConfig.sidecar);
    AiAimTouchDriver::AimArea area;
    area.anchor = aimConfig.valid ? aimConfig.anchor : QPointF(0.76, 0.50);
    area.halfWidth = qBound<qreal>(0.08, (aimConfig.valid ? aimConfig.width : 0.30) * 0.48, 0.46);
    area.halfHeight = qBound<qreal>(0.08, (aimConfig.valid ? aimConfig.height : 0.40) * 0.48, 0.46);

    stageTimer.restart();
    const AiAimTouchDriver::Tuning tuning = m_tuningProvider ? m_tuningProvider() : AiAimTouchDriver::Tuning();
    const qint64 tuningUs = stageTimer.nsecsElapsed() / 1000;
    stageTimer.restart();
    const AiAimTouchDriver::StepResult result = m_touchDriver.advance(control, frameSize, area, tuning);
    const qint64 driverUs = stageTimer.nsecsElapsed() / 1000;
    qint64 callbackUs = 0;
    qint64 postUs = 0;

    if (result.hasViewDelta) {
        m_lastControlContext = handoffContext;
        if (!ensureHandoffSessionActive(target)) {
            return;
        }
        const quint64 sessionId = m_handoffSessionId;
        if (m_viewDeltaCallback) {
            stageTimer.restart();
            m_viewDeltaCallback(result.viewDeltaNorm, frameSize);
            callbackUs = stageTimer.nsecsElapsed() / 1000;
        }
        stageTimer.restart();
        target->postAiViewControlDelta(result.viewDeltaNorm, handoffContext, sessionId);
        postUs = stageTimer.nsecsElapsed() / 1000;
    }
    recordAiDriveCostProbe(result.hasViewDelta,
                           configUs,
                           tuningUs,
                           driverUs,
                           callbackUs,
                           postUs,
                           totalTimer.nsecsElapsed() / 1000);
}

quint64 AiAimControlLoop::nextHandoffSessionId()
{
    ++m_nextHandoffSessionId;
    if (m_nextHandoffSessionId == 0) {
        ++m_nextHandoffSessionId;
    }
    return m_nextHandoffSessionId;
}

bool AiAimControlLoop::ensureHandoffSessionActive(qsc::IDevice *target)
{
    if (!target) {
        return false;
    }
    if (m_handoffSessionId == 0) {
        m_handoffSessionId = nextHandoffSessionId();
        m_handoffSessionActive = false;
    }
    if (!m_handoffSessionActive) {
        target->setAiAimControlActive(true, m_handoffSessionId, currentControlContext());
        m_handoffSessionActive = true;
    }
    return true;
}

void AiAimControlLoop::pauseHandoffSession()
{
    if (m_handoffSessionId == 0) {
        m_handoffSessionActive = false;
        return;
    }

    const quint64 sessionId = m_handoffSessionId;
    if (qsc::IDevice *target = device()) {
        target->setAiAimControlActive(false, sessionId, currentControlContext());
    }
    m_handoffSessionActive = false;
    m_handoffSessionId = 0;
}

qsc::IDevice *AiAimControlLoop::device() const
{
    return m_deviceProvider ? m_deviceProvider() : nullptr;
}

qsc::ControlSemanticsContext AiAimControlLoop::currentControlContext() const
{
    qsc::ControlSemanticsContext context = m_lastControlContext;
    if (!context.controlFrameSize.isValid()) {
        QSize frameSize = m_lastDisplayPacket.overlayState.frameSize;
        if (!frameSize.isValid()) {
            frameSize = m_touchDriver.lastFrameSize();
        }
        if (frameSize.isValid()) {
            context.controlFrameSize = frameSize;
        }
    }
    if (!context.hostInputSize.isValid() && !context.gestureBasisSize.isValid() && context.controlFrameSize.isValid()) {
        context.hostInputSize = context.controlFrameSize;
        context.gestureBasisSize = context.controlFrameSize;
    }
    if (!context.controlGeneration) {
        context.controlGeneration = 1;
    }
    if (!context.inputEpoch) {
        context.inputEpoch = 1;
    }
    return context;
}

qsc::ControlSemanticsContext AiAimControlLoop::normalizeControlContext(const AiControlSemanticPacket &packet) const
{
    qsc::ControlSemanticsContext context = packet.controlContext;
    if (!context.controlFrameSize.isValid()) {
        if (packet.overlayState.frameSize.isValid()) {
            context.controlFrameSize = packet.overlayState.frameSize;
        } else {
            context.controlFrameSize = currentControlContext().controlFrameSize;
        }
    }
    if (!context.hostInputSize.isValid() && !context.gestureBasisSize.isValid()) {
        const QSize fallbackHostSize = currentControlContext().effectiveHostInputSize();
        const QSize hostSize = fallbackHostSize.isValid() ? fallbackHostSize : context.controlFrameSize;
        context.hostInputSize = hostSize;
        context.gestureBasisSize = hostSize;
    }
    if (!context.controlGeneration) {
        const quint64 fallbackGeneration = currentControlContext().controlGeneration;
        context.controlGeneration = fallbackGeneration ? fallbackGeneration : 1;
    }
    if (!context.inputEpoch) {
        const quint64 fallbackEpoch = currentControlContext().inputEpoch;
        context.inputEpoch = fallbackEpoch ? fallbackEpoch : 1;
    }
    return context;
}

QSize AiAimControlLoop::currentFrameSize() const
{
    return currentControlContext().controlFrameSize;
}

QSize AiAimControlLoop::currentShowSize() const
{
    return currentControlContext().effectiveHostInputSize();
}

void AiAimControlLoop::recordLoopProbe(bool controlAllowed,
                                       bool staleOverlayCallback,
                                       bool staleControlImage,
                                       bool noTarget,
                                       bool advanced,
                                       qint64 overlayAgeMs)
{
    if (!transportProbeEnabled()) {
        return;
    }
    if (!m_loopProbeClock.isValid()) {
        m_loopProbeClock.start();
    }
    if (!m_loopProbeTickClock.isValid()) {
        m_loopProbeTickClock.start();
    }

    const qint64 nowTickMs = m_loopProbeTickClock.elapsed();
    if (m_loopProbeLastTickMs >= 0) {
        const double gapMs = static_cast<double>(nowTickMs - m_loopProbeLastTickMs);
        m_loopProbeTickGapTotalMs += gapMs;
        m_loopProbeTickGapMaxMs = qMax(m_loopProbeTickGapMaxMs, gapMs);
        ++m_loopProbeTickGapSamples;
    }
    m_loopProbeLastTickMs = nowTickMs;

    ++m_loopProbeTicks;
    if (controlAllowed) {
        ++m_loopProbeControlAllowed;
    }
    if (advanced) {
        ++m_loopProbeAdvanced;
    }
    if (staleOverlayCallback) {
        ++m_loopProbeStaleOverlay;
    }
    if (staleControlImage) {
        ++m_loopProbeStaleImage;
    }
    if (noTarget) {
        ++m_loopProbeNoTarget;
    }
    if (overlayAgeMs >= 0) {
        m_loopProbeOverlayAgeMaxMs = qMax(m_loopProbeOverlayAgeMaxMs, overlayAgeMs);
    }

    if (m_loopProbeClock.elapsed() < 1000) {
        return;
    }

    const double tickGapAvgMs = m_loopProbeTickGapSamples > 0
        ? m_loopProbeTickGapTotalMs / m_loopProbeTickGapSamples
        : 0.0;

    appendTransportProbeLog(QStringLiteral("AI_LOOP_PROBE ticks=%1 controlAllowed=%2 advanced=%3 staleOverlay=%4 staleImage=%5 noTarget=%6 overlayAgeMaxMs=%7 timerActive=%8 aimHeld=%9 tickGapAvgMs=%10 tickGapMaxMs=%11")
                                .arg(m_loopProbeTicks)
                                .arg(m_loopProbeControlAllowed)
                                .arg(m_loopProbeAdvanced)
                                .arg(m_loopProbeStaleOverlay)
                                .arg(m_loopProbeStaleImage)
                                .arg(m_loopProbeNoTarget)
                                .arg(m_loopProbeOverlayAgeMaxMs)
                                .arg(m_touchTimer.isActive() ? 1 : 0)
                                .arg(m_aimHeld ? 1 : 0)
                                .arg(tickGapAvgMs, 0, 'f', 2)
                                .arg(m_loopProbeTickGapMaxMs, 0, 'f', 2));

    m_loopProbeClock.restart();
    m_loopProbeTicks = 0;
    m_loopProbeControlAllowed = 0;
    m_loopProbeAdvanced = 0;
    m_loopProbeStaleOverlay = 0;
    m_loopProbeStaleImage = 0;
    m_loopProbeNoTarget = 0;
    m_loopProbeOverlayAgeMaxMs = 0;
    m_loopProbeTickGapSamples = 0;
    m_loopProbeTickGapTotalMs = 0.0;
    m_loopProbeTickGapMaxMs = 0.0;
}

void AiAimControlLoop::logState(const AiOverlayState &state,
                                const QString &event,
                                const QPointF &commandNorm,
                                bool force) const
{
    if (!m_logCallback) {
        return;
    }

    if (!force) {
        const bool hasControlState = state.control.visible
            || state.control.controlEnabled
            || state.control.hasTarget;
        if (!hasControlState && event.isEmpty()) {
            return;
        }
        if (!m_logCallbackThrottleClock.isValid()) {
            m_logCallbackThrottleClock.start();
        }
        const qint64 nowMs = m_logCallbackThrottleClock.elapsed();
        const qint64 intervalMs = state.control.hasTarget ? 50 : 250;
        if (m_lastLogCallbackMs >= 0 && nowMs - m_lastLogCallbackMs < intervalMs) {
            return;
        }
        m_lastLogCallbackMs = nowMs;
    }

    m_logCallback(state, event, commandNorm, force);
}
