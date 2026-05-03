#ifndef SERVER_H
#define SERVER_H

#include <QByteArray>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QSize>

#include "QtScrcpyCoreDef.h"
#include "adbprocess.h"
#include "tcpserver.h"
#include "videosocket.h"

class QThread;

class Server : public QObject
{
    Q_OBJECT

    enum SERVER_START_STEP
    {
        SSS_NULL,
        SSS_PUSH,
        SSS_ENABLE_TUNNEL_REVERSE,
        SSS_ENABLE_TUNNEL_FORWARD,
        SSS_EXECUTE_SERVER,
        SSS_RUNNING,
    };

public:
    struct ServerParams
    {
        // necessary
        QString serial = "";
        QString serverLocalPath = "";

        // optional
        QString serverRemotePath = QSC_SCRCPY_SERVER_REMOTE_PATH;
        quint16 localPort = 27183;
        quint16 maxSize = 720;
        quint32 bitRate = 8000000;
        quint32 maxFps = 0;
        bool useReverse = true;
        int captureOrientationLock = 0;
        int captureOrientation = 0;
        int stayAwake = false;
        QString serverVersion = QSC_SCRCPY_SERVER_VERSION;
        QString logLevel = "debug";
        QString codecOptions = "";
        QString codecName = "";

        QString crop = "";
        bool control = true;
        qint32 scid = -1;
        bool touchModeUhid = true;
        bool cleanupAllOnStart = true;
        bool cleanupAllOnStop = true;
    };

    explicit Server(QObject *parent = nullptr);
    virtual ~Server();

    bool start(Server::ServerParams params);
    void stop();
    bool isReverse();
    Server::ServerParams getParams();
    VideoSocket *removeVideoSocket();
    QTcpSocket *getControlSocket();
    qint64 writeControlSocket(const QByteArray &buffer);

signals:
    void serverStarted(bool success, const QString &deviceName = "", const QSize &size = QSize());
    void serverStoped();

private slots:
    void onWorkProcessResult(qsc::AdbProcess::ADB_EXEC_RESULT processResult);

protected:
    void timerEvent(QTimerEvent *event);

private:
    bool pushServer();
    bool enableTunnelReverse();
    bool disableTunnelReverse();
    bool enableTunnelForward();
    bool disableTunnelForward();
    bool execute();
    bool connectTo();
    bool startServerByStep();
    bool readInfo(VideoSocket *videoSocket, QString &deviceName, QSize &size);
    void startControlSocketThread();
    void stopControlSocketThread();
    void drainControlSocketWrites(const QPointer<QTcpSocket> &socket);
    void startAcceptTimeoutTimer();
    void stopAcceptTimeoutTimer();
    void startConnectTimeoutTimer();
    void stopConnectTimeoutTimer();
    void onConnectTimer();

private:
    qsc::AdbProcess m_workProcess;
    qsc::AdbProcess m_serverProcess;
    TcpServer m_serverSocket; // only used if !tunnel_forward
    QPointer<VideoSocket> m_videoSocket = Q_NULLPTR;
    QPointer<QTcpSocket> m_controlSocket = Q_NULLPTR;
    QMutex m_controlSocketMutex;
    QByteArray m_pendingControlSocketBuffer;
    bool m_controlSocketWriteQueued = false;
    quint64 m_controlSocketBatchedWrites = 0;
    QThread *m_controlSocketThread = Q_NULLPTR;
    bool m_tunnelEnabled = false;
    bool m_tunnelForward = false; // use "adb forward" instead of "adb reverse"
    int m_acceptTimeoutTimer = 0;
    int m_connectTimeoutTimer = 0;
    quint32 m_connectCount = 0;
    quint32 m_restartCount = 0;
    QString m_deviceName = "";
    QSize m_deviceSize = QSize();
    ServerParams m_params;

    SERVER_START_STEP m_serverStartStep = SSS_NULL;
};

#endif // SERVER_H
