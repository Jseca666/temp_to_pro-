#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QMetaObject>
#include <QMetaType>
#include <QMessageBox>
#include <QMutexLocker>
#include <QTextStream>
#include <QThread>
#include <QTimer>

#include <vector>

#include "controller.h"
#include "diagnosticsloggate.h"
#include "devicemsg.h"
#include "decoder.h"
#include "device.h"
#include "filehandler.h"
#include "recorder.h"
#include "server.h"
#include "demuxer.h"
#include "../../../diagnostics/asyncboundedlogwriter.h"

namespace qsc {

namespace {

void appendDeviceLifecycleLog(const QString &line)
{
    if (!qsc::diagnostics::systemLogEnabled()) {
        return;
    }
    qsc::diagnostics::enqueueLine(QCoreApplication::applicationDirPath() + QStringLiteral("/video_latency_live.log"),
                                  QDateTime::currentDateTime().toString(Qt::ISODateWithMs) + QLatin1Char(' ') + line);
}

}

Device::Device(DeviceParams params, QObject *parent) : IDevice(parent), m_params(params)
{
    qRegisterMetaType<MouseInputSnapshot>("qsc::MouseInputSnapshot");
    qRegisterMetaType<WheelInputSnapshot>("qsc::WheelInputSnapshot");
    qRegisterMetaType<KeyInputSnapshot>("qsc::KeyInputSnapshot");
    qRegisterMetaType<ControlSemanticsContext>("qsc::ControlSemanticsContext");

    if (!params.display && !m_params.recordFile) {
        qCritical("not display must be recorded");
        return;
    }

    m_stream = new Demuxer(this);
    m_stream->setStreamRole(m_params.streamRole);
    m_server = new Server(this);

    if (params.display) {
        m_decoder = new Decoder([this](int width, int height, uint8_t* dataY, uint8_t* dataU, uint8_t* dataV,
                                        int linesizeY, int linesizeU, int linesizeV, qint64 framePtsUs) {
            const std::vector<DeviceObserver*> observers = snapshotDeviceObservers();
            for (const auto& item : observers) {
                if (item) {
                    item->onFrame(width, height, dataY, dataU, dataV, linesizeY, linesizeU, linesizeV, framePtsUs);
                }
            }
        }, [this](const GpuVideoFrame &frame) {
            enqueueGpuFrameForObservers(frame);
        }, this);
        m_decoder->setStreamRole(m_params.streamRole);
        m_decoder->setRenderExpiredFrames(params.renderExpiredFrames);
    }

    if (params.control) {
        m_fileHandler = new FileHandler(this);
        QPointer<Server> server = m_server;
        m_controller = new Controller([server](const QByteArray& buffer) -> qint64 {
            if (buffer.isEmpty() || !server) {
                return 0;
            }
            return server->writeControlSocket(buffer);
        }, params.gameScript);
        startControlThread();
    }

    if (m_params.recordFile && !m_params.recordPath.trimmed().isEmpty()) {
        QString absFilePath;
        QString fileDir(m_params.recordPath);
        if (!fileDir.isEmpty()) {
            QDateTime dateTime = QDateTime::currentDateTime();
            QString fileName = dateTime.toString("_yyyyMMdd_hhmmss_zzz");
            fileName = m_params.serial + fileName;
            fileName.replace(":", "_");
            fileName.replace(".", "_");
            fileName += ("." + m_params.recordFileFormat);
            QDir dir(fileDir);
            if (!dir.exists()) {
                if (!dir.mkpath(fileDir)) {
                    qCritical() << QString("Failed to create the save folder: %1").arg(fileDir);
                }
            }
            absFilePath = dir.absoluteFilePath(fileName);
        }
        m_recorder = new Recorder(absFilePath, this);
    }
    initSignals();
}

Device::~Device()
{
    Device::disconnectDevice();
}

void Device::startControlThread()
{
    if (!m_controller || m_controlThread) {
        return;
    }

    QThread *thread = new QThread();
    thread->setObjectName(QStringLiteral("qsc-control-%1").arg(m_params.serial));
    m_controller->moveToThread(thread);
    connect(this,
            &Device::scriptMouseInput,
            m_controller.data(),
            static_cast<void (Controller::*)(const MouseInputSnapshot &, const ControlSemanticsContext &)>(&Controller::mouseEvent),
            Qt::QueuedConnection);
    connect(this,
            &Device::scriptRawMouseInput,
            m_controller.data(),
            static_cast<void (Controller::*)(const QPointF &, const ControlSemanticsContext &)>(&Controller::mouseRawRelativeEvent),
            Qt::QueuedConnection);
    connect(this,
            &Device::scriptWheelInput,
            m_controller.data(),
            static_cast<void (Controller::*)(const WheelInputSnapshot &, const ControlSemanticsContext &)>(&Controller::wheelEvent),
            Qt::QueuedConnection);
    connect(this,
            &Device::scriptKeyInput,
            m_controller.data(),
            static_cast<void (Controller::*)(const KeyInputSnapshot &, const ControlSemanticsContext &)>(&Controller::keyEvent),
            Qt::QueuedConnection);
    connect(this,
            &Device::scriptAiViewControlDelta,
            m_controller.data(),
            static_cast<void (Controller::*)(const QPointF &, const ControlSemanticsContext &, quint64)>(&Controller::postAiViewControlDelta),
            Qt::QueuedConnection);
    connect(this,
            &Device::scriptAiAimControlActive,
            m_controller.data(),
            static_cast<void (Controller::*)(bool, quint64, const ControlSemanticsContext &)>(&Controller::setAiAimControlActive),
            Qt::QueuedConnection);
    connect(thread, &QThread::finished, m_controller, &QObject::deleteLater);
    m_controlThread = thread;
    m_scriptInputReady.store(true, std::memory_order_release);
    thread->start();
}

void Device::stopControlThread()
{
    QThread *thread = m_controlThread;
    QPointer<Controller> controller = m_controller;
    m_scriptInputReady.store(false, std::memory_order_release);
    m_controlThread = Q_NULLPTR;
    m_controller = Q_NULLPTR;

    if (!thread) {
        if (controller) {
            controller->deleteLater();
        }
        return;
    }

    if (thread == QThread::currentThread()) {
        if (controller) {
            controller->deleteLater();
        }
        thread->quit();
        return;
    }

    thread->quit();
    thread->wait();
    delete thread;
}

void Device::setUserData(void *data)
{
    m_userData = data;
}

void *Device::getUserData()
{
    return m_userData;
}

void Device::registerDeviceObserver(DeviceObserver *observer)
{
    QMutexLocker locker(&m_deviceObserversMutex);
    m_deviceObservers.insert(observer);
}

void Device::deRegisterDeviceObserver(DeviceObserver *observer)
{
    QMutexLocker locker(&m_deviceObserversMutex);
    m_deviceObservers.erase(observer);
}

std::vector<DeviceObserver*> Device::snapshotDeviceObservers()
{
    std::vector<DeviceObserver*> observers;
    QMutexLocker locker(&m_deviceObserversMutex);
    observers.reserve(m_deviceObservers.size());
    for (const auto& item : m_deviceObservers) {
        if (item) {
            observers.push_back(item);
        }
    }
    return observers;
}

void Device::enqueueGpuFrameForObservers(const GpuVideoFrame &frame)
{
    if (!frame.isValid()) {
        return;
    }

    bool hasUiThreadObservers = false;
    {
        const std::vector<DeviceObserver*> observers = snapshotDeviceObservers();
        for (const auto& item : observers) {
            if (!item) {
                continue;
            }
            if (item->acceptsGpuFrameOnDecoderThread()) {
                item->onGpuFrame(frame);
            } else {
                hasUiThreadObservers = true;
            }
        }
    }

    if (!hasUiThreadObservers) {
        return;
    }

    bool queueDelivery = false;
    {
        QMutexLocker locker(&m_pendingGpuFrameMutex);
        m_pendingGpuFrame = frame;
        if (!m_gpuFrameDeliveryQueued) {
            m_gpuFrameDeliveryQueued = true;
            queueDelivery = true;
        }
    }

    if (!queueDelivery) {
        return;
    }

    QPointer<Device> self(this);
    QMetaObject::invokeMethod(this, [self]() {
        if (self) {
            self->deliverPendingGpuFrame();
        }
    }, Qt::QueuedConnection);
}

void Device::deliverPendingGpuFrame()
{
    GpuVideoFrame frame;
    {
        QMutexLocker locker(&m_pendingGpuFrameMutex);
        frame = m_pendingGpuFrame;
        m_pendingGpuFrame = GpuVideoFrame();
        m_gpuFrameDeliveryQueued = false;
    }

    if (!frame.isValid()) {
        return;
    }

    std::vector<DeviceObserver*> uiThreadObservers;
    {
        QMutexLocker locker(&m_deviceObserversMutex);
        for (const auto& item : m_deviceObservers) {
            if (item && !item->acceptsGpuFrameOnDecoderThread()) {
                uiThreadObservers.push_back(item);
            }
        }
    }

    for (const auto& item : uiThreadObservers) {
        item->onGpuFrame(frame);
    }
}

const QString &Device::getSerial()
{
    return m_params.serial;
}

void Device::updateScript(QString script)
{
    if (m_controller) {
        m_controller->updateScript(script);
    }
}

void Device::setSteerPidTuningProfile(const SteerPidTuningProfile &profile)
{
    if (m_controller) {
        m_controller->setSteerPidTuningProfile(profile);
    }
}

void Device::screenshot()
{
    if (!m_decoder) {
        return;
    }

    // screenshot
    m_decoder->peekFrame([this](int width, int height, uint8_t* dataRGB32) {
       saveFrame(width, height, dataRGB32);
    });
}

void Device::showTouch(bool show)
{
    AdbProcess *adb = new qsc::AdbProcess();
    if (!adb) {
        return;
    }
    connect(adb, &qsc::AdbProcess::adbProcessResult, this, [this](qsc::AdbProcess::ADB_EXEC_RESULT processResult) {
        if (AdbProcess::AER_SUCCESS_START != processResult) {
            sender()->deleteLater();
        }
    });
    adb->setShowTouchesEnabled(getSerial(), show);

    qInfo() << getSerial() << " show touch " << (show ? "enable" : "disable");
}

bool Device::isReversePort(quint16 port)
{
    if (m_server && m_server->isReverse() && port == m_server->getParams().localPort) {
        return true;
    }

    return false;
}

void Device::initSignals()
{
    if (m_controller) {
        connect(m_controller, &Controller::grabCursor, this, [this](bool grab){
            const std::vector<DeviceObserver*> observers = snapshotDeviceObservers();
            for (const auto& item : observers) {
                item->grabCursor(grab);
            }
        });
        connect(m_controller, &Controller::viewControlTouchDelta, this,
                [this](const QPointF &touchDeltaNorm, quint64 elapsedUs) {
            const std::vector<DeviceObserver*> observers = snapshotDeviceObservers();
            for (const auto& item : observers) {
                item->viewControlTouchDelta(touchDeltaNorm, elapsedUs);
            }
        });
    }
    if (m_fileHandler) {
        connect(m_fileHandler, &FileHandler::fileHandlerResult, this, [this](FileHandler::FILE_HANDLER_RESULT processResult, bool isApk) {
            QString tipsType = "";
            if (isApk) {
                tipsType = "install apk";
            } else {
                tipsType = "file transfer";
            }
            QString tips;
            if (FileHandler::FAR_IS_RUNNING == processResult) {
                tips = QString("wait current %1 to complete").arg(tipsType);
            }
            if (FileHandler::FAR_SUCCESS_EXEC == processResult) {
                tips = QString("%1 complete, save in %2").arg(tipsType).arg(m_params.pushFilePath);
            }
            if (FileHandler::FAR_ERROR_EXEC == processResult) {
                tips = QString("%1 failed").arg(tipsType);
            }
            qInfo() << tips;
        });
    }

    if (m_server) {
        connect(m_server, &Server::serverStarted, this, [this](bool success, const QString &deviceName, const QSize &size) {
            m_serverStartSuccess = success;
            emit deviceConnected(success, m_params.serial, deviceName, size);
            if (success) {
                double diff = m_startTimeCount.elapsed() / 1000.0;
                qInfo() << QString("server start finish in %1s").arg(diff).toStdString().c_str();

                // init recorder
                if (m_recorder) {
                    m_recorder->setFrameSize(size);
                    if (!m_recorder->open()) {
                        qCritical("Could not open recorder");
                    }

                    if (!m_recorder->startRecorder()) {
                        qCritical("Could not start recorder");
                    }
                }

                // init decoder
                if (m_decoder) {
                    m_decoder->open();
                }

                // init stream
                m_stream->installVideoSocket(m_server->removeVideoSocket());
                m_stream->setFrameSize(size);
                m_stream->startDecode();

                // recv device msg
                if (m_controller && m_server->getControlSocket()) {
                    connect(m_server->getControlSocket(), &QTcpSocket::readyRead, this, [this](){
                        if (!m_controller) {
                            return;
                        }

                        auto controlSocket = m_server->getControlSocket();
                        if (!controlSocket) {
                            return;
                        }
                        while (controlSocket->bytesAvailable()) {
                            QByteArray byteArray = controlSocket->peek(controlSocket->bytesAvailable());
                            DeviceMsg deviceMsg;
                            qint32 consume = deviceMsg.deserialize(byteArray);
                            if (0 >= consume) {
                                break;
                            }
                            controlSocket->read(consume);
                            m_controller->recvDeviceMsg(&deviceMsg);
                        }
                    });
                }

                // 显示界面时才自动息屏（m_params.display）
                if (m_params.closeScreen && m_params.display && m_controller) {
                    m_controller->setDisplayPower(false);
                }
            } else {
                m_server->stop();
            }
        });
        connect(m_server, &Server::serverStoped, this, [this]() {
            appendDeviceLifecycleLog(QStringLiteral("device disconnect source=server_stopped serial=%1")
                                          .arg(m_params.serial));
            disconnectDevice();
            qDebug() << "server process stop";
        });
    }

    if (m_stream) {
        connect(m_stream, &Demuxer::onStreamStop, this, [this]() {
            appendDeviceLifecycleLog(QStringLiteral("device disconnect source=stream_stop serial=%1")
                                          .arg(m_params.serial));
            disconnectDevice();
            qDebug() << "stream thread stop";
        });
        connect(m_stream, &Demuxer::getFrame, this, [this](AVPacket *packet) {
            if (m_decoder && !m_decoder->push(packet)) {
                qCritical("Could not send packet to decoder");
            }

            if (m_recorder && !m_recorder->push(packet)) {
                qCritical("Could not send packet to recorder");
            }
        }, Qt::DirectConnection);
        connect(m_stream, &Demuxer::getConfigFrame, this, [this](AVPacket *packet) {
            if (m_recorder && !m_recorder->push(packet)) {
                qCritical("Could not send config packet to recorder");
            }
        }, Qt::DirectConnection);
    }

    if (m_decoder) {
        connect(m_decoder, &Decoder::updateFPS, this, [this](quint32 fps) {
            const std::vector<DeviceObserver*> observers = snapshotDeviceObservers();
            for (const auto& item : observers) {
                item->updateFPS(fps);
            }
        });
    }
}

bool Device::connectDevice()
{
    if (!m_server || m_serverStartSuccess) {
        return false;
    }

    // fix: macos cant recv finished signel, timer is ok
    QTimer::singleShot(0, this, [this]() {
        m_startTimeCount.start();
        // max size support 480p 720p 1080p 设备原生分辨率
        // support wireless connect, example:
        //m_server->start("192.168.0.174:5555", 27183, m_maxSize, m_bitRate, "");
        // only one devices, serial can be null
        // mark: crop input format: "width:height:x:y" or "" for no crop, for example: "100:200:0:0"
        Server::ServerParams params;
        params.serverLocalPath = m_params.serverLocalPath;
        params.serverRemotePath = m_params.serverRemotePath;
        params.serial = m_params.serial;
        params.localPort = m_params.localPort;
        params.maxSize = m_params.maxSize;
        params.bitRate = m_params.bitRate;
        params.maxFps = m_params.maxFps;
        params.useReverse = m_params.useReverse;
        params.captureOrientationLock = m_params.captureOrientationLock;
        params.captureOrientation = m_params.captureOrientation;
        params.stayAwake = m_params.stayAwake;
        params.serverVersion = m_params.serverVersion;
        params.logLevel = m_params.logLevel;
        params.codecOptions = m_params.codecOptions;
        params.codecName = m_params.codecName;
        params.scid = m_params.scid;
        params.touchModeUhid = m_params.touchModeUhid;
        params.cleanupAllOnStart = m_params.cleanupAllOnStart;
        params.cleanupAllOnStop = m_params.cleanupAllOnStop;

        params.crop = "";
        params.control = m_params.control;
        m_server->start(params);
    });

    return true;
}

void Device::disconnectDevice()
{
    releaseAllTouchesForReset();
    clearPendingControlDeltas();
    stopControlThread();
    {
        QMutexLocker locker(&m_pendingGpuFrameMutex);
        m_pendingGpuFrame = GpuVideoFrame();
        m_gpuFrameDeliveryQueued = false;
    }

    if (!m_server) {
        return;
    }
    m_server->stop();
    m_server = Q_NULLPTR;

    if (m_stream) {
        m_stream->stopDecode();
    }

    // server must stop before decoder, because decoder block main thread
    if (m_decoder) {
        m_decoder->close();
    }

    if (m_recorder) {
        if (m_recorder->isRunning()) {
            m_recorder->stopRecorder();
            m_recorder->wait();
        }
        m_recorder->close();
    }

    if (m_serverStartSuccess) {
        emit deviceDisconnected(m_params.serial);
    }
    m_serverStartSuccess = false;
}

void Device::releaseAllTouchesForReset()
{
    QPointer<Controller> controller = m_controller;
    if (!controller) {
        return;
    }
    controller->releaseAllTouchesForReset();
}

void Device::postGoBack()
{
    if (!m_controller) {
        return;
    }
    m_controller->postGoBack();

    for (const auto& item : m_deviceObservers) {
        item->postGoBack();
    }
}

void Device::postGoHome()
{
    if (!m_controller) {
        return;
    }
    m_controller->postGoHome();

    for (const auto& item : m_deviceObservers) {
        item->postGoHome();
    }
}

void Device::postGoMenu()
{
    if (!m_controller) {
        return;
    }
    m_controller->postGoMenu();

    for (const auto& item : m_deviceObservers) {
        item->postGoMenu();
    }
}

void Device::postAppSwitch()
{
    if (!m_controller) {
        return;
    }
    m_controller->postAppSwitch();

    for (const auto& item : m_deviceObservers) {
        item->postAppSwitch();
    }
}

void Device::postPower()
{
    if (!m_controller) {
        return;
    }
    m_controller->postPower();

    for (const auto& item : m_deviceObservers) {
        item->postPower();
    }
}

void Device::postVolumeUp()
{
    if (!m_controller) {
        return;
    }
    m_controller->postVolumeUp();

    for (const auto& item : m_deviceObservers) {
        item->postVolumeUp();
    }
}

void Device::postVolumeDown()
{
    if (!m_controller) {
        return;
    }
    m_controller->postVolumeDown();

    for (const auto& item : m_deviceObservers) {
        item->postVolumeDown();
    }
}

void Device::postCopy()
{
    if (!m_controller) {
        return;
    }
    m_controller->copy();

    for (const auto& item : m_deviceObservers) {
        item->postCopy();
    }
}

void Device::postCut()
{
    if (!m_controller) {
        return;
    }
    m_controller->cut();

    for (const auto& item : m_deviceObservers) {
        item->postCut();
    }
}

void Device::setDisplayPower(bool on)
{
    if (!m_controller) {
        return;
    }
    m_controller->setDisplayPower(on);

    for (const auto& item : m_deviceObservers) {
        item->setDisplayPower(on);
    }
}

void Device::expandNotificationPanel()
{
    if (!m_controller) {
        return;
    }
    m_controller->expandNotificationPanel();

    for (const auto& item : m_deviceObservers) {
        item->expandNotificationPanel();
    }
}

void Device::collapsePanel()
{
    if (!m_controller) {
        return;
    }
    m_controller->collapsePanel();

    for (const auto& item : m_deviceObservers) {
        item->collapsePanel();
    }
}

void Device::postBackOrScreenOn(bool down)
{
    if (!m_controller) {
        return;
    }
    m_controller->postBackOrScreenOn(down);

    for (const auto& item : m_deviceObservers) {
        item->postBackOrScreenOn(down);
    }
}

void Device::postTextInput(QString &text)
{
    if (!m_controller) {
        return;
    }
    m_controller->postTextInput(text);

    for (const auto& item : m_deviceObservers) {
        item->postTextInput(text);
    }
}

void Device::requestDeviceClipboard()
{
    if (!m_controller) {
        return;
    }
    m_controller->requestDeviceClipboard();

    for (const auto& item : m_deviceObservers) {
        item->requestDeviceClipboard();
    }
}

void Device::setDeviceClipboard(bool pause)
{
    if (!m_controller) {
        return;
    }
    m_controller->setDeviceClipboard(pause);

    for (const auto& item : m_deviceObservers) {
        item->setDeviceClipboard(pause);
    }
}

void Device::clipboardPaste()
{
    if (!m_controller) {
        return;
    }
    m_controller->clipboardPaste();

    for (const auto& item : m_deviceObservers) {
        item->clipboardPaste();
    }
}

void Device::pushFileRequest(const QString &file, const QString &devicePath)
{
    if (!m_fileHandler) {
        return;
    }
    m_fileHandler->onPushFileRequest(getSerial(), file, devicePath);

    for (const auto& item : m_deviceObservers) {
        item->pushFileRequest(file, devicePath);
    }
}

void Device::installApkRequest(const QString &apkFile)
{
    if (!m_fileHandler) {
        return;
    }
    m_fileHandler->onInstallApkRequest(getSerial(), apkFile);

    for (const auto& item : m_deviceObservers) {
        item->installApkRequest(apkFile);
    }
}

void Device::mouseEvent(const MouseInputSnapshot &from, const ControlSemanticsContext &context)
{
    if (!m_scriptInputReady.load(std::memory_order_acquire)) {
        return;
    }
    emit scriptMouseInput(from, context);

    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, from, context]() {
            notifyMouseObservers(from, context);
        }, Qt::QueuedConnection);
        return;
    }

    notifyMouseObservers(from, context);
}

void Device::mouseEvent(const MouseInputSnapshot &from, const QSize &frameSize, const QSize &showSize)
{
    mouseEvent(from, ControlSemanticsContext::fromLegacy(frameSize, showSize));
}

void Device::mouseEvent(const QMouseEvent *from, const QSize &frameSize, const QSize &showSize)
{
    if (!from) {
        return;
    }
    mouseEvent(MouseInputSnapshot::fromEvent(*from), frameSize, showSize);
}

void Device::mouseRawRelativeEvent(const QPointF &delta, const ControlSemanticsContext &context)
{
    if (!m_scriptInputReady.load(std::memory_order_acquire)) {
        return;
    }
    queueManualRawRelativeDelta(delta, context);

    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, delta, context]() {
            notifyRawMouseObservers(delta, context);
        }, Qt::QueuedConnection);
        return;
    }

    notifyRawMouseObservers(delta, context);
}

void Device::mouseRawRelativeEvent(const QPointF &delta, const QSize &frameSize, const QSize &showSize)
{
    mouseRawRelativeEvent(delta, ControlSemanticsContext::fromLegacy(frameSize, showSize));
}

void Device::postManualRawRelativeDelta(const QPointF &delta, const ControlSemanticsContext &context)
{
    if (!m_scriptInputReady.load(std::memory_order_acquire)) {
        return;
    }
    queueManualRawRelativeDelta(delta, context);
}

void Device::postManualRawRelativeDelta(const QPointF &delta, const QSize &frameSize, const QSize &showSize)
{
    postManualRawRelativeDelta(delta, ControlSemanticsContext::fromLegacy(frameSize, showSize));
}

void Device::queueManualRawRelativeDelta(const QPointF &delta, const ControlSemanticsContext &context)
{
    QPointer<Controller> controller = m_controller;
    if (!controller) {
        return;
    }

    bool shouldPost = false;
    {
        QMutexLocker locker(&m_controlDeltaMutex);
        m_pendingManualRawDelta += delta;
        m_pendingManualRawContext = context;
        m_hasPendingManualRawDelta = true;
        if (!m_manualRawDeltaQueued) {
            m_manualRawDeltaQueued = true;
            shouldPost = true;
        }
    }

    if (!shouldPost) {
        return;
    }

    QPointer<Device> self(this);
    QMetaObject::invokeMethod(controller.data(), [self, controller]() {
        if (self) {
            self->drainManualRawRelativeDelta(controller);
        }
    }, Qt::QueuedConnection);
}

void Device::drainManualRawRelativeDelta(const QPointer<Controller> &controller)
{
    QPointF delta;
    ControlSemanticsContext context;
    {
        QMutexLocker locker(&m_controlDeltaMutex);
        if (!m_hasPendingManualRawDelta) {
            m_manualRawDeltaQueued = false;
            return;
        }
        delta = m_pendingManualRawDelta;
        context = m_pendingManualRawContext;
        m_pendingManualRawDelta = QPointF();
        m_pendingManualRawContext = ControlSemanticsContext();
        m_hasPendingManualRawDelta = false;
        m_manualRawDeltaQueued = false;
    }

    if (controller && m_scriptInputReady.load(std::memory_order_acquire)) {
        controller->mouseRawRelativeEvent(delta, context);
    }
}

void Device::queueAiViewControlDelta(const QPointF &deltaNorm,
                                     const ControlSemanticsContext &context,
                                     quint64 sessionId)
{
    QPointer<Controller> controller = m_controller;
    if (!controller) {
        return;
    }

    bool shouldPost = false;
    {
        QMutexLocker locker(&m_controlDeltaMutex);
        if (m_hasPendingAiViewDelta && m_pendingAiViewSessionId != sessionId) {
            m_pendingAiViewDelta = QPointF();
        }
        m_pendingAiViewDelta += deltaNorm;
        m_pendingAiViewContext = context;
        m_pendingAiViewSessionId = sessionId;
        m_hasPendingAiViewDelta = true;
        if (!m_aiViewDeltaQueued) {
            m_aiViewDeltaQueued = true;
            shouldPost = true;
        }
    }

    if (!shouldPost) {
        return;
    }

    QPointer<Device> self(this);
    QMetaObject::invokeMethod(controller.data(), [self, controller]() {
        if (self) {
            self->drainAiViewControlDelta(controller);
        }
    }, Qt::QueuedConnection);
}

void Device::drainAiViewControlDelta(const QPointer<Controller> &controller)
{
    QPointF delta;
    ControlSemanticsContext context;
    quint64 sessionId = 0;
    {
        QMutexLocker locker(&m_controlDeltaMutex);
        if (!m_hasPendingAiViewDelta) {
            m_aiViewDeltaQueued = false;
            return;
        }
        delta = m_pendingAiViewDelta;
        context = m_pendingAiViewContext;
        sessionId = m_pendingAiViewSessionId;
        m_pendingAiViewDelta = QPointF();
        m_pendingAiViewContext = ControlSemanticsContext();
        m_pendingAiViewSessionId = 0;
        m_hasPendingAiViewDelta = false;
        m_aiViewDeltaQueued = false;
    }

    if (controller && m_scriptInputReady.load(std::memory_order_acquire)) {
        controller->postAiViewControlDelta(delta, context, sessionId);
    }
}

void Device::clearPendingControlDeltas()
{
    QMutexLocker locker(&m_controlDeltaMutex);
    m_pendingManualRawDelta = QPointF();
    m_pendingManualRawContext = ControlSemanticsContext();
    m_hasPendingManualRawDelta = false;
    m_manualRawDeltaQueued = false;
    m_pendingAiViewDelta = QPointF();
    m_pendingAiViewContext = ControlSemanticsContext();
    m_pendingAiViewSessionId = 0;
    m_hasPendingAiViewDelta = false;
    m_aiViewDeltaQueued = false;
}

void Device::wheelEvent(const WheelInputSnapshot &from, const ControlSemanticsContext &context)
{
    if (!m_scriptInputReady.load(std::memory_order_acquire)) {
        return;
    }
    emit scriptWheelInput(from, context);

    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, from, context]() {
            notifyWheelObservers(from, context);
        }, Qt::QueuedConnection);
        return;
    }

    notifyWheelObservers(from, context);
}

void Device::wheelEvent(const WheelInputSnapshot &from, const QSize &frameSize, const QSize &showSize)
{
    wheelEvent(from, ControlSemanticsContext::fromLegacy(frameSize, showSize));
}

void Device::wheelEvent(const QWheelEvent *from, const QSize &frameSize, const QSize &showSize)
{
    if (!from) {
        return;
    }
    wheelEvent(WheelInputSnapshot::fromEvent(*from), frameSize, showSize);
}

void Device::keyEvent(const KeyInputSnapshot &from, const ControlSemanticsContext &context)
{
    if (!m_scriptInputReady.load(std::memory_order_acquire)) {
        return;
    }
    emit scriptKeyInput(from, context);

    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, from, context]() {
            notifyKeyObservers(from, context);
        }, Qt::QueuedConnection);
        return;
    }

    notifyKeyObservers(from, context);
}

void Device::keyEvent(const KeyInputSnapshot &from, const QSize &frameSize, const QSize &showSize)
{
    keyEvent(from, ControlSemanticsContext::fromLegacy(frameSize, showSize));
}

void Device::keyEvent(const QKeyEvent *from, const QSize &frameSize, const QSize &showSize)
{
    if (!from) {
        return;
    }
    keyEvent(KeyInputSnapshot::fromEvent(*from), frameSize, showSize);
}

void Device::notifyMouseObservers(const MouseInputSnapshot &from, const ControlSemanticsContext &context)
{
    for (const auto& item : m_deviceObservers) {
        item->mouseEvent(from, context);
    }
}

void Device::notifyRawMouseObservers(const QPointF &delta, const ControlSemanticsContext &context)
{
    for (const auto& item : m_deviceObservers) {
        item->mouseRawRelativeEvent(delta, context);
    }
}

void Device::notifyWheelObservers(const WheelInputSnapshot &from, const ControlSemanticsContext &context)
{
    for (const auto& item : m_deviceObservers) {
        item->wheelEvent(from, context);
    }
}

void Device::notifyKeyObservers(const KeyInputSnapshot &from, const ControlSemanticsContext &context)
{
    for (const auto& item : m_deviceObservers) {
        item->keyEvent(from, context);
    }
}

void Device::postAiViewControlDelta(const QPointF &deltaNorm,
                                    const ControlSemanticsContext &context,
                                    quint64 sessionId)
{
    if (!m_scriptInputReady.load(std::memory_order_acquire)) {
        return;
    }

    queueAiViewControlDelta(deltaNorm, context, sessionId);
}

void Device::postAiViewControlDelta(const QPointF &deltaNorm,
                                    const QSize &frameSize,
                                    const QSize &showSize,
                                    quint64 sessionId)
{
    postAiViewControlDelta(deltaNorm, ControlSemanticsContext::fromLegacy(frameSize, showSize), sessionId);
}

void Device::postAiTouchEvent(TouchAction action, const QPointF &framePosition, const QSize &frameSize, float pressure)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, action, framePosition, frameSize, pressure]() {
            postAiTouchEvent(action, framePosition, frameSize, pressure);
        }, Qt::QueuedConnection);
        return;
    }

    if (!m_controller) {
        return;
    }

    AndroidMotioneventAction motionAction = AMOTION_EVENT_ACTION_MOVE;
    switch (action) {
    case TouchAction::Down:
        motionAction = AMOTION_EVENT_ACTION_DOWN;
        break;
    case TouchAction::Up:
        motionAction = AMOTION_EVENT_ACTION_UP;
        break;
    case TouchAction::Move:
        motionAction = AMOTION_EVENT_ACTION_MOVE;
        break;
    }
    m_controller->postAiTouchEvent(motionAction, framePosition, frameSize, pressure);
}

AiAimTouchConfig Device::aiAimTouchConfig() const
{
    if (thread() != QThread::currentThread()) {
        AiAimTouchConfig result;
        auto *self = const_cast<Device *>(this);
        QMetaObject::invokeMethod(self, [self, &result]() {
            result = self->aiAimTouchConfig();
        }, Qt::BlockingQueuedConnection);
        return result;
    }

    if (!m_controller) {
        return AiAimTouchConfig();
    }
    return m_controller->aiAimTouchConfig();
}

void Device::setAiAimControlActive(bool active,
                                   quint64 sessionId,
                                   const ControlSemanticsContext &context)
{
    if (!m_scriptInputReady.load(std::memory_order_acquire)) {
        return;
    }

    if (!active) {
        clearPendingControlDeltas();
    }
    emit scriptAiAimControlActive(active, sessionId, context);
}

void Device::setAiAimControlActive(bool active,
                                   quint64 sessionId,
                                   const QSize &frameSize,
                                   const QSize &showSize)
{
    setAiAimControlActive(active, sessionId, ControlSemanticsContext::fromLegacy(frameSize, showSize));
}

void Device::setAiAimCoexistWithManualView(bool coexist)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, coexist]() {
            setAiAimCoexistWithManualView(coexist);
        }, Qt::QueuedConnection);
        return;
    }

    if (!m_controller) {
        return;
    }
    m_controller->setAiAimCoexistWithManualView(coexist);
}

void Device::setCustomKeymapActive(bool active)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, active]() {
            setCustomKeymapActive(active);
        }, Qt::QueuedConnection);
        return;
    }

    if (!m_controller) {
        return;
    }
    m_controller->setCustomKeymapActive(active);
}

bool Device::isCurrentCustomKeymap()
{
    if (thread() != QThread::currentThread()) {
        bool result = false;
        QMetaObject::invokeMethod(this, [this, &result]() {
            result = isCurrentCustomKeymap();
        }, Qt::BlockingQueuedConnection);
        return result;
    }

    if (!m_controller) {
        return false;
    }
    return m_controller->isCurrentCustomKeymap();
}

bool Device::saveFrame(int width, int height, uint8_t* dataRGB32)
{
    if (!dataRGB32) {
        return false;
    }

    QImage rgbImage(dataRGB32, width, height, QImage::Format_RGB32);

    // save
    QString absFilePath;
    QString fileDir(m_params.recordPath);
    if (fileDir.isEmpty()) {
        qWarning() << "please select record save path!!!";
        return false;
    }
    QDateTime dateTime = QDateTime::currentDateTime();
    QString fileName = dateTime.toString("_yyyyMMdd_hhmmss_zzz");
    fileName = m_params.serial + fileName;
    fileName.replace(":", "_");
    fileName.replace(".", "_");
    fileName += ".png";
    QDir dir(fileDir);
    absFilePath = dir.absoluteFilePath(fileName);
    int ret = rgbImage.save(absFilePath, "PNG", 100);
    if (!ret) {
        return false;
    }

    qInfo() << "screenshot save to " << absFilePath;
    return true;
}

}
