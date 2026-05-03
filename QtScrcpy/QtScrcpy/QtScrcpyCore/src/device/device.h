#ifndef DEVICE_H
#define DEVICE_H

#include <atomic>
#include <set>
#include <vector>
#include <QElapsedTimer>
#include <QMutex>
#include <QPointer>
#include <QTime>

#include "../../include/QtScrcpyCore.h"

class QMouseEvent;
class QWheelEvent;
class QKeyEvent;
class QThread;
class Recorder;
class Server;
class VideoBuffer;
class Decoder;
class FileHandler;
class Demuxer;
class VideoForm;
class Controller;
struct AVFrame;

namespace qsc {

class Device : public IDevice
{
    Q_OBJECT
public:
    explicit Device(DeviceParams params, QObject *parent = nullptr);
    virtual ~Device();

    void setUserData(void* data) override;
    void* getUserData() override;

    void registerDeviceObserver(DeviceObserver* observer) override;
    void deRegisterDeviceObserver(DeviceObserver* observer) override;

    bool connectDevice() override;
    void disconnectDevice() override;

    // key map
    void mouseEvent(const MouseInputSnapshot &from, const ControlSemanticsContext &context) override;
    void mouseEvent(const MouseInputSnapshot &from, const QSize &frameSize, const QSize &showSize) override;
    void mouseEvent(const QMouseEvent *from, const QSize &frameSize, const QSize &showSize) override;
    void mouseRawRelativeEvent(const QPointF &delta, const ControlSemanticsContext &context) override;
    void mouseRawRelativeEvent(const QPointF &delta, const QSize &frameSize, const QSize &showSize) override;
    void postManualRawRelativeDelta(const QPointF &delta, const ControlSemanticsContext &context) override;
    void postManualRawRelativeDelta(const QPointF &delta, const QSize &frameSize, const QSize &showSize) override;
    void wheelEvent(const WheelInputSnapshot &from, const ControlSemanticsContext &context) override;
    void wheelEvent(const WheelInputSnapshot &from, const QSize &frameSize, const QSize &showSize) override;
    void wheelEvent(const QWheelEvent *from, const QSize &frameSize, const QSize &showSize) override;
    void keyEvent(const KeyInputSnapshot &from, const ControlSemanticsContext &context) override;
    void keyEvent(const KeyInputSnapshot &from, const QSize &frameSize, const QSize &showSize) override;
    void keyEvent(const QKeyEvent *from, const QSize &frameSize, const QSize &showSize) override;
    void postAiViewControlDelta(const QPointF &deltaNorm, const ControlSemanticsContext &context, quint64 sessionId = 0) override;
    void postAiViewControlDelta(const QPointF &deltaNorm, const QSize &frameSize, const QSize &showSize, quint64 sessionId = 0) override;
    void postAiTouchEvent(TouchAction action, const QPointF &framePosition, const QSize &frameSize, float pressure) override;
    AiAimTouchConfig aiAimTouchConfig() const override;
    void setAiAimControlActive(bool active,
                               quint64 sessionId = 0,
                               const ControlSemanticsContext &context = ControlSemanticsContext()) override;
    void setAiAimControlActive(bool active,
                               quint64 sessionId,
                               const QSize &frameSize,
                               const QSize &showSize) override;
    void setAiAimCoexistWithManualView(bool coexist) override;
    void setCustomKeymapActive(bool active) override;
    void releaseAllTouchesForReset() override;

    void postGoBack() override;
    void postGoHome() override;
    void postGoMenu() override;
    void postAppSwitch() override;
    void postPower() override;
    void postVolumeUp() override;
    void postVolumeDown() override;
    void postCopy() override;
    void postCut() override;
    void setDisplayPower(bool on) override;
    void expandNotificationPanel() override;
    void collapsePanel() override;
    void postBackOrScreenOn(bool down) override;
    void postTextInput(QString &text) override;
    void requestDeviceClipboard() override;
    void setDeviceClipboard(bool pause = true) override;
    void clipboardPaste() override;
    void pushFileRequest(const QString &file, const QString &devicePath = "") override;
    void installApkRequest(const QString &apkFile) override;

    void screenshot() override;
    void showTouch(bool show) override;

    bool isReversePort(quint16 port) override;
    const QString &getSerial() override;

    void updateScript(QString script) override;
    bool isCurrentCustomKeymap() override;
    void setSteerPidTuningProfile(const SteerPidTuningProfile &profile) override;

signals:
    void scriptMouseInput(const qsc::MouseInputSnapshot &from, const qsc::ControlSemanticsContext &context);
    void scriptRawMouseInput(const QPointF &delta, const qsc::ControlSemanticsContext &context);
    void scriptWheelInput(const qsc::WheelInputSnapshot &from, const qsc::ControlSemanticsContext &context);
    void scriptKeyInput(const qsc::KeyInputSnapshot &from, const qsc::ControlSemanticsContext &context);
    void scriptAiViewControlDelta(const QPointF &deltaNorm, const qsc::ControlSemanticsContext &context, quint64 sessionId);
    void scriptAiAimControlActive(bool active, quint64 sessionId, const qsc::ControlSemanticsContext &context);

private:
    void initSignals();
    void startControlThread();
    void stopControlThread();
    bool saveFrame(int width, int height, uint8_t* dataRGB32);
    void notifyMouseObservers(const MouseInputSnapshot &from, const ControlSemanticsContext &context);
    void notifyRawMouseObservers(const QPointF &delta, const ControlSemanticsContext &context);
    void notifyWheelObservers(const WheelInputSnapshot &from, const ControlSemanticsContext &context);
    void notifyKeyObservers(const KeyInputSnapshot &from, const ControlSemanticsContext &context);
    void queueManualRawRelativeDelta(const QPointF &delta, const ControlSemanticsContext &context);
    void queueAiViewControlDelta(const QPointF &deltaNorm, const ControlSemanticsContext &context, quint64 sessionId);
    void drainManualRawRelativeDelta(const QPointer<Controller> &controller);
    void drainAiViewControlDelta(const QPointer<Controller> &controller);
    void clearPendingControlDeltas();
    std::vector<DeviceObserver*> snapshotDeviceObservers();
    void enqueueGpuFrameForObservers(const GpuVideoFrame &frame);
    void deliverPendingGpuFrame();

private:
    // server relevant
    QPointer<Server> m_server;
    bool m_serverStartSuccess = false;
    QPointer<Decoder> m_decoder;
    QPointer<Controller> m_controller;
    QPointer<QThread> m_controlThread;
    std::atomic_bool m_scriptInputReady{false};
    QPointer<FileHandler> m_fileHandler;
    QPointer<Demuxer> m_stream;
    QPointer<Recorder> m_recorder;

    QElapsedTimer m_startTimeCount;
    DeviceParams m_params;
    QMutex m_deviceObserversMutex;
    std::set<DeviceObserver*> m_deviceObservers;
    QMutex m_pendingGpuFrameMutex;
    GpuVideoFrame m_pendingGpuFrame;
    bool m_gpuFrameDeliveryQueued = false;
    QMutex m_controlDeltaMutex;
    QPointF m_pendingManualRawDelta;
    ControlSemanticsContext m_pendingManualRawContext;
    bool m_manualRawDeltaQueued = false;
    bool m_hasPendingManualRawDelta = false;
    QPointF m_pendingAiViewDelta;
    ControlSemanticsContext m_pendingAiViewContext;
    quint64 m_pendingAiViewSessionId = 0;
    bool m_aiViewDeltaQueued = false;
    bool m_hasPendingAiViewDelta = false;
    void* m_userData = nullptr;
};

}

#endif // DEVICE_H
