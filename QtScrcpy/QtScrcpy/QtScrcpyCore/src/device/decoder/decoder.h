#ifndef DECODER_H
#define DECODER_H
#include <QElapsedTimer>
#include <QMutex>
#include <QObject>
#include <QString>

extern "C"
{
#include "libavcodec/avcodec.h"
#include "libavutil/hwcontext.h"
#include "libswscale/swscale.h"
}

#include "QtScrcpyCoreDef.h"

#include <functional>
#if defined(Q_OS_WIN)
namespace qsc {
namespace d3d11 {
struct DeviceExecutionBridge;
} // namespace d3d11
} // namespace qsc
#endif

class VideoBuffer;
class Decoder : public QObject
{
    Q_OBJECT
public:
    Decoder(std::function<void(int width, int height, uint8_t* dataY, uint8_t* dataU, uint8_t* dataV,
                               int linesizeY, int linesizeU, int linesizeV, qint64 framePtsUs)> onFrame,
            std::function<void(const qsc::GpuVideoFrame &frame)> onGpuFrame = nullptr,
            QObject *parent = Q_NULLPTR);
    virtual ~Decoder();

    bool open();
    void close();
    bool push(const AVPacket *packet);
    void peekFrame(std::function<void(int width, int height, uint8_t* dataRGB32)> onFrame);
    void setRenderExpiredFrames(bool renderExpiredFrames);
    void setStreamRole(const QString &streamRole);

signals:
    void updateFPS(quint32 fps);

private slots:
    void onNewFrame();

signals:
    void newFrame();

private:
    void pushFrame();
    bool pushFrameRef(const AVFrame *frame);
    qsc::VideoFrameLease createFrameLease(const AVFrame *frame) const;
    qsc::GpuVideoFrame createGpuFrame(const AVFrame *frame);
    bool canConsumeLatestFrameInline() const;
    void notifyNewFrameReady();
    void recordNewFrameEmit();
    void recordDecodeStats(double elapsedMs, int framesProduced);
    bool initHardwareDecoder(const AVCodec *codec);
    void configureCodecContext();
    void clearHardwareDecoder();
    bool materializeHardwareFrame(AVFrame *hardwareFrame);
    bool convertNv12ToYuv420p(const AVFrame *srcFrame, AVFrame *dstFrame, bool nv21);
    bool convertFrameToYuv420p(const AVFrame *srcFrame, AVFrame *dstFrame);
    static AVPixelFormat getFormatCallback(AVCodecContext *ctx, const AVPixelFormat *pixFmts);

private:
    VideoBuffer *m_vb = Q_NULLPTR;
    AVCodecContext *m_codecCtx = Q_NULLPTR;
    AVBufferRef *m_hwDeviceCtx = Q_NULLPTR;
    AVFrame *m_hwFrame = Q_NULLPTR;
    AVFrame *m_hwTransferFrame = Q_NULLPTR;
    SwsContext *m_hwConvertCtx = Q_NULLPTR;
    AVPixelFormat m_hwPixelFormat = AV_PIX_FMT_NONE;
    AVHWDeviceType m_hwDeviceType = AV_HWDEVICE_TYPE_NONE;
    bool m_isCodecCtxOpen = false;
    bool m_renderExpiredFrames = false;
    bool m_hwDecodeActive = false;
    bool m_hwZeroCopyFrames = false;
    const char *m_hwDeviceName = Q_NULLPTR;
#if defined(Q_OS_WIN)
    qsc::d3d11::DeviceExecutionBridge *m_hwD3D11ExecutionBridge = Q_NULLPTR;
#endif
    QString m_streamRole = QStringLiteral("ui-video");
    quint64 m_gpuFrameId = 0;
    QMutex m_decodeStatsMutex;
    QElapsedTimer m_decodeStatsClock;
    QElapsedTimer m_newFrameStatsClock;
    qint64 m_decodeStatsPackets = 0;
    qint64 m_decodeStatsFrames = 0;
    qint64 m_decodeStatsFrameOffers = 0;
    qint64 m_decodeStatsSkippedOffers = 0;
    qint64 m_decodeStatsNewFrameEmits = 0;
    qint64 m_decodeStatsOnNewFrame = 0;
    qint64 m_decodeStatsPendingMax = 0;
    qint64 m_lastOnNewFrameMs = -1;
    qint64 m_lastNewFrameEmitNs = 0;
    qint64 m_decodeStatsQueueDelaySamples = 0;
    qint64 m_decodeStatsOnNewFrameCostSamples = 0;
    double m_decodeStatsTotalMs = 0.0;
    double m_decodeStatsMaxMs = 0.0;
    double m_decodeStatsOnNewFrameGapMaxMs = 0.0;
    double m_decodeStatsQueueDelayTotalMs = 0.0;
    double m_decodeStatsQueueDelayMaxMs = 0.0;
    double m_decodeStatsOnNewFrameCostTotalMs = 0.0;
    double m_decodeStatsOnNewFrameCostMaxMs = 0.0;
    std::function<void(int, int, uint8_t*, uint8_t*, uint8_t*, int, int, int, qint64)> m_onFrame = Q_NULLPTR;
    std::function<void(const qsc::GpuVideoFrame &)> m_onGpuFrame;
};

#endif // DECODER_H
