#pragma once

#include <QMetaType>
#include <QPointF>
#include <QSize>
#include <QString>

#include <memory>

#define QSC_SCRCPY_SERVER_ARTIFACT "scrcpy-server"
#define QSC_SCRCPY_SERVER_REMOTE_PATH "/data/local/tmp/scrcpy-server.jar"
#define QSC_SCRCPY_SERVER_VERSION "3.3.4"
#define QSC_SCRCPY_SERVER_SOURCE_REVISION "5bba5908e138a30b94489cac73bbc21180d6fe26"

namespace qsc {

enum class TouchAction {
    Down = 0,
    Up = 1,
    Move = 2,
};

struct AiAimTouchSidecarState {
    bool valid = false;
    bool active = false;
    bool handoffPending = false;
    QPointF vHat;
    QPointF xi;
    qreal phi = 0.0;
    qreal conf = 0.0;
    qreal Lf = 0.0;
    qreal Ls = 0.0;
    qreal n = 0.20;
    qreal area = 0.035;
    qreal rho = 1.0;
    qreal chi = 0.04;
    qreal psi = 0.0;
};

struct AiAimTouchConfig {
    bool valid = false;
    QPointF anchor = QPointF(0.76, 0.50);
    qreal width = 0.30;
    qreal height = 0.40;
    QPointF sensitivity = QPointF(0.000323, 0.000323);
    AiAimTouchSidecarState sidecar;
};

enum class VideoFrameMemoryType {
    CpuYuv420p = 0,
    D3D11Texture2D = 1,
};

struct VideoFrameLease {
    std::shared_ptr<void> owner;

    VideoFrameLease() = default;
    explicit VideoFrameLease(const std::shared_ptr<void> &value)
        : owner(value)
    {
    }

    bool isValid() const
    {
        return static_cast<bool>(owner);
    }

    template <typename T>
    T *get() const
    {
        return static_cast<T *>(owner.get());
    }

    void reset()
    {
        owner.reset();
    }
};

struct GpuVideoFrame {
    VideoFrameMemoryType memoryType = VideoFrameMemoryType::CpuYuv420p;
    QSize size;
    void *texture = nullptr;
    quint32 arraySlice = 0;
    quint32 format = 0;
    quint64 frameId = 0;
    qint64 framePtsUs = -1;
    // Keeps the producer-owned frame resource alive when subscribers copy the
    // frame across threads. Existing callers may still use texture directly.
    VideoFrameLease lease;

    bool isValid() const
    {
        return memoryType != VideoFrameMemoryType::CpuYuv420p
            && texture
            && size.isValid();
    }

    bool hasLease() const
    {
        return lease.isValid();
    }
};

struct DeviceParams {
    // necessary
    QString serial = "";
    QString serverLocalPath = "";

    // optional
    QString serverRemotePath = QSC_SCRCPY_SERVER_REMOTE_PATH;
    quint16 localPort = 27183;
    quint16 maxSize = 720;
    quint32 bitRate = 2000000;
    quint32 maxFps = 0;
    bool useReverse = true;
    int captureOrientationLock = 0;
    int captureOrientation = 0;
    bool stayAwake = false;
    QString serverVersion = QSC_SCRCPY_SERVER_VERSION;
    QString logLevel = "debug";
    // Encoding options, for example: profile=1,level=2
    QString codecOptions = "";
    // Encoder name, must be an H.264 encoder
    QString codecName = "";
    quint32 scid = -1;

    QString recordPath = "";
    QString recordFileFormat = "mp4";
    bool recordFile = false;

    QString pushFilePath = "/sdcard/";

    bool closeScreen = false;
    bool display = true;
    bool control = true;
    bool cleanupAllOnStart = true;
    bool cleanupAllOnStop = true;
    bool renderExpiredFrames = false;
    QString streamRole = QStringLiteral("ui-video");
    QString gameScript = "";
    bool touchModeUhid = true;
};

struct ControlSemanticsContext {
    QSize controlFrameSize;
    QSize hostInputSize;
    QSize gestureBasisSize;
    QSize sensitivityBasisSize;
    quint64 controlGeneration = 1;
    quint64 inputEpoch = 1;

    QSize effectiveHostInputSize() const
    {
        if (hostInputSize.isValid()) {
            return hostInputSize;
        }
        if (gestureBasisSize.isValid()) {
            return gestureBasisSize;
        }
        return controlFrameSize;
    }

    QSize effectiveGestureBasisSize() const
    {
        return gestureBasisSize.isValid() ? gestureBasisSize : effectiveHostInputSize();
    }

    QSize effectiveSensitivityBasisSize() const
    {
        return sensitivityBasisSize.isValid() ? sensitivityBasisSize : effectiveGestureBasisSize();
    }

    bool isValid() const
    {
        return controlFrameSize.isValid()
            || hostInputSize.isValid()
            || gestureBasisSize.isValid()
            || sensitivityBasisSize.isValid();
    }

    static ControlSemanticsContext fromLegacy(const QSize &frameSize,
                                              const QSize &showSize,
                                              quint64 controlGeneration = 1,
                                              quint64 inputEpoch = 1)
    {
        ControlSemanticsContext context;
        context.controlFrameSize = frameSize;
        context.hostInputSize = showSize;
        context.gestureBasisSize = showSize;
        context.controlGeneration = controlGeneration;
        context.inputEpoch = inputEpoch;
        return context;
    }
};

}

Q_DECLARE_METATYPE(qsc::ControlSemanticsContext)
