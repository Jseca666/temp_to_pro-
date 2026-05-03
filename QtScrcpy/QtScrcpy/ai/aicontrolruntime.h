#ifndef AICONTROLRUNTIME_H
#define AICONTROLRUNTIME_H

#include <QString>
#include <QStringList>
#include <QVector>

#include "aicontrolsettings.h"
#include "aidetectiontypes.h"
#include "aitargetselector.h"

class AiControlRuntime
{
public:
    struct Settings
    {
        bool controlEnabled = false;
        bool dryRun = true;
        QString targetPriority;
        qreal filterResponseScale = AiControlSettings::kAiFilterDefaultResponseScale;
        qreal predictionLeadScale = AiControlSettings::kAiPredictionDefaultLeadScale;
        int lostPredictionFrames = AiControlSettings::kAiPredictionMaxLostFrames;
        bool rawObservation = AiControlSettings::kAiFilterDefaultRawObservation;
    };

    AiControlRuntime();

    void setSettings(const Settings &settings);
    void reset();
    void resetControlMotion();
    AiOverlayState updateOverlayState(const AiOverlayState &state);
    AiControlDryRunState advanceControlTick(const AiControlDryRunState &control);

private:
    typedef AiTargetSelector::Candidate Candidate;

    struct PredictionPreview
    {
        QPointF errorPx;
        QPointF observedErrorPx;
        QPointF estimatedErrorPx;
        QPointF estimatedVelocityPxS;
        qreal observationJitterPx = 0.0;
        qreal observationBlend = 1.0;
        bool observationDamped = false;
        qreal residualNormPx = 0.0;
        qreal alpha = 0.0;
        qreal beta = 0.0;
    };

    struct ObservationPreview
    {
        QPointF rawErrorPx;
        QPointF observedErrorPx;
        QPointF aimPoint = QPointF(0.5, 0.5);
        QRectF targetRect;
        qreal jitterPx = 0.0;
        qreal blend = 1.0;
        bool damped = false;
    };

    struct OverlayTiming
    {
        qint64 nowNs = 0;
        qint64 frameNs = 0;
        qint64 outputNs = 0;
        qreal aiLatencyS = 0.012;
        qreal imageAgeS = 0.012;
        qreal outputAgeS = 0.0;
        qreal measurementDtS = 1.0 / 90.0;
    };

    QStringList normalizedPriority() const;
    Candidate selectTarget(const AiOverlayState &state, const QStringList &priority) const;
    ObservationPreview updateObservationPreview(const Candidate &candidate,
                                                const AiOverlayState &state,
                                                bool sameLockTarget);
    PredictionPreview updatePredictionPreview(const Candidate &candidate,
                                              const AiOverlayState &state,
                                              const ObservationPreview &observation);
    PredictionPreview updatePredictedLostPreview(const AiOverlayState &state);
    void applyPredictionToControl(AiControlDryRunState *control, const PredictionPreview &prediction) const;
    void applyTuningToControl(AiControlDryRunState *control) const;
    void resetPredictionPreview();
    bool isSameLockTarget(const Candidate &candidate) const;
    bool isSameOutputTarget(const AiControlDryRunState &control) const;
    void markOutputTarget(AiControlDryRunState *control);
    void markNoOutputTarget(AiControlDryRunState *control);
    OverlayTiming resolveOverlayTiming(const AiOverlayState &state) const;
    qreal estimatorDtFor(qint64 frameNs) const;

private:
    Settings m_settings;
    QRectF m_lockedRect;
    QPointF m_lockedAimPoint = QPointF(0.5, 0.5);
    QString m_lockedLabel;
    int m_lockedClassId = -1;
    int m_lockedTrackId = -1;
    float m_lockedConfidence = 0.0f;
    int m_lockedAge = 0;
    int m_lostFrames = 0;
    qint64 m_lockedMissingSinceMs = 0;
    quint64 m_targetEpoch = 0;
    bool m_lastOutputHadTarget = false;
    QString m_lastOutputTargetLabel;
    int m_lastOutputTargetClassId = -1;
    int m_lastOutputTargetTrackId = -1;

    bool m_estimatorReady = false;
    bool m_predictionReady = false;
    bool m_observationReady = false;
    qint64 m_controlLastNs = 0;
    qint64 m_lastControlStepStartNs = 0;
    qint64 m_lastControlStepEndNs = 0;
    qint64 m_lastEstimatorFrameNs = 0;
    qint64 m_lastEstimatorUpdateNs = 0;
    QPointF m_filterErrorPx;
    QPointF m_filterVelocityPxS;
    QPointF m_observedErrorPx;
    qreal m_lastObservationJitterPx = 0.0;
    qreal m_lastObservationBlend = 1.0;
    bool m_lastObservationDamped = false;
    qreal m_lastControlDtS = 0.0;
    qreal m_lastAiLatencyS = 0.012;
    qreal m_lastImageAgeS = 0.012;
    qreal m_lastOutputAgeS = 0.0;
    qreal m_lastMeasurementDtS = 1.0 / 90.0;
    QPointF m_estimatedErrorPx;
    QPointF m_estimatedVelocityPxS;
    QPointF m_estimatedAccelPxS2;
};

#endif // AICONTROLRUNTIME_H
