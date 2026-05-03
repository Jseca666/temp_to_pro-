#ifndef AIAIMTOUCHDRIVER_H
#define AIAIMTOUCHDRIVER_H

#include "aicontrolsettings.h"
#include "aidetectiontypes.h"
#include "../QtScrcpyCore/include/QtScrcpyCoreDef.h"

#include <QElapsedTimer>
#include <QPointF>
#include <QSize>
#include <QString>
#include <QVector>

class AiAimTouchDriver
{
public:
    enum class TouchAction
    {
        Down,
        Move,
        Up,
    };

    struct AimArea
    {
        QPointF anchor = QPointF(0.76, 0.50);
        qreal halfWidth = 0.14;
        qreal halfHeight = 0.18;
    };

    struct Tuning
    {
        qreal deadzonePx = AiControlSettings::kAiTouchDefaultDeadzonePx;
        qreal touchGain = AiControlSettings::kAiTouchDefaultGain;
        qreal verticalGain = AiControlSettings::kAiTouchDefaultVerticalGain;
        qreal integralGain = AiControlSettings::kAiTouchDefaultIntegralGain;
        qreal derivativeGain = AiControlSettings::kAiTouchDefaultDerivativeGain;
        bool responseMatrixReady = false;
        QPointF responseColX;
        QPointF responseColY;
    };

    struct TouchCommand
    {
        TouchAction action = TouchAction::Move;
        QPointF framePoint;
        QSize frameSize;
        float pressure = 1.0f;
    };

    struct StepResult
    {
        QVector<TouchCommand> commands;
        QPointF viewDeltaNorm;
        bool hasViewDelta = false;
        qreal appliedStepScale = 0.0;
        QPointF appliedScreenStepPx;
        bool boundaryClamped = false;
        bool outputSuppressed = false;
        bool brakeControlState = false;
    };

    struct Snapshot
    {
        bool active = false;
        QPointF normPos = QPointF(0.76, 0.50);
        QPointF lastStepNorm;
        bool lastEstimateMismatch = false;
        int lastRequestedIntervalMs = 0;
        qreal lastDtMs = 0.0;
        QPointF integralErrorPxS;
        QPointF derivativeErrorPxS;
        QSize lastFrameSize;
        bool responseMatrixApplied = false;
        qreal responseMatrixDet = 0.0;
        qreal lastAppliedStepScale = 0.0;
        QPointF lastAppliedScreenStepPx;
        bool lastBoundaryClamped = false;
        bool lastOutputSuppressed = false;
        qsc::AiAimTouchSidecarState sidecar;
    };

    bool active() const { return m_active; }
    QSize lastFrameSize() const { return m_lastFrameSize; }
    Snapshot snapshot() const;

    int prepareTimerInterval();
    int advanceTimerInterval();
    void resetTimerCadence();

    bool staleHoldLogged() const { return m_staleHoldLogged; }
    void setStaleHoldLogged(bool logged) { m_staleHoldLogged = logged; }
    void setSidecarState(const qsc::AiAimTouchSidecarState &state);
    void clearOutputStep();
    void clearStaleFrameStep();
    void clearEstimateMismatch();

    StepResult advance(const AiControlDryRunState &control,
                       const QSize &frameSize,
                       const AimArea &area,
                       const Tuning &tuning);
    StepResult release(const QSize &fallbackFrameSize);
    void reset();

private:
    qreal nextDtSeconds();
    void resetPidState();

    bool m_active = false;
    QPointF m_lastNormPos = QPointF(0.76, 0.50);
    QPointF m_lastErrorPx;
    QPointF m_lastStepNorm;
    bool m_lastEstimateMismatch = false;
    QPointF m_integralErrorPxS;
    QPointF m_derivativeErrorPxS;
    QSize m_lastFrameSize;
    QElapsedTimer m_clock;
    qint64 m_lastNs = 0;
    int m_timerPhase = 0;
    int m_lastRequestedIntervalMs = 0;
    qreal m_lastDtMs = 0.0;
    bool m_staleHoldLogged = false;
    bool m_pidReady = false;
    bool m_responseMatrixApplied = false;
    qreal m_responseMatrixDet = 0.0;
    qreal m_lastAppliedStepScale = 0.0;
    QPointF m_lastAppliedScreenStepPx;
    bool m_lastBoundaryClamped = false;
    bool m_lastOutputSuppressed = false;
    qsc::AiAimTouchSidecarState m_sidecarState;
    QString m_lastTargetLabel;
    int m_lastTargetClassId = -1;
    int m_lastTargetTrackId = -1;
    quint64 m_lastTargetEpoch = 0;
    bool m_hasTargetEpoch = false;
};

#endif // AIAIMTOUCHDRIVER_H
