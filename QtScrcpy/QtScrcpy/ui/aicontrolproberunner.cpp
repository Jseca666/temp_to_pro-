#include "aicontrolproberunner.h"
#include "videoform.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QPointer>
#include <QTextStream>
#include <QTimer>

#include <chrono>

#include "../ai/aicontrolsettings.h"
#include "../ai/aivisionobserver.h"
#include "diagnosticsloggate.h"

namespace {

qint64 probeNowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

qint64 probeVisualDelayNs()
{
    return AiControlSettings::kAiControlVisualEffectDelayMs * 1000000LL;
}

QString appDirPath()
{
    return QCoreApplication::applicationDirPath();
}

QString workspaceRootPath()
{
    QDir dir(appDirPath());
    dir.cdUp(); // x64
    dir.cdUp(); // output
    dir.cdUp(); // QtScrcpy
    dir.cdUp(); // workspace root
    return dir.absolutePath();
}

QString readTextFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QString();
    }
    return QString::fromUtf8(file.readAll());
}

QString resolveExistingFile(const QString &pathOrName, const QStringList &extraBases = QStringList())
{
    const QString trimmed = pathOrName.trimmed();
    if (trimmed.isEmpty()) {
        return QString();
    }

    const QFileInfo direct(trimmed);
    if (direct.isAbsolute() && direct.exists() && direct.isFile()) {
        return direct.absoluteFilePath();
    }

    QStringList candidates;
    candidates << QDir::current().absoluteFilePath(trimmed);
    candidates << QDir(appDirPath()).absoluteFilePath(trimmed);
    candidates << QDir(workspaceRootPath()).absoluteFilePath(trimmed);
    for (const QString &base : extraBases) {
        candidates << QDir(base).absoluteFilePath(trimmed);
    }

    for (const QString &candidate : candidates) {
        const QFileInfo info(candidate);
        if (info.exists() && info.isFile()) {
            return info.absoluteFilePath();
        }
    }

    return QString();
}

QString resolveProbeOutputPath(const QJsonObject &root)
{
    QString output = QString::fromLocal8Bit(qgetenv("QTSCRCPY_AI_CONTROL_PROBE_OUTPUT")).trimmed();
    if (output.isEmpty()) {
        output = root.value(QStringLiteral("output")).toString().trimmed();
    }
    if (output.isEmpty()) {
        output = QStringLiteral("ai_control_probe_%1.jsonl")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz")));
    }

    const QFileInfo info(output);
    if (info.isAbsolute()) {
        return info.absoluteFilePath();
    }
    return QDir(appDirPath()).absoluteFilePath(output);
}

QJsonArray pointJson(const QPointF &point)
{
    QJsonArray array;
    array.append(point.x());
    array.append(point.y());
    return array;
}

QPointF pointFromJson(const QJsonValue &value)
{
    const QJsonArray array = value.toArray();
    if (array.size() < 2) {
        return QPointF();
    }
    return QPointF(array.at(0).toDouble(), array.at(1).toDouble());
}

QJsonArray sizeJson(const QSize &size)
{
    QJsonArray array;
    array.append(size.width());
    array.append(size.height());
    return array;
}

QSize sizeFromJson(const QJsonValue &value)
{
    const QJsonArray array = value.toArray();
    if (array.size() < 2) {
        return QSize();
    }
    return QSize(array.at(0).toInt(), array.at(1).toInt());
}

QPointF normalizedPointFromCommand(const QJsonObject &command)
{
    const QPointF framePoint = pointFromJson(command.value(QStringLiteral("framePoint")));
    const QSize frameSize = sizeFromJson(command.value(QStringLiteral("frameSize")));
    if (!frameSize.isValid()) {
        return QPointF();
    }
    return QPointF(framePoint.x() / qMax(1, frameSize.width()),
                   framePoint.y() / qMax(1, frameSize.height()));
}

double jsonNumber(const QJsonObject &object, const QString &name, double fallback)
{
    const QJsonValue value = object.value(name);
    return value.isDouble() ? value.toDouble() : fallback;
}

int jsonInt(const QJsonObject &object, const QString &name, int fallback)
{
    const QJsonValue value = object.value(name);
    return value.isDouble() ? value.toInt() : fallback;
}

bool jsonBool(const QJsonObject &object, const QString &name, bool fallback)
{
    const QJsonValue value = object.value(name);
    return value.isBool() ? value.toBool() : fallback;
}

QString jsonString(const QJsonObject &object, const QString &name, const QString &fallback = QString())
{
    const QJsonValue value = object.value(name);
    return value.isString() ? value.toString() : fallback;
}

void appendJsonLine(const QString &path, QJsonObject object)
{
    object.insert(QStringLiteral("wallTime"), QDateTime::currentDateTime().toString(Qt::ISODateWithMs));
    QFileInfo info(path);
    QDir dir = info.dir();
    if (!dir.exists()) {
        dir.mkpath(QStringLiteral("."));
    }

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        qWarning() << "ai control probe cannot write" << path;
        return;
    }

    QTextStream stream(&file);
    stream << QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact)) << '\n';
}

QString loadKeymapText(const QString &name)
{
    if (name.trimmed().isEmpty()) {
        return QString();
    }

    const QStringList bases = {
        QDir(appDirPath()).absoluteFilePath(QStringLiteral("keymap")),
        QDir(workspaceRootPath()).absoluteFilePath(QStringLiteral("QtScrcpy/keymap")),
    };
    const QString path = resolveExistingFile(name, bases);
    return path.isEmpty() ? QString() : readTextFile(path);
}

QJsonObject touchSnapshotJson(const AiAimTouchDriver::Snapshot &snapshot)
{
    QJsonObject object;
    object.insert(QStringLiteral("active"), snapshot.active);
    object.insert(QStringLiteral("normPos"), pointJson(snapshot.normPos));
    object.insert(QStringLiteral("lastStepNorm"), pointJson(snapshot.lastStepNorm));
    object.insert(QStringLiteral("estMismatch"), snapshot.lastEstimateMismatch);
    object.insert(QStringLiteral("tickReqMs"), snapshot.lastRequestedIntervalMs);
    object.insert(QStringLiteral("tickDtMs"), snapshot.lastDtMs);
    object.insert(QStringLiteral("pidI"), pointJson(snapshot.integralErrorPxS));
    object.insert(QStringLiteral("pidD"), pointJson(snapshot.derivativeErrorPxS));
    object.insert(QStringLiteral("frameSize"), sizeJson(snapshot.lastFrameSize));
    object.insert(QStringLiteral("matrix"), snapshot.responseMatrixApplied);
    object.insert(QStringLiteral("matrixDet"), snapshot.responseMatrixDet);
    object.insert(QStringLiteral("applyScale"), snapshot.lastAppliedStepScale);
    object.insert(QStringLiteral("cmdPx"), pointJson(snapshot.lastAppliedScreenStepPx));
    object.insert(QStringLiteral("bound"), snapshot.lastBoundaryClamped);
    object.insert(QStringLiteral("suppress"), snapshot.lastOutputSuppressed);
    if (snapshot.sidecar.valid) {
        const qsc::AiAimTouchSidecarState &sidecar = snapshot.sidecar;
        QJsonObject sidecarJson;
        sidecarJson.insert(QStringLiteral("active"), sidecar.active);
        sidecarJson.insert(QStringLiteral("handoffPending"), sidecar.handoffPending);
        sidecarJson.insert(QStringLiteral("vHat"), pointJson(sidecar.vHat));
        sidecarJson.insert(QStringLiteral("xi"), pointJson(sidecar.xi));
        sidecarJson.insert(QStringLiteral("phi"), sidecar.phi);
        sidecarJson.insert(QStringLiteral("conf"), sidecar.conf);
        sidecarJson.insert(QStringLiteral("Lf"), sidecar.Lf);
        sidecarJson.insert(QStringLiteral("Ls"), sidecar.Ls);
        sidecarJson.insert(QStringLiteral("n"), sidecar.n);
        sidecarJson.insert(QStringLiteral("area"), sidecar.area);
        sidecarJson.insert(QStringLiteral("rho"), sidecar.rho);
        sidecarJson.insert(QStringLiteral("chi"), sidecar.chi);
        sidecarJson.insert(QStringLiteral("psi"), sidecar.psi);
        object.insert(QStringLiteral("sidecar"), sidecarJson);
    }
    return object;
}

QJsonObject overlaySnapshotJson(const AiOverlayState &state, const AiAimTouchDriver::Snapshot &touch)
{
    QJsonObject object;
    object.insert(QStringLiteral("type"), QStringLiteral("snapshot"));
    object.insert(QStringLiteral("seq"), QString::number(state.frameSequence));
    object.insert(QStringLiteral("frameSize"), sizeJson(state.frameSize));
    object.insert(QStringLiteral("rawDet"), state.rawDetectionCount);
    object.insert(QStringLiteral("trackCount"), state.detections.size());
    object.insert(QStringLiteral("tracks"), state.detectionsAreTracks);
    object.insert(QStringLiteral("active"), state.active);
    object.insert(QStringLiteral("status"), state.statusText);

    QJsonArray detections;
    const int maxDetections = qMin(12, state.detections.size());
    for (int i = 0; i < maxDetections; ++i) {
        const AiDetectionOverlayItem &item = state.detections.at(i);
        QJsonObject det;
        det.insert(QStringLiteral("trackId"), item.trackId);
        det.insert(QStringLiteral("cls"), item.classId);
        det.insert(QStringLiteral("label"), item.label);
        det.insert(QStringLiteral("conf"), item.confidence);
        det.insert(QStringLiteral("miss"), item.trackMissCount);
        det.insert(QStringLiteral("hit"), item.trackHitCount);
        det.insert(QStringLiteral("pred"), item.predictedTrack);
        det.insert(QStringLiteral("vel"), pointJson(item.trackVelocityPxS));
        det.insert(QStringLiteral("rect"), QJsonArray{
            item.normalizedRect.x(),
            item.normalizedRect.y(),
            item.normalizedRect.width(),
            item.normalizedRect.height(),
        });
        detections.append(det);
    }
    object.insert(QStringLiteral("detections"), detections);

    QJsonArray rawDetections;
    const int maxRawDetections = qMin(12, state.rawDetections.size());
    for (int i = 0; i < maxRawDetections; ++i) {
        const AiDetectionOverlayItem &item = state.rawDetections.at(i);
        QJsonObject det;
        det.insert(QStringLiteral("cls"), item.classId);
        det.insert(QStringLiteral("label"), item.label);
        det.insert(QStringLiteral("conf"), item.confidence);
        det.insert(QStringLiteral("zoom"), item.zoomedPass);
        det.insert(QStringLiteral("hold"), item.frameHeld);
        det.insert(QStringLiteral("holdAge"), item.frameHoldFrames);
        det.insert(QStringLiteral("rect"), QJsonArray{
            item.normalizedRect.x(),
            item.normalizedRect.y(),
            item.normalizedRect.width(),
            item.normalizedRect.height(),
        });
        rawDetections.append(det);
    }
    object.insert(QStringLiteral("rawDetections"), rawDetections);

    const AiControlDryRunState &control = state.control;
    QJsonObject controlJson;
    controlJson.insert(QStringLiteral("visible"), control.visible);
    controlJson.insert(QStringLiteral("enabled"), control.controlEnabled);
    controlJson.insert(QStringLiteral("dryRun"), control.dryRun);
    controlJson.insert(QStringLiteral("hasTarget"), control.hasTarget);
    controlJson.insert(QStringLiteral("label"), control.targetLabel);
    controlJson.insert(QStringLiteral("trackId"), control.targetTrackId);
    controlJson.insert(QStringLiteral("cls"), control.targetClassId);
    controlJson.insert(QStringLiteral("targetEpoch"), static_cast<double>(control.targetEpoch));
    controlJson.insert(QStringLiteral("targetChanged"), control.targetChanged);
    controlJson.insert(QStringLiteral("targetReacquired"), control.targetReacquired);
    controlJson.insert(QStringLiteral("conf"), control.targetConfidence);
    controlJson.insert(QStringLiteral("score"), control.targetScore);
    controlJson.insert(QStringLiteral("pred"), control.predictedTarget);
    controlJson.insert(QStringLiteral("age"), control.lockedAge);
    controlJson.insert(QStringLiteral("lost"), control.lostFrames);
    controlJson.insert(QStringLiteral("aim"), pointJson(control.aimPoint));
    controlJson.insert(QStringLiteral("errPx"), pointJson(control.errorPx));
    controlJson.insert(QStringLiteral("obsPx"), pointJson(control.observedErrorPx));
    controlJson.insert(QStringLiteral("obsJ"), control.observationJitterPx);
    controlJson.insert(QStringLiteral("obsA"), control.observationBlend);
    controlJson.insert(QStringLiteral("obsD"), control.observationDamped);
    controlJson.insert(QStringLiteral("estPx"), pointJson(control.filteredErrorPx));
    controlJson.insert(QStringLiteral("velPxS"), pointJson(control.estimatedErrorVelocityPxS));
    controlJson.insert(QStringLiteral("accPxS2"), pointJson(control.estimatedErrorAccelPxS2));
    controlJson.insert(QStringLiteral("abRes"), control.filterResidualPx);
    controlJson.insert(QStringLiteral("abA"), control.filterAlpha);
    controlJson.insert(QStringLiteral("abB"), control.filterBeta);
    controlJson.insert(QStringLiteral("fObs"), control.filterResponseScale);
    controlJson.insert(QStringLiteral("fLead"), control.predictionLeadScale);
    controlJson.insert(QStringLiteral("fLost"), control.lostPredictionMaxFrames);
    controlJson.insert(QStringLiteral("fRaw"), control.rawObservation);
    controlJson.insert(QStringLiteral("tau"), control.aiLatencyMs);
    controlJson.insert(QStringLiteral("imgAge"), control.imageAgeMs);
    controlJson.insert(QStringLiteral("measDt"), control.measurementDtMs);
    object.insert(QStringLiteral("control"), controlJson);
    object.insert(QStringLiteral("touch"), touchSnapshotJson(touch));
    return object;
}

} // namespace

AiControlProbeRunner::AiControlProbeRunner(VideoForm *host, QObject *parent)
    : QObject(parent)
    , m_host(host)
{
}

void AiControlProbeRunner::startFromEnv(qsc::IDevice *device)
{
    QString probe = QString::fromLocal8Bit(qgetenv("QTSCRCPY_AI_CONTROL_PROBE")).trimmed();
    if (probe.isEmpty()) {
        probe = QString::fromLocal8Bit(qgetenv("QTSCRCPY_AI_CONTROL_PROBE_SCRIPT")).trimmed();
    }
    if (probe.isEmpty()) {
        return;
    }

    QPointer<AiControlProbeRunner> self(this);
    QPointer<qsc::IDevice> devicePtr(device);
    QTimer::singleShot(800, this, [self, probe, devicePtr]() {
        if (!self) {
            return;
        }
        self->runScript(probe, devicePtr.data());
    });
}

void AiControlProbeRunner::runScript(const QString &scriptPathOrJson, qsc::IDevice *device)
{
    m_cmdReplay.clear();
    if (!m_host) {
        return;
    }
    VideoForm *host = m_host.data();

    QString resolvedPath;
    QString scriptText = scriptPathOrJson.trimmed();
    if (!(scriptText.startsWith(QLatin1Char('{')) || scriptText.startsWith(QLatin1Char('[')))) {
        const QStringList bases = {
            QDir(workspaceRootPath()).absoluteFilePath(QStringLiteral("aicontrol/probes")),
            QDir(appDirPath()).absoluteFilePath(QStringLiteral("aicontrol/probes")),
        };
        resolvedPath = resolveExistingFile(scriptText, bases);
        scriptText = resolvedPath.isEmpty() ? QString() : readTextFile(resolvedPath);
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(scriptText.toUtf8(), &parseError);
    if (scriptText.isEmpty() || parseError.error != QJsonParseError::NoError || !document.isObject()) {
        qWarning() << "ai control probe invalid script" << scriptPathOrJson << parseError.errorString();
        return;
    }

    const QJsonObject root = document.object();
    const QString outputPath = resolveProbeOutputPath(root);
    QFile::remove(outputPath);

    QPointer<VideoForm> self(host);
    QPointer<qsc::IDevice> devicePtr(device);
    const qint64 startedNs = probeNowNs();

    auto writeEvent = [outputPath, startedNs](const QString &type, QJsonObject data = QJsonObject()) {
        data.insert(QStringLiteral("type"), type);
        data.insert(QStringLiteral("tMs"), static_cast<double>(probeNowNs() - startedNs) / 1000000.0);
        appendJsonLine(outputPath, data);
    };

    auto writeSnapshot = [host, writeEvent](const QString &label) {
        const AiAimTouchDriver::Snapshot touchSnapshot =
            host->m_aiControlLoop ? host->m_aiControlLoop->touchSnapshot() : AiAimTouchDriver::Snapshot();
        QJsonObject object = overlaySnapshotJson(host->m_lastAiDisplayState,
                                                 touchSnapshot);
        if (!label.isEmpty()) {
            object.insert(QStringLiteral("label"), label);
        }
        writeEvent(QStringLiteral("snapshot"), object);
    };

    QJsonObject start;
    start.insert(QStringLiteral("script"), resolvedPath.isEmpty() ? scriptPathOrJson : resolvedPath);
    start.insert(QStringLiteral("output"), outputPath);
    start.insert(QStringLiteral("serial"), host->m_serial);
    writeEvent(QStringLiteral("start"), start);

    if (devicePtr) {
        const QString keymapName = root.value(QStringLiteral("keymap")).toString().trimmed();
        if (!keymapName.isEmpty()) {
            const QString keymapText = loadKeymapText(keymapName);
            if (!keymapText.isEmpty()) {
                devicePtr->updateScript(keymapText);
                devicePtr->setCustomKeymapActive(jsonBool(root, QStringLiteral("activateKeymap"), true));
                QJsonObject event;
                event.insert(QStringLiteral("keymap"), keymapName);
                event.insert(QStringLiteral("active"), devicePtr->isCurrentCustomKeymap());
                writeEvent(QStringLiteral("keymap"), event);
            } else {
                QJsonObject event;
                event.insert(QStringLiteral("keymap"), keymapName);
                writeEvent(QStringLiteral("keymap_not_found"), event);
            }
        } else if (root.contains(QStringLiteral("activateKeymap"))) {
            devicePtr->setCustomKeymapActive(root.value(QStringLiteral("activateKeymap")).toBool());
        }
    }

    const QJsonArray steps = root.value(QStringLiteral("steps")).toArray();
    if (steps.isEmpty()) {
        writeEvent(QStringLiteral("no_steps"));
        writeSnapshot(QStringLiteral("no_steps"));
        return;
    }

    int cursorMs = 0;
    for (const QJsonValue &value : steps) {
        if (!value.isObject()) {
            continue;
        }
        const QJsonObject step = value.toObject();
        if (step.contains(QStringLiteral("atMs"))) {
            cursorMs = qMax(0, step.value(QStringLiteral("atMs")).toInt());
        } else {
            cursorMs += qMax(0, step.value(QStringLiteral("delayMs")).toInt());
        }
        const int atMs = cursorMs;
        const QString op = jsonString(step, QStringLiteral("op"), jsonString(step, QStringLiteral("type"))).trimmed().toLower();

        if (op == QStringLiteral("watch")) {
            const int durationMs = qMax(1, jsonInt(step, QStringLiteral("durationMs"), 1000));
            const int intervalMs = qMax(1, jsonInt(step, QStringLiteral("intervalMs"), 50));
            for (int t = 0; t <= durationMs; t += intervalMs) {
                QTimer::singleShot(atMs + t, this, [self, writeSnapshot, step]() {
                    if (!self) {
                        return;
                    }
                    writeSnapshot(jsonString(step, QStringLiteral("label"), QStringLiteral("watch")));
                });
            }
            continue;
        }

        if (op == QStringLiteral("raw_relative") || op == QStringLiteral("raw_view")) {
            const int count = qMax(1, jsonInt(step, QStringLiteral("steps"), 1));
            const int intervalMs = qMax(1, jsonInt(step, QStringLiteral("intervalMs"), 4));
            const QPointF total(jsonNumber(step, QStringLiteral("dx"), 0.0),
                                jsonNumber(step, QStringLiteral("dy"), 0.0));
            const QPointF delta(total.x() / count, total.y() / count);
            QTimer::singleShot(atMs, this, [writeEvent, step, total, count, intervalMs]() {
                QJsonObject event;
                event.insert(QStringLiteral("op"), jsonString(step, QStringLiteral("op")));
                event.insert(QStringLiteral("delta"), pointJson(total));
                event.insert(QStringLiteral("steps"), count);
                event.insert(QStringLiteral("intervalMs"), intervalMs);
                writeEvent(QStringLiteral("raw_relative_start"), event);
            });
            for (int i = 0; i < count; ++i) {
                QTimer::singleShot(atMs + i * intervalMs, this, [self, devicePtr, delta]() {
                    if (!self || !devicePtr) {
                        return;
                    }
                    const QSize frameSize = self->m_frameSize.isValid() ? self->m_frameSize : self->size();
                    const QSize showSize = self->m_videoWidget ? self->m_videoWidget->size() : self->size();
                    devicePtr->mouseRawRelativeEvent(delta, frameSize, showSize);
                });
            }
            QTimer::singleShot(atMs + count * intervalMs + 1, this, [writeEvent, writeSnapshot]() {
                writeEvent(QStringLiteral("raw_relative_done"));
                writeSnapshot(QStringLiteral("raw_relative_done"));
            });
            continue;
        }

        if (op == QStringLiteral("view_control")) {
            const int count = qMax(1, jsonInt(step, QStringLiteral("steps"), 1));
            const int intervalMs = qMax(1, jsonInt(step, QStringLiteral("intervalMs"), 4));
            const int durationMs = qMax(intervalMs, jsonInt(step, QStringLiteral("durationMs"), count * intervalMs));
            const QPointF total(jsonNumber(step, QStringLiteral("dxPx"), 0.0),
                                jsonNumber(step, QStringLiteral("dyPx"), 0.0));
            const bool matrixReady = host->m_aiCalibrationPulse.matrixReady();
            QPointF touchTotal;
            qreal det = 0.0;
            if (matrixReady) {
                const QPointF colX = host->m_aiCalibrationPulse.matrixColX();
                const QPointF colY = host->m_aiCalibrationPulse.matrixColY();
                det = colX.x() * colY.y() - colY.x() * colX.y();
                if (qAbs(det) > 1e-9) {
                    touchTotal = QPointF((colY.y() * total.x() - colY.x() * total.y()) / det,
                                         (-colX.y() * total.x() + colX.x() * total.y()) / det);
                }
            }
            if (!matrixReady || qAbs(det) <= 1e-9) {
                const qreal scale = AiControlSettings::kAiTouchBaseNormPerPx
                    * AiControlSettings::kAiTouchScreenToTouchSign;
                touchTotal = total * scale;
            }
            const QPointF touchStep = touchTotal / static_cast<qreal>(count);
            QTimer::singleShot(atMs, this, [writeEvent, total, touchTotal, touchStep, count, durationMs, matrixReady, det]() {
                QJsonObject event;
                event.insert(QStringLiteral("deltaPx"), pointJson(total));
                event.insert(QStringLiteral("touchNorm"), pointJson(touchTotal));
                event.insert(QStringLiteral("touchStepNorm"), pointJson(touchStep));
                event.insert(QStringLiteral("steps"), count);
                event.insert(QStringLiteral("durationMs"), durationMs);
                event.insert(QStringLiteral("matrix"), matrixReady);
                event.insert(QStringLiteral("matrixDet"), det);
                event.insert(QStringLiteral("tracker"), QStringLiteral("observation_only"));
                writeEvent(QStringLiteral("view_control_start"), event);
            });
            for (int i = 0; i < count; ++i) {
                const bool firstStep = i == 0;
                QTimer::singleShot(atMs + i * intervalMs, this, [self, devicePtr, touchStep, firstStep]() {
                    if (!self || !devicePtr) {
                        return;
                    }
                    const QSize frameSize = self->m_frameSize.isValid() ? self->m_frameSize : self->size();
                    const QSize showSize = self->m_videoWidget ? self->m_videoWidget->size() : self->size();
                    if (firstStep) {
                        devicePtr->setAiAimControlActive(true, 0, frameSize, showSize);
                    }
                    devicePtr->postAiViewControlDelta(touchStep, frameSize, showSize);
                });
            }
            QTimer::singleShot(atMs + count * intervalMs + 1, this, [self, devicePtr, writeEvent, writeSnapshot]() {
                if (devicePtr) {
                    const QSize frameSize = self && self->m_frameSize.isValid() ? self->m_frameSize : QSize();
                    const QSize showSize = self && self->m_videoWidget ? self->m_videoWidget->size() : QSize();
                    devicePtr->setAiAimControlActive(false, 0, frameSize, showSize);
                }
                writeEvent(QStringLiteral("view_control_done"));
                writeSnapshot(QStringLiteral("view_control_done"));
            });
            continue;
        }

        if (op == QStringLiteral("clear_ai_cmd_record")) {
            QTimer::singleShot(atMs, this, [this, self, writeEvent]() {
                if (!self) {
                    return;
                }
                m_cmdReplay.clear();
                writeEvent(QStringLiteral("clear_ai_cmd_record"));
            });
            continue;
        }

        if (op == QStringLiteral("replay_ai_cmd_reverse")) {
            const int intervalMs = qMax(1, jsonInt(step, QStringLiteral("intervalMs"), 4));
            const int maxSamples = qMax(1, jsonInt(step, QStringLiteral("maxSamples"), 2000));
            const double scale = jsonNumber(step, QStringLiteral("scale"), 1.0);
            const double signX = jsonNumber(step, QStringLiteral("signX"), -1.0);
            const double signY = jsonNumber(step, QStringLiteral("signY"), -1.0);
            const bool recordedTiming = step.value(QStringLiteral("recordedTiming")).toBool(true);
            const bool aggregate = step.value(QStringLiteral("aggregate")).toBool(false);
            const int aggregateSteps = qMax(1, jsonInt(step, QStringLiteral("aggregateSteps"), 1));
            const int settleMs = qMax(0, jsonInt(step, QStringLiteral("settleMs"), 320));
            QTimer::singleShot(atMs, this, [this, self, devicePtr, writeEvent, writeSnapshot, intervalMs, maxSamples, scale, signX, signY, recordedTiming, aggregate, aggregateSteps, settleMs]() {
                if (!self || !devicePtr) {
                    return;
                }
                QVector<QJsonObject> commands = m_cmdReplay;
                if (commands.size() > maxSamples) {
                    commands = commands.mid(commands.size() - maxSamples);
                }

                struct ReplayDelta
                {
                    QPointF delta;
                    int intervalMs = 1;
                };

                QVector<ReplayDelta> deltas;
                deltas.reserve(commands.size());
                QPointF totalDelta;
                QPointF lastNorm;
                QPointF finalNorm;
                bool activeTouch = false;
                bool hasLastNorm = false;
                bool hasFinalNorm = false;
                qint64 lastCommandNs = 0;
                for (const QJsonObject &command : commands) {
                    if (command.value(QStringLiteral("kind")).toString() == QStringLiteral("view_delta")) {
                        const QPointF delta = pointFromJson(command.value(QStringLiteral("deltaNorm")));
                        const qint64 commandNs = static_cast<qint64>(
                            command.value(QStringLiteral("tNs")).toDouble(0.0));
                        if (!qIsFinite(delta.x()) || !qIsFinite(delta.y())
                            || (qAbs(delta.x()) < 1e-8 && qAbs(delta.y()) < 1e-8)) {
                            continue;
                        }
                        int replayIntervalMs = intervalMs;
                        if (recordedTiming && lastCommandNs > 0 && commandNs > lastCommandNs) {
                            replayIntervalMs = qBound(1,
                                                      qRound(static_cast<qreal>(commandNs - lastCommandNs) / 1000000.0),
                                                      50);
                        }
                        lastCommandNs = commandNs;
                        deltas.push_back(ReplayDelta{delta, replayIntervalMs});
                        totalDelta += delta;
                        continue;
                    }
                    const int action = command.value(QStringLiteral("action")).toInt(-1);
                    const QPointF norm = normalizedPointFromCommand(command);
                    const qint64 commandNs = static_cast<qint64>(
                        command.value(QStringLiteral("tNs")).toDouble(0.0));
                    if (action == static_cast<int>(qsc::TouchAction::Down)) {
                        activeTouch = true;
                        hasLastNorm = true;
                        lastNorm = norm;
                        finalNorm = norm;
                        hasFinalNorm = true;
                        lastCommandNs = commandNs;
                        continue;
                    }
                    if (action == static_cast<int>(qsc::TouchAction::Up)) {
                        if (hasLastNorm) {
                            finalNorm = lastNorm;
                        hasFinalNorm = true;
                        }
                        activeTouch = false;
                        hasLastNorm = false;
                        lastCommandNs = 0;
                        continue;
                    }
                    if (action != static_cast<int>(qsc::TouchAction::Move)
                        || !activeTouch
                        || !hasLastNorm) {
                        continue;
                    }
                    QPointF delta = norm - lastNorm;
                    lastNorm = norm;
                    if (!qIsFinite(delta.x()) || !qIsFinite(delta.y())
                        || (qAbs(delta.x()) < 1e-8 && qAbs(delta.y()) < 1e-8)) {
                        continue;
                    }
                    int replayIntervalMs = intervalMs;
                    if (recordedTiming && lastCommandNs > 0 && commandNs > lastCommandNs) {
                        replayIntervalMs = qBound(1,
                                                  qRound(static_cast<qreal>(commandNs - lastCommandNs) / 1000000.0),
                                                  50);
                    }
                    lastCommandNs = commandNs;
                    deltas.push_back(ReplayDelta{delta, replayIntervalMs});
                    totalDelta += delta;
                    finalNorm = lastNorm;
                    hasFinalNorm = true;
                }
                const qsc::AiAimTouchConfig aimConfig = devicePtr->aiAimTouchConfig();
                const QPointF anchorNorm = aimConfig.valid ? aimConfig.anchor : QPointF(0.76, 0.50);
                QJsonObject event;
                event.insert(QStringLiteral("commands"), commands.size());
                event.insert(QStringLiteral("deltas"), deltas.size());
                event.insert(QStringLiteral("totalDeltaNorm"), pointJson(totalDelta));
                event.insert(QStringLiteral("anchorNorm"), pointJson(anchorNorm));
                event.insert(QStringLiteral("finalNorm"), pointJson(finalNorm));
                event.insert(QStringLiteral("injector"), QStringLiteral("ai_view_control_delta"));
                event.insert(QStringLiteral("sign"), pointJson(QPointF(signX, signY)));
                event.insert(QStringLiteral("recordedTiming"), recordedTiming);
                event.insert(QStringLiteral("scale"), scale);
                event.insert(QStringLiteral("intervalMs"), intervalMs);
                QVector<QPointF> replayDeltas;
                QVector<int> replayIntervalsMs;
                replayDeltas.reserve(deltas.size());
                replayIntervalsMs.reserve(deltas.size());
                QPointF reverseTotalDelta;
                for (int i = deltas.size() - 1; i >= 0; --i) {
                    const ReplayDelta sample = deltas.at(i);
                    const QPointF reverseDelta = QPointF(sample.delta.x() * scale * signX,
                                                         sample.delta.y() * scale * signY);
                    replayDeltas.push_back(reverseDelta);
                    replayIntervalsMs.push_back(recordedTiming ? sample.intervalMs : intervalMs);
                    reverseTotalDelta += reverseDelta;
                }
                if (aggregate && (qAbs(reverseTotalDelta.x()) + qAbs(reverseTotalDelta.y()) > 1e-9)) {
                    replayDeltas.clear();
                    replayIntervalsMs.clear();
                    const QPointF chunk = reverseTotalDelta / static_cast<qreal>(aggregateSteps);
                    replayDeltas.reserve(aggregateSteps);
                    replayIntervalsMs.reserve(aggregateSteps);
                    for (int i = 0; i < aggregateSteps; ++i) {
                        replayDeltas.push_back(chunk);
                        replayIntervalsMs.push_back(intervalMs);
                    }
                }
                event.insert(QStringLiteral("replayDeltas"), replayDeltas.size());
                event.insert(QStringLiteral("reverseTotalDeltaNorm"), pointJson(reverseTotalDelta));
                event.insert(QStringLiteral("totalViewDeltaNorm"), pointJson(reverseTotalDelta));
                event.insert(QStringLiteral("aggregate"), aggregate);
                event.insert(QStringLiteral("aggregateSteps"), aggregateSteps);
                event.insert(QStringLiteral("settleMs"), settleMs);
                int replayDurationMs = 0;
                for (int dtMs : replayIntervalsMs) {
                    replayDurationMs += qMax(1, dtMs);
                }
                event.insert(QStringLiteral("durationMs"), replayDurationMs);
                devicePtr->setAiAimCoexistWithManualView(self->aiPanelAimCoexistWithFreeLook());
                const QSize replayFrameSize = self->m_frameSize.isValid() ? self->m_frameSize : self->size();
                const QSize replayShowSize = self->m_videoWidget ? self->m_videoWidget->size() : self->size();
                devicePtr->setAiAimControlActive(true, 0, replayFrameSize, replayShowSize);
                writeEvent(QStringLiteral("replay_ai_cmd_reverse_start"), event);

                int delayMs = 0;
                for (int i = 0; i < replayDeltas.size(); ++i) {
                    const QPointF replayDelta = replayDeltas.at(i);
                    QTimer::singleShot(delayMs, self, [self, devicePtr, replayDelta]() {
                        if (!self) {
                            return;
                        }
                        if (devicePtr) {
                            const QSize frameSize = self->m_frameSize.isValid() ? self->m_frameSize : self->size();
                            const QSize showSize = self->m_videoWidget ? self->m_videoWidget->size() : self->size();
                            devicePtr->postAiViewControlDelta(replayDelta, frameSize, showSize);
                        }
                    });
                    delayMs += i < replayIntervalsMs.size() ? qMax(1, replayIntervalsMs.at(i)) : intervalMs;
                }
                QTimer::singleShot(delayMs + settleMs, self, [self, devicePtr, writeEvent, writeSnapshot]() {
                    if (devicePtr) {
                        devicePtr->setAiAimCoexistWithManualView(self->aiPanelAimCoexistWithFreeLook());
                        const QSize frameSize = self->m_frameSize.isValid() ? self->m_frameSize : self->size();
                        const QSize showSize = self->m_videoWidget ? self->m_videoWidget->size() : self->size();
                        devicePtr->setAiAimControlActive(true, 0, frameSize, showSize);
                        devicePtr->setAiAimControlActive(false, 0, frameSize, showSize);
                    }
                    writeEvent(QStringLiteral("replay_ai_cmd_reverse_done"));
                    writeSnapshot(QStringLiteral("replay_ai_cmd_reverse_done"));
                });
            });
            continue;
        }

        QTimer::singleShot(atMs, this, [self, devicePtr, step, op, writeEvent, writeSnapshot]() {
            if (!self) {
                return;
            }

            if (op == QStringLiteral("snapshot")) {
                writeSnapshot(jsonString(step, QStringLiteral("label"), QStringLiteral("snapshot")));
                return;
            }

            if (op == QStringLiteral("keymap_active")) {
                if (devicePtr) {
                    const bool active = jsonBool(step, QStringLiteral("active"), true);
                    devicePtr->setCustomKeymapActive(active);
                    QJsonObject event;
                    event.insert(QStringLiteral("active"), devicePtr->isCurrentCustomKeymap());
                    writeEvent(QStringLiteral("keymap_active"), event);
                }
                return;
            }

            if (op == QStringLiteral("aim") || op == QStringLiteral("aim_hold")) {
                const bool held = jsonBool(step, QStringLiteral("held"), true);
                if (held && devicePtr) {
                    self->armAiAimControl(devicePtr);
                    self->startAiTouchControlTimer();
                } else {
                    self->disarmAiAimControl();
                }
                QJsonObject event;
                event.insert(QStringLiteral("held"), held);
                event.insert(QStringLiteral("loopHeld"), self->m_aiControlLoop ? self->m_aiControlLoop->aimHeld() : false);
                writeEvent(QStringLiteral("aim"), event);
                writeSnapshot(held ? QStringLiteral("aim_down") : QStringLiteral("aim_up"));
                return;
            }

            if (op == QStringLiteral("calib") || op == QStringLiteral("calibration")) {
                const QString action = jsonString(step, QStringLiteral("action"), QStringLiteral("start")).toLower();
                if (action == QStringLiteral("stop") || action == QStringLiteral("abort")) {
                    self->stopAiCalibrationPulse(true, QStringLiteral("probe calib stop"));
                } else {
                    self->startAiCalibrationPulse();
                }
                QJsonObject event;
                event.insert(QStringLiteral("action"), action);
                event.insert(QStringLiteral("active"), self->m_aiCalibrationPulse.active());
                event.insert(QStringLiteral("fingerDown"), self->m_aiCalibrationPulse.fingerDown());
                event.insert(QStringLiteral("matrixReady"), self->m_aiCalibrationPulse.matrixReady());
                event.insert(QStringLiteral("quality"), self->m_aiCalibrationPulse.quality());
                writeEvent(QStringLiteral("calib"), event);
                writeSnapshot(action == QStringLiteral("start")
                                  ? QStringLiteral("calib_start")
                                  : QStringLiteral("calib_stop"));
                return;
            }

            if (op == QStringLiteral("set_ai")) {
                const bool detection = jsonBool(step, QStringLiteral("detection"), self->aiPanelDetectionEnabled());
                const QString model = jsonString(step, QStringLiteral("model"), self->aiPanelModelPath());
                const double conf = jsonNumber(step, QStringLiteral("conf"), self->aiPanelConfidenceThreshold());
                const bool control = jsonBool(step, QStringLiteral("control"), self->aiPanelControlEnabled());
                const bool dryRun = jsonBool(step, QStringLiteral("dryRun"), self->aiPanelControlDryRunEnabled());
                const QString trigger = jsonString(step, QStringLiteral("trigger"), self->aiPanelAimTriggerKey());
                const QString priority = jsonString(step, QStringLiteral("priority"), self->aiPanelTargetPriority());
                const double gain = jsonNumber(step, QStringLiteral("gain"), self->aiPanelTouchGain());
                const double yGain = jsonNumber(step, QStringLiteral("yGain"), self->aiPanelTouchVerticalGain());
                const double iGain = jsonNumber(step, QStringLiteral("iGain"), self->aiPanelTouchIntegralGain());
                const double dGain = jsonNumber(step, QStringLiteral("dGain"), self->aiPanelTouchDerivativeGain());
                const double deadPx = jsonNumber(step, QStringLiteral("deadPx"), self->aiPanelTouchDeadzonePx());
                const double filterResponse = jsonNumber(step,
                                                         QStringLiteral("filterResponse"),
                                                         jsonNumber(step,
                                                                    QStringLiteral("fObs"),
                                                                    self->aiPanelFilterResponseScale()));
                const double predictionLead = jsonNumber(step,
                                                        QStringLiteral("predictionLead"),
                                                        jsonNumber(step,
                                                                   QStringLiteral("fLead"),
                                                                   self->aiPanelPredictionLeadScale()));
                const int lostPredictionFrames = jsonInt(step,
                                                         QStringLiteral("lostPredictionFrames"),
                                                         jsonInt(step,
                                                                 QStringLiteral("fLost"),
                                                                 self->aiPanelLostPredictionFrames()));
                const bool rawObservation = jsonBool(step,
                                                     QStringLiteral("rawObservation"),
                                                     jsonBool(step,
                                                              QStringLiteral("rawObs"),
                                                              jsonBool(step,
                                                                       QStringLiteral("fRaw"),
                                                                       self->aiPanelRawObservationEnabled())));
                const bool aimCoexist = jsonBool(step,
                                                 QStringLiteral("aimCoexistWithFreeLook"),
                                                 jsonBool(step,
                                                          QStringLiteral("coexist"),
                                                          self->aiPanelAimCoexistWithFreeLook()));
                self->setAiConfigPanelSettings(detection,
                                               model,
                                               conf,
                                               control,
                                               dryRun,
                                               trigger,
                                               aimCoexist,
                                               priority,
                                               gain,
                                               yGain,
                                               0.0,
                                               iGain,
                                               dGain,
                                               0.0,
                                               deadPx,
                                               filterResponse,
                                               predictionLead,
                                               lostPredictionFrames,
                                               rawObservation);
                self->emitAiConfigPanelChanged();
                QJsonObject event;
                event.insert(QStringLiteral("control"), control);
                event.insert(QStringLiteral("dryRun"), dryRun);
                event.insert(QStringLiteral("detection"), self->aiPanelDetectionEnabled());
                event.insert(QStringLiteral("model"), self->aiPanelModelPath());
                event.insert(QStringLiteral("gain"), gain);
                event.insert(QStringLiteral("deadPx"), deadPx);
                event.insert(QStringLiteral("filterResponse"), self->aiPanelFilterResponseScale());
                event.insert(QStringLiteral("predictionLead"), self->aiPanelPredictionLeadScale());
                event.insert(QStringLiteral("lostPredictionFrames"), self->aiPanelLostPredictionFrames());
                event.insert(QStringLiteral("rawObservation"), self->aiPanelRawObservationEnabled());
                event.insert(QStringLiteral("aimCoexistWithFreeLook"), self->aiPanelAimCoexistWithFreeLook());
                writeEvent(QStringLiteral("set_ai"), event);
                return;
            }

            if (op == QStringLiteral("ai_touch")) {
                if (!devicePtr) {
                    writeEvent(QStringLiteral("ai_touch_no_device"));
                    return;
                }
                const QString actionText = jsonString(step, QStringLiteral("action"), QStringLiteral("move")).toLower();
                qsc::TouchAction action = qsc::TouchAction::Move;
                if (actionText == QStringLiteral("down")) {
                    action = qsc::TouchAction::Down;
                } else if (actionText == QStringLiteral("up")) {
                    action = qsc::TouchAction::Up;
                }
                const QSize frameSize = self->m_frameSize.isValid() ? self->m_frameSize : self->size();
                QPointF framePoint(jsonNumber(step, QStringLiteral("x"), frameSize.width() * 0.5),
                                   jsonNumber(step, QStringLiteral("y"), frameSize.height() * 0.5));
                if (step.contains(QStringLiteral("normX")) || step.contains(QStringLiteral("normY"))) {
                    framePoint = QPointF(jsonNumber(step, QStringLiteral("normX"), 0.5) * frameSize.width(),
                                         jsonNumber(step, QStringLiteral("normY"), 0.5) * frameSize.height());
                }
                const float pressure = static_cast<float>(jsonNumber(step, QStringLiteral("pressure"), 0.18));
                devicePtr->postAiTouchEvent(action, framePoint, frameSize, pressure);
                QJsonObject event;
                event.insert(QStringLiteral("action"), actionText);
                event.insert(QStringLiteral("point"), pointJson(framePoint));
                event.insert(QStringLiteral("pressure"), pressure);
                writeEvent(QStringLiteral("ai_touch"), event);
                return;
            }

            QJsonObject event;
            event.insert(QStringLiteral("op"), op);
            writeEvent(QStringLiteral("unknown_op"), event);
        });
    }
}

void AiControlProbeRunner::recordViewControlDelta(const QPointF &touchDeltaNorm,
                                                  const QPointF &displacementPx,
                                                  bool matrixReady,
                                                  quint64 elapsedUs,
                                                  qint64 startNs,
                                                  qint64 endNs)
{
    const bool dedicatedProbeRequested =
        !QString::fromLocal8Bit(qgetenv("QTSCRCPY_AI_CONTROL_PROBE")).trimmed().isEmpty()
        || !QString::fromLocal8Bit(qgetenv("QTSCRCPY_AI_CONTROL_PROBE_SCRIPT")).trimmed().isEmpty();
    if (!qsc::diagnostics::systemLogEnabled() && !dedicatedProbeRequested) {
        return;
    }

    const QString probeOutputPath =
        QString::fromLocal8Bit(qgetenv("QTSCRCPY_AI_CONTROL_PROBE_OUTPUT")).trimmed();
    if (probeOutputPath.isEmpty()) {
        return;
    }

    QJsonArray delta;
    delta.append(touchDeltaNorm.x());
    delta.append(touchDeltaNorm.y());
    QJsonObject sample;
    sample.insert(QStringLiteral("kind"), QStringLiteral("view_delta"));
    sample.insert(QStringLiteral("deltaNorm"), delta);
    sample.insert(QStringLiteral("elapsedUs"), static_cast<double>(elapsedUs));
    sample.insert(QStringLiteral("tNs"), static_cast<double>(endNs));
    m_cmdReplay.push_back(sample);

    QFile probeFile(probeOutputPath);
    if (!probeFile.open(QIODevice::Append | QIODevice::Text)) {
        return;
    }
    QTextStream stream(&probeFile);
    stream << "{\"type\":\"view_control_delta\""
           << ",\"touchNorm\":[" << touchDeltaNorm.x() << "," << touchDeltaNorm.y() << "]"
           << ",\"displacementPx\":[" << displacementPx.x() << "," << displacementPx.y() << "]"
           << ",\"matrix\":" << (matrixReady ? "true" : "false")
           << ",\"elapsedUs\":" << elapsedUs
           << ",\"startNs\":" << startNs
           << ",\"endNs\":" << endNs
           << ",\"tracker\":\"observation_only\""
           << "}\n";
}
