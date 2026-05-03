#include "airecognitionprofile.h"

#include <QByteArray>

namespace AiRecognitionProfile {

namespace {

void setEnvValue(const char *name, const char *value)
{
    qputenv(name, QByteArray(value));
}

void unsetEnvValue(const char *name)
{
    qunsetenv(name);
}

} // namespace

QString stableProfileName()
{
    return QStringLiteral("stable-prepared-rgba");
}

QString defaultModelFileName()
{
    return QStringLiteral("best.onnx");
}

QString stableProfileSummary()
{
    return QStringLiteral("best.onnx + TensorRT FP16 + D3D11 prepared RGBA + full/center parallel + GPU preprocess + IO Binding + prepared batch2 disabled");
}

void applyDefaultProcessEnvironment()
{
#ifdef Q_OS_WIN32
    const QByteArray stableProfile = stableProfileName().toLatin1();
    QByteArray profile = qgetenv("QTSCRCPY_AI_PROFILE").trimmed().toLower();
    if (profile.isEmpty()) {
        profile = stableProfile;
        setEnvValue("QTSCRCPY_AI_PROFILE", stableProfile.constData());
    }
    if (profile != stableProfile) {
        return;
    }

    static const char *kExperimentalFlags[] = {
        "QTSCRCPY_VIDEO_D3D11_DECODER_SRV",
        "QTSCRCPY_AI_D3D11_DIRECT_SOURCE",
        "QTSCRCPY_AI_D3D11_NV12_DIRECT",
        "QTSCRCPY_AI_D3D11_NV12_SOURCE_DIRECT",
        "QTSCRCPY_AI_D3D11_NV12_PLANE_PREPARED",
        "QTSCRCPY_AI_CUDA_ARRAY_PREPROCESS",
        "QTSCRCPY_AI_BATCH2_STRICT",
        "QTSCRCPY_AI_TRT_BATCH2_PROFILE",
        "QTSCRCPY_AI_TRT_PROFILE_H",
        "QTSCRCPY_AI_TRT_PROFILE_W",
        "QTSCRCPY_AI_FORCE_CPU",
        "QTSCRCPY_AI_FORCE_CUDA",
        "QTSCRCPY_AI_FORCE_DML",
        "QTSCRCPY_AI_DISABLE_TRT",
        "QTSCRCPY_AI_DISABLE_GPU_PREPROCESS",
        "QTSCRCPY_AI_DISABLE_IO_BINDING"
    };
    for (const char *name : kExperimentalFlags) {
        unsetEnvValue(name);
    }

    setEnvValue("QTSCRCPY_VIDEO_HWDEC", "d3d11va");
    setEnvValue("QTSCRCPY_VIDEO_HWDEC_ZERO_COPY", "1");
    setEnvValue("QTSCRCPY_VIDEO_ENABLE_D3D11_RENDER", "1");
    setEnvValue("QTSCRCPY_AI_D3D11_PREPARED_INPUT", "1");
    setEnvValue("QTSCRCPY_AI_DISABLE_PREPARED_BATCH2", "1");
    setEnvValue("QTSCRCPY_AI_FORCE_TRT", "1");
    setEnvValue("QTSCRCPY_AI_TRT_FP16", "1");
#endif
}

} // namespace AiRecognitionProfile
