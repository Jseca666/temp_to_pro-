#include "aimodelcatalog.h"

#include "airecognitionprofile.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>

#include <onnxruntime_cxx_api.h>

namespace AiModelCatalog {

QString resolveWorkspaceRoot()
{
    QDir dir(QCoreApplication::applicationDirPath());
    while (true) {
        if (QFileInfo(dir.filePath(QStringLiteral("AGENTS.md"))).exists()) {
            return dir.absolutePath();
        }

        QDir parent = dir;
        if (!parent.cdUp() || parent.absolutePath() == dir.absolutePath()) {
            break;
        }
        dir = parent;
    }

    return QCoreApplication::applicationDirPath();
}

QString resolveAiModelDir()
{
    const QString requested = QString::fromLocal8Bit(qgetenv("QTSCRCPY_AI_MODEL_DIR")).trimmed();
    if (!requested.isEmpty() && QFileInfo(requested).isDir()) {
        return QDir(requested).absolutePath();
    }

    const QString workspaceCandidate = QDir(resolveWorkspaceRoot()).filePath(QStringLiteral("aicontrol/onnx"));
    if (QFileInfo(workspaceCandidate).isDir()) {
        return QDir(workspaceCandidate).absolutePath();
    }

    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("onnx"));
}

QString defaultModelFileName()
{
    return AiRecognitionProfile::defaultModelFileName();
}

QString resolveDefaultModelPath()
{
    const QFileInfo modelInfo(QDir(resolveAiModelDir()).filePath(defaultModelFileName()));
    if (modelInfo.exists() && modelInfo.isFile()) {
        return modelInfo.absoluteFilePath();
    }
    return QString();
}

QString resolvePreferredModelPath(const QString &requestedPath)
{
    const QString trimmed = requestedPath.trimmed();
    if (!trimmed.isEmpty()) {
        const QFileInfo requestedInfo(trimmed);
        if (requestedInfo.exists() && requestedInfo.isFile()) {
            return requestedInfo.absoluteFilePath();
        }
    }

    const QString defaultPath = resolveDefaultModelPath();
    if (!defaultPath.isEmpty()) {
        return defaultPath;
    }

    return trimmed;
}

QString simplifyModelProbeError(const QString &errorText)
{
    const QString trimmed = errorText.trimmed();
    if (trimmed.contains(QStringLiteral("EfficientNMS_TRT"), Qt::CaseInsensitive)
        || trimmed.contains(QStringLiteral("TensorRT"), Qt::CaseInsensitive)) {
        return QStringLiteral("requires TensorRT-specific EfficientNMS op");
    }
    if (trimmed.contains(QStringLiteral("unsupported"), Qt::CaseInsensitive)) {
        return trimmed;
    }
    return trimmed;
}

QString probeModelCompatibility(const QString &modelPath)
{
    const QFileInfo modelInfo(modelPath);
    if (!modelInfo.exists() || !modelInfo.isFile()) {
        return QStringLiteral("file missing");
    }

    try {
        static Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "QtScrcpyAiModelCatalogProbe");
        Ort::SessionOptions sessionOptions;
        sessionOptions.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        sessionOptions.SetIntraOpNumThreads(1);
        sessionOptions.SetInterOpNumThreads(1);
#if defined(Q_OS_WIN)
        const std::wstring absolutePath = modelInfo.absoluteFilePath().toStdWString();
        Ort::Session session(env, absolutePath.c_str(), sessionOptions);
#else
        const std::string absolutePath = modelInfo.absoluteFilePath().toStdString();
        Ort::Session session(env, absolutePath.c_str(), sessionOptions);
#endif
        return QString();
    } catch (const Ort::Exception &exception) {
        return simplifyModelProbeError(QString::fromUtf8(exception.what()));
    }
}

} // namespace AiModelCatalog
