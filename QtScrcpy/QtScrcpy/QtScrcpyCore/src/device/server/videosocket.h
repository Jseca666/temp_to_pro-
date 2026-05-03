#ifndef VIDEOSOCKET_H
#define VIDEOSOCKET_H

#include <QTcpSocket>
#include <QString>

class VideoSocket : public QTcpSocket
{
    Q_OBJECT
public:
    explicit VideoSocket(QObject *parent = nullptr);
    virtual ~VideoSocket();

    void configureLowLatency();
    qint32 subThreadRecvData(quint8 *buf, qint32 bufSize, const QString &streamRole = QString());
};

#endif // VIDEOSOCKET_H
