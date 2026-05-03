#include "airecognitionstatehub.h"

#include <QMetaObject>
#include <QMutexLocker>
#include <QThread>

#include <utility>

AiRecognitionStateHub::AiRecognitionStateHub(QObject *parent)
    : QObject(parent)
{
}

void AiRecognitionStateHub::setControlStateSink(ControlStateSink sink)
{
    m_controlStateSink = std::move(sink);
}

void AiRecognitionStateHub::setControlStateSink(LegacyControlStateSink sink)
{
    if (!sink) {
        m_controlStateSink = ControlStateSink();
        return;
    }
    m_controlStateSink = [sink = std::move(sink)](const AiControlSemanticPacket &packet) {
        AiControlSemanticPacket result = packet;
        result.overlayState = sink(packet.overlayState);
        return result;
    };
}

void AiRecognitionStateHub::setDisplayStateSink(DisplayStateSink sink)
{
    m_displayStateSink = std::move(sink);
}

void AiRecognitionStateHub::setDisplayStateSink(LegacyDisplayStateSink sink)
{
    if (!sink) {
        m_displayStateSink = DisplayStateSink();
        return;
    }
    m_displayStateSink = [sink = std::move(sink)](const AiControlSemanticPacket &packet) {
        sink(packet.overlayState);
    };
}

void AiRecognitionStateHub::setRecognitionState(const AiControlSemanticPacket &packet)
{
    if (thread() != QThread::currentThread()) {
        bool shouldPost = false;
        {
            QMutexLocker locker(&m_pendingStateMutex);
            m_pendingRecognitionPacket = packet;
            m_hasPendingRecognitionState = true;
            if (!m_recognitionStateQueued) {
                m_recognitionStateQueued = true;
                shouldPost = true;
            }
        }
        if (shouldPost) {
            QMetaObject::invokeMethod(this, [this]() {
                drainPendingRecognitionState();
            }, Qt::QueuedConnection);
        }
        return;
    }
    m_lastRecognitionPacket = packet;
    m_lastDisplayPacket = m_controlStateSink ? m_controlStateSink(packet) : packet;
    if (m_displayStateSink) {
        m_displayStateSink(m_lastDisplayPacket);
    }
}

void AiRecognitionStateHub::setRecognitionState(const AiOverlayState &state)
{
    AiControlSemanticPacket packet;
    packet.overlayState = state;
    packet.controlContext.controlFrameSize = state.frameSize;
    setRecognitionState(packet);
}

void AiRecognitionStateHub::drainPendingRecognitionState()
{
    AiControlSemanticPacket packet;
    {
        QMutexLocker locker(&m_pendingStateMutex);
        if (!m_hasPendingRecognitionState) {
            m_recognitionStateQueued = false;
            return;
        }
        packet = m_pendingRecognitionPacket;
        m_pendingRecognitionPacket = AiControlSemanticPacket();
        m_hasPendingRecognitionState = false;
        m_recognitionStateQueued = false;
    }
    setRecognitionState(packet);
}

void AiRecognitionStateHub::clear()
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this]() {
            clear();
        }, Qt::BlockingQueuedConnection);
        return;
    }
    {
        QMutexLocker locker(&m_pendingStateMutex);
        m_pendingRecognitionPacket = AiControlSemanticPacket();
        m_hasPendingRecognitionState = false;
        m_recognitionStateQueued = false;
    }
    m_lastRecognitionPacket = AiControlSemanticPacket();
    m_lastDisplayPacket = AiControlSemanticPacket();
}

const AiControlSemanticPacket &AiRecognitionStateHub::lastRecognitionPacket() const
{
    Q_ASSERT(thread() == QThread::currentThread());
    return m_lastRecognitionPacket;
}

const AiControlSemanticPacket &AiRecognitionStateHub::lastDisplayPacket() const
{
    Q_ASSERT(thread() == QThread::currentThread());
    return m_lastDisplayPacket;
}

const AiOverlayState &AiRecognitionStateHub::lastRecognitionState() const
{
    return lastRecognitionPacket().overlayState;
}

const AiOverlayState &AiRecognitionStateHub::lastDisplayState() const
{
    return lastDisplayPacket().overlayState;
}
