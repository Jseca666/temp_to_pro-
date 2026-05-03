#ifndef AICONTROLSETTINGS_H
#define AICONTROLSETTINGS_H

#include <QString>
#include <QStringList>
#include <Qt>
#include <QtGlobal>

#include <limits>

namespace AiControlSettings {

inline constexpr qreal kAiTouchDefaultSampleHz = 336.0;
inline constexpr qreal kAiTouchMinSampleHz = 288.0;
inline constexpr qreal kAiTouchMaxSampleHz = 480.0;
inline constexpr qreal kAiTouchReferenceSampleHz = 30.0;
inline constexpr qreal kAiTouchBaseNormPerPx = 0.000075;
inline constexpr qreal kAiTouchDefaultGain = 0.68;
inline constexpr qreal kAiTouchDefaultVerticalGain = 1.05;
inline constexpr qreal kAiTouchDefaultIntegralGain = 0.0;
inline constexpr qreal kAiTouchDefaultDerivativeGain = 0.32;
inline constexpr qreal kAiTouchDefaultDeadzonePx = 10.0;
inline constexpr qreal kAiTouchPidUiSpinMaximum = std::numeric_limits<qreal>::max();
inline constexpr qreal kAiTouchDeadzoneUiSpinMaximum = std::numeric_limits<qreal>::max();
inline constexpr qreal kAiTouchDefaultVelocityLead = 0.0; // legacy persisted key, no longer used by PID output
inline constexpr qreal kAiTouchDefaultMaxStepScale = 1.0; // legacy persisted key, no longer used by PID output
inline constexpr qint64 kAiTouchFreshStateTimeoutMs = 120;
inline constexpr qreal kAiTouchScreenToTouchSign = 1.0;
inline constexpr qint64 kAiControlVisualEffectDelayMs = 16;
inline constexpr int kAiCalibrationStepsPerDirection = 4;
inline constexpr int kAiCalibrationDirectionCount = 4;
inline constexpr int kAiCalibrationCycleCount = 3;
inline constexpr qreal kAiCalibrationMinConfidence = 0.70;
inline constexpr qreal kAiCalibrationMinDeltaPx = 7.5;
inline constexpr qreal kAiCalibrationMaxDeltaPx = 150.0;
inline constexpr qreal kAiCalibrationMinResponsePxPerNorm = 350.0;
inline constexpr qreal kAiCalibrationMaxResponsePxPerNorm = 8500.0;
inline constexpr qreal kAiCalibrationMaxAimShiftPx = 180.0;
inline constexpr qreal kAiCalibrationMaxFilterResidualPx = 70.0;
inline constexpr qreal kAiCalibrationMaxPreSpeedPxS = 900.0;
inline constexpr qint64 kAiTargetRetargetMissingGraceMs = 50;
inline constexpr qint64 kAiTimingHistoryRetentionMs = 60000;
inline constexpr int kAiPredictionMaxLostFrames = 4;
inline constexpr qreal kAiPredictionMaxSpeedPxS = 6000.0;
inline constexpr qreal kAiFilterDefaultResponseScale = 1.0;
inline constexpr qreal kAiFilterMinResponseScale = 0.25;
inline constexpr qreal kAiFilterMaxResponseScale = 1.80;
inline constexpr qreal kAiPredictionDefaultLeadScale = 1.0;
inline constexpr qreal kAiPredictionMinLeadScale = 0.0;
inline constexpr qreal kAiPredictionMaxLeadScale = 1.50;
inline constexpr bool kAiFilterDefaultRawObservation = false;

QString defaultAiTargetPriority();
QStringList defaultAiTargetPriorityLabels();
QStringList normalizeAiTargetPriorityLabels(const QString &rawText);
QString normalizeAiTargetPriority(const QString &rawText);
QString aiPriorityDisplayText(const QString &label);

QString normalizeAiAimTriggerKey(const QString &rawText);
Qt::MouseButtons aiAimTriggerMouseButtons(const QString &triggerKey);
Qt::MouseButton aiAimTriggerMouseButton(const QString &triggerKey);
int aiAimTriggerKeyboardKey(const QString &triggerKey);

int aiTouchTimerIntervalMs(int phase);

} // namespace AiControlSettings

#endif // AICONTROLSETTINGS_H
