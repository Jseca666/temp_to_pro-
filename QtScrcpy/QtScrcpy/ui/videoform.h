#ifndef VIDEOFORM_H
#define VIDEOFORM_H

#include <QElapsedTimer>
#include <QMutex>
#include <QPointer>
#include <QWidget>

#include <memory>

#include "../QtScrcpyCore/include/QtScrcpyCore.h"
#include "../ai/aiaimcontrolloop.h"
#include "../ai/aicalibrationpulse.h"
#include "../ai/aidetectiontypes.h"

namespace Ui
{
    class videoForm;
}

class ToolForm;
class AiControlPanel;
class AiControlProbeRunner;
class AiOverlayWidget;
class AiRecognitionStateHub;
class AiVisionObserver;
class ManualControlPlane;
class RawInputService;
class FileHandler;
class QLabel;
class QHideEvent;
class QMoveEvent;
class QThread;
class QTimer;
class VideoFrameRenderer;
struct AiPanelConfigSnapshot;
class VideoForm : public QWidget, public qsc::DeviceObserver
{
    Q_OBJECT
    Q_PROPERTY(qsc::ControlSemanticsContext controlSemanticsContext READ currentControlSemanticsContext)
public:
    QImage grabCurrentFrame() const;
    explicit VideoForm(bool framelessWindow = false, bool skin = true, bool showToolBar = true, QWidget *parent = 0);
    ~VideoForm();

    void staysOnTop(bool top = true);
    void updateShowSize(const QSize &newSize);
    void updateRender(int width, int height, uint8_t* dataY, uint8_t* dataU, uint8_t* dataV, int linesizeY, int linesizeU, int linesizeV);
    void setSerial(const QString& serial);
    QString serial() const;
    QRect getGrabCursorRect();
    QPointF mapNormalizedVideoPoint(qreal normX, qreal normY) const;
    const QSize &frameSize() const;
    Q_INVOKABLE qsc::ControlSemanticsContext currentControlSemanticsContext() const;
    void resizeSquare();
    void removeBlackRect();
    void showFPS(bool show);
    void switchFullScreen();
    bool isHost();
    void setAiOverlayState(const AiOverlayState &state);
    AiRecognitionStateHub *aiRecognitionStateHub() const;
    void setAiVisionObserver(AiVisionObserver *observer);
    AiVisionObserver *aiVisionObserver() const;
    void clearAiOverlay();
    void setAiConfigPanelModelDir(const QString &modelDir);
    void commitAiConfigPanelEditorValues();
    void setAiConfigPanelSettings(bool detectionEnabled,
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
    void setAiConfigPanelStreamSettings(bool dualStreamEnabled,
                                        int aiVisionMaxSize,
                                        int aiVisionMaxFps,
                                        quint32 aiVisionBitRate,
                                        int uiMaxSize,
                                        int uiMaxFps,
                                        quint32 uiBitRate);
    bool aiPanelDetectionEnabled() const;
    QString aiPanelModelPath() const;
    double aiPanelConfidenceThreshold() const;
    bool aiPanelControlEnabled() const;
    bool aiPanelControlDryRunEnabled() const;
    QString aiPanelAimTriggerKey() const;
    bool aiPanelAimCoexistWithFreeLook() const;
    QString aiPanelTargetPriority() const;
    double aiPanelTouchGain() const;
    double aiPanelTouchVerticalGain() const;
    double aiPanelTouchVelocityLead() const;
    double aiPanelTouchIntegralGain() const;
    double aiPanelTouchDerivativeGain() const;
    double aiPanelTouchMaxStepScale() const;
    double aiPanelTouchDeadzonePx() const;
    double aiPanelFilterResponseScale() const;
    double aiPanelPredictionLeadScale() const;
    int aiPanelLostPredictionFrames() const;
    bool aiPanelRawObservationEnabled() const;
    bool aiPanelDualStreamEnabled() const;
    int aiPanelVisionMaxSize() const;
    int aiPanelVisionMaxFps() const;
    quint32 aiPanelVisionBitRate() const;
    int aiPanelUiStreamMaxSize() const;
    int aiPanelUiStreamMaxFps() const;
    quint32 aiPanelUiStreamBitRate() const;
    bool aiConfigPanelHydrated() const;
    bool collectAiPanelConfigSnapshot(AiPanelConfigSnapshot *snapshot, bool requireHydrated = true);
    void setAiVisionDevice(qsc::IDevice *device);
    qsc::IDevice *aiVisionDevice() const;
    void disconnectAiVisionDevice();
    void startAiControlProbeFromEnv(qsc::IDevice *device);
    void runAiControlProbeScript(const QString &scriptPathOrJson, qsc::IDevice *device);
    void closeAfterDeviceDisconnected();

signals:
    void aiPanelConfigChanged(const QString &serial,
                              bool detectionEnabled,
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

    // videoform.h

private:
    void onFrame(int width, int height, uint8_t* dataY, uint8_t* dataU, uint8_t* dataV,
                 int linesizeY, int linesizeU, int linesizeV, qint64 framePtsUs = -1) override;
    void onGpuFrame(const qsc::GpuVideoFrame &frame) override;
    void updateFPS(quint32 fps) override;
    void grabCursor(bool grab) override;
    void viewControlTouchDelta(const QPointF &touchDeltaNorm, quint64 elapsedUs) override;

    void updateStyleSheet(bool vertical);
    QMargins getMargins(bool vertical) const;
    QSize minimumWindowSizeForCurrentFrame() const;
    void updateMinimumWindowSize();
    void initUI();

    void showToolForm(bool show = true);
    void moveCenter();
    void installShortcut();
    QRect getScreenRect();
    void updateAiOverlayGeometry();
    void updateAiConfigPanelGeometry();
    void updateAiConfigPanelEnabledState();
    void updateAiConfigPanelStatus(const AiOverlayState &state, bool force = false);
    void emitAiConfigPanelChanged();
    void persistAiConfigPanelSettings(const QString &reason, bool requireHydrated = true);
    void updateAiConfigPanelHydrationState(const QString &reason);
    void applyAiControlRuntimeSettings();
    void startAiTouchControlTimer();
    void stopAiTouchControlTimer();
    void releaseAiTouchControl();
    void refreshAiControlSnapshots();
    AiAimTouchDriver::Tuning currentAiTouchTuning() const;
    qsc::IDevice *aiControlDeviceSnapshot() const;
    qsc::ControlSemanticsContext aiControlContextSnapshot() const;
    QSize aiControlFrameSizeSnapshot() const;
    QSize aiControlShowSizeSnapshot() const;
    AiAimTouchDriver::Tuning aiControlTuningSnapshot() const;
    Qt::MouseButtons aiAimMouseTriggerButtons() const;
    bool isAiAimMouseTrigger(Qt::MouseButton button) const;
    bool isAiAimKeyboardTrigger(int key) const;
    void armAiAimControl(qsc::IDevice *device);
    bool disarmAiAimControl();
    void resetAiAimTriggerLatch();
    void startAiCalibrationPulse();
    void stopAiCalibrationPulse(bool sendUp, const QString &reason = QString());
    void advanceAiCalibrationPulse();
    void postAiCalibrationViewControl(const AiCalibrationPulse::TouchCommand &command);
    void queueAiDisplayState(const AiOverlayState &state);
    void drainQueuedAiDisplayState();
    void queueAiControlDiagnosticLog(const AiOverlayState &state,
                                     const QString &event,
                                     const QPointF &commandNorm,
                                     bool force);
    void drainQueuedAiControlDiagnosticLog();
    void writeAiControlDiagnosticLog(const AiOverlayState &state,
                                     const QString &event = QString(),
                                     const QPointF &commandNorm = QPointF(-1.0, -1.0),
                                     bool force = false);
    void recordAiUiQueueProbe(bool force = false);
    void recordRenderStats(double elapsedMs,
                           double updateShowSizeMs = 0.0,
                           double setFrameSizeMs = 0.0,
                           double updateTexturesMs = 0.0,
                           double overlayGeometryMs = 0.0);
    void recordGpuFrameStats(const qsc::GpuVideoFrame &frame);
    void recordUiHeartbeatProbe();
    void updateRawMouseInputRegistration(bool enable);
    void dispatchScriptMouseInput(qsc::IDevice *device,
                                  const qsc::MouseInputSnapshot &input,
                                  const qsc::ControlSemanticsContext &context);
    void dispatchScriptWheelInput(qsc::IDevice *device,
                                  const qsc::WheelInputSnapshot &input,
                                  const qsc::ControlSemanticsContext &context);
    void dispatchScriptKeyInput(qsc::IDevice *device,
                                const qsc::KeyInputSnapshot &input,
                                const qsc::ControlSemanticsContext &context);
    void dispatchScriptRawRelativeMouseDelta(qsc::IDevice *device,
                                             const QPointF &delta,
                                             const qsc::ControlSemanticsContext &context);
    void resetScriptInputDispatcher();
    void queueRawRelativeMouseDelta(const QPointF &delta);
    void updateManualControlContext(const QString &reason = QString());
    qsc::ControlSemanticsContext buildControlSemanticsContext(const QSize &controlFrameSize = QSize(),
                                                              const QSize &hostInputSize = QSize()) const;
    void refreshGrabCursorIfCustomKeymapActive();
    void releaseAllTouchesForSafety(const QString &reason);
    void updateGameplayTimerResolution(bool active);
    void ensureGameplayCursorClip(bool forceLog = false);
    void recordMouseIngressProbe(const QPointF &positionOrDelta, bool rawRelative);
    void flushMouseIngressProbes(bool force = false);

protected:
    bool event(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;

    void paintEvent(QPaintEvent *) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void moveEvent(QMoveEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;

    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    struct MouseIngressProbeWindow {
        QElapsedTimer clock;
        qint64 lastLogMs = 0;
        qint64 lastNs = 0;
        qint64 samples = 0;
        double gapTotalMs = 0.0;
        double gapMaxMs = 0.0;
        double deltaTotal = 0.0;
        double deltaMax = 0.0;
        QPointF lastPos;
        bool lastPosValid = false;

        void resetWindow()
        {
            lastNs = 0;
            samples = 0;
            gapTotalMs = 0.0;
            gapMaxMs = 0.0;
            deltaTotal = 0.0;
            deltaMax = 0.0;
            lastPos = QPointF();
            lastPosValid = false;
        }
    };

    // ui
    Ui::videoForm *ui;
    QPointer<ToolForm> m_toolForm;
    QPointer<QWidget> m_loadingWidget;
    QPointer<QWidget> m_videoWidget;
    QPointer<AiOverlayWidget> m_aiOverlayWidget;
    QPointer<AiVisionObserver> m_aiVisionObserver;
    QPointer<qsc::IDevice> m_aiVisionDevice;
    QPointer<AiRecognitionStateHub> m_aiRecognitionHub;
    QPointer<AiControlPanel> m_aiControlPanel;
    QPointer<AiControlProbeRunner> m_aiControlProbeRunner;
    QPointer<QLabel> m_fpsLabel;
    QPointer<QThread> m_aiControlThread;
    QPointer<QThread> m_scriptInputThread;
    QPointer<AiAimControlLoop> m_aiControlLoop;
    QPointer<ManualControlPlane> m_manualControlPlane;
    std::unique_ptr<RawInputService> m_rawInputService;
    Qt::MouseButtons m_aiAimMouseTriggerHeld = Qt::NoButton;
    Qt::MouseButton m_aiAimMouseTriggerOwner = Qt::NoButton;
    VideoFrameRenderer *m_videoRenderer = nullptr;

    //inside member
    QSize m_frameSize;
    QSize m_normalSize;
    QPoint m_dragPosition;
    bool m_systemWindowMoveActive = false;
    float m_widthHeightRatio = 0.5f;
    bool m_skin = true;
    QPoint m_fullScreenBeforePos;
    QString m_serial;
    QString m_aiModelDir;
    QString m_aiControlLogPath;
    bool m_aiConfigPanelSettingsLoaded = false;
    bool m_aiConfigPanelStreamSettingsLoaded = false;
    bool m_aiConfigPanelHydrated = false;
    bool m_rawMouseInputRegistered = false;
    bool m_rawMouseInputServiceActive = false;
    bool m_cursorGrabExpected = false;
    bool m_gameplayTimerResolutionActive = false;
    bool m_closeAfterDeviceDisconnected = false;
    qint64 m_cursorClipLastCheckMs = -1;
    mutable QMutex m_aiControlSnapshotMutex;
    QPointer<qsc::IDevice> m_aiControlDevice;
    qsc::ControlSemanticsContext m_aiControlContextSnapshot;
    AiAimTouchDriver::Tuning m_aiControlTuningSnapshot;
    AiCalibrationPulse m_aiCalibrationPulse;
    QPointer<QTimer> m_aiCalibrationTimer;
    QPointer<QTimer> m_uiProbeTimer;
    AiOverlayState m_lastAiDisplayState;
    QElapsedTimer m_aiControlLogClock;
    qint64 m_aiControlLastLogMs = 0;
    QMutex m_aiUiQueueMutex;
    AiOverlayState m_pendingAiDisplayState;
    AiOverlayState m_pendingAiControlLogState;
    QString m_pendingAiControlLogEvent;
    QPointF m_pendingAiControlLogCommandNorm = QPointF(-1.0, -1.0);
    bool m_aiDisplayStateDeliveryQueued = false;
    bool m_aiControlLogDeliveryQueued = false;
    bool m_pendingAiControlLogForce = false;
    QElapsedTimer m_aiUiQueueProbeClock;
    qint64 m_aiDisplayStateReceived = 0;
    qint64 m_aiDisplayStatePosted = 0;
    qint64 m_aiDisplayStateCoalesced = 0;
    qint64 m_aiDisplayStateDelivered = 0;
    qint64 m_aiControlLogReceived = 0;
    qint64 m_aiControlLogPosted = 0;
    qint64 m_aiControlLogCoalesced = 0;
    qint64 m_aiControlLogDelivered = 0;
    QPointF m_aiCalibrationLastNorm;
    bool m_aiCalibrationLastNormValid = false;
    QElapsedTimer m_renderStatsClock;
    qint64 m_renderStatsFrames = 0;
    double m_renderStatsTotalMs = 0.0;
    double m_renderStatsMaxMs = 0.0;
    double m_renderStatsShowSizeMs = 0.0;
    double m_renderStatsSetFrameMs = 0.0;
    double m_renderStatsUpdateTexturesMs = 0.0;
    double m_renderStatsOverlayGeometryMs = 0.0;
    QElapsedTimer m_gpuFrameStatsClock;
    QElapsedTimer m_gpuFrameGapClock;
    qint64 m_gpuFrameStatsFrames = 0;
    qint64 m_lastGpuFrameStatsMs = -1;
    quint64 m_lastGpuFrameId = 0;
    double m_gpuFrameGapTotalMs = 0.0;
    double m_gpuFrameGapMaxMs = 0.0;
    quint64 m_gpuFrameIdDeltaMax = 0;
    QElapsedTimer m_uiProbeClock;
    QElapsedTimer m_uiProbeStatsClock;
    qint64 m_uiProbeLastMs = -1;
    qint64 m_uiProbeTicks = 0;
    double m_uiProbeDriftTotalMs = 0.0;
    double m_uiProbeDriftMaxMs = 0.0;
    MouseIngressProbeWindow m_qtMouseIngressProbe;
    MouseIngressProbeWindow m_rawMouseIngressProbe;

    //Whether to display the toolbar when connecting a device.
    bool show_toolbar = true;

    friend class AiControlProbeRunner;
};

#endif // VIDEOFORM_H
