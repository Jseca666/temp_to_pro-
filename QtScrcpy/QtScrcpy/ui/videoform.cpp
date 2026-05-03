#include <QAbstractItemModel>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
// #include <QDesktopWidget>
#include <QAbstractSpinBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QGridLayout>
#include <QImage>
#include <QLabel>
#include <QJsonArray>
#include <QListWidget>
#include <QMessageBox>
#include <QMetaObject>
#include <QMimeData>
#include <QMouseEvent>
#include <QMoveEvent>
#include <QMutexLocker>
#include <QPainter>
#include <QPalette>
#include <QRegularExpression>
#include <QScreen>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyleOption>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>
#include <QAbstractItemView>
#include <QtMath>
#include <QtWidgets/QHBoxLayout>

#include <chrono>

#if defined(Q_OS_WIN32)
#include <Windows.h>
#include <mmsystem.h>
#pragma comment(lib, "Winmm.lib")
#endif

#include "config.h"
#include "aicontrolpanel.h"
#include "aicontrolproberunner.h"
#include "asyncboundedlogwriter.h"
#include "diagnosticsloggate.h"
#include "d3d11videowidget.h"
#include "iconhelper.h"
#include "manualcontrolplane.h"
#include "qyuvopenglwidget.h"
#include "rawinputservice.h"
#include "toolform.h"
#include "videorenderer.h"
#include "../ai/aiaimcontrolloop.h"
#include "../ai/aicalibrationpulse.h"
#include "../ai/aicontrolsettings.h"
#include "../ai/airecognitionstatehub.h"
#include "../ai/aimodelcatalog.h"
#include "../ai/aioverlaywidget.h"
#include "../ai/aivisionobserver.h"
#include "mousetap/mousetap.h"
#include "ui_videoform.h"
#include "videoform.h"

namespace {

static QPointF mapToVideoLocal(const QWidget *videoWidget, const QPointF &formLocalPos)
{
    return formLocalPos - QPointF(videoWidget->geometry().topLeft());
}

qint64 steadyNowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

qint64 visualEffectDelayNs()
{
    return AiControlSettings::kAiControlVisualEffectDelayMs * 1000000LL;
}

void appendVideoLatencyLog(const QString &line)
{
    if (!qsc::diagnostics::systemLogEnabled()) {
        return;
    }
    qsc::diagnostics::enqueueLine(QCoreApplication::applicationDirPath() + QStringLiteral("/video_latency_live.log"),
                                  QDateTime::currentDateTime().toString(Qt::ISODateWithMs) + QLatin1Char(' ') + line);
}

bool envFlagEnabled(const char *name)
{
    const QByteArray value = qgetenv(name).trimmed().toLower();
    return value == "1" || value == "true" || value == "yes" || value == "on";
}

bool transportProbeEnabled()
{
    return qsc::diagnostics::systemLogEnabled();
}

void appendTransportProbeLog(const QString &line, bool force = false)
{
    if (!transportProbeEnabled()) {
        return;
    }
    qsc::diagnostics::enqueueLine(QCoreApplication::applicationDirPath() + QStringLiteral("/transport_probe_live.log"),
                                  QDateTime::currentDateTime().toString(Qt::ISODateWithMs) + QLatin1Char(' ') + line,
                                  force);
}

bool rawMouseInputEnabled()
{
    return envFlagEnabled("QTSCRCPY_ENABLE_RAW_MOUSE_INPUT")
        || envFlagEnabled("QTSCRCPY_MOUSE_RAW_RELATIVE");
}

bool envFlagEnabledByDefault(const char *name, bool defaultValue)
{
    const QByteArray value = qgetenv(name).trimmed().toLower();
    if (value.isEmpty()) {
        return defaultValue;
    }
    if (value == "0" || value == "false" || value == "no" || value == "off") {
        return false;
    }
    if (value == "1" || value == "true" || value == "yes" || value == "on") {
        return true;
    }
    return defaultValue;
}

bool gameplayRawMouseInputEnabled()
{
#if defined(Q_OS_WIN32)
    return envFlagEnabledByDefault("QTSCRCPY_GAMEPLAY_RAW_MOUSE_INPUT", true);
#else
    return false;
#endif
}

bool manualRawInputServiceEnabled()
{
#if defined(Q_OS_WIN32)
    return envFlagEnabledByDefault("QTSCRCPY_MANUAL_RAW_INPUT_SERVICE", true);
#else
    return false;
#endif
}

bool gameplayTimerResolutionEnabled()
{
#if defined(Q_OS_WIN32)
    return envFlagEnabledByDefault("QTSCRCPY_GAMEPLAY_TIMER_RESOLUTION_1MS", true);
#else
    return false;
#endif
}

int envIntValue(const char *name, int fallback)
{
    bool ok = false;
    const int value = qgetenv(name).trimmed().toInt(&ok);
    return ok ? value : fallback;
}

bool useD3D11GpuVideoRenderer()
{
#if defined(Q_OS_WIN)
    return envFlagEnabled("QTSCRCPY_VIDEO_HWDEC_ZERO_COPY")
        && envFlagEnabled("QTSCRCPY_VIDEO_ENABLE_D3D11_RENDER");
#else
    return false;
#endif
}

bool hasAiProjectionOverlayContent(const AiOverlayState &state)
{
    if (!state.detections.isEmpty()) {
        return true;
    }
    return state.control.visible && state.control.hasTarget;
}

qreal normalizedRectIou(const QRectF &lhs, const QRectF &rhs)
{
    const QRectF a = lhs.normalized();
    const QRectF b = rhs.normalized();
    if (!a.isValid() || a.isEmpty() || !b.isValid() || b.isEmpty()) {
        return 0.0;
    }

    const qreal ix1 = qMax(a.left(), b.left());
    const qreal iy1 = qMax(a.top(), b.top());
    const qreal ix2 = qMin(a.right(), b.right());
    const qreal iy2 = qMin(a.bottom(), b.bottom());
    const qreal iw = qMax<qreal>(0.0, ix2 - ix1);
    const qreal ih = qMax<qreal>(0.0, iy2 - iy1);
    const qreal intersection = iw * ih;
    return intersection / qMax<qreal>(a.width() * a.height() + b.width() * b.height() - intersection, 1e-6);
}

qreal normalizedRectDistancePx(const QRectF &lhs, const QRectF &rhs, const QSize &frameSize)
{
    const qreal frameWidth = qMax(1, frameSize.width());
    const qreal frameHeight = qMax(1, frameSize.height());
    const QPointF a = lhs.normalized().center();
    const QPointF b = rhs.normalized().center();
    const qreal dx = (a.x() - b.x()) * frameWidth;
    const qreal dy = (a.y() - b.y()) * frameHeight;
    return qSqrt(dx * dx + dy * dy);
}

QString normalizedRectCwhText(const QRectF &rect, const QSize &frameSize, int precision)
{
    const QRectF normalized = rect.normalized();
    if (!normalized.isValid() || normalized.isEmpty() || !frameSize.isValid()) {
        return QStringLiteral("-");
    }

    const qreal frameWidth = qMax(1, frameSize.width());
    const qreal frameHeight = qMax(1, frameSize.height());
    return QStringLiteral("%1,%2,%3,%4")
        .arg(normalized.center().x() * frameWidth, 0, 'f', precision)
        .arg(normalized.center().y() * frameHeight, 0, 'f', precision)
        .arg(normalized.width() * frameWidth, 0, 'f', precision)
        .arg(normalized.height() * frameHeight, 0, 'f', precision);
}

const AiDetectionOverlayItem *findTargetDetectionItem(const AiOverlayState &state,
                                                       const AiControlDryRunState &control,
                                                       const QSize &frameSize)
{
    if (control.targetTrackId >= 0) {
        for (const AiDetectionOverlayItem &item : state.detections) {
            if (item.trackId == control.targetTrackId) {
                return &item;
            }
        }
    }

    const AiDetectionOverlayItem *best = nullptr;
    qreal bestDistance = 0.0;
    for (const AiDetectionOverlayItem &item : state.detections) {
        if (!item.normalizedRect.isValid() || item.normalizedRect.isEmpty()) {
            continue;
        }
        const qreal distance = normalizedRectDistancePx(control.targetRect, item.normalizedRect, frameSize);
        if (!best || distance < bestDistance) {
            best = &item;
            bestDistance = distance;
        }
    }
    return best;
}

const AiDetectionOverlayItem *findNearestRawDetectionItem(const AiOverlayState &state,
                                                          const QRectF &targetRect,
                                                          const QSize &frameSize,
                                                          qreal *distancePx,
                                                          qreal *iou)
{
    const AiDetectionOverlayItem *best = nullptr;
    qreal bestDistance = 0.0;
    qreal bestIou = 0.0;
    for (const AiDetectionOverlayItem &item : state.rawDetections) {
        if (!item.normalizedRect.isValid() || item.normalizedRect.isEmpty()) {
            continue;
        }
        const qreal distance = normalizedRectDistancePx(targetRect, item.normalizedRect, frameSize);
        if (!best || distance < bestDistance) {
            best = &item;
            bestDistance = distance;
            bestIou = normalizedRectIou(targetRect, item.normalizedRect);
        }
    }
    if (distancePx) {
        *distancePx = best ? bestDistance : 0.0;
    }
    if (iou) {
        *iou = best ? bestIou : 0.0;
    }
    return best;
}

#if defined(Q_OS_WIN)
D3D11VideoWidget *d3d11VideoRenderer(VideoFrameRenderer *renderer)
{
    return dynamic_cast<D3D11VideoWidget *>(renderer);
}
#endif

#if defined(Q_OS_WIN32)
static bool registerRawMouseInput(HWND hwnd, bool enable)
{
    RAWINPUTDEVICE rawInputDevice{};
    rawInputDevice.usUsagePage = 0x01;
    rawInputDevice.usUsage = 0x02;
    rawInputDevice.dwFlags = enable ? 0 : RIDEV_REMOVE;
    rawInputDevice.hwndTarget = enable ? hwnd : nullptr;
    return RegisterRawInputDevices(&rawInputDevice, 1, sizeof(rawInputDevice)) == TRUE;
}

static QRect qRectFromNativeRect(const RECT &rect)
{
    return QRect(QPoint(static_cast<int>(rect.left), static_cast<int>(rect.top)),
                 QSize(static_cast<int>(rect.right - rect.left),
                       static_cast<int>(rect.bottom - rect.top)));
}

static bool clipRectMatchesExpected(const QRect &actual, const QRect &expected)
{
    if (actual.isEmpty() || expected.isEmpty()) {
        return false;
    }

    const int tolerancePx = 4;
    return qAbs(actual.left() - expected.left()) <= tolerancePx
        && qAbs(actual.top() - expected.top()) <= tolerancePx
        && qAbs(actual.right() - expected.right()) <= tolerancePx
        && qAbs(actual.bottom() - expected.bottom()) <= tolerancePx;
}

static QRect virtualDesktopGeometry()
{
    QRect bounds;
    const auto screens = QGuiApplication::screens();
    for (QScreen *screen : screens) {
        if (!screen) {
            continue;
        }
        bounds = bounds.isEmpty() ? screen->geometry() : bounds.united(screen->geometry());
    }
    return bounds;
}

constexpr int kGrabCursorInsetPx = 40;

struct TimerResolutionLeaseState
{
    bool active = false;
    int refs = 0;
    int result = static_cast<int>(TIMERR_NOERROR);
};

static TimerResolutionLeaseState updateGameplayTimerResolutionLease(bool acquire)
{
    static QMutex mutex;
    static int refs = 0;
    static bool active = false;
    static MMRESULT lastResult = TIMERR_NOERROR;

    QMutexLocker locker(&mutex);
    if (acquire) {
        if (refs == 0) {
            lastResult = timeBeginPeriod(1);
            active = (lastResult == TIMERR_NOERROR);
            refs = active ? 1 : 0;
        } else {
            ++refs;
        }
    } else if (refs > 0) {
        --refs;
        if (refs == 0) {
            if (active) {
                timeEndPeriod(1);
            }
            active = false;
        }
    }

    TimerResolutionLeaseState state;
    state.active = active;
    state.refs = refs;
    state.result = static_cast<int>(lastResult);
    return state;
}
#endif

}

VideoForm::VideoForm(bool framelessWindow, bool skin, bool showToolbar, QWidget *parent) : QWidget(parent), ui(new Ui::videoForm), m_skin(skin)
{
    ui->setupUi(this);
    initUI();
    installShortcut();
    updateShowSize(size());
    bool vertical = size().height() > size().width();
    this->show_toolbar = showToolbar;
    if (m_skin) {
        updateStyleSheet(vertical);
    }
    if (framelessWindow) {
        setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
    }
}

VideoForm::~VideoForm()
{
    stopAiCalibrationPulse(true);
    releaseAiTouchControl();
    flushMouseIngressProbes(true);
    updateGameplayTimerResolution(false);
    updateRawMouseInputRegistration(false);
    if (m_aiControlPanel) {
        m_aiControlPanel->hide();
    }
    if (m_aiControlThread) {
        m_aiControlThread->quit();
        m_aiControlThread->wait(2000);
    }
    resetScriptInputDispatcher();
    if (m_scriptInputThread) {
        m_scriptInputThread->quit();
        m_scriptInputThread->wait(2000);
    }
    delete ui;
}

void VideoForm::initUI()
{
    const bool useD3D11Renderer = useD3D11GpuVideoRenderer();
    if (m_skin) {
        QPixmap phone;
        if (phone.load(":/res/phone.png")) {
            m_widthHeightRatio = 1.0f * phone.width() / phone.height();
        }

#ifndef Q_OS_OSX
        // mac下去掉标题栏影响showfullscreen
        // Remove the title bar.
        setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
        // Build a shaped window from the skin image.
        if (useD3D11Renderer && !envFlagEnabled("QTSCRCPY_VIDEO_D3D11_TRANSLUCENT_WINDOW")) {
            // Layered translucent top-level windows and native D3D11 child HWNDs
            // can flash during window moves. Prefer an opaque host for the GPU path.
            setAttribute(Qt::WA_TranslucentBackground, false);
            setAutoFillBackground(true);
            QPalette pal = palette();
            pal.setColor(QPalette::Window, QColor(0, 0, 0));
            setPalette(pal);
        } else {
            setAttribute(Qt::WA_TranslucentBackground);
        }
#endif
    }

    if (useD3D11Renderer) {
#if defined(Q_OS_WIN)
        D3D11VideoWidget *renderer = new D3D11VideoWidget();
        m_videoRenderer = renderer;
        m_videoWidget = renderer->widget();
#endif
    }
    if (!m_videoRenderer) {
        QYUVOpenGLWidget *renderer = new QYUVOpenGLWidget();
        m_videoRenderer = renderer;
        m_videoWidget = renderer->widget();
    }
    m_videoWidget->hide();
    ui->keepRatioWidget->setWidget(m_videoWidget);
    ui->keepRatioWidget->setWidthHeightRatio(m_widthHeightRatio);

#if defined(Q_OS_WIN)
    if (!d3d11VideoRenderer(m_videoRenderer)) {
#endif
        m_aiOverlayWidget = new AiOverlayWidget(m_videoWidget);
        m_aiOverlayWidget->hide();
        m_aiOverlayWidget->raise();
#if defined(Q_OS_WIN)
    }
#endif
    m_scriptInputThread = new QThread(this);
    m_scriptInputThread->setObjectName(QStringLiteral("ScriptInputThread"));
    m_manualControlPlane = new ManualControlPlane();
    connect(m_scriptInputThread, &QThread::finished, m_manualControlPlane, &QObject::deleteLater);
    m_manualControlPlane->moveToThread(m_scriptInputThread);
#if defined(Q_OS_WIN32)
    m_rawInputService.reset(new RawInputService());
    QPointer<ManualControlPlane> manualPlane = m_manualControlPlane;
    m_rawInputService->setDeltaSink([manualPlane](const QPointF &delta) {
        if (!manualPlane
            || (qAbs(delta.x()) < 1e-9 && qAbs(delta.y()) < 1e-9)) {
            return;
        }
        const quint64 generation = manualPlane->currentGeneration();
        QMetaObject::invokeMethod(manualPlane.data(), [manualPlane, delta, generation]() {
            if (manualPlane) {
                manualPlane->enqueueRawRelativeDelta(delta, generation);
            }
        }, Qt::QueuedConnection);
    });
#endif
    m_scriptInputThread->start(QThread::HighPriority);
    updateManualControlContext(QStringLiteral("init"));

    m_aiControlThread = new QThread(this);
    m_aiControlThread->setObjectName(QStringLiteral("AiControlThread"));
    m_aiControlLoop = new AiAimControlLoop();
    m_aiControlLoop->setDeviceProvider([this]() -> qsc::IDevice * {
        return aiControlDeviceSnapshot();
    });
    m_aiControlLoop->setFrameSizeProvider([this]() -> QSize {
        return aiControlContextSnapshot().controlFrameSize;
    });
    m_aiControlLoop->setShowSizeProvider([this]() -> QSize {
        return aiControlContextSnapshot().effectiveHostInputSize();
    });
    m_aiControlLoop->setTuningProvider([this]() {
        return aiControlTuningSnapshot();
    });
    m_aiControlLoop->setLogCallback([this](const AiOverlayState &state,
                                           const QString &event,
                                           const QPointF &commandNorm,
                                           bool force) {
        queueAiControlDiagnosticLog(state, event, commandNorm, force);
    });
    m_aiControlLoop->setViewDeltaCallback([this](const QPointF &deltaNorm,
                                                 const QSize &frameSize) {
        Q_UNUSED(deltaNorm);
        Q_UNUSED(frameSize);
    });
    m_aiRecognitionHub = new AiRecognitionStateHub();
    m_aiRecognitionHub->setControlStateSink([this](const AiControlSemanticPacket &packet) -> AiControlSemanticPacket {
        return m_aiControlLoop ? m_aiControlLoop->updateOverlayState(packet) : packet;
    });
    m_aiRecognitionHub->setDisplayStateSink([this](const AiControlSemanticPacket &packet) {
        queueAiDisplayState(packet.overlayState);
    });
    connect(m_aiControlThread, &QThread::finished, m_aiControlLoop, &QObject::deleteLater);
    connect(m_aiControlThread, &QThread::finished, m_aiRecognitionHub, &QObject::deleteLater);
    m_aiControlLoop->moveToThread(m_aiControlThread);
    m_aiRecognitionHub->moveToThread(m_aiControlThread);
    refreshAiControlSnapshots();
    m_aiControlThread->start(QThread::HighPriority);
    m_aiControlLogPath = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("ai_control_live.log"));
    m_aiControlLogClock.start();
    m_renderStatsClock.start();
    if (transportProbeEnabled()) {
        m_uiProbeClock.start();
        m_uiProbeStatsClock.start();
        m_uiProbeTimer = new QTimer(this);
        m_uiProbeTimer->setTimerType(Qt::PreciseTimer);
        m_uiProbeTimer->setInterval(16);
        connect(m_uiProbeTimer, &QTimer::timeout, this, [this]() {
            recordUiHeartbeatProbe();
        });
        m_uiProbeTimer->start();
    }

    m_aiControlPanel = new AiControlPanel(this,
                                           [this]() -> QWidget * { return m_videoWidget.data(); },
                                           [this]() -> QWindow * { return windowHandle(); },
                                           this);
    connect(m_aiControlPanel, &AiControlPanel::configChanged, this, &VideoForm::emitAiConfigPanelChanged);
    connect(m_aiControlPanel, &AiControlPanel::saveRequested, this, [this]() {
        emitAiConfigPanelChanged();
        persistAiConfigPanelSettings(QStringLiteral("manual-save"), false);
    });
    connect(m_aiControlPanel, &AiControlPanel::geometryChanged, this, &VideoForm::refreshGrabCursorIfCustomKeymapActive);
    connect(m_aiControlPanel, &AiControlPanel::triggerChanged, this, [this]() {
        resetAiAimTriggerLatch();
        if (m_aiControlLoop && m_aiControlLoop->aimHeld()) {
            disarmAiAimControl();
        }
    });
    connect(m_aiControlPanel, &AiControlPanel::calibrationRequested, this, [this]() {
        if (m_aiCalibrationPulse.active()) {
            stopAiCalibrationPulse(true);
        } else {
            startAiCalibrationPulse();
        }
    });
    connect(m_aiControlPanel, &AiControlPanel::logControlChanged, this, [this]() {
        setAiOverlayState(m_lastAiDisplayState);
    });
    m_aiControlProbeRunner = new AiControlProbeRunner(this, this);
    QString calibrationQuality;
    QPointF calibrationColX;
    QPointF calibrationColY;
    if (Config::getInstance().getAiCalibrationMatrix(&calibrationQuality,
                                                     &calibrationColX,
                                                     &calibrationColY)) {
        m_aiCalibrationPulse.setMatrixEstimate(calibrationQuality, calibrationColX, calibrationColY);
    }

#if defined(Q_OS_WIN)
    if (!d3d11VideoRenderer(m_videoRenderer)) {
#endif
        m_fpsLabel = new QLabel(m_videoWidget);
        QFont ft;
        ft.setPointSize(15);
        ft.setWeight(QFont::Light);
        ft.setBold(true);
        m_fpsLabel->setFont(ft);
        m_fpsLabel->move(5, 15);
        m_fpsLabel->setMinimumWidth(100);
        m_fpsLabel->setStyleSheet(R"(QLabel {color: #00FF00;})");
#if defined(Q_OS_WIN)
    }
#endif

    setMouseTracking(true);
    m_videoWidget->setMouseTracking(true);
    ui->keepRatioWidget->setMouseTracking(true);
    updateAiOverlayGeometry();
}

void VideoForm::updateAiConfigPanelGeometry()
{
    if (m_aiControlPanel) {
        m_aiControlPanel->updateGeometry();
    }
}

void VideoForm::updateAiConfigPanelEnabledState()
{
    if (m_aiControlPanel) {
        m_aiControlPanel->updateEnabledState(m_aiCalibrationPulse.active(), m_frameSize.isValid());
    }
}

void VideoForm::updateAiConfigPanelStatus(const AiOverlayState &state, bool force)
{
    if (m_aiControlPanel) {
        m_aiControlPanel->updateStatus(state,
                                       m_aiCalibrationPulse.matrixText(),
                                       m_aiCalibrationPulse.active(),
                                       force);
    }
}

void VideoForm::commitAiConfigPanelEditorValues()
{
    if (m_aiControlPanel) {
        m_aiControlPanel->commitEditorValues();
    }
}

void VideoForm::emitAiConfigPanelChanged()
{
    if (!m_aiControlPanel) {
        return;
    }
    if (!m_aiConfigPanelHydrated) {
        appendTransportProbeLog(QStringLiteral("AI_CONFIG_PERSIST skip=not-hydrated reason=panel-change serial=%1 settings=%2 stream=%3")
                                    .arg(m_serial)
                                    .arg(m_aiConfigPanelSettingsLoaded ? 1 : 0)
                                    .arg(m_aiConfigPanelStreamSettingsLoaded ? 1 : 0));
        return;
    }

    commitAiConfigPanelEditorValues();
    if (m_aiCalibrationPulse.active() && aiPanelControlDryRunEnabled()) {
        stopAiCalibrationPulse(true);
    }
    applyAiControlRuntimeSettings();
    emit aiPanelConfigChanged(m_serial,
                              aiPanelDetectionEnabled(),
                              aiPanelModelPath(),
                              aiPanelConfidenceThreshold(),
                              aiPanelControlEnabled(),
                              aiPanelControlDryRunEnabled(),
                              aiPanelAimTriggerKey(),
                              aiPanelAimCoexistWithFreeLook(),
                              aiPanelTargetPriority(),
                              aiPanelTouchGain(),
                              aiPanelTouchVerticalGain(),
                              aiPanelTouchVelocityLead(),
                              aiPanelTouchIntegralGain(),
                              aiPanelTouchDerivativeGain(),
                              aiPanelTouchMaxStepScale(),
                              aiPanelTouchDeadzonePx(),
                              aiPanelFilterResponseScale(),
                              aiPanelPredictionLeadScale(),
                              aiPanelLostPredictionFrames(),
                              aiPanelRawObservationEnabled());
}

void VideoForm::persistAiConfigPanelSettings(const QString &reason, bool requireHydrated)
{
    AiPanelConfigSnapshot snapshot;
    if (!collectAiPanelConfigSnapshot(&snapshot, requireHydrated)) {
        appendTransportProbeLog(QStringLiteral("AI_CONFIG_PERSIST skip=panel-unavailable reason=%1 serial=%2 panel=%3 hydrated=%4 settings=%5 stream=%6")
                                    .arg(reason)
                                    .arg(m_serial)
                                    .arg(m_aiControlPanel ? 1 : 0)
                                    .arg(m_aiConfigPanelHydrated ? 1 : 0)
                                    .arg(m_aiConfigPanelSettingsLoaded ? 1 : 0)
                                    .arg(m_aiConfigPanelStreamSettingsLoaded ? 1 : 0));
        return;
    }

    Config::getInstance().setAiPanelConfigSnapshot(snapshot);
    appendTransportProbeLog(QStringLiteral("AI_CONFIG_PERSIST save-local reason=%1 serial=%2 detect=%3 control=%4 dry=%5 trigger=%6 dual=%7 ai=%8/%9/%10 ui=%11/%12/%13")
                                .arg(reason)
                                .arg(m_serial)
                                .arg(snapshot.aiDetectionEnabled ? 1 : 0)
                                .arg(snapshot.aiControlEnabled ? 1 : 0)
                                .arg(snapshot.aiControlDryRun ? 1 : 0)
                                .arg(snapshot.aiAimTriggerKey)
                                .arg(snapshot.aiDualStreamEnabled ? 1 : 0)
                                .arg(snapshot.aiVisionMaxSize)
                                .arg(snapshot.aiVisionMaxFps)
                                .arg(snapshot.aiVisionBitRate)
                                .arg(kAiUiControlStreamMaxSize)
                                .arg(snapshot.aiUiMaxFps)
                                .arg(snapshot.aiUiBitRate));
}

void VideoForm::updateAiConfigPanelHydrationState(const QString &reason)
{
    if (m_aiConfigPanelHydrated
        || !m_aiConfigPanelSettingsLoaded
        || !m_aiConfigPanelStreamSettingsLoaded) {
        return;
    }

    m_aiConfigPanelHydrated = true;
    appendTransportProbeLog(QStringLiteral("AI_CONFIG_PERSIST hydrated serial=%1 reason=%2")
                                .arg(m_serial, reason));
}

void VideoForm::closeAfterDeviceDisconnected()
{
    m_closeAfterDeviceDisconnected = true;
    close();
}

AiAimTouchDriver::Tuning VideoForm::currentAiTouchTuning() const
{
    AiAimTouchDriver::Tuning tuning;
    tuning.deadzonePx = aiPanelTouchDeadzonePx();
    tuning.touchGain = aiPanelTouchGain();
    tuning.verticalGain = aiPanelTouchVerticalGain();
    tuning.integralGain = aiPanelTouchIntegralGain();
    tuning.derivativeGain = aiPanelTouchDerivativeGain();
    tuning.responseMatrixReady = m_aiCalibrationPulse.matrixReady();
    tuning.responseColX = m_aiCalibrationPulse.matrixColX();
    tuning.responseColY = m_aiCalibrationPulse.matrixColY();
    return tuning;
}

void VideoForm::refreshAiControlSnapshots()
{
    QMutexLocker locker(&m_aiControlSnapshotMutex);
    m_aiControlContextSnapshot = buildControlSemanticsContext();
    m_aiControlTuningSnapshot = currentAiTouchTuning();
}

qsc::IDevice *VideoForm::aiControlDeviceSnapshot() const
{
    QMutexLocker locker(&m_aiControlSnapshotMutex);
    return m_aiControlDevice.data();
}

qsc::ControlSemanticsContext VideoForm::aiControlContextSnapshot() const
{
    QMutexLocker locker(&m_aiControlSnapshotMutex);
    return m_aiControlContextSnapshot;
}

QSize VideoForm::aiControlFrameSizeSnapshot() const
{
    return aiControlContextSnapshot().controlFrameSize;
}

QSize VideoForm::aiControlShowSizeSnapshot() const
{
    return aiControlContextSnapshot().effectiveHostInputSize();
}

AiAimTouchDriver::Tuning VideoForm::aiControlTuningSnapshot() const
{
    QMutexLocker locker(&m_aiControlSnapshotMutex);
    return m_aiControlTuningSnapshot;
}

void VideoForm::applyAiControlRuntimeSettings()
{
    if (!m_aiControlLoop) {
        return;
    }

    commitAiConfigPanelEditorValues();
    refreshAiControlSnapshots();
    AiControlRuntime::Settings settings;
    settings.controlEnabled = aiPanelControlEnabled();
    settings.dryRun = aiPanelControlDryRunEnabled();
    settings.targetPriority = aiPanelTargetPriority();
    settings.filterResponseScale = aiPanelFilterResponseScale();
    settings.predictionLeadScale = aiPanelPredictionLeadScale();
    settings.lostPredictionFrames = aiPanelLostPredictionFrames();
    settings.rawObservation = aiPanelRawObservationEnabled();
    m_aiControlLoop->setSettings(settings);
    if (auto *device = aiControlDeviceSnapshot()) {
        device->setAiAimCoexistWithManualView(aiPanelAimCoexistWithFreeLook());
    }
    if (!settings.controlEnabled || settings.dryRun) {
        if (m_aiCalibrationPulse.active()) {
            stopAiCalibrationPulse(true);
        }
        releaseAiTouchControl();
    } else if (m_aiControlLoop->aimHeld()) {
        startAiTouchControlTimer();
    }
}

bool VideoForm::isAiAimMouseTrigger(Qt::MouseButton button) const
{
    return button != Qt::NoButton && aiAimMouseTriggerButtons().testFlag(button);
}

Qt::MouseButtons VideoForm::aiAimMouseTriggerButtons() const
{
    return AiControlSettings::aiAimTriggerMouseButtons(aiPanelAimTriggerKey());
}

bool VideoForm::isAiAimKeyboardTrigger(int key) const
{
    const int triggerKey = AiControlSettings::aiAimTriggerKeyboardKey(aiPanelAimTriggerKey());
    return triggerKey != 0 && triggerKey == key;
}

void VideoForm::armAiAimControl(qsc::IDevice *device)
{
    m_systemWindowMoveActive = false;
    m_dragPosition = QPoint();
    {
        QMutexLocker locker(&m_aiControlSnapshotMutex);
        m_aiControlDevice = device;
    }
    refreshAiControlSnapshots();
    if (device) {
        device->setAiAimCoexistWithManualView(aiPanelAimCoexistWithFreeLook());
    }
    if (m_aiControlLoop) {
        m_aiControlLoop->setAimTouchConfig(device ? device->aiAimTouchConfig() : qsc::AiAimTouchConfig());
        m_aiControlLoop->arm(device);
    }
}

bool VideoForm::disarmAiAimControl()
{
    const bool wasHeld = m_aiControlLoop ? m_aiControlLoop->disarm(m_frameSize) : false;
    resetAiAimTriggerLatch();
    QMutexLocker locker(&m_aiControlSnapshotMutex);
    m_aiControlDevice.clear();
    return wasHeld;
}

void VideoForm::resetAiAimTriggerLatch()
{
    m_aiAimMouseTriggerHeld = Qt::NoButton;
    m_aiAimMouseTriggerOwner = Qt::NoButton;
}

void VideoForm::startAiTouchControlTimer()
{
    refreshAiControlSnapshots();
    if (m_aiControlLoop) {
        m_aiControlLoop->setCalibrationActive(m_aiCalibrationPulse.active());
        m_aiControlLoop->startTimer();
    }
}

void VideoForm::stopAiTouchControlTimer()
{
    if (m_aiControlLoop) {
        m_aiControlLoop->stopTimer();
    }
}

void VideoForm::releaseAiTouchControl()
{
    resetAiAimTriggerLatch();
    refreshAiControlSnapshots();
    if (m_aiControlLoop) {
        m_aiControlLoop->disarm(m_frameSize);
    }
    QMutexLocker locker(&m_aiControlSnapshotMutex);
    m_aiControlDevice.clear();
}

void VideoForm::releaseAllTouchesForSafety(const QString &reason)
{
    appendTransportProbeLog(QStringLiteral("TOUCH_LIFECYCLE_PROBE safety-cancel reason=%1 serial=%2")
                                .arg(reason, m_serial),
                            true);
    releaseAiTouchControl();
    resetScriptInputDispatcher();
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (device) {
        device->releaseAllTouchesForReset();
    }
    flushMouseIngressProbes(true);
    grabCursor(false);
    updateRawMouseInputRegistration(false);
}

void VideoForm::startAiCalibrationPulse()
{
    if (m_aiCalibrationPulse.active()) {
        return;
    }
    if (!aiPanelControlEnabled() || aiPanelControlDryRunEnabled()) {
        QMessageBox::information(this,
                                 tr("AI 校准"),
                                 tr("发送校准脉冲前，需要开启 AI 控制并关闭只预览。"));
        return;
    }

    const QSize controlFrameSize = m_frameSize.isValid()
        ? m_frameSize
        : (m_aiControlLoop ? m_aiControlLoop->lastFrameSize() : QSize());
    if (!controlFrameSize.isValid()) {
        QMessageBox::information(this,
                                 tr("AI 校准"),
                                 tr("请先启动投屏，让校准可以使用当前画面尺寸。"));
        return;
    }

    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (!device) {
        QMessageBox::information(this,
                                 tr("AI 校准"),
                                 tr("当前没有可用于校准的已连接设备。"));
        return;
    }

    const qsc::AiAimTouchConfig aimConfig = device->aiAimTouchConfig();
    AiCalibrationPulse::BeginConfig config;
    config.anchorNorm = aimConfig.valid ? aimConfig.anchor : QPointF(0.76, 0.50);
    config.halfWidth = qBound<qreal>(0.04, (aimConfig.valid ? aimConfig.width : 0.30) * 0.48, 0.46);
    config.halfHeight = qBound<qreal>(0.04, (aimConfig.valid ? aimConfig.height : 0.40) * 0.48, 0.46);
    config.frameSize = controlFrameSize;
    m_aiCalibrationPulse.begin(config);
    m_aiCalibrationLastNorm = config.anchorNorm;
    m_aiCalibrationLastNormValid = false;
    refreshAiControlSnapshots();
    if (m_aiControlLoop) {
        m_aiControlLoop->setCalibrationActive(true);
    }

    releaseAiTouchControl();
    if (m_aiControlLoop) {
        m_aiControlLoop->resetRuntime();
    }
    updateAiConfigPanelEnabledState();
    updateAiConfigPanelStatus(m_lastAiDisplayState, true);
    updateAiConfigPanelGeometry();
    writeAiControlDiagnosticLog(m_lastAiDisplayState, QStringLiteral("calib start"), m_aiCalibrationPulse.anchorNorm(), true);
    if (m_aiCalibrationTimer) {
        m_aiCalibrationTimer->start(140);
    } else {
        advanceAiCalibrationPulse();
    }
}

void VideoForm::stopAiCalibrationPulse(bool sendUp, const QString &reason)
{
    const bool wasActive = m_aiCalibrationPulse.active() || m_aiCalibrationPulse.fingerDown();
    const QPointF anchorNorm = m_aiCalibrationPulse.anchorNorm();
    if (m_aiCalibrationTimer) {
        m_aiCalibrationTimer->stop();
    }

    if (sendUp) {
        const AiCalibrationPulse::TouchCommand abortCommand = m_aiCalibrationPulse.abortCommand();
        if (abortCommand.valid) {
            postAiCalibrationViewControl(abortCommand);
        }
    }

    m_aiCalibrationPulse.stop();
    m_aiCalibrationLastNormValid = false;
    refreshAiControlSnapshots();
    if (m_aiControlLoop) {
        m_aiControlLoop->setCalibrationActive(false);
    }
    updateAiConfigPanelEnabledState();
    updateAiConfigPanelStatus(m_lastAiDisplayState, true);
    updateAiConfigPanelGeometry();

    if (wasActive) {
        if (m_aiControlLoop) {
            m_aiControlLoop->resetRuntime();
        }
        writeAiControlDiagnosticLog(m_lastAiDisplayState,
                                    reason.isEmpty() ? QStringLiteral("calib stop") : reason,
                                    anchorNorm,
                                    true);
    }
}

void VideoForm::advanceAiCalibrationPulse()
{
    if (!m_aiCalibrationPulse.active()) {
        return;
    }

    const AiCalibrationPulse::AdvanceResult result = m_aiCalibrationPulse.advance(m_lastAiDisplayState);
    for (const AiCalibrationPulse::LogEvent &logEvent : result.logs) {
        writeAiControlDiagnosticLog(m_lastAiDisplayState, logEvent.event, logEvent.commandNorm, true);
    }
    if (result.matrixChanged) {
        if (m_aiCalibrationPulse.matrixReady()) {
            Config::getInstance().setAiCalibrationMatrix(true,
                                                         m_aiCalibrationPulse.quality(),
                                                         m_aiCalibrationPulse.matrixColX(),
                                                         m_aiCalibrationPulse.matrixColY());
            applyAiControlRuntimeSettings();
        }
        updateAiConfigPanelStatus(m_lastAiDisplayState, true);
    }
    if (result.complete) {
        if (!m_aiCalibrationPulse.matrixReady()) {
            Config::getInstance().setAiCalibrationMatrix(false, QString(), QPointF(), QPointF());
        }
        stopAiCalibrationPulse(false, QStringLiteral("calib complete"));
        return;
    }

    postAiCalibrationViewControl(result.command);
    if (m_aiCalibrationTimer && result.command.nextDelayMs > 0 && m_aiCalibrationPulse.active()) {
        m_aiCalibrationTimer->start(result.command.nextDelayMs);
    }
}

void VideoForm::postAiCalibrationViewControl(const AiCalibrationPulse::TouchCommand &command)
{
    if (!command.valid) {
        return;
    }

    const QSize controlFrameSize = command.frameSize.isValid() ? command.frameSize : m_frameSize;
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (!device || !controlFrameSize.isValid()) {
        if (m_aiCalibrationTimer) {
            m_aiCalibrationTimer->stop();
        }
        const QPointF anchorNorm = m_aiCalibrationPulse.anchorNorm();
        m_aiCalibrationPulse.stop();
        if (m_aiControlLoop) {
            m_aiControlLoop->setCalibrationActive(false);
        }
        m_aiCalibrationLastNormValid = false;
        updateAiConfigPanelEnabledState();
        updateAiConfigPanelGeometry();
        writeAiControlDiagnosticLog(m_lastAiDisplayState,
                                    QStringLiteral("calib lost-device"),
                                    anchorNorm,
                                    true);
        return;
    }

    const QPointF targetNorm(command.targetNorm.x(), command.targetNorm.y());
    const QSize showSize = m_videoWidget ? m_videoWidget->size() : size();
    const qsc::ControlSemanticsContext controlContext =
        buildControlSemanticsContext(controlFrameSize, showSize);

    if (command.action == AiCalibrationPulse::TouchAction::Down) {
        device->setAiAimCoexistWithManualView(aiPanelAimCoexistWithFreeLook());
        device->setAiAimControlActive(true, 0, controlContext);
        m_aiCalibrationLastNorm = targetNorm;
        m_aiCalibrationLastNormValid = true;
    } else {
        if (!m_aiCalibrationLastNormValid) {
            device->setAiAimCoexistWithManualView(aiPanelAimCoexistWithFreeLook());
            device->setAiAimControlActive(true, 0, controlContext);
            m_aiCalibrationLastNorm = m_aiCalibrationPulse.anchorNorm();
            m_aiCalibrationLastNormValid = true;
        }

        const QPointF deltaNorm = targetNorm - m_aiCalibrationLastNorm;
        if (qAbs(deltaNorm.x()) + qAbs(deltaNorm.y()) > 1e-9) {
            device->postAiViewControlDelta(deltaNorm, controlContext);
        }
        m_aiCalibrationLastNorm = targetNorm;

        if (command.action == AiCalibrationPulse::TouchAction::Up) {
            device->setAiAimControlActive(false, 0, controlContext);
            m_aiCalibrationLastNormValid = false;
        }
    }
    m_aiCalibrationPulse.markPosted(command.action);

    writeAiControlDiagnosticLog(m_lastAiDisplayState,
                                QStringLiteral("calib %1 %2 view")
                                    .arg(command.stepName, AiCalibrationPulse::actionText(command.action)),
                                targetNorm,
                                true);
}

void VideoForm::queueAiDisplayState(const AiOverlayState &state)
{
    bool shouldPost = false;
    {
        QMutexLocker locker(&m_aiUiQueueMutex);
        ++m_aiDisplayStateReceived;
        m_pendingAiDisplayState = state;
        if (m_aiDisplayStateDeliveryQueued) {
            ++m_aiDisplayStateCoalesced;
        } else {
            m_aiDisplayStateDeliveryQueued = true;
            shouldPost = true;
            ++m_aiDisplayStatePosted;
        }
    }

    if (!shouldPost) {
        return;
    }

    QMetaObject::invokeMethod(this, [this]() {
        drainQueuedAiDisplayState();
    }, Qt::QueuedConnection);
}

void VideoForm::drainQueuedAiDisplayState()
{
    AiOverlayState state;
    {
        QMutexLocker locker(&m_aiUiQueueMutex);
        state = m_pendingAiDisplayState;
        m_pendingAiDisplayState = AiOverlayState();
        m_aiDisplayStateDeliveryQueued = false;
        ++m_aiDisplayStateDelivered;
    }

    setAiOverlayState(state);
    recordAiUiQueueProbe();
}

void VideoForm::queueAiControlDiagnosticLog(const AiOverlayState &state,
                                            const QString &event,
                                            const QPointF &commandNorm,
                                            bool force)
{
    if (!qsc::diagnostics::systemLogEnabled()) {
        return;
    }

    bool shouldPost = false;
    {
        QMutexLocker locker(&m_aiUiQueueMutex);
        ++m_aiControlLogReceived;
        m_pendingAiControlLogState = state;
        m_pendingAiControlLogEvent = event;
        m_pendingAiControlLogCommandNorm = commandNorm;
        m_pendingAiControlLogForce = m_pendingAiControlLogForce || force;
        if (m_aiControlLogDeliveryQueued) {
            ++m_aiControlLogCoalesced;
        } else {
            m_aiControlLogDeliveryQueued = true;
            shouldPost = true;
            ++m_aiControlLogPosted;
        }
    }

    if (!shouldPost) {
        return;
    }

    QMetaObject::invokeMethod(this, [this]() {
        drainQueuedAiControlDiagnosticLog();
    }, Qt::QueuedConnection);
}

void VideoForm::drainQueuedAiControlDiagnosticLog()
{
    AiOverlayState state;
    QString event;
    QPointF commandNorm(-1.0, -1.0);
    bool force = false;
    {
        QMutexLocker locker(&m_aiUiQueueMutex);
        state = m_pendingAiControlLogState;
        event = m_pendingAiControlLogEvent;
        commandNorm = m_pendingAiControlLogCommandNorm;
        force = m_pendingAiControlLogForce;
        m_pendingAiControlLogState = AiOverlayState();
        m_pendingAiControlLogEvent.clear();
        m_pendingAiControlLogCommandNorm = QPointF(-1.0, -1.0);
        m_pendingAiControlLogForce = false;
        m_aiControlLogDeliveryQueued = false;
        ++m_aiControlLogDelivered;
    }

    writeAiControlDiagnosticLog(state, event, commandNorm, force);
    recordAiUiQueueProbe();
}

void VideoForm::recordAiUiQueueProbe(bool force)
{
    if (!m_aiUiQueueProbeClock.isValid()) {
        m_aiUiQueueProbeClock.start();
    }
    if (!force && m_aiUiQueueProbeClock.elapsed() < 1000) {
        return;
    }

    qint64 displayReceived = 0;
    qint64 displayPosted = 0;
    qint64 displayCoalesced = 0;
    qint64 displayDelivered = 0;
    qint64 logReceived = 0;
    qint64 logPosted = 0;
    qint64 logCoalesced = 0;
    qint64 logDelivered = 0;
    bool displayPending = false;
    bool logPending = false;
    {
        QMutexLocker locker(&m_aiUiQueueMutex);
        displayReceived = m_aiDisplayStateReceived;
        displayPosted = m_aiDisplayStatePosted;
        displayCoalesced = m_aiDisplayStateCoalesced;
        displayDelivered = m_aiDisplayStateDelivered;
        logReceived = m_aiControlLogReceived;
        logPosted = m_aiControlLogPosted;
        logCoalesced = m_aiControlLogCoalesced;
        logDelivered = m_aiControlLogDelivered;
        displayPending = m_aiDisplayStateDeliveryQueued;
        logPending = m_aiControlLogDeliveryQueued;
        m_aiDisplayStateReceived = 0;
        m_aiDisplayStatePosted = 0;
        m_aiDisplayStateCoalesced = 0;
        m_aiDisplayStateDelivered = 0;
        m_aiControlLogReceived = 0;
        m_aiControlLogPosted = 0;
        m_aiControlLogCoalesced = 0;
        m_aiControlLogDelivered = 0;
    }

    appendTransportProbeLog(QStringLiteral("AI_UI_QUEUE_PROBE displayIn=%1 displayPosted=%2 displayCoalesced=%3 displayDelivered=%4 displayPending=%5 logIn=%6 logPosted=%7 logCoalesced=%8 logDelivered=%9 logPending=%10")
                                .arg(displayReceived)
                                .arg(displayPosted)
                                .arg(displayCoalesced)
                                .arg(displayDelivered)
                                .arg(displayPending ? 1 : 0)
                                .arg(logReceived)
                                .arg(logPosted)
                                .arg(logCoalesced)
                                .arg(logDelivered)
                                .arg(logPending ? 1 : 0));
    m_aiUiQueueProbeClock.restart();
}

void VideoForm::writeAiControlDiagnosticLog(const AiOverlayState &state,
                                            const QString &event,
                                            const QPointF &commandNorm,
                                            bool force)
{
    if (!qsc::diagnostics::systemLogEnabled() || m_aiControlLogPath.isEmpty()) {
        return;
    }

    const bool hasControlState = state.control.visible || state.control.controlEnabled || state.control.hasTarget;
    const bool hasEvent = !event.isEmpty();
    const bool calibrationActive = m_aiCalibrationPulse.active();
    if (!hasControlState && !calibrationActive && !hasEvent) {
        return;
    }

    if (!m_aiControlLogClock.isValid()) {
        m_aiControlLogClock.start();
    }
    const qint64 nowMs = m_aiControlLogClock.elapsed();
    const qint64 intervalMs = (state.control.hasTarget || calibrationActive) ? 50 : 250;
    if (!force && nowMs - m_aiControlLastLogMs < intervalMs) {
        return;
    }
    m_aiControlLastLogMs = nowMs;

    const AiAimTouchDriver::Snapshot touchSnapshot =
        m_aiControlLoop ? m_aiControlLoop->touchSnapshot() : AiAimTouchDriver::Snapshot();

    const auto pointText = [](const QPointF &point, int precision) {
        return QStringLiteral("%1,%2")
            .arg(point.x(), 0, 'f', precision)
            .arg(point.y(), 0, 'f', precision);
    };
    const QSize logFrameSize = state.frameSize.isValid() ? state.frameSize : m_frameSize;

    QString line;
    QTextStream stream(&line);
    stream << QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
    stream << " | serial " << (m_serial.isEmpty() ? QStringLiteral("-") : m_serial);
    if (hasEvent) {
        stream << " | event " << event;
    }
    if (state.frameSize.isValid()) {
        stream << " | frame " << state.frameSize.width() << 'x' << state.frameSize.height();
    } else if (m_frameSize.isValid()) {
        stream << " | frame " << m_frameSize.width() << 'x' << m_frameSize.height();
    }
    if (state.frameSequence > 0) {
        stream << " | seq " << state.frameSequence;
    }
    if (state.frameAcceptedNs > 0) {
        stream << " | tImgNs " << state.frameAcceptedNs;
    }
    if (state.framePtsUs > 0) {
        stream << " | ptsUs " << state.framePtsUs;
    }
    if (state.frameObservedNs > 0 && state.frameAcceptedNs > 0) {
        const qreal sourceAgeMs =
            static_cast<qreal>(state.frameObservedNs - state.frameAcceptedNs) / 1000000.0;
        stream << " | srcAge " << QString::number(qMax<qreal>(0.0, sourceAgeMs), 'f', 2) << "ms";
    }
    if (state.inferenceDoneNs > 0) {
        stream << " | tOutNs " << state.inferenceDoneNs;
    }
    stream << " | det " << state.detections.size();
    if (commandNorm.x() >= 0.0 && commandNorm.y() >= 0.0) {
        stream << " | cmdNorm " << pointText(commandNorm, 5);
    }
    if (touchSnapshot.active) {
        stream << " | touchNorm " << pointText(touchSnapshot.normPos, 5);
        stream << " | stepNorm " << pointText(touchSnapshot.lastStepNorm, 5);
        stream << " | cmdPx " << pointText(touchSnapshot.lastAppliedScreenStepPx, 2);
    }
    if (touchSnapshot.lastRequestedIntervalMs > 0 || touchSnapshot.lastDtMs > 0.0) {
        stream << " | tickReqMs " << touchSnapshot.lastRequestedIntervalMs;
        stream << " | tickDtMs " << QString::number(touchSnapshot.lastDtMs, 'f', 2);
    }
    if (touchSnapshot.active) {
        stream << " | estMismatch " << (touchSnapshot.lastEstimateMismatch ? 1 : 0);
        stream << " | applyScale " << QString::number(touchSnapshot.lastAppliedStepScale, 'f', 2);
        stream << " | bound " << (touchSnapshot.lastBoundaryClamped ? 1 : 0);
        stream << " | suppress " << (touchSnapshot.lastOutputSuppressed ? 1 : 0);
        stream << " | bMap " << (touchSnapshot.responseMatrixApplied ? 1 : 0);
        if (touchSnapshot.responseMatrixDet != 0.0) {
            stream << " | bDet " << QString::number(touchSnapshot.responseMatrixDet, 'f', 0);
        }
    }
    const bool rawObservationMode = aiPanelRawObservationEnabled();
    stream << " | tune Kp " << QString::number(aiPanelTouchGain(), 'f', 2);
    if (!rawObservationMode) {
        stream << " | fObs " << QString::number(aiPanelFilterResponseScale(), 'f', 2);
        stream << " | fLead " << QString::number(aiPanelPredictionLeadScale(), 'f', 2);
    }
    stream << " | fLost " << aiPanelLostPredictionFrames();
    stream << " | fRaw " << (rawObservationMode ? 1 : 0);
    stream << " | trigger " << aiPanelAimTriggerKey();
    if (!m_aiCalibrationPulse.matrixText().isEmpty()) {
        stream << " | " << m_aiCalibrationPulse.matrixText();
    }
    stream << " | Y " << QString::number(aiPanelTouchVerticalGain(), 'f', 2);
    stream << " | Ki " << QString::number(aiPanelTouchIntegralGain(), 'f', 2);
    stream << " | Kd " << QString::number(aiPanelTouchDerivativeGain(), 'f', 2);
    stream << " | deadPx " << QString::number(aiPanelTouchDeadzonePx(), 'f', 1);
    if (touchSnapshot.active || qAbs(touchSnapshot.integralErrorPxS.x()) + qAbs(touchSnapshot.integralErrorPxS.y()) > 0.5) {
        stream << " | pidI " << pointText(touchSnapshot.integralErrorPxS, 1);
        stream << " | pidD " << pointText(touchSnapshot.derivativeErrorPxS, 0);
    }
    if (touchSnapshot.sidecar.valid) {
        const qsc::AiAimTouchSidecarState &sidecar = touchSnapshot.sidecar;
        stream << " | flAct " << (sidecar.active ? 1 : 0);
        stream << " | flHo " << (sidecar.handoffPending ? 1 : 0);
        stream << " | flLf " << QString::number(sidecar.Lf, 'f', 3);
        stream << " | flLs " << QString::number(sidecar.Ls, 'f', 3);
        stream << " | flN " << QString::number(sidecar.n, 'f', 3);
        stream << " | flA " << QString::number(sidecar.area, 'f', 4);
        stream << " | flRho " << QString::number(sidecar.rho, 'f', 3);
        stream << " | flChi " << QString::number(sidecar.chi, 'f', 3);
        stream << " | flPsi " << QString::number(sidecar.psi, 'f', 3);
        stream << " | flXi " << pointText(sidecar.xi, 4);
    }
    if (hasControlState) {
        const AiControlDryRunState &control = state.control;
        const bool rawControl = control.rawObservation;
        stream << " | ctrl " << (control.controlEnabled ? 1 : 0);
        stream << " | dry " << (control.dryRun ? 1 : 0);
        stream << " | aimHeld " << (m_aiControlLoop && m_aiControlLoop->aimHeld() ? 1 : 0);
        stream << " | target " << (control.hasTarget ? 1 : 0);
        if (control.hasTarget) {
            stream << " | label " << (control.targetLabel.isEmpty() ? QStringLiteral("-") : control.targetLabel);
            stream << " | cls " << control.targetClassId;
            if (control.targetTrackId >= 0) {
                stream << " | trk " << control.targetTrackId;
            }
            if (control.targetEpoch > 0) {
                stream << " | tgtEp " << control.targetEpoch;
            }
            if (control.targetChanged || control.targetReacquired) {
                stream << " | tgtChg " << (control.targetChanged ? 1 : 0);
                stream << " | tgtRe " << (control.targetReacquired ? 1 : 0);
            }
            stream << " | conf " << QString::number(control.targetConfidence, 'f', 3);
            stream << " | lock " << control.lockedAge;
            if (control.predictedTarget) {
                stream << " | pred " << control.lostFrames;
            }
            if (control.targetRect.isValid() && !control.targetRect.isEmpty() && logFrameSize.isValid()) {
                stream << " | boxT " << normalizedRectCwhText(control.targetRect, logFrameSize, 1);
                const AiDetectionOverlayItem *trackItem = findTargetDetectionItem(state, control, logFrameSize);
                QRectF drawRect;
                if (trackItem) {
                    stream << " | boxTrk " << normalizedRectCwhText(trackItem->normalizedRect, logFrameSize, 1);
                    stream << " | boxTrkV " << pointText(trackItem->trackVelocityPxS, 1);
                    stream << " | boxTrkMiss " << trackItem->trackMissCount;
                    stream << " | boxTrkPred " << (trackItem->predictedTrack ? 1 : 0);
                    const qint64 drawNowNs = steadyNowNs();
                    drawRect = AiOverlayWidget::predictedTrackRect(*trackItem, state, drawNowNs);
                    stream << " | boxDraw " << normalizedRectCwhText(drawRect, logFrameSize, 1);
                    stream << " | boxDrawDt "
                           << QString::number(AiOverlayWidget::trackPredictionDtS(*trackItem, drawNowNs) * 1000.0,
                                              'f',
                                              1);
                }
                qreal rawDistancePx = 0.0;
                qreal rawIou = 0.0;
                const AiDetectionOverlayItem *rawItem =
                    findNearestRawDetectionItem(state, control.targetRect, logFrameSize, &rawDistancePx, &rawIou);
                if (rawItem) {
                    stream << " | boxRaw " << normalizedRectCwhText(rawItem->normalizedRect, logFrameSize, 1);
                    stream << " | boxRawLabel " << (rawItem->label.isEmpty() ? QStringLiteral("-") : rawItem->label);
                    stream << " | boxRawCls " << rawItem->classId;
                    stream << " | boxRawConf " << QString::number(rawItem->confidence, 'f', 3);
                    if (rawItem->frameHeld) {
                        stream << " | boxRawHold " << rawItem->frameHoldFrames;
                    }
                    stream << " | boxRawDist " << QString::number(rawDistancePx, 'f', 1);
                    stream << " | boxRawIou " << QString::number(rawIou, 'f', 3);
                    if (trackItem && drawRect.isValid() && !drawRect.isEmpty()) {
                        stream << " | boxRawDrawDist "
                               << QString::number(normalizedRectDistancePx(drawRect,
                                                                           rawItem->normalizedRect,
                                                                           logFrameSize),
                                                  'f',
                                                  1);
                        stream << " | boxRawDrawIou "
                               << QString::number(normalizedRectIou(drawRect, rawItem->normalizedRect), 'f', 3);
                    }
                }
            }
            stream << " | err " << pointText(control.errorPx, 2);
            if (!control.observedErrorPx.isNull()
                || control.observationJitterPx > 0.0
                || control.observationBlend < 0.999) {
                stream << " | obs " << pointText(control.observedErrorPx, 2);
                if (!rawControl) {
                    stream << " | obsJ " << QString::number(control.observationJitterPx, 'f', 1);
                    stream << " | obsA " << QString::number(control.observationBlend, 'f', 2);
                    stream << " | obsD " << (control.observationDamped ? 1 : 0);
                }
            }
            stream << " | est " << pointText(control.filteredErrorPx, 2);
            stream << " | vo " << pointText(control.estimatedErrorVelocityPxS, 1);
            stream << " | ao " << pointText(control.estimatedErrorAccelPxS2, 0);
            if (!rawControl
                && (control.filterResidualPx > 0.0 || control.filterAlpha > 0.0 || control.filterBeta > 0.0)) {
                stream << " | abRes " << QString::number(control.filterResidualPx, 'f', 1);
                stream << " | abA " << QString::number(control.filterAlpha, 'f', 2);
                stream << " | abB " << QString::number(control.filterBeta, 'f', 2);
            }
            stream << " | tau " << QString::number(control.aiLatencyMs, 'f', 1);
            stream << " | imgAge " << QString::number(control.imageAgeMs, 'f', 1);
            stream << " | measDt " << QString::number(control.measurementDtMs, 'f', 1);
        } else {
            stream << " | lost " << control.lostFrames;
        }
        if (!control.statusText.isEmpty()) {
            stream << " | status " << control.statusText;
        }
        if (!control.pidPreviewText.isEmpty()) {
            stream << " | preview " << control.pidPreviewText;
        }
    } else if (!state.statusText.isEmpty()) {
        stream << " | status " << state.statusText;
    }
    stream.flush();
    qsc::diagnostics::enqueueLine(m_aiControlLogPath, line, force);
}

QRect VideoForm::getGrabCursorRect()
{
    QRect rc;
#if defined(Q_OS_WIN32)
    if (!m_videoWidget) {
        return rc;
    }
    HWND hwnd = reinterpret_cast<HWND>(m_videoWidget->winId());
    RECT nativeRect;
    if (hwnd && GetWindowRect(hwnd, &nativeRect)) {
        rc = QRect(QPoint(static_cast<int>(nativeRect.left),
                          static_cast<int>(nativeRect.top)),
                   QSize(static_cast<int>(nativeRect.right - nativeRect.left),
                         static_cast<int>(nativeRect.bottom - nativeRect.top)));
    } else {
        rc = QRect(m_videoWidget->mapToGlobal(QPoint(0, 0)), m_videoWidget->size());
    }
    if (rc.width() > kGrabCursorInsetPx * 2 && rc.height() > kGrabCursorInsetPx * 2) {
        rc.adjust(kGrabCursorInsetPx, kGrabCursorInsetPx, -kGrabCursorInsetPx, -kGrabCursorInsetPx);
    }
    const QRect desktopRect = virtualDesktopGeometry();
    if (!desktopRect.isEmpty()) {
        rc = rc.intersected(desktopRect);
    }
#elif defined(Q_OS_OSX)
    rc = m_videoWidget->geometry();
    rc.setTopLeft(ui->keepRatioWidget->mapToGlobal(rc.topLeft()));
    rc.setBottomRight(ui->keepRatioWidget->mapToGlobal(rc.bottomRight()));

    rc.setX(rc.x() + 10);
    rc.setY(rc.y() + 10);
    rc.setWidth(rc.width() - 20);
    rc.setHeight(rc.height() - 20);
#elif defined(Q_OS_LINUX)
    rc = QRect(ui->keepRatioWidget->mapToGlobal(m_videoWidget->pos()), m_videoWidget->size());
    // high dpi support -- taken from the WIN32 section and untested
    rc.setTopLeft(rc.topLeft() * m_videoWidget->devicePixelRatioF());
    rc.setBottomRight(rc.bottomRight() * m_videoWidget->devicePixelRatioF());

    rc.setX(rc.x() + 10);
    rc.setY(rc.y() + 10);
    rc.setWidth(rc.width() - 20);
    rc.setHeight(rc.height() - 20);
#endif
    return rc;
}

QPointF VideoForm::mapNormalizedVideoPoint(qreal normX, qreal normY) const
{
    QRect targetRect = rect();
    if (m_videoWidget) {
        const QRect widgetRect = m_videoWidget->geometry();
        if (!widgetRect.isEmpty()) {
            targetRect = widgetRect;
        }
    }

    const qreal clampedX = qBound<qreal>(0.0, normX, 1.0);
    const qreal clampedY = qBound<qreal>(0.0, normY, 1.0);
    return QPointF(targetRect.left() + targetRect.width() * clampedX,
                   targetRect.top() + targetRect.height() * clampedY);
}

QString VideoForm::serial() const
{
    return m_serial;
}

const QSize &VideoForm::frameSize() const
{
    return m_frameSize;
}

qsc::ControlSemanticsContext VideoForm::currentControlSemanticsContext() const
{
    return aiControlContextSnapshot();
}

void VideoForm::resizeSquare()
{
    QRect screenRect = getScreenRect();
    if (screenRect.isEmpty()) {
        qWarning() << "getScreenRect is empty";
        return;
    }
    resize(screenRect.height(), screenRect.height());
}

void VideoForm::removeBlackRect()
{
    resize(ui->keepRatioWidget->goodSize());
}

void VideoForm::showFPS(bool show)
{
    if (!m_fpsLabel) {
        return;
    }
    m_fpsLabel->setVisible(show);
}

void VideoForm::setAiOverlayState(const AiOverlayState &state)
{
    updateAiOverlayGeometry();
    const AiOverlayState displayState = state;
    m_lastAiDisplayState = displayState;
    updateAiConfigPanelStatus(displayState);

#if defined(Q_OS_WIN)
    if (auto *d3dRenderer = d3d11VideoRenderer(m_videoRenderer)) {
        d3dRenderer->setAiOverlayState(displayState);
        return;
    }
#endif
    if (!m_aiOverlayWidget) {
        return;
    }
    if (!qsc::diagnostics::aiBoxLogEnabled()) {
        if (m_aiOverlayWidget->isVisible()) {
            m_aiOverlayWidget->clearOverlay();
            m_aiOverlayWidget->hide();
        }
        return;
    }
    if (!hasAiProjectionOverlayContent(displayState)) {
        m_aiOverlayWidget->clearOverlay();
        m_aiOverlayWidget->hide();
        return;
    }
    m_aiOverlayWidget->setOverlayState(displayState);
    m_aiOverlayWidget->setVisible(true);
    m_aiOverlayWidget->raise();
}

AiRecognitionStateHub *VideoForm::aiRecognitionStateHub() const
{
    return m_aiRecognitionHub.data();
}

void VideoForm::setAiVisionObserver(AiVisionObserver *observer)
{
    m_aiVisionObserver = observer;
}

AiVisionObserver *VideoForm::aiVisionObserver() const
{
    return m_aiVisionObserver.data();
}

void VideoForm::setAiVisionDevice(qsc::IDevice *device)
{
    if (m_aiVisionDevice == device) {
        return;
    }
    disconnectAiVisionDevice();
    m_aiVisionDevice = device;
}

qsc::IDevice *VideoForm::aiVisionDevice() const
{
    return m_aiVisionDevice.data();
}

void VideoForm::disconnectAiVisionDevice()
{
    QPointer<qsc::IDevice> device = m_aiVisionDevice;
    m_aiVisionDevice = nullptr;
    if (!device) {
        return;
    }
    device->disconnectDevice();
    device->deleteLater();
}

void VideoForm::viewControlTouchDelta(const QPointF &touchDeltaNorm, quint64 elapsedUs)
{
    if (!qIsFinite(touchDeltaNorm.x()) || !qIsFinite(touchDeltaNorm.y())) {
        return;
    }

    QPointF displacementPx;
    if (m_aiCalibrationPulse.matrixReady()) {
        const QPointF colX = m_aiCalibrationPulse.matrixColX();
        const QPointF colY = m_aiCalibrationPulse.matrixColY();
        if (!qIsFinite(colX.x()) || !qIsFinite(colX.y())
            || !qIsFinite(colY.x()) || !qIsFinite(colY.y())) {
            return;
        }
        displacementPx = QPointF(colX.x() * touchDeltaNorm.x() + colY.x() * touchDeltaNorm.y(),
                                 colX.y() * touchDeltaNorm.x() + colY.y() * touchDeltaNorm.y());
    } else {
        const qreal scale = AiControlSettings::kAiTouchBaseNormPerPx
            * AiControlSettings::kAiTouchScreenToTouchSign;
        if (qAbs(scale) < 1e-9) {
            return;
        }
        displacementPx = touchDeltaNorm / scale;
    }
    if (qAbs(displacementPx.x()) + qAbs(displacementPx.y()) < 0.01) {
        return;
    }

    const qint64 elapsedNs = qBound<qint64>(100000LL,
                                           static_cast<qint64>(elapsedUs) * 1000LL,
                                           50000000LL);
    const qint64 startNs = steadyNowNs() + visualEffectDelayNs();
    const qint64 endNs = startNs + elapsedNs;
    if (m_aiControlProbeRunner) {
        m_aiControlProbeRunner->recordViewControlDelta(touchDeltaNorm,
                                                       displacementPx,
                                                       m_aiCalibrationPulse.matrixReady(),
                                                       elapsedUs,
                                                       startNs,
                                                       endNs);
    }
}

void VideoForm::clearAiOverlay()
{
    stopAiCalibrationPulse(true);
    if (m_aiRecognitionHub) {
        m_aiRecognitionHub->clear();
    }
    if (m_aiControlLoop) {
        m_aiControlLoop->clear(m_frameSize);
    } else {
        releaseAiTouchControl();
    }
    m_lastAiDisplayState = AiOverlayState();
    updateAiConfigPanelStatus(m_lastAiDisplayState, true);

#if defined(Q_OS_WIN)
    if (auto *d3dRenderer = d3d11VideoRenderer(m_videoRenderer)) {
        d3dRenderer->clearAiOverlay();
    }
#endif
    if (m_aiOverlayWidget) {
        m_aiOverlayWidget->clearOverlay();
        m_aiOverlayWidget->hide();
    }
    if (m_aiControlLoop) {
        m_aiControlLoop->resetRuntime();
    }
}

void VideoForm::startAiControlProbeFromEnv(qsc::IDevice *device)
{
    if (m_aiControlProbeRunner) {
        m_aiControlProbeRunner->startFromEnv(device);
    }
}

void VideoForm::runAiControlProbeScript(const QString &scriptPathOrJson, qsc::IDevice *device)
{
    if (m_aiControlProbeRunner) {
        m_aiControlProbeRunner->runScript(scriptPathOrJson, device);
    }
}

void VideoForm::setAiConfigPanelModelDir(const QString &modelDir)
{
    m_aiModelDir = modelDir.trimmed();
    if (m_aiControlPanel) {
        m_aiControlPanel->setModelDir(modelDir);
    }
}

void VideoForm::setAiConfigPanelSettings(bool detectionEnabled,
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
                                         bool rawObservation)
{
    if (m_aiControlPanel) {
        m_aiControlPanel->setSettings(detectionEnabled,
                                      modelPath,
                                      confidenceThreshold,
                                      controlEnabled,
                                      controlDryRun,
                                      aimTriggerKey,
                                      aimCoexistWithFreeLook,
                                      targetPriority,
                                      touchGain,
                                      touchVerticalGain,
                                      touchVelocityLead,
                                      touchIntegralGain,
                                      touchDerivativeGain,
                                      touchMaxStepScale,
                                      touchDeadzonePx,
                                      filterResponseScale,
                                      predictionLeadScale,
                                      lostPredictionFrames,
                                      rawObservation);
    }
    m_aiConfigPanelSettingsLoaded = true;
    updateAiConfigPanelHydrationState(QStringLiteral("settings"));
    updateAiConfigPanelEnabledState();
    applyAiControlRuntimeSettings();
    updateAiConfigPanelGeometry();
}

void VideoForm::setAiConfigPanelStreamSettings(bool dualStreamEnabled,
                                               int aiVisionMaxSize,
                                               int aiVisionMaxFps,
                                               quint32 aiVisionBitRate,
                                               int uiMaxSize,
                                               int uiMaxFps,
                                               quint32 uiBitRate)
{
    if (m_aiControlPanel) {
        m_aiControlPanel->setStreamSettings(dualStreamEnabled,
                                            aiVisionMaxSize,
                                            aiVisionMaxFps,
                                            aiVisionBitRate,
                                            uiMaxSize,
                                            uiMaxFps,
                                            uiBitRate);
    }
    m_aiConfigPanelStreamSettingsLoaded = true;
    updateAiConfigPanelHydrationState(QStringLiteral("stream"));
    updateAiConfigPanelGeometry();
}

bool VideoForm::aiPanelDetectionEnabled() const
{
    return m_aiControlPanel && m_aiControlPanel->detectionEnabled();
}

QString VideoForm::aiPanelModelPath() const
{
    return m_aiControlPanel ? m_aiControlPanel->modelPath() : QString();
}

double VideoForm::aiPanelConfidenceThreshold() const
{
    return m_aiControlPanel ? m_aiControlPanel->confidenceThreshold() : 0.30;
}

bool VideoForm::aiPanelControlEnabled() const
{
    return m_aiControlPanel && m_aiControlPanel->controlEnabled();
}

bool VideoForm::aiPanelControlDryRunEnabled() const
{
    return m_aiControlPanel ? m_aiControlPanel->controlDryRunEnabled() : true;
}

QString VideoForm::aiPanelAimTriggerKey() const
{
    return m_aiControlPanel ? m_aiControlPanel->aimTriggerKey() : AiControlSettings::normalizeAiAimTriggerKey(QString());
}

bool VideoForm::aiPanelAimCoexistWithFreeLook() const
{
    return m_aiControlPanel ? m_aiControlPanel->aimCoexistWithFreeLook() : true;
}

QString VideoForm::aiPanelTargetPriority() const
{
    return m_aiControlPanel ? m_aiControlPanel->targetPriority() : AiControlSettings::defaultAiTargetPriority();
}

double VideoForm::aiPanelTouchGain() const
{
    return m_aiControlPanel ? m_aiControlPanel->touchGain() : AiControlSettings::kAiTouchDefaultGain;
}

double VideoForm::aiPanelTouchVerticalGain() const
{
    return m_aiControlPanel ? m_aiControlPanel->touchVerticalGain() : AiControlSettings::kAiTouchDefaultVerticalGain;
}

double VideoForm::aiPanelTouchVelocityLead() const
{
    return m_aiControlPanel ? m_aiControlPanel->touchVelocityLead() : AiControlSettings::kAiTouchDefaultVelocityLead;
}

double VideoForm::aiPanelTouchIntegralGain() const
{
    return m_aiControlPanel ? m_aiControlPanel->touchIntegralGain() : AiControlSettings::kAiTouchDefaultIntegralGain;
}

double VideoForm::aiPanelTouchDerivativeGain() const
{
    return m_aiControlPanel ? m_aiControlPanel->touchDerivativeGain() : AiControlSettings::kAiTouchDefaultDerivativeGain;
}

double VideoForm::aiPanelTouchMaxStepScale() const
{
    return m_aiControlPanel ? m_aiControlPanel->touchMaxStepScale() : AiControlSettings::kAiTouchDefaultMaxStepScale;
}

double VideoForm::aiPanelTouchDeadzonePx() const
{
    return m_aiControlPanel ? m_aiControlPanel->touchDeadzonePx() : AiControlSettings::kAiTouchDefaultDeadzonePx;
}

double VideoForm::aiPanelFilterResponseScale() const
{
    return m_aiControlPanel ? m_aiControlPanel->filterResponseScale() : AiControlSettings::kAiFilterDefaultResponseScale;
}

double VideoForm::aiPanelPredictionLeadScale() const
{
    return m_aiControlPanel ? m_aiControlPanel->predictionLeadScale() : AiControlSettings::kAiPredictionDefaultLeadScale;
}

int VideoForm::aiPanelLostPredictionFrames() const
{
    return m_aiControlPanel ? m_aiControlPanel->lostPredictionFrames() : AiControlSettings::kAiPredictionMaxLostFrames;
}

bool VideoForm::aiPanelRawObservationEnabled() const
{
    return m_aiControlPanel ? m_aiControlPanel->rawObservationEnabled() : AiControlSettings::kAiFilterDefaultRawObservation;
}

bool VideoForm::aiPanelDualStreamEnabled() const
{
    return m_aiControlPanel ? m_aiControlPanel->dualStreamEnabled() : true;
}

int VideoForm::aiPanelVisionMaxSize() const
{
    return m_aiControlPanel ? m_aiControlPanel->aiVisionMaxSize() : 1920;
}

int VideoForm::aiPanelVisionMaxFps() const
{
    return m_aiControlPanel ? m_aiControlPanel->aiVisionMaxFps() : 120;
}

quint32 VideoForm::aiPanelVisionBitRate() const
{
    return m_aiControlPanel ? m_aiControlPanel->aiVisionBitRate() : 45000000;
}

int VideoForm::aiPanelUiStreamMaxSize() const
{
    return m_aiControlPanel ? m_aiControlPanel->uiStreamMaxSize() : 1280;
}

int VideoForm::aiPanelUiStreamMaxFps() const
{
    return m_aiControlPanel ? m_aiControlPanel->uiStreamMaxFps() : 120;
}

quint32 VideoForm::aiPanelUiStreamBitRate() const
{
    return m_aiControlPanel ? m_aiControlPanel->uiStreamBitRate() : 20000000;
}

bool VideoForm::aiConfigPanelHydrated() const
{
    return m_aiConfigPanelHydrated;
}

bool VideoForm::collectAiPanelConfigSnapshot(AiPanelConfigSnapshot *out, bool requireHydrated)
{
    if (!out || !m_aiControlPanel || (requireHydrated && !m_aiConfigPanelHydrated)) {
        return false;
    }

    m_aiControlPanel->commitEditorValues();

    AiPanelConfigSnapshot snapshot = Config::getInstance().getAiPanelConfigSnapshot();
    const QString modelPath = m_aiControlPanel->modelPath().trimmed();
    if (!modelPath.isEmpty()) {
        snapshot.aiModelPath = modelPath;
    }
    snapshot.aiDetectionEnabled = m_aiControlPanel->detectionEnabled();
    snapshot.aiConfidenceThreshold = m_aiControlPanel->confidenceThreshold();
    snapshot.aiControlEnabled = m_aiControlPanel->controlEnabled();
    snapshot.aiControlDryRun = m_aiControlPanel->controlDryRunEnabled();
    snapshot.aiAimTriggerKey = m_aiControlPanel->aimTriggerKey();
    snapshot.aiAimCoexistWithFreeLook = m_aiControlPanel->aimCoexistWithFreeLook();
    snapshot.aiTargetPriority = AiControlSettings::normalizeAiTargetPriority(m_aiControlPanel->targetPriority());
    snapshot.aiTouchGain = m_aiControlPanel->touchGain();
    snapshot.aiTouchVerticalGain = m_aiControlPanel->touchVerticalGain();
    snapshot.aiTouchVelocityLead = m_aiControlPanel->touchVelocityLead();
    snapshot.aiTouchIntegralGain = m_aiControlPanel->touchIntegralGain();
    snapshot.aiTouchDerivativeGain = m_aiControlPanel->touchDerivativeGain();
    snapshot.aiTouchMaxStepScale = m_aiControlPanel->touchMaxStepScale();
    snapshot.aiTouchDeadzonePx = m_aiControlPanel->touchDeadzonePx();
    snapshot.aiFilterResponseScale = m_aiControlPanel->filterResponseScale();
    snapshot.aiPredictionLeadScale = m_aiControlPanel->predictionLeadScale();
    snapshot.aiLostPredictionFrames = m_aiControlPanel->lostPredictionFrames();
    snapshot.aiRawObservation = m_aiControlPanel->rawObservationEnabled();
    snapshot.aiDualStreamEnabled = m_aiControlPanel->dualStreamEnabled();
    snapshot.aiVisionMaxSize = m_aiControlPanel->aiVisionMaxSize();
    snapshot.aiVisionMaxFps = m_aiControlPanel->aiVisionMaxFps();
    snapshot.aiVisionBitRate = m_aiControlPanel->aiVisionBitRate();
    snapshot.aiUiMaxFps = m_aiControlPanel->uiStreamMaxFps();
    snapshot.aiUiBitRate = m_aiControlPanel->uiStreamBitRate();

    *out = snapshot;
    return true;
}

void VideoForm::updateAiOverlayGeometry()
{
    if (!m_aiOverlayWidget || !m_videoWidget) {
        return;
    }

    const QRect targetRect = m_videoWidget->rect();
    if (m_aiOverlayWidget->geometry() != targetRect) {
        m_aiOverlayWidget->setGeometry(targetRect);
    }
    m_aiOverlayWidget->raise();
}

void VideoForm::updateRender(int width, int height, uint8_t* dataY, uint8_t* dataU, uint8_t* dataV, int linesizeY, int linesizeU, int linesizeV)
{
    QElapsedTimer renderTimer;
    renderTimer.start();

    if (m_videoWidget->isHidden()) {
        if (m_loadingWidget) {
            m_loadingWidget->close();
        }
        m_videoWidget->show();
    }

    QElapsedTimer stepTimer;
    stepTimer.start();
    updateShowSize(QSize(width, height));
    const double updateShowSizeMs = stepTimer.nsecsElapsed() / 1000000.0;
    stepTimer.restart();
    if (m_videoRenderer) {
        m_videoRenderer->setFrameSize(QSize(width, height));
        const double setFrameSizeMs = stepTimer.nsecsElapsed() / 1000000.0;
        stepTimer.restart();
        m_videoRenderer->updateTextures(dataY, dataU, dataV, linesizeY, linesizeU, linesizeV);
        const double updateTexturesMs = stepTimer.nsecsElapsed() / 1000000.0;
        stepTimer.restart();
        updateAiOverlayGeometry();
        const double overlayGeometryMs = stepTimer.nsecsElapsed() / 1000000.0;
        recordRenderStats(renderTimer.nsecsElapsed() / 1000000.0,
                          updateShowSizeMs,
                          setFrameSizeMs,
                          updateTexturesMs,
                          overlayGeometryMs);
        return;
    }
    updateAiOverlayGeometry();
    recordRenderStats(renderTimer.nsecsElapsed() / 1000000.0, updateShowSizeMs);
}

void VideoForm::recordRenderStats(double elapsedMs,
                                  double updateShowSizeMs,
                                  double setFrameSizeMs,
                                  double updateTexturesMs,
                                  double overlayGeometryMs)
{
    if (!m_renderStatsClock.isValid()) {
        m_renderStatsClock.start();
    }

    ++m_renderStatsFrames;
    m_renderStatsTotalMs += elapsedMs;
    m_renderStatsMaxMs = qMax(m_renderStatsMaxMs, elapsedMs);
    m_renderStatsShowSizeMs += updateShowSizeMs;
    m_renderStatsSetFrameMs += setFrameSizeMs;
    m_renderStatsUpdateTexturesMs += updateTexturesMs;
    m_renderStatsOverlayGeometryMs += overlayGeometryMs;

    if (m_renderStatsClock.elapsed() < 1000) {
        return;
    }

    const double avgMs = m_renderStatsFrames > 0 ? m_renderStatsTotalMs / m_renderStatsFrames : 0.0;
    const QString line = QStringLiteral("client render frames=%1 avg_ms=%2 max_ms=%3")
                             .arg(m_renderStatsFrames)
                             .arg(avgMs, 0, 'f', 2)
                             .arg(m_renderStatsMaxMs, 0, 'f', 2);
    qInfo().noquote() << line;
    appendVideoLatencyLog(line);
    if (transportProbeEnabled()) {
        const double frames = qMax<qint64>(1, m_renderStatsFrames);
        appendVideoLatencyLog(QStringLiteral("client ui-frame frames=%1 updateShowSizeAvgMs=%2 setFrameSizeAvgMs=%3 updateTexturesAvgMs=%4 overlayGeometryAvgMs=%5 totalAvgMs=%6 totalMaxMs=%7")
                                  .arg(m_renderStatsFrames)
                                  .arg(m_renderStatsShowSizeMs / frames, 0, 'f', 3)
                                  .arg(m_renderStatsSetFrameMs / frames, 0, 'f', 3)
                                  .arg(m_renderStatsUpdateTexturesMs / frames, 0, 'f', 3)
                                  .arg(m_renderStatsOverlayGeometryMs / frames, 0, 'f', 3)
                                  .arg(avgMs, 0, 'f', 3)
                                  .arg(m_renderStatsMaxMs, 0, 'f', 3));
    }

    m_renderStatsClock.restart();
    m_renderStatsFrames = 0;
    m_renderStatsTotalMs = 0.0;
    m_renderStatsMaxMs = 0.0;
    m_renderStatsShowSizeMs = 0.0;
    m_renderStatsSetFrameMs = 0.0;
    m_renderStatsUpdateTexturesMs = 0.0;
    m_renderStatsOverlayGeometryMs = 0.0;
}

void VideoForm::recordGpuFrameStats(const qsc::GpuVideoFrame &frame)
{
    if (!m_gpuFrameStatsClock.isValid()) {
        m_gpuFrameStatsClock.start();
    }
    if (!m_gpuFrameGapClock.isValid()) {
        m_gpuFrameGapClock.start();
    }

    ++m_gpuFrameStatsFrames;
    const qint64 nowMs = m_gpuFrameGapClock.elapsed();
    if (m_lastGpuFrameStatsMs >= 0) {
        const double gapMs = static_cast<double>(nowMs - m_lastGpuFrameStatsMs);
        m_gpuFrameGapTotalMs += gapMs;
        m_gpuFrameGapMaxMs = qMax(m_gpuFrameGapMaxMs, gapMs);
    }
    m_lastGpuFrameStatsMs = nowMs;
    if (m_lastGpuFrameId > 0 && frame.frameId > m_lastGpuFrameId) {
        m_gpuFrameIdDeltaMax = qMax<quint64>(m_gpuFrameIdDeltaMax, frame.frameId - m_lastGpuFrameId);
    }
    m_lastGpuFrameId = frame.frameId;

    if (m_gpuFrameStatsClock.elapsed() < 1000) {
        return;
    }

    const double avgGapMs = m_gpuFrameStatsFrames > 1
        ? m_gpuFrameGapTotalMs / qMax<qint64>(1, m_gpuFrameStatsFrames - 1)
        : 0.0;
    const QString line = QStringLiteral("client gpu-frame frames=%1 id=%2 size=%3x%4 slice=%5 gapAvgMs=%6 gapMaxMs=%7 idDeltaMax=%8")
                             .arg(m_gpuFrameStatsFrames)
                             .arg(frame.frameId)
                             .arg(frame.size.width())
                             .arg(frame.size.height())
                             .arg(frame.arraySlice)
                             .arg(avgGapMs, 0, 'f', 2)
                             .arg(m_gpuFrameGapMaxMs, 0, 'f', 2)
                             .arg(m_gpuFrameIdDeltaMax);
    qInfo().noquote() << line;
    appendVideoLatencyLog(line);

    m_gpuFrameStatsClock.restart();
    m_gpuFrameStatsFrames = 0;
    m_gpuFrameGapTotalMs = 0.0;
    m_gpuFrameGapMaxMs = 0.0;
    m_gpuFrameIdDeltaMax = 0;
}

void VideoForm::recordUiHeartbeatProbe()
{
    if (!transportProbeEnabled()) {
        return;
    }
    if (!m_uiProbeClock.isValid()) {
        m_uiProbeClock.start();
    }
    if (!m_uiProbeStatsClock.isValid()) {
        m_uiProbeStatsClock.start();
    }

    const qint64 nowMs = m_uiProbeClock.elapsed();
    if (m_uiProbeLastMs >= 0) {
        const double gapMs = static_cast<double>(nowMs - m_uiProbeLastMs);
        const double driftMs = qMax(0.0, gapMs - 16.0);
        m_uiProbeDriftTotalMs += driftMs;
        m_uiProbeDriftMaxMs = qMax(m_uiProbeDriftMaxMs, driftMs);
    }
    m_uiProbeLastMs = nowMs;
    ++m_uiProbeTicks;

    if (m_uiProbeStatsClock.elapsed() < 1000) {
        return;
    }

    const double avgDriftMs = m_uiProbeTicks > 1
        ? m_uiProbeDriftTotalMs / qMax<qint64>(1, m_uiProbeTicks - 1)
        : 0.0;
    appendVideoLatencyLog(QStringLiteral("client ui-heartbeat ticks=%1 driftAvgMs=%2 driftMaxMs=%3 intervalMs=16")
                              .arg(m_uiProbeTicks)
                              .arg(avgDriftMs, 0, 'f', 2)
                              .arg(m_uiProbeDriftMaxMs, 0, 'f', 2));

    m_uiProbeStatsClock.restart();
    m_uiProbeTicks = 0;
    m_uiProbeDriftTotalMs = 0.0;
    m_uiProbeDriftMaxMs = 0.0;
}

void VideoForm::updateGameplayTimerResolution(bool active)
{
#if defined(Q_OS_WIN32)
    const bool shouldEnable = active && gameplayTimerResolutionEnabled();
    if (shouldEnable == m_gameplayTimerResolutionActive) {
        return;
    }

    const TimerResolutionLeaseState state = updateGameplayTimerResolutionLease(shouldEnable);
    if (shouldEnable) {
        m_gameplayTimerResolutionActive = state.active;
    } else {
        m_gameplayTimerResolutionActive = false;
    }

    appendTransportProbeLog(QStringLiteral("GAMEPLAY_TIMER_RESOLUTION_PROBE requested=%1 active=%2 refs=%3 result=%4")
                                .arg(shouldEnable ? 1 : 0)
                                .arg(m_gameplayTimerResolutionActive ? 1 : 0)
                                .arg(state.refs)
                                .arg(state.result),
                            true);
#else
    Q_UNUSED(active)
#endif
}

void VideoForm::ensureGameplayCursorClip(bool forceLog)
{
#if defined(Q_OS_WIN32)
    if (!m_cursorGrabExpected) {
        return;
    }

    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (!device || !device->isCurrentCustomKeymap()) {
        m_cursorGrabExpected = false;
        MouseTap::getInstance()->enableMouseEventTap(QRect(), false);
        updateGameplayTimerResolution(false);
        return;
    }

    const QRect expectedRect = getGrabCursorRect();
    if (expectedRect.isEmpty()) {
        return;
    }

    if (!m_uiProbeClock.isValid()) {
        m_uiProbeClock.start();
    }
    const qint64 nowMs = m_uiProbeClock.elapsed();
    if (!forceLog && m_cursorClipLastCheckMs >= 0 && nowMs - m_cursorClipLastCheckMs < 250) {
        return;
    }
    m_cursorClipLastCheckMs = nowMs;

    RECT nativeRect{};
    const bool hasClip = GetClipCursor(&nativeRect) == TRUE;
    const QRect actualRect = hasClip ? qRectFromNativeRect(nativeRect) : QRect();
    if (hasClip && clipRectMatchesExpected(actualRect, expectedRect)) {
        return;
    }

    MouseTap::getInstance()->enableMouseEventTap(expectedRect, true);
    appendTransportProbeLog(QStringLiteral("CURSOR_CLIP_PROBE state=%1 expected=%2,%3,%4,%5 actual=%6,%7,%8,%9 rawRegistered=%10")
                                .arg(hasClip ? QStringLiteral("reapplied") : QStringLiteral("restored"))
                                .arg(expectedRect.left())
                                .arg(expectedRect.top())
                                .arg(expectedRect.width())
                                .arg(expectedRect.height())
                                .arg(actualRect.left())
                                .arg(actualRect.top())
                                .arg(actualRect.width())
                                .arg(actualRect.height())
                                .arg(m_rawMouseInputRegistered ? 1 : 0),
                            true);
#else
    Q_UNUSED(forceLog)
#endif
}

void VideoForm::recordMouseIngressProbe(const QPointF &positionOrDelta, bool rawRelative)
{
    if (!transportProbeEnabled()) {
        return;
    }

    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (!device || !device->isCurrentCustomKeymap()) {
        return;
    }

    ensureGameplayCursorClip();

    MouseIngressProbeWindow &window = rawRelative ? m_rawMouseIngressProbe : m_qtMouseIngressProbe;
    if (!window.clock.isValid()) {
        window.clock.start();
    }

    const qint64 nowNs = steadyNowNs();
    if (window.lastNs > 0 && nowNs > window.lastNs) {
        const double gapMs = static_cast<double>(nowNs - window.lastNs) / 1000000.0;
        window.gapTotalMs += gapMs;
        window.gapMaxMs = qMax(window.gapMaxMs, gapMs);
    }
    window.lastNs = nowNs;
    ++window.samples;

    double deltaMagnitude = 0.0;
    if (rawRelative) {
        deltaMagnitude = qSqrt(positionOrDelta.x() * positionOrDelta.x()
                               + positionOrDelta.y() * positionOrDelta.y());
    } else if (window.lastPosValid) {
        const QPointF delta = positionOrDelta - window.lastPos;
        deltaMagnitude = qSqrt(delta.x() * delta.x() + delta.y() * delta.y());
    }
    window.lastPos = positionOrDelta;
    window.lastPosValid = true;
    window.deltaTotal += deltaMagnitude;
    window.deltaMax = qMax(window.deltaMax, deltaMagnitude);

    const qint64 elapsedMs = window.clock.elapsed();
    if (elapsedMs - window.lastLogMs < 1000) {
        return;
    }

    const qint64 gapSamples = qMax<qint64>(0, window.samples - 1);
    appendTransportProbeLog(QStringLiteral("UI_MOUSE_INGRESS_PROBE kind=%1 samples=%2 gapAvgMs=%3 gapMaxMs=%4 deltaAvg=%5 deltaMax=%6 rawRegistered=%7")
                                .arg(rawRelative ? QStringLiteral("raw_relative") : QStringLiteral("qt_move"))
                                .arg(window.samples)
                                .arg(gapSamples > 0 ? window.gapTotalMs / static_cast<double>(gapSamples) : 0.0, 0, 'f', 3)
                                .arg(window.gapMaxMs, 0, 'f', 3)
                                .arg(window.samples > 0 ? window.deltaTotal / static_cast<double>(window.samples) : 0.0, 0, 'f', 3)
                                .arg(window.deltaMax, 0, 'f', 3)
                                .arg(m_rawMouseInputRegistered ? 1 : 0));

    window.lastLogMs = elapsedMs;
    window.resetWindow();
}

void VideoForm::flushMouseIngressProbes(bool force)
{
    if (!transportProbeEnabled()) {
        return;
    }

    const auto flushWindow = [this, force](MouseIngressProbeWindow &window, const QString &kind) {
        if (window.samples <= 0) {
            return;
        }

        const qint64 gapSamples = qMax<qint64>(0, window.samples - 1);
        appendTransportProbeLog(QStringLiteral("UI_MOUSE_INGRESS_PROBE kind=%1 samples=%2 gapAvgMs=%3 gapMaxMs=%4 deltaAvg=%5 deltaMax=%6 rawRegistered=%7 partial=%8")
                                    .arg(kind)
                                    .arg(window.samples)
                                    .arg(gapSamples > 0 ? window.gapTotalMs / static_cast<double>(gapSamples) : 0.0, 0, 'f', 3)
                                    .arg(window.gapMaxMs, 0, 'f', 3)
                                    .arg(window.samples > 0 ? window.deltaTotal / static_cast<double>(window.samples) : 0.0, 0, 'f', 3)
                                    .arg(window.deltaMax, 0, 'f', 3)
                                    .arg(m_rawMouseInputRegistered ? 1 : 0)
                                    .arg(force ? 1 : 0),
                                force);
        window.resetWindow();
    };

    flushWindow(m_qtMouseIngressProbe, QStringLiteral("qt_move"));
    flushWindow(m_rawMouseIngressProbe, QStringLiteral("raw_relative"));
}

void VideoForm::setSerial(const QString &serial)
{
    m_serial = serial;
    if (m_aiControlPanel) {
        m_aiControlPanel->setSerial(serial);
    }
}

void VideoForm::showToolForm(bool show)
{
    if (!m_toolForm) {
        m_toolForm = new ToolForm(this, ToolForm::AP_OUTSIDE_RIGHT);
        m_toolForm->setSerial(m_serial);
    }
    m_toolForm->move(pos().x() + geometry().width(), pos().y() + 30);
    m_toolForm->setVisible(show);
}

void VideoForm::moveCenter()
{
    QRect screenRect = getScreenRect();
    if (screenRect.isEmpty()) {
        qWarning() << "getScreenRect is empty";
        return;
    }
    // 窗口居中
    move(screenRect.center() - QRect(0, 0, size().width(), size().height()).center());
}

void VideoForm::installShortcut()
{
    QShortcut *shortcut = nullptr;

    // switchFullScreen
    shortcut = new QShortcut(QKeySequence("Ctrl+f"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        switchFullScreen();
    });

    // resizeSquare
    shortcut = new QShortcut(QKeySequence("Ctrl+g"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() { resizeSquare(); });

    // removeBlackRect
    shortcut = new QShortcut(QKeySequence("Ctrl+w"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() { removeBlackRect(); });

    // postGoHome
    shortcut = new QShortcut(QKeySequence("Ctrl+h"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        device->postGoHome();
    });

    // postGoBack
    shortcut = new QShortcut(QKeySequence("Ctrl+b"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        device->postGoBack();
    });

    // postAppSwitch
    shortcut = new QShortcut(QKeySequence("Ctrl+s"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->postAppSwitch();
    });

    // postGoMenu
    shortcut = new QShortcut(QKeySequence("Ctrl+m"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        device->postGoMenu();
    });

    // postVolumeUp
    shortcut = new QShortcut(QKeySequence("Ctrl+up"), this);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->postVolumeUp();
    });

    // postVolumeDown
    shortcut = new QShortcut(QKeySequence("Ctrl+down"), this);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->postVolumeDown();
    });

    // postPower
    shortcut = new QShortcut(QKeySequence("Ctrl+p"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->postPower();
    });

    shortcut = new QShortcut(QKeySequence("Ctrl+o"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->setDisplayPower(false);
    });

    // expandNotificationPanel
    shortcut = new QShortcut(QKeySequence("Ctrl+n"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->expandNotificationPanel();
    });

    // collapsePanel
    shortcut = new QShortcut(QKeySequence("Ctrl+Shift+n"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->collapsePanel();
    });

    // copy
    shortcut = new QShortcut(QKeySequence("Ctrl+c"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->postCopy();
    });

    // cut
    shortcut = new QShortcut(QKeySequence("Ctrl+x"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->postCut();
    });

    // clipboardPaste
    shortcut = new QShortcut(QKeySequence("Ctrl+v"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->setDeviceClipboard();
    });

    // setDeviceClipboard
    shortcut = new QShortcut(QKeySequence("Ctrl+Shift+v"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->clipboardPaste();
    });
}

QRect VideoForm::getScreenRect()
{
    QRect screenRect;
    QScreen *screen = QGuiApplication::primaryScreen();
    QWidget *win = window();
    if (win) {
        QWindow *winHandle = win->windowHandle();
        if (winHandle) {
            screen = winHandle->screen();
        }
    }

    if (screen) {
        screenRect = screen->availableGeometry();
    }
    return screenRect;
}

void VideoForm::updateRawMouseInputRegistration(bool enable)
{
#if defined(Q_OS_WIN32)
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    const bool customGameplayActive = device && device->isCurrentCustomKeymap();
    const bool explicitRawEnabled = rawMouseInputEnabled();
    const bool gameplayRawEnabled = gameplayRawMouseInputEnabled();
    const bool shouldEnable = enable
        && (explicitRawEnabled || (gameplayRawEnabled && customGameplayActive));
    if (shouldEnable) {
#if defined(Q_OS_WIN32)
        if (manualRawInputServiceEnabled() && m_rawInputService && m_rawInputService->start()) {
            m_rawMouseInputRegistered = true;
            m_rawMouseInputServiceActive = true;
            appendTransportProbeLog(QStringLiteral("RAW_INPUT_SERVICE status=enabled serial=%1")
                                        .arg(m_serial),
                                    true);
            updateManualControlContext(QStringLiteral("raw-input-service-enable"));
            return;
        }
#endif
        const HWND hwnd = reinterpret_cast<HWND>(winId());
        if (!hwnd) {
            return;
        }
        m_rawMouseInputRegistered = registerRawMouseInput(hwnd, true);
        m_rawMouseInputServiceActive = false;
        appendTransportProbeLog(QStringLiteral("RAW_INPUT_SERVICE status=fallback serial=%1 registered=%2")
                                    .arg(m_serial)
                                    .arg(m_rawMouseInputRegistered ? 1 : 0),
                                true);
        updateManualControlContext(QStringLiteral("raw-input-enable"));
    } else if (m_rawMouseInputRegistered) {
#if defined(Q_OS_WIN32)
        if (m_rawMouseInputServiceActive && m_rawInputService) {
            m_rawInputService->stop();
        } else {
            registerRawMouseInput(nullptr, false);
        }
#else
        registerRawMouseInput(nullptr, false);
#endif
        m_rawMouseInputRegistered = false;
        m_rawMouseInputServiceActive = false;
        appendTransportProbeLog(QStringLiteral("RAW_INPUT_SERVICE status=disabled serial=%1")
                                    .arg(m_serial),
                                true);
        resetScriptInputDispatcher();
        updateManualControlContext(QStringLiteral("raw-input-disable"));
    } else if (enable && m_cursorGrabExpected) {
        appendTransportProbeLog(QStringLiteral("RAW_INPUT_SERVICE status=skipped serial=%1 device=%2 custom=%3 explicitRaw=%4 gameplayRaw=%5 service=%6")
                                    .arg(m_serial)
                                    .arg(device ? 1 : 0)
                                    .arg(customGameplayActive ? 1 : 0)
                                    .arg(explicitRawEnabled ? 1 : 0)
                                    .arg(gameplayRawEnabled ? 1 : 0)
                                    .arg(manualRawInputServiceEnabled() ? 1 : 0),
                                true);
    }
#else
    Q_UNUSED(enable)
#endif
}

void VideoForm::dispatchScriptMouseInput(qsc::IDevice *device,
                                         const qsc::MouseInputSnapshot &input,
                                         const qsc::ControlSemanticsContext &context)
{
    QPointer<ManualControlPlane> forwarder = m_manualControlPlane;
    QPointer<qsc::IDevice> devicePtr = device;
    if (!forwarder || !devicePtr) {
        return;
    }
    const quint64 generation = forwarder->currentGeneration();

    QMetaObject::invokeMethod(forwarder.data(), [forwarder, devicePtr, input, context, generation]() {
        if (!forwarder || !devicePtr) {
            return;
        }
        forwarder->forwardMouseInput(devicePtr.data(), input, context, generation);
    }, Qt::QueuedConnection);
}

void VideoForm::dispatchScriptWheelInput(qsc::IDevice *device,
                                         const qsc::WheelInputSnapshot &input,
                                         const qsc::ControlSemanticsContext &context)
{
    QPointer<ManualControlPlane> forwarder = m_manualControlPlane;
    QPointer<qsc::IDevice> devicePtr = device;
    if (!forwarder || !devicePtr) {
        return;
    }
    const quint64 generation = forwarder->currentGeneration();

    QMetaObject::invokeMethod(forwarder.data(), [forwarder, devicePtr, input, context, generation]() {
        if (!forwarder || !devicePtr) {
            return;
        }
        forwarder->forwardWheelInput(devicePtr.data(), input, context, generation);
    }, Qt::QueuedConnection);
}

void VideoForm::dispatchScriptKeyInput(qsc::IDevice *device,
                                       const qsc::KeyInputSnapshot &input,
                                       const qsc::ControlSemanticsContext &context)
{
    QPointer<ManualControlPlane> forwarder = m_manualControlPlane;
    QPointer<qsc::IDevice> devicePtr = device;
    if (!forwarder || !devicePtr) {
        return;
    }
    const quint64 generation = forwarder->currentGeneration();

    QMetaObject::invokeMethod(forwarder.data(), [forwarder, devicePtr, input, context, generation]() {
        if (!forwarder || !devicePtr) {
            return;
        }
        forwarder->forwardKeyInput(devicePtr.data(), input, context, generation);
    }, Qt::QueuedConnection);
}

void VideoForm::dispatchScriptRawRelativeMouseDelta(qsc::IDevice *device,
                                                    const QPointF &delta,
                                                    const qsc::ControlSemanticsContext &context)
{
    QPointer<ManualControlPlane> forwarder = m_manualControlPlane;
    QPointer<qsc::IDevice> devicePtr = device;
    if (!forwarder || !devicePtr || delta.isNull()) {
        return;
    }
    const quint64 generation = forwarder->currentGeneration();

    QMetaObject::invokeMethod(forwarder.data(), [forwarder, devicePtr, delta, context, generation]() {
        if (!forwarder || !devicePtr) {
            return;
        }
        forwarder->forwardMouseRawRelativeDelta(devicePtr.data(), delta, context, generation);
    }, Qt::QueuedConnection);
}

void VideoForm::resetScriptInputDispatcher()
{
    QPointer<ManualControlPlane> forwarder = m_manualControlPlane;
    if (!forwarder) {
        return;
    }
    const quint64 generation = forwarder->invalidate(QStringLiteral("reset"));

    if (forwarder->thread() == QThread::currentThread()) {
        forwarder->reset(generation, QStringLiteral("reset"));
        return;
    }

    QMetaObject::invokeMethod(forwarder.data(), [forwarder, generation]() {
        if (forwarder) {
            forwarder->reset(generation, QStringLiteral("reset"));
        }
    }, Qt::BlockingQueuedConnection);
}

qsc::ControlSemanticsContext VideoForm::buildControlSemanticsContext(const QSize &controlFrameSize,
                                                                     const QSize &hostInputSize) const
{
    qsc::ControlSemanticsContext context;
    context.controlFrameSize = controlFrameSize.isValid()
        ? controlFrameSize
        : (m_videoRenderer ? m_videoRenderer->frameSize() : m_frameSize);
    if (!context.controlFrameSize.isValid()) {
        context.controlFrameSize = m_frameSize;
    }
    context.hostInputSize = hostInputSize.isValid()
        ? hostInputSize
        : (m_videoWidget ? m_videoWidget->size() : size());
    context.gestureBasisSize = context.hostInputSize;
    if (m_manualControlPlane) {
        const quint64 generation = m_manualControlPlane->currentGeneration();
        context.controlGeneration = generation;
        context.inputEpoch = generation;
    }
    return context;
}

void VideoForm::updateManualControlContext(const QString &reason)
{
    QPointer<ManualControlPlane> plane = m_manualControlPlane;
    if (!plane) {
        return;
    }

    ControlContextSnapshot snapshot;
    snapshot.serial = m_serial;
    snapshot.generation = plane->currentGeneration();
    snapshot.semantics = buildControlSemanticsContext();
    snapshot.semantics.controlGeneration = snapshot.generation;
    snapshot.semantics.inputEpoch = snapshot.generation;
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    snapshot.device = device;
    snapshot.customActive = device && device->isCurrentCustomKeymap();
    snapshot.focused = isActiveWindow();
    snapshot.cursorClipRect = getGrabCursorRect();
    snapshot.keymapPath = QString::fromLocal8Bit(qgetenv("QTSCRCPY_BOOT_GAME_SCRIPT")).trimmed();

    QMetaObject::invokeMethod(plane.data(), [plane, snapshot, reason]() {
        if (plane) {
            plane->setContext(snapshot, reason);
        }
    }, Qt::QueuedConnection);
}

void VideoForm::queueRawRelativeMouseDelta(const QPointF &delta)
{
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (!device || !m_videoWidget || !m_videoRenderer) {
        return;
    }

    recordMouseIngressProbe(delta, true);
    dispatchScriptRawRelativeMouseDelta(device, delta, buildControlSemanticsContext());
}

void VideoForm::updateStyleSheet(bool vertical)
{
    const QString hostBackground =
        useD3D11GpuVideoRenderer() && !envFlagEnabled("QTSCRCPY_VIDEO_D3D11_TRANSLUCENT_WINDOW")
            ? QStringLiteral("background-color: #000000;")
            : QString();
    if (vertical) {
        setStyleSheet(QStringLiteral(R"(
                 #videoForm {
                     %1
                     border-image: url(:/image/videoform/phone-v.png) 150px 65px 85px 65px;
                     border-width: 150px 65px 85px 65px;
                 }
                 )").arg(hostBackground));
    } else {
        setStyleSheet(QStringLiteral(R"(
                 #videoForm {
                     %1
                     border-image: url(:/image/videoform/phone-h.png) 65px 85px 65px 150px;
                     border-width: 65px 85px 65px 150px;
                 }
                 )").arg(hostBackground));
    }
    layout()->setContentsMargins(getMargins(vertical));
}

QMargins VideoForm::getMargins(bool vertical) const
{
    QMargins margins;
    if (vertical) {
        margins = QMargins(10, 68, 12, 62);
    } else {
        margins = QMargins(68, 12, 62, 10);
    }
    return margins;
}

QSize VideoForm::minimumWindowSizeForCurrentFrame() const
{
    if (m_widthHeightRatio <= 0.0f) {
        return QSize(240, 240);
    }

    const int minLongSide = 360;
    const int minShortSide = 180;
    QSize minVideoSize;
    if (m_widthHeightRatio >= 1.0f) {
        minVideoSize.setWidth(minLongSide);
        minVideoSize.setHeight(qMax(minShortSide, qRound(minLongSide / m_widthHeightRatio)));
    } else {
        minVideoSize.setHeight(minLongSide);
        minVideoSize.setWidth(qMax(minShortSide, qRound(minLongSide * m_widthHeightRatio)));
    }

    if (m_skin) {
        const QMargins margins = getMargins(m_widthHeightRatio < 1.0f);
        minVideoSize.rwidth() += margins.left() + margins.right();
        minVideoSize.rheight() += margins.top() + margins.bottom();
    }

    return minVideoSize;
}

void VideoForm::updateMinimumWindowSize()
{
    if (isFullScreen()) {
        setMinimumSize(QSize(0, 0));
        return;
    }

    setMinimumSize(minimumWindowSizeForCurrentFrame());
}

void VideoForm::updateShowSize(const QSize &newSize)
{
    if (m_frameSize != newSize) {
        m_frameSize = newSize;

        m_widthHeightRatio = 1.0f * newSize.width() / newSize.height();
        ui->keepRatioWidget->setWidthHeightRatio(m_widthHeightRatio);

        bool vertical = m_widthHeightRatio < 1.0f ? true : false;
        QSize showSize = newSize;
        QRect screenRect = getScreenRect();
        if (screenRect.isEmpty()) {
            qWarning() << "getScreenRect is empty";
            return;
        }
        if (vertical) {
            showSize.setHeight(qMin(newSize.height(), screenRect.height() - 200));
            showSize.setWidth(showSize.height() * m_widthHeightRatio);
        } else {
            showSize.setWidth(qMin(newSize.width(), screenRect.width() / 2));
            showSize.setHeight(showSize.width() / m_widthHeightRatio);
        }

        if (isFullScreen() && qsc::IDeviceManage::getInstance().getDevice(m_serial)) {
            switchFullScreen();
        }

        if (isMaximized()) {
            showNormal();
        }

        if (m_skin) {
            QMargins m = getMargins(vertical);
            showSize.setWidth(showSize.width() + m.left() + m.right());
            showSize.setHeight(showSize.height() + m.top() + m.bottom());
        }

        updateMinimumWindowSize();
        if (showSize != size()) {
            resize(showSize);
            if (m_skin) {
                updateStyleSheet(vertical);
            }
            moveCenter();
        }
        updateAiOverlayGeometry();
        updateAiConfigPanelGeometry();
        updateAiConfigPanelEnabledState();
        refreshAiControlSnapshots();
        updateManualControlContext(QStringLiteral("frame-size"));
    }
}

void VideoForm::switchFullScreen()
{
    if (isFullScreen()) {
        // 横屏全屏铺满全屏，恢复时，恢复保持宽高比
        if (m_widthHeightRatio > 1.0f) {
            ui->keepRatioWidget->setWidthHeightRatio(m_widthHeightRatio);
        }

        showNormal();
        // back to normal size.
        resize(m_normalSize);
        // fullscreen window will move (0,0). qt bug?
        move(m_fullScreenBeforePos);

#ifdef Q_OS_OSX
        //setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
        //show();
#endif
        if (m_skin) {
            updateStyleSheet(m_frameSize.height() > m_frameSize.width());
        }
        updateMinimumWindowSize();
        showToolForm(this->show_toolbar);
#ifdef Q_OS_WIN32
        ::SetThreadExecutionState(ES_CONTINUOUS);
#endif
    } else {
        // Landscape fullscreen fills the screen without preserving aspect ratio.
        if (m_widthHeightRatio > 1.0f) {
            ui->keepRatioWidget->setWidthHeightRatio(-1.0f);
        }

        // record current size before fullscreen, it will be used to rollback size after exit fullscreen.
        m_normalSize = size();

        m_fullScreenBeforePos = pos();
        // 这种临时增加标题栏再全屏的方案会导致收不到mousemove事件，导致setmousetrack失效
        // mac fullscreen must show title bar
#ifdef Q_OS_OSX
        //setWindowFlags(windowFlags() & ~Qt::FramelessWindowHint);
#endif
        showToolForm(false);
        if (m_skin) {
            layout()->setContentsMargins(0, 0, 0, 0);
        }
        setMinimumSize(QSize(0, 0));
        showFullScreen();

        // Prevent system sleep/display sleep while fullscreen is active.
#ifdef Q_OS_WIN32
        ::SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
#endif
    }
}

bool VideoForm::isHost()
{
    if (!m_toolForm) {
        return false;
    }
    return m_toolForm->isHost();
}

void VideoForm::updateFPS(quint32 fps)
{
    //qDebug() << "FPS:" << fps;
    if (!m_fpsLabel) {
        return;
    }
    m_fpsLabel->setText(QString("FPS:%1").arg(fps));
}

void VideoForm::grabCursor(bool grab)
{
    m_cursorGrabExpected = grab;
    m_cursorClipLastCheckMs = -1;
    QRect rc = getGrabCursorRect();
    MouseTap::getInstance()->enableMouseEventTap(rc, grab);
    if (!grab) {
        flushMouseIngressProbes(true);
    }
    updateRawMouseInputRegistration(grab);
    updateGameplayTimerResolution(grab);
    updateManualControlContext(grab ? QStringLiteral("cursor-grab") : QStringLiteral("cursor-release"));
}

void VideoForm::refreshGrabCursorIfCustomKeymapActive()
{
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    const bool customKeymapActive = device && device->isCurrentCustomKeymap();
    updateRawMouseInputRegistration(true);
    updateManualControlContext(QStringLiteral("cursor-refresh"));
    if (customKeymapActive && m_cursorGrabExpected) {
        grabCursor(true);
        ensureGameplayCursorClip(true);
    } else if (!customKeymapActive && m_cursorGrabExpected) {
        releaseAllTouchesForSafety(QStringLiteral("custom-exit"));
    } else {
        updateGameplayTimerResolution(false);
    }
}

void VideoForm::onFrame(int width, int height, uint8_t *dataY, uint8_t *dataU, uint8_t *dataV,
                        int linesizeY, int linesizeU, int linesizeV, qint64 framePtsUs)
{
    Q_UNUSED(framePtsUs);
    updateRender(width, height, dataY, dataU, dataV, linesizeY, linesizeU, linesizeV);
}

void VideoForm::onGpuFrame(const qsc::GpuVideoFrame &frame)
{
    if (!frame.isValid()) {
        return;
    }

    QElapsedTimer renderTimer;
    renderTimer.start();
    bool presented = false;

    if (m_videoWidget->isHidden()) {
        if (m_loadingWidget) {
            m_loadingWidget->close();
        }
        m_videoWidget->show();
    }

    QElapsedTimer stepTimer;
    stepTimer.start();
    updateShowSize(frame.size);
    const double updateShowSizeMs = stepTimer.nsecsElapsed() / 1000000.0;
    double setFrameSizeMs = 0.0;
    double presentFrameMs = 0.0;
    if (m_videoRenderer) {
        stepTimer.restart();
        m_videoRenderer->setFrameSize(frame.size);
        setFrameSizeMs = stepTimer.nsecsElapsed() / 1000000.0;
        stepTimer.restart();
        presented = m_videoRenderer->presentGpuFrame(frame);
        presentFrameMs = stepTimer.nsecsElapsed() / 1000000.0;
    }
    stepTimer.restart();
    updateAiOverlayGeometry();
    const double overlayGeometryMs = stepTimer.nsecsElapsed() / 1000000.0;
    recordGpuFrameStats(frame);
    if (presented) {
        recordRenderStats(renderTimer.nsecsElapsed() / 1000000.0,
                          updateShowSizeMs,
                          setFrameSizeMs,
                          presentFrameMs,
                          overlayGeometryMs);
    }
}

void VideoForm::staysOnTop(bool top)
{
    bool needShow = false;
    if (isVisible()) {
        needShow = true;
    }
    setWindowFlag(Qt::WindowStaysOnTopHint, top);
    if (m_toolForm) {
        m_toolForm->setWindowFlag(Qt::WindowStaysOnTopHint, top);
    }
    if (needShow) {
        show();
    }
}

void VideoForm::mousePressEvent(QMouseEvent *event)
{
    commitAiConfigPanelEditorValues();
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    const bool overProjection = m_videoWidget && m_videoWidget->geometry().contains(event->pos());
    const bool aiAimTriggerButton = isAiAimMouseTrigger(event->button());
    const bool aiAimTriggerAllowed = aiAimTriggerButton
        && overProjection
        && aiPanelControlEnabled()
        && !aiPanelControlDryRunEnabled();
    bool aiAimOwnerButton = false;
    if (aiAimTriggerAllowed) {
        m_aiAimMouseTriggerHeld |= event->button();
        if (m_aiAimMouseTriggerOwner == Qt::NoButton
            && !(m_aiControlLoop && m_aiControlLoop->aimHeld())) {
            m_aiAimMouseTriggerOwner = event->button();
            aiAimOwnerButton = true;
        }
    }
    if (event->button() == Qt::MiddleButton) {
        if (!aiAimTriggerAllowed && device && !device->isCurrentCustomKeymap()) {
            device->postGoHome();
            return;
        }
    }

    if (event->button() == Qt::RightButton) {
        if (!aiAimTriggerAllowed && device && !device->isCurrentCustomKeymap()) {
            device->postGoBack();
            return;
        }
    }

#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
        QPointF localPos = event->localPos();
        QPointF globalPos = event->globalPos();
#else
        QPointF localPos = event->position();
        QPointF globalPos = event->globalPosition();
#endif

    if (overProjection) {
        if (aiAimOwnerButton) {
            armAiAimControl(device);
        }
        if (!device) {
            return;
        }
        QPointF mappedPos = mapToVideoLocal(m_videoWidget, localPos);
        qsc::MouseInputSnapshot input = qsc::MouseInputSnapshot::fromEvent(*event);
        input.localPosition = mappedPos;
        input.globalPositionValue = globalPos;
        dispatchScriptMouseInput(device,
                                 input,
                                 buildControlSemanticsContext(m_videoRenderer->frameSize(),
                                                              m_videoWidget->size()));

        // debug keymap pos
        if (event->button() == Qt::LeftButton) {
            qreal x = mappedPos.x() / m_videoWidget->size().width();
            qreal y = mappedPos.y() / m_videoWidget->size().height();
            QString posTip = QString(R"("pos": {"x": %1, "y": %2})").arg(x).arg(y);
            qInfo() << posTip.toStdString().c_str();
        }
    } else {
        if (event->button() == Qt::LeftButton) {
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
            if (windowHandle() && windowHandle()->startSystemMove()) {
                m_systemWindowMoveActive = true;
                m_dragPosition = QPoint();
                event->accept();
                return;
            }
#endif
            m_dragPosition = globalPos.toPoint() - frameGeometry().topLeft();
            event->accept();
        }
    }
}

void VideoForm::mouseReleaseEvent(QMouseEvent *event)
{
    if (isAiAimMouseTrigger(event->button())) {
        m_aiAimMouseTriggerHeld &= ~Qt::MouseButtons(event->button());
        bool wasAiAimMouseHeld = false;
        if (m_aiAimMouseTriggerOwner != Qt::NoButton
            && m_aiAimMouseTriggerHeld == Qt::NoButton) {
            wasAiAimMouseHeld = disarmAiAimControl();
        }
        if (wasAiAimMouseHeld || m_aiAimMouseTriggerOwner != Qt::NoButton) {
            event->accept();
        }
    }

    if (event->button() == Qt::LeftButton) {
        if (m_systemWindowMoveActive) {
            m_systemWindowMoveActive = false;
            m_dragPosition = QPoint();
            updateAiConfigPanelGeometry();
            event->accept();
            return;
        }
    }

    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (m_dragPosition.isNull()) {
        if (!device) {
            return;
        }
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
        QPointF localPos = event->localPos();
        QPointF globalPos = event->globalPos();
#else
        QPointF localPos = event->position();
        QPointF globalPos = event->globalPosition();
#endif
        // local check
        QPointF local = mapToVideoLocal(m_videoWidget, localPos);
        if (local.x() < 0) {
            local.setX(0);
        }
        if (local.x() > m_videoWidget->width()) {
            local.setX(m_videoWidget->width());
        }
        if (local.y() < 0) {
            local.setY(0);
        }
        if (local.y() > m_videoWidget->height()) {
            local.setY(m_videoWidget->height());
        }
        qsc::MouseInputSnapshot input = qsc::MouseInputSnapshot::fromEvent(*event);
        input.localPosition = local;
        input.globalPositionValue = globalPos;
        dispatchScriptMouseInput(device,
                                 input,
                                 buildControlSemanticsContext(m_videoRenderer->frameSize(),
                                                              m_videoWidget->size()));
    } else {
        m_dragPosition = QPoint(0, 0);
        updateAiConfigPanelGeometry();
    }
}

void VideoForm::mouseMoveEvent(QMouseEvent *event)
{
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
        QPointF localPos = event->localPos();
        QPointF globalPos = event->globalPos();
#else
        QPointF localPos = event->position();
        QPointF globalPos = event->globalPosition();
#endif
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (m_videoWidget->geometry().contains(event->pos())) {
#if defined(Q_OS_WIN32)
        if (m_rawMouseInputRegistered) {
            event->accept();
            return;
        }
#endif
        if (m_aiControlLoop && m_aiControlLoop->aimHeld() && !aiPanelAimCoexistWithFreeLook()) {
            event->accept();
            return;
        }
        if (!device) {
            return;
        }
        QPointF mappedPos = mapToVideoLocal(m_videoWidget, localPos);
        recordMouseIngressProbe(mappedPos, false);
        qsc::MouseInputSnapshot input = qsc::MouseInputSnapshot::fromEvent(*event);
        input.localPosition = mappedPos;
        input.globalPositionValue = globalPos;
        dispatchScriptMouseInput(device,
                                 input,
                                 buildControlSemanticsContext(m_videoRenderer->frameSize(),
                                                              m_videoWidget->size()));
    } else if (m_systemWindowMoveActive) {
        event->accept();
    } else if (!m_dragPosition.isNull()) {
        if (event->buttons() & Qt::LeftButton) {
            move(globalPos.toPoint() - m_dragPosition);
            event->accept();
        }
    }
}

void VideoForm::mouseDoubleClickEvent(QMouseEvent *event)
{
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (event->button() == Qt::LeftButton && !m_videoWidget->geometry().contains(event->pos())) {
        if (!isMaximized()) {
            removeBlackRect();
        }
    }

    if (event->button() == Qt::RightButton && device && !device->isCurrentCustomKeymap()) {
        emit device->postBackOrScreenOn(event->type() == QEvent::MouseButtonPress);
    }

    if (m_videoWidget->geometry().contains(event->pos())) {
        if (!device) {
            return;
        }
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
        QPointF localPos = event->localPos();
        QPointF globalPos = event->globalPos();
#else
        QPointF localPos = event->position();
        QPointF globalPos = event->globalPosition();
#endif
        QPointF mappedPos = mapToVideoLocal(m_videoWidget, localPos);
        qsc::MouseInputSnapshot input = qsc::MouseInputSnapshot::fromEvent(*event);
        input.localPosition = mappedPos;
        input.globalPositionValue = globalPos;
        dispatchScriptMouseInput(device,
                                 input,
                                 buildControlSemanticsContext(m_videoRenderer->frameSize(),
                                                              m_videoWidget->size()));
    }
}

void VideoForm::wheelEvent(QWheelEvent *event)
{
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    if (m_videoWidget->geometry().contains(event->position().toPoint())) {
        if (!device) {
            return;
        }
        QPointF pos = mapToVideoLocal(m_videoWidget, event->position());
        qsc::WheelInputSnapshot wheelInput = qsc::WheelInputSnapshot::fromEvent(*event);
        wheelInput.localPosition = pos;
#else
    if (m_videoWidget->geometry().contains(event->pos())) {
        if (!device) {
            return;
        }
        QPointF pos = mapToVideoLocal(m_videoWidget, event->posF());

        qsc::WheelInputSnapshot wheelInput = qsc::WheelInputSnapshot::fromEvent(*event);
        wheelInput.localPosition = pos;
#endif
        dispatchScriptWheelInput(device,
                                 wheelInput,
                                 buildControlSemanticsContext(m_videoRenderer->frameSize(),
                                                              m_videoWidget->size()));
    }
}

void VideoForm::keyPressEvent(QKeyEvent *event)
{
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (!device) {
        return;
    }
    if (Qt::Key_Escape == event->key() && !event->isAutoRepeat() && isFullScreen()) {
        switchFullScreen();
    }
    if (!event->isAutoRepeat()
        && isAiAimKeyboardTrigger(event->key())
        && aiPanelControlEnabled()
        && !aiPanelControlDryRunEnabled()
        && m_videoWidget
        && m_videoWidget->isVisible()) {
        armAiAimControl(device);
    }

    dispatchScriptKeyInput(device,
                           qsc::KeyInputSnapshot::fromEvent(*event),
                           buildControlSemanticsContext(m_videoRenderer->frameSize(),
                                                        m_videoWidget->size()));
}

void VideoForm::keyReleaseEvent(QKeyEvent *event)
{
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (!device) {
        return;
    }
    if (!event->isAutoRepeat() && isAiAimKeyboardTrigger(event->key())) {
        disarmAiAimControl();
    }
    dispatchScriptKeyInput(device,
                           qsc::KeyInputSnapshot::fromEvent(*event),
                           buildControlSemanticsContext(m_videoRenderer->frameSize(),
                                                        m_videoWidget->size()));
}

void VideoForm::paintEvent(QPaintEvent *paint)
{
    Q_UNUSED(paint)
    QStyleOption opt;
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
    opt.init(this);
#else
    opt.initFrom(this);
#endif
    QPainter p(this);
    style()->drawPrimitive(QStyle::PE_Widget, &opt, &p, this);
}

void VideoForm::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    updateRawMouseInputRegistration(true);
    updateManualControlContext(QStringLiteral("show"));
    updateAiOverlayGeometry();
    updateAiConfigPanelGeometry();
    refreshGrabCursorIfCustomKeymapActive();
    if (m_aiControlPanel) {
        m_aiControlPanel->show();
    }
    if (!isFullScreen() && this->show_toolbar) {
        QTimer::singleShot(500, this, [this](){
            showToolForm(this->show_toolbar);
        });
    }
}

void VideoForm::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    updateManualControlContext(QStringLiteral("hide"));
    releaseAllTouchesForSafety(QStringLiteral("window-hide"));
}

void VideoForm::moveEvent(QMoveEvent *event)
{
    QWidget::moveEvent(event);
    if (!m_systemWindowMoveActive && m_dragPosition.isNull()) {
        updateAiConfigPanelGeometry();
    }
    refreshGrabCursorIfCustomKeymapActive();
}

void VideoForm::resizeEvent(QResizeEvent *event)
{
    Q_UNUSED(event)
    updateAiOverlayGeometry();
    updateAiConfigPanelGeometry();
    updateManualControlContext(QStringLiteral("resize"));
    refreshGrabCursorIfCustomKeymapActive();
}

void VideoForm::closeEvent(QCloseEvent *event)
{
    QWidget::closeEvent(event);
    const bool deviceDisconnectedClose = m_closeAfterDeviceDisconnected;
    m_closeAfterDeviceDisconnected = false;
    appendVideoLatencyLog(QStringLiteral("videoform close serial=%1 afterDeviceDisconnect=%2")
                              .arg(m_serial)
                              .arg(deviceDisconnectedClose ? 1 : 0));
    if (!deviceDisconnectedClose) {
        emitAiConfigPanelChanged();
    }
    releaseAllTouchesForSafety(QStringLiteral("window-close"));
    if (m_aiControlPanel) {
        m_aiControlPanel->hide();
    }
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (m_aiVisionObserver) {
        qsc::IDevice *observerDevice = m_aiVisionDevice ? m_aiVisionDevice.data() : device.data();
        if (observerDevice) {
            observerDevice->deRegisterDeviceObserver(m_aiVisionObserver.data());
        }
        QObject::disconnect(m_aiVisionObserver.data(), nullptr, this, nullptr);
        m_aiVisionObserver->shutdown();
        m_aiVisionObserver->deleteLater();
        m_aiVisionObserver = nullptr;
        clearAiOverlay();
    }
    disconnectAiVisionDevice();
    if (!device) {
        return;
    }
    Config::getInstance().setRect(device->getSerial(), geometry());
    if (!deviceDisconnectedClose) {
        device->disconnectDevice();
    }
}

bool VideoForm::event(QEvent *event)
{
    if (event && event->type() == QEvent::WindowDeactivate) {
        releaseAllTouchesForSafety(QStringLiteral("window-deactivate"));
    }
    return QWidget::event(event);
}

bool VideoForm::eventFilter(QObject *watched, QEvent *event)
{
    return QWidget::eventFilter(watched, event);
}

bool VideoForm::nativeEvent(const QByteArray &eventType, void *message, qintptr *result)
{
#if defined(Q_OS_WIN32)
    if ((eventType == "windows_generic_MSG" || eventType == "windows_dispatcher_MSG") && message) {
        MSG *msg = static_cast<MSG *>(message);
        if (msg->message == WM_ERASEBKGND && useD3D11GpuVideoRenderer()) {
            if (result) {
                *result = 1;
            }
            return true;
        }
        if (msg->message == WM_EXITSIZEMOVE) {
            m_systemWindowMoveActive = false;
            m_dragPosition = QPoint();
            updateAiConfigPanelGeometry();
        }
        if (msg->message == WM_INPUT && m_rawMouseInputRegistered && !m_rawMouseInputServiceActive) {
            UINT size = 0;
            if (GetRawInputData(reinterpret_cast<HRAWINPUT>(msg->lParam), RID_INPUT, nullptr, &size,
                                sizeof(RAWINPUTHEADER)) == 0 && size >= sizeof(RAWINPUTHEADER)) {
                QByteArray rawData(static_cast<int>(size), 0);
                if (GetRawInputData(reinterpret_cast<HRAWINPUT>(msg->lParam), RID_INPUT, rawData.data(), &size,
                                    sizeof(RAWINPUTHEADER)) == size) {
                    const RAWINPUT *raw = reinterpret_cast<const RAWINPUT *>(rawData.constData());
                    if (raw->header.dwType == RIM_TYPEMOUSE
                            && !(raw->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)
                            && (raw->data.mouse.lLastX != 0 || raw->data.mouse.lLastY != 0)) {
                        queueRawRelativeMouseDelta(QPointF(raw->data.mouse.lLastX, raw->data.mouse.lLastY));
                    }
                }
            }
        }
    }
#else
    Q_UNUSED(eventType)
    Q_UNUSED(message)
    Q_UNUSED(result)
#endif
    return QWidget::nativeEvent(eventType, message, result);
}

void VideoForm::dragEnterEvent(QDragEnterEvent *event)
{
    event->acceptProposedAction();
}

void VideoForm::dragMoveEvent(QDragMoveEvent *event)
{
    Q_UNUSED(event)
}

void VideoForm::dragLeaveEvent(QDragLeaveEvent *event)
{
    Q_UNUSED(event)
}

void VideoForm::dropEvent(QDropEvent *event)
{
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (!device) {
        return;
    }
    const QMimeData *qm = event->mimeData();
    QList<QUrl> urls = qm->urls();

    for (const QUrl &url : urls) {
        QString file = url.toLocalFile();
        QFileInfo fileInfo(file);

        if (!fileInfo.exists()) {
            QMessageBox::warning(this, "QtScrcpy", tr("file does not exist"), QMessageBox::Ok);
            continue;
        }

        if (fileInfo.isFile() && fileInfo.suffix() == "apk") {
            emit device->installApkRequest(file);
            continue;
        }
        emit device->pushFileRequest(file, Config::getInstance().getPushFilePath() + fileInfo.fileName());
    }
}
QImage VideoForm::grabCurrentFrame() const
{
    if (!m_videoWidget || !m_videoRenderer) {
        return QImage();
    }
    // Grab the current renderer framebuffer when available.
    QImage frame = m_videoRenderer->grabCurrentFrame();
    if (!frame.isNull() && frame.width() > 0 && frame.height() > 0) {
        return frame;
    }

#if defined(Q_OS_WIN)
    if (d3d11VideoRenderer(m_videoRenderer)) {
        return QImage();
    }
#endif

    const QPixmap videoGrab = m_videoWidget->grab();
    if (!videoGrab.isNull()) {
        frame = videoGrab.toImage();
        if (!frame.isNull() && frame.width() > 0 && frame.height() > 0) {
            return frame;
        }
    }

    const QPixmap formGrab = const_cast<VideoForm *>(this)->grab();
    if (!formGrab.isNull()) {
        const QRect videoRect = m_videoWidget->geometry().intersected(rect());
        if (!videoRect.isEmpty()) {
            const QPixmap cropped = formGrab.copy(videoRect);
            if (!cropped.isNull()) {
                frame = cropped.toImage();
                if (!frame.isNull() && frame.width() > 0 && frame.height() > 0) {
                    return frame;
                }
            }
        }

        frame = formGrab.toImage();
        if (!frame.isNull() && frame.width() > 0 && frame.height() > 0) {
            return frame;
        }
    }

    return QImage();
}
