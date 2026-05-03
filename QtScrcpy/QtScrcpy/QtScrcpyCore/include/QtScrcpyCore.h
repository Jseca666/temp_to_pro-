#pragma once
#include <QPointer>
#include <QPointF>
#include <QSize>

#include "QtScrcpyCoreDef.h"
#include "inputeventsnapshot.h"
#include "steerpidtuning.h"

namespace qsc {

class DeviceObserver {
protected:
    DeviceObserver() {

    }
    virtual ~DeviceObserver() {

    }

public:
    virtual void onFrame(int width, int height, uint8_t* dataY, uint8_t* dataU, uint8_t* dataV,
                         int linesizeY, int linesizeU, int linesizeV, qint64 framePtsUs = -1) {
        Q_UNUSED(width);
        Q_UNUSED(height);
        Q_UNUSED(dataY);
        Q_UNUSED(dataU);
        Q_UNUSED(dataV);
        Q_UNUSED(linesizeY);
        Q_UNUSED(linesizeU);
        Q_UNUSED(linesizeV);
        Q_UNUSED(framePtsUs);
    }
    virtual void onGpuFrame(const GpuVideoFrame &frame) { Q_UNUSED(frame); }
    virtual bool acceptsGpuFrameOnDecoderThread() const { return false; }
    virtual void updateFPS(quint32 fps) { Q_UNUSED(fps); }
    virtual void grabCursor(bool grab) {Q_UNUSED(grab);}

    virtual void mouseEvent(const MouseInputSnapshot &from, const ControlSemanticsContext &context) {
        Q_UNUSED(from);
        Q_UNUSED(context);
    }
    virtual void mouseEvent(const MouseInputSnapshot &from, const QSize &frameSize, const QSize &showSize) {
        mouseEvent(from, ControlSemanticsContext::fromLegacy(frameSize, showSize));
    }
    virtual void mouseEvent(const QMouseEvent *from, const QSize &frameSize, const QSize &showSize) {
        if (!from) {
            return;
        }
        mouseEvent(MouseInputSnapshot::fromEvent(*from), frameSize, showSize);
    }
    virtual void mouseRawRelativeEvent(const QPointF &delta, const ControlSemanticsContext &context) {
        Q_UNUSED(delta);
        Q_UNUSED(context);
    }
    virtual void mouseRawRelativeEvent(const QPointF &delta, const QSize &frameSize, const QSize &showSize) {
        mouseRawRelativeEvent(delta, ControlSemanticsContext::fromLegacy(frameSize, showSize));
    }
    virtual void viewControlTouchDelta(const QPointF &touchDeltaNorm, quint64 elapsedUs) {
        Q_UNUSED(touchDeltaNorm);
        Q_UNUSED(elapsedUs);
    }
    virtual void wheelEvent(const WheelInputSnapshot &from, const ControlSemanticsContext &context) {
        Q_UNUSED(from);
        Q_UNUSED(context);
    }
    virtual void wheelEvent(const WheelInputSnapshot &from, const QSize &frameSize, const QSize &showSize) {
        wheelEvent(from, ControlSemanticsContext::fromLegacy(frameSize, showSize));
    }
    virtual void wheelEvent(const QWheelEvent *from, const QSize &frameSize, const QSize &showSize) {
        if (!from) {
            return;
        }
        wheelEvent(WheelInputSnapshot::fromEvent(*from), frameSize, showSize);
    }
    virtual void keyEvent(const KeyInputSnapshot &from, const ControlSemanticsContext &context) {
        Q_UNUSED(from);
        Q_UNUSED(context);
    }
    virtual void keyEvent(const KeyInputSnapshot &from, const QSize &frameSize, const QSize &showSize) {
        keyEvent(from, ControlSemanticsContext::fromLegacy(frameSize, showSize));
    }
    virtual void keyEvent(const QKeyEvent *from, const QSize &frameSize, const QSize &showSize) {
        if (!from) {
            return;
        }
        keyEvent(KeyInputSnapshot::fromEvent(*from), frameSize, showSize);
    }

    virtual void postGoBack() {}
    virtual void postGoHome() {}
    virtual void postGoMenu() {}
    virtual void postAppSwitch() {}
    virtual void postPower() {}
    virtual void postVolumeUp() {}
    virtual void postVolumeDown() {}
    virtual void postCopy() {}
    virtual void postCut() {}
    virtual void setDisplayPower(bool on)
    {
        Q_UNUSED(on);
    }
    virtual void expandNotificationPanel() {}
    virtual void collapsePanel() {}
    virtual void postBackOrScreenOn(bool down) { Q_UNUSED(down); }
    virtual void postTextInput(QString &text) { Q_UNUSED(text); }
    virtual void requestDeviceClipboard() {}
    virtual void setDeviceClipboard(bool pause = true) { Q_UNUSED(pause); }
    virtual void clipboardPaste() {}
    virtual void pushFileRequest(const QString &file, const QString &devicePath) {
        Q_UNUSED(file);
        Q_UNUSED(devicePath);
    }
    virtual void installApkRequest(const QString &apkFile) { Q_UNUSED(apkFile); }
    virtual void screenshot() {}
    virtual void showTouch(bool show) { Q_UNUSED(show); }
};

class IDevice : public QObject {
    Q_OBJECT
public:
    IDevice(QObject *parent = nullptr) : QObject(parent) {}
    virtual ~IDevice(){}

signals:
    void deviceConnected(bool success, const QString& serial, const QString& deviceName, const QSize& size);
    void deviceDisconnected(QString serial);

public:
    virtual void setUserData(void* data) = 0;
    virtual void* getUserData() = 0;
    virtual void registerDeviceObserver(DeviceObserver* observer) = 0;
    virtual void deRegisterDeviceObserver(DeviceObserver* observer) = 0;

    virtual bool connectDevice() = 0;
    virtual void disconnectDevice() = 0;

    virtual void mouseEvent(const MouseInputSnapshot &from, const ControlSemanticsContext &context) = 0;
    virtual void mouseEvent(const MouseInputSnapshot &from, const QSize &frameSize, const QSize &showSize) {
        mouseEvent(from, ControlSemanticsContext::fromLegacy(frameSize, showSize));
    }
    virtual void mouseEvent(const QMouseEvent *from, const QSize &frameSize, const QSize &showSize) {
        if (!from) {
            return;
        }
        mouseEvent(MouseInputSnapshot::fromEvent(*from), frameSize, showSize);
    }
    virtual void mouseRawRelativeEvent(const QPointF &delta, const ControlSemanticsContext &context) = 0;
    virtual void mouseRawRelativeEvent(const QPointF &delta, const QSize &frameSize, const QSize &showSize) {
        mouseRawRelativeEvent(delta, ControlSemanticsContext::fromLegacy(frameSize, showSize));
    }
    virtual void postManualRawRelativeDelta(const QPointF &delta, const ControlSemanticsContext &context) = 0;
    virtual void postManualRawRelativeDelta(const QPointF &delta, const QSize &frameSize, const QSize &showSize) {
        postManualRawRelativeDelta(delta, ControlSemanticsContext::fromLegacy(frameSize, showSize));
    }
    virtual void wheelEvent(const WheelInputSnapshot &from, const ControlSemanticsContext &context) = 0;
    virtual void wheelEvent(const WheelInputSnapshot &from, const QSize &frameSize, const QSize &showSize) {
        wheelEvent(from, ControlSemanticsContext::fromLegacy(frameSize, showSize));
    }
    virtual void wheelEvent(const QWheelEvent *from, const QSize &frameSize, const QSize &showSize) {
        if (!from) {
            return;
        }
        wheelEvent(WheelInputSnapshot::fromEvent(*from), frameSize, showSize);
    }
    virtual void keyEvent(const KeyInputSnapshot &from, const ControlSemanticsContext &context) = 0;
    virtual void keyEvent(const KeyInputSnapshot &from, const QSize &frameSize, const QSize &showSize) {
        keyEvent(from, ControlSemanticsContext::fromLegacy(frameSize, showSize));
    }
    virtual void keyEvent(const QKeyEvent *from, const QSize &frameSize, const QSize &showSize) {
        if (!from) {
            return;
        }
        keyEvent(KeyInputSnapshot::fromEvent(*from), frameSize, showSize);
    }
    virtual void postAiViewControlDelta(const QPointF &deltaNorm,
                                        const ControlSemanticsContext &context,
                                        quint64 sessionId = 0) = 0;
    virtual void postAiViewControlDelta(const QPointF &deltaNorm,
                                        const QSize &frameSize,
                                        const QSize &showSize,
                                        quint64 sessionId = 0)
    {
        postAiViewControlDelta(deltaNorm, ControlSemanticsContext::fromLegacy(frameSize, showSize), sessionId);
    }
    virtual void postAiTouchEvent(TouchAction action, const QPointF &framePosition, const QSize &frameSize, float pressure) = 0;
    virtual AiAimTouchConfig aiAimTouchConfig() const = 0;
    virtual void setAiAimControlActive(bool active,
                                       quint64 sessionId = 0,
                                       const ControlSemanticsContext &context = ControlSemanticsContext()) = 0;
    virtual void setAiAimControlActive(bool active,
                                       quint64 sessionId,
                                       const QSize &frameSize,
                                       const QSize &showSize)
    {
        setAiAimControlActive(active,
                              sessionId,
                              ControlSemanticsContext::fromLegacy(frameSize, showSize));
    }
    virtual void setAiAimCoexistWithManualView(bool coexist) = 0;
    virtual void setCustomKeymapActive(bool active) = 0;
    virtual void releaseAllTouchesForReset() = 0;

    virtual void postGoBack() = 0;
    virtual void postGoHome() = 0;
    virtual void postGoMenu() = 0;
    virtual void postAppSwitch() = 0;
    virtual void postPower() = 0;
    virtual void postVolumeUp() = 0;
    virtual void postVolumeDown() = 0;
    virtual void postCopy() = 0;
    virtual void postCut() = 0;
    virtual void setDisplayPower(bool on) = 0;
    virtual void expandNotificationPanel() = 0;
    virtual void collapsePanel() = 0;
    virtual void postBackOrScreenOn(bool down) = 0;
    virtual void postTextInput(QString &text) = 0;
    virtual void requestDeviceClipboard() = 0;
    virtual void setDeviceClipboard(bool pause = true) = 0;
    virtual void clipboardPaste() = 0;
    virtual void pushFileRequest(const QString &file, const QString &devicePath = "") = 0;
    virtual void installApkRequest(const QString &apkFile) = 0;

    virtual void screenshot() = 0;
    virtual void showTouch(bool show) = 0;

    virtual bool isReversePort(quint16 port) = 0;
    virtual const QString &getSerial() = 0;

    virtual void updateScript(QString script) = 0;
    virtual bool isCurrentCustomKeymap() = 0;
    virtual void setSteerPidTuningProfile(const SteerPidTuningProfile &profile) = 0;
};

class IDeviceManage : public QObject {
    Q_OBJECT
public:
    static IDeviceManage& getInstance();
    virtual bool connectDevice(DeviceParams params) = 0;
    virtual bool disconnectDevice(const QString &serial) = 0;
    virtual void disconnectAllDevice() = 0;
    virtual QPointer<IDevice> getDevice(const QString& serial) = 0;

signals:
    void deviceConnected(bool success, const QString& serial, const QString& deviceName, const QSize& size);
    void deviceDisconnected(QString serial);
};

}
