#ifndef AICALIBRATIONPULSE_H
#define AICALIBRATIONPULSE_H

#include "aidetectiontypes.h"

#include <QPointF>
#include <QSize>
#include <QString>
#include <QVector>

class AiCalibrationPulse
{
public:
    enum class TouchAction
    {
        Down,
        Move,
        Up,
    };

    struct BeginConfig
    {
        QPointF anchorNorm = QPointF(0.76, 0.50);
        qreal halfWidth = 0.14;
        qreal halfHeight = 0.18;
        QSize frameSize;
    };

    struct TouchCommand
    {
        bool valid = false;
        TouchAction action = TouchAction::Move;
        QPointF targetNorm;
        QSize frameSize;
        QString stepName;
        int nextDelayMs = 0;
    };

    struct LogEvent
    {
        QString event;
        QPointF commandNorm = QPointF(-1.0, -1.0);
    };

    struct AdvanceResult
    {
        bool complete = false;
        bool matrixChanged = false;
        TouchCommand command;
        QVector<LogEvent> logs;
    };

    struct Snapshot
    {
        bool active = false;
        bool fingerDown = false;
        QPointF anchorNorm = QPointF(0.76, 0.50);
        QSize frameSize;
        QString matrixText;
        QString quality = QStringLiteral("wait");
        QPointF matrixColX;
        QPointF matrixColY;
        bool matrixReady = false;
    };

    bool active() const { return m_active; }
    bool fingerDown() const { return m_fingerDown; }
    QPointF anchorNorm() const { return m_anchorNorm; }
    QSize frameSize() const { return m_frameSize; }
    QString matrixText() const { return m_matrixText; }
    QString quality() const { return m_quality; }
    bool matrixReady() const { return m_matrixReady; }
    QPointF matrixColX() const { return m_matrixColX; }
    QPointF matrixColY() const { return m_matrixColY; }
    Snapshot snapshot() const;

    void begin(const BeginConfig &config);
    AdvanceResult advance(const AiOverlayState &state);
    TouchCommand abortCommand() const;
    void markPosted(TouchAction action);
    void stop();
    void resetEstimate();
    void setMatrixEstimate(const QString &quality, const QPointF &colX, const QPointF &colY);

    static QString actionText(TouchAction action);

private:
    QPointF stepOffset(int stepIndex) const;
    QString stepName(int stepIndex) const;
    QPointF columnMean(int axis) const;
    qreal columnSpread(int axis, const QPointF &mean) const;
    QPointF calibrationErrorPx(const AiControlDryRunState &control) const;
    qreal filterResidualPx(const AiControlDryRunState &control) const;
    QString sampleRejectReason(const AiOverlayState &state,
                               int direction,
                               const QPointF &deltaErrorPx,
                               const QPointF &responseColumn) const;
    QVector<LogEvent> recordPreSample(const AiOverlayState &state, int direction, const QString &name);
    QVector<LogEvent> recordPostSample(const AiOverlayState &state, int direction, const QString &name, bool *matrixChanged);
    void updateMatrixText();

    bool m_active = false;
    bool m_fingerDown = false;
    int m_stepIndex = 0;
    bool m_preReady = false;
    QPointF m_anchorNorm = QPointF(0.76, 0.50);
    qreal m_pulseNorm = 0.018;
    QSize m_frameSize;
    QPointF m_preErrorPx;
    QPointF m_preRawErrorPx;
    QPointF m_preVelocityPxS;
    qreal m_preFilterResidualPx = 0.0;
    QPointF m_preAimPoint;
    QString m_preTargetLabel;
    int m_preTargetClassId = -1;
    float m_preConfidence = 0.0f;
    QVector<QPointF> m_responses[2];
    int m_rejectedCount[2] = {0, 0};
    QString m_matrixText;
    QString m_quality = QStringLiteral("wait");
    QPointF m_matrixColX;
    QPointF m_matrixColY;
    bool m_matrixReady = false;
};

#endif // AICALIBRATIONPULSE_H
