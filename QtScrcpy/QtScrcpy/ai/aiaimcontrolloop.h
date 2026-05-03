#ifndef AIAIMCONTROLLOOP_H
#define AIAIMCONTROLLOOP_H

#include <QElapsedTimer>
#include <QObject>
#include <QPointF>
#include <QSize>
#include <QString>
#include <QTimer>

#include <functional>
#include <atomic>

#include "../QtScrcpyCore/include/QtScrcpyCore.h"
#include "aiaimtouchdriver.h"
#include "aicontrolruntime.h"

class AiAimControlLoop : public QObject
{
public:
    using DeviceProvider = std::function<qsc::IDevice *()>;
    using FrameSizeProvider = std::function<QSize()>;
    using ShowSizeProvider = std::function<QSize()>;
    using TuningProvider = std::function<AiAimTouchDriver::Tuning()>;
    using LogCallback = std::function<void(const AiOverlayState &, const QString &, const QPointF &, bool)>;
    using ViewDeltaCallback = std::function<void(const QPointF &, const QSize &)>;

    explicit AiAimControlLoop(QObject *parent = nullptr);

    void setDeviceProvider(DeviceProvider provider);
    void setFrameSizeProvider(FrameSizeProvider provider);
    void setShowSizeProvider(ShowSizeProvider provider);
    void setTuningProvider(TuningProvider provider);
    void setLogCallback(LogCallback callback);
    void setViewDeltaCallback(ViewDeltaCallback callback);

    void setSettings(const AiControlRuntime::Settings &settings);
    void setAimTouchConfig(const qsc::AiAimTouchConfig &config);
    void resetRuntime();

    AiControlSemanticPacket updateOverlayState(const AiControlSemanticPacket &packet);
    AiOverlayState updateOverlayState(const AiOverlayState &state);
    void clear(const QSize &fallbackFrameSize);

    void arm(qsc::IDevice *device);
    bool disarm(const QSize &fallbackFrameSize);
    void release(const QSize &fallbackFrameSize);
    bool aimHeld() const;

    void startTimer();
    void stopTimer();
    void setCalibrationActive(bool active);

    QSize lastFrameSize() const;
    AiAimTouchDriver::Snapshot touchSnapshot() const;

private:
    void onTimer();
    void driveTouchControl(const AiControlDryRunState &control,
                           const qsc::ControlSemanticsContext &context,
                           const QSize &stateFrameSize);
    quint64 nextHandoffSessionId();
    bool ensureHandoffSessionActive(qsc::IDevice *target);
    void pauseHandoffSession();
    qsc::IDevice *device() const;
    qsc::ControlSemanticsContext currentControlContext() const;
    qsc::ControlSemanticsContext normalizeControlContext(const AiControlSemanticPacket &packet) const;
    QSize currentFrameSize() const;
    QSize currentShowSize() const;
    void recordLoopProbe(bool controlAllowed,
                         bool staleOverlayCallback,
                         bool staleControlImage,
                         bool noTarget,
                         bool advanced,
                         qint64 overlayAgeMs);
    void logState(const AiOverlayState &state,
                  const QString &event = QString(),
                  const QPointF &commandNorm = QPointF(-1.0, -1.0),
                  bool force = false) const;

private:
    AiControlRuntime m_runtime;
    AiAimTouchDriver m_touchDriver;
    QTimer m_touchTimer;
    DeviceProvider m_deviceProvider;
    TuningProvider m_tuningProvider;
    LogCallback m_logCallback;
    ViewDeltaCallback m_viewDeltaCallback;
    qsc::AiAimTouchConfig m_cachedAimTouchConfig;
    AiControlSemanticPacket m_lastDisplayPacket;
    qsc::ControlSemanticsContext m_lastControlContext;
    QElapsedTimer m_overlayFreshClock;
    QElapsedTimer m_aimHoldClock;
    QElapsedTimer m_loopProbeClock;
    QElapsedTimer m_loopProbeTickClock;
    mutable QElapsedTimer m_logCallbackThrottleClock;
    qint64 m_lastOverlayStateMs = -1;
    mutable qint64 m_lastLogCallbackMs = -1;
    qint64 m_loopProbeTicks = 0;
    qint64 m_loopProbeControlAllowed = 0;
    qint64 m_loopProbeAdvanced = 0;
    qint64 m_loopProbeStaleOverlay = 0;
    qint64 m_loopProbeStaleImage = 0;
    qint64 m_loopProbeNoTarget = 0;
    qint64 m_loopProbeOverlayAgeMaxMs = 0;
    qint64 m_loopProbeLastTickMs = -1;
    qint64 m_loopProbeTickGapSamples = 0;
    double m_loopProbeTickGapTotalMs = 0.0;
    double m_loopProbeTickGapMaxMs = 0.0;
    quint64 m_nextHandoffSessionId = 0;
    quint64 m_handoffSessionId = 0;
    bool m_handoffSessionActive = false;
    bool m_tickRunning = false;
    bool m_aimHeld = false;
    std::atomic_bool m_aimHeldSnapshot{false};
    bool m_calibrationActive = false;
};

#endif // AIAIMCONTROLLOOP_H
