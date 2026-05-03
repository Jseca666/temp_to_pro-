#ifndef STREAM_H
#define STREAM_H

#include <QPointer>
#include <QSize>
#include <QString>
#include <QThread>

extern "C"
{
#include "libavcodec/avcodec.h"
#include "libavformat/avformat.h"
}

class VideoSocket;
class Demuxer : public QThread
{
    Q_OBJECT
public:
    Demuxer(QObject *parent = Q_NULLPTR);
    virtual ~Demuxer();

public:
    static bool init();
    static void deInit();

    void installVideoSocket(VideoSocket* videoSocket);
    void setFrameSize(const QSize &frameSize);
    void setStreamRole(const QString &streamRole);
    bool startDecode();
    void stopDecode();

signals:
    void onStreamStop();
    void getFrame(AVPacket* packet);
    void getConfigFrame(AVPacket* packet);

protected:
    void run();
    bool recvPacket(AVPacket *packet);
    bool pushPacket(AVPacket *packet);
    bool processConfigPacket(AVPacket *packet);
    bool parse(AVPacket *packet);
    bool processFrame(AVPacket *packet);
    qint32 recvData(quint8 *buf, qint32 bufSize);
    void recordVideoPacketStats(quint32 len, qint64 backlogBytes);
    void flushVideoPacketStats();

private:
    QPointer<VideoSocket> m_videoSocket;
    QSize m_frameSize;
    QString m_streamRole = QStringLiteral("ui-video");

    AVCodecContext *m_codecCtx = Q_NULLPTR;
    AVCodecParserContext *m_parser = Q_NULLPTR;
    // successive packets may need to be concatenated, until a non-config
    // packet is available
    AVPacket* m_pending = Q_NULLPTR;
    qint64 m_statsStartMs = 0;
    quint32 m_statsPackets = 0;
    quint64 m_statsBytes = 0;
    qint64 m_statsMaxBacklogBytes = 0;
};

#endif // STREAM_H
