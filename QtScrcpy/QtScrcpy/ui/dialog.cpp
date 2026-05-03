#include <QDebug>
#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QCheckBox>
#include <QComboBox>
#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QProcess>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QDir>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QScreen>
#include <QTcpServer>
#include <QTime>
#include <QTimer>
#include <QThread>
#include <QToolButton>
#include <QStringList>
#include <atomic>
#include <functional>
#include "ui/keymapeditordialog.h"
#include "QtScrcpyCoreDef.h"
#include "config.h"
#include "dialog.h"
#include "steerpidtuningdialog.h"
#include "ui_dialog.h"
#include "videoform.h"
#include "../ai/aicontrolsettings.h"
#include "../ai/aicoordinatebridge.h"
#include "../ai/airecognitionstatehub.h"
#include "../ai/aimodelcatalog.h"
#include "../ai/aivisionobserver.h"
#include "asyncboundedlogwriter.h"
#include "diagnosticsloggate.h"
#include "../QtScrcpyCore/src/device/device.h"
#include "../groupcontroller/groupcontroller.h"

#ifdef Q_OS_WIN32
#include "../util/winutils.h"
#endif

QString s_keyMapPath = "";

namespace {

void appendDialogTransportProbeLog(const QString &line)
{
    if (!qsc::diagnostics::systemLogEnabled()) {
        return;
    }
    qsc::diagnostics::enqueueLine(QCoreApplication::applicationDirPath() + QStringLiteral("/transport_probe_live.log"),
                                  QDateTime::currentDateTime().toString(Qt::ISODateWithMs) + QLatin1Char(' ') + line);
}

void noteAiBridgeContextSource(bool snapshot)
{
    static std::atomic<int> lastMode{-1};
    const int mode = snapshot ? 1 : 2;
    const int previous = lastMode.exchange(mode, std::memory_order_acq_rel);
    if (previous == mode) {
        return;
    }
    appendDialogTransportProbeLog(snapshot
        ? QStringLiteral("ai bridge control-context source=snapshot blockingUi=0")
        : QStringLiteral("ai bridge control-context source=fallback blockingUi=0"));
}

QString resolveEditorAdbPath()
{
    const QStringList candidates = {
        QString::fromLocal8Bit(qgetenv("QTSCRCPY_ADB_PATH")).trimmed(),
        Config::getInstance().getAdbPath().trimmed(),
        QDir::cleanPath(QCoreApplication::applicationDirPath() + "/adb.exe"),
    };

    for (const QString &candidate : candidates) {
        if (candidate.isEmpty()) {
            continue;
        }
        const QFileInfo info(candidate);
        if (info.exists() && info.isFile()) {
            return info.absoluteFilePath();
        }
    }

    return QStringLiteral("adb");
}

QImage grabEditorBackgroundViaAdb(const QString &serial)
{
    const QString trimmedSerial = serial.trimmed();
    if (trimmedSerial.isEmpty()) {
        return QImage();
    }

    QProcess process;
    process.start(resolveEditorAdbPath(),
                  QStringList() << "-s" << trimmedSerial << "exec-out" << "screencap" << "-p",
                  QIODevice::ReadOnly);
    if (!process.waitForStarted(2000)) {
        return QImage();
    }
    if (!process.waitForFinished(5000)) {
        process.kill();
        process.waitForFinished(1000);
        return QImage();
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        return QImage();
    }

    const QByteArray pngBytes = process.readAllStandardOutput();
    if (pngBytes.isEmpty()) {
        return QImage();
    }

    QImage image = QImage::fromData(pngBytes, "PNG");
    if (!image.isNull() && image.width() > 0 && image.height() > 0) {
        return image;
    }

    image = QImage::fromData(pngBytes);
    if (!image.isNull() && image.width() > 0 && image.height() > 0) {
        return image;
    }

    return QImage();
}

bool isValidEditorBackground(const QImage &image)
{
    return !image.isNull() && image.width() > 0 && image.height() > 0;
}

bool hasVisibleEditorBackgroundSignal(const QImage &image)
{
    if (!isValidEditorBackground(image)) {
        return false;
    }

    const QImage rgb = image.convertToFormat(QImage::Format_RGB32);
    const int stepX = qMax(1, rgb.width() / 32);
    const int stepY = qMax(1, rgb.height() / 32);
    int samples = 0;
    int litSamples = 0;
    int minLuma = 255;
    int maxLuma = 0;

    for (int y = stepY / 2; y < rgb.height(); y += stepY) {
        const QRgb *line = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        for (int x = stepX / 2; x < rgb.width(); x += stepX) {
            const QRgb pixel = line[x];
            const int luma = (qRed(pixel) * 77 + qGreen(pixel) * 150 + qBlue(pixel) * 29) >> 8;
            minLuma = qMin(minLuma, luma);
            maxLuma = qMax(maxLuma, luma);
            if (luma > 6) {
                ++litSamples;
            }
            ++samples;
        }
    }

    return litSamples > qMax(2, samples / 100) || (maxLuma - minLuma) > 8;
}

bool hasSimilarAspectRatio(const QSize &a, const QSize &b)
{
    if (a.isEmpty() || b.isEmpty()) {
        return false;
    }

    const double arA = static_cast<double>(a.width()) / static_cast<double>(a.height());
    const double arB = static_cast<double>(b.width()) / static_cast<double>(b.height());
    return qAbs(arA - arB) <= 0.015;
}

bool liveEditorFrameNeedsFullResolutionFallback(const QImage &liveFrame, const QSize &sourceFrameSize)
{
    if (!isValidEditorBackground(liveFrame) || sourceFrameSize.isEmpty()) {
        return false;
    }
    if (!hasSimilarAspectRatio(liveFrame.size(), sourceFrameSize)) {
        return true;
    }

    const qint64 liveArea = static_cast<qint64>(liveFrame.width()) * liveFrame.height();
    const qint64 sourceArea = static_cast<qint64>(sourceFrameSize.width()) * sourceFrameSize.height();
    if (sourceArea <= 0) {
        return false;
    }

    return liveFrame.width() < sourceFrameSize.width() * 0.75
        || liveFrame.height() < sourceFrameSize.height() * 0.75
        || liveArea < sourceArea * 0.55;
}

QImage normalizedEditorBackground(QImage image, const QSize &sourceFrameSize)
{
    if (!isValidEditorBackground(image)) {
        return QImage();
    }

    image.setDevicePixelRatio(1.0);
    if (sourceFrameSize.isEmpty()
            || image.size() == sourceFrameSize
            || !hasSimilarAspectRatio(image.size(), sourceFrameSize)) {
        return image;
    }

    QImage scaled = image.scaled(sourceFrameSize,
                                 Qt::IgnoreAspectRatio,
                                 image.width() < sourceFrameSize.width() || image.height() < sourceFrameSize.height()
                                     ? Qt::SmoothTransformation
                                     : Qt::FastTransformation);
    scaled.setDevicePixelRatio(1.0);
    return scaled;
}

QImage grabEditorBackgroundFromVideoForm(VideoForm *videoForm)
{
    if (!videoForm) {
        return QImage();
    }

    const QSize sourceFrameSize = videoForm->frameSize();
    const QImage frame = videoForm->grabCurrentFrame();
    if (hasVisibleEditorBackgroundSignal(frame)
            && !liveEditorFrameNeedsFullResolutionFallback(frame, sourceFrameSize)) {
        return normalizedEditorBackground(frame, sourceFrameSize);
    }

    const QImage adbFrame = grabEditorBackgroundViaAdb(videoForm->serial());
    if (hasVisibleEditorBackgroundSignal(adbFrame)) {
        return normalizedEditorBackground(adbFrame,
                                          hasSimilarAspectRatio(adbFrame.size(), sourceFrameSize)
                                              ? sourceFrameSize
                                              : QSize());
    }

    return isValidEditorBackground(frame)
        ? normalizedEditorBackground(frame, sourceFrameSize)
        : QImage();
}

QList<VideoForm *> visibleVideoForms()
{
    QList<VideoForm *> forms;
    const QWidgetList widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets) {
        auto *videoForm = qobject_cast<VideoForm *>(widget);
        if (videoForm && videoForm->isVisible()) {
            forms << videoForm;
        }
    }
    return forms;
}

QRect sanitizedVideoFormRestoreRect(const QRect &savedRect, const QSize &deviceSize)
{
    if (!savedRect.isValid() || deviceSize.isEmpty()) {
        return QRect();
    }

    const bool deviceVertical = deviceSize.height() > deviceSize.width();
    const bool savedVertical = savedRect.height() > savedRect.width();
    if (deviceVertical != savedVertical) {
        return QRect();
    }

    if (savedRect.width() < 160 || savedRect.height() < 160) {
        return QRect();
    }

    QScreen *screen = QGuiApplication::screenAt(savedRect.center());
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (!screen) {
        return savedRect;
    }

    const QRect available = screen->availableGeometry();
    if (available.isEmpty()) {
        return savedRect;
    }

    const int edgeSlack = 8;
    if (savedRect.width() >= available.width() - edgeSlack
            && savedRect.height() >= available.height() - edgeSlack) {
        return QRect();
    }

    QRect rect = savedRect;
    const int maxWidth = qMax(160, available.width() - edgeSlack * 2);
    const int maxHeight = qMax(160, available.height() - edgeSlack * 2);
    if (rect.width() > maxWidth || rect.height() > maxHeight) {
        QSize scaled = rect.size();
        scaled.scale(QSize(maxWidth, maxHeight), Qt::KeepAspectRatio);
        if (scaled.width() < 160 || scaled.height() < 160) {
            return QRect();
        }
        rect.setSize(scaled);
    }

    const int maxLeft = qMax(available.left(), available.right() - rect.width() + 1);
    const int maxTop = qMax(available.top(), available.bottom() - rect.height() + 1);
    rect.moveLeft(qBound(available.left(), rect.left(), maxLeft));
    rect.moveTop(qBound(available.top(), rect.top(), maxTop));
    return rect;
}

QString probeScriptName()
{
    return QString::fromLocal8Bit(qgetenv("QTSCRCPY_SCRIPT_PROBE")).trimmed();
}

QString probeScriptStep()
{
    QString step = QString::fromLocal8Bit(qgetenv("QTSCRCPY_SCRIPT_PROBE_STEP")).trimmed();
    return step.isEmpty() ? QStringLiteral("click_z") : step.toLower();
}

bool singlePointProbeRepeatEnabled()
{
    const QString raw = QString::fromLocal8Bit(qgetenv("QTSCRCPY_SINGLE_POINT_REPEAT")).trimmed();
    return !(raw.isEmpty() || raw == QStringLiteral("0") || raw.compare(QStringLiteral("false"), Qt::CaseInsensitive) == 0);
}

bool probeScriptEnabled()
{
    return !probeScriptName().isEmpty();
}

QString bootGameScriptName()
{
    const QString requested = QString::fromLocal8Bit(qgetenv("QTSCRCPY_BOOT_GAME_SCRIPT")).trimmed();
    if (!requested.isEmpty()) {
        return requested;
    }

    return Config::getInstance().getUserBootConfig().bootGameScript.trimmed();
}

QString bootSerial()
{
    const QString requested = QString::fromLocal8Bit(qgetenv("QTSCRCPY_BOOT_SERIAL")).trimmed();
    if (!requested.isEmpty()) {
        return requested;
    }

    return Config::getInstance().getUserBootConfig().bootSerial.trimmed();
}

bool bootStartEnabled()
{
    const QString raw = QString::fromLocal8Bit(qgetenv("QTSCRCPY_BOOT_START")).trimmed().toLower();
    if (!raw.isEmpty()) {
        return !(raw == QStringLiteral("0") || raw == QStringLiteral("false")
                 || raw == QStringLiteral("no"));
    }

    const UserBootConfig config = Config::getInstance().getUserBootConfig();
    return config.autoBootStart && !config.bootGameScript.trimmed().isEmpty();
}

QString effectiveGameScriptName(const QString &currentSelection = QString())
{
    const QString requested = bootGameScriptName();
    return requested.isEmpty() ? currentSelection.trimmed() : requested;
}

QString visibleGameScriptName(const QString &requestedSelection)
{
    if (requestedSelection.isEmpty()) {
        return QString();
    }

    QFileInfo fileInfo(requestedSelection);
    return fileInfo.fileName().trimmed();
}

QPointF probePoint(VideoForm *videoForm, qreal normX, qreal normY);
void sendProbeMouseEvent(VideoForm *videoForm, QEvent::Type type, const QPointF &localPos,
                         Qt::MouseButton button, Qt::MouseButtons buttons);
void sendProbeKeyEvent(VideoForm *videoForm, QEvent::Type type, int key);
void scheduleProbeStep(QObject *owner, int delayMs, const std::function<void()> &fn);
void attachAiObserverToVideoForm(qsc::IDevice *device, VideoForm *videoForm,
                                 const QString &serial, const QString &modelPath, float confidenceThreshold,
                                 int rawFrameHoldFrames, const QSize &controlFrameSize,
                                 const qsc::DeviceParams &controlParams, bool allowDualStream);
void detachAiObserverFromVideoForm(qsc::IDevice *device, VideoForm *videoForm);

QPointF probePoint(VideoForm *videoForm, qreal normX, qreal normY)
{
    return videoForm ? videoForm->mapNormalizedVideoPoint(normX, normY) : QPointF();
}

void sendProbeMouseEvent(VideoForm *videoForm, QEvent::Type type, const QPointF &localPos,
                         Qt::MouseButton button, Qt::MouseButtons buttons)
{
    if (!videoForm) {
        return;
    }

    const QPointF globalPos = videoForm->mapToGlobal(localPos.toPoint());
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QMouseEvent event(type, localPos, globalPos, button, buttons, Qt::NoModifier);
#else
    QMouseEvent event(type, localPos, globalPos, button, buttons, Qt::NoModifier);
#endif
    QCoreApplication::sendEvent(videoForm, &event);
}

void sendProbeKeyEvent(VideoForm *videoForm, QEvent::Type type, int key)
{
    if (!videoForm) {
        return;
    }

    QKeyEvent event(type, key, Qt::NoModifier);
    QCoreApplication::sendEvent(videoForm, &event);
}

void scheduleProbeStep(QObject *owner, int delayMs, const std::function<void()> &fn)
{
    if (!owner) {
        return;
    }
    QTimer::singleShot(delayMs, owner, fn);
}

quint16 findAvailableLocalPort(quint16 startPort)
{
    const quint16 firstPort = startPort > 0 ? startPort : 28183;
    for (quint32 port = firstPort; port < 65535; ++port) {
        QTcpServer probe;
        if (probe.listen(QHostAddress::LocalHost, static_cast<quint16>(port))) {
            probe.close();
            return static_cast<quint16>(port);
        }
    }
    return 0;
}

qsc::DeviceParams buildAiVisionDeviceParams(const qsc::DeviceParams &controlParams,
                                            const UserBootConfig &config)
{
    qsc::DeviceParams params = controlParams;
    params.control = false;
    params.display = true;
    params.recordFile = false;
    params.recordPath.clear();
    params.gameScript.clear();
    params.closeScreen = false;
    params.touchModeUhid = false;
    params.maxSize = static_cast<quint16>(qBound(0, config.aiVisionMaxSize, 4096));
    params.maxFps = static_cast<quint32>(qBound(0, config.aiVisionMaxFps, 240));
    params.bitRate = qBound<quint32>(1000000u, config.aiVisionBitRate, 200000000u);
    params.scid = QRandomGenerator::global()->bounded(0x10000, 0x7fffffff);
    params.localPort = findAvailableLocalPort(28183);
    params.cleanupAllOnStart = false;
    params.cleanupAllOnStop = false;
    params.streamRole = QStringLiteral("ai-video");
    return params;
}

bool tryReadVideoFormControlSemanticsContext(VideoForm *videoForm, qsc::ControlSemanticsContext *context)
{
    if (!videoForm || !context) {
        return false;
    }

    *context = videoForm->currentControlSemanticsContext();
    if (context->isValid()) {
        return true;
    }

    const QVariant propertyValue = videoForm->property("controlSemanticsContext");
    if (propertyValue.isValid() && propertyValue.canConvert<qsc::ControlSemanticsContext>()) {
        *context = propertyValue.value<qsc::ControlSemanticsContext>();
        if (context->isValid()) {
            return true;
        }
    }

    const char *methodCandidates[] = {
        "currentControlSemanticsContext",
        "controlSemanticsContext",
        "liveControlSemanticsContext",
    };
    for (const char *methodName : methodCandidates) {
        qsc::ControlSemanticsContext invokedContext;
        if (QMetaObject::invokeMethod(videoForm,
                                      methodName,
                                      Qt::DirectConnection,
                                      Q_RETURN_ARG(qsc::ControlSemanticsContext, invokedContext))
            && invokedContext.isValid()) {
            *context = invokedContext;
            return true;
        }
    }

    return false;
}

qsc::ControlSemanticsContext resolveAiBridgeControlContext(VideoForm *videoForm,
                                                           const QSize &fallbackControlFrameSize)
{
    qsc::ControlSemanticsContext context;
    if (!videoForm) {
        context.controlFrameSize = fallbackControlFrameSize;
        if (fallbackControlFrameSize.isValid()) {
            context.hostInputSize = fallbackControlFrameSize;
            context.gestureBasisSize = fallbackControlFrameSize;
        }
        noteAiBridgeContextSource(false);
        return context;
    }

    if (tryReadVideoFormControlSemanticsContext(videoForm, &context) && context.isValid()) {
        noteAiBridgeContextSource(true);
    } else {
        context.controlFrameSize = fallbackControlFrameSize;
        if (fallbackControlFrameSize.isValid()) {
            context.hostInputSize = fallbackControlFrameSize;
            context.gestureBasisSize = fallbackControlFrameSize;
        }
        noteAiBridgeContextSource(false);
    }

    if (!context.controlFrameSize.isValid()) {
        context.controlFrameSize = fallbackControlFrameSize;
    }
    if (!context.hostInputSize.isValid() && !context.gestureBasisSize.isValid() && context.controlFrameSize.isValid()) {
        context.hostInputSize = context.controlFrameSize;
        context.gestureBasisSize = context.controlFrameSize;
    }
    if (!context.controlGeneration) {
        context.controlGeneration = 1;
    }
    if (!context.inputEpoch) {
        context.inputEpoch = 1;
    }
    return context;
}

AiControlSemanticPacket buildAiControlSemanticPacket(VideoForm *videoForm,
                                                     const AiOverlayState &state,
                                                     const QSize &fallbackControlFrameSize)
{
    const qsc::ControlSemanticsContext context = resolveAiBridgeControlContext(videoForm, fallbackControlFrameSize);
    const QSize bridgeFrameSize = context.controlFrameSize.isValid()
        ? context.controlFrameSize
        : fallbackControlFrameSize;

    AiControlSemanticPacket packet;
    packet.overlayState = AiCoordinateBridge::toControlSpace(state, bridgeFrameSize);
    packet.controlContext = context;
    if (!packet.controlContext.controlFrameSize.isValid()) {
        packet.controlContext.controlFrameSize = packet.overlayState.frameSize;
    }
    return packet;
}

void attachAiObserverToVideoForm(qsc::IDevice *device, VideoForm *videoForm,
                                 const QString &serial, const QString &modelPath, float confidenceThreshold,
                                 int rawFrameHoldFrames, const QSize &controlFrameSize,
                                 const qsc::DeviceParams &controlParams, bool allowDualStream)
{
    if (!device || !videoForm || modelPath.trimmed().isEmpty()) {
        return;
    }

    AiVisionObserver::Settings aiSettings;
    aiSettings.serial = serial;
    aiSettings.modelPath = modelPath;
    aiSettings.confidenceThreshold = confidenceThreshold;
    aiSettings.rawFrameHoldFrames = rawFrameHoldFrames;

    auto *aiObserver = new AiVisionObserver(aiSettings, videoForm);
    AiRecognitionStateHub *recognitionHub = videoForm->aiRecognitionStateHub();
    if (recognitionHub) {
        QPointer<AiRecognitionStateHub> hub(recognitionHub);
        QPointer<VideoForm> guardedForm(videoForm);
        QObject::connect(aiObserver,
                         &AiVisionObserver::overlayUpdated,
                         recognitionHub,
                         [hub, guardedForm, controlFrameSize](const AiOverlayState &state) {
                             if (!hub || !guardedForm) {
                                 return;
                             }
                             hub->setRecognitionState(
                                 buildAiControlSemanticPacket(guardedForm.data(), state, controlFrameSize));
                         },
                         Qt::QueuedConnection);
    }
    videoForm->setAiVisionObserver(aiObserver);
    qsc::IDevice *observerDevice = device;
    const UserBootConfig config = Config::getInstance().getUserBootConfig();
    if (allowDualStream && config.aiDualStreamEnabled && !controlParams.serial.trimmed().isEmpty()) {
        const qsc::DeviceParams aiParams = buildAiVisionDeviceParams(controlParams, config);
        if (aiParams.localPort > 0) {
            auto *aiDevice = new qsc::Device(aiParams, videoForm);
            videoForm->setAiVisionDevice(aiDevice);
            observerDevice = aiDevice;
            QPointer<VideoForm> guardedForm(videoForm);
            QPointer<qsc::IDevice> primaryDevice(device);
            const QString fallbackSerial = serial;
            const QString fallbackModelPath = modelPath;
            const float fallbackConfidence = confidenceThreshold;
            const int fallbackRawHold = rawFrameHoldFrames;
            const QSize fallbackControlFrameSize = controlFrameSize;
            const qsc::DeviceParams fallbackControlParams = controlParams;
            QObject::connect(aiDevice,
                             &qsc::IDevice::deviceConnected,
                             videoForm,
                             [guardedForm,
                              primaryDevice,
                              fallbackSerial,
                              fallbackModelPath,
                              fallbackConfidence,
                              fallbackRawHold,
                              fallbackControlFrameSize,
                              fallbackControlParams](bool success,
                                                     const QString &,
                                                     const QString &,
                                                     const QSize &) {
                                 if (success || !guardedForm || !primaryDevice) {
                                     return;
                                 }
                                 detachAiObserverFromVideoForm(primaryDevice.data(), guardedForm.data());
                                 attachAiObserverToVideoForm(primaryDevice.data(),
                                                             guardedForm.data(),
                                                             fallbackSerial,
                                                             fallbackModelPath,
                                                             fallbackConfidence,
                                                             fallbackRawHold,
                                                             fallbackControlFrameSize,
                                                             fallbackControlParams,
                                                             false);
                             },
                             Qt::QueuedConnection);
            if (!aiDevice->connectDevice()) {
                videoForm->disconnectAiVisionDevice();
                observerDevice = device;
            }
        }
    }
    if (recognitionHub) {
        recognitionHub->setRecognitionState(
            buildAiControlSemanticPacket(videoForm,
                                         aiObserver->currentOverlayState(),
                                         controlFrameSize));
    } else {
        videoForm->setAiOverlayState(aiObserver->currentOverlayState());
    }
    observerDevice->registerDeviceObserver(aiObserver);
}

void detachAiObserverFromVideoForm(qsc::IDevice *device, VideoForm *videoForm)
{
    if (!videoForm) {
        return;
    }

    if (AiVisionObserver *observer = videoForm->aiVisionObserver()) {
        qsc::IDevice *observerDevice = videoForm->aiVisionDevice() ? videoForm->aiVisionDevice() : device;
        if (observerDevice) {
            observerDevice->deRegisterDeviceObserver(observer);
        }
        QObject::disconnect(observer, nullptr, nullptr, nullptr);
        observer->shutdown();
        observer->deleteLater();
        videoForm->setAiVisionObserver(nullptr);
    }
    videoForm->disconnectAiVisionDevice();
    videoForm->clearAiOverlay();
}

}

const QString &getKeyMapPath()
{
    if (s_keyMapPath.isEmpty()) {
        s_keyMapPath = QString::fromLocal8Bit(qgetenv("QTSCRCPY_KEYMAP_PATH"));
        QFileInfo fileInfo(s_keyMapPath);
        if (s_keyMapPath.isEmpty() || !fileInfo.isDir()) {
            s_keyMapPath = QCoreApplication::applicationDirPath() + "/keymap";
        }
    }
    return s_keyMapPath;
}

Dialog::Dialog(QWidget *parent) : QWidget(parent), ui(new Ui::Widget)
{
    ui->setupUi(this);
    initUI();

    updateBootConfig(true);

    on_useSingleModeCheck_clicked();
    m_bootStartPending = bootStartEnabled();
    if (m_bootStartPending) {
        QTimer::singleShot(250, this, [this]() { maybeStartBootRequest(); });
    }

    connect(&m_autoUpdatetimer, &QTimer::timeout, this, &Dialog::on_updateDevice_clicked);
    if (ui->autoUpdatecheckBox->isChecked()) {
        m_autoUpdatetimer.start(5000);
    }

    connect(&m_adb, &qsc::AdbProcess::adbProcessResult, this, [this](qsc::AdbProcess::ADB_EXEC_RESULT processResult) {
        QString log = "";
        bool newLine = true;
        QStringList args = m_adb.arguments();

        switch (processResult) {
        case qsc::AdbProcess::AER_ERROR_START:
            break;
        case qsc::AdbProcess::AER_SUCCESS_START:
            log = "adb run";
            newLine = false;
            break;
        case qsc::AdbProcess::AER_ERROR_EXEC:
            //log = m_adb.getErrorOut();
            if (args.contains("ifconfig") && args.contains("wlan0")) {
                getIPbyIp();
            }
            break;
        case qsc::AdbProcess::AER_ERROR_MISSING_BINARY:
            log = "adb not found";
            break;
        case qsc::AdbProcess::AER_SUCCESS_EXEC:
            //log = m_adb.getStdOut();
            if (args.contains("devices")) {
                QStringList devices = m_adb.getDevicesSerialFromStdOut();
                ui->serialBox->clear();
                ui->connectedPhoneList->clear();
                for (auto &item : devices) {
                    ui->serialBox->addItem(item);
                    ui->connectedPhoneList->addItem(Config::getInstance().getNickName(item) + "-" + item);
                }
                continuePendingServerStartAfterDeviceRefresh(devices);
                if (m_bootStartPending && !m_bootStartTriggered) {
                    QTimer::singleShot(200, this, [this]() { maybeStartBootRequest(); });
                }
            } else if (args.contains("show") && args.contains("wlan0")) {
                QString ip = m_adb.getDeviceIPFromStdOut();
                if (ip.isEmpty()) {
                    log = "ip not find, connect to wifi?";
                    break;
                }
                ui->deviceIpEdt->setEditText(ip);
            } else if (args.contains("ifconfig") && args.contains("wlan0")) {
                QString ip = m_adb.getDeviceIPFromStdOut();
                if (ip.isEmpty()) {
                    log = "ip not find, connect to wifi?";
                    break;
                }
                ui->deviceIpEdt->setEditText(ip);
            } else if (args.contains("ip -o a")) {
                QString ip = m_adb.getDeviceIPByIpFromStdOut();
                if (ip.isEmpty()) {
                    log = "ip not find, connect to wifi?";
                    break;
                }
                ui->deviceIpEdt->setEditText(ip);
            }
            break;
        }
        if (!log.isEmpty()) {
            outLog(log, newLine);
        }
    });

    m_hideIcon = new QSystemTrayIcon(this);
    m_hideIcon->setIcon(QIcon(":/image/tray/logo.png"));
    m_menu = new QMenu(this);
    m_quit = new QAction(this);
    m_showWindow = new QAction(this);
    m_showWindow->setText(tr("show"));
    m_quit->setText(tr("quit"));
    m_menu->addAction(m_showWindow);
    m_menu->addAction(m_quit);
    m_hideIcon->setContextMenu(m_menu);
    m_hideIcon->show();
    connect(m_showWindow, &QAction::triggered, this, &Dialog::show);
    connect(m_quit, &QAction::triggered, this, [this]() {
        m_hideIcon->hide();
        qApp->quit();
    });
    connect(m_hideIcon, &QSystemTrayIcon::activated, this, &Dialog::slotActivated);

    connect(&qsc::IDeviceManage::getInstance(), &qsc::IDeviceManage::deviceConnected, this, &Dialog::onDeviceConnected);
    connect(&qsc::IDeviceManage::getInstance(), &qsc::IDeviceManage::deviceDisconnected, this, &Dialog::onDeviceDisconnected);

    on_updateDevice_clicked();
}

Dialog::~Dialog()
{
    qDebug() << "~Dialog()";
    updateBootConfig(false);
    qsc::IDeviceManage::getInstance().disconnectAllDevice();
    if (m_steerPidTuningDialog) {
        m_steerPidTuningDialog->close();
        delete m_steerPidTuningDialog;
        m_steerPidTuningDialog = nullptr;
    }
    delete ui;
}

void Dialog::maybeStartBootRequest()
{
    if (!m_bootStartPending || m_bootStartTriggered) {
        return;
    }

    if (ui->serialBox->count() == 0) {
        QTimer::singleShot(250, this, [this]() { maybeStartBootRequest(); });
        return;
    }

    const QString serial = bootSerial();
    if (!serial.isEmpty()) {
        const int serialIndex = ui->serialBox->findText(serial);
        if (serialIndex < 0) {
            QTimer::singleShot(250, this, [this]() { maybeStartBootRequest(); });
            return;
        }
        ui->serialBox->setCurrentIndex(serialIndex);
    }

    on_refreshGameScriptBtn_clicked();

    const QString scriptName = effectiveGameScriptName(ui->gameBox->currentText());
    if (getGameScript(scriptName).isEmpty()) {
        qWarning() << "boot game script not found" << scriptName;
        return;
    }

    const QString visibleName = visibleGameScriptName(scriptName);
    if (!visibleName.isEmpty()) {
        const int scriptIndex = ui->gameBox->findText(visibleName);
        if (scriptIndex >= 0) {
            ui->gameBox->setCurrentIndex(scriptIndex);
        }
    }

    m_bootStartTriggered = true;
    updateBootConfig(false);
    qInfo() << "boot game script autostart" << ui->serialBox->currentText() << scriptName;
    on_startServerBtn_clicked();
}

void Dialog::continuePendingServerStartAfterDeviceRefresh(const QStringList &devices)
{
    if (!m_startServerPendingAfterDeviceRefresh) {
        return;
    }

    m_startServerPendingAfterDeviceRefresh = false;
    if (devices.isEmpty()) {
        outLog("start server canceled: no adb device found after refresh");
        return;
    }

    if (ui->serialBox->currentText().trimmed().isEmpty()) {
        ui->serialBox->setCurrentIndex(0);
    }

    outLog("device refreshed, starting server...");
    QTimer::singleShot(0, this, [this]() { on_startServerBtn_clicked(); });
}

void Dialog::initUI()
{
    setAttribute(Qt::WA_DeleteOnClose);
    //setWindowFlags(windowFlags() | Qt::WindowMinimizeButtonHint | Qt::WindowCloseButtonHint | Qt::CustomizeWindowHint);

    setWindowTitle(Config::getInstance().getTitle());
#ifdef Q_OS_LINUX
    // Set window icon (inherits from application icon set in main.cpp)
    // If application icon was set, this will use it automatically
    if (!qApp->windowIcon().isNull()) {
        setWindowIcon(qApp->windowIcon());
    }
#endif

#ifdef Q_OS_WIN32
    WinUtils::setDarkBorderToWindow((HWND)this->winId(), true);
#endif

    ui->bitRateEdit->setValidator(new QIntValidator(1, 99999, this));

    ui->maxSizeBox->addItem("640");
    ui->maxSizeBox->addItem("720");
    ui->maxSizeBox->addItem("1080");
    ui->maxSizeBox->addItem("1280");
    ui->maxSizeBox->addItem("1920");
    ui->maxSizeBox->addItem(tr("original"));

    ui->formatBox->addItem("mp4");
    ui->formatBox->addItem("mkv");

    ui->lockOrientationBox->addItem(tr("no lock"));
    ui->lockOrientationBox->addItem("0");
    ui->lockOrientationBox->addItem("90");
    ui->lockOrientationBox->addItem("180");
    ui->lockOrientationBox->addItem("270");
    ui->lockOrientationBox->setCurrentIndex(0);
    ui->bitRateEdit->setToolTip(tr("Recommended dataset recording bitrate: 25-40 Mbps at 30 fps."));
    ui->configWidget1->hide();

    m_recordPathHistoryMenu = new QMenu(this);
    m_recordPathHistoryBtn = new QToolButton(this);
    m_recordPathHistoryBtn->setText(tr("recent"));
    m_recordPathHistoryBtn->setToolTip(tr("Choose one of the recently used recording folders."));
    m_recordPathHistoryBtn->setPopupMode(QToolButton::InstantPopup);
    m_recordPathHistoryBtn->setMenu(m_recordPathHistoryMenu);
    ui->horizontalLayout_6->insertWidget(qMax(0, ui->horizontalLayout_6->count() - 1), m_recordPathHistoryBtn);
    refreshRecordPathHistoryMenu();

    auto *recordTuningWidget = new QWidget(this);
    auto *recordTuningLayout = new QHBoxLayout(recordTuningWidget);
    recordTuningLayout->setContentsMargins(0, 0, 0, 0);
    recordTuningLayout->addWidget(new QLabel(tr("capture fps:"), recordTuningWidget));

    m_recordMaxFpsSpin = new QSpinBox(recordTuningWidget);
    m_recordMaxFpsSpin->setRange(0, 240);
    m_recordMaxFpsSpin->setSpecialValueText(tr("default"));
    m_recordMaxFpsSpin->setToolTip(
        Config::getInstance().getMaxFps() > 0
            ? tr("0 keeps the current global default (%1 fps). 30 fps is recommended for dataset recording.")
                  .arg(Config::getInstance().getMaxFps())
            : tr("0 keeps the current global default. 30 fps is recommended for dataset recording."));
    recordTuningLayout->addWidget(m_recordMaxFpsSpin);

    auto *datasetPresetBtn = new QPushButton(tr("dataset preset"), recordTuningWidget);
    datasetPresetBtn->setToolTip(tr("Apply a recording-friendly preset: original size, mp4, 30 Mbps, 30 fps."));
    recordTuningLayout->addWidget(datasetPresetBtn);

    recordTuningLayout->addStretch(1);
    connect(datasetPresetBtn, &QPushButton::clicked, this, [this]() {
        applyDatasetRecordingPreset();
    });
    recordTuningWidget->hide();

    auto *codecWidget = new QWidget(this);
    auto *codecLayout = new QHBoxLayout(codecWidget);
    codecLayout->setContentsMargins(0, 0, 0, 0);
    codecLayout->addWidget(new QLabel(tr("codec name:"), codecWidget));

    m_recordCodecNameEdt = new QLineEdit(codecWidget);
    m_recordCodecNameEdt->setClearButtonEnabled(true);
    m_recordCodecNameEdt->setPlaceholderText(
        Config::getInstance().getCodecName().trimmed().isEmpty()
            ? tr("use current default H.264 encoder")
            : tr("default: %1").arg(Config::getInstance().getCodecName().trimmed()));
    m_recordCodecNameEdt->setToolTip(
        tr("Optional. Leave empty to use the current default H.264 encoder. Fill this only when you want a specific encoder name."));
    codecLayout->addWidget(m_recordCodecNameEdt);

    codecLayout->addWidget(new QLabel(tr("codec options:"), codecWidget));

    m_recordCodecOptionsEdt = new QLineEdit(codecWidget);
    m_recordCodecOptionsEdt->setClearButtonEnabled(true);
    m_recordCodecOptionsEdt->setPlaceholderText(
        Config::getInstance().getCodecOptions().trimmed().isEmpty()
            ? tr("leave empty to use default options")
            : tr("default: %1").arg(Config::getInstance().getCodecOptions().trimmed()));
    m_recordCodecOptionsEdt->setToolTip(
        tr("Optional. Example: profile=1,level=2. Leave empty to use the current default encoder options."));
    codecLayout->addWidget(m_recordCodecOptionsEdt, 1);

    const int recordPathRowIndex = ui->verticalLayout_3->indexOf(ui->configWidget2);
    if (recordPathRowIndex >= 0) {
        ui->verticalLayout_3->insertWidget(recordPathRowIndex + 1, recordTuningWidget);
        ui->verticalLayout_3->insertWidget(recordPathRowIndex + 2, codecWidget);
    } else {
        ui->verticalLayout_3->addWidget(recordTuningWidget);
        ui->verticalLayout_3->addWidget(codecWidget);
    }

    m_aiModelDir = AiModelCatalog::resolveAiModelDir();

    // 加载IP历史记录
    loadIpHistory();

    // 加载端口历史记录
    loadPortHistory();

    // 为deviceIpEdt添加右键菜单
    if (ui->deviceIpEdt->lineEdit()) {
        ui->deviceIpEdt->lineEdit()->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(ui->deviceIpEdt->lineEdit(), &QWidget::customContextMenuRequested,
                this, &Dialog::showIpEditMenu);
    }
    
    // 为devicePortEdt添加右键菜单
    if (ui->devicePortEdt->lineEdit()) {
        ui->devicePortEdt->lineEdit()->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(ui->devicePortEdt->lineEdit(), &QWidget::customContextMenuRequested,
                this, &Dialog::showPortEditMenu);
    }
    auto editKeymapBtn = new QPushButton(tr("config script"), this);
    ui->horizontalLayout_8->addWidget(editKeymapBtn);  // 这就是 gameBox/refresh/apply 那一行的布局
    connect(editKeymapBtn, &QPushButton::clicked, this, [this]() {
        const QString serial = ui->serialBox->currentText().trimmed();
        if (ui->gameBox->count() == 0) {
            on_refreshGameScriptBtn_clicked();
        }
        const QString selectedFile = ui->gameBox->currentText().trimmed();
        const QString fileName = selectedFile.isEmpty() ? QStringLiteral("custom_map.json") : selectedFile;
        const QString keymapDir = getKeyMapPath();
        const QString currentScript = getGameScript(selectedFile);

        if (!selectedFile.isEmpty() && currentScript.isEmpty()) {
            QMessageBox::warning(this,
                                 tr("Load Script"),
                                 tr("Could not open the selected script.\n\n%1").arg(QDir(keymapDir).filePath(selectedFile)));
            return;
        }

        const auto sourceFrameSizeForSerial = [this](const QString &candidateSerial) {
            const QString trimmedSerial = candidateSerial.trimmed();
            VideoForm *videoForm = videoFormForSerial(trimmedSerial);
            return videoForm ? videoForm->frameSize() : QSize();
        };

        const auto grabEditorBackgroundViaSerial = [sourceFrameSizeForSerial](const QString &candidateSerial) {
            const QString trimmedSerial = candidateSerial.trimmed();
            if (trimmedSerial.isEmpty()) {
                return QImage();
            }

            const QImage adbFrame = grabEditorBackgroundViaAdb(trimmedSerial);
            if (hasVisibleEditorBackgroundSignal(adbFrame)) {
                const QSize sourceFrameSize = sourceFrameSizeForSerial(trimmedSerial);
                return normalizedEditorBackground(adbFrame,
                                                  hasSimilarAspectRatio(adbFrame.size(), sourceFrameSize)
                                                      ? sourceFrameSize
                                                      : QSize());
            }

            return QImage();
        };

        QStringList candidateSerials;
        if (!serial.isEmpty()) {
            candidateSerials << serial;
        }
        const QString boot = bootSerial();
        if (!boot.isEmpty() && !candidateSerials.contains(boot)) {
            candidateSerials << boot;
        }
        for (int index = 0; index < ui->serialBox->count(); ++index) {
            const QString listed = ui->serialBox->itemText(index).trimmed();
            if (!listed.isEmpty() && !candidateSerials.contains(listed)) {
                candidateSerials << listed;
            }
        }

        QImage img;
        QImage fallbackLiveFrame;
        QList<VideoForm *> candidateVideoForms;
        const auto appendVideoForm = [&candidateVideoForms](VideoForm *videoForm) {
            if (videoForm && !candidateVideoForms.contains(videoForm)) {
                candidateVideoForms << videoForm;
            }
        };
        for (const QString &candidateSerial : std::as_const(candidateSerials)) {
            appendVideoForm(videoFormForSerial(candidateSerial));
        }
        for (VideoForm *videoForm : visibleVideoForms()) {
            appendVideoForm(videoForm);
            const QString visibleSerial = videoForm->serial().trimmed();
            if (!visibleSerial.isEmpty() && !candidateSerials.contains(visibleSerial)) {
                candidateSerials << visibleSerial;
            }
        }

        for (const QString &candidateSerial : std::as_const(candidateSerials)) {
            img = grabEditorBackgroundViaSerial(candidateSerial);
            if (isValidEditorBackground(img)) {
                break;
            }
        }

        for (VideoForm *videoForm : std::as_const(candidateVideoForms)) {
            if (isValidEditorBackground(img)) {
                break;
            }
            const QImage frame = grabEditorBackgroundFromVideoForm(videoForm);
            if (!isValidEditorBackground(frame)) {
                continue;
            }
            if (fallbackLiveFrame.isNull()) {
                fallbackLiveFrame = frame;
            }
            if (hasVisibleEditorBackgroundSignal(frame)) {
                img = frame;
                break;
            }
        }

        if (!isValidEditorBackground(img) && isValidEditorBackground(fallbackLiveFrame)) {
            img = fallbackLiveFrame;
        }

        auto *editor = new KeymapEditorDialog(img, keymapDir, fileName, currentScript, this);
        connect(editor, &KeymapEditorDialog::scriptSaved, this, [this](const QString &filename, const QString &, bool applyRequested) {
            on_refreshGameScriptBtn_clicked();
            int idx = ui->gameBox->findText(filename);
            if (idx >= 0) {
                ui->gameBox->setCurrentIndex(idx);
            }
            if (applyRequested) {
                auto curDevice = qsc::IDeviceManage::getInstance().getDevice(ui->serialBox->currentText().trimmed());
                if (curDevice) {
                    on_applyScriptBtn_clicked();
                } else {
                    QMessageBox::information(this,
                                             tr("Script Saved"),
                                             tr("The script was saved, but no connected device was available to apply it."));
                }
            }
        });
        editor->show();
        editor->raise();
        editor->activateWindow();
    });

    auto tuneTouchBtn = new QPushButton(tr("steer 调参"), this);
    ui->horizontalLayout_8->addWidget(tuneTouchBtn);
    tuneTouchBtn->setToolTip(tr("打开独立的 steer 连续调参面板；改动会自动保存并热更新到已连接设备。"));
    connect(tuneTouchBtn, &QPushButton::clicked, this, [this]() {
        if (!m_steerPidTuningDialog) {
            m_steerPidTuningDialog = new SteerPidTuningDialog();
            connect(m_steerPidTuningDialog,
                    &SteerPidTuningDialog::profileChanged,
                    this,
                    [this](const SteerPidTuningProfile &profile) {
                        applySteerPidTuningProfile(profile);
                    });
            connect(m_steerPidTuningDialog, &QObject::destroyed, this, [this]() {
                m_steerPidTuningDialog = nullptr;
            });
        }

        m_steerPidTuningDialog->show();
        m_steerPidTuningDialog->raise();
        m_steerPidTuningDialog->activateWindow();
    });
}

void Dialog::updateBootConfig(bool toView)
{
    if (toView) {
        UserBootConfig config = Config::getInstance().getUserBootConfig();

        if (config.bitRate == 0) {
            ui->bitRateBox->setCurrentText("Mbps");
        } else if (config.bitRate % 1000000 == 0) {
            ui->bitRateEdit->setText(QString::number(config.bitRate / 1000000));
            ui->bitRateBox->setCurrentText("Mbps");
        } else {
            ui->bitRateEdit->setText(QString::number(config.bitRate / 1000));
            ui->bitRateBox->setCurrentText("Kbps");
        }

        ui->maxSizeBox->setCurrentIndex(config.maxSizeIndex);
        ui->formatBox->setCurrentIndex(config.recordFormatIndex);
        ui->recordPathEdt->setText(config.recordPath);
        if (m_recordMaxFpsSpin) {
            m_recordMaxFpsSpin->setValue(config.recordMaxFps);
        }
        ui->lockOrientationBox->setCurrentIndex(config.lockOrientationIndex);
        if (m_recordCodecNameEdt) {
            m_recordCodecNameEdt->setText(config.recordCodecName);
        }
        if (m_recordCodecOptionsEdt) {
            m_recordCodecOptionsEdt->setText(config.recordCodecOptions);
        }
        refreshAiModelList(config.aiModelPath);
        if (m_aiDetectCheck) {
            m_aiDetectCheck->setChecked(config.aiDetectionEnabled);
        }
        if (m_aiConfidenceSpin) {
            m_aiConfidenceSpin->setValue(config.aiConfidenceThreshold);
        }
        if (m_aiControlCheck) {
            m_aiControlCheck->setChecked(config.aiControlEnabled);
        }
        if (m_aiControlDryRunCheck) {
            m_aiControlDryRunCheck->setChecked(config.aiControlDryRun);
            m_aiControlDryRunCheck->setEnabled(config.aiControlEnabled);
        }
        if (m_aiTargetPriorityEdt) {
            m_aiTargetPriorityEdt->setText(AiControlSettings::normalizeAiTargetPriority(config.aiTargetPriority));
        }
        ui->framelessCheck->setChecked(config.framelessWindow);
        ui->recordScreenCheck->setChecked(config.recordScreen);
        ui->notDisplayCheck->setChecked(config.recordBackground);
        ui->useReverseCheck->setChecked(config.reverseConnect);
        ui->fpsCheck->setChecked(config.showFPS);
        ui->alwaysTopCheck->setChecked(config.windowOnTop);
        ui->closeScreenCheck->setChecked(config.autoOffScreen);
        ui->stayAwakeCheck->setChecked(config.keepAlive);
        ui->useSingleModeCheck->setChecked(config.simpleMode);
        ui->autoUpdatecheckBox->setChecked(config.autoUpdateDevice);
        ui->showToolbar->setChecked(config.showToolbar);
    } else {
        UserBootConfig config = Config::getInstance().getUserBootConfig();

        config.bootSerial = ui->serialBox->currentText().trimmed();
        config.bootGameScript = visibleGameScriptName(effectiveGameScriptName(ui->gameBox->currentText()));
        if (config.bootGameScript.isEmpty()) {
            config.bootGameScript = ui->gameBox->currentText().trimmed();
        }
        config.recordFormatIndex = ui->formatBox->currentIndex();
        config.recordPath = ui->recordPathEdt->text().trimmed();
        config.lockOrientationIndex = ui->lockOrientationBox->currentIndex();
        config.recordCodecName = m_recordCodecNameEdt ? m_recordCodecNameEdt->text().trimmed() : QString();
        config.recordCodecOptions = m_recordCodecOptionsEdt ? m_recordCodecOptionsEdt->text().trimmed() : QString();
        config.recordScreen = ui->recordScreenCheck->isChecked();
        config.recordBackground = ui->notDisplayCheck->isChecked();
        config.reverseConnect = ui->useReverseCheck->isChecked();
        config.showFPS = ui->fpsCheck->isChecked();
        config.windowOnTop = ui->alwaysTopCheck->isChecked();
        config.autoOffScreen = ui->closeScreenCheck->isChecked();
        config.framelessWindow = ui->framelessCheck->isChecked();
        config.keepAlive = ui->stayAwakeCheck->isChecked();
        config.simpleMode = ui->useSingleModeCheck->isChecked();
        config.autoUpdateDevice = ui->autoUpdatecheckBox->isChecked();
        config.showToolbar = ui->showToolbar->isChecked();
        config.autoBootStart = m_bootStartPending || m_bootStartTriggered;

        // 保存当前IP到历史记录
        QString currentIp = ui->deviceIpEdt->currentText().trimmed();
        if (!currentIp.isEmpty()) {
            saveIpHistory(currentIp);
        }
        if (!config.recordPath.isEmpty()) {
            Config::getInstance().saveRecordPathHistory(config.recordPath);
            refreshRecordPathHistoryMenu();
        }

        Config::getInstance().setUserBootConfig(config);
    }
}

void Dialog::execAdbCmd()
{
    if (checkAdbRun()) {
        return;
    }
    QString cmd = ui->adbCommandEdt->text().trimmed();
    outLog("adb " + cmd, false);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    m_adb.execute(ui->serialBox->currentText().trimmed(), cmd.split(" ", Qt::SkipEmptyParts));
#else
    m_adb.execute(ui->serialBox->currentText().trimmed(), cmd.split(" ", QString::SkipEmptyParts));
#endif
}

void Dialog::delayMs(int ms)
{
    QTime dieTime = QTime::currentTime().addMSecs(ms);

    while (QTime::currentTime() < dieTime) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
    }
}

QString Dialog::getGameScript(const QString &fileName)
{
    if (fileName.isEmpty()) {
        return "";
    }

    QString resolvedPath = fileName;
    if (!QFileInfo(fileName).isAbsolute() && !fileName.contains('/') && !fileName.contains('\\')) {
        resolvedPath = getKeyMapPath() + "/" + fileName;
    }

    QFile loadFile(resolvedPath);
    if (!loadFile.open(QIODevice::ReadOnly)) {
        outLog("open file failed:" + resolvedPath, true);
        return "";
    }

    QString ret = loadFile.readAll();
    loadFile.close();
    return ret;
}

void Dialog::slotActivated(QSystemTrayIcon::ActivationReason reason)
{
    switch (reason) {
    case QSystemTrayIcon::Trigger:
#ifdef Q_OS_WIN32
        this->show();
#endif
        break;
    default:
        break;
    }
}

void Dialog::closeEvent(QCloseEvent *event)
{
    const bool hideToTrayOnClose = qEnvironmentVariableIntValue("QTSCRCPY_HIDE_TO_TRAY_ON_CLOSE", 0) != 0;
    if (hideToTrayOnClose) {
        this->hide();
        if (!Config::getInstance().getTrayMessageShown()) {
            Config::getInstance().setTrayMessageShown(true);
            m_hideIcon->showMessage(tr("Notice"),
                                    tr("Hidden here!"),
                                    QSystemTrayIcon::Information,
                                    3000);
        }
        event->ignore();
        return;
    }

    m_hideIcon->hide();
    qsc::IDeviceManage::getInstance().disconnectAllDevice();
    event->accept();
    QTimer::singleShot(0, qApp, []() {
        QCoreApplication::exit(0);
    });
}

void Dialog::on_updateDevice_clicked()
{
    if (checkAdbRun()) {
        return;
    }
    outLog("update devices...", false);
    m_adb.execute("", QStringList() << "devices");
}

void Dialog::on_startServerBtn_clicked()
{
    outLog("start server...", false);
    if (m_adb.isRuning()) {
        const QStringList args = m_adb.arguments();
        if (args.contains(QStringLiteral("devices"))) {
            m_startServerPendingAfterDeviceRefresh = true;
            outLog("device refresh is running, will start server after it finishes");
        } else {
            outLog("wait for the end of the current adb command to run");
        }
        return;
    }
    updateBootConfig(false);

    const QString recordPath = ui->recordPathEdt->text().trimmed();
    if (!recordPath.isEmpty()) {
        Config::getInstance().saveRecordPathHistory(recordPath);
        refreshRecordPathHistoryMenu();
    }

    qsc::DeviceParams params;
    params.serial = ui->serialBox->currentText().trimmed();
    if (params.serial.isEmpty()) {
        m_startServerPendingAfterDeviceRefresh = true;
        outLog("No device selected, refreshing devices first");
        on_updateDevice_clicked();
        return;
    }
    const UserBootConfig bootConfig = Config::getInstance().getUserBootConfig();
    params.maxSize = static_cast<quint16>(kAiUiControlStreamMaxSize);
    params.bitRate = qBound<quint32>(1000000u, bootConfig.aiUiBitRate, 200000000u);
    // on devices with Android >= 10, the capture frame rate can be limited
    params.maxFps = static_cast<quint32>(qBound(0, bootConfig.aiUiMaxFps, 240));
    params.closeScreen = ui->closeScreenCheck->isChecked();
    params.useReverse = ui->useReverseCheck->isChecked();
    params.display = !ui->notDisplayCheck->isChecked();
    params.renderExpiredFrames = Config::getInstance().getRenderExpiredFrames();
    if (ui->lockOrientationBox->currentIndex() > 0) {
        params.captureOrientationLock = 1;
        params.captureOrientation = (ui->lockOrientationBox->currentIndex() - 1) * 90;
    }
    params.stayAwake = ui->stayAwakeCheck->isChecked();
    params.recordFile = ui->recordScreenCheck->isChecked();
    params.recordPath = recordPath;
    params.recordFileFormat = ui->formatBox->currentText().trimmed();
    params.serverLocalPath = getServerPath();
    params.serverRemotePath = Config::getInstance().getServerPath();
    params.pushFilePath = Config::getInstance().getPushFilePath();
    params.gameScript = getGameScript(effectiveGameScriptName(ui->gameBox->currentText()));
    params.logLevel = Config::getInstance().getLogLevel();
    params.codecOptions = getRecordCodecOptions();
    params.codecName = getRecordCodecName();
    params.scid = QRandomGenerator::global()->bounded(1, 10000) & 0x7FFFFFFF;
    params.control = true;
    params.cleanupAllOnStart = true;
    params.cleanupAllOnStop = true;
    params.streamRole = QStringLiteral("ui-video");
    m_lastDeviceParams[params.serial] = params;

    if (!qsc::IDeviceManage::getInstance().connectDevice(params)) {
        outLog("start server failed: device busy or no available local port");
        m_lastDeviceParams.remove(params.serial);
    }
}

void Dialog::on_stopServerBtn_clicked()
{
    if (qsc::IDeviceManage::getInstance().disconnectDevice(ui->serialBox->currentText().trimmed())) {
        outLog("stop server");
    }
}

void Dialog::on_wirelessConnectBtn_clicked()
{
    if (checkAdbRun()) {
        return;
    }
    QString addr = ui->deviceIpEdt->currentText().trimmed();
    if (addr.isEmpty()) {
        outLog("error: device ip is null", false);
        return;
    }

    if (!ui->devicePortEdt->currentText().isEmpty()) {
        addr += ":";
        addr += ui->devicePortEdt->currentText().trimmed();
    } else if (!ui->devicePortEdt->lineEdit()->placeholderText().isEmpty()) {
        addr += ":";
        addr += ui->devicePortEdt->lineEdit()->placeholderText().trimmed();
    } else {
        outLog("error: device port is null", false);
        return;
    }

    // 保存IP历史记录 - 只保存IP部分,不包含端口
    QString ip = addr.split(":").first();
    if (!ip.isEmpty()) {
        saveIpHistory(ip);
    }
    
    // 保存端口历史记录
    QString port = addr.split(":").last();
    if (!port.isEmpty() && port != ip) {
        savePortHistory(port);
    }

    outLog("wireless connect...", false);
    QStringList adbArgs;
    adbArgs << "connect";
    adbArgs << addr;
    m_adb.execute("", adbArgs);
}

void Dialog::on_startAdbdBtn_clicked()
{
    if (checkAdbRun()) {
        return;
    }
    outLog("start devices adbd...", false);
    // adb tcpip 5555
    QStringList adbArgs;
    adbArgs << "tcpip";
    adbArgs << "5555";
    m_adb.execute(ui->serialBox->currentText().trimmed(), adbArgs);
}

void Dialog::outLog(const QString &log, bool newLine)
{
    // avoid sub thread update ui
    QString backLog = log;
    QTimer::singleShot(0, this, [this, backLog, newLine]() {
        ui->outEdit->append(backLog);
        if (newLine) {
            ui->outEdit->append("<br/>");
        }
    });
}

bool Dialog::filterLog(const QString &log)
{
    if (log.contains("app_proces")) {
        return true;
    }
    if (log.contains("Unable to set geometry")) {
        return true;
    }
    return false;
}

bool Dialog::checkAdbRun()
{
    if (m_adb.isRuning()) {
        outLog("wait for the end of the current command to run");
    }
    return m_adb.isRuning();
}

void Dialog::on_getIPBtn_clicked()
{
    if (checkAdbRun()) {
        return;
    }

    outLog("get ip...", false);
    // adb -s P7C0218510000537 shell ifconfig wlan0
    // or
    // adb -s P7C0218510000537 shell ip -f inet addr show wlan0
    QStringList adbArgs;
#if 0
    adbArgs << "shell";
    adbArgs << "ip";
    adbArgs << "-f";
    adbArgs << "inet";
    adbArgs << "addr";
    adbArgs << "show";
    adbArgs << "wlan0";
#else
    adbArgs << "shell";
    adbArgs << "ifconfig";
    adbArgs << "wlan0";
#endif
    m_adb.execute(ui->serialBox->currentText().trimmed(), adbArgs);
}

void Dialog::getIPbyIp()
{
    if (checkAdbRun()) {
        return;
    }

    QStringList adbArgs;
    adbArgs << "shell";
    adbArgs << "ip -o a";

    m_adb.execute(ui->serialBox->currentText().trimmed(), adbArgs);
}

void Dialog::onDeviceConnected(bool success, const QString &serial, const QString &deviceName, const QSize &size)
{
    Q_UNUSED(deviceName);
    if (!success) {
        outLog(QString("start server failed for %1").arg(serial.isEmpty() ? ui->serialBox->currentText().trimmed() : serial));
        return;
    }
    auto videoForm = new VideoForm(ui->framelessCheck->isChecked(), Config::getInstance().getSkin(), ui->showToolbar->isChecked());
    videoForm->setSerial(serial);

    auto device = qsc::IDeviceManage::getInstance().getDevice(serial);
    if (!device) {
        delete videoForm;
        return;
    }

    device->setUserData(static_cast<void*>(videoForm));
    device->registerDeviceObserver(videoForm);
    device->setSteerPidTuningProfile(Config::getInstance().getSteerPidTuningProfile());

    const UserBootConfig aiConfig = Config::getInstance().getUserBootConfig();
    videoForm->setAiConfigPanelModelDir(m_aiModelDir);
    videoForm->setAiConfigPanelSettings(aiConfig.aiDetectionEnabled,
                                        aiConfig.aiModelPath,
                                        aiConfig.aiConfidenceThreshold,
                                        aiConfig.aiControlEnabled,
                                        aiConfig.aiControlDryRun,
                                        aiConfig.aiAimTriggerKey,
                                        aiConfig.aiAimCoexistWithFreeLook,
                                        aiConfig.aiTargetPriority,
                                        aiConfig.aiTouchGain,
                                        aiConfig.aiTouchVerticalGain,
                                        aiConfig.aiTouchVelocityLead,
                                        aiConfig.aiTouchIntegralGain,
                                        aiConfig.aiTouchDerivativeGain,
                                        aiConfig.aiTouchMaxStepScale,
                                        aiConfig.aiTouchDeadzonePx,
                                        aiConfig.aiFilterResponseScale,
                                        aiConfig.aiPredictionLeadScale,
                                        aiConfig.aiLostPredictionFrames,
                                        aiConfig.aiRawObservation);
    videoForm->setAiConfigPanelStreamSettings(aiConfig.aiDualStreamEnabled,
                                              aiConfig.aiVisionMaxSize,
                                              aiConfig.aiVisionMaxFps,
                                              aiConfig.aiVisionBitRate,
                                              aiConfig.aiUiMaxSize,
                                              aiConfig.aiUiMaxFps,
                                              aiConfig.aiUiBitRate);
    connect(videoForm,
            &VideoForm::aiPanelConfigChanged,
            this,
            [this, videoForm](const QString &changedSerial,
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
                              bool rawObservation) {
                Q_UNUSED(changedSerial);
                Q_UNUSED(controlEnabled);
                Q_UNUSED(controlDryRun);
                Q_UNUSED(aimTriggerKey);
                Q_UNUSED(aimCoexistWithFreeLook);
                Q_UNUSED(targetPriority);
                Q_UNUSED(touchGain);
                Q_UNUSED(touchVerticalGain);
                Q_UNUSED(touchVelocityLead);
                Q_UNUSED(touchIntegralGain);
                Q_UNUSED(touchDerivativeGain);
                Q_UNUSED(touchMaxStepScale);
                Q_UNUSED(touchDeadzonePx);
                Q_UNUSED(filterResponseScale);
                Q_UNUSED(predictionLeadScale);
                const UserBootConfig previousConfig = Config::getInstance().getUserBootConfig();
                const int rawFrameHoldFrames = rawObservation ? lostPredictionFrames : 0;
                if (AiVisionObserver *observer = videoForm->aiVisionObserver()) {
                    observer->setRawFrameHoldFrames(rawFrameHoldFrames);
                }

                const bool detectionRuntimeChanged =
                    previousConfig.aiDetectionEnabled != detectionEnabled
                    || previousConfig.aiModelPath != modelPath
                    || qAbs(previousConfig.aiConfidenceThreshold - confidenceThreshold) > 0.0001;
                if (!detectionRuntimeChanged) {
                    return;
                }

                auto activeDevice = qsc::IDeviceManage::getInstance().getDevice(changedSerial);
                if (!activeDevice) {
                    return;
                }

                detachAiObserverFromVideoForm(activeDevice, videoForm);
                if (detectionEnabled && !modelPath.trimmed().isEmpty()) {
                    const qsc::DeviceParams controlParams = m_lastDeviceParams.value(changedSerial);
                    attachAiObserverToVideoForm(activeDevice,
                                                videoForm,
                                                changedSerial,
                                                modelPath,
                                                static_cast<float>(confidenceThreshold),
                                                rawFrameHoldFrames,
                                                videoForm->frameSize(),
                                                controlParams,
                                                true);
                }
            });

    if (videoForm->aiPanelDetectionEnabled()) {
        const QString modelPath = videoForm->aiPanelModelPath();
        if (!modelPath.isEmpty()) {
            attachAiObserverToVideoForm(device,
                                        videoForm,
                                        serial,
                                        modelPath,
                                        static_cast<float>(videoForm->aiPanelConfidenceThreshold()),
                                        videoForm->aiPanelRawObservationEnabled()
                                            ? videoForm->aiPanelLostPredictionFrames()
                                            : 0,
                                        size,
                                        m_lastDeviceParams.value(serial),
                                        true);
        }
    }


    videoForm->showFPS(ui->fpsCheck->isChecked());

    if (ui->alwaysTopCheck->isChecked()) {
        videoForm->staysOnTop();
    }

#ifndef Q_OS_WIN32
    // must be show before updateShowSize
    videoForm->show();
#endif
    QString name = Config::getInstance().getNickName(serial);
    if (name.isEmpty()) {
        name = Config::getInstance().getTitle();
    }
    videoForm->setWindowTitle(name + "-" + serial);
    videoForm->updateShowSize(size);

    const QRect rc = sanitizedVideoFormRestoreRect(Config::getInstance().getRect(serial), size);
    if (rc.isValid()) {
        // mark: resize is for fix setGeometry magneticwidget bug
        videoForm->resize(rc.size());
        videoForm->setGeometry(rc);
    }

#ifdef Q_OS_WIN32
    // windows是show太早可以看到resize的过程
    QTimer::singleShot(200, videoForm, [videoForm](){videoForm->show();});
#endif

    if (probeScriptEnabled()) {
        const QString scriptName = probeScriptName();
        const QString script = getGameScript(scriptName);
        auto curDevice = qsc::IDeviceManage::getInstance().getDevice(serial);
        if (!script.isEmpty() && curDevice) {
            curDevice->updateScript(script);
            const QString step = probeScriptStep();
            qInfo() << "script probe armed" << scriptName << step;
            scheduleProbeStep(this, 1200, [this, videoForm, step]() {
                if (!videoForm) {
                    return;
                }

                if (step == QStringLiteral("arm_only")) {
                    return;
                }

                const bool delayedQeRepeatSwitch = step == QStringLiteral("click_qe_repeat")
                    || step == QStringLiteral("click_qe_dual_repeat")
                    || step == QStringLiteral("click_qe_combo")
                    || step == QStringLiteral("click_qe_combo_exit");
                if (!delayedQeRepeatSwitch) {
                    sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_QuoteLeft);
                    sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_QuoteLeft);
                }

                if (step == QStringLiteral("click_z")) {
                    scheduleProbeStep(videoForm, 160, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_Z);
                    });
                    scheduleProbeStep(videoForm, 1120, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_Z);
                    });
                    return;
                }

                if (step == QStringLiteral("click_dual")) {
                    scheduleProbeStep(videoForm, 160, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_Z);
                    });
                    scheduleProbeStep(videoForm, 320, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_X);
                    });
                    scheduleProbeStep(videoForm, 1180, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_Z);
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_X);
                    });
                    return;
                }

                if (step == QStringLiteral("click_multi")) {
                    scheduleProbeStep(videoForm, 160, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_C);
                    });
                    scheduleProbeStep(videoForm, 240, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_C);
                    });
                    return;
                }

                if (step == QStringLiteral("click_twice")) {
                    scheduleProbeStep(videoForm, 160, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_Q);
                    });
                    scheduleProbeStep(videoForm, 260, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_Q);
                    });
                    return;
                }

                if (step == QStringLiteral("click_qe_repeat")) {
                    const int repeatCount = singlePointProbeRepeatEnabled() ? 20 : 8;
                    scheduleProbeStep(videoForm, 1200, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_QuoteLeft);
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_QuoteLeft);
                    });
                    for (int i = 0; i < repeatCount; ++i) {
                        const int key = (i % 2 == 0) ? Qt::Key_Q : Qt::Key_E;
                        const int pressBaseMs = 2200 + i * 34;
                        scheduleProbeStep(videoForm, pressBaseMs, [videoForm, key]() {
                            sendProbeKeyEvent(videoForm, QEvent::KeyPress, key);
                        });
                        scheduleProbeStep(videoForm, pressBaseMs + 12, [videoForm, key]() {
                            sendProbeKeyEvent(videoForm, QEvent::KeyRelease, key);
                        });
                    }
                    scheduleProbeStep(videoForm, 2200 + repeatCount * 34 + 80, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_Q);
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_E);
                    });
                    return;
                }

                if (step == QStringLiteral("click_qe_dual_repeat")) {
                    const int repeatCount = singlePointProbeRepeatEnabled() ? 20 : 8;
                    scheduleProbeStep(videoForm, 1200, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_QuoteLeft);
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_QuoteLeft);
                    });
                    for (int i = 0; i < repeatCount; ++i) {
                        const int pressBaseMs = 2200 + i * 40;
                        scheduleProbeStep(videoForm, pressBaseMs, [videoForm]() {
                            sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_Q);
                            sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_E);
                        });
                        scheduleProbeStep(videoForm, pressBaseMs + 14, [videoForm]() {
                            sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_Q);
                            sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_E);
                        });
                    }
                    scheduleProbeStep(videoForm, 2200 + repeatCount * 40 + 80, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_Q);
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_E);
                    });
                    return;
                }

                if (step == QStringLiteral("click_qe_combo")) {
                    const int repeatCount = singlePointProbeRepeatEnabled() ? 20 : 8;
                    const QPointF anchor = probePoint(videoForm, 0.70, 0.46);
                    scheduleProbeStep(videoForm, 1200, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_QuoteLeft);
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_QuoteLeft);
                    });
                    scheduleProbeStep(videoForm, 1520, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_W);
                    });
                    for (int i = 0; i < 72; ++i) {
                        scheduleProbeStep(videoForm, 1660 + i * 24, [videoForm, anchor, i]() {
                            const qreal dx = (static_cast<qreal>(i % 7) - 3.0) * 1.8;
                            const qreal dy = ((i / 7) % 2 == 0 ? -1.0 : 1.0) * (1.1 + (i % 4) * 0.55);
                            sendProbeMouseEvent(videoForm,
                                                QEvent::MouseMove,
                                                anchor + QPointF(dx, dy),
                                                Qt::NoButton,
                                                Qt::NoButton);
                        });
                    }
                    for (int i = 0; i < repeatCount; ++i) {
                        const int key = (i % 2 == 0) ? Qt::Key_Q : Qt::Key_E;
                        const int pressBaseMs = 1880 + i * 34;
                        scheduleProbeStep(videoForm, pressBaseMs, [videoForm, key]() {
                            sendProbeKeyEvent(videoForm, QEvent::KeyPress, key);
                        });
                        scheduleProbeStep(videoForm, pressBaseMs + 12, [videoForm, key]() {
                            sendProbeKeyEvent(videoForm, QEvent::KeyRelease, key);
                        });
                    }
                    scheduleProbeStep(videoForm, 1880 + repeatCount * 34 + 80, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_Q);
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_E);
                    });
                    scheduleProbeStep(videoForm, 3560, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_W);
                    });
                    return;
                }

                if (step == QStringLiteral("click_qe_combo_exit")) {
                    const int repeatCount = singlePointProbeRepeatEnabled() ? 20 : 8;
                    const QPointF anchor = probePoint(videoForm, 0.70, 0.46);
                    scheduleProbeStep(videoForm, 1200, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_QuoteLeft);
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_QuoteLeft);
                    });
                    scheduleProbeStep(videoForm, 1520, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_W);
                    });
                    for (int i = 0; i < 72; ++i) {
                        scheduleProbeStep(videoForm, 1660 + i * 24, [videoForm, anchor, i]() {
                            const qreal dx = (static_cast<qreal>(i % 7) - 3.0) * 1.8;
                            const qreal dy = ((i / 7) % 2 == 0 ? -1.0 : 1.0) * (1.1 + (i % 4) * 0.55);
                            sendProbeMouseEvent(videoForm,
                                                QEvent::MouseMove,
                                                anchor + QPointF(dx, dy),
                                                Qt::NoButton,
                                                Qt::NoButton);
                        });
                    }
                    for (int i = 0; i < repeatCount; ++i) {
                        const int key = (i % 2 == 0) ? Qt::Key_Q : Qt::Key_E;
                        const int pressBaseMs = 1880 + i * 34;
                        scheduleProbeStep(videoForm, pressBaseMs, [videoForm, key]() {
                            sendProbeKeyEvent(videoForm, QEvent::KeyPress, key);
                        });
                        scheduleProbeStep(videoForm, pressBaseMs + 12, [videoForm, key]() {
                            sendProbeKeyEvent(videoForm, QEvent::KeyRelease, key);
                        });
                    }
                    scheduleProbeStep(videoForm, 1880 + repeatCount * 34 + 80, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_Q);
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_E);
                    });
                    scheduleProbeStep(videoForm, 3560, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_W);
                    });
                    scheduleProbeStep(videoForm, 3760, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_QuoteLeft);
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_QuoteLeft);
                    });
                    return;
                }

                if (step == QStringLiteral("drag_up")) {
                    scheduleProbeStep(videoForm, 160, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_Up);
                    });
                    scheduleProbeStep(videoForm, 1600, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_Up);
                    });
                    return;
                }

                if (step == QStringLiteral("steer_up")) {
                    scheduleProbeStep(videoForm, 160, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_W);
                    });
                    scheduleProbeStep(videoForm, 1200, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_W);
                    });
                    return;
                }

                if (step == QStringLiteral("steer_up_repeat")) {
                    scheduleProbeStep(videoForm, 160, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_W);
                    });
                    scheduleProbeStep(videoForm, 900, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_W);
                    });
                    scheduleProbeStep(videoForm, 1420, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_W);
                    });
                    scheduleProbeStep(videoForm, 2160, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_W);
                    });
                    return;
                }

                if (step == QStringLiteral("steer_up_gap_repeat")) {
                    scheduleProbeStep(videoForm, 160, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_W);
                    });
                    scheduleProbeStep(videoForm, 760, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_W);
                    });
                    scheduleProbeStep(videoForm, 860, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_W);
                    });
                    scheduleProbeStep(videoForm, 1460, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_W);
                    });
                    return;
                }

                if (step == QStringLiteral("steer_switch_cycle")) {
                    scheduleProbeStep(videoForm, 160, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_W);
                    });
                    scheduleProbeStep(videoForm, 520, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_D);
                    });
                    scheduleProbeStep(videoForm, 860, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_W);
                    });
                    scheduleProbeStep(videoForm, 1180, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_S);
                    });
                    scheduleProbeStep(videoForm, 1540, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_D);
                    });
                    scheduleProbeStep(videoForm, 1860, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_A);
                    });
                    scheduleProbeStep(videoForm, 2220, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_S);
                    });
                    scheduleProbeStep(videoForm, 2620, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_A);
                    });
                    return;
                }

                if (step == QStringLiteral("steer_gap_switch_cycle")) {
                    scheduleProbeStep(videoForm, 160, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_W);
                    });
                    scheduleProbeStep(videoForm, 760, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_W);
                    });
                    scheduleProbeStep(videoForm, 810, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_D);
                    });
                    scheduleProbeStep(videoForm, 1360, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_D);
                    });
                    scheduleProbeStep(videoForm, 1420, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_S);
                    });
                    scheduleProbeStep(videoForm, 1980, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_S);
                    });
                    scheduleProbeStep(videoForm, 2040, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_A);
                    });
                    scheduleProbeStep(videoForm, 2600, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_A);
                    });
                    return;
                }

                if (step == QStringLiteral("omni_wheel")) {
                    const QPointF anchor = probePoint(videoForm, 0.50, 0.52);
                    scheduleProbeStep(videoForm, 160, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyPress, Qt::Key_Space);
                    });
                    for (int i = 0; i < 12; ++i) {
                        scheduleProbeStep(videoForm, 240 + i * 24, [videoForm, anchor, i]() {
                            const QPointF stepPos = anchor + QPointF((i + 1) * 0.05, -(i + 1) * 0.035);
                            sendProbeMouseEvent(videoForm, QEvent::MouseMove, stepPos, Qt::NoButton, Qt::NoButton);
                        });
                    }
                    scheduleProbeStep(videoForm, 700, [videoForm]() {
                        sendProbeKeyEvent(videoForm, QEvent::KeyRelease, Qt::Key_Space);
                    });
                    return;
                }

                if (step == QStringLiteral("mouse_move")) {
                    const QPointF anchor = probePoint(videoForm, 0.50, 0.50);
                    for (int i = 0; i < 18; ++i) {
                        scheduleProbeStep(videoForm, 180 + i * 28, [videoForm, anchor, i]() {
                            const QPointF stepPos = anchor + QPointF((i + 1) * 0.08, -(i + 1) * 0.05);
                            sendProbeMouseEvent(videoForm, QEvent::MouseMove, stepPos, Qt::NoButton, Qt::NoButton);
                        });
                    }
                    return;
                }

                if (step == QStringLiteral("click_mouse")) {
                    scheduleProbeStep(videoForm, 180, [videoForm]() {
                        const QPointF p = probePoint(videoForm, 0.52, 0.50);
                        sendProbeMouseEvent(videoForm, QEvent::MouseButtonPress, p, Qt::RightButton, Qt::RightButton);
                    });
                    scheduleProbeStep(videoForm, 360, [videoForm]() {
                        const QPointF p = probePoint(videoForm, 0.52, 0.50);
                        sendProbeMouseEvent(videoForm, QEvent::MouseButtonRelease, p, Qt::RightButton, Qt::NoButton);
                    });
                }
            });
        } else {
            qWarning() << "script probe file not found" << scriptName;
        }
    }

    videoForm->startAiControlProbeFromEnv(device);

    GroupController::instance().addDevice(serial);
}

VideoForm *Dialog::videoFormForSerial(const QString &serial) const
{
    if (serial.trimmed().isEmpty()) {
        return nullptr;
    }

    auto device = qsc::IDeviceManage::getInstance().getDevice(serial.trimmed());
    if (!device) {
        return nullptr;
    }

    auto data = device->getUserData();
    return data ? static_cast<VideoForm *>(data) : nullptr;
}

void Dialog::applySteerPidTuningProfile(const SteerPidTuningProfile &profile)
{
    for (int index = 0; index < ui->serialBox->count(); ++index) {
        const QString serial = ui->serialBox->itemText(index).trimmed();
        if (serial.isEmpty()) {
            continue;
        }

        auto device = qsc::IDeviceManage::getInstance().getDevice(serial);
        if (device) {
            device->setSteerPidTuningProfile(profile);
        }
    }
}

void Dialog::onDeviceDisconnected(QString serial)
{
    GroupController::instance().removeDevice(serial);
    m_lastDeviceParams.remove(serial.trimmed());
    auto device = qsc::IDeviceManage::getInstance().getDevice(serial);
    VideoForm *vf = nullptr;
    if (!device) {
        for (VideoForm *candidate : visibleVideoForms()) {
            if (candidate && candidate->serial().trimmed() == serial.trimmed()) {
                vf = candidate;
                break;
            }
        }
    } else {
        auto data = device->getUserData();
        if (data) {
            vf = static_cast<VideoForm*>(data);
        }
    }

    if (vf) {
        detachAiObserverFromVideoForm(device.data(), vf);
        if (device) {
            device->deRegisterDeviceObserver(vf);
            device->setUserData(nullptr);
        }
        vf->closeAfterDeviceDisconnected();
        vf->deleteLater();
    }
}

void Dialog::on_wirelessDisConnectBtn_clicked()
{
    if (checkAdbRun()) {
        return;
    }
    QString addr = ui->deviceIpEdt->currentText().trimmed();
    outLog("wireless disconnect...", false);
    QStringList adbArgs;
    adbArgs << "disconnect";
    adbArgs << addr;
    m_adb.execute("", adbArgs);
}

void Dialog::on_selectRecordPathBtn_clicked()
{
    QFileDialog::Options options = QFileDialog::DontResolveSymlinks | QFileDialog::ShowDirsOnly;
    QString directory = QFileDialog::getExistingDirectory(this, tr("select path"), "", options);
    directory = directory.trimmed();
    ui->recordPathEdt->setText(directory);
    if (!directory.isEmpty()) {
        Config::getInstance().saveRecordPathHistory(directory);
        refreshRecordPathHistoryMenu();
    }
}

void Dialog::on_recordPathEdt_textChanged(const QString &arg1)
{
    const QString recordPath = arg1.trimmed();
    ui->recordPathEdt->setToolTip(recordPath);
    ui->notDisplayCheck->setCheckable(!recordPath.isEmpty());
}

void Dialog::on_adbCommandBtn_clicked()
{
    execAdbCmd();
}

void Dialog::on_stopAdbBtn_clicked()
{
    m_adb.kill();
}

void Dialog::on_clearOut_clicked()
{
    ui->outEdit->clear();
}

void Dialog::on_stopAllServerBtn_clicked()
{
    qsc::IDeviceManage::getInstance().disconnectAllDevice();
}

void Dialog::on_refreshGameScriptBtn_clicked()
{
    const QString currentSelection = visibleGameScriptName(effectiveGameScriptName(ui->gameBox->currentText()));
    ui->gameBox->clear();
    QDir dir(getKeyMapPath());
    if (!dir.exists()) {
        outLog("keymap directory not find", true);
        return;
    }
    dir.setFilter(QDir::Files | QDir::NoSymLinks);
    QFileInfoList list = dir.entryInfoList();
    QFileInfo fileInfo;
    int size = list.size();
    for (int i = 0; i < size; ++i) {
        fileInfo = list.at(i);
        ui->gameBox->addItem(fileInfo.fileName());
    }

    if (!currentSelection.isEmpty()) {
        const int idx = ui->gameBox->findText(currentSelection);
        if (idx >= 0) {
            ui->gameBox->setCurrentIndex(idx);
        }
    }
}

void Dialog::on_applyScriptBtn_clicked()
{
    auto curSerial = ui->serialBox->currentText().trimmed();
    auto device = qsc::IDeviceManage::getInstance().getDevice(curSerial);
    if (!device) {
        return;
    }

    device->updateScript(getGameScript(effectiveGameScriptName(ui->gameBox->currentText())));
}

void Dialog::on_recordScreenCheck_clicked(bool checked)
{
    if (!checked) {
        return;
    }

    QString fileDir(ui->recordPathEdt->text().trimmed());
    if (fileDir.isEmpty()) {
        qWarning() << "please select record save path!!!";
        ui->recordScreenCheck->setChecked(false);
    }
}

void Dialog::on_usbConnectBtn_clicked()
{
    on_stopAllServerBtn_clicked();
    delayMs(200);
    on_updateDevice_clicked();
    delayMs(200);

    int firstUsbDevice = findDeviceFromeSerialBox(false);
    if (-1 == firstUsbDevice) {
        qWarning() << "No use device is found!";
        return;
    }
    ui->serialBox->setCurrentIndex(firstUsbDevice);

    on_startServerBtn_clicked();
}

int Dialog::findDeviceFromeSerialBox(bool wifi)
{
    QString regStr = "\\b(?:(?:25[0-5]|2[0-4][0-9]|[01]?[0-9][0-9]?)\\.){3}(?:25[0-5]|2[0-4][0-9]|[01]?[0-9][0-9]?)\\:([0-9]|[1-9]\\d|[1-9]\\d{2}|[1-9]\\d{3}|[1-5]\\d{4}|6[0-4]\\d{3}|65[0-4]\\d{2}|655[0-2]\\d|6553[0-5])\\b";
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
    QRegExp regIP(regStr);
#else
    QRegularExpression regIP(regStr);
#endif
    for (int i = 0; i < ui->serialBox->count(); ++i) {
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
        bool isWifi = regIP.exactMatch(ui->serialBox->itemText(i));
#else
        bool isWifi = regIP.match(ui->serialBox->itemText(i)).hasMatch();
#endif
        bool found = wifi ? isWifi : !isWifi;
        if (found) {
            return i;
        }
    }

    return -1;
}

void Dialog::on_wifiConnectBtn_clicked()
{
    on_stopAllServerBtn_clicked();
    delayMs(200);

    on_updateDevice_clicked();
    delayMs(200);

    int firstUsbDevice = findDeviceFromeSerialBox(false);
    if (-1 == firstUsbDevice) {
        qWarning() << "No use device is found!";
        return;
    }
    ui->serialBox->setCurrentIndex(firstUsbDevice);

    on_getIPBtn_clicked();
    delayMs(200);

    on_startAdbdBtn_clicked();
    delayMs(1000);

    on_wirelessConnectBtn_clicked();
    delayMs(2000);

    on_updateDevice_clicked();
    delayMs(200);

    int firstWifiDevice = findDeviceFromeSerialBox(true);
    if (-1 == firstWifiDevice) {
        qWarning() << "No wifi device is found!";
        return;
    }
    ui->serialBox->setCurrentIndex(firstWifiDevice);

    on_startServerBtn_clicked();
}

void Dialog::on_connectedPhoneList_itemDoubleClicked(QListWidgetItem *item)
{
    Q_UNUSED(item);
    ui->serialBox->setCurrentIndex(ui->connectedPhoneList->currentRow());
    on_startServerBtn_clicked();
}

void Dialog::on_updateNameBtn_clicked()
{
    if (ui->serialBox->count() != 0) {
        if (ui->userNameEdt->text().isEmpty()) {
            Config::getInstance().setNickName(ui->serialBox->currentText(), "Phone");
        } else {
            Config::getInstance().setNickName(ui->serialBox->currentText(), ui->userNameEdt->text());
        }

        on_updateDevice_clicked();

        qDebug() << "Update OK!";
    } else {
        qWarning() << "No device is connected!";
    }
}

void Dialog::on_useSingleModeCheck_clicked()
{
    if (ui->useSingleModeCheck->isChecked()) {
        ui->rightWidget->hide();
    } else {
        ui->rightWidget->show();
    }

    adjustSize();
}

void Dialog::on_serialBox_currentIndexChanged(const QString &arg1)
{
    ui->userNameEdt->setText(Config::getInstance().getNickName(arg1));
}

quint32 Dialog::getBitRate()
{
    return ui->bitRateEdit->text().trimmed().toUInt() *
            (ui->bitRateBox->currentText() == QString("Mbps") ? 1000000 : 1000);
}

int Dialog::getRecordMaxFps() const
{
    const int overrideFps = m_recordMaxFpsSpin ? m_recordMaxFpsSpin->value() : 0;
    return overrideFps > 0 ? overrideFps : Config::getInstance().getMaxFps();
}

QString Dialog::getRecordCodecName() const
{
    const QString overrideCodecName = m_recordCodecNameEdt ? m_recordCodecNameEdt->text().trimmed() : QString();
    return overrideCodecName.isEmpty() ? Config::getInstance().getCodecName().trimmed() : overrideCodecName;
}

QString Dialog::getRecordCodecOptions() const
{
    const QString overrideCodecOptions = m_recordCodecOptionsEdt ? m_recordCodecOptionsEdt->text().trimmed() : QString();
    return overrideCodecOptions.isEmpty() ? Config::getInstance().getCodecOptions().trimmed() : overrideCodecOptions;
}

const QString &Dialog::getServerPath()
{
    static QString serverPath;
    if (serverPath.isEmpty()) {
        serverPath = QString::fromLocal8Bit(qgetenv("QTSCRCPY_SERVER_PATH"));
        QFileInfo fileInfo(serverPath);
        if (serverPath.isEmpty() || !fileInfo.isFile()) {
            serverPath = QCoreApplication::applicationDirPath() + "/" QSC_SCRCPY_SERVER_ARTIFACT;
        }
    }
    return serverPath;
}

void Dialog::on_startAudioBtn_clicked()
{
    if (ui->serialBox->count() == 0) {
        qWarning() << "No device is connected!";
        return;
    }

    m_audioOutput.start(ui->serialBox->currentText(), 28200);
}

void Dialog::on_stopAudioBtn_clicked()
{
    m_audioOutput.stop();
}

void Dialog::on_installSndcpyBtn_clicked()
{
    if (ui->serialBox->count() == 0) {
        qWarning() << "No device is connected!";
        return;
    }
    m_audioOutput.installonly(ui->serialBox->currentText(), 28200);
}

void Dialog::on_autoUpdatecheckBox_toggled(bool checked)
{
    if (checked) {
        m_autoUpdatetimer.start(5000);
    } else {
        m_autoUpdatetimer.stop();
    }
}

void Dialog::loadIpHistory()
{
    QStringList ipList = Config::getInstance().getIpHistory();
    ui->deviceIpEdt->clear();
    ui->deviceIpEdt->addItems(ipList);
    ui->deviceIpEdt->setContentsMargins(0, 0, 0, 0);

    if (ui->deviceIpEdt->lineEdit()) {
        ui->deviceIpEdt->lineEdit()->setMaxLength(128);
        ui->deviceIpEdt->lineEdit()->setPlaceholderText("192.168.0.1");
    }
}

void Dialog::saveIpHistory(const QString &ip)
{
    if (ip.isEmpty()) {
        return;
    }
    
    Config::getInstance().saveIpHistory(ip);
    
    // 更新ComboBox
    loadIpHistory();
    ui->deviceIpEdt->setCurrentText(ip);
}

void Dialog::showIpEditMenu(const QPoint &pos)
{
    QMenu *menu = ui->deviceIpEdt->lineEdit()->createStandardContextMenu();
    menu->addSeparator();
    
    QAction *clearHistoryAction = new QAction(tr("Clear History"), menu);
    connect(clearHistoryAction, &QAction::triggered, this, [this]() {
        Config::getInstance().clearIpHistory();
        loadIpHistory();
    });
    
    menu->addAction(clearHistoryAction);
    menu->exec(ui->deviceIpEdt->lineEdit()->mapToGlobal(pos));
    delete menu;
}

void Dialog::loadPortHistory()
{
    QStringList portList = Config::getInstance().getPortHistory();
    ui->devicePortEdt->clear();
    ui->devicePortEdt->addItems(portList);
    ui->devicePortEdt->setContentsMargins(0, 0, 0, 0);

    if (ui->devicePortEdt->lineEdit()) {
        ui->devicePortEdt->lineEdit()->setMaxLength(6);
        ui->devicePortEdt->lineEdit()->setPlaceholderText("5555");
    }
}

void Dialog::savePortHistory(const QString &port)
{
    if (port.isEmpty()) {
        return;
    }
    
    Config::getInstance().savePortHistory(port);
    
    // 更新ComboBox
    loadPortHistory();
    ui->devicePortEdt->setCurrentText(port);
}

void Dialog::refreshRecordPathHistoryMenu()
{
    if (!m_recordPathHistoryMenu || !m_recordPathHistoryBtn) {
        return;
    }

    m_recordPathHistoryMenu->clear();
    const QStringList pathHistory = Config::getInstance().getRecordPathHistory();
    m_recordPathHistoryBtn->setEnabled(!pathHistory.isEmpty());

    if (pathHistory.isEmpty()) {
        QAction *emptyAction = m_recordPathHistoryMenu->addAction(tr("No recent paths"));
        emptyAction->setEnabled(false);
        return;
    }

    for (const QString &path : pathHistory) {
        QAction *pathAction = m_recordPathHistoryMenu->addAction(path);
        connect(pathAction, &QAction::triggered, this, [this, path]() {
            ui->recordPathEdt->setText(path);
        });
    }

    m_recordPathHistoryMenu->addSeparator();
    QAction *clearHistoryAction = m_recordPathHistoryMenu->addAction(tr("Clear History"));
    connect(clearHistoryAction, &QAction::triggered, this, [this]() {
        Config::getInstance().clearRecordPathHistory();
        refreshRecordPathHistoryMenu();
    });
}

void Dialog::refreshAiModelList(const QString &selectedPath)
{
    if (!m_aiModelBox) {
        return;
    }

    const QString requestedPath = selectedPath.trimmed().isEmpty() ? selectedAiModelPath() : selectedPath.trimmed();
    const QString wantedPath = AiModelCatalog::resolvePreferredModelPath(requestedPath);
    const QString previousText = m_aiModelBox->currentText().trimmed();
    QStringList skippedModelNotes;

    m_aiModelBox->clear();

    QDir modelDir(m_aiModelDir);
    const QFileInfoList modelFiles = modelDir.entryInfoList(QStringList() << QStringLiteral("*.onnx"),
                                                            QDir::Files | QDir::Readable,
                                                            QDir::Name | QDir::IgnoreCase);
    for (const QFileInfo &modelInfo : modelFiles) {
        const QString incompatibilityReason = AiModelCatalog::probeModelCompatibility(modelInfo.absoluteFilePath());
        if (!incompatibilityReason.isEmpty()) {
            skippedModelNotes << QStringLiteral("%1: %2").arg(modelInfo.fileName(), incompatibilityReason);
            continue;
        }
        m_aiModelBox->addItem(modelInfo.fileName(), modelInfo.absoluteFilePath());
    }

    if (!wantedPath.isEmpty() && QFileInfo(wantedPath).exists() && m_aiModelBox->findData(wantedPath) < 0) {
        const QFileInfo modelInfo(wantedPath);
        const QString incompatibilityReason = AiModelCatalog::probeModelCompatibility(modelInfo.absoluteFilePath());
        if (incompatibilityReason.isEmpty()) {
            m_aiModelBox->addItem(modelInfo.fileName(), modelInfo.absoluteFilePath());
        } else {
            skippedModelNotes << QStringLiteral("%1: %2").arg(modelInfo.fileName(), incompatibilityReason);
        }
    }

    if (m_aiModelBox->count() == 0) {
        m_aiModelBox->addItem(skippedModelNotes.isEmpty() ? tr("No ONNX models found")
                                                          : tr("No compatible ONNX models found"));
        m_aiModelBox->setItemData(0, QVariant());
        m_aiModelBox->setEnabled(false);
        m_aiModelBox->setToolTip(skippedModelNotes.isEmpty()
                                     ? tr("No readable ONNX models were found in the current model directory.")
                                     : tr("Skipped incompatible models:\n%1").arg(skippedModelNotes.join(QStringLiteral("\n"))));
        return;
    }

    int targetIndex = -1;
    if (!wantedPath.isEmpty()) {
        targetIndex = m_aiModelBox->findData(wantedPath);
    }
    if (targetIndex < 0 && !previousText.isEmpty()) {
        targetIndex = m_aiModelBox->findText(previousText);
    }
    if (targetIndex < 0) {
        targetIndex = m_aiModelBox->findText(AiModelCatalog::defaultModelFileName(), Qt::MatchFixedString);
    }
    if (targetIndex < 0) {
        targetIndex = 0;
    }
    m_aiModelBox->setCurrentIndex(targetIndex);
    m_aiModelBox->setEnabled(!m_aiDetectCheck || m_aiDetectCheck->isChecked());
    m_aiModelBox->setToolTip(skippedModelNotes.isEmpty()
                                 ? tr("Select a compatible local ONNX model for the overlay.")
                                 : tr("Compatible models only. Skipped:\n%1").arg(skippedModelNotes.join(QStringLiteral("\n"))));
}

QString Dialog::selectedAiModelPath() const
{
    if (!m_aiModelBox || m_aiModelBox->currentIndex() < 0) {
        return QString();
    }

    const QVariant pathData = m_aiModelBox->currentData();
    if (!pathData.isValid()) {
        return QString();
    }

    return pathData.toString().trimmed();
}

void Dialog::reconfigureAiObservers()
{
    const bool enabled = m_aiDetectCheck && m_aiDetectCheck->isChecked();
    const QString modelPath = selectedAiModelPath();
    const float confidenceThreshold = m_aiConfidenceSpin ? static_cast<float>(m_aiConfidenceSpin->value()) : 0.30f;

    for (int index = 0; index < ui->serialBox->count(); ++index) {
        const QString serial = ui->serialBox->itemText(index).trimmed();
        if (serial.isEmpty()) {
            continue;
        }

        auto device = qsc::IDeviceManage::getInstance().getDevice(serial);
        if (!device) {
            continue;
        }

        auto data = device->getUserData();
        if (!data) {
            continue;
        }

        VideoForm *videoForm = static_cast<VideoForm *>(data);
        detachAiObserverFromVideoForm(device, videoForm);
        if (!enabled || modelPath.isEmpty()) {
            continue;
        }

        const UserBootConfig config = Config::getInstance().getUserBootConfig();
        attachAiObserverToVideoForm(device,
                                    videoForm,
                                    serial,
                                    modelPath,
                                    confidenceThreshold,
                                    config.aiRawObservation ? config.aiLostPredictionFrames : 0,
                                    videoForm->frameSize(),
                                    m_lastDeviceParams.value(serial),
                                    true);
    }
}

void Dialog::applyDatasetRecordingPreset()
{
    ui->bitRateEdit->setText(QStringLiteral("30"));
    ui->bitRateBox->setCurrentText(QStringLiteral("Mbps"));
    const int originalIndex = ui->maxSizeBox->findText(tr("original"));
    if (originalIndex >= 0) {
        ui->maxSizeBox->setCurrentIndex(originalIndex);
    }
    ui->formatBox->setCurrentText(QStringLiteral("mp4"));
    if (m_recordMaxFpsSpin) {
        m_recordMaxFpsSpin->setValue(30);
    }
    if (m_recordCodecNameEdt) {
        m_recordCodecNameEdt->clear();
    }
    if (m_recordCodecOptionsEdt) {
        m_recordCodecOptionsEdt->clear();
    }
}

void Dialog::showPortEditMenu(const QPoint &pos)
{
    QMenu *menu = ui->devicePortEdt->lineEdit()->createStandardContextMenu();
    menu->addSeparator();
    
    QAction *clearHistoryAction = new QAction(tr("Clear History"), menu);
    connect(clearHistoryAction, &QAction::triggered, this, [this]() {
        Config::getInstance().clearPortHistory();
        loadPortHistory();
    });
    
    menu->addAction(clearHistoryAction);
    menu->exec(ui->devicePortEdt->lineEdit()->mapToGlobal(pos));
    delete menu;
}
