#include "aicontrolruntime.h"

#include <chrono>

#include <QtMath>
#include <QtGlobal>

namespace {

qreal pointNorm(const QPointF &point)
{
    return qSqrt(point.x() * point.x() + point.y() * point.y());
}

constexpr qint64 kNsPerSecond = 1000000000LL;
constexpr qint64 kNsPerMs = 1000000LL;

qint64 monotonicNowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

qreal nsToSeconds(qint64 ns)
{
    return static_cast<qreal>(ns) / static_cast<qreal>(kNsPerSecond);
}

qint64 secondsToNs(qreal seconds)
{
    return static_cast<qint64>(qRound64(seconds * static_cast<qreal>(kNsPerSecond)));
}

qreal softDeadband(qreal value, qreal deadband)
{
    return qAbs(value) < deadband ? value * 0.2 : value;
}

QPointF clampVectorNorm(const QPointF &value, qreal maxNorm)
{
    const qreal norm = pointNorm(value);
    if (norm <= maxNorm || norm <= 1e-6) {
        return value;
    }
    return value * (maxNorm / norm);
}

qreal targetSizeProxyPx(const QRectF &rect, const QSize &frameSize)
{
    const qreal widthPx = qMax<qreal>(1.0, rect.width() * qMax(1, frameSize.width()));
    const qreal heightPx = qMax<qreal>(1.0, rect.height() * qMax(1, frameSize.height()));
    return qMax(heightPx, qSqrt(widthPx * heightPx));
}

qreal boundedFilterResponseScale(qreal value)
{
    return qBound<qreal>(AiControlSettings::kAiFilterMinResponseScale,
                         value,
                         AiControlSettings::kAiFilterMaxResponseScale);
}

qreal boundedPredictionLeadScale(qreal value)
{
    return qBound<qreal>(AiControlSettings::kAiPredictionMinLeadScale,
                         value,
                         AiControlSettings::kAiPredictionMaxLeadScale);
}

int boundedLostPredictionFrames(int value)
{
    return qBound(0, value, AiControlSettings::kAiPredictionMaxLostFrames);
}

} // namespace

AiControlRuntime::AiControlRuntime()
{
}

void AiControlRuntime::setSettings(const Settings &settings)
{
    Settings normalized = settings;
    normalized.filterResponseScale = boundedFilterResponseScale(settings.filterResponseScale);
    normalized.predictionLeadScale = boundedPredictionLeadScale(settings.predictionLeadScale);
    normalized.lostPredictionFrames = boundedLostPredictionFrames(settings.lostPredictionFrames);

    const bool filterTuningChanged =
        qAbs(m_settings.filterResponseScale - normalized.filterResponseScale) > 0.0001
        || qAbs(m_settings.predictionLeadScale - normalized.predictionLeadScale) > 0.0001
        || m_settings.lostPredictionFrames != normalized.lostPredictionFrames
        || m_settings.rawObservation != normalized.rawObservation;

    m_settings = normalized;
    if (!m_settings.controlEnabled) {
        reset();
    } else if (filterTuningChanged) {
        resetPredictionPreview();
    }
}

void AiControlRuntime::reset()
{
    m_lockedRect = QRectF();
    m_lockedAimPoint = QPointF(0.5, 0.5);
    m_lockedLabel.clear();
    m_lockedClassId = -1;
    m_lockedTrackId = -1;
    m_lockedConfidence = 0.0f;
    m_lockedAge = 0;
    m_lostFrames = 0;
    m_lockedMissingSinceMs = 0;
    m_targetEpoch = 0;
    m_lastOutputHadTarget = false;
    m_lastOutputTargetLabel.clear();
    m_lastOutputTargetClassId = -1;
    m_lastOutputTargetTrackId = -1;
    resetPredictionPreview();
}

void AiControlRuntime::resetControlMotion()
{
    m_controlLastNs = 0;
    m_lastControlStepStartNs = 0;
    m_lastControlStepEndNs = 0;
    m_lastControlDtS = 0.0;
}

bool AiControlRuntime::isSameOutputTarget(const AiControlDryRunState &control) const
{
    if (!m_lastOutputHadTarget) {
        return false;
    }
    if (m_lastOutputTargetTrackId >= 0 && control.targetTrackId >= 0) {
        return m_lastOutputTargetTrackId == control.targetTrackId;
    }
    return m_lastOutputTargetClassId == control.targetClassId
        && m_lastOutputTargetLabel == control.targetLabel;
}

void AiControlRuntime::markOutputTarget(AiControlDryRunState *control)
{
    if (!control || !control->hasTarget) {
        return;
    }

    const bool reacquired = !m_lastOutputHadTarget;
    const bool changed = !isSameOutputTarget(*control);
    if (changed) {
        ++m_targetEpoch;
        if (m_targetEpoch == 0) {
            ++m_targetEpoch;
        }
    }

    control->targetEpoch = m_targetEpoch;
    control->targetChanged = changed;
    control->targetReacquired = reacquired;

    m_lastOutputHadTarget = true;
    m_lastOutputTargetLabel = control->targetLabel;
    m_lastOutputTargetClassId = control->targetClassId;
    m_lastOutputTargetTrackId = control->targetTrackId;
}

void AiControlRuntime::markNoOutputTarget(AiControlDryRunState *control)
{
    if (control) {
        control->targetEpoch = m_targetEpoch;
        control->targetChanged = false;
        control->targetReacquired = false;
    }
    m_lastOutputHadTarget = false;
    m_lastOutputTargetLabel.clear();
    m_lastOutputTargetClassId = -1;
    m_lastOutputTargetTrackId = -1;
}

AiOverlayState AiControlRuntime::updateOverlayState(const AiOverlayState &state)
{
    AiOverlayState result = state;
    result.control = AiControlDryRunState();

    if (!m_settings.controlEnabled) {
        reset();
        return result;
    }

    result.control.visible = true;
    result.control.controlEnabled = true;
    result.control.dryRun = m_settings.dryRun;
    result.control.frameCenter = QPointF(0.5, 0.5);
    result.control.frameSequence = state.frameSequence;
    applyTuningToControl(&result.control);

    const QStringList priority = normalizedPriority();
    const Candidate candidate = selectTarget(state, priority);
    const QString modeText = m_settings.dryRun ? QStringLiteral("AI dry-run") : QStringLiteral("AI touch");
    if (candidate.index < 0) {
        const qint64 nowMs = monotonicNowNs() / kNsPerMs;
        if (!m_lockedLabel.isEmpty() && m_lockedMissingSinceMs <= 0) {
            m_lockedMissingSinceMs = qMax<qint64>(1, nowMs);
        }
        const qreal lockedMissingMs = m_lockedMissingSinceMs > 0
            ? qMax<qreal>(0.0, nowMs - m_lockedMissingSinceMs)
            : 0.0;
        ++m_lostFrames;
        const int lostPredictionFrames = boundedLostPredictionFrames(m_settings.lostPredictionFrames);
        const bool canPredict = m_lostFrames <= lostPredictionFrames
            && lostPredictionFrames > 0
            && !m_settings.rawObservation
            && boundedPredictionLeadScale(m_settings.predictionLeadScale) > 0.0
            && m_estimatorReady
            && m_predictionReady
            && !m_lockedLabel.isEmpty()
            && m_lockedRect.isValid()
            && state.frameSize.isValid();
        if (canPredict) {
            const PredictionPreview prediction = updatePredictedLostPreview(state);
            const qreal predictedSpeedPxS = pointNorm(prediction.estimatedVelocityPxS);
            const QSize frameSize = state.frameSize;
            const qreal frameWidth = qMax(1, frameSize.width());
            const qreal frameHeight = qMax(1, frameSize.height());
            QPointF predictedAim(0.5 + prediction.estimatedErrorPx.x() / frameWidth,
                                 0.5 + prediction.estimatedErrorPx.y() / frameHeight);
            const bool aimCloseToFrame = predictedAim.x() >= -0.04 && predictedAim.x() <= 1.04
                && predictedAim.y() >= -0.04 && predictedAim.y() <= 1.04;
            if (aimCloseToFrame && predictedSpeedPxS <= AiControlSettings::kAiPredictionMaxSpeedPxS) {
                predictedAim.setX(qBound<qreal>(0.0, predictedAim.x(), 1.0));
                predictedAim.setY(qBound<qreal>(0.0, predictedAim.y(), 1.0));
                QRectF predictedRect = m_lockedRect.translated(predictedAim - m_lockedAimPoint);
                if (predictedRect.left() < 0.0) {
                    predictedRect.moveLeft(0.0);
                }
                if (predictedRect.top() < 0.0) {
                    predictedRect.moveTop(0.0);
                }
                if (predictedRect.right() > 1.0) {
                    predictedRect.moveRight(1.0);
                }
                if (predictedRect.bottom() > 1.0) {
                    predictedRect.moveBottom(1.0);
                }
                m_lockedAimPoint = predictedAim;
                m_lockedRect = predictedRect;

                const qreal confidenceFade = qBound<qreal>(0.0, 1.0 - 0.18 * m_lostFrames, 1.0);
                result.control.hasTarget = true;
                result.control.predictedTarget = true;
                result.control.targetRect = predictedRect;
                result.control.aimPoint = predictedAim;
                result.control.error = predictedAim - result.control.frameCenter;
                result.control.errorPx = prediction.estimatedErrorPx;
                result.control.targetLabel = m_lockedLabel;
                result.control.targetClassId = m_lockedClassId;
                result.control.targetTrackId = m_lockedTrackId;
                result.control.targetConfidence = static_cast<float>(m_lockedConfidence * confidenceFade);
                result.control.targetScore = 0.0f;
                result.control.lockedAge = m_lockedAge;
                result.control.lostFrames = m_lostFrames;
                applyPredictionToControl(&result.control, prediction);
                markOutputTarget(&result.control);
                result.control.statusText =
                    QStringLiteral("%1: predict %2 lost%3 e %4,%5 vo %6,%7")
                        .arg(modeText)
                        .arg(m_lockedLabel)
                        .arg(m_lostFrames)
                        .arg(prediction.estimatedErrorPx.x(), 0, 'f', 0)
                        .arg(prediction.estimatedErrorPx.y(), 0, 'f', 0)
                        .arg(prediction.estimatedVelocityPxS.x() / 1000.0, 0, 'f', 1)
                        .arg(prediction.estimatedVelocityPxS.y() / 1000.0, 0, 'f', 1);
                return result;
            }
        }

        result.control.lostFrames = m_lostFrames;
        result.control.statusText = m_lostFrames <= 6 && !m_lockedLabel.isEmpty()
            ? QStringLiteral("%1: holding last %2 (%3 lost)").arg(modeText).arg(m_lockedLabel).arg(m_lostFrames)
            : QStringLiteral("%1: no target").arg(modeText);
        if (m_lostFrames > 6
            && (m_lockedLabel.isEmpty()
                || lockedMissingMs >= AiControlSettings::kAiTargetRetargetMissingGraceMs)) {
            reset();
        }
        markNoOutputTarget(&result.control);
        return result;
    }

    const bool sameLockTarget = isSameLockTarget(candidate);
    if (sameLockTarget) {
        ++m_lockedAge;
    } else {
        m_lockedAge = 1;
        resetPredictionPreview();
    }
    m_lostFrames = 0;
    m_lockedMissingSinceMs = 0;
    const ObservationPreview observation = updateObservationPreview(candidate, state, sameLockTarget);
    m_lockedRect = observation.targetRect;
    m_lockedAimPoint = observation.aimPoint;
    m_lockedLabel = AiTargetSelector::normalizedLabel(candidate.detection);
    m_lockedClassId = candidate.detection.classId;
    m_lockedTrackId = candidate.detection.trackId;
    m_lockedConfidence = candidate.detection.confidence;

    if (candidate.index >= 0 && candidate.index < result.detections.size()) {
        result.detections[candidate.index].highlighted = true;
    }

    const PredictionPreview prediction = updatePredictionPreview(candidate, state, observation);
    result.control.hasTarget = true;
    result.control.targetRect = observation.targetRect;
    result.control.aimPoint = observation.aimPoint;
    result.control.error = observation.aimPoint - result.control.frameCenter;
    result.control.errorPx = prediction.errorPx;
    result.control.observedErrorPx = prediction.observedErrorPx;
    result.control.targetLabel = m_lockedLabel;
    result.control.targetClassId = m_lockedClassId;
    result.control.targetTrackId = m_lockedTrackId;
    result.control.targetConfidence = candidate.detection.confidence;
    result.control.targetScore = candidate.score;
    result.control.lockedAge = m_lockedAge;
    result.control.lostFrames = m_lostFrames;
    applyPredictionToControl(&result.control, prediction);
    markOutputTarget(&result.control);
    result.control.statusText =
        QStringLiteral("%1: %2 %3% e %4,%5 est %6,%7 vo %8,%9 lock %10")
            .arg(modeText)
            .arg(m_lockedLabel)
            .arg(qRound(candidate.detection.confidence * 100.0f))
            .arg(prediction.errorPx.x(), 0, 'f', 0)
            .arg(prediction.errorPx.y(), 0, 'f', 0)
            .arg(prediction.estimatedErrorPx.x(), 0, 'f', 0)
            .arg(prediction.estimatedErrorPx.y(), 0, 'f', 0)
            .arg(prediction.estimatedVelocityPxS.x() / 1000.0, 0, 'f', 1)
            .arg(prediction.estimatedVelocityPxS.y() / 1000.0, 0, 'f', 1)
            .arg(m_lockedAge);
    return result;
}

AiControlDryRunState AiControlRuntime::advanceControlTick(const AiControlDryRunState &control)
{
    AiControlDryRunState result = control;
    if (!result.controlEnabled || result.dryRun || !result.hasTarget || !m_estimatorReady) {
        m_controlLastNs = 0;
        m_lastControlStepStartNs = 0;
        m_lastControlStepEndNs = 0;
        return result;
    }

    const qint64 previousNs = m_controlLastNs;
    const qint64 nowNs = monotonicNowNs();
    const bool hasPreviousTick = previousNs > 0 && nowNs > previousNs;
    const qreal rawDt = hasPreviousTick ? nsToSeconds(nowNs - previousNs) : 0.0;
    const qreal leadScale = boundedPredictionLeadScale(m_settings.predictionLeadScale);
    const qreal tickLeadScale = leadScale;
    m_controlLastNs = nowNs;
    m_lastControlDtS = hasPreviousTick
        ? qBound<qreal>(1.0 / 480.0, rawDt, 1.0 / 120.0)
        : 1.0 / 336.0;
    m_lastControlStepStartNs = previousNs > 0 && previousNs < nowNs
        ? previousNs
        : nowNs - secondsToNs(m_lastControlDtS);
    m_lastControlStepEndNs = nowNs;

    if (hasPreviousTick && tickLeadScale > 0.0 && !m_settings.rawObservation) {
        m_estimatedErrorPx += m_estimatedVelocityPxS * (m_lastControlDtS * tickLeadScale);
    }

    PredictionPreview prediction;
    prediction.observedErrorPx = m_observedErrorPx;
    prediction.estimatedErrorPx = m_estimatedErrorPx;
    prediction.estimatedVelocityPxS = m_estimatedVelocityPxS;
    prediction.observationJitterPx = m_lastObservationJitterPx;
    prediction.observationBlend = m_lastObservationBlend;
    prediction.observationDamped = m_lastObservationDamped;
    applyPredictionToControl(&result, prediction);
    result.pidPreviewText =
        QStringLiteral("pid tau%1 age%2 dt%3 ef %4,%5 vo %6,%7 ao %8,%9")
            .arg(m_lastAiLatencyS * 1000.0, 0, 'f', 1)
            .arg(m_lastImageAgeS * 1000.0, 0, 'f', 1)
            .arg(m_lastMeasurementDtS * 1000.0, 0, 'f', 1)
            .arg(m_estimatedErrorPx.x(), 0, 'f', 0)
            .arg(m_estimatedErrorPx.y(), 0, 'f', 0)
            .arg(m_estimatedVelocityPxS.x() / 1000.0, 0, 'f', 1)
            .arg(m_estimatedVelocityPxS.y() / 1000.0, 0, 'f', 1)
            .arg(m_estimatedAccelPxS2.x() / 1000.0, 0, 'f', 0)
            .arg(m_estimatedAccelPxS2.y() / 1000.0, 0, 'f', 0);
    return result;
}

void AiControlRuntime::applyPredictionToControl(AiControlDryRunState *control,
                                                const PredictionPreview &prediction) const
{
    if (!control) {
        return;
    }

    applyTuningToControl(control);
    control->observedErrorPx = prediction.observedErrorPx;
    control->filteredErrorPx = prediction.estimatedErrorPx;
    control->estimatedErrorVelocityPxS = prediction.estimatedVelocityPxS;
    control->estimatedErrorAccelPxS2 = m_estimatedAccelPxS2;
    control->observationJitterPx = prediction.observationJitterPx;
    control->observationBlend = prediction.observationBlend;
    control->observationDamped = prediction.observationDamped;
    control->filterResidualPx = prediction.residualNormPx;
    control->filterAlpha = prediction.alpha;
    control->filterBeta = prediction.beta;
    control->aiLatencyMs = m_lastAiLatencyS * 1000.0;
    control->imageAgeMs = m_lastImageAgeS * 1000.0;
    control->measurementDtMs = m_lastMeasurementDtS * 1000.0;
    control->pidPreviewText =
            QStringLiteral("ab tau%1 age%2 dt%3 ef %4,%5 vo %6,%7 ao %8,%9")
            .arg(m_lastAiLatencyS * 1000.0, 0, 'f', 1)
            .arg(m_lastImageAgeS * 1000.0, 0, 'f', 1)
            .arg(m_lastMeasurementDtS * 1000.0, 0, 'f', 1)
            .arg(prediction.estimatedErrorPx.x(), 0, 'f', 0)
            .arg(prediction.estimatedErrorPx.y(), 0, 'f', 0)
            .arg(prediction.estimatedVelocityPxS.x() / 1000.0, 0, 'f', 1)
            .arg(prediction.estimatedVelocityPxS.y() / 1000.0, 0, 'f', 1)
            .arg(m_estimatedAccelPxS2.x() / 1000.0, 0, 'f', 0)
            .arg(m_estimatedAccelPxS2.y() / 1000.0, 0, 'f', 0);
}

void AiControlRuntime::applyTuningToControl(AiControlDryRunState *control) const
{
    if (!control) {
        return;
    }

    control->filterResponseScale = boundedFilterResponseScale(m_settings.filterResponseScale);
    control->predictionLeadScale = boundedPredictionLeadScale(m_settings.predictionLeadScale);
    control->lostPredictionMaxFrames = boundedLostPredictionFrames(m_settings.lostPredictionFrames);
    control->rawObservation = m_settings.rawObservation;
}

QStringList AiControlRuntime::normalizedPriority() const
{
    return AiControlSettings::normalizeAiTargetPriorityLabels(m_settings.targetPriority);
}

AiControlRuntime::Candidate AiControlRuntime::selectTarget(const AiOverlayState &state,
                                                           const QStringList &priority) const
{
    AiTargetSelector::LockState lock;
    lock.rect = m_lockedRect;
    lock.aimPoint = m_lockedAimPoint;
    lock.label = m_lockedLabel;
    lock.classId = m_lockedClassId;
    lock.trackId = m_lockedTrackId;
    lock.age = m_lockedAge;
    lock.missedFrames = m_lostFrames;
    const qint64 nowMs = monotonicNowNs() / kNsPerMs;
    lock.missingMs = m_lockedMissingSinceMs > 0
        ? qMax<qreal>(0.0, nowMs - m_lockedMissingSinceMs)
        : 0.0;
    lock.retargetAfterMissingMs = static_cast<qreal>(AiControlSettings::kAiTargetRetargetMissingGraceMs);
    if (m_estimatorReady && state.frameSize.isValid() && m_lockedRect.isValid()) {
        const qreal frameWidth = qMax(1, state.frameSize.width());
        const qreal frameHeight = qMax(1, state.frameSize.height());
        QPointF predictedAim(0.5 + m_estimatedErrorPx.x() / frameWidth,
                             0.5 + m_estimatedErrorPx.y() / frameHeight);
        predictedAim.setX(qBound<qreal>(0.0, predictedAim.x(), 1.0));
        predictedAim.setY(qBound<qreal>(0.0, predictedAim.y(), 1.0));
        QRectF predictedRect = m_lockedRect.translated(predictedAim - m_lockedAimPoint);
        if (predictedRect.left() < 0.0) {
            predictedRect.moveLeft(0.0);
        }
        if (predictedRect.top() < 0.0) {
            predictedRect.moveTop(0.0);
        }
        if (predictedRect.right() > 1.0) {
            predictedRect.moveRight(1.0);
        }
        if (predictedRect.bottom() > 1.0) {
            predictedRect.moveBottom(1.0);
        }
        lock.aimPoint = predictedAim;
        lock.rect = predictedRect;
    }
    return AiTargetSelector::select(state, priority, lock);
}

AiControlRuntime::OverlayTiming AiControlRuntime::resolveOverlayTiming(const AiOverlayState &state) const
{
    OverlayTiming timing;
    timing.nowNs = monotonicNowNs();

    qreal fallbackLatencyS = state.inferenceMs > 0
        ? static_cast<qreal>(state.inferenceMs) / 1000.0
        : m_lastAiLatencyS;
    fallbackLatencyS = qBound<qreal>(0.008, fallbackLatencyS, 0.014);

    timing.frameNs = state.frameAcceptedNs > 0
        ? state.frameAcceptedNs
        : timing.nowNs - secondsToNs(fallbackLatencyS);
    timing.outputNs = state.inferenceDoneNs > 0
        ? state.inferenceDoneNs
        : timing.frameNs + secondsToNs(fallbackLatencyS);
    if (timing.outputNs < timing.frameNs) {
        timing.outputNs = timing.frameNs;
    }

    const qreal rawLatencyS = timing.outputNs > timing.frameNs
        ? nsToSeconds(timing.outputNs - timing.frameNs)
        : fallbackLatencyS;
    timing.aiLatencyS = qBound<qreal>(0.008, rawLatencyS, 0.014);

    const qreal rawImageAgeS = timing.nowNs > timing.frameNs
        ? nsToSeconds(timing.nowNs - timing.frameNs)
        : timing.aiLatencyS;
    timing.imageAgeS = qBound<qreal>(timing.aiLatencyS, rawImageAgeS, 0.250);
    timing.outputAgeS = timing.nowNs > timing.outputNs
        ? qBound<qreal>(0.0, nsToSeconds(timing.nowNs - timing.outputNs), 0.250)
        : 0.0;
    timing.measurementDtS = estimatorDtFor(timing.frameNs);
    return timing;
}

qreal AiControlRuntime::estimatorDtFor(qint64 frameNs) const
{
    if (m_lastEstimatorFrameNs > 0 && frameNs > m_lastEstimatorFrameNs) {
        return qBound<qreal>(1.0 / 480.0, nsToSeconds(frameNs - m_lastEstimatorFrameNs), 0.160);
    }
    if (m_lastEstimatorUpdateNs > 0) {
        const qint64 nowNs = monotonicNowNs();
        if (nowNs > m_lastEstimatorUpdateNs) {
            return qBound<qreal>(1.0 / 480.0, nsToSeconds(nowNs - m_lastEstimatorUpdateNs), 0.160);
        }
    }
    return 1.0 / 90.0;
}

AiControlRuntime::ObservationPreview AiControlRuntime::updateObservationPreview(const Candidate &candidate,
                                                                                const AiOverlayState &state,
                                                                                bool sameLockTarget)
{
    ObservationPreview preview;
    const QSize frameSize = state.frameSize;
    const int frameWidth = qMax(1, frameSize.width());
    const int frameHeight = qMax(1, frameSize.height());
    preview.rawErrorPx = QPointF(candidate.error.x() * frameWidth,
                                 candidate.error.y() * frameHeight);
    preview.observedErrorPx = preview.rawErrorPx;
    preview.aimPoint = candidate.aimPoint;
    preview.targetRect = candidate.detection.normalizedRect.normalized();

    if (!frameSize.isValid()
        || !sameLockTarget
        || !m_observationReady
        || m_settings.rawObservation) {
        m_observedErrorPx = preview.rawErrorPx;
        preview.observedErrorPx = m_observedErrorPx;
        preview.blend = 1.0;
        preview.damped = false;
        m_observationReady = true;
        m_lastObservationJitterPx = 0.0;
        m_lastObservationBlend = 1.0;
        m_lastObservationDamped = false;
        return preview;
    }

    const QPointF deltaPx = preview.rawErrorPx - m_observedErrorPx;
    m_observedErrorPx = preview.rawErrorPx;
    preview.observedErrorPx = m_observedErrorPx;
    preview.jitterPx = pointNorm(deltaPx);
    preview.blend = 1.0;
    preview.damped = false;

    m_lastObservationJitterPx = preview.jitterPx;
    m_lastObservationBlend = preview.blend;
    m_lastObservationDamped = preview.damped;
    return preview;
}

AiControlRuntime::PredictionPreview AiControlRuntime::updatePredictionPreview(const Candidate &candidate,
                                                                              const AiOverlayState &state,
                                                                              const ObservationPreview &observation)
{
    PredictionPreview preview;
    const QSize &frameSize = state.frameSize;
    const int frameWidth = qMax(1, frameSize.width());
    const int frameHeight = qMax(1, frameSize.height());
    Q_UNUSED(frameWidth)
    Q_UNUSED(frameHeight)
    preview.errorPx = observation.rawErrorPx;
    preview.observedErrorPx = observation.observedErrorPx;
    preview.observationJitterPx = observation.jitterPx;
    preview.observationBlend = observation.blend;
    preview.observationDamped = observation.damped;

    const OverlayTiming timing = resolveOverlayTiming(state);
    const qreal dt = timing.measurementDtS;
    m_lastAiLatencyS = timing.aiLatencyS;
    m_lastImageAgeS = timing.imageAgeS;
    m_lastOutputAgeS = timing.outputAgeS;
    m_lastMeasurementDtS = dt;

    const qreal sizePx = targetSizeProxyPx(candidate.detection.normalizedRect, frameSize);
    const qreal confidence = qBound<qreal>(0.0, candidate.detection.confidence, 1.0);
    const qreal outputAgeS = qBound<qreal>(0.0,
                                           timing.outputAgeS,
                                           AiControlSettings::kAiTouchFreshStateTimeoutMs / 1000.0);
    const qreal leadScale = boundedPredictionLeadScale(m_settings.predictionLeadScale);

    if (!m_estimatorReady) {
        m_filterErrorPx = preview.observedErrorPx;
        m_filterVelocityPxS = QPointF();
        m_estimatorReady = true;
        if (m_settings.rawObservation) {
            preview.alpha = 1.0;
            preview.beta = 0.0;
        }
    } else if (m_settings.rawObservation) {
        m_filterErrorPx = preview.observedErrorPx;
        m_filterVelocityPxS = QPointF();
        m_estimatedAccelPxS2 = QPointF();
        preview.alpha = 1.0;
        preview.beta = 0.0;
    } else {
        const QPointF predictedErrorPx = m_filterErrorPx + m_filterVelocityPxS * dt;
        QPointF residualPx = preview.observedErrorPx - predictedErrorPx;
        residualPx.setX(softDeadband(residualPx.x(), 2.0));
        residualPx.setY(softDeadband(residualPx.y(), 2.0));
        const qreal residualNormPx = pointNorm(residualPx);
        const qreal speedPxS = pointNorm(m_filterVelocityPxS);
        const bool movingFast = residualNormPx > 12.0 || speedPxS > 600.0;
        qreal alpha = movingFast ? 0.75 : 0.35;
        qreal beta = movingFast ? 0.12 : 0.04;
        if (confidence > 0.75) {
            alpha += 0.10;
            beta += 0.03;
        } else if (confidence < 0.45) {
            alpha -= 0.15;
            beta -= 0.03;
        }
        if (sizePx < 36.0 && !movingFast) {
            alpha -= 0.08;
            beta -= 0.015;
        }
        const qreal responseScale = boundedFilterResponseScale(m_settings.filterResponseScale);
        alpha *= responseScale;
        beta *= responseScale;
        alpha = qBound<qreal>(0.20, alpha, 0.90);
        beta = qBound<qreal>(0.01, beta, 0.25);
        const qreal detectionDt = qBound<qreal>(1.0 / 120.0, dt, 0.100);
        const QPointF previousVelocity = m_filterVelocityPxS;
        m_filterErrorPx = predictedErrorPx + residualPx * alpha;
        m_filterVelocityPxS = clampVectorNorm(
            m_filterVelocityPxS + residualPx * (beta / detectionDt),
            AiControlSettings::kAiPredictionMaxSpeedPxS);
        m_estimatedAccelPxS2 = (m_filterVelocityPxS - previousVelocity) / detectionDt;
        preview.residualNormPx = residualNormPx;
        preview.alpha = alpha;
        preview.beta = beta;
    }

    m_lastEstimatorFrameNs = timing.frameNs;
    m_lastEstimatorUpdateNs = timing.nowNs;

    const qreal effectiveLeadScale = leadScale;
    const qreal tauS = m_settings.rawObservation ? 0.0 : timing.aiLatencyS * effectiveLeadScale;
    const qreal currentPhaseS = m_settings.rawObservation ? 0.0 : outputAgeS * effectiveLeadScale;
    const QPointF segmentStartErrorPx = m_filterErrorPx + m_filterVelocityPxS * tauS;
    const QPointF segmentStartVelocityPxS = m_filterVelocityPxS;

    m_estimatedErrorPx = segmentStartErrorPx
        + segmentStartVelocityPxS * currentPhaseS;
    m_estimatedVelocityPxS = segmentStartVelocityPxS;

    preview.estimatedErrorPx = m_estimatedErrorPx;
    preview.estimatedVelocityPxS = m_estimatedVelocityPxS;

    m_predictionReady = true;

    preview.estimatedErrorPx = m_estimatedErrorPx;
    preview.estimatedVelocityPxS = m_estimatedVelocityPxS;
    return preview;
}

AiControlRuntime::PredictionPreview AiControlRuntime::updatePredictedLostPreview(const AiOverlayState &state)
{
    PredictionPreview preview;

    if (!m_estimatorReady || !state.frameSize.isValid()) {
        return preview;
    }

    const OverlayTiming timing = resolveOverlayTiming(state);
    const qreal dt = timing.measurementDtS;
    const qreal leadScale = boundedPredictionLeadScale(m_settings.predictionLeadScale);
    m_lastAiLatencyS = timing.aiLatencyS;
    m_lastImageAgeS = timing.imageAgeS;
    m_lastOutputAgeS = timing.outputAgeS;
    m_lastMeasurementDtS = dt;
    m_filterErrorPx = m_filterErrorPx + m_filterVelocityPxS * (dt * leadScale);
    m_lastEstimatorFrameNs = timing.frameNs;
    m_lastEstimatorUpdateNs = timing.nowNs;

    const qreal fade = qBound<qreal>(0.25, 1.0 - 0.18 * qMax(0, m_lostFrames), 1.0);

    m_estimatedErrorPx = m_filterErrorPx
        + m_filterVelocityPxS * (timing.imageAgeS * leadScale);
    m_estimatedVelocityPxS = m_filterVelocityPxS * fade;
    m_estimatedAccelPxS2 = QPointF();

    preview.errorPx = m_estimatedErrorPx;
    preview.observedErrorPx = m_observedErrorPx;
    preview.estimatedErrorPx = m_estimatedErrorPx;
    preview.estimatedVelocityPxS = m_estimatedVelocityPxS;
    preview.observationJitterPx = m_lastObservationJitterPx;
    preview.observationBlend = m_lastObservationBlend;
    preview.observationDamped = m_lastObservationDamped;
    return preview;
}

void AiControlRuntime::resetPredictionPreview()
{
    m_estimatorReady = false;
    m_predictionReady = false;
    m_observationReady = false;
    m_controlLastNs = 0;
    m_lastControlStepStartNs = 0;
    m_lastControlStepEndNs = 0;
    m_lastEstimatorFrameNs = 0;
    m_lastEstimatorUpdateNs = 0;
    m_filterErrorPx = QPointF();
    m_filterVelocityPxS = QPointF();
    m_observedErrorPx = QPointF();
    m_lastObservationJitterPx = 0.0;
    m_lastObservationBlend = 1.0;
    m_lastObservationDamped = false;
    m_lastControlDtS = 0.0;
    m_lastAiLatencyS = 0.012;
    m_lastImageAgeS = 0.012;
    m_lastOutputAgeS = 0.0;
    m_lastMeasurementDtS = 1.0 / 90.0;
    m_estimatedErrorPx = QPointF();
    m_estimatedVelocityPxS = QPointF();
    m_estimatedAccelPxS2 = QPointF();
}

bool AiControlRuntime::isSameLockTarget(const Candidate &candidate) const
{
    return candidate.index >= 0 && candidate.sameLockTarget;
}
