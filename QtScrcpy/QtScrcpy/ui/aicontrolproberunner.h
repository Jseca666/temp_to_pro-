#ifndef AICONTROLPROBERUNNER_H
#define AICONTROLPROBERUNNER_H

#include <QJsonObject>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QString>
#include <QVector>

class VideoForm;

namespace qsc {
class IDevice;
}

class AiControlProbeRunner : public QObject
{
    Q_OBJECT

public:
    explicit AiControlProbeRunner(VideoForm *host, QObject *parent = nullptr);

    void startFromEnv(qsc::IDevice *device);
    void runScript(const QString &scriptPathOrJson, qsc::IDevice *device);
    void recordViewControlDelta(const QPointF &touchDeltaNorm,
                                const QPointF &displacementPx,
                                bool matrixReady,
                                quint64 elapsedUs,
                                qint64 startNs,
                                qint64 endNs);

private:
    QPointer<VideoForm> m_host;
    QVector<QJsonObject> m_cmdReplay;
};

#endif // AICONTROLPROBERUNNER_H
