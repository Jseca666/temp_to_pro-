#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QMetaObject>
#include <QTextStream>
#include <QThread>
#include <QtGlobal>

#include "controller.h"
#include "controlmsg.h"
#include "diagnosticsloggate.h"
#include "inputconvertgame.h"
#include "receiver.h"
#include "videosocket.h"

namespace {

bool transportProbeEnabled()
{
    return qsc::diagnostics::systemLogEnabled();
}

void appendTransportProbeLog(const QString &line)
{
    if (!transportProbeEnabled()) {
        return;
    }
    QFile file(QCoreApplication::applicationDirPath() + QStringLiteral("/transport_probe_live.log"));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        return;
    }
    QTextStream stream(&file);
    stream << QDateTime::currentDateTime().toString(Qt::ISODateWithMs) << ' ' << line << '\n';
}

void recordControllerAiDeltaProbe(bool queued, qint64 elapsedUs)
{
    if (!transportProbeEnabled()) {
        return;
    }

    static QElapsedTimer clock;
    static qint64 samples = 0;
    static qint64 queuedSamples = 0;
    static qint64 elapsedTotalUs = 0;
    static qint64 elapsedMaxUs = 0;

    if (!clock.isValid()) {
        clock.start();
    }

    ++samples;
    if (queued) {
        ++queuedSamples;
    }
    elapsedTotalUs += elapsedUs;
    elapsedMaxUs = qMax(elapsedMaxUs, elapsedUs);

    if (clock.elapsed() < 1000) {
        return;
    }

    const double avgUs = samples > 0 ? static_cast<double>(elapsedTotalUs) / samples : 0.0;
    appendTransportProbeLog(QStringLiteral("CTRL_PROBE ai_delta_post samples=%1 queued=%2 direct=%3 avgUs=%4 maxUs=%5")
                                .arg(samples)
                                .arg(queuedSamples)
                                .arg(samples - queuedSamples)
                                .arg(avgUs, 0, 'f', 1)
                                .arg(elapsedMaxUs));

    clock.restart();
    samples = 0;
    queuedSamples = 0;
    elapsedTotalUs = 0;
    elapsedMaxUs = 0;
}

} // namespace

Controller::Controller(std::function<qint64(const QByteArray&)> sendData, QString gameScript, QObject *parent)
    : QObject(parent)
    , m_sendData(sendData)
{
    m_receiver = new Receiver();
    Q_ASSERT(m_receiver);

    updateScript(gameScript);
}

Controller::~Controller()
{
    if (auto *convertgame = qobject_cast<InputConvertGame *>(m_inputConvert.data())) {
        convertgame->releaseAllTouchesForReset();
    }
    if (m_receiver) {
        m_receiver->deleteLater();
        m_receiver = Q_NULLPTR;
    }
}

void Controller::postControlMsg(ControlMsg *controlMsg)
{
    if (!controlMsg) {
        return;
    }

    if (thread() == QThread::currentThread()) {
        sendControl(controlMsg->serializeData());
        delete controlMsg;
    } else {
        QCoreApplication::postEvent(this, controlMsg);
    }
}

void Controller::recvDeviceMsg(DeviceMsg *deviceMsg)
{
    if (!deviceMsg || !m_receiver) {
        return;
    }

    m_receiver->recvDeviceMsg(deviceMsg);
}

void Controller::test(QRect rc)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, rc]() {
            test(rc);
        }, Qt::QueuedConnection);
        return;
    }

    ControlMsg *controlMsg = new ControlMsg(ControlMsg::CMT_INJECT_TOUCH);
    controlMsg->setInjectTouchMsgData(
        static_cast<quint64>(POINTER_ID_MOUSE), AMOTION_EVENT_ACTION_DOWN, AMOTION_EVENT_BUTTON_PRIMARY, AMOTION_EVENT_BUTTON_PRIMARY, rc, 1.0f);
    postControlMsg(controlMsg);
}

void Controller::postAiTouchEvent(AndroidMotioneventAction action, const QPointF &framePosition, const QSize &frameSize, float pressure)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, action, framePosition, frameSize, pressure]() {
            postAiTouchEvent(action, framePosition, frameSize, pressure);
        }, Qt::QueuedConnection);
        return;
    }

    if (!frameSize.isValid()) {
        return;
    }

    const QPoint bounded(qBound(0, qRound(framePosition.x()), qMax(0, frameSize.width() - 1)),
                         qBound(0, qRound(framePosition.y()), qMax(0, frameSize.height() - 1)));
    const auto primary = static_cast<AndroidMotioneventButtons>(AMOTION_EVENT_BUTTON_PRIMARY);
    const auto noButton = static_cast<AndroidMotioneventButtons>(0);
    const AndroidMotioneventButtons actionButtons =
        (action == AMOTION_EVENT_ACTION_DOWN || action == AMOTION_EVENT_ACTION_UP) ? primary : noButton;
    const AndroidMotioneventButtons buttons =
        action == AMOTION_EVENT_ACTION_UP ? noButton : primary;

    ControlMsg *controlMsg = new ControlMsg(ControlMsg::CMT_INJECT_TOUCH);
    if (!controlMsg) {
        return;
    }
    controlMsg->setInjectTouchMsgData(POINTER_ID_AI_AIM,
                                      action,
                                      actionButtons,
                                      buttons,
                                       QRect(bounded, frameSize),
                                       action == AMOTION_EVENT_ACTION_UP ? 0.0f : qBound(0.0f, pressure, 1.0f));
    postControlMsg(controlMsg);
}

void Controller::postAiViewControlDelta(const QPointF &deltaNorm,
                                        const qsc::ControlSemanticsContext &context,
                                        quint64 sessionId)
{
    if (thread() != QThread::currentThread()) {
        QElapsedTimer probeTimer;
        if (transportProbeEnabled()) {
            probeTimer.start();
        }
        QMetaObject::invokeMethod(this, [this, deltaNorm, context, sessionId]() {
            postAiViewControlDelta(deltaNorm, context, sessionId);
        }, Qt::QueuedConnection);
        if (probeTimer.isValid()) {
            recordControllerAiDeltaProbe(true, probeTimer.nsecsElapsed() / 1000);
        }
        return;
    }

    if (!context.controlFrameSize.isValid()) {
        return;
    }

    if (auto *convertgame = qobject_cast<InputConvertGame *>(m_inputConvert.data())) {
        QElapsedTimer probeTimer;
        if (transportProbeEnabled()) {
            probeTimer.start();
        }
        convertgame->postAiViewControlDelta(deltaNorm, context, sessionId);
        if (probeTimer.isValid()) {
            recordControllerAiDeltaProbe(false, probeTimer.nsecsElapsed() / 1000);
        }
    }
}

void Controller::postAiViewControlDelta(const QPointF &deltaNorm,
                                        const QSize &frameSize,
                                        const QSize &showSize,
                                        quint64 sessionId)
{
    postAiViewControlDelta(deltaNorm, qsc::ControlSemanticsContext::fromLegacy(frameSize, showSize), sessionId);
}

qsc::AiAimTouchConfig Controller::aiAimTouchConfig() const
{
    if (thread() != QThread::currentThread()) {
        qsc::AiAimTouchConfig result;
        if (!thread() || !thread()->isRunning()) {
            return result;
        }
        Controller *self = const_cast<Controller *>(this);
        QMetaObject::invokeMethod(self, [self, &result]() {
            result = self->aiAimTouchConfig();
        }, Qt::BlockingQueuedConnection);
        return result;
    }

    if (auto *convertgame = qobject_cast<InputConvertGame *>(m_inputConvert.data())) {
        return convertgame->aiAimTouchConfig();
    }
    return qsc::AiAimTouchConfig();
}

void Controller::setAiAimControlActive(bool active,
                                       quint64 sessionId,
                                       const qsc::ControlSemanticsContext &context)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, active, sessionId, context]() {
            setAiAimControlActive(active, sessionId, context);
        }, Qt::QueuedConnection);
        return;
    }

    if (auto *convertgame = qobject_cast<InputConvertGame *>(m_inputConvert.data())) {
        convertgame->setAiAimTouchActive(active, sessionId, context);
    }
}

void Controller::setAiAimControlActive(bool active,
                                       quint64 sessionId,
                                       const QSize &frameSize,
                                       const QSize &showSize)
{
    setAiAimControlActive(active, sessionId, qsc::ControlSemanticsContext::fromLegacy(frameSize, showSize));
}

void Controller::setAiAimCoexistWithManualView(bool coexist)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, coexist]() {
            setAiAimCoexistWithManualView(coexist);
        }, Qt::QueuedConnection);
        return;
    }

    if (auto *convertgame = qobject_cast<InputConvertGame *>(m_inputConvert.data())) {
        convertgame->setAiAimCoexistWithManualView(coexist);
    }
}

void Controller::setCustomKeymapActive(bool active)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, active]() {
            setCustomKeymapActive(active);
        }, Qt::QueuedConnection);
        return;
    }

    if (auto *convertgame = qobject_cast<InputConvertGame *>(m_inputConvert.data())) {
        convertgame->setCustomKeymapActive(active);
    }
}

void Controller::releaseAllTouchesForReset()
{
    if (thread() != QThread::currentThread()) {
        if (!thread() || !thread()->isRunning()) {
            return;
        }
        QMetaObject::invokeMethod(this, [this]() {
            releaseAllTouchesForReset();
        }, Qt::BlockingQueuedConnection);
        return;
    }

    if (auto *convertgame = qobject_cast<InputConvertGame *>(m_inputConvert.data())) {
        convertgame->releaseAllTouchesForReset();
    }
}

void Controller::updateScript(QString gameScript)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, gameScript]() {
            updateScript(gameScript);
        }, Qt::QueuedConnection);
        return;
    }

    if (m_inputConvert) {
        if (auto *convertgame = qobject_cast<InputConvertGame *>(m_inputConvert.data())) {
            convertgame->releaseAllTouchesForReset();
        }
        delete m_inputConvert;
    }
    if (!gameScript.isEmpty()) {
        InputConvertGame *convertgame = new InputConvertGame(this);
        convertgame->setSteerPidTuningProfile(m_steerPidTuningProfile);
        convertgame->loadKeyMap(gameScript);
        m_inputConvert = convertgame;
    } else {
        m_inputConvert = new InputConvertNormal(this);
    }
    Q_ASSERT(m_inputConvert);
    connect(m_inputConvert, &InputConvertBase::grabCursor, this, &Controller::grabCursor);
    connect(m_inputConvert,
            &InputConvertBase::viewControlTouchDelta,
            this,
            &Controller::viewControlTouchDelta);
}

bool Controller::isCurrentCustomKeymap()
{
    if (thread() != QThread::currentThread()) {
        bool result = false;
        if (!thread() || !thread()->isRunning()) {
            return result;
        }
        QMetaObject::invokeMethod(this, [this, &result]() {
            result = isCurrentCustomKeymap();
        }, Qt::BlockingQueuedConnection);
        return result;
    }

    if (!m_inputConvert) {
        return false;
    }

    return m_inputConvert->isCurrentCustomKeymap();
}

void Controller::setSteerPidTuningProfile(const SteerPidTuningProfile &profile)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, profile]() {
            setSteerPidTuningProfile(profile);
        }, Qt::QueuedConnection);
        return;
    }

    m_steerPidTuningProfile = sanitizeSteerPidTuningProfile(profile);
    if (auto *convertgame = qobject_cast<InputConvertGame *>(m_inputConvert.data())) {
        convertgame->setSteerPidTuningProfile(m_steerPidTuningProfile);
    }
}

void Controller::postBackOrScreenOn(bool down)
{
    ControlMsg *controlMsg = new ControlMsg(ControlMsg::CMT_BACK_OR_SCREEN_ON);
    controlMsg->setBackOrScreenOnData(down);
    if (!controlMsg) {
        return;
    }
    postControlMsg(controlMsg);
}

void Controller::postGoHome()
{
    postKeyCodeClick(AKEYCODE_HOME);
}

void Controller::postGoMenu()
{
    postKeyCodeClick(AKEYCODE_MENU);
}

void Controller::postGoBack()
{
    postKeyCodeClick(AKEYCODE_BACK);
}

void Controller::postAppSwitch()
{
    postKeyCodeClick(AKEYCODE_APP_SWITCH);
}

void Controller::postPower()
{
    postKeyCodeClick(AKEYCODE_POWER);
}

void Controller::postVolumeUp()
{
    postKeyCodeClick(AKEYCODE_VOLUME_UP);
}

void Controller::postVolumeDown()
{
    postKeyCodeClick(AKEYCODE_VOLUME_DOWN);
}

void Controller::copy()
{
    postKeyCodeClick(AKEYCODE_COPY);
}

void Controller::cut()
{
    postKeyCodeClick(AKEYCODE_CUT);
}

void Controller::expandNotificationPanel()
{
    ControlMsg *controlMsg = new ControlMsg(ControlMsg::CMT_EXPAND_NOTIFICATION_PANEL);
    if (!controlMsg) {
        return;
    }
    postControlMsg(controlMsg);
}

void Controller::collapsePanel()
{
    ControlMsg *controlMsg = new ControlMsg(ControlMsg::CMT_COLLAPSE_PANELS);
    if (!controlMsg) {
        return;
    }
    postControlMsg(controlMsg);
}

void Controller::requestDeviceClipboard()
{
    ControlMsg *controlMsg = new ControlMsg(ControlMsg::CMT_GET_CLIPBOARD);
    if (!controlMsg) {
        return;
    }
    postControlMsg(controlMsg);
}

void Controller::getDeviceClipboard(bool cut)
{
    ControlMsg *controlMsg = new ControlMsg(ControlMsg::CMT_GET_CLIPBOARD);
    if (!controlMsg) {
        return;
    }
    ControlMsg::GetClipboardCopyKey copyKey = cut ? ControlMsg::GCCK_CUT : ControlMsg::GCCK_COPY;
    controlMsg->setGetClipboardMsgData(copyKey);
    postControlMsg(controlMsg);
}

void Controller::setDeviceClipboard(bool pause)
{
    if (QApplication::instance() && QThread::currentThread() != QApplication::instance()->thread()) {
        QPointer<Controller> self(this);
        QMetaObject::invokeMethod(QApplication::instance(), [self, pause]() {
            if (self) {
                self->setDeviceClipboard(pause);
            }
        }, Qt::QueuedConnection);
        return;
    }

    QClipboard *board = QApplication::clipboard();
    QString text = board->text();
    postSetDeviceClipboardText(text, pause);
}

void Controller::postSetDeviceClipboardText(QString text, bool pause)
{
    ControlMsg *controlMsg = new ControlMsg(ControlMsg::CMT_SET_CLIPBOARD);
    if (!controlMsg) {
        return;
    }
    controlMsg->setSetClipboardMsgData(text, pause);
    postControlMsg(controlMsg);
}

void Controller::clipboardPaste()
{
    if (QApplication::instance() && QThread::currentThread() != QApplication::instance()->thread()) {
        QPointer<Controller> self(this);
        QMetaObject::invokeMethod(QApplication::instance(), [self]() {
            if (self) {
                self->clipboardPaste();
            }
        }, Qt::QueuedConnection);
        return;
    }

    QClipboard *board = QApplication::clipboard();
    QString text = board->text();
    postTextInput(text);
}

void Controller::postTextInput(QString text)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, text]() {
            postTextInput(text);
        }, Qt::QueuedConnection);
        return;
    }

    ControlMsg *controlMsg = new ControlMsg(ControlMsg::CMT_INJECT_TEXT);
    if (!controlMsg) {
        return;
    }
    controlMsg->setInjectTextMsgData(text);
    postControlMsg(controlMsg);
}

void Controller::setDisplayPower(bool on)
{
    ControlMsg *controlMsg = new ControlMsg(ControlMsg::CMT_SET_DISPLAY_POWER);
    if (!controlMsg) {
        return;
    }
    controlMsg->setDisplayPowerData(on);
    postControlMsg(controlMsg);
}

void Controller::mouseEvent(const qsc::MouseInputSnapshot &from, const qsc::ControlSemanticsContext &context)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, from, context]() {
            mouseEvent(from, context);
        }, Qt::QueuedConnection);
        return;
    }

    if (m_inputConvert) {
        m_inputConvert->mouseEvent(from, context);
    }
}

void Controller::mouseEvent(const qsc::MouseInputSnapshot &from, const QSize &frameSize, const QSize &showSize)
{
    mouseEvent(from, qsc::ControlSemanticsContext::fromLegacy(frameSize, showSize));
}

void Controller::mouseEvent(const QMouseEvent *from, const QSize &frameSize, const QSize &showSize)
{
    if (!from) {
        return;
    }
    mouseEvent(qsc::MouseInputSnapshot::fromEvent(*from), frameSize, showSize);
}

void Controller::mouseRawRelativeEvent(const QPointF &delta, const qsc::ControlSemanticsContext &context)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, delta, context]() {
            mouseRawRelativeEvent(delta, context);
        }, Qt::QueuedConnection);
        return;
    }

    if (m_inputConvert) {
        m_inputConvert->mouseRawRelativeEvent(delta, context);
    }
}

void Controller::mouseRawRelativeEvent(const QPointF &delta, const QSize &frameSize, const QSize &showSize)
{
    mouseRawRelativeEvent(delta, qsc::ControlSemanticsContext::fromLegacy(frameSize, showSize));
}

void Controller::wheelEvent(const qsc::WheelInputSnapshot &from, const qsc::ControlSemanticsContext &context)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, from, context]() {
            wheelEvent(from, context);
        }, Qt::QueuedConnection);
        return;
    }

    if (m_inputConvert) {
        m_inputConvert->wheelEvent(from, context);
    }
}

void Controller::wheelEvent(const qsc::WheelInputSnapshot &from, const QSize &frameSize, const QSize &showSize)
{
    wheelEvent(from, qsc::ControlSemanticsContext::fromLegacy(frameSize, showSize));
}

void Controller::wheelEvent(const QWheelEvent *from, const QSize &frameSize, const QSize &showSize)
{
    if (!from) {
        return;
    }
    wheelEvent(qsc::WheelInputSnapshot::fromEvent(*from), frameSize, showSize);
}

void Controller::keyEvent(const qsc::KeyInputSnapshot &from, const qsc::ControlSemanticsContext &context)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, from, context]() {
            keyEvent(from, context);
        }, Qt::QueuedConnection);
        return;
    }

    if (m_inputConvert) {
        m_inputConvert->keyEvent(from, context);
    }
}

void Controller::keyEvent(const qsc::KeyInputSnapshot &from, const QSize &frameSize, const QSize &showSize)
{
    keyEvent(from, qsc::ControlSemanticsContext::fromLegacy(frameSize, showSize));
}

void Controller::keyEvent(const QKeyEvent *from, const QSize &frameSize, const QSize &showSize)
{
    if (!from) {
        return;
    }
    keyEvent(qsc::KeyInputSnapshot::fromEvent(*from), frameSize, showSize);
}

bool Controller::event(QEvent *event)
{
    if (event && static_cast<ControlMsg::Type>(event->type()) == ControlMsg::Control) {
        ControlMsg *controlMsg = dynamic_cast<ControlMsg *>(event);
        if (controlMsg) {
            sendControl(controlMsg->serializeData());
        }
        return true;
    }
    return QObject::event(event);
}

bool Controller::sendControl(const QByteArray &buffer)
{
    if (buffer.isEmpty()) {
        return false;
    }
    qint32 len = 0;
    if (m_sendData) {
        len = static_cast<qint32>(m_sendData(buffer));
    }
    return len == buffer.length() ? true : false;
}

void Controller::postKeyCodeClick(AndroidKeycode keycode)
{
    ControlMsg *controlEventDown = new ControlMsg(ControlMsg::CMT_INJECT_KEYCODE);
    if (!controlEventDown) {
        return;
    }
    controlEventDown->setInjectKeycodeMsgData(AKEY_EVENT_ACTION_DOWN, keycode, 0, AMETA_NONE);
    postControlMsg(controlEventDown);

    ControlMsg *controlEventUp = new ControlMsg(ControlMsg::CMT_INJECT_KEYCODE);
    if (!controlEventUp) {
        return;
    }
    controlEventUp->setInjectKeycodeMsgData(AKEY_EVENT_ACTION_UP, keycode, 0, AMETA_NONE);
    postControlMsg(controlEventUp);
}
