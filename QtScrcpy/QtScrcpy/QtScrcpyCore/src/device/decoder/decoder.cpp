#include <QDebug>
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QMutexLocker>
#include <QThread>
#include <QTextStream>

#include <chrono>
#include <cstring>
#include <memory>

#ifdef Q_OS_WIN
#include <d3d11.h>
#endif

#include "compat.h"
#include "decoder.h"
#include "diagnosticsloggate.h"
#include "videobuffer.h"
#include "../../../../diagnostics/asyncboundedlogwriter.h"
#if defined(Q_OS_WIN)
#include "../../../../render/d3d11sharedexecutionguard.h"
#endif

extern "C"
{
#ifdef Q_OS_WIN
#include "libavutil/hwcontext_d3d11va.h"
#endif
#include "libavutil/pixdesc.h"
}

namespace {

void appendVideoLatencyLog(const QString &line)
{
    if (!qsc::diagnostics::systemLogEnabled()) {
        return;
    }
    qsc::diagnostics::enqueueLine(QCoreApplication::applicationDirPath() + QStringLiteral("/video_latency_live.log"),
                                  QDateTime::currentDateTime().toString(Qt::ISODateWithMs) + QLatin1Char(' ') + line);
}

int videoDecoderThreadCount(bool throughputMode)
{
    bool ok = false;
    const int requested = qEnvironmentVariableIntValue("QTSCRCPY_VIDEO_DECODER_THREADS", &ok);
    if (ok) {
        return qBound(1, requested, 16);
    }

    const int ideal = QThread::idealThreadCount();
    return qBound(4, ideal > 0 ? ideal : 8, throughputMode ? 8 : 16);
}

bool hardwareDecodeDisabledByEnv()
{
    const QByteArray value = qgetenv("QTSCRCPY_VIDEO_HWDEC").trimmed().toLower();
    return value == "0" || value == "false" || value == "off" || value == "soft" || value == "software";
}

bool hardwareDecodeRequestedByEnv()
{
    const QByteArray value = qgetenv("QTSCRCPY_VIDEO_HWDEC").trimmed().toLower();
    return !value.isEmpty() && !hardwareDecodeDisabledByEnv();
}

bool hardwareZeroCopyRequestedByEnv()
{
    const QByteArray value = qgetenv("QTSCRCPY_VIDEO_HWDEC_ZERO_COPY").trimmed().toLower();
    return value == "1" || value == "true" || value == "on" || value == "yes";
}

bool hardwareDecodeDeviceAllowed(const char *name)
{
    const QByteArray value = qgetenv("QTSCRCPY_VIDEO_HWDEC").trimmed().toLower();
    if (value == "1" || value == "true" || value == "on" || value == "auto") {
        return true;
    }
    return value == QByteArray(name);
}

#ifdef Q_OS_WIN
bool d3d11DecoderShaderResourceRequestedByEnv()
{
    const QByteArray value = qgetenv("QTSCRCPY_VIDEO_D3D11_DECODER_SRV").trimmed().toLower();
    return value == "1" || value == "true" || value == "on" || value == "yes";
}
#endif

qint64 framePtsUs(const AVFrame *frame)
{
    if (!frame || frame->pts == AV_NOPTS_VALUE) {
        return -1;
    }
    return static_cast<qint64>(frame->pts);
}

qint64 steadyNowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

Decoder::Decoder(std::function<void(int, int, uint8_t*, uint8_t*, uint8_t*, int, int, int, qint64)> onFrame,
                 std::function<void(const qsc::GpuVideoFrame &)> onGpuFrame,
                 QObject *parent)
    : QObject(parent)
    , m_vb(new VideoBuffer())
    , m_onFrame(onFrame)
    , m_onGpuFrame(onGpuFrame)
{
    m_vb->init();
    m_decodeStatsClock.start();
    m_newFrameStatsClock.start();
    connect(this, &Decoder::newFrame, this, &Decoder::onNewFrame, Qt::QueuedConnection);
    connect(m_vb, &VideoBuffer::updateFPS, this, &Decoder::updateFPS);
}

Decoder::~Decoder()
{
    clearHardwareDecoder();
    m_vb->deInit();
    delete m_vb;
}

bool Decoder::open()
{
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!codec) {
        qCritical("H.264 decoder not found");
        return false;
    }

    m_codecCtx = avcodec_alloc_context3(codec);
    if (!m_codecCtx) {
        qCritical("Could not allocate decoder context");
        return false;
    }

    initHardwareDecoder(codec);
    configureCodecContext();

    if (avcodec_open2(m_codecCtx, codec, NULL) < 0) {
        if (m_hwDecodeActive) {
            qWarning("Could not open H.264 hardware decoder, falling back to software");
            clearHardwareDecoder();
            avcodec_free_context(&m_codecCtx);
            m_codecCtx = avcodec_alloc_context3(codec);
            if (!m_codecCtx) {
                qCritical("Could not allocate decoder context");
                return false;
            }
            configureCodecContext();
        }

        if (avcodec_open2(m_codecCtx, codec, NULL) < 0) {
            qCritical("Could not open H.264 codec");
            return false;
        }
    }

    qInfo("H.264 decoder opened with %d thread(s), active_thread_type=%d, hw=%s",
          m_codecCtx->thread_count, m_codecCtx->active_thread_type,
          m_hwDecodeActive && m_hwDeviceName ? m_hwDeviceName : "soft");
    m_isCodecCtxOpen = true;
    return true;
}

void Decoder::close()
{
    if (m_vb) {
        m_vb->interrupt();
    }

    if (!m_codecCtx) {
        return;
    }
    if (m_isCodecCtxOpen) {
#if LIBAVCODEC_VERSION_MAJOR < 59
        avcodec_close(m_codecCtx);
#endif
        m_isCodecCtxOpen = false;
    }
    avcodec_free_context(&m_codecCtx);
    clearHardwareDecoder();
}

bool Decoder::push(const AVPacket *packet)
{
    if (!m_codecCtx || !m_vb) {
        return false;
    }

    QElapsedTimer decodeTimer;
    decodeTimer.start();
    int framesProduced = 0;
    AVFrame *decodingFrame = m_hwDecodeActive ? m_hwFrame : m_vb->decodingFrame();
#ifdef QTSCRCPY_LAVF_HAS_NEW_ENCODING_DECODING_API
    int ret = avcodec_send_packet(m_codecCtx, packet);
    if (ret < 0) {
        char errorbuf[255] = { 0 };
        av_strerror(ret, errorbuf, 254);
        qCritical("Could not send video packet: %s", errorbuf);
        return false;
    }

    while (decodingFrame) {
        ret = avcodec_receive_frame(m_codecCtx, decodingFrame);
        if (!ret) {
            if (m_hwDecodeActive) {
                if (m_hwZeroCopyFrames) {
                    if (!pushFrameRef(decodingFrame)) {
                        av_frame_unref(decodingFrame);
                        return false;
                    }
                    ++framesProduced;
                    av_frame_unref(decodingFrame);
                    decodingFrame = m_hwFrame;
                    continue;
                }
                if (!materializeHardwareFrame(decodingFrame)) {
                    av_frame_unref(decodingFrame);
                    return false;
                }
            }
            // Frame threading can release more than one decoded frame per packet.
            pushFrame();
            ++framesProduced;
            if (m_hwDecodeActive) {
                av_frame_unref(decodingFrame);
                av_frame_unref(m_hwTransferFrame);
            }
            decodingFrame = m_hwDecodeActive ? m_hwFrame : m_vb->decodingFrame();
            continue;
        }
        if (ret == AVERROR(EAGAIN)) {
            break;
        }

        qCritical("Could not receive video frame: %d", ret);
        return false;
    }
#else
    int gotPicture = 0;
    int len = -1;
    if (decodingFrame) {
        len = avcodec_decode_video2(m_codecCtx, decodingFrame, &gotPicture, packet);
    }
    if (len < 0) {
        qCritical("Could not decode video packet: %d", len);
        return false;
    }
    if (gotPicture) {
        pushFrame();
        ++framesProduced;
    }
#endif
    recordDecodeStats(decodeTimer.nsecsElapsed() / 1000000.0, framesProduced);
    return true;
}

bool Decoder::initHardwareDecoder(const AVCodec *codec)
{
    if (!codec || !m_codecCtx || !hardwareDecodeRequestedByEnv()) {
        return false;
    }

#ifdef Q_OS_WIN
    struct Candidate {
        const char *name;
        AVHWDeviceType type;
    };
    const Candidate candidates[] = {
        { "d3d11va", AV_HWDEVICE_TYPE_D3D11VA },
        { "dxva2", AV_HWDEVICE_TYPE_DXVA2 },
    };

    for (const Candidate &candidate : candidates) {
        if (!hardwareDecodeDeviceAllowed(candidate.name)) {
            continue;
        }

        AVPixelFormat hwPixelFormat = AV_PIX_FMT_NONE;
        for (int i = 0;; ++i) {
            const AVCodecHWConfig *config = avcodec_get_hw_config(codec, i);
            if (!config) {
                break;
            }
            if ((config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)
                    && config->device_type == candidate.type) {
                hwPixelFormat = config->pix_fmt;
                break;
            }
        }
        if (hwPixelFormat == AV_PIX_FMT_NONE) {
            continue;
        }

        AVBufferRef *deviceCtx = Q_NULLPTR;
        const int ret = av_hwdevice_ctx_create(&deviceCtx, candidate.type, Q_NULLPTR, Q_NULLPTR, 0);
        if (ret < 0 || !deviceCtx) {
            qWarning("Could not create %s hardware decoder device: %d", candidate.name, ret);
            continue;
        }

        if (candidate.type == AV_HWDEVICE_TYPE_D3D11VA && d3d11DecoderShaderResourceRequestedByEnv()) {
            AVHWDeviceContext *hwDeviceContext = reinterpret_cast<AVHWDeviceContext *>(deviceCtx->data);
            AVD3D11VADeviceContext *d3d11DeviceContext = hwDeviceContext
                ? static_cast<AVD3D11VADeviceContext *>(hwDeviceContext->hwctx)
                : Q_NULLPTR;
            if (d3d11DeviceContext) {
                d3d11DeviceContext->BindFlags |= D3D11_BIND_DECODER | D3D11_BIND_SHADER_RESOURCE;
                qInfo("D3D11VA decoder frame BindFlags include SHADER_RESOURCE for direct AI/video sampling");
            }
        }

        if (candidate.type == AV_HWDEVICE_TYPE_D3D11VA) {
            AVHWDeviceContext *hwDeviceContext = reinterpret_cast<AVHWDeviceContext *>(deviceCtx->data);
            AVD3D11VADeviceContext *d3d11DeviceContext = hwDeviceContext
                ? static_cast<AVD3D11VADeviceContext *>(hwDeviceContext->hwctx)
                : Q_NULLPTR;
            if (!d3d11DeviceContext || !d3d11DeviceContext->device) {
                qWarning("Could not access D3D11VA decoder device for execution-lock bridge");
                av_buffer_unref(&deviceCtx);
                continue;
            }
            m_hwD3D11ExecutionBridge = qsc::d3d11::createDeviceExecutionBridge(d3d11DeviceContext->device);
            if (!m_hwD3D11ExecutionBridge) {
                qWarning("Could not create D3D11VA execution-lock bridge");
                av_buffer_unref(&deviceCtx);
                continue;
            }
            d3d11DeviceContext->lock = &qsc::d3d11::lockDeviceExecutionBridge;
            d3d11DeviceContext->unlock = &qsc::d3d11::unlockDeviceExecutionBridge;
            d3d11DeviceContext->lock_ctx = m_hwD3D11ExecutionBridge;
        }

        m_hwFrame = av_frame_alloc();
        m_hwTransferFrame = av_frame_alloc();
        if (!m_hwFrame || !m_hwTransferFrame) {
            av_buffer_unref(&deviceCtx);
            clearHardwareDecoder();
            qWarning("Could not allocate hardware decoder frames");
            continue;
        }

        m_hwDeviceCtx = deviceCtx;
        m_hwPixelFormat = hwPixelFormat;
        m_hwDeviceType = candidate.type;
        m_hwDeviceName = candidate.name;
        m_hwDecodeActive = true;
        m_hwZeroCopyFrames = candidate.type == AV_HWDEVICE_TYPE_D3D11VA
            && hardwareZeroCopyRequestedByEnv()
            && static_cast<bool>(m_onGpuFrame);
        m_codecCtx->opaque = this;
        m_codecCtx->get_format = &Decoder::getFormatCallback;
        m_codecCtx->hw_device_ctx = av_buffer_ref(m_hwDeviceCtx);
        if (!m_codecCtx->hw_device_ctx) {
            clearHardwareDecoder();
            qWarning("Could not reference hardware decoder device");
            continue;
        }

        qInfo("H.264 hardware decoder selected: %s pix_fmt=%s zero_copy=%d",
              candidate.name, av_get_pix_fmt_name(m_hwPixelFormat), m_hwZeroCopyFrames ? 1 : 0);
        return true;
    }
#endif

    return false;
}

void Decoder::configureCodecContext()
{
    if (!m_codecCtx) {
        return;
    }

    m_codecCtx->flags |= AV_CODEC_FLAG_LOW_DELAY;
    m_codecCtx->flags2 |= AV_CODEC_FLAG2_FAST;
    if (m_hwDecodeActive) {
        // Hardware decoders own their own parallelism; extra FFmpeg frame threads
        // mostly add queue depth on this live path.
        m_codecCtx->thread_count = 1;
        m_codecCtx->thread_type = 0;
        return;
    }

    const int decoderThreads = videoDecoderThreadCount(m_renderExpiredFrames);
    if (m_renderExpiredFrames) {
        // Keep all frames, but skip H.264 deblocking in no-drop/high-throughput mode.
        // This trades a little block-edge quality for decode headroom.
        m_codecCtx->skip_loop_filter = AVDISCARD_ALL;
    }
    m_codecCtx->thread_count = decoderThreads;
    // No-drop playback must favor sustained throughput; frame threading adds only a few frames,
    // while falling behind creates second-level backlog.
    m_codecCtx->thread_type = decoderThreads > 1
        ? (m_renderExpiredFrames ? FF_THREAD_FRAME : FF_THREAD_SLICE)
        : 0;
}

void Decoder::clearHardwareDecoder()
{
    if (m_hwConvertCtx) {
        sws_freeContext(m_hwConvertCtx);
        m_hwConvertCtx = Q_NULLPTR;
    }
    if (m_hwFrame) {
        av_frame_free(&m_hwFrame);
    }
    if (m_hwTransferFrame) {
        av_frame_free(&m_hwTransferFrame);
    }
    if (m_hwDeviceCtx) {
        av_buffer_unref(&m_hwDeviceCtx);
    }
#if defined(Q_OS_WIN)
    if (m_hwD3D11ExecutionBridge) {
        qsc::d3d11::destroyDeviceExecutionBridge(m_hwD3D11ExecutionBridge);
        m_hwD3D11ExecutionBridge = Q_NULLPTR;
    }
#endif
    m_hwPixelFormat = AV_PIX_FMT_NONE;
    m_hwDeviceType = AV_HWDEVICE_TYPE_NONE;
    m_hwDecodeActive = false;
    m_hwZeroCopyFrames = false;
    m_hwDeviceName = Q_NULLPTR;
}

bool Decoder::materializeHardwareFrame(AVFrame *hardwareFrame)
{
    if (!hardwareFrame || !m_hwTransferFrame || !m_vb) {
        return false;
    }

    av_frame_unref(m_hwTransferFrame);
    int ret = av_hwframe_transfer_data(m_hwTransferFrame, hardwareFrame, 0);
    if (ret < 0) {
        qWarning("Could not transfer hardware decoded frame: %d", ret);
        return false;
    }
    av_frame_copy_props(m_hwTransferFrame, hardwareFrame);

    AVFrame *dstFrame = m_vb->decodingFrame();
    if (!dstFrame) {
        return false;
    }

    const AVPixelFormat transferFormat = static_cast<AVPixelFormat>(m_hwTransferFrame->format);
    if (transferFormat == AV_PIX_FMT_YUV420P || transferFormat == AV_PIX_FMT_YUVJ420P) {
        av_frame_unref(dstFrame);
        ret = av_frame_ref(dstFrame, m_hwTransferFrame);
        if (ret < 0) {
            qWarning("Could not reference transferred hardware frame: %d", ret);
            return false;
        }
        return true;
    }
    if (transferFormat == AV_PIX_FMT_NV12 || transferFormat == AV_PIX_FMT_NV21) {
        return convertNv12ToYuv420p(m_hwTransferFrame, dstFrame, transferFormat == AV_PIX_FMT_NV21);
    }

    return convertFrameToYuv420p(m_hwTransferFrame, dstFrame);
}

bool Decoder::convertNv12ToYuv420p(const AVFrame *srcFrame, AVFrame *dstFrame, bool nv21)
{
    if (!srcFrame || !dstFrame || !srcFrame->data[0] || !srcFrame->data[1]) {
        return false;
    }

    if (dstFrame->format != AV_PIX_FMT_YUV420P
            || dstFrame->width != srcFrame->width
            || dstFrame->height != srcFrame->height
            || !dstFrame->data[0]) {
        av_frame_unref(dstFrame);
        dstFrame->format = AV_PIX_FMT_YUV420P;
        dstFrame->width = srcFrame->width;
        dstFrame->height = srcFrame->height;
        const int ret = av_frame_get_buffer(dstFrame, 32);
        if (ret < 0) {
            qWarning("Could not allocate yuv420p NV12 transfer frame: %d", ret);
            return false;
        }
    }

    const int writable = av_frame_make_writable(dstFrame);
    if (writable < 0) {
        qWarning("Could not make yuv420p NV12 transfer frame writable: %d", writable);
        return false;
    }

    const int width = srcFrame->width;
    const int height = srcFrame->height;
    for (int y = 0; y < height; ++y) {
        std::memcpy(dstFrame->data[0] + y * dstFrame->linesize[0],
                    srcFrame->data[0] + y * srcFrame->linesize[0],
                    static_cast<size_t>(width));
    }

    const int chromaWidth = (width + 1) / 2;
    const int chromaHeight = (height + 1) / 2;
    const int uIndex = nv21 ? 1 : 0;
    const int vIndex = nv21 ? 0 : 1;
    for (int y = 0; y < chromaHeight; ++y) {
        const uint8_t *srcUv = srcFrame->data[1] + y * srcFrame->linesize[1];
        uint8_t *dstU = dstFrame->data[1] + y * dstFrame->linesize[1];
        uint8_t *dstV = dstFrame->data[2] + y * dstFrame->linesize[2];
        for (int x = 0; x < chromaWidth; ++x) {
            dstU[x] = srcUv[x * 2 + uIndex];
            dstV[x] = srcUv[x * 2 + vIndex];
        }
    }

    av_frame_copy_props(dstFrame, srcFrame);
    return true;
}

bool Decoder::convertFrameToYuv420p(const AVFrame *srcFrame, AVFrame *dstFrame)
{
    if (!srcFrame || !dstFrame) {
        return false;
    }

    const AVPixelFormat srcFormat = static_cast<AVPixelFormat>(srcFrame->format);
    m_hwConvertCtx = sws_getCachedContext(m_hwConvertCtx,
                                          srcFrame->width,
                                          srcFrame->height,
                                          srcFormat,
                                          srcFrame->width,
                                          srcFrame->height,
                                          AV_PIX_FMT_YUV420P,
                                          SWS_FAST_BILINEAR,
                                          Q_NULLPTR,
                                          Q_NULLPTR,
                                          Q_NULLPTR);
    if (!m_hwConvertCtx) {
        qWarning("Could not create hardware frame conversion context: %s -> yuv420p",
                 av_get_pix_fmt_name(srcFormat));
        return false;
    }

    if (dstFrame->format != AV_PIX_FMT_YUV420P
            || dstFrame->width != srcFrame->width
            || dstFrame->height != srcFrame->height
            || !dstFrame->data[0]) {
        av_frame_unref(dstFrame);
        dstFrame->format = AV_PIX_FMT_YUV420P;
        dstFrame->width = srcFrame->width;
        dstFrame->height = srcFrame->height;
        const int ret = av_frame_get_buffer(dstFrame, 32);
        if (ret < 0) {
            qWarning("Could not allocate yuv420p hardware transfer frame: %d", ret);
            return false;
        }
    }

    const int writable = av_frame_make_writable(dstFrame);
    if (writable < 0) {
        qWarning("Could not make yuv420p hardware transfer frame writable: %d", writable);
        return false;
    }

    const int scaled = sws_scale(m_hwConvertCtx,
                                 static_cast<const uint8_t *const *>(srcFrame->data),
                                 srcFrame->linesize,
                                 0,
                                 srcFrame->height,
                                 dstFrame->data,
                                 dstFrame->linesize);
    if (scaled <= 0) {
        qWarning("Could not convert hardware frame to yuv420p");
        return false;
    }
    av_frame_copy_props(dstFrame, srcFrame);
    return true;
}

AVPixelFormat Decoder::getFormatCallback(AVCodecContext *ctx, const AVPixelFormat *pixFmts)
{
    Decoder *decoder = ctx ? static_cast<Decoder *>(ctx->opaque) : Q_NULLPTR;
    if (decoder) {
        for (const AVPixelFormat *p = pixFmts; p && *p != AV_PIX_FMT_NONE; ++p) {
            if (*p == decoder->m_hwPixelFormat) {
                return *p;
            }
        }
        qWarning("Requested hardware pixel format %s was not offered by decoder",
                 av_get_pix_fmt_name(decoder->m_hwPixelFormat));
    }

    return avcodec_default_get_format(ctx, pixFmts);
}

void Decoder::peekFrame(std::function<void(int width, int height, uint8_t* dataRGB32)> onFrame)
{
    if (!m_vb) {
        return;
    }
    m_vb->peekRenderedFrame(onFrame);
}

void Decoder::setRenderExpiredFrames(bool renderExpiredFrames)
{
    m_renderExpiredFrames = renderExpiredFrames;
    if (m_vb) {
        m_vb->setRenderExpiredFrames(renderExpiredFrames);
    }
}

void Decoder::setStreamRole(const QString &streamRole)
{
    const QString trimmed = streamRole.trimmed();
    m_streamRole = trimmed.isEmpty() ? QStringLiteral("ui-video") : trimmed;
}

void Decoder::pushFrame()
{
    if (!m_vb) {
        return;
    }
    bool previousFrameSkipped = true;
    m_vb->offerDecodedFrame(previousFrameSkipped);
    const int pendingFrames = m_vb->pendingFrameCount();
    {
        QMutexLocker locker(&m_decodeStatsMutex);
        ++m_decodeStatsFrameOffers;
        if (previousFrameSkipped) {
            ++m_decodeStatsSkippedOffers;
        }
        m_decodeStatsPendingMax = qMax<qint64>(m_decodeStatsPendingMax, pendingFrames);
    }
    if (previousFrameSkipped) {
        // the previous newFrame will consume this frame
        return;
    }
    notifyNewFrameReady();
}

bool Decoder::pushFrameRef(const AVFrame *frame)
{
    if (!m_vb || !frame) {
        return false;
    }
    bool previousFrameSkipped = true;
    if (!m_vb->offerFrameRef(frame, previousFrameSkipped)) {
        return false;
    }
    const int pendingFrames = m_vb->pendingFrameCount();
    {
        QMutexLocker locker(&m_decodeStatsMutex);
        ++m_decodeStatsFrameOffers;
        if (previousFrameSkipped) {
            ++m_decodeStatsSkippedOffers;
        }
        m_decodeStatsPendingMax = qMax<qint64>(m_decodeStatsPendingMax, pendingFrames);
    }
    if (previousFrameSkipped) {
        return true;
    }
    notifyNewFrameReady();
    return true;
}

qsc::VideoFrameLease Decoder::createFrameLease(const AVFrame *frame) const
{
    if (!frame) {
        return qsc::VideoFrameLease();
    }

    AVFrame *leasedFrame = av_frame_alloc();
    if (!leasedFrame) {
        return qsc::VideoFrameLease();
    }

    const int refResult = av_frame_ref(leasedFrame, frame);
    if (refResult < 0) {
        av_frame_free(&leasedFrame);
        qWarning("Could not create video frame lease: %d", refResult);
        return qsc::VideoFrameLease();
    }

    return qsc::VideoFrameLease(std::shared_ptr<void>(leasedFrame, [](void *value) {
        AVFrame *ownedFrame = static_cast<AVFrame *>(value);
        av_frame_free(&ownedFrame);
    }));
}

qsc::GpuVideoFrame Decoder::createGpuFrame(const AVFrame *frame)
{
    qsc::GpuVideoFrame gpuFrame;
    if (!m_onGpuFrame || !frame || !m_hwDecodeActive || !m_hwZeroCopyFrames) {
        return gpuFrame;
    }
    if (m_hwDeviceType != AV_HWDEVICE_TYPE_D3D11VA || static_cast<AVPixelFormat>(frame->format) != m_hwPixelFormat) {
        return gpuFrame;
    }

    qsc::VideoFrameLease lease = createFrameLease(frame);
    if (!lease.isValid()) {
        qWarning("Dropped GPU video frame because no safe frame lease could be created");
        return gpuFrame;
    }

    gpuFrame.memoryType = qsc::VideoFrameMemoryType::D3D11Texture2D;
    gpuFrame.size = QSize(frame->width, frame->height);
    gpuFrame.texture = frame->data[0];
    gpuFrame.arraySlice = static_cast<quint32>(reinterpret_cast<quintptr>(frame->data[1]));
    gpuFrame.frameId = ++m_gpuFrameId;
    gpuFrame.framePtsUs = framePtsUs(frame);
    gpuFrame.lease = lease;
    return gpuFrame;
}

void Decoder::recordNewFrameEmit()
{
    QMutexLocker locker(&m_decodeStatsMutex);
    ++m_decodeStatsNewFrameEmits;
    m_lastNewFrameEmitNs = steadyNowNs();
}

bool Decoder::canConsumeLatestFrameInline() const
{
    if (m_renderExpiredFrames) {
        return false;
    }
    if (QThread::currentThread() == thread()) {
        return true;
    }

    // Hardware zero-copy frames can be leased before UI delivery. This lets the
    // demux/decode thread mark the latest VideoBuffer slot consumed immediately
    // while Device coalesces delivery to UI-thread observers.
    return m_hwDecodeActive && m_hwZeroCopyFrames && m_onGpuFrame;
}

void Decoder::notifyNewFrameReady()
{
    recordNewFrameEmit();

    // In latest-frame mode, consume the accepted frame before later packets can
    // overwrite the VideoBuffer slot. Cross-thread GPU frames are safe because
    // createGpuFrame() creates a VideoFrameLease before observer delivery.
    if (canConsumeLatestFrameInline()) {
        onNewFrame();
        return;
    }

    emit newFrame();
}

void Decoder::recordDecodeStats(double elapsedMs, int framesProduced)
{
    const int pendingFrames = m_vb ? m_vb->pendingFrameCount() : 0;
    const QString hwMode = QStringLiteral("%1%2")
                               .arg(m_hwDecodeActive && m_hwDeviceName ? m_hwDeviceName : "soft")
                               .arg(m_hwZeroCopyFrames ? QStringLiteral("/zc") : QString());

    QString line;
    {
        QMutexLocker locker(&m_decodeStatsMutex);
        if (!m_decodeStatsClock.isValid()) {
            m_decodeStatsClock.start();
        }

        ++m_decodeStatsPackets;
        m_decodeStatsFrames += framesProduced;
        m_decodeStatsTotalMs += elapsedMs;
        m_decodeStatsMaxMs = qMax(m_decodeStatsMaxMs, elapsedMs);
        m_decodeStatsPendingMax = qMax<qint64>(m_decodeStatsPendingMax, pendingFrames);

        if (m_decodeStatsClock.elapsed() < 1000) {
            return;
        }

        const double avgMs = m_decodeStatsPackets > 0 ? m_decodeStatsTotalMs / m_decodeStatsPackets : 0.0;
        const double queueDelayAvgMs = m_decodeStatsQueueDelaySamples > 0
            ? m_decodeStatsQueueDelayTotalMs / m_decodeStatsQueueDelaySamples
            : 0.0;
        const double onNewFrameCostAvgMs = m_decodeStatsOnNewFrameCostSamples > 0
            ? m_decodeStatsOnNewFrameCostTotalMs / m_decodeStatsOnNewFrameCostSamples
            : 0.0;
        const qint64 pendingMax = qMax<qint64>(m_decodeStatsPendingMax, pendingFrames);
        line = QStringLiteral("client decode role=%1 packets=%2 frames=%3 avg_ms=%4 max_ms=%5 renderExpired=%6 hw=%7 queue=%8 offers=%9 skippedOffers=%10 emits=%11 onNewFrame=%12 onNewFrameGapMaxMs=%13 queueMax=%14 newFrameQueueAvgMs=%15 newFrameQueueMaxMs=%16 onNewFrameCostAvgMs=%17 onNewFrameCostMaxMs=%18")
                   .arg(m_streamRole)
                   .arg(m_decodeStatsPackets)
                   .arg(m_decodeStatsFrames)
                   .arg(avgMs, 0, 'f', 2)
                   .arg(m_decodeStatsMaxMs, 0, 'f', 2)
                   .arg(m_renderExpiredFrames ? 1 : 0)
                   .arg(hwMode)
                   .arg(pendingFrames)
                   .arg(m_decodeStatsFrameOffers)
                   .arg(m_decodeStatsSkippedOffers)
                   .arg(m_decodeStatsNewFrameEmits)
                   .arg(m_decodeStatsOnNewFrame)
                   .arg(m_decodeStatsOnNewFrameGapMaxMs, 0, 'f', 2)
                   .arg(pendingMax)
                   .arg(queueDelayAvgMs, 0, 'f', 2)
                   .arg(m_decodeStatsQueueDelayMaxMs, 0, 'f', 2)
                   .arg(onNewFrameCostAvgMs, 0, 'f', 2)
                   .arg(m_decodeStatsOnNewFrameCostMaxMs, 0, 'f', 2);

        m_decodeStatsClock.restart();
        m_decodeStatsPackets = 0;
        m_decodeStatsFrames = 0;
        m_decodeStatsFrameOffers = 0;
        m_decodeStatsSkippedOffers = 0;
        m_decodeStatsNewFrameEmits = 0;
        m_decodeStatsOnNewFrame = 0;
        m_decodeStatsPendingMax = 0;
        m_decodeStatsTotalMs = 0.0;
        m_decodeStatsMaxMs = 0.0;
        m_decodeStatsOnNewFrameGapMaxMs = 0.0;
        m_decodeStatsQueueDelaySamples = 0;
        m_decodeStatsQueueDelayTotalMs = 0.0;
        m_decodeStatsQueueDelayMaxMs = 0.0;
        m_decodeStatsOnNewFrameCostSamples = 0;
        m_decodeStatsOnNewFrameCostTotalMs = 0.0;
        m_decodeStatsOnNewFrameCostMaxMs = 0.0;
    }

    qInfo().noquote() << line;
    appendVideoLatencyLog(line);
}

void Decoder::onNewFrame()
{
    if (!m_onFrame) {
        return;
    }

    const qint64 handlerStartNs = steadyNowNs();
    qint64 emitNs = 0;
    {
        QMutexLocker locker(&m_decodeStatsMutex);
        emitNs = m_lastNewFrameEmitNs;
        if (!m_newFrameStatsClock.isValid()) {
            m_newFrameStatsClock.start();
        }
        const qint64 nowMs = m_newFrameStatsClock.elapsed();
        if (m_lastOnNewFrameMs >= 0) {
            m_decodeStatsOnNewFrameGapMaxMs =
                qMax(m_decodeStatsOnNewFrameGapMaxMs, static_cast<double>(nowMs - m_lastOnNewFrameMs));
        }
        m_lastOnNewFrameMs = nowMs;
        ++m_decodeStatsOnNewFrame;
    }

    qsc::GpuVideoFrame gpuFrame;
    qsc::VideoFrameLease cpuFrameLease;
    const AVFrame *cpuFrame = nullptr;
    m_vb->lock();
    const AVFrame *frame = m_vb->consumeRenderedFrame();
    if (m_hwZeroCopyFrames && static_cast<AVPixelFormat>(frame->format) == m_hwPixelFormat) {
        gpuFrame = createGpuFrame(frame);
    } else {
        cpuFrameLease = createFrameLease(frame);
        cpuFrame = cpuFrameLease.get<AVFrame>();
        if (!cpuFrame) {
            qWarning("Dropped CPU video frame because no safe frame lease could be created");
        }
    }
    const bool hasMoreFrames = m_vb->completeRenderedFrame();
    m_vb->unLock();
    if (gpuFrame.isValid() && m_onGpuFrame) {
        m_onGpuFrame(gpuFrame);
    } else if (cpuFrame && m_onFrame) {
        m_onFrame(cpuFrame->width, cpuFrame->height, cpuFrame->data[0], cpuFrame->data[1], cpuFrame->data[2],
                  cpuFrame->linesize[0], cpuFrame->linesize[1], cpuFrame->linesize[2], framePtsUs(cpuFrame));
    }
    if (hasMoreFrames) {
        recordNewFrameEmit();
        emit newFrame();
    }

    const double handlerCostMs = static_cast<double>(steadyNowNs() - handlerStartNs) / 1000000.0;
    const double queueDelayMs = emitNs > 0 && handlerStartNs >= emitNs
        ? static_cast<double>(handlerStartNs - emitNs) / 1000000.0
        : 0.0;
    {
        QMutexLocker locker(&m_decodeStatsMutex);
        ++m_decodeStatsQueueDelaySamples;
        m_decodeStatsQueueDelayTotalMs += queueDelayMs;
        m_decodeStatsQueueDelayMaxMs = qMax(m_decodeStatsQueueDelayMaxMs, queueDelayMs);
        ++m_decodeStatsOnNewFrameCostSamples;
        m_decodeStatsOnNewFrameCostTotalMs += handlerCostMs;
        m_decodeStatsOnNewFrameCostMaxMs = qMax(m_decodeStatsOnNewFrameCostMaxMs, handlerCostMs);
    }
}
