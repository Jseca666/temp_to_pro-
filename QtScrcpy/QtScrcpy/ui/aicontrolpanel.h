#ifndef AICONTROLPANEL_H
#define AICONTROLPANEL_H

#include <QElapsedTimer>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QString>
#include <QWidget>

#include <functional>

#include "../ai/aidetectiontypes.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QSpinBox;
class QToolButton;
class QWindow;

class AiControlPanel : public QObject
{
    Q_OBJECT

public:
    explicit AiControlPanel(QWidget *ownerWidget,
                            std::function<QWidget *()> videoWidgetProvider,
                            std::function<QWindow *()> windowHandleProvider,
                            QObject *parent = nullptr);
    ~AiControlPanel() override;

    void setModelDir(const QString &modelDir);
    void commitEditorValues();
    void setSettings(bool detectionEnabled,
                     const QString &modelPath,
                     double confidenceThreshold,
                     bool controlEnabled,
                     bool controlDryRun,
                     const QString &aimTriggerKey,
                     bool aimCoexistWithFreeLook,
                     const QString &targetPriority,
                     double touchGain,
                     double touchVerticalGain,
                     double touchVelocityLead,
                     double touchIntegralGain,
                     double touchDerivativeGain,
                     double touchMaxStepScale,
                     double touchDeadzonePx,
                     double filterResponseScale,
                     double predictionLeadScale,
                     int lostPredictionFrames,
                     bool rawObservation);
    void setStreamSettings(bool dualStreamEnabled,
                           int aiVisionMaxSize,
                           int aiVisionMaxFps,
                           quint32 aiVisionBitRate,
                           int uiMaxSize,
                           int uiMaxFps,
                           quint32 uiBitRate);

    bool detectionEnabled() const;
    QString modelPath() const;
    double confidenceThreshold() const;
    bool controlEnabled() const;
    bool controlDryRunEnabled() const;
    QString aimTriggerKey() const;
    bool aimCoexistWithFreeLook() const;
    QString targetPriority() const;
    double touchGain() const;
    double touchVerticalGain() const;
    double touchVelocityLead() const;
    double touchIntegralGain() const;
    double touchDerivativeGain() const;
    double touchMaxStepScale() const;
    double touchDeadzonePx() const;
    double filterResponseScale() const;
    double predictionLeadScale() const;
    int lostPredictionFrames() const;
    bool rawObservationEnabled() const;
    bool dualStreamEnabled() const;
    int aiVisionMaxSize() const;
    int aiVisionMaxFps() const;
    quint32 aiVisionBitRate() const;
    int uiStreamMaxSize() const;
    int uiStreamMaxFps() const;
    quint32 uiStreamBitRate() const;

    void setSerial(const QString &serial);
    void updateGeometry();
    void updateEnabledState(bool calibrationActive, bool frameReady);
    void updateStatus(const AiOverlayState &state,
                      const QString &calibrationText,
                       bool calibrationActive,
                       bool force = false);
    void show();
    void hide();
    bool isVisible() const;
    QRect globalGeometry() const;

signals:
    void configChanged();
    void saveRequested();
    void calibrationRequested();
    void triggerChanged();
    void geometryChanged();
    void logControlChanged();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void init();
    void setExpanded(bool expanded);
    void setPriorityExpanded(bool expanded);
    void setPriorityListFromString(const QString &priority);
    void updatePrioritySummary();
    void updateEnabledState();
    void refreshModelList(const QString &selectedPath = QString());
    QString selectedModelPath() const;
    QString normalizedPriority() const;
    void emitConfigChanged();
    void syncLogControlChecks(bool applyEnv);

private:
    QWidget *m_ownerWidget = nullptr;
    std::function<QWidget *()> m_videoWidgetProvider;
    std::function<QWindow *()> m_windowHandleProvider;

    QString m_modelDir;
    QPointer<QWidget> m_widget;
    QPointer<QWidget> m_headerWidget;
    QPointer<QWidget> m_bodyWidget;
    QPointer<QToolButton> m_toggleButton;
    QPointer<QToolButton> m_saveButton;
    QPointer<QCheckBox> m_detectCheck;
    QPointer<QComboBox> m_modelBox;
    QPointer<QDoubleSpinBox> m_confidenceSpin;
    QPointer<QCheckBox> m_controlCheck;
    QPointer<QCheckBox> m_dryRunCheck;
    QPointer<QComboBox> m_aimTriggerBox;
    QPointer<QCheckBox> m_aimCoexistCheck;
    QPointer<QToolButton> m_calibrationButton;
    QPointer<QCheckBox> m_logTuningCheck;
    QPointer<QCheckBox> m_logAiBoxCheck;
    QPointer<QCheckBox> m_logSystemCheck;
    QPointer<QCheckBox> m_dualStreamCheck;
    QPointer<QSpinBox> m_aiVisionMaxSizeSpin;
    QPointer<QSpinBox> m_aiVisionMaxFpsSpin;
    QPointer<QSpinBox> m_aiVisionBitRateSpin;
    QPointer<QSpinBox> m_uiStreamMaxFpsSpin;
    QPointer<QSpinBox> m_uiStreamBitRateSpin;
    QPointer<QLabel> m_streamStatusLabel;
    QPointer<QDoubleSpinBox> m_touchGainSpin;
    QPointer<QDoubleSpinBox> m_touchVerticalGainSpin;
    QPointer<QDoubleSpinBox> m_touchIntegralGainSpin;
    QPointer<QDoubleSpinBox> m_touchDerivativeGainSpin;
    QPointer<QDoubleSpinBox> m_touchDeadzoneSpin;
    QPointer<QDoubleSpinBox> m_filterResponseSpin;
    QPointer<QDoubleSpinBox> m_predictionLeadSpin;
    QPointer<QDoubleSpinBox> m_lostPredictionFramesSpin;
    QPointer<QCheckBox> m_rawObservationCheck;
    QPointer<QWidget> m_priorityBody;
    QPointer<QToolButton> m_priorityToggleButton;
    QPointer<QLabel> m_prioritySummaryLabel;
    QPointer<QListWidget> m_priorityList;
    QPointer<QLabel> m_statusLabel;
    QPointer<QLabel> m_profileLabel;

    bool m_expanded = false;
    bool m_priorityExpanded = false;
    bool m_updating = false;
    bool m_committingEditors = false;
    bool m_dragging = false;
    bool m_calibrationActive = false;
    bool m_frameReady = false;
    QPoint m_dragOffset;
    QElapsedTimer m_statusClock;
    qint64 m_statusLastUpdateMs = -1000;
    QString m_statusLastText;
    QString m_profileLastText;
};

#endif // AICONTROLPANEL_H
