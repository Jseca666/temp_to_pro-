#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QTextStream>
#include <QThread>

#include "diagnosticsloggate.h"
#include "videosocket.h"
#include "../../../../diagnostics/asyncboundedlogwriter.h"

namespace {

void appendVideoSocketStallLog(const QString &line)
{
    if (!qsc::diagnostics::systemLogEnabled()) {
        return;
    }
    qsc::diagnostics::enqueueLine(QCoreApplication::applicationDirPath() + QStringLiteral("/video_latency_live.log"),
                                  QDateTime::currentDateTime().toString(Qt::ISODateWithMs) + QLatin1Char(' ') + line);
}

} // namespace

VideoSocket::VideoSocket(QObject *parent) : QTcpSocket(parent)
{
}

VideoSocket::~VideoSocket()
{
}

void VideoSocket::configureLowLatency()
{
    static constexpr int LIVE_VIDEO_SOCKET_BUFFER_SIZE = 64 * 1024 * 1024;

    setReadBufferSize(0);
    setSocketOption(QAbstractSocket::LowDelayOption, 1);
    setSocketOption(QAbstractSocket::ReceiveBufferSizeSocketOption, LIVE_VIDEO_SOCKET_BUFFER_SIZE);
    setSocketOption(QAbstractSocket::SendBufferSizeSocketOption, LIVE_VIDEO_SOCKET_BUFFER_SIZE);
}

qint32 VideoSocket::subThreadRecvData(quint8 *buf, qint32 bufSize, const QString &streamRole)
{
    if (!buf || bufSize <= 0) {
        return 0;
    }
    // this function cant call in main thread
    Q_ASSERT(QCoreApplication::instance()->thread() != QThread::currentThread());

    qint32 total = 0;
    QElapsedTimer noByteTimer;
    noByteTimer.start();
    qint64 lastNoByteReportMs = 0;
    while (total < bufSize) {
        if (QThread::currentThread()->isInterruptionRequested()) {
            return total;
        }

        if (bytesAvailable() <= 0 && !waitForReadyRead(50)) {
            if (QThread::currentThread()->isInterruptionRequested()) {
                return total;
            }
            if (state() == QAbstractSocket::UnconnectedState) {
                return total;
            }
            const qint64 idleMs = noByteTimer.elapsed();
            if (idleMs - lastNoByteReportMs >= 1000) {
                lastNoByteReportMs = idleMs;
                appendVideoSocketStallLog(
                    QStringLiteral("video socket no-byte role=%1 requested=%2 received=%3 idleMs=%4 socketState=%5 socketError=%6 socketMsg=\"%7\"")
                        .arg(streamRole.trimmed().isEmpty() ? QStringLiteral("-") : streamRole.trimmed())
                        .arg(bufSize)
                        .arg(total)
                        .arg(idleMs)
                        .arg(static_cast<int>(state()))
                        .arg(static_cast<int>(error()))
                        .arg(errorString()));
            }
            continue;
        }

        if (QThread::currentThread()->isInterruptionRequested()) {
            return total;
        }

        const qint64 available = bytesAvailable();
        if (available <= 0) {
            continue;
        }

        const qint64 want = qMin<qint64>(bufSize - total, available);
        const qint64 n = read(reinterpret_cast<char *>(buf + total), want);
        if (n <= 0) {
            return total;
        }
        total += static_cast<qint32>(n);
        noByteTimer.restart();
        lastNoByteReportMs = 0;
    }

    return total;
}
