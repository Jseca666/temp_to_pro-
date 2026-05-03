#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QMutexLocker>
#include <QProcess>
#include <QRegularExpression>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QTimerEvent>

#include "diagnosticsloggate.h"
#include "server.h"
#include "../../../../diagnostics/asyncboundedlogwriter.h"

#define DEVICE_NAME_FIELD_LENGTH 64
#define SOCKET_NAME_PREFIX "scrcpy"
#define MAX_CONNECT_COUNT 30
#define MAX_RESTART_COUNT 1

extern QString g_adbPath;

static quint32 bufferRead32be(quint8 *buf)
{
    return static_cast<quint32>((buf[0] << 24) | (buf[1] << 16) | (buf[2] << 8) | buf[3]);
}

static QString resolveAdbProgram()
{
    const QStringList paths = {
        QString::fromLocal8Bit(qgetenv("QTSCRCPY_ADB_PATH")),
        g_adbPath,
#ifdef Q_OS_WIN32
        QCoreApplication::applicationDirPath() + QStringLiteral("/adb.exe"),
#else
        QCoreApplication::applicationDirPath() + QStringLiteral("/adb"),
#endif
    };
    for (const QString &path : paths) {
        const QFileInfo info(path);
        if (!path.isEmpty() && info.isFile()) {
            return path;
        }
    }
    return QString();
}

static QString runAdbForOutput(const QString &serial, const QStringList &args, int timeoutMs = 1500)
{
    const QString adb = resolveAdbProgram();
    if (adb.isEmpty()) {
        return QString();
    }
    QStringList adbArgs;
    if (!serial.isEmpty()) {
        adbArgs << QStringLiteral("-s") << serial;
    }
    adbArgs << args;
    QProcess process;
    process.start(adb, adbArgs);
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(300);
    }
    return QString::fromUtf8(process.readAllStandardOutput())
        + QString::fromUtf8(process.readAllStandardError());
}

static void runAdbNoWait(const QString &serial, const QStringList &args, int timeoutMs = 1200)
{
    runAdbForOutput(serial, args, timeoutMs);
}

static void configureAndroidTransportProbe(const QString &serial)
{
    if (serial.trimmed().isEmpty()) {
        return;
    }

    const bool enabled = qsc::diagnostics::systemLogEnabled();
    const QString command = enabled
        ? QStringLiteral("touch /data/local/tmp/qtscrcpy_transport_probe_on /data/local/tmp/qtscrcpy_video_log_on; rm -f /data/local/tmp/qtscrcpy_transport_probe.log /data/local/tmp/qtscrcpy_video_live.log")
        : QStringLiteral("rm -f /data/local/tmp/qtscrcpy_transport_probe_on /data/local/tmp/qtscrcpy_video_log_on");
    runAdbNoWait(serial,
                 QStringList() << QStringLiteral("shell")
                               << QStringLiteral("sh")
                               << QStringLiteral("-c")
                               << command,
                 1200);
}

static bool transportProbeEnabled()
{
    return qsc::diagnostics::systemLogEnabled();
}

static void appendTransportProbeLog(const QString &line)
{
    if (!transportProbeEnabled()) {
        return;
    }
    qsc::diagnostics::enqueueLine(QCoreApplication::applicationDirPath() + QStringLiteral("/transport_probe_live.log"),
                                  QDateTime::currentDateTime().toString(Qt::ISODateWithMs) + QLatin1Char(' ') + line);
}

static QString normalizedServerLogLevel(const QString &configuredLevel)
{
    const QString normalized = configuredLevel.trimmed().toLower();
    if (normalized.isEmpty()) {
        return QString();
    }
    if (normalized == QStringLiteral("error")
        || normalized == QStringLiteral("warn")
        || normalized == QStringLiteral("info")) {
        return normalized;
    }
    if (normalized == QStringLiteral("debug") || normalized == QStringLiteral("verbose")) {
        return qsc::diagnostics::tuningModeEnabled() ? normalized : QStringLiteral("info");
    }
    return QStringLiteral("info");
}

static void stopAdbProcess(qsc::AdbProcess &process, int timeoutMs = 1500)
{
    if (!process.isRuning()) {
        return;
    }
    process.kill();
    process.waitForFinished(timeoutMs);
}

static void recordControlSocketProbe(const QByteArray &buffer,
                                     qint64 bytesToWriteBefore,
                                     qint64 writeRet,
                                     qint64 bytesToWriteAfter,
                                     qint64 writeElapsedUs,
                                     int socketState,
                                     int socketError,
                                     const QString &socketErrorString)
{
    static QElapsedTimer clock;
    static qint64 packets = 0;
    static qint64 bytes = 0;
    static qint64 shortWrites = 0;
    static qint64 socketErrors = 0;
    static qint64 maxBefore = 0;
    static qint64 maxAfter = 0;
    static qint64 maxWriteElapsedUs = 0;
    static qint64 totalWriteElapsedUs = 0;
    static int lastType = -1;
    static int lastSocketState = 0;
    static int lastSocketError = 0;
    static QString lastSocketErrorString;

    if (!transportProbeEnabled()) {
        return;
    }
    if (!clock.isValid()) {
        clock.start();
    }

    ++packets;
    bytes += buffer.size();
    if (writeRet != buffer.size()) {
        ++shortWrites;
    }
    if (writeRet < 0) {
        ++socketErrors;
    }
    maxBefore = qMax(maxBefore, bytesToWriteBefore);
    maxAfter = qMax(maxAfter, bytesToWriteAfter);
    totalWriteElapsedUs += writeElapsedUs;
    maxWriteElapsedUs = qMax(maxWriteElapsedUs, writeElapsedUs);
    lastType = buffer.isEmpty() ? -1 : static_cast<unsigned char>(buffer.at(0));
    lastSocketState = socketState;
    lastSocketError = socketError;
    lastSocketErrorString = socketErrorString;

    const bool force = writeRet != buffer.size() || writeRet < 0;
    if (!force && clock.elapsed() < 1000) {
        return;
    }

    const double avgWriteUs = packets > 0 ? static_cast<double>(totalWriteElapsedUs) / packets : 0.0;
    appendTransportProbeLog(QStringLiteral("CTRL_PROBE qt_socket packets=%1 bytes=%2 lastType=%3 maxBytesToWriteBefore=%4 maxBytesToWriteAfter=%5 avgWriteUs=%6 maxWriteUs=%7 shortWrites=%8 socketErrors=%9 socketState=%10 socketError=%11 socketErrorString=\"%12\"")
                                .arg(packets)
                                .arg(bytes)
                                .arg(lastType)
                                .arg(maxBefore)
                                .arg(maxAfter)
                                .arg(avgWriteUs, 0, 'f', 2)
                                .arg(maxWriteElapsedUs)
                                .arg(shortWrites)
                                .arg(socketErrors)
                                .arg(lastSocketState)
                                .arg(lastSocketError)
                                .arg(lastSocketErrorString));

    clock.restart();
    packets = 0;
    bytes = 0;
    shortWrites = 0;
    socketErrors = 0;
    maxBefore = 0;
    maxAfter = 0;
    maxWriteElapsedUs = 0;
    totalWriteElapsedUs = 0;
}

static QString adbDeviceState(const QString &serial)
{
    if (serial.trimmed().isEmpty()) {
        return QString();
    }

    const QString devices = runAdbForOutput(QString(), QStringList() << QStringLiteral("devices"), 1000);
    const QStringList lines = devices.split(QRegularExpression(QStringLiteral("[\r\n]+")), Qt::SkipEmptyParts);
    const QRegularExpression lineExpr(QStringLiteral("^(\\S+)\\s+(\\S+)\\b"));
    for (const QString &line : lines) {
        const QRegularExpressionMatch match = lineExpr.match(line.trimmed());
        if (match.hasMatch() && match.captured(1) == serial) {
            return match.captured(2);
        }
    }
    return QString();
}

static void killScrcpyServerProcesses(const QString &serial)
{
    runAdbNoWait(serial,
                 QStringList() << QStringLiteral("shell")
                               << QStringLiteral("pkill")
                               << QStringLiteral("-f")
                               << QStringLiteral("com.genymobile.scrcpy.Server"));

    const QString killScript =
        QStringLiteral("for p in $(pidof app_process app_process32 app_process64 2>/dev/null); do "
                       "if tr '\\0' ' ' < /proc/$p/cmdline 2>/dev/null | grep -q 'com.genymobile.scrcpy.Server'; then "
                       "kill -9 $p 2>/dev/null; "
                       "fi; "
                       "done");
    runAdbNoWait(serial,
                 QStringList() << QStringLiteral("shell")
                               << QStringLiteral("sh")
                               << QStringLiteral("-c")
                               << killScript);
}

static void cleanupScrcpyResidue(const QString &serial, quint16 preferredPort)
{
    if (serial.trimmed().isEmpty()) {
        return;
    }

    const QString forwardList = runAdbForOutput(QString(), QStringList() << QStringLiteral("forward") << QStringLiteral("--list"));
    const QStringList forwardLines = forwardList.split(QRegularExpression(QStringLiteral("[\r\n]+")), Qt::SkipEmptyParts);
    const QRegularExpression forwardExpr(QStringLiteral("^(\\S+)\\s+tcp:(\\d+)\\s+localabstract:scrcpy_[0-9a-fA-F]+"));
    for (const QString &line : forwardLines) {
        const QRegularExpressionMatch match = forwardExpr.match(line.trimmed());
        if (match.hasMatch() && match.captured(1) == serial) {
            runAdbNoWait(QString(),
                         QStringList() << QStringLiteral("forward")
                                       << QStringLiteral("--remove")
                                       << QStringLiteral("tcp:%1").arg(match.captured(2)));
        }
    }

    if (preferredPort > 0) {
        runAdbNoWait(QString(),
                     QStringList() << QStringLiteral("forward")
                                   << QStringLiteral("--remove")
                                   << QStringLiteral("tcp:%1").arg(preferredPort));
    }

    if (adbDeviceState(serial) != QStringLiteral("device")) {
        return;
    }

    const QString reverseList = runAdbForOutput(serial, QStringList() << QStringLiteral("reverse") << QStringLiteral("--list"));
    const QStringList reverseLines = reverseList.split(QRegularExpression(QStringLiteral("[\r\n]+")), Qt::SkipEmptyParts);
    const QRegularExpression reverseExpr(QStringLiteral("^\\S+\\s+(localabstract:scrcpy_[0-9a-fA-F]+)\\s+tcp:\\d+"));
    for (const QString &line : reverseLines) {
        const QRegularExpressionMatch match = reverseExpr.match(line.trimmed());
        if (match.hasMatch()) {
            runAdbNoWait(serial,
                         QStringList() << QStringLiteral("reverse")
                                       << QStringLiteral("--remove")
                                       << match.captured(1));
        }
    }

    killScrcpyServerProcesses(serial);
}

static void cleanupScrcpyStreamResidue(const QString &serial, quint16 preferredPort, qint32 scid)
{
    if (serial.trimmed().isEmpty()) {
        return;
    }

    if (preferredPort > 0) {
        runAdbNoWait(QString(),
                     QStringList() << QStringLiteral("forward")
                                   << QStringLiteral("--remove")
                                   << QStringLiteral("tcp:%1").arg(preferredPort));
    }

    if (adbDeviceState(serial) != QStringLiteral("device") || scid < 0) {
        return;
    }

    const QString socketName = QStringLiteral("localabstract:scrcpy_%1")
        .arg(scid, 8, 16, QChar('0'));
    runAdbNoWait(serial,
                 QStringList() << QStringLiteral("reverse")
                               << QStringLiteral("--remove")
                               << socketName);
}

Server::Server(QObject *parent) : QObject(parent)
{
    connect(&m_workProcess, &qsc::AdbProcess::adbProcessResult, this, &Server::onWorkProcessResult);
    connect(&m_serverProcess, &qsc::AdbProcess::adbProcessResult, this, &Server::onWorkProcessResult);
    m_serverProcess.setLongRunningShellSession(true);
    m_serverProcess.setOutputCaptureLimits(64 * 1024, 64 * 1024);
    m_serverProcess.setQtLogOutputEnabled(false, false);

    connect(&m_serverSocket, &QTcpServer::newConnection, this, [this]() {
        QTcpSocket *tmp = m_serverSocket.nextPendingConnection();
        if (dynamic_cast<VideoSocket *>(tmp)) {
            m_videoSocket = dynamic_cast<VideoSocket *>(tmp);
            if (!m_videoSocket->isValid() || !readInfo(m_videoSocket, m_deviceName, m_deviceSize)) {
                stop();
                emit serverStarted(false);
            } else if (!m_params.control) {
                m_serverSocket.close();
                disableTunnelReverse();
                m_tunnelEnabled = false;
                stopAcceptTimeoutTimer();
                emit serverStarted(true, m_deviceName, m_deviceSize);
            }
        } else {
            m_controlSocket = tmp;
            if (m_controlSocket && m_controlSocket->isValid()) {
                m_controlSocket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
                startControlSocketThread();
                // we don't need the server socket anymore
                // just m_videoSocket is ok
                m_serverSocket.close();
                // we don't need the adb tunnel anymore
                disableTunnelReverse();
                m_tunnelEnabled = false;
                emit serverStarted(true, m_deviceName, m_deviceSize);
            } else {
                stop();
                emit serverStarted(false);
            }
            stopAcceptTimeoutTimer();
        }
    });
}

Server::~Server()
{
    stop();
}

bool Server::pushServer()
{
    stopAdbProcess(m_workProcess);
    m_workProcess.push(m_params.serial, m_params.serverLocalPath, m_params.serverRemotePath);
    return true;
}

bool Server::enableTunnelReverse()
{
    stopAdbProcess(m_workProcess);
    m_workProcess.reverse(m_params.serial, QString(SOCKET_NAME_PREFIX "_%1").arg(m_params.scid, 8, 16, QChar('0')), m_params.localPort);
    return true;
}

bool Server::disableTunnelReverse()
{
    qsc::AdbProcess *adb = new qsc::AdbProcess();
    if (!adb) {
        return false;
    }
    connect(adb, &qsc::AdbProcess::adbProcessResult, this, [this](qsc::AdbProcess::ADB_EXEC_RESULT processResult) {
        if (qsc::AdbProcess::AER_SUCCESS_START != processResult) {
            sender()->deleteLater();
        }
    });
    adb->reverseRemove(m_params.serial, QString(SOCKET_NAME_PREFIX "_%1").arg(m_params.scid, 8, 16, QChar('0')));
    return true;
}

bool Server::enableTunnelForward()
{
    stopAdbProcess(m_workProcess);
    m_workProcess.forward(m_params.serial, m_params.localPort, QString(SOCKET_NAME_PREFIX "_%1").arg(m_params.scid, 8, 16, QChar('0')));
    return true;
}
bool Server::disableTunnelForward()
{
    qsc::AdbProcess *adb = new qsc::AdbProcess();
    if (!adb) {
        return false;
    }
    connect(adb, &qsc::AdbProcess::adbProcessResult, this, [this](qsc::AdbProcess::ADB_EXEC_RESULT processResult) {
        if (qsc::AdbProcess::AER_SUCCESS_START != processResult) {
            sender()->deleteLater();
        }
    });
    adb->forwardRemove(m_params.serial, m_params.localPort);
    return true;
}

bool Server::execute()
{
    stopAdbProcess(m_serverProcess);
    QStringList args;
    args << "shell";
    args << QString("CLASSPATH=%1").arg(m_params.serverRemotePath);
    args << "app_process";

#ifdef SERVER_DEBUGGER
#define SERVER_DEBUGGER_PORT "5005"

    args <<
#ifdef SERVER_DEBUGGER_METHOD_NEW
        /* Android 9 and above */
        "-XjdwpProvider:internal -XjdwpOptions:transport=dt_socket,suspend=y,server=y,address="
#else
        /* Android 8 and below */
        "-agentlib:jdwp=transport=dt_socket,suspend=y,server=y,address="
#endif
        SERVER_DEBUGGER_PORT,
#endif

        args << "/"; // unused;
    args << "com.genymobile.scrcpy.Server";
    args << m_params.serverVersion;

    args << QString("video_bit_rate=%1").arg(QString::number(m_params.bitRate));
    if (!m_params.logLevel.isEmpty()) {
        args << QString("log_level=%1").arg(m_params.logLevel);
    }
    if (m_params.maxSize > 0) {
        args << QString("max_size=%1").arg(QString::number(m_params.maxSize));
    }
    if (m_params.maxFps > 0) {
        args << QString("max_fps=%1").arg(QString::number(m_params.maxFps));
    }

    // capture_orientation=@90
    // 有@表示锁定，没@不锁定
    // 有值表示指定方向，没值表示原始方向
    if (1 == m_params.captureOrientationLock) {
        args << QString("capture_orientation=@%1").arg(m_params.captureOrientation);
    } else if (2 == m_params.captureOrientationLock) {
        args << QString("capture_orientation=@");
    } else {
        args << QString("capture_orientation=%1").arg(m_params.captureOrientation);
    }
    if (m_tunnelForward) {
        args << QString("tunnel_forward=true");
    }
    if (!m_params.crop.isEmpty()) {
        args << QString("crop=%1").arg(m_params.crop);
    }
    if (!m_params.control) {
        args << QString("control=false");
    }
    // 默认是0，不需要设置
    // args << "display_id=0";
    // 默认是false，不需要设置
    // args << "show_touches=false";
    if (m_params.stayAwake) {
        args << QString("stay_awake=true");
    }
    // code option
    // https://github.com/Genymobile/scrcpy/commit/080a4ee3654a9b7e96c8ffe37474b5c21c02852a
    // <https://d.android.com/reference/android/media/MediaFormat>
    if (!m_params.codecOptions.isEmpty()) {
        args << QString("video_codec_options=%1").arg(m_params.codecOptions);
    }
    if (!m_params.codecName.isEmpty()) {
        args << QString("video_encoder=%1").arg(m_params.codecName);
    }
    args << "audio=false";
    // 服务端默认-1，可不传
    if (-1 != m_params.scid) {
        args << QString("scid=%1").arg(m_params.scid, 8, 16, QChar('0'));
    }
    if (m_params.touchModeUhid) {
        args << "touch_mode=uhid";
    }

    qInfo() << "server video params:"
            << "maxSize" << m_params.maxSize
            << "bitRate" << m_params.bitRate
            << "maxFps" << m_params.maxFps
            << "codecOptions" << m_params.codecOptions
            << "codecName" << m_params.codecName
            << "useReverse" << m_params.useReverse;

    // 默认是false，不需要设置
    // args << "power_off_on_close=false";

    // 下面的参数都用服务端默认值即可，尽量减少参数传递，传参太长导致三星手机报错：stack corruption detected (-fstack-protector)
    /*
    args << "clipboard_autosync=true";    
    args << "downsize_on_error=true";
    args << "cleanup=true";
    args << "power_on=true";
    
    args << "send_device_meta=true";
    args << "send_frame_meta=true";
    args << "send_dummy_byte=true";
    args << "raw_video_stream=false";
    */

#ifdef SERVER_DEBUGGER
    qInfo("Server debugger waiting for a client on device port " SERVER_DEBUGGER_PORT "...");
    // From the computer, run
    //     adb forward tcp:5005 tcp:5005
    // Then, from Android Studio: Run > Debug > Edit configurations...
    // On the left, click on '+', "Remote", with:
    //     Host: localhost
    //     Port: 5005
    // Then click on "Debug"
#endif

    // adb -s P7C0218510000537 shell CLASSPATH=/data/local/tmp/scrcpy-server app_process / com.genymobile.scrcpy.Server 0 8000000 false
    // mark: crop input format: "width:height:x:y" or "" for no crop, for example: "100:200:0:0"
    // 这条adb命令是阻塞运行的，m_serverProcess进程不会退出了
    m_serverProcess.execute(m_params.serial, args);
    return true;
}

bool Server::start(Server::ServerParams params)
{
    const QString requestedLogLevel = params.logLevel;
    params.logLevel = normalizedServerLogLevel(params.logLevel);
    if (!requestedLogLevel.trimmed().isEmpty()
        && params.logLevel != requestedLogLevel.trimmed().toLower()) {
        qInfo() << "server log level clamped from" << requestedLogLevel << "to" << params.logLevel
                << "for long-running adb shell session";
    }
    if (params.cleanupAllOnStart) {
        cleanupScrcpyResidue(params.serial, params.localPort);
    } else {
        cleanupScrcpyStreamResidue(params.serial, params.localPort, params.scid);
    }
    configureAndroidTransportProbe(params.serial);
    m_params = params;
    m_serverStartStep = SSS_PUSH;
    return startServerByStep();
}

bool Server::connectTo()
{
    if (SSS_RUNNING != m_serverStartStep) {
        qWarning("server not run");
        return false;
    }

    if (!m_tunnelForward && !m_videoSocket) {
        startAcceptTimeoutTimer();
        return true;
    }

    startConnectTimeoutTimer();
    return true;
}

bool Server::isReverse()
{
    return !m_tunnelForward;
}

Server::ServerParams Server::getParams()
{
    return m_params;
}

void Server::timerEvent(QTimerEvent *event)
{
    if (event && m_acceptTimeoutTimer == event->timerId()) {
        stopAcceptTimeoutTimer();
        emit serverStarted(false);
    } else if (event && m_connectTimeoutTimer == event->timerId()) {
        onConnectTimer();
    }
}

VideoSocket* Server::removeVideoSocket()
{
    VideoSocket* socket = m_videoSocket;
    m_videoSocket = Q_NULLPTR;
    return socket;
}

QTcpSocket *Server::getControlSocket()
{
    return m_controlSocket;
}

void Server::startControlSocketThread()
{
    QTcpSocket *socket = m_controlSocket.data();
    if (!socket || m_controlSocketThread) {
        return;
    }

    QThread *thread = new QThread();
    thread->setObjectName(QStringLiteral("qsc-control-socket-%1").arg(m_params.serial));
    socket->setParent(Q_NULLPTR);
    socket->moveToThread(thread);
    m_controlSocketThread = thread;
    thread->start(QThread::HighPriority);
    appendTransportProbeLog(QStringLiteral("CTRL_PROBE socket_thread status=started serial=%1")
                                .arg(m_params.serial));
}

void Server::stopControlSocketThread()
{
    QTcpSocket *socket = Q_NULLPTR;
    QThread *thread = Q_NULLPTR;
    {
        QMutexLocker locker(&m_controlSocketMutex);
        socket = m_controlSocket.data();
        thread = m_controlSocketThread;
        m_controlSocket = Q_NULLPTR;
        m_controlSocketThread = Q_NULLPTR;
        m_pendingControlSocketBuffer.clear();
        m_controlSocketWriteQueued = false;
    }

    if (!socket) {
        if (thread) {
            thread->quit();
            thread->wait();
            delete thread;
        }
        return;
    }

    if (thread && socket->thread() == thread) {
        QMetaObject::invokeMethod(socket, [socket, thread]() {
            socket->close();
            delete socket;
            thread->quit();
        }, Qt::QueuedConnection);
        thread->wait();
        delete thread;
        appendTransportProbeLog(QStringLiteral("CTRL_PROBE socket_thread status=stopped serial=%1")
                                    .arg(m_params.serial));
        return;
    }

    socket->close();
    socket->deleteLater();
    if (thread) {
        thread->quit();
        thread->wait();
        delete thread;
    }
}

qint64 Server::writeControlSocket(const QByteArray &buffer)
{
    if (buffer.isEmpty()) {
        return 0;
    }

    bool shouldPost = false;
    QPointer<QTcpSocket> socket;
    {
        QMutexLocker locker(&m_controlSocketMutex);
        socket = m_controlSocket;
        if (!socket) {
            return 0;
        }
        m_pendingControlSocketBuffer.append(buffer);
        if (!m_controlSocketWriteQueued) {
            m_controlSocketWriteQueued = true;
            shouldPost = true;
        }
    }

    if (shouldPost) {
        QPointer<Server> self(this);
        QMetaObject::invokeMethod(socket.data(), [self, socket]() {
            if (self) {
                self->drainControlSocketWrites(socket);
            }
        }, Qt::QueuedConnection);
    }

    return buffer.length();
}

void Server::drainControlSocketWrites(const QPointer<QTcpSocket> &socket)
{
    for (;;) {
        QByteArray batch;
        {
            QMutexLocker locker(&m_controlSocketMutex);
            if (!socket || socket != m_controlSocket) {
                m_pendingControlSocketBuffer.clear();
                m_controlSocketWriteQueued = false;
                return;
            }
            if (m_pendingControlSocketBuffer.isEmpty()) {
                m_controlSocketWriteQueued = false;
                return;
            }
            batch = m_pendingControlSocketBuffer;
            m_pendingControlSocketBuffer.clear();
            ++m_controlSocketBatchedWrites;
        }

        const qint64 bytesToWriteBefore = socket->bytesToWrite();
        QElapsedTimer writeTimer;
        writeTimer.start();
        const qint64 written = socket->write(batch.data(), batch.length());
        const qint64 writeElapsedUs = writeTimer.nsecsElapsed() / 1000;
        recordControlSocketProbe(batch,
                                 bytesToWriteBefore,
                                 written,
                                 socket->bytesToWrite(),
                                 writeElapsedUs,
                                 static_cast<int>(socket->state()),
                                 static_cast<int>(socket->error()),
                                 socket->errorString());
    }
}

void Server::stop()
{
    if (m_serverStartStep == SSS_NULL
        && !m_tunnelEnabled
        && !m_serverProcess.isRuning()
        && !m_workProcess.isRuning()
        && !m_serverSocket.isListening()
        && !m_controlSocket
        && !m_controlSocketThread
        && !m_videoSocket) {
        if (m_params.cleanupAllOnStop) {
            cleanupScrcpyResidue(m_params.serial, m_params.localPort);
        } else {
            cleanupScrcpyStreamResidue(m_params.serial, m_params.localPort, m_params.scid);
        }
        return;
    }

    m_serverStartStep = SSS_NULL;
    if (m_tunnelForward) {
        stopConnectTimeoutTimer();
    } else {
        stopAcceptTimeoutTimer();
    }

    stopControlSocketThread();
    // ignore failure
    stopAdbProcess(m_serverProcess);
    stopAdbProcess(m_workProcess);
    if (m_tunnelEnabled) {
        if (m_tunnelForward) {
            disableTunnelForward();
        } else {
            disableTunnelReverse();
        }
        m_tunnelForward = false;
        m_tunnelEnabled = false;
    }
    m_serverSocket.close();
    if (m_params.cleanupAllOnStop) {
        cleanupScrcpyResidue(m_params.serial, m_params.localPort);
    } else {
        cleanupScrcpyStreamResidue(m_params.serial, m_params.localPort, m_params.scid);
    }
}

bool Server::startServerByStep()
{
    bool stepSuccess = false;
    // push, enable tunnel et start the server
    if (SSS_NULL != m_serverStartStep) {
        switch (m_serverStartStep) {
        case SSS_PUSH:
            stepSuccess = pushServer();
            break;
        case SSS_ENABLE_TUNNEL_REVERSE:
            stepSuccess = enableTunnelReverse();
            break;
        case SSS_ENABLE_TUNNEL_FORWARD:
            stepSuccess = enableTunnelForward();
            break;
        case SSS_EXECUTE_SERVER:
            // server will connect to our server socket
            stepSuccess = execute();
            break;
        default:
            break;
        }
    }

    if (!stepSuccess) {
        emit serverStarted(false);
    }
    return stepSuccess;
}

bool Server::readInfo(VideoSocket *videoSocket, QString &deviceName, QSize &size)
{
    QElapsedTimer timer;
    timer.start();
    unsigned char buf[DEVICE_NAME_FIELD_LENGTH + 12];
    while (videoSocket->bytesAvailable() < (DEVICE_NAME_FIELD_LENGTH + 12)) {
        videoSocket->waitForReadyRead(300);
        if (timer.elapsed() > 3000) {
            qInfo("readInfo timeout");
            return false;
        }
    }
    qDebug() << "readInfo wait time:" << timer.elapsed();

    qint64 len = videoSocket->read((char *)buf, sizeof(buf));
    if (len < DEVICE_NAME_FIELD_LENGTH + 12) {
        qInfo("Could not retrieve device information");
        return false;
    }
    buf[DEVICE_NAME_FIELD_LENGTH - 1] = '\0'; // in case the client sends garbage
    deviceName = QString::fromUtf8((const char *)buf);

    // 前4个字节是AVCodecID,当前只支持H264,所以先不解析
    size.setWidth(bufferRead32be(&buf[DEVICE_NAME_FIELD_LENGTH + 4]));
    size.setHeight(bufferRead32be(&buf[DEVICE_NAME_FIELD_LENGTH + 8]));

    return true;
}

void Server::startAcceptTimeoutTimer()
{
    stopAcceptTimeoutTimer();
    m_acceptTimeoutTimer = startTimer(1000);
}

void Server::stopAcceptTimeoutTimer()
{
    if (m_acceptTimeoutTimer) {
        killTimer(m_acceptTimeoutTimer);
        m_acceptTimeoutTimer = 0;
    }
}

void Server::startConnectTimeoutTimer()
{
    stopConnectTimeoutTimer();
    m_connectTimeoutTimer = startTimer(300);
}

void Server::stopConnectTimeoutTimer()
{
    if (m_connectTimeoutTimer) {
        killTimer(m_connectTimeoutTimer);
        m_connectTimeoutTimer = 0;
    }
    m_connectCount = 0;
}

void Server::onConnectTimer()
{
    // device server need time to start
    // 这里连接太早时间不够导致安卓监听socket还没有建立，readInfo会失败，所以采取定时重试策略
    // 每隔100ms尝试一次，最多尝试MAX_CONNECT_COUNT次
    QString deviceName;
    QSize deviceSize;
    bool success = false;

    VideoSocket *videoSocket = new VideoSocket();
    QTcpSocket *controlSocket = m_params.control ? new QTcpSocket() : Q_NULLPTR;

    videoSocket->connectToHost(QHostAddress::LocalHost, m_params.localPort);
    if (!videoSocket->waitForConnected(1000)) {
        // 连接到adb很快的，这里失败不重试
        m_connectCount = MAX_CONNECT_COUNT;
        qWarning("video socket connect to server failed");
        goto result;
    }
    videoSocket->configureLowLatency();

    if (controlSocket) {
        controlSocket->connectToHost(QHostAddress::LocalHost, m_params.localPort);
        if (!controlSocket->waitForConnected(1000)) {
        // 连接到adb很快的，这里失败不重试
        m_connectCount = MAX_CONNECT_COUNT;
        qWarning("control socket connect to server failed");
            goto result;
        }
        controlSocket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    }

    if (QTcpSocket::ConnectedState == videoSocket->state()) {
        // connect will success even if devices offline, recv data is real connect success
        // because connect is to pc adb server
        videoSocket->waitForReadyRead(1000);
        // devices will send 1 byte first on tunnel forward mode
        QByteArray data = videoSocket->read(1);
        if (!data.isEmpty() && readInfo(videoSocket, deviceName, deviceSize)) {
            success = true;
            goto result;
        } else {
            qWarning("video socket connect to server read device info failed, try again");
            goto result;
        }
    } else {
        qWarning("connect to server failed");
        m_connectCount = MAX_CONNECT_COUNT;
        goto result;
    }

result:
    if (success) {
        stopConnectTimeoutTimer();
        m_videoSocket = videoSocket;
        // devices will send 1 byte first on tunnel forward mode
        if (controlSocket) {
            controlSocket->read(1);
            m_controlSocket = controlSocket;
            startControlSocketThread();
        }
        // we don't need the adb tunnel anymore
        disableTunnelForward();
        m_tunnelEnabled = false;
        m_restartCount = 0;
        emit serverStarted(success, deviceName, deviceSize);
        return;
    }

    if (videoSocket) {
        videoSocket->deleteLater();
    }
    if (controlSocket) {
        controlSocket->deleteLater();
    }

    if (MAX_CONNECT_COUNT <= m_connectCount++) {
        stopConnectTimeoutTimer();
        stop();
        if (MAX_RESTART_COUNT > m_restartCount++) {
            qWarning("restart server auto");
            start(m_params);
        } else {
            m_restartCount = 0;
            emit serverStarted(false);
        }
    }
}

void Server::onWorkProcessResult(qsc::AdbProcess::ADB_EXEC_RESULT processResult)
{
    if (sender() == &m_workProcess) {
        if (SSS_NULL != m_serverStartStep) {
            switch (m_serverStartStep) {
            case SSS_PUSH:
                if (qsc::AdbProcess::AER_SUCCESS_EXEC == processResult) {
                    if (m_params.useReverse) {
                        m_serverStartStep = SSS_ENABLE_TUNNEL_REVERSE;
                    } else {
                        m_tunnelForward = true;
                        m_serverStartStep = SSS_ENABLE_TUNNEL_FORWARD;
                    }
                    startServerByStep();
                } else if (qsc::AdbProcess::AER_SUCCESS_START != processResult) {
                    qCritical("adb push failed");
                    m_serverStartStep = SSS_NULL;
                    emit serverStarted(false);
                }
                break;
            case SSS_ENABLE_TUNNEL_REVERSE:
                if (qsc::AdbProcess::AER_SUCCESS_EXEC == processResult) {
                    // At the application level, the device part is "the server" because it
                    // serves video stream and control. However, at the network level, the
                    // client listens and the server connects to the client. That way, the
                    // client can listen before starting the server app, so there is no need to
                    // try to connect until the server socket is listening on the device.
                    m_serverSocket.resetSocketRole();
                    m_serverSocket.setMaxPendingConnections(m_params.control ? 2 : 1);
                    if (!m_serverSocket.listen(QHostAddress::LocalHost, m_params.localPort)) {
                        qCritical() << QString("Could not listen on port %1").arg(m_params.localPort).toStdString().c_str();
                        m_serverStartStep = SSS_NULL;
                        disableTunnelReverse();
                        emit serverStarted(false);
                        break;
                    }

                    m_serverStartStep = SSS_EXECUTE_SERVER;
                    startServerByStep();
                } else if (qsc::AdbProcess::AER_SUCCESS_START != processResult) {
                    // 有一些设备reverse会报错more than o'ne device，adb的bug
                    // https://github.com/Genymobile/scrcpy/issues/5
                    qCritical("adb reverse failed");
                    m_tunnelForward = true;
                    m_serverStartStep = SSS_ENABLE_TUNNEL_FORWARD;
                    startServerByStep();
                }
                break;
            case SSS_ENABLE_TUNNEL_FORWARD:
                if (qsc::AdbProcess::AER_SUCCESS_EXEC == processResult) {
                    m_serverStartStep = SSS_EXECUTE_SERVER;
                    startServerByStep();
                } else if (qsc::AdbProcess::AER_SUCCESS_START != processResult) {
                    qCritical("adb forward failed");
                    m_serverStartStep = SSS_NULL;
                    emit serverStarted(false);
                }
                break;
            default:
                break;
            }
        }
    }
    if (sender() == &m_serverProcess) {
        if (SSS_EXECUTE_SERVER == m_serverStartStep) {
            if (qsc::AdbProcess::AER_SUCCESS_START == processResult) {
                m_serverStartStep = SSS_RUNNING;
                m_tunnelEnabled = true;
                connectTo();
            } else if (qsc::AdbProcess::AER_ERROR_START == processResult) {
                if (!m_tunnelForward) {
                    m_serverSocket.close();
                    disableTunnelReverse();
                } else {
                    disableTunnelForward();
                }
                qCritical().noquote() << QStringLiteral("adb shell start server failed stderr=%1 stdout=%2")
                                             .arg(m_serverProcess.getErrorOut(),
                                                  m_serverProcess.getStdOut());
                m_serverStartStep = SSS_NULL;
                emit serverStarted(false);
            }
        } else if (SSS_RUNNING == m_serverStartStep) {
            if (processResult != qsc::AdbProcess::AER_SUCCESS_START) {
                qWarning().noquote() << QStringLiteral("adb shell server session ended result=%1 stderr=%2 stdout=%3")
                                            .arg(processResult)
                                            .arg(m_serverProcess.getErrorOut(),
                                                 m_serverProcess.getStdOut());
            }
            m_serverStartStep = SSS_NULL;
            emit serverStoped();
        }
    }
}
