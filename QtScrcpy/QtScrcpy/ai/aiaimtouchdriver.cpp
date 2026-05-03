#include "aiaimtouchdriver.h"

#include "aicontrolsettings.h"

#include <QtGlobal>
#include <QtMath>

namespace {

qreal pointLength(const QPointF &point)
{
    return qSqrt(point.x() * point.x() + point.y() * point.y());
}

bool finitePoint(const QPointF &point)
{
    return qIsFinite(point.x()) && qIsFinite(point.y());
}

bool responseMatrixUsable(const AiAimTouchDriver::Tuning &tuning, qreal *detOut)
{
    if (!tuning.responseMatrixReady
        || !finitePoint(tuning.responseColX)
        || !finitePoint(tuning.responseColY)) {
        if (detOut) {
            *detOut = 0.0;
        }
        return false;
    }

    const QPointF colX = tuning.responseColX;
    const QPointF colY = tuning.responseColY;
    const qreal det = colX.x() * colY.y() - colY.x() * colX.y();
    if (detOut) {
        *detOut = det;
    }

    const qreal crossX = qAbs(colX.y()) / qMax<qreal>(1.0, qAbs(colX.x()));
    const qreal crossY = qAbs(colY.x()) / qMax<qreal>(1.0, qAbs(colY.y()));
    return colX.x() > 350.0
        && colY.y() > 350.0
        && det > 120000.0
        && crossX < 1.20
        && crossY < 1.20;
}

QPointF mapScreenStepPxToTouchNorm(const QPointF &screenStepPx,
                                   const AiAimTouchDriver::Tuning &tuning,
                                   bool *matrixApplied,
                                   qreal *detOut)
{
    qreal det = 0.0;
    if (responseMatrixUsable(tuning, &det)) {
        if (matrixApplied) {
            *matrixApplied = true;
        }
        if (detOut) {
            *detOut = det;
        }

        // B maps touch-normalized delta to screen-error closing pixels. The
        // inverse converts our desired screen correction into a real touch step.
        const QPointF colX = tuning.responseColX;
        const QPointF colY = tuning.responseColY;
        return QPointF((colY.y() * screenStepPx.x() - colY.x() * screenStepPx.y()) / det,
                       (-colX.y() * screenStepPx.x() + colX.x() * screenStepPx.y()) / det);
    }

    if (matrixApplied) {
        *matrixApplied = false;
    }
    if (detOut) {
        *detOut = det;
    }
    return screenStepPx
        * (AiControlSettings::kAiTouchBaseNormPerPx * AiControlSettings::kAiTouchScreenToTouchSign);
}

QPointF mapTouchNormToScreenStepPx(const QPointF &touchStepNorm,
                                   const AiAimTouchDriver::Tuning &tuning)
{
    if (responseMatrixUsable(tuning, nullptr)) {
        const QPointF colX = tuning.responseColX;
        const QPointF colY = tuning.responseColY;
        return QPointF(colX.x() * touchStepNorm.x() + colY.x() * touchStepNorm.y(),
                       colX.y() * touchStepNorm.x() + colY.y() * touchStepNorm.y());
    }

    const qreal scale = AiControlSettings::kAiTouchBaseNormPerPx
        * AiControlSettings::kAiTouchScreenToTouchSign;
    if (qAbs(scale) < 1e-9) {
        return QPointF();
    }
    return touchStepNorm / scale;
}

} // namespace

AiAimTouchDriver::Snapshot AiAimTouchDriver::snapshot() const
{
    Snapshot snap;
    snap.active = m_active;
    snap.normPos = m_lastNormPos;
    snap.lastStepNorm = m_lastStepNorm;
    snap.lastEstimateMismatch = m_lastEstimateMismatch;
    snap.lastRequestedIntervalMs = m_lastRequestedIntervalMs;
    snap.lastDtMs = m_lastDtMs;
    snap.integralErrorPxS = m_integralErrorPxS;
    snap.derivativeErrorPxS = m_derivativeErrorPxS;
    snap.lastFrameSize = m_lastFrameSize;
    snap.responseMatrixApplied = m_responseMatrixApplied;
    snap.responseMatrixDet = m_responseMatrixDet;
    snap.lastAppliedStepScale = m_lastAppliedStepScale;
    snap.lastAppliedScreenStepPx = m_lastAppliedScreenStepPx;
    snap.lastBoundaryClamped = m_lastBoundaryClamped;
    snap.lastOutputSuppressed = m_lastOutputSuppressed;
    snap.sidecar = m_sidecarState;
    return snap;
}

int AiAimTouchDriver::prepareTimerInterval()
{
    const int intervalMs = AiControlSettings::aiTouchTimerIntervalMs(m_timerPhase);
    m_lastRequestedIntervalMs = intervalMs;
    return intervalMs;
}

int AiAimTouchDriver::advanceTimerInterval()
{
    ++m_timerPhase;
    return prepareTimerInterval();
}

void AiAimTouchDriver::resetTimerCadence()
{
    m_lastNs = 0;
    m_timerPhase = 0;
    m_lastDtMs = 0.0;
    m_lastRequestedIntervalMs = 0;
}

void AiAimTouchDriver::setSidecarState(const qsc::AiAimTouchSidecarState &state)
{
    m_sidecarState = state;
}

void AiAimTouchDriver::clearOutputStep()
{
    m_lastStepNorm = QPointF();
    m_lastEstimateMismatch = false;
    m_lastAppliedStepScale = 0.0;
    m_lastAppliedScreenStepPx = QPointF();
    m_lastBoundaryClamped = false;
    m_lastOutputSuppressed = true;
}

void AiAimTouchDriver::resetPidState()
{
    m_integralErrorPxS = QPointF();
    m_derivativeErrorPxS = QPointF();
    m_pidReady = false;
    m_lastErrorPx = QPointF();
}

void AiAimTouchDriver::clearStaleFrameStep()
{
    clearOutputStep();
    resetPidState();
}

void AiAimTouchDriver::clearEstimateMismatch()
{
    m_lastEstimateMismatch = false;
}

qreal AiAimTouchDriver::nextDtSeconds()
{
    if (!m_clock.isValid()) {
        m_clock.start();
    }

    const qint64 nowNs = m_clock.nsecsElapsed();
    qreal dt = 1.0 / AiControlSettings::kAiTouchDefaultSampleHz;
    if (m_lastNs > 0 && nowNs > m_lastNs) {
        dt = qBound<qreal>(1.0 / AiControlSettings::kAiTouchMaxSampleHz,
                           static_cast<qreal>(nowNs - m_lastNs) / 1000000000.0,
                           1.0 / AiControlSettings::kAiTouchMinSampleHz);
    }
    m_lastNs = nowNs;
    m_lastDtMs = dt * 1000.0;
    return dt;
}

AiAimTouchDriver::StepResult AiAimTouchDriver::advance(const AiControlDryRunState &control,
                                                       const QSize &frameSize,
                                                       const AimArea &area,
                                                       const Tuning &tuning)
{
    StepResult result;
    m_responseMatrixApplied = false;
    m_responseMatrixDet = 0.0;
    m_lastAppliedStepScale = 0.0;
    m_lastAppliedScreenStepPx = QPointF();
    m_lastBoundaryClamped = false;
    m_lastOutputSuppressed = false;
    if (!frameSize.isValid()) {
        return result;
    }
    if (!control.hasTarget) {
        clearOutputStep();
        result.outputSuppressed = true;
        return result;
    }

    const qreal dt = nextDtSeconds();
    const qreal cadenceScale = qBound<qreal>(1.0 / AiControlSettings::kAiTouchMaxSampleHz * AiControlSettings::kAiTouchReferenceSampleHz,
                                             dt * AiControlSettings::kAiTouchReferenceSampleHz,
                                             1.0 / AiControlSettings::kAiTouchMinSampleHz * AiControlSettings::kAiTouchReferenceSampleHz);

    const QPointF rawErrorPx = control.errorPx;
    const qreal rawErrorNormPx = pointLength(rawErrorPx);
    const QPointF filteredErrorPx = control.filteredErrorPx;
    const qreal filteredErrorNormPx = pointLength(filteredErrorPx);
    QPointF errorPx = finitePoint(filteredErrorPx) && filteredErrorNormPx > 1e-3
        ? filteredErrorPx
        : rawErrorPx;
    const QPointF estimateDeltaPx = filteredErrorPx - rawErrorPx;
    const qreal estimateDeltaNormPx = pointLength(estimateDeltaPx);
    const qreal rawEstimateDot = rawErrorPx.x() * filteredErrorPx.x() + rawErrorPx.y() * filteredErrorPx.y();
    const bool estimateOpposesRaw = rawErrorNormPx > 80.0
        && filteredErrorNormPx > 80.0
        && rawEstimateDot < 0.0;
    const bool estimateDivergedFromRaw = rawErrorNormPx > 60.0
        && estimateDeltaNormPx > qMax<qreal>(140.0, rawErrorNormPx * 0.65);
    m_lastEstimateMismatch = estimateOpposesRaw || estimateDivergedFromRaw;
    const qreal errorNormPx = pointLength(errorPx);
    const bool targetContextChanged = !m_hasTargetEpoch
        || m_lastTargetEpoch != control.targetEpoch;
    if (targetContextChanged) {
        resetPidState();
    }
    const qreal deadzonePx = qMax<qreal>(0.0, tuning.deadzonePx);
    const qreal touchGain = qMax<qreal>(0.40, tuning.touchGain);
    const qreal verticalErrorGain = qMax<qreal>(0.50, tuning.verticalGain);
    const qreal integralGain = qMax<qreal>(0.0, tuning.integralGain);
    const qreal derivativeGain = qMax<qreal>(0.0, tuning.derivativeGain);
    const qreal maxControlErrorPx = qSqrt(static_cast<qreal>(frameSize.width()) * frameSize.width()
                                          + static_cast<qreal>(frameSize.height()) * frameSize.height());
    const qreal maxAcquireErrorPx = maxControlErrorPx;
    if (errorNormPx > maxControlErrorPx || (!m_active && errorNormPx > maxAcquireErrorPx)) {
        m_lastErrorPx = errorPx;
        return result;
    }

    const bool calibratedClosedLoop = responseMatrixUsable(tuning, nullptr);
    QPointF stepPx;
    if (calibratedClosedLoop) {
        QPointF pidErrorPx = errorPx;
        pidErrorPx.setY(pidErrorPx.y() * verticalErrorGain);
        if (pointLength(pidErrorPx) <= deadzonePx) {
            pidErrorPx = QPointF();
            m_integralErrorPxS *= 0.82;
        } else {
            m_integralErrorPxS += pidErrorPx * dt;
        }

        QPointF measuredDerivativePxS;
        if (m_pidReady && dt > 1e-5) {
            QPointF lastPidErrorPx = m_lastErrorPx;
            lastPidErrorPx.setY(lastPidErrorPx.y() * verticalErrorGain);
            measuredDerivativePxS = (pidErrorPx - lastPidErrorPx) / dt;
            m_derivativeErrorPxS = measuredDerivativePxS;
        } else {
            m_derivativeErrorPxS = QPointF();
            m_pidReady = true;
        }

        const qreal pGainS = 5.4 * touchGain;
        const qreal iGainS2 = 1.15 * integralGain;
        const qreal dGain = 0.055 * derivativeGain;
        QPointF desiredVelocityPxS =
            pidErrorPx * pGainS
            + m_integralErrorPxS * iGainS2
            + m_derivativeErrorPxS * dGain;
        stepPx = desiredVelocityPxS * dt;
    } else {
        qreal pFraction = qBound<qreal>(0.06, 0.10 + errorNormPx / 3600.0, 0.24);
        if (errorNormPx < deadzonePx) {
            pFraction = 0.0;
        }
        stepPx = errorPx * (pFraction * touchGain * cadenceScale * 0.25);
        stepPx.setY(stepPx.y() * verticalErrorGain);
    }

    bool responseMatrixApplied = false;
    qreal responseMatrixDet = 0.0;
    QPointF stepNorm = mapScreenStepPxToTouchNorm(stepPx, tuning, &responseMatrixApplied, &responseMatrixDet);
    m_responseMatrixApplied = responseMatrixApplied;
    m_responseMatrixDet = responseMatrixDet;
    qreal stepNormLen = pointLength(stepNorm);
    const QPointF requestedStepNorm = stepNorm;
    if (!m_active && stepNormLen < 1e-6) {
        m_lastStepNorm = QPointF();
        m_lastAppliedStepScale = 0.0;
        m_lastOutputSuppressed = true;
        result.outputSuppressed = true;
        result.brakeControlState = false;
        m_lastErrorPx = errorPx;
        return result;
    }

    const qreal minX = qBound<qreal>(0.0, area.anchor.x() - area.halfWidth, 1.0);
    const qreal maxX = qBound<qreal>(minX, area.anchor.x() + area.halfWidth, 1.0);
    const qreal minY = qBound<qreal>(0.0, area.anchor.y() - area.halfHeight, 1.0);
    const qreal maxY = qBound<qreal>(minY, area.anchor.y() + area.halfHeight, 1.0);
    const QPointF strokeAnchorNorm(qBound<qreal>(minX, area.anchor.x(), maxX),
                                   qBound<qreal>(minY, area.anchor.y(), maxY));

    if (!m_active) {
        m_active = true;
        m_lastNormPos = strokeAnchorNorm;
        m_lastFrameSize = frameSize;
    }
    m_lastTargetTrackId = control.targetTrackId;
    m_lastTargetClassId = control.targetClassId;
    m_lastTargetLabel = control.targetLabel;
    m_lastTargetEpoch = control.targetEpoch;
    m_hasTargetEpoch = true;

    result.viewDeltaNorm = requestedStepNorm;
    result.hasViewDelta = stepNormLen >= 1e-9;
    result.appliedStepScale = result.hasViewDelta ? 1.0 : 0.0;
    result.appliedScreenStepPx = mapTouchNormToScreenStepPx(requestedStepNorm, tuning);
    result.boundaryClamped = false;
    result.brakeControlState = false;
    m_lastStepNorm = requestedStepNorm;
    m_lastAppliedStepScale = result.appliedStepScale;
    m_lastAppliedScreenStepPx = result.appliedScreenStepPx;
    m_lastBoundaryClamped = false;
    m_lastErrorPx = errorPx;
    m_lastNormPos = strokeAnchorNorm;
    m_lastFrameSize = frameSize;
    return result;
}

AiAimTouchDriver::StepResult AiAimTouchDriver::release(const QSize &fallbackFrameSize)
{
    StepResult result;
    Q_UNUSED(fallbackFrameSize);
    reset();
    return result;
}

void AiAimTouchDriver::reset()
{
    m_active = false;
    m_lastErrorPx = QPointF();
    m_lastStepNorm = QPointF();
    m_lastEstimateMismatch = false;
    m_staleHoldLogged = false;
    m_lastNs = 0;
    m_lastTargetLabel.clear();
    m_lastTargetClassId = -1;
    m_lastTargetTrackId = -1;
    m_lastTargetEpoch = 0;
    m_hasTargetEpoch = false;
    m_integralErrorPxS = QPointF();
    m_derivativeErrorPxS = QPointF();
    m_pidReady = false;
    m_responseMatrixApplied = false;
    m_responseMatrixDet = 0.0;
    m_lastAppliedStepScale = 0.0;
    m_lastAppliedScreenStepPx = QPointF();
    m_lastBoundaryClamped = false;
    m_lastOutputSuppressed = false;
    m_sidecarState = qsc::AiAimTouchSidecarState();
}
