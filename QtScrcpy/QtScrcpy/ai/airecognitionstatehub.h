#ifndef AIRECOGNITIONSTATEHUB_H
#define AIRECOGNITIONSTATEHUB_H

#include <QObject>
#include <QMutex>

#include <functional>

#include "aidetectiontypes.h"

class AiRecognitionStateHub : public QObject
{
public:
    using ControlStateSink = std::function<AiControlSemanticPacket(const AiControlSemanticPacket &)>;
    using LegacyControlStateSink = std::function<AiOverlayState(const AiOverlayState &)>;
    using DisplayStateSink = std::function<void(const AiControlSemanticPacket &)>;
    using LegacyDisplayStateSink = std::function<void(const AiOverlayState &)>;

    explicit AiRecognitionStateHub(QObject *parent = nullptr);

    void setControlStateSink(ControlStateSink sink);
    void setControlStateSink(LegacyControlStateSink sink);
    void setDisplayStateSink(DisplayStateSink sink);
    void setDisplayStateSink(LegacyDisplayStateSink sink);

    void setRecognitionState(const AiControlSemanticPacket &packet);
    void setRecognitionState(const AiOverlayState &state);
    void clear();

    const AiControlSemanticPacket &lastRecognitionPacket() const;
    const AiControlSemanticPacket &lastDisplayPacket() const;
    const AiOverlayState &lastRecognitionState() const;
    const AiOverlayState &lastDisplayState() const;

private:
    void drainPendingRecognitionState();

private:
    ControlStateSink m_controlStateSink;
    DisplayStateSink m_displayStateSink;
    AiControlSemanticPacket m_lastRecognitionPacket;
    AiControlSemanticPacket m_lastDisplayPacket;
    QMutex m_pendingStateMutex;
    AiControlSemanticPacket m_pendingRecognitionPacket;
    bool m_recognitionStateQueued = false;
    bool m_hasPendingRecognitionState = false;
};

#endif // AIRECOGNITIONSTATEHUB_H
