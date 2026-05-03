
#ifndef CONTROLLER_H
#define CONTROLLER_H

#include <QObject>
#include <QPointer>

#include "QtScrcpyCoreDef.h"
#include "inputconvertbase.h"
#include "steerpidtuning.h"

class QTcpSocket;
class Receiver;
class InputConvertBase;
class DeviceMsg;
class Controller : public QObject
{
    Q_OBJECT
public:
    Controller(std::function<qint64(const QByteArray&)> sendData, QString gameScript = "", QObject *parent = Q_NULLPTR);
    virtual ~Controller();

    void postControlMsg(ControlMsg *controlMsg);
    void recvDeviceMsg(DeviceMsg *deviceMsg);
    void test(QRect rc);

    void updateScript(QString gameScript = "");
    bool isCurrentCustomKeymap();
    void setSteerPidTuningProfile(const SteerPidTuningProfile &profile);

    void postGoBack();
    void postGoHome();
    void postGoMenu();
    void postAppSwitch();
    void postPower();
    void postVolumeUp();
    void postVolumeDown();
    void copy();
    void cut();
    void expandNotificationPanel();
    void collapsePanel();
    void setDisplayPower(bool on);

    // for input convert
    void mouseEvent(const qsc::MouseInputSnapshot &from, const qsc::ControlSemanticsContext &context);
    void mouseEvent(const qsc::MouseInputSnapshot &from, const QSize &frameSize, const QSize &showSize);
    void mouseEvent(const QMouseEvent *from, const QSize &frameSize, const QSize &showSize);
    void mouseRawRelativeEvent(const QPointF &delta, const qsc::ControlSemanticsContext &context);
    void mouseRawRelativeEvent(const QPointF &delta, const QSize &frameSize, const QSize &showSize);
    void wheelEvent(const qsc::WheelInputSnapshot &from, const qsc::ControlSemanticsContext &context);
    void wheelEvent(const qsc::WheelInputSnapshot &from, const QSize &frameSize, const QSize &showSize);
    void wheelEvent(const QWheelEvent *from, const QSize &frameSize, const QSize &showSize);
    void keyEvent(const qsc::KeyInputSnapshot &from, const qsc::ControlSemanticsContext &context);
    void keyEvent(const qsc::KeyInputSnapshot &from, const QSize &frameSize, const QSize &showSize);
    void keyEvent(const QKeyEvent *from, const QSize &frameSize, const QSize &showSize);
    void postAiViewControlDelta(const QPointF &deltaNorm,
                                const qsc::ControlSemanticsContext &context,
                                quint64 sessionId = 0);
    void postAiViewControlDelta(const QPointF &deltaNorm, const QSize &frameSize, const QSize &showSize, quint64 sessionId = 0);
    void postAiTouchEvent(AndroidMotioneventAction action, const QPointF &framePosition, const QSize &frameSize, float pressure);
    qsc::AiAimTouchConfig aiAimTouchConfig() const;
    void setAiAimControlActive(bool active,
                               quint64 sessionId = 0,
                               const qsc::ControlSemanticsContext &context = qsc::ControlSemanticsContext());
    void setAiAimControlActive(bool active,
                               quint64 sessionId,
                               const QSize &frameSize,
                               const QSize &showSize);
    void setAiAimCoexistWithManualView(bool coexist);
    void setCustomKeymapActive(bool active);
    void releaseAllTouchesForReset();

    // turn the screen on if it was off, press BACK otherwise
    // If the screen is off, it is turned on only on down
    void postBackOrScreenOn(bool down);
    void requestDeviceClipboard();
    void getDeviceClipboard(bool cut = false);
    void setDeviceClipboard(bool pause = true);
    void clipboardPaste();
    void postTextInput(QString text);

signals:
    void grabCursor(bool grab);
    void viewControlTouchDelta(const QPointF &touchDeltaNorm, quint64 elapsedUs);

protected:
    bool event(QEvent *event);

private:
    bool sendControl(const QByteArray &buffer);
    void postKeyCodeClick(AndroidKeycode keycode);
    void postSetDeviceClipboardText(QString text, bool pause);

private:
    QPointer<Receiver> m_receiver;
    QPointer<InputConvertBase> m_inputConvert;
    std::function<qint64(const QByteArray&)> m_sendData = Q_NULLPTR;
    SteerPidTuningProfile m_steerPidTuningProfile;
};

#endif // CONTROLLER_H
