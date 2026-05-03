#include "videobuffer.h"
#include "avframeconvert.h"
#include <QMutexLocker>
extern "C"
{
#include "libavformat/avformat.h"
#include "libavutil/avutil.h"
#include "libavutil/imgutils.h"
}

VideoBuffer::VideoBuffer(QObject *parent) : QObject(parent) {
    connect(&m_fpsCounter, &FpsCounter::updateFPS, this, &VideoBuffer::updateFPS);
}

VideoBuffer::~VideoBuffer() {}

bool VideoBuffer::init()
{
    m_decodingFrame = av_frame_alloc();
    if (!m_decodingFrame) {
        goto error;
    }

    m_renderingframe = av_frame_alloc();
    if (!m_renderingframe) {
        goto error;
    }
    m_snapshotFrame = av_frame_alloc();
    if (!m_snapshotFrame) {
        goto error;
    }

    // there is initially no rendering frame, so consider it has already been
    // consumed
    m_renderingFrameConsumed = true;

    m_fpsCounter.start();
    return true;

error:
    deInit();
    return false;
}

void VideoBuffer::deInit()
{
    while (!m_readyFrames.isEmpty()) {
        AVFrame *frame = m_readyFrames.dequeue();
        av_frame_free(&frame);
    }
    while (!m_reusableFrames.isEmpty()) {
        AVFrame *frame = m_reusableFrames.dequeue();
        av_frame_free(&frame);
    }
    if (m_decodingFrame) {
        av_frame_free(&m_decodingFrame);
        m_decodingFrame = Q_NULLPTR;
    }
    if (m_renderingframe) {
        av_frame_free(&m_renderingframe);
        m_renderingframe = Q_NULLPTR;
    }
    if (m_snapshotFrame) {
        av_frame_free(&m_snapshotFrame);
        m_snapshotFrame = Q_NULLPTR;
    }
    m_fpsCounter.stop();
}

void VideoBuffer::lock()
{
    m_mutex.lock();
}

void VideoBuffer::unLock()
{
    m_mutex.unlock();
}

void VideoBuffer::setRenderExpiredFrames(bool renderExpiredFrames)
{
    m_renderExpiredFrames = renderExpiredFrames;
}

AVFrame *VideoBuffer::decodingFrame()
{
    return m_decodingFrame;
}

bool VideoBuffer::offerFrameRef(const AVFrame *frame, bool &previousFrameSkipped)
{
    if (!frame) {
        return false;
    }

    AVFrame *storedFrame = takeReusableFrame();
    if (!storedFrame) {
        storedFrame = av_frame_alloc();
    }
    if (!storedFrame) {
        return false;
    }

    av_frame_unref(storedFrame);
    const int refResult = av_frame_ref(storedFrame, frame);
    if (refResult < 0) {
        av_frame_free(&storedFrame);
        return false;
    }

    m_mutex.lock();
    if (m_renderExpiredFrames) {
        const bool shouldWakeRenderer = m_renderingFrameConsumed && m_readyFrames.isEmpty();
        m_readyFrames.enqueue(storedFrame);
        previousFrameSkipped = !shouldWakeRenderer;
        m_mutex.unlock();
        return true;
    }

    previousFrameSkipped = !m_renderingFrameConsumed;
    if (previousFrameSkipped && m_fpsCounter.isStarted()) {
        m_fpsCounter.addSkippedFrame();
    }
    if (m_renderingframe) {
        av_frame_unref(m_renderingframe);
        m_reusableFrames.enqueue(m_renderingframe);
    }
    m_renderingframe = storedFrame;
    m_renderingFrameConsumed = false;
    m_mutex.unlock();
    return true;
}

void VideoBuffer::offerDecodedFrame(bool &previousFrameSkipped)
{
    m_mutex.lock();

    if (m_renderExpiredFrames) {
        const bool shouldWakeRenderer = m_renderingFrameConsumed && m_readyFrames.isEmpty();
        m_readyFrames.enqueue(m_decodingFrame);
        m_decodingFrame = takeReusableFrame();
        if (!m_decodingFrame) {
            m_decodingFrame = av_frame_alloc();
        }
        previousFrameSkipped = !shouldWakeRenderer;
        m_mutex.unlock();
        return;
    } else {
        if (m_fpsCounter.isStarted() && !m_renderingFrameConsumed) {
            m_fpsCounter.addSkippedFrame();
        }
    }

    swap();
    previousFrameSkipped = !m_renderingFrameConsumed;
    m_renderingFrameConsumed = false;
    m_mutex.unlock();
}

const AVFrame *VideoBuffer::consumeRenderedFrame()
{
    if (m_renderExpiredFrames) {
        Q_ASSERT(!m_readyFrames.isEmpty());
        if (m_renderingframe && m_renderingFrameConsumed) {
            av_frame_unref(m_renderingframe);
            m_reusableFrames.enqueue(m_renderingframe);
            m_renderingframe = Q_NULLPTR;
        }
        m_renderingframe = m_readyFrames.dequeue();
        m_renderingFrameConsumed = false;
        if (m_fpsCounter.isStarted()) {
            m_fpsCounter.addRenderedFrame();
        }
        return m_renderingframe;
    }

    Q_ASSERT(!m_renderingFrameConsumed);
    m_renderingFrameConsumed = true;
    if (m_fpsCounter.isStarted()) {
        m_fpsCounter.addRenderedFrame();
    }
    if (m_renderExpiredFrames) {
        // if m_renderExpiredFrames is enable, then notify the decoder the current frame is
        // consumed, so that it may push a new one
        m_renderingFrameConsumedCond.wakeOne();
    }
    return m_renderingframe;
}

bool VideoBuffer::completeRenderedFrame()
{
    if (!m_renderExpiredFrames) {
        return false;
    }
    if (m_renderingframe) {
        if (m_snapshotFrame) {
            av_frame_unref(m_snapshotFrame);
            av_frame_ref(m_snapshotFrame, m_renderingframe);
        }
        av_frame_unref(m_renderingframe);
        m_reusableFrames.enqueue(m_renderingframe);
        m_renderingframe = Q_NULLPTR;
    }
    m_renderingFrameConsumed = true;
    m_renderingFrameConsumedCond.wakeOne();
    return !m_readyFrames.isEmpty();
}

int VideoBuffer::pendingFrameCount()
{
    m_mutex.lock();
    int count = m_readyFrames.size();
    if (m_renderExpiredFrames && m_renderingframe && !m_renderingFrameConsumed) {
        ++count;
    }
    m_mutex.unlock();
    return count;
}

void VideoBuffer::peekRenderedFrame(std::function<void(int width, int height, uint8_t* dataRGB32)> onFrame)
{
    if (!onFrame) {
        return;
    }

    QMutexLocker locker(&m_mutex);
    auto frame = (m_renderExpiredFrames && m_snapshotFrame && m_snapshotFrame->data[0])
            ? m_snapshotFrame
            : m_renderingframe;
    if (!frame || !frame->data[0]) {
        return;
    }
    int width = frame->width;
    int height = frame->height;
    int linesize = frame->linesize[0];

    // create buffer
    uint8_t* rgbBuffer = new uint8_t[linesize * height * 4];
    AVFrame *rgbFrame = av_frame_alloc();
    if (!rgbFrame) {
        delete [] rgbBuffer;
        return;
    }

    // bind buffer to AVFrame
    av_image_fill_arrays(rgbFrame->data, rgbFrame->linesize, rgbBuffer, AV_PIX_FMT_RGB32, width, height, 4);

    // convert
    AVFrameConvert convert;
    convert.setSrcFrameInfo(width, height, AV_PIX_FMT_YUV420P);
    convert.setDstFrameInfo(width, height, AV_PIX_FMT_RGB32);
    bool ret = false;
    ret = convert.init();
    if (!ret) {
        delete [] rgbBuffer;
        av_free(rgbFrame);
        return;
    }
    ret = convert.convert(frame, rgbFrame);
    if (!ret) {
        delete [] rgbBuffer;
        av_free(rgbFrame);
        return;
    }
    convert.deInit();
    av_free(rgbFrame);
    locker.unlock();

    onFrame(width, height, rgbBuffer);
    delete [] rgbBuffer;
}

void VideoBuffer::interrupt()
{
    if (m_renderExpiredFrames) {
        m_mutex.lock();
        m_interrupted = true;
        m_mutex.unlock();
        // wake up blocking wait
        m_renderingFrameConsumedCond.wakeOne();
    }
}

void VideoBuffer::swap()
{
    AVFrame *tmp = m_decodingFrame;
    m_decodingFrame = m_renderingframe;
    m_renderingframe = tmp;
}

AVFrame *VideoBuffer::takeReusableFrame()
{
    while (!m_reusableFrames.isEmpty()) {
        AVFrame *frame = m_reusableFrames.dequeue();
        if (frame) {
            return frame;
        }
    }
    return Q_NULLPTR;
}
