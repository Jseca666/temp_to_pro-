#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <unordered_map>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <QTextStream>

#if defined(Q_OS_WIN)
#include <d3d10_1.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#endif

#include "aivisionobserver.h"
#include "diagnosticsloggate.h"
#include "../diagnostics/asyncboundedlogwriter.h"
#include "../render/d3d11sharedexecutionguard.h"

namespace {

struct RawDetection
{
    QRectF normalizedRect;
    float confidence = 0.0f;
    int classId = -1;
};

float clamp01(float value)
{
    return std::max(0.0f, std::min(1.0f, value));
}

int clampByte(int value)
{
    return std::max(0, std::min(255, value));
}

constexpr float kInputFillValue = 114.0f / 255.0f;
constexpr float kInv255 = 1.0f / 255.0f;
constexpr int kMaxRawFrameHoldFrames = 4;
constexpr qreal kRawFrameHoldIouGate = 0.15;
constexpr qreal kRawFrameHoldDistanceMin = 0.025;
constexpr qreal kRawFrameHoldDistanceScale = 0.85;
enum AiD3dPathKind
{
    AiD3dPathUnknown = 0,
    AiD3dPathSourceDirect = 1,
    AiD3dPathPreparedRgba = 2,
    AiD3dPathPreparedNv12Planes = 3,
    AiD3dPathDirectNv12Copy = 4,
    AiD3dPathLegacyRgbaCopy = 5,
};
std::atomic<quint64> g_nextAiVisionSessionId{1};
std::atomic<int> g_activeAiVisionObservers{0};

qint64 steadyClockNs(std::chrono::steady_clock::time_point time)
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(time.time_since_epoch()).count();
}

qint64 steadyNowNs()
{
    return steadyClockNs(std::chrono::steady_clock::now());
}

bool aiPipelineProbeEnabled()
{
    return qsc::diagnostics::systemLogEnabled();
}

void appendAiPipelineProbeLog(const QString &line, bool force = false)
{
    if (!force && !aiPipelineProbeEnabled()) {
        return;
    }
    qsc::diagnostics::enqueueLine(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("/transport_probe_live.log")),
                                  line,
                                  force);
}

QString aiD3dPathName(int path)
{
    switch (path) {
    case AiD3dPathSourceDirect:
        return QStringLiteral("source-direct");
    case AiD3dPathPreparedRgba:
        return QStringLiteral("prepared-rgba");
    case AiD3dPathPreparedNv12Planes:
        return QStringLiteral("prepared-nv12-planes");
    case AiD3dPathDirectNv12Copy:
        return QStringLiteral("direct-nv12-copy");
    case AiD3dPathLegacyRgbaCopy:
        return QStringLiteral("legacy-rgba-copy");
    default:
        break;
    }
    return QStringLiteral("unknown");
}

struct YuvLookupTables
{
    int y[256];
    int rv[256];
    int gu[256];
    int gv[256];
    int bu[256];
    float normalized[256];

    YuvLookupTables()
    {
        for (int value = 0; value < 256; ++value) {
            y[value] = 298 * (value - 16) + 128;
            rv[value] = 409 * (value - 128);
            gu[value] = -100 * (value - 128);
            gv[value] = -208 * (value - 128);
            bu[value] = 516 * (value - 128);
            normalized[value] = value * kInv255;
        }
    }
};

const YuvLookupTables &yuvLookupTables()
{
    static const YuvLookupTables tables;
    return tables;
}

template <typename Pixel>
void fillLetterboxPadding(Pixel *data, size_t modelWidth, size_t modelHeight, int padLeft, int padTop,
                          int resizedWidth, int resizedHeight, Pixel fillValue)
{
    if (!data || modelWidth == 0 || modelHeight == 0) {
        return;
    }

    const size_t planeSize = modelWidth * modelHeight;
    const int modelWidthInt = static_cast<int>(modelWidth);
    const int modelHeightInt = static_cast<int>(modelHeight);
    const int contentTop = std::max(0, std::min(modelHeightInt, padTop));
    const int contentBottom = std::max(contentTop, std::min(modelHeightInt, padTop + resizedHeight));
    const int contentLeft = std::max(0, std::min(modelWidthInt, padLeft));
    const int contentRight = std::max(contentLeft, std::min(modelWidthInt, padLeft + resizedWidth));

    for (int channel = 0; channel < 3; ++channel) {
        Pixel *plane = data + static_cast<size_t>(channel) * planeSize;
        std::fill(plane, plane + static_cast<size_t>(contentTop) * modelWidth, fillValue);
        std::fill(plane + static_cast<size_t>(contentBottom) * modelWidth, plane + planeSize, fillValue);

        if (contentLeft == 0 && contentRight == modelWidthInt) {
            continue;
        }
        for (int y = contentTop; y < contentBottom; ++y) {
            Pixel *row = plane + static_cast<size_t>(y) * modelWidth;
            std::fill(row, row + contentLeft, fillValue);
            std::fill(row + contentRight, row + modelWidthInt, fillValue);
        }
    }
}

float sigmoid(float value)
{
    if (value >= 0.0f) {
        const float expValue = std::exp(-value);
        return 1.0f / (1.0f + expValue);
    }
    const float expValue = std::exp(value);
    return expValue / (1.0f + expValue);
}

float normalizeScore(float value)
{
    if (value < 0.0f || value > 1.0f) {
        return sigmoid(value);
    }
    return value;
}

double elapsedMs(const QElapsedTimer &timer)
{
    return static_cast<double>(timer.nsecsElapsed()) / 1000000.0;
}

QString formatShape(const std::vector<int64_t> &shape)
{
    QStringList parts;
    for (const int64_t dim : shape) {
        parts.append(QString::number(dim));
    }
    return parts.join(QStringLiteral("x"));
}

QString compactDiagnostic(QString text, int maxLength = 120)
{
    text.replace(QLatin1Char('\r'), QLatin1Char(' '));
    text.replace(QLatin1Char('\n'), QLatin1Char(' '));
    text = text.simplified();
    if (text.size() > maxLength) {
        text = text.left(maxLength - 3) + QStringLiteral("...");
    }
    return text;
}

#if defined(Q_OS_WIN)
using CudaError = int;
using CudaStream = void *;
using CudaGraphicsResource = void *;
using CudaArray = void *;
using CudaTextureObject = unsigned long long;

constexpr CudaError kCudaSuccess = 0;
constexpr unsigned int kCudaStreamNonBlocking = 1;
constexpr unsigned int kCudaGraphicsRegisterFlagsNone = 0;
constexpr unsigned int kCudaGraphicsRegisterFlagsReadOnly = 1;
constexpr int kCudaMemcpyHostToDevice = 1;
constexpr int kCudaMemcpyDeviceToHost = 2;
constexpr int kCudaMemcpyDeviceToDevice = 3;
constexpr int kCudaResourceTypeArray = 0;
constexpr int kCudaAddressModeClamp = 1;
constexpr int kCudaFilterModePoint = 0;
constexpr int kCudaReadModeElementType = 0;
constexpr int kCudaReadModeNormalizedFloat = 1;

struct CudaChannelFormatDesc
{
    int x = 0;
    int y = 0;
    int z = 0;
    int w = 0;
    int f = 0;
};

struct CudaResourceDesc
{
    int resType = 0;
    union
    {
        struct
        {
            CudaArray array;
        } array;
        struct
        {
            void *mipmap;
        } mipmap;
        struct
        {
            void *devPtr;
            CudaChannelFormatDesc desc;
            size_t sizeInBytes;
        } linear;
        struct
        {
            void *devPtr;
            CudaChannelFormatDesc desc;
            size_t width;
            size_t height;
            size_t pitchInBytes;
        } pitch2D;
        int reserved[32];
    } res;
};

struct CudaTextureDesc
{
    int addressMode[3] = { 0, 0, 0 };
    int filterMode = 0;
    int readMode = 0;
    int sRGB = 0;
    int normalizedCoords = 0;
    unsigned int maxAnisotropy = 0;
    int mipmapFilterMode = 0;
    float mipmapLevelBias = 0.0f;
    float minMipmapLevelClamp = 0.0f;
    float maxMipmapLevelClamp = 0.0f;
    float borderColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    int reserved[12] = {};
};

struct CudaRuntimeApi
{
    using CudaMallocFn = CudaError(__stdcall *)(void **, size_t);
    using CudaFreeFn = CudaError(__stdcall *)(void *);
    using CudaHostAllocFn = CudaError(__stdcall *)(void **, size_t, unsigned int);
    using CudaFreeHostFn = CudaError(__stdcall *)(void *);
    using CudaMemcpyAsyncFn = CudaError(__stdcall *)(void *, const void *, size_t, int, CudaStream);
    using CudaMemcpy2DFromArrayAsyncFn = CudaError(__stdcall *)(void *, size_t, CudaArray, size_t, size_t,
                                                                size_t, size_t, int, CudaStream);
    using CudaSetDeviceFn = CudaError(__stdcall *)(int);
    using CudaStreamCreateWithFlagsFn = CudaError(__stdcall *)(CudaStream *, unsigned int);
    using CudaStreamSynchronizeFn = CudaError(__stdcall *)(CudaStream);
    using CudaStreamDestroyFn = CudaError(__stdcall *)(CudaStream);
    using CudaGraphicsD3D11RegisterResourceFn = CudaError(__stdcall *)(CudaGraphicsResource *, void *, unsigned int);
    using CudaGraphicsUnregisterResourceFn = CudaError(__stdcall *)(CudaGraphicsResource);
    using CudaGraphicsMapResourcesFn = CudaError(__stdcall *)(int, CudaGraphicsResource *, CudaStream);
    using CudaGraphicsUnmapResourcesFn = CudaError(__stdcall *)(int, CudaGraphicsResource *, CudaStream);
    using CudaGraphicsSubResourceGetMappedArrayFn = CudaError(__stdcall *)(CudaArray *, CudaGraphicsResource, unsigned int, unsigned int);
    using CudaD3D11SetDirect3DDeviceFn = CudaError(__stdcall *)(void *, int);
    using CudaCreateTextureObjectFn = CudaError(__stdcall *)(CudaTextureObject *, const CudaResourceDesc *,
                                                             const CudaTextureDesc *, const void *);
    using CudaDestroyTextureObjectFn = CudaError(__stdcall *)(CudaTextureObject);
    using CudaGetErrorStringFn = const char *(__stdcall *)(CudaError);

    QLibrary library;
    std::mutex mutex;
    bool attempted = false;
    bool loaded = false;
    CudaMallocFn cudaMalloc = nullptr;
    CudaFreeFn cudaFree = nullptr;
    CudaHostAllocFn cudaHostAlloc = nullptr;
    CudaFreeHostFn cudaFreeHost = nullptr;
    CudaMemcpyAsyncFn cudaMemcpyAsync = nullptr;
    CudaMemcpy2DFromArrayAsyncFn cudaMemcpy2DFromArrayAsync = nullptr;
    CudaSetDeviceFn cudaSetDevice = nullptr;
    CudaStreamCreateWithFlagsFn cudaStreamCreateWithFlags = nullptr;
    CudaStreamSynchronizeFn cudaStreamSynchronize = nullptr;
    CudaStreamDestroyFn cudaStreamDestroy = nullptr;
    CudaGraphicsD3D11RegisterResourceFn cudaGraphicsD3D11RegisterResource = nullptr;
    CudaGraphicsUnregisterResourceFn cudaGraphicsUnregisterResource = nullptr;
    CudaGraphicsMapResourcesFn cudaGraphicsMapResources = nullptr;
    CudaGraphicsUnmapResourcesFn cudaGraphicsUnmapResources = nullptr;
    CudaGraphicsSubResourceGetMappedArrayFn cudaGraphicsSubResourceGetMappedArray = nullptr;
    CudaD3D11SetDirect3DDeviceFn cudaD3D11SetDirect3DDevice = nullptr;
    CudaCreateTextureObjectFn cudaCreateTextureObject = nullptr;
    CudaDestroyTextureObjectFn cudaDestroyTextureObject = nullptr;
    CudaGetErrorStringFn cudaGetErrorString = nullptr;

    bool ensureLoaded(QString *errorText)
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (loaded) {
            return true;
        }
        if (attempted) {
            if (errorText) {
                *errorText = QStringLiteral("cudart64_12.dll was not loaded");
            }
            return false;
        }
        attempted = true;
        library.setFileName(QStringLiteral("cudart64_12.dll"));
        if (!library.load()) {
            if (errorText) {
                *errorText = QStringLiteral("load cudart64_12.dll failed: %1").arg(library.errorString());
            }
            return false;
        }

        cudaMalloc = reinterpret_cast<CudaMallocFn>(library.resolve("cudaMalloc"));
        cudaFree = reinterpret_cast<CudaFreeFn>(library.resolve("cudaFree"));
        cudaHostAlloc = reinterpret_cast<CudaHostAllocFn>(library.resolve("cudaHostAlloc"));
        cudaFreeHost = reinterpret_cast<CudaFreeHostFn>(library.resolve("cudaFreeHost"));
        cudaMemcpyAsync = reinterpret_cast<CudaMemcpyAsyncFn>(library.resolve("cudaMemcpyAsync"));
        cudaMemcpy2DFromArrayAsync =
            reinterpret_cast<CudaMemcpy2DFromArrayAsyncFn>(library.resolve("cudaMemcpy2DFromArrayAsync"));
        cudaSetDevice = reinterpret_cast<CudaSetDeviceFn>(library.resolve("cudaSetDevice"));
        cudaStreamCreateWithFlags =
            reinterpret_cast<CudaStreamCreateWithFlagsFn>(library.resolve("cudaStreamCreateWithFlags"));
        cudaStreamSynchronize = reinterpret_cast<CudaStreamSynchronizeFn>(library.resolve("cudaStreamSynchronize"));
        cudaStreamDestroy = reinterpret_cast<CudaStreamDestroyFn>(library.resolve("cudaStreamDestroy"));
        cudaGraphicsD3D11RegisterResource = reinterpret_cast<CudaGraphicsD3D11RegisterResourceFn>(
            library.resolve("cudaGraphicsD3D11RegisterResource"));
        cudaGraphicsUnregisterResource = reinterpret_cast<CudaGraphicsUnregisterResourceFn>(
            library.resolve("cudaGraphicsUnregisterResource"));
        cudaGraphicsMapResources =
            reinterpret_cast<CudaGraphicsMapResourcesFn>(library.resolve("cudaGraphicsMapResources"));
        cudaGraphicsUnmapResources =
            reinterpret_cast<CudaGraphicsUnmapResourcesFn>(library.resolve("cudaGraphicsUnmapResources"));
        cudaGraphicsSubResourceGetMappedArray = reinterpret_cast<CudaGraphicsSubResourceGetMappedArrayFn>(
            library.resolve("cudaGraphicsSubResourceGetMappedArray"));
        cudaD3D11SetDirect3DDevice = reinterpret_cast<CudaD3D11SetDirect3DDeviceFn>(
            library.resolve("cudaD3D11SetDirect3DDevice"));
        cudaCreateTextureObject =
            reinterpret_cast<CudaCreateTextureObjectFn>(library.resolve("cudaCreateTextureObject"));
        cudaDestroyTextureObject =
            reinterpret_cast<CudaDestroyTextureObjectFn>(library.resolve("cudaDestroyTextureObject"));
        cudaGetErrorString = reinterpret_cast<CudaGetErrorStringFn>(library.resolve("cudaGetErrorString"));

        loaded = cudaMalloc && cudaFree && cudaHostAlloc && cudaFreeHost && cudaMemcpyAsync && cudaSetDevice && cudaStreamCreateWithFlags
                 && cudaStreamSynchronize && cudaStreamDestroy && cudaGetErrorString;
        if (!loaded && errorText) {
            *errorText = QStringLiteral("cudart64_12.dll is missing required symbols");
        }
        return loaded;
    }

    bool hasD3D11Interop() const
    {
        return cudaGraphicsD3D11RegisterResource
            && cudaGraphicsUnregisterResource
            && cudaGraphicsMapResources
            && cudaGraphicsUnmapResources
            && cudaGraphicsSubResourceGetMappedArray
            && cudaMemcpy2DFromArrayAsync
            && cudaD3D11SetDirect3DDevice;
    }

    bool hasTextureObjectInterop() const
    {
        return hasD3D11Interop() && cudaCreateTextureObject && cudaDestroyTextureObject;
    }

    QString errorString(const char *operation, CudaError error) const
    {
        const char *message = cudaGetErrorString ? cudaGetErrorString(error) : "unknown CUDA error";
        return QStringLiteral("%1 failed: %2").arg(QString::fromLatin1(operation), QString::fromUtf8(message));
    }
};

CudaRuntimeApi &cudaRuntimeApi()
{
    static CudaRuntimeApi api;
    return api;
}

using CuResult = int;
using CuDevice = int;
using CuContext = void *;
using CuModule = void *;
using CuFunction = void *;

constexpr CuResult kCuSuccess = 0;

struct CudaDriverApi
{
    using CuInitFn = CuResult(__stdcall *)(unsigned int);
    using CuDeviceGetFn = CuResult(__stdcall *)(CuDevice *, int);
    using CuDeviceComputeCapabilityFn = CuResult(__stdcall *)(int *, int *, CuDevice);
    using CuCtxGetCurrentFn = CuResult(__stdcall *)(CuContext *);
    using CuCtxSetCurrentFn = CuResult(__stdcall *)(CuContext);
    using CuDevicePrimaryCtxRetainFn = CuResult(__stdcall *)(CuContext *, CuDevice);
    using CuModuleLoadDataExFn = CuResult(__stdcall *)(CuModule *, const void *, unsigned int, void *, void **);
    using CuModuleGetFunctionFn = CuResult(__stdcall *)(CuFunction *, CuModule, const char *);
    using CuModuleUnloadFn = CuResult(__stdcall *)(CuModule);
    using CuLaunchKernelFn = CuResult(__stdcall *)(CuFunction, unsigned int, unsigned int, unsigned int,
                                                   unsigned int, unsigned int, unsigned int,
                                                   unsigned int, void *, void **, void **);
    using CuGetErrorStringFn = CuResult(__stdcall *)(CuResult, const char **);

    QLibrary library;
    std::mutex mutex;
    bool attempted = false;
    bool loaded = false;
    bool contextReady = false;
    CuInitFn cuInit = nullptr;
    CuDeviceGetFn cuDeviceGet = nullptr;
    CuDeviceComputeCapabilityFn cuDeviceComputeCapability = nullptr;
    CuCtxGetCurrentFn cuCtxGetCurrent = nullptr;
    CuCtxSetCurrentFn cuCtxSetCurrent = nullptr;
    CuDevicePrimaryCtxRetainFn cuDevicePrimaryCtxRetain = nullptr;
    CuModuleLoadDataExFn cuModuleLoadDataEx = nullptr;
    CuModuleGetFunctionFn cuModuleGetFunction = nullptr;
    CuModuleUnloadFn cuModuleUnload = nullptr;
    CuLaunchKernelFn cuLaunchKernel = nullptr;
    CuGetErrorStringFn cuGetErrorString = nullptr;
    CuDevice device = 0;
    CuContext context = nullptr;
    int computeMajor = 0;
    int computeMinor = 0;

    bool ensureLoaded(QString *errorText)
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (loaded) {
            return true;
        }
        if (attempted) {
            if (errorText) {
                *errorText = QStringLiteral("nvcuda.dll was not loaded");
            }
            return false;
        }
        attempted = true;
        library.setFileName(QStringLiteral("nvcuda.dll"));
        if (!library.load()) {
            if (errorText) {
                *errorText = QStringLiteral("load nvcuda.dll failed: %1").arg(library.errorString());
            }
            return false;
        }

        cuInit = reinterpret_cast<CuInitFn>(library.resolve("cuInit"));
        cuDeviceGet = reinterpret_cast<CuDeviceGetFn>(library.resolve("cuDeviceGet"));
        cuDeviceComputeCapability =
            reinterpret_cast<CuDeviceComputeCapabilityFn>(library.resolve("cuDeviceComputeCapability"));
        cuCtxGetCurrent = reinterpret_cast<CuCtxGetCurrentFn>(library.resolve("cuCtxGetCurrent"));
        cuCtxSetCurrent = reinterpret_cast<CuCtxSetCurrentFn>(library.resolve("cuCtxSetCurrent"));
        cuDevicePrimaryCtxRetain =
            reinterpret_cast<CuDevicePrimaryCtxRetainFn>(library.resolve("cuDevicePrimaryCtxRetain"));
        cuModuleLoadDataEx = reinterpret_cast<CuModuleLoadDataExFn>(library.resolve("cuModuleLoadDataEx"));
        cuModuleGetFunction = reinterpret_cast<CuModuleGetFunctionFn>(library.resolve("cuModuleGetFunction"));
        cuModuleUnload = reinterpret_cast<CuModuleUnloadFn>(library.resolve("cuModuleUnload"));
        cuLaunchKernel = reinterpret_cast<CuLaunchKernelFn>(library.resolve("cuLaunchKernel"));
        cuGetErrorString = reinterpret_cast<CuGetErrorStringFn>(library.resolve("cuGetErrorString"));

        loaded = cuInit && cuDeviceGet && cuDeviceComputeCapability && cuCtxGetCurrent
                 && cuCtxSetCurrent && cuDevicePrimaryCtxRetain && cuModuleLoadDataEx
                 && cuModuleGetFunction && cuModuleUnload && cuLaunchKernel && cuGetErrorString;
        if (!loaded && errorText) {
            *errorText = QStringLiteral("nvcuda.dll is missing required symbols");
        }
        return loaded;
    }

    QString errorString(const char *operation, CuResult result) const
    {
        const char *message = nullptr;
        if (cuGetErrorString) {
            cuGetErrorString(result, &message);
        }
        return QStringLiteral("%1 failed: %2")
            .arg(QString::fromLatin1(operation),
                 QString::fromUtf8(message ? message : "unknown CUDA driver error"));
    }

    bool ensureContext(int *major, int *minor, QString *errorText)
    {
        if (!ensureLoaded(errorText)) {
            return false;
        }

        std::lock_guard<std::mutex> guard(mutex);
        if (contextReady) {
            if (major) {
                *major = computeMajor;
            }
            if (minor) {
                *minor = computeMinor;
            }
            return true;
        }

        CuResult result = cuInit(0);
        if (result != kCuSuccess) {
            if (errorText) {
                *errorText = errorString("cuInit", result);
            }
            return false;
        }
        result = cuDeviceGet(&device, 0);
        if (result != kCuSuccess) {
            if (errorText) {
                *errorText = errorString("cuDeviceGet", result);
            }
            return false;
        }
        cuDeviceComputeCapability(&computeMajor, &computeMinor, device);

        result = cuCtxGetCurrent(&context);
        if (result != kCuSuccess) {
            if (errorText) {
                *errorText = errorString("cuCtxGetCurrent", result);
            }
            return false;
        }
        if (!context) {
            result = cuDevicePrimaryCtxRetain(&context, device);
            if (result != kCuSuccess) {
                if (errorText) {
                    *errorText = errorString("cuDevicePrimaryCtxRetain", result);
                }
                return false;
            }
            result = cuCtxSetCurrent(context);
            if (result != kCuSuccess) {
                if (errorText) {
                    *errorText = errorString("cuCtxSetCurrent", result);
                }
                return false;
            }
        }

        contextReady = true;
        if (major) {
            *major = computeMajor;
        }
        if (minor) {
            *minor = computeMinor;
        }
        return true;
    }
};

CudaDriverApi &cudaDriverApi()
{
    static CudaDriverApi api;
    return api;
}

struct NvrtcApi
{
    using Program = void *;
    using Result = int;
    using GetErrorStringFn = const char *(*)(Result);
    using VersionFn = Result (*)(int *, int *);
    using CreateProgramFn = Result (*)(Program *, const char *, const char *, int, const char *const *, const char *const *);
    using CompileProgramFn = Result (*)(Program, int, const char *const *);
    using GetProgramLogSizeFn = Result (*)(Program, size_t *);
    using GetProgramLogFn = Result (*)(Program, char *);
    using GetPtxSizeFn = Result (*)(Program, size_t *);
    using GetPtxFn = Result (*)(Program, char *);
    using DestroyProgramFn = Result (*)(Program *);

    QLibrary library;
    std::mutex mutex;
    bool attempted = false;
    bool loaded = false;
    GetErrorStringFn nvrtcGetErrorString = nullptr;
    VersionFn nvrtcVersion = nullptr;
    CreateProgramFn nvrtcCreateProgram = nullptr;
    CompileProgramFn nvrtcCompileProgram = nullptr;
    GetProgramLogSizeFn nvrtcGetProgramLogSize = nullptr;
    GetProgramLogFn nvrtcGetProgramLog = nullptr;
    GetPtxSizeFn nvrtcGetPTXSize = nullptr;
    GetPtxFn nvrtcGetPTX = nullptr;
    DestroyProgramFn nvrtcDestroyProgram = nullptr;

    bool ensureLoaded(QString *errorText)
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (loaded) {
            return true;
        }
        if (attempted) {
            if (errorText) {
                *errorText = QStringLiteral("nvrtc64_120_0.dll was not loaded");
            }
            return false;
        }
        attempted = true;
        library.setFileName(QStringLiteral("nvrtc64_120_0.dll"));
        if (!library.load()) {
            if (errorText) {
                *errorText = QStringLiteral("load nvrtc64_120_0.dll failed: %1").arg(library.errorString());
            }
            return false;
        }

        nvrtcGetErrorString = reinterpret_cast<GetErrorStringFn>(library.resolve("nvrtcGetErrorString"));
        nvrtcVersion = reinterpret_cast<VersionFn>(library.resolve("nvrtcVersion"));
        nvrtcCreateProgram = reinterpret_cast<CreateProgramFn>(library.resolve("nvrtcCreateProgram"));
        nvrtcCompileProgram = reinterpret_cast<CompileProgramFn>(library.resolve("nvrtcCompileProgram"));
        nvrtcGetProgramLogSize = reinterpret_cast<GetProgramLogSizeFn>(library.resolve("nvrtcGetProgramLogSize"));
        nvrtcGetProgramLog = reinterpret_cast<GetProgramLogFn>(library.resolve("nvrtcGetProgramLog"));
        nvrtcGetPTXSize = reinterpret_cast<GetPtxSizeFn>(library.resolve("nvrtcGetPTXSize"));
        nvrtcGetPTX = reinterpret_cast<GetPtxFn>(library.resolve("nvrtcGetPTX"));
        nvrtcDestroyProgram = reinterpret_cast<DestroyProgramFn>(library.resolve("nvrtcDestroyProgram"));

        loaded = nvrtcGetErrorString && nvrtcVersion && nvrtcCreateProgram && nvrtcCompileProgram
                 && nvrtcGetProgramLogSize && nvrtcGetProgramLog && nvrtcGetPTXSize
                 && nvrtcGetPTX && nvrtcDestroyProgram;
        if (!loaded && errorText) {
            *errorText = QStringLiteral("nvrtc64_120_0.dll is missing required symbols");
        }
        return loaded;
    }

    QString errorString(const char *operation, Result result) const
    {
        const char *message = nvrtcGetErrorString ? nvrtcGetErrorString(result) : "unknown NVRTC error";
        return QStringLiteral("%1 failed: %2").arg(QString::fromLatin1(operation), QString::fromUtf8(message));
    }

    bool compileToPtx(const char *source, int computeMajor, int computeMinor, QByteArray *ptx, QString *errorText)
    {
        if (!ensureLoaded(errorText) || !source || !ptx) {
            return false;
        }

        Program program = nullptr;
        Result result = nvrtcCreateProgram(&program, source, "qtscrcpy_ai_preprocess.cu", 0, nullptr, nullptr);
        if (result != 0) {
            if (errorText) {
                *errorText = errorString("nvrtcCreateProgram", result);
            }
            return false;
        }

        QByteArray archOption = QStringLiteral("--gpu-architecture=compute_%1%2")
                                    .arg(std::max(5, computeMajor))
                                    .arg(std::max(0, computeMinor))
                                    .toLatin1();
        const char *options[] = {
            "--std=c++11",
            "--use_fast_math",
            archOption.constData(),
        };
        result = nvrtcCompileProgram(program, 3, options);

        QByteArray compileLog;
        size_t logSize = 0;
        if (nvrtcGetProgramLogSize(program, &logSize) == 0 && logSize > 1) {
            compileLog.resize(static_cast<int>(logSize));
            nvrtcGetProgramLog(program, compileLog.data());
        }

        if (result != 0) {
            if (errorText) {
                *errorText = QStringLiteral("%1: %2")
                                 .arg(errorString("nvrtcCompileProgram", result),
                                      QString::fromUtf8(compileLog.constData()).simplified());
            }
            nvrtcDestroyProgram(&program);
            return false;
        }

        size_t ptxSize = 0;
        result = nvrtcGetPTXSize(program, &ptxSize);
        if (result != 0 || ptxSize == 0) {
            if (errorText) {
                *errorText = errorString("nvrtcGetPTXSize", result);
            }
            nvrtcDestroyProgram(&program);
            return false;
        }
        ptx->resize(static_cast<int>(ptxSize));
        result = nvrtcGetPTX(program, ptx->data());
        nvrtcDestroyProgram(&program);
        if (result != 0) {
            if (errorText) {
                *errorText = errorString("nvrtcGetPTX", result);
            }
            return false;
        }
        return true;
    }
};

NvrtcApi &nvrtcApi()
{
    static NvrtcApi api;
    return api;
}

const char *const kCudaPreprocessSource = R"CUDA(
__device__ __forceinline__ int clamp_byte(int value)
{
    return value < 0 ? 0 : (value > 255 ? 255 : value);
}

extern "C" __global__ void preprocessYuv420ToNchwFloat(
    const unsigned char *yPlane,
    const unsigned char *uPlane,
    const unsigned char *vPlane,
    int frameWidth,
    int frameHeight,
    int linesizeY,
    int linesizeU,
    int linesizeV,
    int regionLeft,
    int regionTop,
    int regionWidth,
    int regionHeight,
    int modelWidth,
    int modelHeight,
    int padLeft,
    int padTop,
    int resizedWidth,
    int resizedHeight,
    float invScale,
    float *output)
{
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= modelWidth || y >= modelHeight) {
        return;
    }

    const int planeSize = modelWidth * modelHeight;
    const int index = y * modelWidth + x;
    const float fillValue = 0.4470588235294118f;

    if (x < padLeft || x >= padLeft + resizedWidth || y < padTop || y >= padTop + resizedHeight) {
        output[index] = fillValue;
        output[planeSize + index] = fillValue;
        output[planeSize * 2 + index] = fillValue;
        return;
    }

    int cropX = (int)((float)(x - padLeft) * invScale);
    int cropY = (int)((float)(y - padTop) * invScale);
    cropX = cropX < 0 ? 0 : (cropX >= regionWidth ? regionWidth - 1 : cropX);
    cropY = cropY < 0 ? 0 : (cropY >= regionHeight ? regionHeight - 1 : cropY);

    const int srcX = regionLeft + cropX;
    const int srcY = regionTop + cropY;
    if (srcX < 0 || srcX >= frameWidth || srcY < 0 || srcY >= frameHeight) {
        output[index] = fillValue;
        output[planeSize + index] = fillValue;
        output[planeSize * 2 + index] = fillValue;
        return;
    }

    const int uvX = srcX >> 1;
    const int uvY = srcY >> 1;
    const int yValue = (int)yPlane[srcY * linesizeY + srcX];
    const int uValue = (int)uPlane[uvY * linesizeU + uvX];
    const int vValue = (int)vPlane[uvY * linesizeV + uvX];
    const int yTerm = 298 * (yValue - 16) + 128;
    const int r = clamp_byte((yTerm + 409 * (vValue - 128)) >> 8);
    const int g = clamp_byte((yTerm - 100 * (uValue - 128) - 208 * (vValue - 128)) >> 8);
    const int b = clamp_byte((yTerm + 516 * (uValue - 128)) >> 8);
    const float inv255 = 0.00392156862745098f;
    output[index] = (float)r * inv255;
    output[planeSize + index] = (float)g * inv255;
    output[planeSize * 2 + index] = (float)b * inv255;
}

extern "C" __global__ void preprocessNv12ToNchwFloat(
    const unsigned char *yPlane,
    const unsigned char *uvPlane,
    int frameWidth,
    int frameHeight,
    int linesizeY,
    int linesizeUV,
    int regionLeft,
    int regionTop,
    int regionWidth,
    int regionHeight,
    int modelWidth,
    int modelHeight,
    int padLeft,
    int padTop,
    int resizedWidth,
    int resizedHeight,
    float invScale,
    float *output)
{
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= modelWidth || y >= modelHeight) {
        return;
    }

    const int planeSize = modelWidth * modelHeight;
    const int index = y * modelWidth + x;
    const float fillValue = 0.4470588235294118f;

    if (x < padLeft || x >= padLeft + resizedWidth || y < padTop || y >= padTop + resizedHeight) {
        output[index] = fillValue;
        output[planeSize + index] = fillValue;
        output[planeSize * 2 + index] = fillValue;
        return;
    }

    int cropX = (int)((float)(x - padLeft) * invScale);
    int cropY = (int)((float)(y - padTop) * invScale);
    cropX = cropX < 0 ? 0 : (cropX >= regionWidth ? regionWidth - 1 : cropX);
    cropY = cropY < 0 ? 0 : (cropY >= regionHeight ? regionHeight - 1 : cropY);

    const int srcX = regionLeft + cropX;
    const int srcY = regionTop + cropY;
    if (srcX < 0 || srcX >= frameWidth || srcY < 0 || srcY >= frameHeight || linesizeUV <= 0) {
        output[index] = fillValue;
        output[planeSize + index] = fillValue;
        output[planeSize * 2 + index] = fillValue;
        return;
    }

    const int uvX = (srcX >> 1) << 1;
    const int uvY = srcY >> 1;
    const int yValue = (int)yPlane[srcY * linesizeY + srcX];
    const int uValue = (int)uvPlane[uvY * linesizeUV + uvX];
    const int vValue = (int)uvPlane[uvY * linesizeUV + uvX + 1];
    const int yTerm = 298 * (yValue - 16) + 128;
    const int r = clamp_byte((yTerm + 409 * (vValue - 128)) >> 8);
    const int g = clamp_byte((yTerm - 100 * (uValue - 128) - 208 * (vValue - 128)) >> 8);
    const int b = clamp_byte((yTerm + 516 * (uValue - 128)) >> 8);
    const float inv255 = 0.00392156862745098f;
    output[index] = (float)r * inv255;
    output[planeSize + index] = (float)g * inv255;
    output[planeSize * 2 + index] = (float)b * inv255;
}

extern "C" __global__ void preprocessRgbaToNchwFloat(
    const unsigned char *rgbaPlane,
    int frameWidth,
    int frameHeight,
    int linesizeRgba,
    int regionLeft,
    int regionTop,
    int regionWidth,
    int regionHeight,
    int modelWidth,
    int modelHeight,
    int padLeft,
    int padTop,
    int resizedWidth,
    int resizedHeight,
    float invScale,
    float *output)
{
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= modelWidth || y >= modelHeight) {
        return;
    }

    const int planeSize = modelWidth * modelHeight;
    const int index = y * modelWidth + x;
    const float fillValue = 0.4470588235294118f;

    if (x < padLeft || x >= padLeft + resizedWidth || y < padTop || y >= padTop + resizedHeight) {
        output[index] = fillValue;
        output[planeSize + index] = fillValue;
        output[planeSize * 2 + index] = fillValue;
        return;
    }

    int cropX = (int)((float)(x - padLeft) * invScale);
    int cropY = (int)((float)(y - padTop) * invScale);
    cropX = cropX < 0 ? 0 : (cropX >= regionWidth ? regionWidth - 1 : cropX);
    cropY = cropY < 0 ? 0 : (cropY >= regionHeight ? regionHeight - 1 : cropY);

    const int srcX = regionLeft + cropX;
    const int srcY = regionTop + cropY;
    if (srcX < 0 || srcX >= frameWidth || srcY < 0 || srcY >= frameHeight || linesizeRgba <= 0) {
        output[index] = fillValue;
        output[planeSize + index] = fillValue;
        output[planeSize * 2 + index] = fillValue;
        return;
    }

    const unsigned char *pixel = rgbaPlane + srcY * linesizeRgba + srcX * 4;
    const float inv255 = 0.00392156862745098f;
    output[index] = (float)pixel[0] * inv255;
    output[planeSize + index] = (float)pixel[1] * inv255;
    output[planeSize * 2 + index] = (float)pixel[2] * inv255;
}
)CUDA";

struct CudaPreprocessKernel
{
    std::mutex mutex;
    bool attempted = false;
    bool ready = false;
    CuModule module = nullptr;
    CuFunction function = nullptr;
    CuFunction nv12Function = nullptr;
    CuFunction rgbaFunction = nullptr;
    QString diagnostic;

    bool ensureReady(QString *errorText)
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (ready) {
            return true;
        }
        if (attempted) {
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }
        attempted = true;

        CudaRuntimeApi &runtime = cudaRuntimeApi();
        if (!runtime.ensureLoaded(&diagnostic)) {
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }
        const CudaError warmupError = runtime.cudaFree(nullptr);
        if (warmupError != kCudaSuccess) {
            diagnostic = runtime.errorString("cudaFree(0)", warmupError);
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }

        CudaDriverApi &driver = cudaDriverApi();
        int major = 0;
        int minor = 0;
        if (!driver.ensureContext(&major, &minor, &diagnostic)) {
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }

        QByteArray ptx;
        if (!nvrtcApi().compileToPtx(kCudaPreprocessSource, major, minor, &ptx, &diagnostic)) {
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }

        CuResult result = driver.cuModuleLoadDataEx(&module, ptx.constData(), 0, nullptr, nullptr);
        if (result != kCuSuccess) {
            diagnostic = driver.errorString("cuModuleLoadDataEx", result);
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }
        result = driver.cuModuleGetFunction(&function, module, "preprocessYuv420ToNchwFloat");
        if (result != kCuSuccess) {
            diagnostic = driver.errorString("cuModuleGetFunction", result);
            driver.cuModuleUnload(module);
            module = nullptr;
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }
        result = driver.cuModuleGetFunction(&rgbaFunction, module, "preprocessRgbaToNchwFloat");
        if (result != kCuSuccess) {
            diagnostic = driver.errorString("cuModuleGetFunction(rgba)", result);
            driver.cuModuleUnload(module);
            module = nullptr;
            function = nullptr;
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }
        result = driver.cuModuleGetFunction(&nv12Function, module, "preprocessNv12ToNchwFloat");
        if (result != kCuSuccess) {
            diagnostic = driver.errorString("cuModuleGetFunction(nv12)", result);
            driver.cuModuleUnload(module);
            module = nullptr;
            function = nullptr;
            rgbaFunction = nullptr;
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }

        ready = true;
        diagnostic.clear();
        return true;
    }
};

CudaPreprocessKernel &cudaPreprocessKernel()
{
    static CudaPreprocessKernel kernel;
    return kernel;
}

const char *const kCudaRgbaTexturePreprocessSource = R"CUDA(
extern "C" __global__ void preprocessRgbaTextureToNchwFloat(
    cudaTextureObject_t rgbaTexture,
    int frameWidth,
    int frameHeight,
    int regionLeft,
    int regionTop,
    int regionWidth,
    int regionHeight,
    int modelWidth,
    int modelHeight,
    int padLeft,
    int padTop,
    int resizedWidth,
    int resizedHeight,
    float invScale,
    float *output)
{
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= modelWidth || y >= modelHeight) {
        return;
    }

    const int planeSize = modelWidth * modelHeight;
    const int index = y * modelWidth + x;
    const float fillValue = 0.4470588235294118f;

    if (x < padLeft || x >= padLeft + resizedWidth || y < padTop || y >= padTop + resizedHeight) {
        output[index] = fillValue;
        output[planeSize + index] = fillValue;
        output[planeSize * 2 + index] = fillValue;
        return;
    }

    int cropX = (int)((float)(x - padLeft) * invScale);
    int cropY = (int)((float)(y - padTop) * invScale);
    cropX = cropX < 0 ? 0 : (cropX >= regionWidth ? regionWidth - 1 : cropX);
    cropY = cropY < 0 ? 0 : (cropY >= regionHeight ? regionHeight - 1 : cropY);

    const int srcX = regionLeft + cropX;
    const int srcY = regionTop + cropY;
    if (srcX < 0 || srcX >= frameWidth || srcY < 0 || srcY >= frameHeight) {
        output[index] = fillValue;
        output[planeSize + index] = fillValue;
        output[planeSize * 2 + index] = fillValue;
        return;
    }

    const uchar4 pixel = tex2D<uchar4>(rgbaTexture, (float)srcX + 0.5f, (float)srcY + 0.5f);
    const float inv255 = 0.00392156862745098f;
    output[index] = (float)pixel.x * inv255;
    output[planeSize + index] = (float)pixel.y * inv255;
    output[planeSize * 2 + index] = (float)pixel.z * inv255;
}
)CUDA";

struct CudaRgbaTexturePreprocessKernel
{
    std::mutex mutex;
    bool attempted = false;
    bool ready = false;
    CuModule module = nullptr;
    CuFunction function = nullptr;
    QString diagnostic;

    bool ensureReady(QString *errorText)
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (ready) {
            return true;
        }
        if (attempted) {
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }
        attempted = true;

        CudaRuntimeApi &runtime = cudaRuntimeApi();
        if (!runtime.ensureLoaded(&diagnostic)) {
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }
        if (!runtime.hasTextureObjectInterop()) {
            diagnostic = QStringLiteral("CUDA texture-object D3D11 interop symbols unavailable");
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }
        const CudaError warmupError = runtime.cudaFree(nullptr);
        if (warmupError != kCudaSuccess) {
            diagnostic = runtime.errorString("cudaFree(0)", warmupError);
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }

        CudaDriverApi &driver = cudaDriverApi();
        int major = 0;
        int minor = 0;
        if (!driver.ensureContext(&major, &minor, &diagnostic)) {
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }

        QByteArray ptx;
        if (!nvrtcApi().compileToPtx(kCudaRgbaTexturePreprocessSource, major, minor, &ptx, &diagnostic)) {
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }

        CuResult result = driver.cuModuleLoadDataEx(&module, ptx.constData(), 0, nullptr, nullptr);
        if (result != kCuSuccess) {
            diagnostic = driver.errorString("cuModuleLoadDataEx(rgba texture)", result);
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }
        result = driver.cuModuleGetFunction(&function, module, "preprocessRgbaTextureToNchwFloat");
        if (result != kCuSuccess) {
            diagnostic = driver.errorString("cuModuleGetFunction(rgba texture)", result);
            driver.cuModuleUnload(module);
            module = nullptr;
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }

        ready = true;
        diagnostic.clear();
        return true;
    }
};

CudaRgbaTexturePreprocessKernel &cudaRgbaTexturePreprocessKernel()
{
    static CudaRgbaTexturePreprocessKernel kernel;
    return kernel;
}

const char *const kCudaNv12PlaneTexturePreprocessSource = R"CUDA(
extern "C" __global__ void preprocessNv12PlaneTexturesToNchwFloat(
    cudaTextureObject_t yTexture,
    cudaTextureObject_t uvTexture,
    int modelWidth,
    int modelHeight,
    float *output)
{
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= modelWidth || y >= modelHeight) {
        return;
    }

    const int planeSize = modelWidth * modelHeight;
    const int index = y * modelWidth + x;
    const float ySample = tex2D<float>(yTexture, (float)x + 0.5f, (float)y + 0.5f);
    const float2 uvSample = tex2D<float2>(uvTexture, (float)x + 0.5f, (float)y + 0.5f);
    const float yy = ySample - 0.0625f;
    const float u = uvSample.x - 0.5f;
    const float v = uvSample.y - 0.5f;

    float r = 1.1644f * yy + 1.7927f * v;
    float g = 1.1644f * yy - 0.2132f * u - 0.5329f * v;
    float b = 1.1644f * yy + 2.1124f * u;
    r = r < 0.0f ? 0.0f : (r > 1.0f ? 1.0f : r);
    g = g < 0.0f ? 0.0f : (g > 1.0f ? 1.0f : g);
    b = b < 0.0f ? 0.0f : (b > 1.0f ? 1.0f : b);

    output[index] = r;
    output[planeSize + index] = g;
    output[planeSize * 2 + index] = b;
}
)CUDA";

struct CudaNv12PlaneTexturePreprocessKernel
{
    std::mutex mutex;
    bool attempted = false;
    bool ready = false;
    CuModule module = nullptr;
    CuFunction function = nullptr;
    QString diagnostic;

    bool ensureReady(QString *errorText)
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (ready) {
            return true;
        }
        if (attempted) {
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }
        attempted = true;

        CudaRuntimeApi &runtime = cudaRuntimeApi();
        if (!runtime.ensureLoaded(&diagnostic)) {
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }
        if (!runtime.hasTextureObjectInterop()) {
            diagnostic = QStringLiteral("CUDA texture-object D3D11 interop symbols unavailable");
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }
        const CudaError warmupError = runtime.cudaFree(nullptr);
        if (warmupError != kCudaSuccess) {
            diagnostic = runtime.errorString("cudaFree(0)", warmupError);
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }

        CudaDriverApi &driver = cudaDriverApi();
        int major = 0;
        int minor = 0;
        if (!driver.ensureContext(&major, &minor, &diagnostic)) {
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }

        QByteArray ptx;
        if (!nvrtcApi().compileToPtx(kCudaNv12PlaneTexturePreprocessSource, major, minor, &ptx, &diagnostic)) {
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }

        CuResult result = driver.cuModuleLoadDataEx(&module, ptx.constData(), 0, nullptr, nullptr);
        if (result != kCuSuccess) {
            diagnostic = driver.errorString("cuModuleLoadDataEx(nv12 plane texture)", result);
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }
        result = driver.cuModuleGetFunction(&function, module, "preprocessNv12PlaneTexturesToNchwFloat");
        if (result != kCuSuccess) {
            diagnostic = driver.errorString("cuModuleGetFunction(nv12 plane texture)", result);
            driver.cuModuleUnload(module);
            module = nullptr;
            if (errorText) {
                *errorText = diagnostic;
            }
            return false;
        }

        ready = true;
        diagnostic.clear();
        return true;
    }
};

CudaNv12PlaneTexturePreprocessKernel &cudaNv12PlaneTexturePreprocessKernel()
{
    static CudaNv12PlaneTexturePreprocessKernel kernel;
    return kernel;
}
#endif

#if defined(Q_OS_WIN)
const char *const kD3D11AiVertexShader = R"HLSL(
struct VSOut {
    float4 position : SV_Position;
    float2 texcoord : TEXCOORD0;
};

VSOut main(uint vertexId : SV_VertexID)
{
    float2 positions[3] = {
        float2(-1.0, -1.0),
        float2(-1.0,  3.0),
        float2( 3.0, -1.0)
    };
    float2 texcoords[3] = {
        float2(0.0,  1.0),
        float2(0.0, -1.0),
        float2(2.0,  1.0)
    };

    VSOut output;
    output.position = float4(positions[vertexId], 0.0, 1.0);
    output.texcoord = texcoords[vertexId];
    return output;
}
)HLSL";

const char *const kD3D11AiPixelShader = R"HLSL(
Texture2DArray textureY : register(t0);
Texture2DArray textureUV : register(t1);
SamplerState linearSampler : register(s0);

cbuffer RegionTransform : register(b0)
{
    float4 sampleTransform;
};

struct PSIn {
    float4 position : SV_Position;
    float2 texcoord : TEXCOORD0;
};

float4 main(PSIn input) : SV_Target
{
    float2 transformedCoord = sampleTransform.xy + input.texcoord * sampleTransform.zw;
    float3 sampleCoord = float3(transformedCoord, 0.0);
    float y = textureY.Sample(linearSampler, sampleCoord).r - 0.0625;
    float2 uv = textureUV.Sample(linearSampler, sampleCoord).rg - float2(0.5, 0.5);

    float3 rgb;
    rgb.r = 1.1644 * y + 1.7927 * uv.y;
    rgb.g = 1.1644 * y - 0.2132 * uv.x - 0.5329 * uv.y;
    rgb.b = 1.1644 * y + 2.1124 * uv.x;
    return float4(saturate(rgb), 1.0);
}
)HLSL";

const char *const kD3D11AiNv12PlanePixelShader = R"HLSL(
Texture2DArray textureY : register(t0);
Texture2DArray textureUV : register(t1);
SamplerState linearSampler : register(s0);

cbuffer RegionTransform : register(b0)
{
    float4 sampleTransform;
};

struct PSIn {
    float4 position : SV_Position;
    float2 texcoord : TEXCOORD0;
};

struct PSOut {
    float y : SV_Target0;
    float2 uv : SV_Target1;
};

PSOut main(PSIn input)
{
    float2 transformedCoord = sampleTransform.xy + input.texcoord * sampleTransform.zw;
    float3 sampleCoord = float3(transformedCoord, 0.0);

    PSOut output;
    output.y = textureY.Sample(linearSampler, sampleCoord).r;
    output.uv = textureUV.Sample(linearSampler, sampleCoord).rg;
    return output;
}
)HLSL";

bool compileD3D11Shader(const char *source,
                        const char *entryPoint,
                        const char *target,
                        Microsoft::WRL::ComPtr<ID3DBlob> *shaderBlob,
                        QString *errorText)
{
    if (!shaderBlob) {
        return false;
    }
    Microsoft::WRL::ComPtr<ID3DBlob> errorBlob;
    const HRESULT hr = D3DCompile(source,
                                  strlen(source),
                                  nullptr,
                                  nullptr,
                                  nullptr,
                                  entryPoint,
                                  target,
                                  D3DCOMPILE_ENABLE_STRICTNESS,
                                  0,
                                  shaderBlob->GetAddressOf(),
                                  errorBlob.GetAddressOf());
    if (FAILED(hr)) {
        if (errorText) {
            const char *message = errorBlob
                ? static_cast<const char *>(errorBlob->GetBufferPointer())
                : "unknown shader compile error";
            *errorText = QStringLiteral("D3D11 AI shader compile failed: %1").arg(QString::fromLocal8Bit(message));
        }
        return false;
    }
    return true;
}

bool createD3D11Nv12ArrayViews(ID3D11Device *device,
                               ID3D11Texture2D *texture,
                               UINT arraySlice,
                               Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> *yView,
                               Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> *uvView,
                               HRESULT *failure)
{
    if (failure) {
        *failure = S_OK;
    }
    if (!device || !texture || !yView || !uvView) {
        if (failure) {
            *failure = E_INVALIDARG;
        }
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC yDesc = {};
    yDesc.Format = DXGI_FORMAT_R8_UNORM;
    yDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    yDesc.Texture2DArray.MostDetailedMip = 0;
    yDesc.Texture2DArray.MipLevels = 1;
    yDesc.Texture2DArray.FirstArraySlice = arraySlice;
    yDesc.Texture2DArray.ArraySize = 1;

    D3D11_SHADER_RESOURCE_VIEW_DESC uvDesc = yDesc;
    uvDesc.Format = DXGI_FORMAT_R8G8_UNORM;

    HRESULT hr = device->CreateShaderResourceView(texture, &yDesc, yView->GetAddressOf());
    if (FAILED(hr)) {
        if (failure) {
            *failure = hr;
        }
        return false;
    }
    hr = device->CreateShaderResourceView(texture, &uvDesc, uvView->GetAddressOf());
    if (FAILED(hr)) {
        yView->Reset();
        if (failure) {
            *failure = hr;
        }
        return false;
    }
    return true;
}

class D3D11AiFrameConverter
{
public:
    bool convert(const qsc::GpuVideoFrame &frame,
                 AiVisionObserver::GpuTextureRef *outputTexture,
                 int *outputLineSize,
                 double *elapsedMs,
                 QString *errorText)
    {
        if (!frame.isValid()) {
            if (errorText) {
                *errorText = QStringLiteral("invalid D3D11 GPU frame");
            }
            return false;
        }
        return convertRegion(frame,
                             0,
                             0,
                             frame.size.width(),
                             frame.size.height(),
                             frame.size.width(),
                             frame.size.height(),
                             0,
                             0,
                             frame.size.width(),
                             frame.size.height(),
                             outputTexture,
                             outputLineSize,
                             elapsedMs,
                             errorText);
    }

    bool convertRegion(const qsc::GpuVideoFrame &frame,
                       int regionLeft,
                       int regionTop,
                       int regionWidth,
                       int regionHeight,
                       int targetWidth,
                       int targetHeight,
                       int padLeft,
                       int padTop,
                       int resizedWidth,
                       int resizedHeight,
                       AiVisionObserver::GpuTextureRef *outputTexture,
                       int *outputLineSize,
                       double *elapsedMs,
                       QString *errorText,
                       bool flushAfterDraw = true,
                       bool *usedDirectSourceViewOut = nullptr)
    {
        if (elapsedMs) {
            *elapsedMs = 0.0;
        }
        if (usedDirectSourceViewOut) {
            *usedDirectSourceViewOut = false;
        }
        if (!frame.isValid() || frame.memoryType != qsc::VideoFrameMemoryType::D3D11Texture2D || !outputTexture || !outputLineSize) {
            if (errorText) {
                *errorText = QStringLiteral("invalid D3D11 GPU frame");
            }
            return false;
        }
        if (regionWidth <= 0 || regionHeight <= 0 || targetWidth <= 0 || targetHeight <= 0
            || resizedWidth <= 0 || resizedHeight <= 0) {
            if (errorText) {
                *errorText = QStringLiteral("invalid D3D11 AI conversion region");
            }
            return false;
        }

        QElapsedTimer timer;
        timer.start();

        ID3D11Texture2D *sourceTexture = static_cast<ID3D11Texture2D *>(frame.texture);
        Microsoft::WRL::ComPtr<ID3D11Device> sourceDevice;
        sourceTexture->GetDevice(sourceDevice.GetAddressOf());
        if (!sourceDevice) {
            if (errorText) {
                *errorText = QStringLiteral("D3D11 GPU frame has no source device");
            }
            return false;
        }
        qsc::d3d11::ScopedDeviceExecutionLock deviceExecutionGuard(sourceDevice.Get());
        std::lock_guard<std::mutex> guard(m_mutex);
        if (!ensureDevice(sourceDevice.Get(), errorText) || !ensurePipeline(errorText)) {
            return false;
        }

        D3D11_TEXTURE2D_DESC sourceDesc = {};
        sourceTexture->GetDesc(&sourceDesc);
        if (sourceDesc.Format != DXGI_FORMAT_NV12) {
            if (errorText) {
                *errorText = QStringLiteral("unsupported D3D11 AI input format: %1").arg(static_cast<int>(sourceDesc.Format));
            }
            return false;
        }
        if (frame.arraySlice >= sourceDesc.ArraySize) {
            if (errorText) {
                *errorText = QStringLiteral("invalid D3D11 AI array slice");
            }
            return false;
        }
        if (!ensureRgbaSlots(targetWidth, targetHeight, errorText)) {
            return false;
        }
        RgbaSlot &slot = m_rgbaSlots[m_nextRgbaSlot % m_rgbaSlots.size()];
        m_nextRgbaSlot = (m_nextRgbaSlot + 1) % m_rgbaSlots.size();

        const bool directSourceViewAllowed =
            qEnvironmentVariableIntValue("QTSCRCPY_AI_D3D11_DIRECT_SOURCE") > 0;
        if (m_directTexture != sourceTexture
            || m_directFormat != sourceDesc.Format
            || m_directArraySize != sourceDesc.ArraySize) {
            m_directViews.clear();
            m_directViews.resize(sourceDesc.ArraySize);
            m_directTexture = sourceTexture;
            m_directFormat = sourceDesc.Format;
            m_directArraySize = sourceDesc.ArraySize;
            m_directDisabled = !directSourceViewAllowed
                || (sourceDesc.BindFlags & D3D11_BIND_SHADER_RESOURCE) == 0;
        }

        ID3D11ShaderResourceView *yView = nullptr;
        ID3D11ShaderResourceView *uvView = nullptr;
        bool useDirectSourceView = false;
        if (!m_directDisabled && frame.arraySlice < m_directViews.size()) {
            SliceViews &views = m_directViews[frame.arraySlice];
            if (!views.y || !views.uv) {
                HRESULT directHr = S_OK;
                if (!createD3D11Nv12ArrayViews(m_device.Get(), sourceTexture, frame.arraySlice,
                                               &views.y, &views.uv, &directHr)) {
                    m_directDisabled = true;
                    for (SliceViews &cached : m_directViews) {
                        cached.y.Reset();
                        cached.uv.Reset();
                    }
                }
            }
            if (!m_directDisabled && views.y && views.uv) {
                yView = views.y.Get();
                uvView = views.uv.Get();
                useDirectSourceView = true;
            }
        }

        const UINT sourceSubresource = D3D11CalcSubresource(0, frame.arraySlice, sourceDesc.MipLevels);
        if (!useDirectSourceView) {
            if (!ensureSampleTexture(sourceDesc, errorText)) {
                return false;
            }
            yView = m_sampleYView.Get();
            uvView = m_sampleUvView.Get();
        }
        if (m_multithread) {
            m_multithread->Enter();
        }

        if (!useDirectSourceView) {
            const bool sampleAlreadyCurrent =
                m_sampleSourceValid
                && m_sampleSourceTexture == sourceTexture
                && m_sampleSourceSlice == frame.arraySlice
                && m_sampleSourceFrameId == frame.frameId;
            if (!sampleAlreadyCurrent) {
                m_context->CopySubresourceRegion(m_sampleNv12Texture.Get(), 0, 0, 0, 0, sourceTexture, sourceSubresource, nullptr);
                m_sampleSourceTexture = sourceTexture;
                m_sampleSourceSlice = frame.arraySlice;
                m_sampleSourceFrameId = frame.frameId;
                m_sampleSourceValid = true;
            }
        }

        const FLOAT clearColor[4] = { kInputFillValue, kInputFillValue, kInputFillValue, 1.0f };
        m_context->ClearRenderTargetView(slot.renderTargetView.Get(), clearColor);

        D3D11_VIEWPORT viewport = {};
        const int safePadLeft = std::max(0, std::min(targetWidth - 1, padLeft));
        const int safePadTop = std::max(0, std::min(targetHeight - 1, padTop));
        viewport.TopLeftX = static_cast<FLOAT>(safePadLeft);
        viewport.TopLeftY = static_cast<FLOAT>(safePadTop);
        viewport.Width = static_cast<FLOAT>(std::max(1, std::min(targetWidth - safePadLeft, resizedWidth)));
        viewport.Height = static_cast<FLOAT>(std::max(1, std::min(targetHeight - safePadTop, resizedHeight)));
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;
        m_context->RSSetViewports(1, &viewport);

        const float sourceWidth = static_cast<float>(sourceDesc.Width);
        const float sourceHeight = static_cast<float>(sourceDesc.Height);
        const float transform[4] = {
            static_cast<float>(regionLeft) / sourceWidth,
            static_cast<float>(regionTop) / sourceHeight,
            static_cast<float>(regionWidth) / sourceWidth,
            static_cast<float>(regionHeight) / sourceHeight,
        };
        m_context->UpdateSubresource(m_regionBuffer.Get(), 0, nullptr, transform, 0, 0);

        ID3D11RenderTargetView *rtv = slot.renderTargetView.Get();
        m_context->OMSetRenderTargets(1, &rtv, nullptr);
        m_context->IASetInputLayout(nullptr);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
        m_context->PSSetShader(m_pixelShader.Get(), nullptr, 0);
        ID3D11Buffer *constantBuffers[1] = { m_regionBuffer.Get() };
        m_context->PSSetConstantBuffers(0, 1, constantBuffers);
        ID3D11ShaderResourceView *views[2] = { yView, uvView };
        m_context->PSSetShaderResources(0, 2, views);
        ID3D11SamplerState *samplers[1] = { m_sampler.Get() };
        m_context->PSSetSamplers(0, 1, samplers);
        m_context->Draw(3, 0);
        ID3D11ShaderResourceView *nullViews[2] = { nullptr, nullptr };
        m_context->PSSetShaderResources(0, 2, nullViews);
        ID3D11Buffer *nullConstantBuffers[1] = { nullptr };
        m_context->PSSetConstantBuffers(0, 1, nullConstantBuffers);
        ID3D11RenderTargetView *nullRtv = nullptr;
        m_context->OMSetRenderTargets(1, &nullRtv, nullptr);
        if (flushAfterDraw) {
            // Submit the AI color-conversion draw before CUDA maps the texture;
            // otherwise map can inherit the whole D3D11 command-queue wait.
            m_context->Flush();
        }

        if (m_multithread) {
            m_multithread->Leave();
        }

        outputTexture->reset(slot.texture.Get());
        *outputLineSize = targetWidth * 4;
        if (usedDirectSourceViewOut) {
            *usedDirectSourceViewOut = useDirectSourceView;
        }
        if (elapsedMs) {
            *elapsedMs = elapsedMsFromTimer(timer);
        }
        return true;
    }

    bool convertRegionToNv12Planes(const qsc::GpuVideoFrame &frame,
                                   int regionLeft,
                                   int regionTop,
                                   int regionWidth,
                                   int regionHeight,
                                   int targetWidth,
                                   int targetHeight,
                                   int padLeft,
                                   int padTop,
                                   int resizedWidth,
                                   int resizedHeight,
                                   AiVisionObserver::GpuTextureRef *outputYTexture,
                                   AiVisionObserver::GpuTextureRef *outputUvTexture,
                                   int *outputLineSizeY,
                                   int *outputLineSizeUv,
                                   double *elapsedMs,
                                   QString *errorText,
                                   bool flushAfterDraw = true,
                                   bool *usedDirectSourceViewOut = nullptr)
    {
        if (elapsedMs) {
            *elapsedMs = 0.0;
        }
        if (usedDirectSourceViewOut) {
            *usedDirectSourceViewOut = false;
        }
        if (!frame.isValid()
            || frame.memoryType != qsc::VideoFrameMemoryType::D3D11Texture2D
            || !outputYTexture
            || !outputUvTexture
            || !outputLineSizeY
            || !outputLineSizeUv) {
            if (errorText) {
                *errorText = QStringLiteral("invalid D3D11 NV12 plane frame");
            }
            return false;
        }
        if (regionWidth <= 0 || regionHeight <= 0 || targetWidth <= 0 || targetHeight <= 0
            || resizedWidth <= 0 || resizedHeight <= 0) {
            if (errorText) {
                *errorText = QStringLiteral("invalid D3D11 NV12 plane conversion region");
            }
            return false;
        }

        QElapsedTimer timer;
        timer.start();

        ID3D11Texture2D *sourceTexture = static_cast<ID3D11Texture2D *>(frame.texture);
        Microsoft::WRL::ComPtr<ID3D11Device> sourceDevice;
        sourceTexture->GetDevice(sourceDevice.GetAddressOf());
        if (!sourceDevice) {
            if (errorText) {
                *errorText = QStringLiteral("D3D11 GPU frame has no source device");
            }
            return false;
        }
        qsc::d3d11::ScopedDeviceExecutionLock deviceExecutionGuard(sourceDevice.Get());
        std::lock_guard<std::mutex> guard(m_mutex);
        if (!ensureDevice(sourceDevice.Get(), errorText) || !ensurePipeline(errorText)) {
            return false;
        }

        D3D11_TEXTURE2D_DESC sourceDesc = {};
        sourceTexture->GetDesc(&sourceDesc);
        if (sourceDesc.Format != DXGI_FORMAT_NV12) {
            if (errorText) {
                *errorText = QStringLiteral("unsupported D3D11 NV12 plane input format: %1").arg(static_cast<int>(sourceDesc.Format));
            }
            return false;
        }
        if (frame.arraySlice >= sourceDesc.ArraySize) {
            if (errorText) {
                *errorText = QStringLiteral("invalid D3D11 NV12 plane array slice");
            }
            return false;
        }
        if (!ensurePlaneSlots(targetWidth, targetHeight, errorText)) {
            return false;
        }
        PlaneSlot &slot = m_planeSlots[m_nextPlaneSlot % m_planeSlots.size()];
        m_nextPlaneSlot = (m_nextPlaneSlot + 1) % m_planeSlots.size();

        const bool directSourceViewAllowed =
            qEnvironmentVariableIntValue("QTSCRCPY_AI_D3D11_DIRECT_SOURCE") > 0;
        if (m_directTexture != sourceTexture
            || m_directFormat != sourceDesc.Format
            || m_directArraySize != sourceDesc.ArraySize) {
            m_directViews.clear();
            m_directViews.resize(sourceDesc.ArraySize);
            m_directTexture = sourceTexture;
            m_directFormat = sourceDesc.Format;
            m_directArraySize = sourceDesc.ArraySize;
            m_directDisabled = !directSourceViewAllowed
                || (sourceDesc.BindFlags & D3D11_BIND_SHADER_RESOURCE) == 0;
        }

        ID3D11ShaderResourceView *yView = nullptr;
        ID3D11ShaderResourceView *uvView = nullptr;
        bool useDirectSourceView = false;
        if (!m_directDisabled && frame.arraySlice < m_directViews.size()) {
            SliceViews &views = m_directViews[frame.arraySlice];
            if (!views.y || !views.uv) {
                HRESULT directHr = S_OK;
                if (!createD3D11Nv12ArrayViews(m_device.Get(), sourceTexture, frame.arraySlice,
                                               &views.y, &views.uv, &directHr)) {
                    m_directDisabled = true;
                    for (SliceViews &cached : m_directViews) {
                        cached.y.Reset();
                        cached.uv.Reset();
                    }
                }
            }
            if (!m_directDisabled && views.y && views.uv) {
                yView = views.y.Get();
                uvView = views.uv.Get();
                useDirectSourceView = true;
            }
        }

        const UINT sourceSubresource = D3D11CalcSubresource(0, frame.arraySlice, sourceDesc.MipLevels);
        if (!useDirectSourceView) {
            if (!ensureSampleTexture(sourceDesc, errorText)) {
                return false;
            }
            yView = m_sampleYView.Get();
            uvView = m_sampleUvView.Get();
        }
        if (m_multithread) {
            m_multithread->Enter();
        }

        if (!useDirectSourceView) {
            const bool sampleAlreadyCurrent =
                m_sampleSourceValid
                && m_sampleSourceTexture == sourceTexture
                && m_sampleSourceSlice == frame.arraySlice
                && m_sampleSourceFrameId == frame.frameId;
            if (!sampleAlreadyCurrent) {
                m_context->CopySubresourceRegion(m_sampleNv12Texture.Get(), 0, 0, 0, 0, sourceTexture, sourceSubresource, nullptr);
                m_sampleSourceTexture = sourceTexture;
                m_sampleSourceSlice = frame.arraySlice;
                m_sampleSourceFrameId = frame.frameId;
                m_sampleSourceValid = true;
            }
        }

        const FLOAT yClearColor[4] = { kInputFillValue, 0.0f, 0.0f, 0.0f };
        const FLOAT uvClearColor[4] = { 0.5f, 0.5f, 0.0f, 0.0f };
        m_context->ClearRenderTargetView(slot.yRenderTargetView.Get(), yClearColor);
        m_context->ClearRenderTargetView(slot.uvRenderTargetView.Get(), uvClearColor);

        D3D11_VIEWPORT viewport = {};
        const int safePadLeft = std::max(0, std::min(targetWidth - 1, padLeft));
        const int safePadTop = std::max(0, std::min(targetHeight - 1, padTop));
        viewport.TopLeftX = static_cast<FLOAT>(safePadLeft);
        viewport.TopLeftY = static_cast<FLOAT>(safePadTop);
        viewport.Width = static_cast<FLOAT>(std::max(1, std::min(targetWidth - safePadLeft, resizedWidth)));
        viewport.Height = static_cast<FLOAT>(std::max(1, std::min(targetHeight - safePadTop, resizedHeight)));
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;
        m_context->RSSetViewports(1, &viewport);

        const float sourceWidth = static_cast<float>(sourceDesc.Width);
        const float sourceHeight = static_cast<float>(sourceDesc.Height);
        const float transform[4] = {
            static_cast<float>(regionLeft) / sourceWidth,
            static_cast<float>(regionTop) / sourceHeight,
            static_cast<float>(regionWidth) / sourceWidth,
            static_cast<float>(regionHeight) / sourceHeight,
        };
        m_context->UpdateSubresource(m_regionBuffer.Get(), 0, nullptr, transform, 0, 0);

        ID3D11RenderTargetView *rtvs[2] = {
            slot.yRenderTargetView.Get(),
            slot.uvRenderTargetView.Get(),
        };
        m_context->OMSetRenderTargets(2, rtvs, nullptr);
        m_context->IASetInputLayout(nullptr);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
        m_context->PSSetShader(m_planePixelShader.Get(), nullptr, 0);
        ID3D11Buffer *constantBuffers[1] = { m_regionBuffer.Get() };
        m_context->PSSetConstantBuffers(0, 1, constantBuffers);
        ID3D11ShaderResourceView *views[2] = { yView, uvView };
        m_context->PSSetShaderResources(0, 2, views);
        ID3D11SamplerState *samplers[1] = { m_sampler.Get() };
        m_context->PSSetSamplers(0, 1, samplers);
        m_context->Draw(3, 0);
        ID3D11ShaderResourceView *nullViews[2] = { nullptr, nullptr };
        m_context->PSSetShaderResources(0, 2, nullViews);
        ID3D11Buffer *nullConstantBuffers[1] = { nullptr };
        m_context->PSSetConstantBuffers(0, 1, nullConstantBuffers);
        ID3D11RenderTargetView *nullRtvs[2] = { nullptr, nullptr };
        m_context->OMSetRenderTargets(2, nullRtvs, nullptr);
        if (flushAfterDraw) {
            m_context->Flush();
        }

        if (m_multithread) {
            m_multithread->Leave();
        }

        outputYTexture->reset(slot.yTexture.Get());
        outputUvTexture->reset(slot.uvTexture.Get());
        *outputLineSizeY = targetWidth;
        *outputLineSizeUv = targetWidth * 2;
        if (usedDirectSourceViewOut) {
            *usedDirectSourceViewOut = useDirectSourceView;
        }
        if (elapsedMs) {
            *elapsedMs = elapsedMsFromTimer(timer);
        }
        return true;
    }

private:
    static double elapsedMsFromTimer(const QElapsedTimer &timer)
    {
        return static_cast<double>(timer.nsecsElapsed()) / 1000000.0;
    }

    bool ensureDevice(ID3D11Device *device, QString *errorText)
    {
        if (!device) {
            return false;
        }
        if (m_device.Get() == device && m_context) {
            return true;
        }

        releaseDeviceResources();
        m_device = device;
        m_device->GetImmediateContext(m_context.GetAddressOf());
        if (!m_context) {
            if (errorText) {
                *errorText = QStringLiteral("D3D11 AI immediate context unavailable");
            }
            releaseDeviceResources();
            return false;
        }
        if (SUCCEEDED(m_device.As(&m_multithread)) && m_multithread) {
            m_multithread->SetMultithreadProtected(TRUE);
        }
        return true;
    }

    bool ensureSampleTexture(const D3D11_TEXTURE2D_DESC &sourceDesc, QString *errorText)
    {
        const QSize size(static_cast<int>(sourceDesc.Width), static_cast<int>(sourceDesc.Height));
        if (m_sampleNv12Texture && m_sampleSize == size && m_sampleFormat == sourceDesc.Format) {
            return true;
        }

        m_sampleYView.Reset();
        m_sampleUvView.Reset();
        m_sampleNv12Texture.Reset();
        m_sampleSourceTexture = nullptr;
        m_sampleSourceSlice = 0;
        m_sampleSourceFrameId = 0;
        m_sampleSourceValid = false;

        D3D11_TEXTURE2D_DESC sampleDesc = sourceDesc;
        sampleDesc.MipLevels = 1;
        sampleDesc.ArraySize = 1;
        sampleDesc.Usage = D3D11_USAGE_DEFAULT;
        sampleDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        sampleDesc.CPUAccessFlags = 0;
        sampleDesc.MiscFlags = 0;

        HRESULT hr = m_device->CreateTexture2D(&sampleDesc, nullptr, m_sampleNv12Texture.GetAddressOf());
        if (FAILED(hr)) {
            if (errorText) {
                *errorText = QStringLiteral("CreateTexture2D(AI NV12 sample) failed: 0x%1").arg(static_cast<qulonglong>(hr), 0, 16);
            }
            return false;
        }

        hr = S_OK;
        if (!createD3D11Nv12ArrayViews(m_device.Get(), m_sampleNv12Texture.Get(), 0,
                                       &m_sampleYView, &m_sampleUvView, &hr)) {
            if (errorText) {
                *errorText = QStringLiteral("CreateShaderResourceView(AI NV12 sample) failed: 0x%1")
                                 .arg(static_cast<qulonglong>(hr), 0, 16);
            }
            return false;
        }

        m_sampleSize = size;
        m_sampleFormat = sourceDesc.Format;
        return true;
    }

    bool ensureRgbaSlots(int targetWidth, int targetHeight, QString *errorText)
    {
        const QSize size(targetWidth, targetHeight);
        if (m_rgbaSize == size && m_rgbaSlots[0].texture && m_rgbaSlots[0].renderTargetView) {
            return true;
        }

        for (RgbaSlot &slot : m_rgbaSlots) {
            slot.renderTargetView.Reset();
            slot.texture.Reset();
        }
        m_rgbaSize = QSize();
        m_nextRgbaSlot = 0;

        D3D11_TEXTURE2D_DESC rgbaDesc = {};
        rgbaDesc.Width = static_cast<UINT>(targetWidth);
        rgbaDesc.Height = static_cast<UINT>(targetHeight);
        rgbaDesc.MipLevels = 1;
        rgbaDesc.ArraySize = 1;
        rgbaDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        rgbaDesc.SampleDesc.Count = 1;
        rgbaDesc.Usage = D3D11_USAGE_DEFAULT;
        rgbaDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

        for (RgbaSlot &slot : m_rgbaSlots) {
            HRESULT hr = m_device->CreateTexture2D(&rgbaDesc, nullptr, slot.texture.GetAddressOf());
            if (FAILED(hr)) {
                if (errorText) {
                    *errorText = QStringLiteral("CreateTexture2D(AI RGBA ring) failed: 0x%1")
                                     .arg(static_cast<qulonglong>(hr), 0, 16);
                }
                return false;
            }
            hr = m_device->CreateRenderTargetView(slot.texture.Get(), nullptr, slot.renderTargetView.GetAddressOf());
            if (FAILED(hr)) {
                if (errorText) {
                    *errorText = QStringLiteral("CreateRenderTargetView(AI RGBA ring) failed: 0x%1")
                                     .arg(static_cast<qulonglong>(hr), 0, 16);
                }
                return false;
            }
        }

        m_rgbaSize = size;
        return true;
    }

    bool ensurePlaneSlots(int targetWidth, int targetHeight, QString *errorText)
    {
        const QSize size(targetWidth, targetHeight);
        if (m_planeSize == size
            && m_planeSlots[0].yTexture
            && m_planeSlots[0].uvTexture
            && m_planeSlots[0].yRenderTargetView
            && m_planeSlots[0].uvRenderTargetView) {
            return true;
        }

        for (PlaneSlot &slot : m_planeSlots) {
            slot.yRenderTargetView.Reset();
            slot.uvRenderTargetView.Reset();
            slot.yTexture.Reset();
            slot.uvTexture.Reset();
        }
        m_planeSize = QSize();
        m_nextPlaneSlot = 0;

        D3D11_TEXTURE2D_DESC yDesc = {};
        yDesc.Width = static_cast<UINT>(targetWidth);
        yDesc.Height = static_cast<UINT>(targetHeight);
        yDesc.MipLevels = 1;
        yDesc.ArraySize = 1;
        yDesc.Format = DXGI_FORMAT_R8_UNORM;
        yDesc.SampleDesc.Count = 1;
        yDesc.Usage = D3D11_USAGE_DEFAULT;
        yDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

        D3D11_TEXTURE2D_DESC uvDesc = yDesc;
        uvDesc.Format = DXGI_FORMAT_R8G8_UNORM;

        for (PlaneSlot &slot : m_planeSlots) {
            HRESULT hr = m_device->CreateTexture2D(&yDesc, nullptr, slot.yTexture.GetAddressOf());
            if (FAILED(hr)) {
                if (errorText) {
                    *errorText = QStringLiteral("CreateTexture2D(AI NV12 Y plane ring) failed: 0x%1")
                                     .arg(static_cast<qulonglong>(hr), 0, 16);
                }
                return false;
            }
            hr = m_device->CreateRenderTargetView(slot.yTexture.Get(), nullptr, slot.yRenderTargetView.GetAddressOf());
            if (FAILED(hr)) {
                if (errorText) {
                    *errorText = QStringLiteral("CreateRenderTargetView(AI NV12 Y plane ring) failed: 0x%1")
                                     .arg(static_cast<qulonglong>(hr), 0, 16);
                }
                return false;
            }
            hr = m_device->CreateTexture2D(&uvDesc, nullptr, slot.uvTexture.GetAddressOf());
            if (FAILED(hr)) {
                if (errorText) {
                    *errorText = QStringLiteral("CreateTexture2D(AI NV12 UV plane ring) failed: 0x%1")
                                     .arg(static_cast<qulonglong>(hr), 0, 16);
                }
                return false;
            }
            hr = m_device->CreateRenderTargetView(slot.uvTexture.Get(), nullptr, slot.uvRenderTargetView.GetAddressOf());
            if (FAILED(hr)) {
                if (errorText) {
                    *errorText = QStringLiteral("CreateRenderTargetView(AI NV12 UV plane ring) failed: 0x%1")
                                     .arg(static_cast<qulonglong>(hr), 0, 16);
                }
                return false;
            }
        }

        m_planeSize = size;
        return true;
    }

    bool ensurePipeline(QString *errorText)
    {
        if (m_vertexShader && m_pixelShader && m_planePixelShader && m_sampler && m_regionBuffer) {
            return true;
        }
        if (!m_device) {
            return false;
        }

        Microsoft::WRL::ComPtr<ID3DBlob> vertexBlob;
        Microsoft::WRL::ComPtr<ID3DBlob> pixelBlob;
        Microsoft::WRL::ComPtr<ID3DBlob> planePixelBlob;
        if (!compileD3D11Shader(kD3D11AiVertexShader, "main", "vs_4_0", &vertexBlob, errorText)
            || !compileD3D11Shader(kD3D11AiPixelShader, "main", "ps_4_0", &pixelBlob, errorText)
            || !compileD3D11Shader(kD3D11AiNv12PlanePixelShader, "main", "ps_4_0", &planePixelBlob, errorText)) {
            return false;
        }

        HRESULT hr = m_device->CreateVertexShader(vertexBlob->GetBufferPointer(),
                                                 vertexBlob->GetBufferSize(),
                                                 nullptr,
                                                 m_vertexShader.GetAddressOf());
        if (FAILED(hr)) {
            if (errorText) {
                *errorText = QStringLiteral("CreateVertexShader(AI) failed: 0x%1").arg(static_cast<qulonglong>(hr), 0, 16);
            }
            return false;
        }
        hr = m_device->CreatePixelShader(pixelBlob->GetBufferPointer(),
                                         pixelBlob->GetBufferSize(),
                                         nullptr,
                                         m_pixelShader.GetAddressOf());
        if (FAILED(hr)) {
            if (errorText) {
                *errorText = QStringLiteral("CreatePixelShader(AI) failed: 0x%1").arg(static_cast<qulonglong>(hr), 0, 16);
            }
            return false;
        }
        hr = m_device->CreatePixelShader(planePixelBlob->GetBufferPointer(),
                                         planePixelBlob->GetBufferSize(),
                                         nullptr,
                                         m_planePixelShader.GetAddressOf());
        if (FAILED(hr)) {
            if (errorText) {
                *errorText = QStringLiteral("CreatePixelShader(AI NV12 plane) failed: 0x%1")
                                 .arg(static_cast<qulonglong>(hr), 0, 16);
            }
            return false;
        }

        D3D11_SAMPLER_DESC samplerDesc = {};
        samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
        hr = m_device->CreateSamplerState(&samplerDesc, m_sampler.GetAddressOf());
        if (FAILED(hr) && errorText) {
            *errorText = QStringLiteral("CreateSamplerState(AI) failed: 0x%1").arg(static_cast<qulonglong>(hr), 0, 16);
        }
        if (FAILED(hr)) {
            return false;
        }

        D3D11_BUFFER_DESC bufferDesc = {};
        bufferDesc.ByteWidth = 16;
        bufferDesc.Usage = D3D11_USAGE_DEFAULT;
        bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        hr = m_device->CreateBuffer(&bufferDesc, nullptr, m_regionBuffer.GetAddressOf());
        if (FAILED(hr) && errorText) {
            *errorText = QStringLiteral("CreateBuffer(AI region constants) failed: 0x%1")
                             .arg(static_cast<qulonglong>(hr), 0, 16);
        }
        return SUCCEEDED(hr);
    }

public:
    void releaseDeviceResources()
    {
        m_sampleYView.Reset();
        m_sampleUvView.Reset();
        m_sampleNv12Texture.Reset();
        m_sampleSourceTexture = nullptr;
        m_sampleSourceSlice = 0;
        m_sampleSourceFrameId = 0;
        m_sampleSourceValid = false;
        m_directViews.clear();
        m_directTexture = nullptr;
        m_directFormat = DXGI_FORMAT_UNKNOWN;
        m_directArraySize = 0;
        m_directDisabled = false;
        for (RgbaSlot &slot : m_rgbaSlots) {
            slot.renderTargetView.Reset();
            slot.texture.Reset();
        }
        for (PlaneSlot &slot : m_planeSlots) {
            slot.yRenderTargetView.Reset();
            slot.uvRenderTargetView.Reset();
            slot.yTexture.Reset();
            slot.uvTexture.Reset();
        }
        m_sampler.Reset();
        m_regionBuffer.Reset();
        m_planePixelShader.Reset();
        m_pixelShader.Reset();
        m_vertexShader.Reset();
        m_multithread.Reset();
        m_context.Reset();
        m_device.Reset();
        m_sampleSize = QSize();
        m_sampleFormat = DXGI_FORMAT_UNKNOWN;
        m_rgbaSize = QSize();
        m_planeSize = QSize();
        m_nextRgbaSlot = 0;
        m_nextPlaneSlot = 0;
    }

private:
    struct RgbaSlot
    {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> renderTargetView;
    };

    struct PlaneSlot
    {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> yTexture;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> uvTexture;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> yRenderTargetView;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> uvRenderTargetView;
    };

    struct SliceViews
    {
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> y;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> uv;
    };

    std::mutex m_mutex;
    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
    Microsoft::WRL::ComPtr<ID3D10Multithread> m_multithread;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_sampleNv12Texture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_sampleYView;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_sampleUvView;
    ID3D11Texture2D *m_sampleSourceTexture = nullptr;
    quint32 m_sampleSourceSlice = 0;
    quint64 m_sampleSourceFrameId = 0;
    bool m_sampleSourceValid = false;
    ID3D11Texture2D *m_directTexture = nullptr;
    DXGI_FORMAT m_directFormat = DXGI_FORMAT_UNKNOWN;
    UINT m_directArraySize = 0;
    bool m_directDisabled = false;
    std::vector<SliceViews> m_directViews;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vertexShader;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_pixelShader;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_sampler;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_regionBuffer;
    std::array<RgbaSlot, 4> m_rgbaSlots;
    std::array<PlaneSlot, 4> m_planeSlots;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_planePixelShader;
    QSize m_sampleSize;
    QSize m_rgbaSize;
    QSize m_planeSize;
    DXGI_FORMAT m_sampleFormat = DXGI_FORMAT_UNKNOWN;
    size_t m_nextRgbaSlot = 0;
    size_t m_nextPlaneSlot = 0;
};

D3D11AiFrameConverter &d3d11AiFrameConverter()
{
    static D3D11AiFrameConverter converter;
    return converter;
}

class D3D11Nv12FrameCopier
{
public:
    bool copy(const qsc::GpuVideoFrame &frame,
              AiVisionObserver::GpuTextureRef *outputTexture,
              double *elapsedMs,
              QString *errorText)
    {
        if (elapsedMs) {
            *elapsedMs = 0.0;
        }
        if (!frame.isValid() || frame.memoryType != qsc::VideoFrameMemoryType::D3D11Texture2D || !outputTexture) {
            if (errorText) {
                *errorText = QStringLiteral("invalid D3D11 NV12 copy frame");
            }
            return false;
        }

        QElapsedTimer timer;
        timer.start();

        ID3D11Texture2D *sourceTexture = static_cast<ID3D11Texture2D *>(frame.texture);
        Microsoft::WRL::ComPtr<ID3D11Device> sourceDevice;
        sourceTexture->GetDevice(sourceDevice.GetAddressOf());
        if (!sourceDevice) {
            if (errorText) {
                *errorText = QStringLiteral("D3D11 NV12 copy frame has no source device");
            }
            return false;
        }
        qsc::d3d11::ScopedDeviceExecutionLock deviceExecutionGuard(sourceDevice.Get());
        std::lock_guard<std::mutex> guard(m_mutex);
        if (!ensureDevice(sourceDevice.Get(), errorText)) {
            return false;
        }

        D3D11_TEXTURE2D_DESC sourceDesc = {};
        sourceTexture->GetDesc(&sourceDesc);
        if (sourceDesc.Format != DXGI_FORMAT_NV12) {
            if (errorText) {
                *errorText = QStringLiteral("unsupported D3D11 NV12 copy format: %1").arg(static_cast<int>(sourceDesc.Format));
            }
            return false;
        }
        if (frame.arraySlice >= sourceDesc.ArraySize) {
            if (errorText) {
                *errorText = QStringLiteral("invalid D3D11 NV12 copy array slice");
            }
            return false;
        }
        if (!ensureSlots(sourceDesc, errorText)) {
            return false;
        }

        Slot &slot = m_slots[m_nextSlot % m_slots.size()];
        m_nextSlot = (m_nextSlot + 1) % m_slots.size();

        const UINT sourceSubresource = D3D11CalcSubresource(0, frame.arraySlice, sourceDesc.MipLevels);
        if (m_multithread) {
            m_multithread->Enter();
        }
        m_context->CopySubresourceRegion(slot.texture.Get(), 0, 0, 0, 0, sourceTexture, sourceSubresource, nullptr);
        m_context->Flush();
        if (m_multithread) {
            m_multithread->Leave();
        }

        outputTexture->reset(slot.texture.Get());
        if (elapsedMs) {
            *elapsedMs = static_cast<double>(timer.nsecsElapsed()) / 1000000.0;
        }
        return true;
    }

private:
    struct Slot
    {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    };

    bool ensureDevice(ID3D11Device *device, QString *errorText)
    {
        if (!device) {
            return false;
        }
        if (m_device.Get() == device && m_context) {
            return true;
        }
        releaseDeviceResources();
        m_device = device;
        m_device->GetImmediateContext(m_context.GetAddressOf());
        if (!m_context) {
            if (errorText) {
                *errorText = QStringLiteral("D3D11 NV12 copy immediate context unavailable");
            }
            releaseDeviceResources();
            return false;
        }
        if (SUCCEEDED(m_device.As(&m_multithread)) && m_multithread) {
            m_multithread->SetMultithreadProtected(TRUE);
        }
        return true;
    }

    bool ensureSlots(const D3D11_TEXTURE2D_DESC &sourceDesc, QString *errorText)
    {
        const QSize size(static_cast<int>(sourceDesc.Width), static_cast<int>(sourceDesc.Height));
        if (m_size == size && m_slots[0].texture) {
            return true;
        }

        for (Slot &slot : m_slots) {
            slot.texture.Reset();
        }
        m_size = QSize();
        m_nextSlot = 0;

        D3D11_TEXTURE2D_DESC desc = sourceDesc;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = 0;
        desc.MiscFlags = 0;

        for (Slot &slot : m_slots) {
            const HRESULT hr = m_device->CreateTexture2D(&desc, nullptr, slot.texture.GetAddressOf());
            if (FAILED(hr)) {
                if (errorText) {
                    *errorText = QStringLiteral("CreateTexture2D(AI NV12 ring) failed: 0x%1")
                                     .arg(static_cast<qulonglong>(hr), 0, 16);
                }
                return false;
            }
        }

        m_size = size;
        return true;
    }

public:
    void releaseDeviceResources()
    {
        for (Slot &slot : m_slots) {
            slot.texture.Reset();
        }
        m_multithread.Reset();
        m_context.Reset();
        m_device.Reset();
        m_size = QSize();
        m_nextSlot = 0;
    }

private:
    std::mutex m_mutex;
    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
    Microsoft::WRL::ComPtr<ID3D10Multithread> m_multithread;
    std::array<Slot, 4> m_slots;
    QSize m_size;
    size_t m_nextSlot = 0;
};

D3D11Nv12FrameCopier &d3d11Nv12FrameCopier()
{
    static D3D11Nv12FrameCopier copier;
    return copier;
}

struct CpuYuvReadbackFrame
{
    int width = 0;
    int height = 0;
    int linesizeY = 0;
    int linesizeU = 0;
    int linesizeV = 0;
    QByteArray planeY;
    QByteArray planeU;
    QByteArray planeV;
};

class D3D11Nv12ReadbackConverter
{
public:
    bool readback(const qsc::GpuVideoFrame &frame,
                  CpuYuvReadbackFrame *output,
                  double *elapsedMs,
                  QString *errorText)
    {
        if (elapsedMs) {
            *elapsedMs = 0.0;
        }
        if (!frame.isValid() || frame.memoryType != qsc::VideoFrameMemoryType::D3D11Texture2D || !output) {
            if (errorText) {
                *errorText = QStringLiteral("invalid D3D11 readback frame");
            }
            return false;
        }

        QElapsedTimer timer;
        timer.start();

        ID3D11Texture2D *sourceTexture = static_cast<ID3D11Texture2D *>(frame.texture);
        Microsoft::WRL::ComPtr<ID3D11Device> sourceDevice;
        sourceTexture->GetDevice(sourceDevice.GetAddressOf());
        if (!sourceDevice) {
            if (errorText) {
                *errorText = QStringLiteral("D3D11 readback frame has no source device");
            }
            return false;
        }
        qsc::d3d11::ScopedDeviceExecutionLock deviceExecutionGuard(sourceDevice.Get());
        std::lock_guard<std::mutex> guard(m_mutex);
        if (!ensureDevice(sourceDevice.Get(), errorText)) {
            return false;
        }

        D3D11_TEXTURE2D_DESC sourceDesc = {};
        sourceTexture->GetDesc(&sourceDesc);
        if (sourceDesc.Format != DXGI_FORMAT_NV12) {
            if (errorText) {
                *errorText = QStringLiteral("unsupported D3D11 readback format: %1").arg(static_cast<int>(sourceDesc.Format));
            }
            return false;
        }
        if (frame.arraySlice >= sourceDesc.ArraySize) {
            if (errorText) {
                *errorText = QStringLiteral("invalid D3D11 readback array slice");
            }
            return false;
        }

        const int width = frame.size.width();
        const int height = frame.size.height();
        if (width <= 0 || height <= 0
            || static_cast<UINT>(width) > sourceDesc.Width
            || static_cast<UINT>(height) > sourceDesc.Height) {
            if (errorText) {
                *errorText = QStringLiteral("invalid D3D11 readback size %1x%2 for texture %3x%4")
                                 .arg(width)
                                 .arg(height)
                                 .arg(sourceDesc.Width)
                                 .arg(sourceDesc.Height);
            }
            return false;
        }
        if (!ensureStagingTexture(sourceDesc, errorText)) {
            return false;
        }

        const UINT sourceSubresource = D3D11CalcSubresource(0, frame.arraySlice, sourceDesc.MipLevels);
        if (m_multithread) {
            m_multithread->Enter();
        }

        m_context->CopySubresourceRegion(m_stagingTexture.Get(), 0, 0, 0, 0, sourceTexture, sourceSubresource, nullptr);

        D3D11_MAPPED_SUBRESOURCE mapped = {};
        const HRESULT mapHr = m_context->Map(m_stagingTexture.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(mapHr)) {
            if (m_multithread) {
                m_multithread->Leave();
            }
            if (errorText) {
                *errorText = QStringLiteral("Map(D3D11 NV12 readback) failed: 0x%1").arg(static_cast<qulonglong>(mapHr), 0, 16);
            }
            return false;
        }

        const int uvWidth = (width + 1) / 2;
        const int uvHeight = (height + 1) / 2;
        output->width = width;
        output->height = height;
        output->linesizeY = width;
        output->linesizeU = uvWidth;
        output->linesizeV = uvWidth;
        output->planeY.resize(width * height);
        output->planeU.resize(uvWidth * uvHeight);
        output->planeV.resize(uvWidth * uvHeight);

        const auto *base = static_cast<const uint8_t *>(mapped.pData);
        char *dstY = output->planeY.data();
        for (int row = 0; row < height; ++row) {
            memcpy(dstY + row * width, base + row * mapped.RowPitch, width);
        }

        const uint8_t *uvBase = base + mapped.RowPitch * sourceDesc.Height;
        char *dstU = output->planeU.data();
        char *dstV = output->planeV.data();
        for (int row = 0; row < uvHeight; ++row) {
            const uint8_t *srcUv = uvBase + row * mapped.RowPitch;
            char *rowU = dstU + row * uvWidth;
            char *rowV = dstV + row * uvWidth;
            for (int column = 0; column < uvWidth; ++column) {
                rowU[column] = static_cast<char>(srcUv[column * 2]);
                rowV[column] = static_cast<char>(srcUv[column * 2 + 1]);
            }
        }

        m_context->Unmap(m_stagingTexture.Get(), 0);
        if (m_multithread) {
            m_multithread->Leave();
        }

        if (elapsedMs) {
            *elapsedMs = elapsedMsFromTimer(timer);
        }
        return true;
    }

private:
    static double elapsedMsFromTimer(const QElapsedTimer &timer)
    {
        return static_cast<double>(timer.nsecsElapsed()) / 1000000.0;
    }

    bool ensureDevice(ID3D11Device *device, QString *errorText)
    {
        if (!device) {
            return false;
        }
        if (m_device.Get() == device && m_context) {
            return true;
        }

        releaseDeviceResources();
        m_device = device;
        m_device->GetImmediateContext(m_context.GetAddressOf());
        if (!m_context) {
            if (errorText) {
                *errorText = QStringLiteral("D3D11 readback immediate context unavailable");
            }
            releaseDeviceResources();
            return false;
        }
        if (SUCCEEDED(m_device.As(&m_multithread)) && m_multithread) {
            m_multithread->SetMultithreadProtected(TRUE);
        }
        return true;
    }

    bool ensureStagingTexture(const D3D11_TEXTURE2D_DESC &sourceDesc, QString *errorText)
    {
        const QSize size(static_cast<int>(sourceDesc.Width), static_cast<int>(sourceDesc.Height));
        if (m_stagingTexture && m_stagingSize == size && m_stagingFormat == sourceDesc.Format) {
            return true;
        }

        m_stagingTexture.Reset();

        D3D11_TEXTURE2D_DESC stagingDesc = sourceDesc;
        stagingDesc.MipLevels = 1;
        stagingDesc.ArraySize = 1;
        stagingDesc.Usage = D3D11_USAGE_STAGING;
        stagingDesc.BindFlags = 0;
        stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        stagingDesc.MiscFlags = 0;

        const HRESULT hr = m_device->CreateTexture2D(&stagingDesc, nullptr, m_stagingTexture.GetAddressOf());
        if (FAILED(hr)) {
            if (errorText) {
                *errorText = QStringLiteral("CreateTexture2D(D3D11 NV12 staging) failed: 0x%1").arg(static_cast<qulonglong>(hr), 0, 16);
            }
            return false;
        }

        m_stagingSize = size;
        m_stagingFormat = sourceDesc.Format;
        return true;
    }

public:
    void releaseDeviceResources()
    {
        m_stagingTexture.Reset();
        m_multithread.Reset();
        m_context.Reset();
        m_device.Reset();
        m_stagingSize = QSize();
        m_stagingFormat = DXGI_FORMAT_UNKNOWN;
    }

private:
    std::mutex m_mutex;
    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
    Microsoft::WRL::ComPtr<ID3D10Multithread> m_multithread;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_stagingTexture;
    QSize m_stagingSize;
    DXGI_FORMAT m_stagingFormat = DXGI_FORMAT_UNKNOWN;
};

D3D11Nv12ReadbackConverter &d3d11Nv12ReadbackConverter()
{
    static D3D11Nv12ReadbackConverter converter;
    return converter;
}

void releaseSharedAiD3D11Resources()
{
    d3d11AiFrameConverter().releaseDeviceResources();
    d3d11Nv12FrameCopier().releaseDeviceResources();
    d3d11Nv12ReadbackConverter().releaseDeviceResources();
}
#endif

float rectArea(const QRectF &rect)
{
    return static_cast<float>(rect.width() * rect.height());
}

float rectAspectRatio(const QRectF &rect)
{
    return rect.width() > 0.0001 ? static_cast<float>(rect.height() / rect.width()) : 0.0f;
}

int boundedRawFrameHoldFrames(int frames)
{
    return std::max(0, std::min(kMaxRawFrameHoldFrames, frames));
}

qreal rectCenterDistance(const QRectF &lhs, const QRectF &rhs)
{
    const QPointF a = lhs.center();
    const QPointF b = rhs.center();
    const qreal dx = a.x() - b.x();
    const qreal dy = a.y() - b.y();
    return std::sqrt(dx * dx + dy * dy);
}

qreal rectDiagonal(const QRectF &rect)
{
    return std::sqrt(rect.width() * rect.width() + rect.height() * rect.height());
}

void copyPlane(const uint8_t *src, int srcStride, int width, int height, QByteArray *dst)
{
    if (!src || !dst || width <= 0 || height <= 0 || srcStride <= 0) {
        return;
    }

    dst->resize(srcStride * height);
    char *buffer = dst->data();
    for (int row = 0; row < height; ++row) {
        memcpy(buffer + row * srcStride, src + row * srcStride, srcStride);
    }
}

float iou(const QRectF &lhs, const QRectF &rhs)
{
    const QRectF inter = lhs.intersected(rhs);
    if (inter.isEmpty()) {
        return 0.0f;
    }

    const float interArea = static_cast<float>(inter.width() * inter.height());
    const float unionArea = static_cast<float>(lhs.width() * lhs.height() + rhs.width() * rhs.height()) - interArea;
    if (unionArea <= 0.0f) {
        return 0.0f;
    }
    return interArea / unionArea;
}

const char *const kCocoClassNames[] = {
    "person", "bicycle", "car", "motorcycle", "airplane", "bus", "train", "truck", "boat", "traffic light",
    "fire hydrant", "stop sign", "parking meter", "bench", "bird", "cat", "dog", "horse", "sheep", "cow",
    "elephant", "bear", "zebra", "giraffe", "backpack", "umbrella", "handbag", "tie", "suitcase", "frisbee",
    "skis", "snowboard", "sports ball", "kite", "baseball bat", "baseball glove", "skateboard", "surfboard", "tennis racket", "bottle",
    "wine glass", "cup", "fork", "knife", "spoon", "bowl", "banana", "apple", "sandwich", "orange",
    "broccoli", "carrot", "hot dog", "pizza", "donut", "cake", "chair", "couch", "potted plant", "bed",
    "dining table", "toilet", "tv", "laptop", "mouse", "remote", "keyboard", "cell phone", "microwave", "oven",
    "toaster", "sink", "refrigerator", "book", "clock", "vase", "scissors", "teddy bear", "hair drier", "toothbrush"
};

} // namespace

AiVisionObserver::AiVisionObserver(const Settings &settings, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_env(ORT_LOGGING_LEVEL_WARNING, "QtScrcpyAi")
    , m_modelName(QFileInfo(settings.modelPath).fileName())
    , m_sessionId(g_nextAiVisionSessionId.fetch_add(1, std::memory_order_relaxed))
    , m_lastAcceptedFrameAt(std::chrono::steady_clock::now() - std::chrono::milliseconds(1000))
    , m_acceptFramesAfter(std::chrono::steady_clock::time_point::min())
    , m_lastLoggedAt(std::chrono::steady_clock::now() - std::chrono::seconds(5))
{
    g_activeAiVisionObservers.fetch_add(1, std::memory_order_relaxed);
    m_rawFrameHoldFrames.store(boundedRawFrameHoldFrames(settings.rawFrameHoldFrames));
    qRegisterMetaType<AiOverlayState>("AiOverlayState");
    qRegisterMetaType<AiDetectionOverlayItem>("AiDetectionOverlayItem");

    m_statusLogPath = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("ai_status_live.log"));

    m_lastState = buildStatusState(
        settings.modelPath.trimmed().isEmpty()
            ? QStringLiteral("AI: no model selected")
            : QStringLiteral("AI: loading %1").arg(m_modelName));
    writeStatusLog(m_lastState);

    const QString hwDecode = qEnvironmentVariable("QTSCRCPY_VIDEO_HWDEC").toLower();
    const bool d3d11ZeroCopyRequested = qEnvironmentVariableIntValue("QTSCRCPY_VIDEO_HWDEC_ZERO_COPY") > 0
        && hwDecode.contains(QStringLiteral("d3d11"));
    m_deferSessionUntilGpuFrame.store(d3d11ZeroCopyRequested && !settings.modelPath.trimmed().isEmpty());
    m_directD3D11Nv12InputDisabled.store(qEnvironmentVariableIntValue("QTSCRCPY_AI_D3D11_NV12_DIRECT") <= 0);
    if (m_deferSessionUntilGpuFrame.load()) {
        m_lastState = buildStatusState(QStringLiteral("AI: waiting D3D11 frame for CUDA bind"));
        writeStatusLog(m_lastState);
        startGpuIngestThread();
        return;
    }

    QString errorMessage;
    m_sessionReady = initializeSession(&errorMessage);
    if (!m_sessionReady) {
        m_initError = errorMessage;
        m_lastState = buildStatusState(QStringLiteral("AI: %1").arg(m_initError));
        writeStatusLog(m_lastState);
        return;
    }
    writeStatusLog(m_lastState);

    startGpuIngestThread();
    startWorkerThreads();
}

void AiVisionObserver::startWorkerThreads()
{
    if (m_workerThread.joinable()) {
        return;
    }
    m_workerThread = std::thread(&AiVisionObserver::workerLoop, this);
}

void AiVisionObserver::startGpuIngestThread()
{
    if (m_gpuIngestThread.joinable()) {
        return;
    }
    m_stopGpuIngest.store(false, std::memory_order_release);
    m_gpuIngestThread = std::thread(&AiVisionObserver::gpuIngestLoop, this);
}

void AiVisionObserver::stopGpuIngestThread()
{
    m_stopGpuIngest.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> guard(m_gpuIngestMutex);
        m_pendingGpuFrame = qsc::GpuVideoFrame();
        m_hasPendingGpuFrame = false;
    }
    m_gpuIngestWake.notify_all();
    if (m_gpuIngestThread.joinable()) {
        m_gpuIngestThread.join();
    }
}

void AiVisionObserver::gpuIngestLoop()
{
    for (;;) {
        qsc::GpuVideoFrame frame;
        {
            std::unique_lock<std::mutex> lock(m_gpuIngestMutex);
            m_gpuIngestWake.wait(lock, [this]() {
                return m_stopGpuIngest.load(std::memory_order_acquire) || m_hasPendingGpuFrame;
            });
            if (m_stopGpuIngest.load(std::memory_order_acquire)) {
                m_pendingGpuFrame = qsc::GpuVideoFrame();
                m_hasPendingGpuFrame = false;
                return;
            }
            frame = m_pendingGpuFrame;
            m_pendingGpuFrame = qsc::GpuVideoFrame();
            m_hasPendingGpuFrame = false;
        }
        if (frame.isValid()) {
            ++m_gpuIngestProcessedFrames;
            processGpuFrameOnIngestThread(frame);
        }
    }
}

#if defined(Q_OS_WIN)
bool AiVisionObserver::bindCudaD3D11DeviceBeforeSession(void *d3d11Device, QString *errorMessage)
{
    if (!d3d11Device) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("D3D11 device is empty");
        }
        return false;
    }

    QString cudaLoadError;
    CudaRuntimeApi &api = cudaRuntimeApi();
    if (!api.ensureLoaded(&cudaLoadError)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("CUDA runtime unavailable before D3D11 bind: %1").arg(cudaLoadError);
        }
        return false;
    }
    if (!api.hasD3D11Interop()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("CUDA D3D11 interop symbols are unavailable");
        }
        return false;
    }

    const CudaError bindError = api.cudaD3D11SetDirect3DDevice(d3d11Device, 0);
    if (bindError != kCudaSuccess) {
        if (errorMessage) {
            *errorMessage = api.errorString("cudaD3D11SetDirect3DDevice(pre-ORT)", bindError);
        }
        return false;
    }

    m_boundD3D11Device.reset(d3d11Device);
    m_cudaD3D11DeviceBoundBeforeSession.store(true);
    return true;
}

bool AiVisionObserver::initializeSessionForGpuFrame(const qsc::GpuVideoFrame &frame)
{
    if (m_sessionReady) {
        return true;
    }
    if (!m_deferSessionUntilGpuFrame.load()) {
        return false;
    }

    std::lock_guard<std::mutex> initGuard(m_sessionInitMutex);
    if (m_sessionReady) {
        return true;
    }
    if (!frame.isValid() || frame.memoryType != qsc::VideoFrameMemoryType::D3D11Texture2D) {
        return false;
    }

    ID3D11Texture2D *sourceTexture = static_cast<ID3D11Texture2D *>(frame.texture);
    Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice;
    sourceTexture->GetDevice(d3dDevice.GetAddressOf());
    if (!d3dDevice) {
        m_initError = QStringLiteral("D3D11 frame has no source device");
        m_lastState = buildStatusState(QStringLiteral("AI: %1").arg(m_initError));
        m_deferSessionUntilGpuFrame.store(false);
        m_gpuFrameInputDisabled.store(true);
        writeStatusLog(m_lastState);
        emit overlayUpdated(m_lastState);
        return false;
    }

    m_lastState = buildStatusState(QStringLiteral("AI: binding D3D11 device before TensorRT"));
    writeStatusLog(m_lastState);
    emit overlayUpdated(m_lastState);

    QString errorMessage;
    m_sessionReady = initializeSession(&errorMessage, d3dDevice.Get());
    if (!m_sessionReady) {
        m_initError = errorMessage;
        m_lastState = buildStatusState(QStringLiteral("AI: %1").arg(m_initError));
        m_deferSessionUntilGpuFrame.store(false);
        m_gpuFrameInputDisabled.store(true);
        writeStatusLog(m_lastState);
        emit overlayUpdated(m_lastState);
        return false;
    }

    m_deferSessionUntilGpuFrame.store(false);
    m_gpuFrameInputDisabled.store(false);
    m_acceptFramesAfter = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
    writeStatusLog(m_lastState);
    emit overlayUpdated(m_lastState);
    startWorkerThreads();
    return true;
}
#endif

void AiVisionObserver::shutdown()
{
    if (m_shutdownStarted.exchange(true, std::memory_order_acq_rel)) {
        return;
    }

    stopGpuIngestThread();
    m_stopWorker.store(true, std::memory_order_release);
    m_queueWake.notify_all();
    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }
    {
        std::lock_guard<std::mutex> guard(m_parallelInferenceMutex);
        m_parallelStop = true;
        m_parallelHasJob = false;
        m_parallelJobDone = true;
        m_parallelJobFrame = nullptr;
    }
    m_parallelInferenceWake.notify_all();
    if (m_parallelInferenceThread.joinable()) {
        m_parallelInferenceThread.join();
    }
    {
        std::lock_guard<std::mutex> guard(m_queueMutex);
        m_pendingFrame = PendingFrame();
        m_hasPendingFrame = false;
    }
    {
        std::lock_guard<std::mutex> guard(m_gpuIngestMutex);
        m_pendingGpuFrame = qsc::GpuVideoFrame();
        m_hasPendingGpuFrame = false;
    }
    m_workerBusy.store(false, std::memory_order_release);
    releaseCudaFrameBuffer();
    releaseCudaIoBuffers();
    m_session.reset();
    m_sessionReady = false;
    m_deferSessionUntilGpuFrame.store(false, std::memory_order_release);
    m_gpuFrameInputDisabled.store(true, std::memory_order_release);
    m_boundD3D11Device.reset();
    m_cudaD3D11DeviceBoundBeforeSession.store(false, std::memory_order_release);
#if defined(Q_OS_WIN)
    const int remainingObservers = g_activeAiVisionObservers.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (remainingObservers <= 0) {
        releaseSharedAiD3D11Resources();
    }
#else
    g_activeAiVisionObservers.fetch_sub(1, std::memory_order_acq_rel);
#endif
    writePipelineProbe(true);
    writeStatusLog(buildStatusState(QStringLiteral("AI: session closed")));
}

AiVisionObserver::~AiVisionObserver()
{
    shutdown();
}

AiOverlayState AiVisionObserver::currentOverlayState() const
{
    std::lock_guard<std::mutex> guard(m_stateMutex);
    return m_lastState;
}

void AiVisionObserver::setRawFrameHoldFrames(int frames)
{
    m_rawFrameHoldFrames.store(boundedRawFrameHoldFrames(frames));
}

void AiVisionObserver::onFrame(int width, int height, uint8_t *dataY, uint8_t *dataU, uint8_t *dataV,
                               int linesizeY, int linesizeU, int linesizeV, qint64 framePtsUs)
{
    if (m_shutdownStarted.load(std::memory_order_acquire)
        || !m_sessionReady
        || width <= 0
        || height <= 0
        || !dataY
        || !dataU
        || !dataV) {
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> guard(m_queueMutex);
        if (m_workerBusy.load(std::memory_order_acquire)) {
            ++m_pipelineDroppedBusyFrames;
            writePipelineProbe(false, true);
            return;
        }
        if (m_hasPendingFrame) {
            ++m_pipelineDroppedPendingFrames;
            writePipelineProbe(false, true);
            return;
        }
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastAcceptedFrameAt).count() < m_frameIntervalMs) {
            ++m_pipelineDroppedIntervalFrames;
            writePipelineProbe(false, true);
            return;
        }
    }

    ++m_pipelineAcceptedFrames;
    PendingFrame nextFrame;
    nextFrame.width = width;
    nextFrame.height = height;
    nextFrame.linesizeY = linesizeY;
    nextFrame.linesizeU = linesizeU;
    nextFrame.linesizeV = linesizeV;
    ++nextFrame.sequence;
    QElapsedTimer copyTimer;
    copyTimer.start();
    copyPlane(dataY, linesizeY, width, height, &nextFrame.planeY);
    copyPlane(dataU, linesizeU, (width + 1) / 2, (height + 1) / 2, &nextFrame.planeU);
    copyPlane(dataV, linesizeV, (width + 1) / 2, (height + 1) / 2, &nextFrame.planeV);
    nextFrame.copyMs = elapsedMs(copyTimer);

    {
        std::lock_guard<std::mutex> guard(m_queueMutex);
        if (m_workerBusy.load(std::memory_order_acquire)) {
            ++m_pipelineDroppedBusyFrames;
            writePipelineProbe(false, true);
            return;
        }
        if (m_hasPendingFrame) {
            ++m_pipelineDroppedPendingFrames;
            writePipelineProbe(false, true);
            return;
        }
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastAcceptedFrameAt).count() < m_frameIntervalMs) {
            ++m_pipelineDroppedIntervalFrames;
            writePipelineProbe(false, true);
            return;
        }

        m_lastAcceptedFrameAt = now;
        stampPendingFrameTiming(framePtsUs, now);
        nextFrame.frameAcceptedNs = m_pendingFrame.frameAcceptedNs;
        nextFrame.frameObservedNs = m_pendingFrame.frameObservedNs;
        nextFrame.framePtsUs = m_pendingFrame.framePtsUs;
        nextFrame.sequence = m_pendingFrame.sequence + 1;
        m_pendingFrame = std::move(nextFrame);
        m_hasPendingFrame = true;
        ++m_pipelinePublishedFrames;
    }
    m_queueWake.notify_one();
    writePipelineProbe();
}

#if defined(Q_OS_WIN)
bool AiVisionObserver::copyGpuFrameToCpuYuv(const qsc::GpuVideoFrame &frame, PendingFrame *output,
                                            double *copyMs, QString *errorText) const
{
    if (!output) {
        if (errorText) {
            *errorText = QStringLiteral("missing CPU YUV output frame");
        }
        return false;
    }

    CpuYuvReadbackFrame cpuFrame;
    double readbackMs = 0.0;
    if (!d3d11Nv12ReadbackConverter().readback(frame, &cpuFrame, &readbackMs, errorText)) {
        return false;
    }

    output->width = cpuFrame.width;
    output->height = cpuFrame.height;
    output->linesizeY = cpuFrame.linesizeY;
    output->linesizeU = cpuFrame.linesizeU;
    output->linesizeV = cpuFrame.linesizeV;
    output->copyMs = readbackMs;
    output->planeY = std::move(cpuFrame.planeY);
    output->planeU = std::move(cpuFrame.planeU);
    output->planeV = std::move(cpuFrame.planeV);
    output->linesizeRgba = 0;
    output->gpuRgbaTexture.reset();
    output->gpuNv12Texture.reset();
    output->gpuArraySlice = 0;
    output->preparedModelWidth = 0;
    output->preparedModelHeight = 0;
    output->preparedFullLineSizeRgba = 0;
    output->gpuPreparedFullRgbaTexture.reset();
    output->preparedFullLineSizeY = 0;
    output->preparedFullLineSizeUv = 0;
    output->gpuPreparedFullYTexture.reset();
    output->gpuPreparedFullUvTexture.reset();
    output->preparedCenterLineSizeRgba = 0;
    output->gpuPreparedCenterRgbaTexture.reset();
    output->preparedCenterLineSizeY = 0;
    output->preparedCenterLineSizeUv = 0;
    output->gpuPreparedCenterYTexture.reset();
    output->gpuPreparedCenterUvTexture.reset();
    output->preparedCenterLeft = 0;
    output->preparedCenterTop = 0;
    output->preparedCenterWidth = 0;
    output->preparedCenterHeight = 0;
    output->preparedDirectSource = false;
    if (copyMs) {
        *copyMs = readbackMs;
    }
    return true;
}
#endif

void AiVisionObserver::onGpuFrame(const qsc::GpuVideoFrame &frame)
{
    if (m_shutdownStarted.load(std::memory_order_acquire)
        || !frame.isValid()
        || !m_gpuIngestThread.joinable()) {
        return;
    }

    {
        std::lock_guard<std::mutex> guard(m_gpuIngestMutex);
        ++m_gpuIngestQueuedFrames;
        if (m_hasPendingGpuFrame) {
            ++m_gpuIngestCoalescedFrames;
        }
        m_pendingGpuFrame = frame;
        m_hasPendingGpuFrame = true;
    }
    m_gpuIngestWake.notify_one();
    writePipelineProbe();
}

void AiVisionObserver::processGpuFrameOnIngestThread(const qsc::GpuVideoFrame &frame)
{
    if (m_shutdownStarted.load(std::memory_order_acquire) || !frame.isValid()) {
        return;
    }
    const qint64 framePtsUs = frame.framePtsUs;

#if defined(Q_OS_WIN)
    quint64 pipelineDeviceExecutionId = 0;
    if (frame.memoryType == qsc::VideoFrameMemoryType::D3D11Texture2D && frame.texture) {
        ID3D11Texture2D *sourceTexture = static_cast<ID3D11Texture2D *>(frame.texture);
        Microsoft::WRL::ComPtr<ID3D11Device> sourceDevice;
        sourceTexture->GetDevice(sourceDevice.GetAddressOf());
        pipelineDeviceExecutionId = qsc::d3d11::deviceExecutionId(sourceDevice.Get());
    }
    m_lastPipelineDeviceExecutionId.store(pipelineDeviceExecutionId, std::memory_order_release);

    if (!m_sessionReady) {
        if (!initializeSessionForGpuFrame(frame)) {
            return;
        }
        return;
    }
    if (!m_sessionReady || m_gpuFrameInputDisabled.load()) {
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    if (now < m_acceptFramesAfter) {
        ++m_pipelineDroppedIntervalFrames;
        writePipelineProbe();
        return;
    }
    {
        std::lock_guard<std::mutex> guard(m_queueMutex);
        if (m_workerBusy.load(std::memory_order_acquire)) {
            ++m_pipelineDroppedBusyFrames;
            writePipelineProbe(false, true);
            return;
        }
        if (m_hasPendingFrame) {
            ++m_pipelineDroppedPendingFrames;
            writePipelineProbe(false, true);
            return;
        }
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastAcceptedFrameAt).count() < m_frameIntervalMs) {
            ++m_pipelineDroppedIntervalFrames;
            writePipelineProbe(false, true);
            return;
        }
    }
    ++m_pipelineAcceptedFrames;

    if (!m_gpuFrameInputDisabled.load()) {
        static const bool directD3D11Nv12SourceInputEnabled =
            qEnvironmentVariableIntValue("QTSCRCPY_AI_D3D11_NV12_SOURCE_DIRECT") > 0;
        if (directD3D11Nv12SourceInputEnabled && !m_directD3D11Nv12InputDisabled.load()) {
            m_lastPipelineD3dPath.store(AiD3dPathSourceDirect, std::memory_order_release);
            ID3D11Texture2D *sourceTexture = static_cast<ID3D11Texture2D *>(frame.texture);
            D3D11_TEXTURE2D_DESC sourceDesc = {};
            sourceTexture->GetDesc(&sourceDesc);
            if (sourceDesc.Format == DXGI_FORMAT_NV12
                && frame.arraySlice < sourceDesc.ArraySize
                && sourceDesc.Width >= static_cast<UINT>(frame.size.width())
                && sourceDesc.Height >= static_cast<UINT>(frame.size.height())) {
                std::lock_guard<std::mutex> guard(m_queueMutex);
                if (m_workerBusy.load(std::memory_order_acquire)) {
                    ++m_pipelineDroppedBusyFrames;
                    writePipelineProbe(false, true);
                    return;
                }
                if (m_hasPendingFrame) {
                    ++m_pipelineDroppedPendingFrames;
                    writePipelineProbe(false, true);
                    return;
                }
                if (std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastAcceptedFrameAt).count() < m_frameIntervalMs) {
                    ++m_pipelineDroppedIntervalFrames;
                    writePipelineProbe(false, true);
                    return;
                }

                m_lastAcceptedFrameAt = now;
                stampPendingFrameTiming(framePtsUs, now);
                m_pendingFrame.width = frame.size.width();
                m_pendingFrame.height = frame.size.height();
                m_pendingFrame.linesizeY = frame.size.width();
                m_pendingFrame.linesizeU = frame.size.width();
                m_pendingFrame.linesizeV = 0;
                m_pendingFrame.linesizeRgba = 0;
                m_pendingFrame.planeY.clear();
                m_pendingFrame.planeU.clear();
                m_pendingFrame.planeV.clear();
                m_pendingFrame.gpuRgbaTexture.reset();
                m_pendingFrame.gpuNv12Texture.reset(sourceTexture);
                m_pendingFrame.sourceLease = frame.lease;
                m_pendingFrame.gpuArraySlice = frame.arraySlice;
                m_pendingFrame.preparedModelWidth = 0;
                m_pendingFrame.preparedModelHeight = 0;
                m_pendingFrame.preparedFullLineSizeRgba = 0;
                m_pendingFrame.gpuPreparedFullRgbaTexture.reset();
                m_pendingFrame.preparedFullLineSizeY = 0;
                m_pendingFrame.preparedFullLineSizeUv = 0;
                m_pendingFrame.gpuPreparedFullYTexture.reset();
                m_pendingFrame.gpuPreparedFullUvTexture.reset();
                m_pendingFrame.preparedCenterLineSizeRgba = 0;
                m_pendingFrame.gpuPreparedCenterRgbaTexture.reset();
                m_pendingFrame.preparedCenterLineSizeY = 0;
                m_pendingFrame.preparedCenterLineSizeUv = 0;
                m_pendingFrame.gpuPreparedCenterYTexture.reset();
                m_pendingFrame.gpuPreparedCenterUvTexture.reset();
                m_pendingFrame.preparedCenterLeft = 0;
                m_pendingFrame.preparedCenterTop = 0;
                m_pendingFrame.preparedCenterWidth = 0;
                m_pendingFrame.preparedCenterHeight = 0;
                m_pendingFrame.preparedDirectSource = false;
                ++m_pendingFrame.sequence;
                m_pendingFrame.copyMs = 0.0;
                m_hasPendingFrame = true;
                ++m_pipelinePublishedFrames;
                m_queueWake.notify_one();
                writePipelineProbe(false, true);
                return;
            }
            m_directD3D11Nv12InputDisabled.store(true);
            writeStatusLog(buildStatusState(QStringLiteral("AI: D3D11 NV12 source direct disabled: unsupported source texture")));
        }

        static const bool preparedD3D11InputEnabled =
            !qEnvironmentVariableIsSet("QTSCRCPY_AI_D3D11_PREPARED_INPUT")
            || qEnvironmentVariableIntValue("QTSCRCPY_AI_D3D11_PREPARED_INPUT") > 0;
        if (preparedD3D11InputEnabled && m_modelWidth > 0 && m_modelHeight > 0) {
            PendingFrame shapeFrame;
            shapeFrame.width = frame.size.width();
            shapeFrame.height = frame.size.height();
            const FrameRegion fullRegion = { 0, 0, shapeFrame.width, shapeFrame.height };
            const FrameRegion centerRegion = buildCenterCropRegion(shapeFrame);
            const LetterboxParams fullLetterbox = buildLetterbox(fullRegion.width, fullRegion.height);
            const LetterboxParams centerLetterbox = buildLetterbox(centerRegion.width, centerRegion.height);
            static const bool preparedNv12PlaneInputEnabled =
                qEnvironmentVariableIntValue("QTSCRCPY_AI_D3D11_NV12_PLANE_PREPARED") > 0;
            if (preparedNv12PlaneInputEnabled) {
                m_lastPipelineD3dPath.store(AiD3dPathPreparedNv12Planes, std::memory_order_release);
                GpuTextureRef fullPreparedYTexture;
                GpuTextureRef fullPreparedUvTexture;
                GpuTextureRef centerPreparedYTexture;
                GpuTextureRef centerPreparedUvTexture;
                int fullPreparedLineSizeY = 0;
                int fullPreparedLineSizeUv = 0;
                int centerPreparedLineSizeY = 0;
                int centerPreparedLineSizeUv = 0;
                double fullPreparedMs = 0.0;
                double centerPreparedMs = 0.0;
                bool fullPreparedDirectSource = false;
                bool centerPreparedDirectSource = false;
                QString preparedErrorText;
                const bool hasCenterRegion = centerRegion.isValid();
                const bool fullPrepared = d3d11AiFrameConverter().convertRegionToNv12Planes(
                    frame,
                    fullRegion.left,
                    fullRegion.top,
                    fullRegion.width,
                    fullRegion.height,
                    static_cast<int>(m_modelWidth),
                    static_cast<int>(m_modelHeight),
                    static_cast<int>(std::round(fullLetterbox.padX)),
                    static_cast<int>(std::round(fullLetterbox.padY)),
                    fullLetterbox.resizedWidth,
                    fullLetterbox.resizedHeight,
                    &fullPreparedYTexture,
                    &fullPreparedUvTexture,
                    &fullPreparedLineSizeY,
                    &fullPreparedLineSizeUv,
                    &fullPreparedMs,
                    &preparedErrorText,
                    !hasCenterRegion,
                    &fullPreparedDirectSource);
                const bool centerPrepared = hasCenterRegion
                    && d3d11AiFrameConverter().convertRegionToNv12Planes(
                        frame,
                        centerRegion.left,
                        centerRegion.top,
                        centerRegion.width,
                        centerRegion.height,
                        static_cast<int>(m_modelWidth),
                        static_cast<int>(m_modelHeight),
                        static_cast<int>(std::round(centerLetterbox.padX)),
                        static_cast<int>(std::round(centerLetterbox.padY)),
                        centerLetterbox.resizedWidth,
                        centerLetterbox.resizedHeight,
                        &centerPreparedYTexture,
                        &centerPreparedUvTexture,
                        &centerPreparedLineSizeY,
                        &centerPreparedLineSizeUv,
                        &centerPreparedMs,
                        &preparedErrorText,
                        true,
                        &centerPreparedDirectSource);
                if (fullPrepared && centerPrepared) {
                    std::lock_guard<std::mutex> guard(m_queueMutex);
                    if (m_workerBusy.load(std::memory_order_acquire)) {
                        ++m_pipelineDroppedBusyFrames;
                        writePipelineProbe(false, true);
                        return;
                    }
                    if (m_hasPendingFrame) {
                        ++m_pipelineDroppedPendingFrames;
                        writePipelineProbe(false, true);
                        return;
                    }
                    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastAcceptedFrameAt).count() < m_frameIntervalMs) {
                        ++m_pipelineDroppedIntervalFrames;
                        writePipelineProbe(false, true);
                        return;
                    }

                    m_lastAcceptedFrameAt = now;
                    stampPendingFrameTiming(framePtsUs, now);
                    m_pendingFrame.width = frame.size.width();
                    m_pendingFrame.height = frame.size.height();
                    m_pendingFrame.linesizeY = 0;
                    m_pendingFrame.linesizeU = 0;
                    m_pendingFrame.linesizeV = 0;
                    m_pendingFrame.linesizeRgba = 0;
                    m_pendingFrame.planeY.clear();
                    m_pendingFrame.planeU.clear();
                    m_pendingFrame.planeV.clear();
                    m_pendingFrame.gpuRgbaTexture.reset();
                    m_pendingFrame.gpuNv12Texture.reset();
                    m_pendingFrame.gpuArraySlice = 0;
                    m_pendingFrame.preparedModelWidth = static_cast<int>(m_modelWidth);
                    m_pendingFrame.preparedModelHeight = static_cast<int>(m_modelHeight);
                    m_pendingFrame.preparedFullLineSizeRgba = 0;
                    m_pendingFrame.gpuPreparedFullRgbaTexture.reset();
                    m_pendingFrame.preparedFullLineSizeY = fullPreparedLineSizeY;
                    m_pendingFrame.preparedFullLineSizeUv = fullPreparedLineSizeUv;
                    m_pendingFrame.gpuPreparedFullYTexture = std::move(fullPreparedYTexture);
                    m_pendingFrame.gpuPreparedFullUvTexture = std::move(fullPreparedUvTexture);
                    m_pendingFrame.preparedCenterLineSizeRgba = 0;
                    m_pendingFrame.gpuPreparedCenterRgbaTexture.reset();
                    m_pendingFrame.preparedCenterLineSizeY = centerPreparedLineSizeY;
                    m_pendingFrame.preparedCenterLineSizeUv = centerPreparedLineSizeUv;
                    m_pendingFrame.gpuPreparedCenterYTexture = std::move(centerPreparedYTexture);
                    m_pendingFrame.gpuPreparedCenterUvTexture = std::move(centerPreparedUvTexture);
                    m_pendingFrame.preparedCenterLeft = centerRegion.left;
                    m_pendingFrame.preparedCenterTop = centerRegion.top;
                    m_pendingFrame.preparedCenterWidth = centerRegion.width;
                    m_pendingFrame.preparedCenterHeight = centerRegion.height;
                    m_pendingFrame.preparedDirectSource = fullPreparedDirectSource || centerPreparedDirectSource;
                    ++m_pendingFrame.sequence;
                    m_pendingFrame.copyMs = fullPreparedMs + centerPreparedMs;
                    m_hasPendingFrame = true;
                    ++m_pipelinePublishedFrames;
                    m_queueWake.notify_one();
                    writePipelineProbe(false, true);
                    return;
                }

                AiOverlayState state = buildStatusState(
                    QStringLiteral("AI: D3D11 NV12 plane prepared failed: %1").arg(preparedErrorText));
                updateLastState(state);
                writeStatusLog(state);
                emit overlayUpdated(state);
                return;
            }

            m_lastPipelineD3dPath.store(AiD3dPathPreparedRgba, std::memory_order_release);
            GpuTextureRef fullPreparedTexture;
            GpuTextureRef centerPreparedTexture;
            int fullPreparedLineSize = 0;
            int centerPreparedLineSize = 0;
            double fullPreparedMs = 0.0;
            double centerPreparedMs = 0.0;
            bool fullPreparedDirectSource = false;
            bool centerPreparedDirectSource = false;
            QString preparedErrorText;
            const bool hasCenterRegion = centerRegion.isValid();
            const bool fullPrepared = d3d11AiFrameConverter().convertRegion(
                frame,
                fullRegion.left,
                fullRegion.top,
                fullRegion.width,
                fullRegion.height,
                static_cast<int>(m_modelWidth),
                static_cast<int>(m_modelHeight),
                static_cast<int>(std::round(fullLetterbox.padX)),
                static_cast<int>(std::round(fullLetterbox.padY)),
                fullLetterbox.resizedWidth,
                fullLetterbox.resizedHeight,
                &fullPreparedTexture,
                &fullPreparedLineSize,
                &fullPreparedMs,
                &preparedErrorText,
                !hasCenterRegion,
                &fullPreparedDirectSource);
            const bool centerPrepared = hasCenterRegion
                && d3d11AiFrameConverter().convertRegion(
                    frame,
                    centerRegion.left,
                    centerRegion.top,
                    centerRegion.width,
                    centerRegion.height,
                    static_cast<int>(m_modelWidth),
                    static_cast<int>(m_modelHeight),
                    static_cast<int>(std::round(centerLetterbox.padX)),
                    static_cast<int>(std::round(centerLetterbox.padY)),
                    centerLetterbox.resizedWidth,
                    centerLetterbox.resizedHeight,
                    &centerPreparedTexture,
                    &centerPreparedLineSize,
                    &centerPreparedMs,
                    &preparedErrorText,
                    true,
                    &centerPreparedDirectSource);
            if (fullPrepared && centerPrepared) {
                std::lock_guard<std::mutex> guard(m_queueMutex);
                if (m_workerBusy.load(std::memory_order_acquire)) {
                    ++m_pipelineDroppedBusyFrames;
                    writePipelineProbe(false, true);
                    return;
                }
                if (m_hasPendingFrame) {
                    ++m_pipelineDroppedPendingFrames;
                    writePipelineProbe(false, true);
                    return;
                }
                if (std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastAcceptedFrameAt).count() < m_frameIntervalMs) {
                    ++m_pipelineDroppedIntervalFrames;
                    writePipelineProbe(false, true);
                    return;
                }

                m_lastAcceptedFrameAt = now;
                stampPendingFrameTiming(framePtsUs, now);
                m_pendingFrame.width = frame.size.width();
                m_pendingFrame.height = frame.size.height();
                m_pendingFrame.linesizeY = 0;
                m_pendingFrame.linesizeU = 0;
                m_pendingFrame.linesizeV = 0;
                m_pendingFrame.linesizeRgba = 0;
                m_pendingFrame.planeY.clear();
                m_pendingFrame.planeU.clear();
                m_pendingFrame.planeV.clear();
                m_pendingFrame.gpuRgbaTexture.reset();
                m_pendingFrame.gpuNv12Texture.reset();
                m_pendingFrame.gpuArraySlice = 0;
                m_pendingFrame.preparedModelWidth = static_cast<int>(m_modelWidth);
                m_pendingFrame.preparedModelHeight = static_cast<int>(m_modelHeight);
                m_pendingFrame.preparedFullLineSizeRgba = fullPreparedLineSize;
                m_pendingFrame.gpuPreparedFullRgbaTexture = std::move(fullPreparedTexture);
                m_pendingFrame.preparedFullLineSizeY = 0;
                m_pendingFrame.preparedFullLineSizeUv = 0;
                m_pendingFrame.gpuPreparedFullYTexture.reset();
                m_pendingFrame.gpuPreparedFullUvTexture.reset();
                m_pendingFrame.preparedCenterLineSizeRgba = centerPreparedLineSize;
                m_pendingFrame.gpuPreparedCenterRgbaTexture = std::move(centerPreparedTexture);
                m_pendingFrame.preparedCenterLineSizeY = 0;
                m_pendingFrame.preparedCenterLineSizeUv = 0;
                m_pendingFrame.gpuPreparedCenterYTexture.reset();
                m_pendingFrame.gpuPreparedCenterUvTexture.reset();
                m_pendingFrame.preparedCenterLeft = centerRegion.left;
                m_pendingFrame.preparedCenterTop = centerRegion.top;
                m_pendingFrame.preparedCenterWidth = centerRegion.width;
                m_pendingFrame.preparedCenterHeight = centerRegion.height;
                m_pendingFrame.preparedDirectSource = fullPreparedDirectSource || centerPreparedDirectSource;
                ++m_pendingFrame.sequence;
                m_pendingFrame.copyMs = fullPreparedMs + centerPreparedMs;
                m_hasPendingFrame = true;
                ++m_pipelinePublishedFrames;
                m_queueWake.notify_one();
                writePipelineProbe(false, true);
                return;
            }
        }

        if (!m_directD3D11Nv12InputDisabled.load()) {
            m_lastPipelineD3dPath.store(AiD3dPathDirectNv12Copy, std::memory_order_release);
            GpuTextureRef nv12Texture;
            double nv12CopyMs = 0.0;
            QString nv12ErrorText;
            if (d3d11Nv12FrameCopier().copy(frame, &nv12Texture, &nv12CopyMs, &nv12ErrorText)) {
                std::lock_guard<std::mutex> guard(m_queueMutex);
                if (m_workerBusy.load(std::memory_order_acquire)) {
                    ++m_pipelineDroppedBusyFrames;
                    writePipelineProbe(false, true);
                    return;
                }
                if (m_hasPendingFrame) {
                    ++m_pipelineDroppedPendingFrames;
                    writePipelineProbe(false, true);
                    return;
                }
                if (std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastAcceptedFrameAt).count() < m_frameIntervalMs) {
                    ++m_pipelineDroppedIntervalFrames;
                    writePipelineProbe(false, true);
                    return;
                }

                m_lastAcceptedFrameAt = now;
                stampPendingFrameTiming(framePtsUs, now);
                m_pendingFrame.width = frame.size.width();
                m_pendingFrame.height = frame.size.height();
                m_pendingFrame.linesizeY = frame.size.width();
                m_pendingFrame.linesizeU = frame.size.width();
                m_pendingFrame.linesizeV = 0;
                m_pendingFrame.linesizeRgba = 0;
                m_pendingFrame.planeY.clear();
                m_pendingFrame.planeU.clear();
                m_pendingFrame.planeV.clear();
                m_pendingFrame.gpuRgbaTexture.reset();
                m_pendingFrame.gpuNv12Texture = std::move(nv12Texture);
                m_pendingFrame.gpuArraySlice = 0;
                m_pendingFrame.preparedModelWidth = 0;
                m_pendingFrame.preparedModelHeight = 0;
                m_pendingFrame.preparedFullLineSizeRgba = 0;
                m_pendingFrame.gpuPreparedFullRgbaTexture.reset();
                m_pendingFrame.preparedFullLineSizeY = 0;
                m_pendingFrame.preparedFullLineSizeUv = 0;
                m_pendingFrame.gpuPreparedFullYTexture.reset();
                m_pendingFrame.gpuPreparedFullUvTexture.reset();
                m_pendingFrame.preparedCenterLineSizeRgba = 0;
                m_pendingFrame.gpuPreparedCenterRgbaTexture.reset();
                m_pendingFrame.preparedCenterLineSizeY = 0;
                m_pendingFrame.preparedCenterLineSizeUv = 0;
                m_pendingFrame.gpuPreparedCenterYTexture.reset();
                m_pendingFrame.gpuPreparedCenterUvTexture.reset();
                m_pendingFrame.preparedCenterLeft = 0;
                m_pendingFrame.preparedCenterTop = 0;
                m_pendingFrame.preparedCenterWidth = 0;
                m_pendingFrame.preparedCenterHeight = 0;
                m_pendingFrame.preparedDirectSource = false;
                ++m_pendingFrame.sequence;
                m_pendingFrame.copyMs = nv12CopyMs;
                m_hasPendingFrame = true;
                ++m_pipelinePublishedFrames;
                m_queueWake.notify_one();
                writePipelineProbe(false, true);
                return;
            }
            m_directD3D11Nv12InputDisabled.store(true);
            writeStatusLog(buildStatusState(QStringLiteral("AI: D3D11 NV12 direct copy disabled: %1").arg(nv12ErrorText)));
        }

        m_lastPipelineD3dPath.store(AiD3dPathLegacyRgbaCopy, std::memory_order_release);
        GpuTextureRef rgbaTexture;
        int rgbaLineSize = 0;
        double gpuCopyMs = 0.0;
        QString errorText;
        if (d3d11AiFrameConverter().convert(frame, &rgbaTexture, &rgbaLineSize, &gpuCopyMs, &errorText)) {
            std::lock_guard<std::mutex> guard(m_queueMutex);
            if (m_workerBusy.load(std::memory_order_acquire)) {
                ++m_pipelineDroppedBusyFrames;
                writePipelineProbe(false, true);
                return;
            }
            if (m_hasPendingFrame) {
                ++m_pipelineDroppedPendingFrames;
                writePipelineProbe(false, true);
                return;
            }
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastAcceptedFrameAt).count() < m_frameIntervalMs) {
                ++m_pipelineDroppedIntervalFrames;
                writePipelineProbe(false, true);
                return;
            }

            m_lastAcceptedFrameAt = now;
            stampPendingFrameTiming(framePtsUs, now);
            m_pendingFrame.width = frame.size.width();
            m_pendingFrame.height = frame.size.height();
            m_pendingFrame.linesizeY = 0;
            m_pendingFrame.linesizeU = 0;
            m_pendingFrame.linesizeV = 0;
            m_pendingFrame.linesizeRgba = rgbaLineSize;
            m_pendingFrame.planeY.clear();
            m_pendingFrame.planeU.clear();
            m_pendingFrame.planeV.clear();
            m_pendingFrame.gpuRgbaTexture = std::move(rgbaTexture);
            m_pendingFrame.gpuNv12Texture.reset();
            m_pendingFrame.gpuArraySlice = 0;
            m_pendingFrame.preparedModelWidth = 0;
            m_pendingFrame.preparedModelHeight = 0;
            m_pendingFrame.preparedFullLineSizeRgba = 0;
            m_pendingFrame.gpuPreparedFullRgbaTexture.reset();
            m_pendingFrame.preparedFullLineSizeY = 0;
            m_pendingFrame.preparedFullLineSizeUv = 0;
            m_pendingFrame.gpuPreparedFullYTexture.reset();
            m_pendingFrame.gpuPreparedFullUvTexture.reset();
            m_pendingFrame.preparedCenterLineSizeRgba = 0;
            m_pendingFrame.gpuPreparedCenterRgbaTexture.reset();
            m_pendingFrame.preparedCenterLineSizeY = 0;
            m_pendingFrame.preparedCenterLineSizeUv = 0;
            m_pendingFrame.gpuPreparedCenterYTexture.reset();
            m_pendingFrame.gpuPreparedCenterUvTexture.reset();
            m_pendingFrame.preparedCenterLeft = 0;
            m_pendingFrame.preparedCenterTop = 0;
            m_pendingFrame.preparedCenterWidth = 0;
            m_pendingFrame.preparedCenterHeight = 0;
            m_pendingFrame.preparedDirectSource = false;
            ++m_pendingFrame.sequence;
            m_pendingFrame.copyMs = gpuCopyMs;
            m_hasPendingFrame = true;
            ++m_pipelinePublishedFrames;
            m_queueWake.notify_one();
            writePipelineProbe(false, true);
            return;
        }

        if (!m_gpuFrameInputDisabled.exchange(true)) {
            AiOverlayState state = buildStatusState(QStringLiteral("AI: gpu frame input disabled: %1").arg(errorText));
            updateLastState(state);
            writeStatusLog(state);
            emit overlayUpdated(state);
        }
    }
#else
    Q_UNUSED(frame)
#endif
}

bool AiVisionObserver::initializeSession(QString *errorMessage, void *d3d11Device)
{
    if (m_settings.modelPath.trimmed().isEmpty()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("model path is empty");
        }
        return false;
    }

    const QFileInfo modelInfo(m_settings.modelPath);
    if (!modelInfo.exists() || !modelInfo.isFile()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("model not found: %1").arg(QDir::toNativeSeparators(m_settings.modelPath));
        }
        return false;
    }

    try {
        auto configureSessionOptions = [&](const QString &providerName, QString *providerAppendError) -> bool {
            m_sessionOptions = Ort::SessionOptions();
            m_sessionOptions.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
            m_sessionOptions.SetIntraOpNumThreads(1);
            m_sessionOptions.SetInterOpNumThreads(1);
            if (providerName == QStringLiteral("cpu")) {
                m_executionProviderName = QStringLiteral("cpu");
                return true;
            }

#if defined(Q_OS_WIN)
            try {
                if (providerName == QStringLiteral("tensorrt")) {
                    const QDir appDir(QCoreApplication::applicationDirPath());
                    const QString cachePath = appDir.filePath(QStringLiteral("ai_trt_cache"));
                    QDir().mkpath(cachePath);

                    Ort::TensorRTProviderOptions trtOptions;
                    const bool trtFp16 = !qEnvironmentVariableIsSet("QTSCRCPY_AI_TRT_FP16")
                                         || qEnvironmentVariableIntValue("QTSCRCPY_AI_TRT_FP16") > 0;
                    std::unordered_map<std::string, std::string> options;
                    options.emplace("device_id", "0");
                    options.emplace("trt_fp16_enable", trtFp16 ? "1" : "0");
                    options.emplace("trt_engine_cache_enable", "1");
                    options.emplace("trt_engine_cache_path", QDir::toNativeSeparators(cachePath).toStdString());
                    const bool trtBatch2Profile =
                        qEnvironmentVariableIntValue("QTSCRCPY_AI_TRT_BATCH2_PROFILE") > 0
                        || modelInfo.completeBaseName().contains(QStringLiteral("dynamic"), Qt::CaseInsensitive)
                        || modelInfo.completeBaseName().contains(QStringLiteral("b2"), Qt::CaseInsensitive);
                    if (trtBatch2Profile) {
                        const int profileHeight = qEnvironmentVariableIntValue("QTSCRCPY_AI_TRT_PROFILE_H") > 0
                            ? qEnvironmentVariableIntValue("QTSCRCPY_AI_TRT_PROFILE_H")
                            : 640;
                        const int profileWidth = qEnvironmentVariableIntValue("QTSCRCPY_AI_TRT_PROFILE_W") > 0
                            ? qEnvironmentVariableIntValue("QTSCRCPY_AI_TRT_PROFILE_W")
                            : 640;
                        const std::string modelInputShape =
                            QStringLiteral("images:1x3x%1x%2").arg(profileHeight).arg(profileWidth).toStdString();
                        const std::string modelBatch2Shape =
                            QStringLiteral("images:2x3x%1x%2").arg(profileHeight).arg(profileWidth).toStdString();
                        options.emplace("trt_profile_min_shapes", modelInputShape);
                        options.emplace("trt_profile_opt_shapes", modelBatch2Shape);
                        options.emplace("trt_profile_max_shapes", modelBatch2Shape);
                    }
                    trtOptions.Update(options);
                    m_sessionOptions.AppendExecutionProvider_TensorRT_V2(*trtOptions);
                    m_executionProviderName = QStringLiteral("tensorrt");
                } else if (providerName == QStringLiteral("cuda")) {
                    OrtCUDAProviderOptions cudaOptions;
                    m_sessionOptions.AppendExecutionProvider_CUDA(cudaOptions);
                    m_executionProviderName = QStringLiteral("cuda");
                } else if (providerName == QStringLiteral("dml")) {
                    m_sessionOptions.AppendExecutionProvider("DML", {});
                    m_executionProviderName = QStringLiteral("dml");
                } else {
                    if (providerAppendError) {
                        *providerAppendError = QStringLiteral("unknown provider: %1").arg(providerName);
                    }
                    return false;
                }
                return true;
            } catch (const Ort::Exception &exception) {
                if (providerAppendError) {
                    *providerAppendError = QString::fromUtf8(exception.what());
                }
                return false;
            }
#else
            Q_UNUSED(providerAppendError);
            return false;
#endif
        };

        auto tryCreateSession = [&]() -> QString {
            try {
#if defined(Q_OS_WIN)
                const std::wstring modelPath = m_settings.modelPath.toStdWString();
                m_session.reset(new Ort::Session(m_env, modelPath.c_str(), m_sessionOptions));
#else
                const std::string modelPath = m_settings.modelPath.toStdString();
                m_session.reset(new Ort::Session(m_env, modelPath.c_str(), m_sessionOptions));
#endif
                return QString();
            } catch (const Ort::Exception &exception) {
                return QString::fromUtf8(exception.what());
            }
        };

        QString cudaAppendError;
        QString cudaSessionError;
        QString trtAppendError;
        QString trtSessionError;
        QString dmlAppendError;
        QString dmlSessionError;
        QString d3d11PreBindWarning;
#if defined(Q_OS_WIN)
        const bool forceCpu = qEnvironmentVariableIntValue("QTSCRCPY_AI_FORCE_CPU") > 0;
        const bool forceTrt = qEnvironmentVariableIntValue("QTSCRCPY_AI_FORCE_TRT") > 0;
        const bool forceCuda = qEnvironmentVariableIntValue("QTSCRCPY_AI_FORCE_CUDA") > 0;
        const bool forceDml = qEnvironmentVariableIntValue("QTSCRCPY_AI_FORCE_DML") > 0;
        const bool disableTrt = qEnvironmentVariableIntValue("QTSCRCPY_AI_DISABLE_TRT") > 0;
        const QDir appDir(QCoreApplication::applicationDirPath());
        const QFileInfo trtProviderInfo(appDir.filePath(QStringLiteral("onnxruntime_providers_tensorrt.dll")));
        const QFileInfo trtRuntimeInfo(appDir.filePath(QStringLiteral("nvinfer_10.dll")));
        const QFileInfo trtParserInfo(appDir.filePath(QStringLiteral("nvonnxparser_10.dll")));
        const QFileInfo cudaProviderInfo(appDir.filePath(QStringLiteral("onnxruntime_providers_cuda.dll")));
        const QFileInfo dmlRuntimeInfo(appDir.filePath(QStringLiteral("DirectML.dll")));
        const bool hasTrtRuntime = trtProviderInfo.exists() && trtProviderInfo.isFile()
                                   && trtRuntimeInfo.exists() && trtRuntimeInfo.isFile()
                                   && trtParserInfo.exists() && trtParserInfo.isFile();
        const bool canTryTrt = !forceCpu && !forceCuda && !forceDml && !disableTrt && hasTrtRuntime;
        const bool canTryCuda = !forceCpu && !forceTrt && !forceDml && cudaProviderInfo.exists() && cudaProviderInfo.isFile();
        const bool canTryDml = !forceCpu && !forceTrt && !forceCuda && dmlRuntimeInfo.exists() && dmlRuntimeInfo.isFile();
#else
        const bool canTryTrt = false;
        const bool canTryCuda = false;
        const bool canTryDml = false;
#endif

        if (d3d11Device && (canTryTrt || canTryCuda)) {
#if defined(Q_OS_WIN)
            QString bindError;
            if (!bindCudaD3D11DeviceBeforeSession(d3d11Device, &bindError)) {
                const QString lowerBindError = bindError.toLower();
                const bool cudaAlreadyActive =
                    lowerBindError.contains(QStringLiteral("active"))
                    || lowerBindError.contains(QStringLiteral("set on active process"));
                if (!cudaAlreadyActive) {
                    if (errorMessage) {
                        *errorMessage = QStringLiteral("D3D11/CUDA pre-bind failed: %1").arg(bindError);
                    }
                    return false;
                }
                d3d11PreBindWarning =
                    QStringLiteral(" | D3D11/CUDA pre-bind skipped: %1").arg(compactDiagnostic(bindError));
            }
#else
            Q_UNUSED(d3d11Device);
#endif
        }

        if (canTryTrt && configureSessionOptions(QStringLiteral("tensorrt"), &trtAppendError)) {
            trtSessionError = tryCreateSession();
        }

        if (!m_session && canTryCuda && configureSessionOptions(QStringLiteral("cuda"), &cudaAppendError)) {
            cudaSessionError = tryCreateSession();
        }

        if (!m_session && canTryDml && configureSessionOptions(QStringLiteral("dml"), &dmlAppendError)) {
            dmlSessionError = tryCreateSession();
        }

        if (!m_session) {
            configureSessionOptions(QStringLiteral("cpu"), nullptr);
            const QString cpuSessionError = tryCreateSession();
            if (!cpuSessionError.isEmpty()) {
                if (errorMessage) {
                    *errorMessage = (canTryTrt || canTryCuda || canTryDml)
                                        ? QStringLiteral("session init failed: tensorrt[%1 / %2], cuda[%3 / %4], dml[%5 / %6], cpu[%7]")
                                              .arg(trtAppendError.isEmpty() ? QStringLiteral("-") : trtAppendError,
                                                   trtSessionError.isEmpty() ? QStringLiteral("-") : trtSessionError,
                                                   cudaAppendError.isEmpty() ? QStringLiteral("-") : cudaAppendError,
                                                   cudaSessionError.isEmpty() ? QStringLiteral("-") : cudaSessionError,
                                                   dmlAppendError.isEmpty() ? QStringLiteral("-") : dmlAppendError,
                                                   dmlSessionError.isEmpty() ? QStringLiteral("-") : dmlSessionError,
                                                   cpuSessionError)
                                        : QStringLiteral("session init failed: %1").arg(cpuSessionError);
                }
                return false;
            }
        }

        Ort::AllocatorWithDefaultOptions allocator;
        if (m_session->GetInputCount() != 1) {
            if (errorMessage) {
                *errorMessage = QStringLiteral("only single-input ONNX models are supported right now");
            }
            return false;
        }

        {
            Ort::AllocatedStringPtr inputName = m_session->GetInputNameAllocated(0, allocator);
            m_inputName = inputName.get();
        }

        const Ort::TypeInfo inputTypeInfo = m_session->GetInputTypeInfo(0);
        const auto inputTensorInfo = inputTypeInfo.GetTensorTypeAndShapeInfo();
        const std::vector<int64_t> inputShape = inputTensorInfo.GetShape();
        m_inputType = inputTensorInfo.GetElementType();
        if (inputShape.size() != 4 || inputShape[1] != 3 || inputShape[2] <= 0 || inputShape[3] <= 0) {
            if (errorMessage) {
                *errorMessage = QStringLiteral("unsupported input shape");
            }
            return false;
        }

        m_modelHeight = static_cast<size_t>(inputShape[2]);
        m_modelWidth = static_cast<size_t>(inputShape[3]);
        m_centerCropAssistEnabled = true;
        m_frameIntervalMs = (m_executionProviderName == QStringLiteral("cuda")
                             || m_executionProviderName == QStringLiteral("tensorrt"))
                                ? 16
                                : (m_executionProviderName == QStringLiteral("dml") ? 33 : 120);
        if (m_inputType != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT && m_inputType != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
            if (errorMessage) {
                *errorMessage = QStringLiteral("unsupported input tensor type");
            }
            return false;
        }

        const size_t outputCount = m_session->GetOutputCount();
        if (outputCount == 0) {
            if (errorMessage) {
                *errorMessage = QStringLiteral("model has no outputs");
            }
            return false;
        }
        m_outputNamesStorage.clear();
        m_outputNames.clear();
        for (size_t index = 0; index < outputCount; ++index) {
            Ort::AllocatedStringPtr outputName = m_session->GetOutputNameAllocated(index, allocator);
            m_outputNamesStorage.push_back(outputName.get());
        }
        for (const std::string &name : m_outputNamesStorage) {
            m_outputNames.push_back(name.c_str());
        }

        QString warmupDiagnostic;
        if (m_executionProviderName != QStringLiteral("cpu")) {
            warmupDiagnostic = warmUpSession();
        }
        const QString batch2Diagnostic = probeBatch2InferenceSupport();

        QString providerDiagnostics;
        if (m_executionProviderName != QStringLiteral("tensorrt") && canTryTrt
            && (!trtAppendError.isEmpty() || !trtSessionError.isEmpty())) {
            providerDiagnostics += QStringLiteral(" | tensorrt fallback append=%1 session=%2")
                                       .arg(trtAppendError.isEmpty() ? QStringLiteral("-") : trtAppendError,
                                            trtSessionError.isEmpty() ? QStringLiteral("-") : trtSessionError);
        }
        if (m_executionProviderName != QStringLiteral("cuda") && canTryCuda
            && (!cudaAppendError.isEmpty() || !cudaSessionError.isEmpty())) {
            providerDiagnostics += QStringLiteral(" | cuda fallback append=%1 session=%2")
                                       .arg(cudaAppendError.isEmpty() ? QStringLiteral("-") : cudaAppendError,
                                            cudaSessionError.isEmpty() ? QStringLiteral("-") : cudaSessionError);
        }
        if (m_executionProviderName == QStringLiteral("cpu") && canTryDml
            && (!dmlAppendError.isEmpty() || !dmlSessionError.isEmpty())) {
            providerDiagnostics += QStringLiteral(" | dml fallback append=%1 session=%2")
                                       .arg(dmlAppendError.isEmpty() ? QStringLiteral("-") : dmlAppendError,
                                            dmlSessionError.isEmpty() ? QStringLiteral("-") : dmlSessionError);
        }
        m_lastState = buildStatusState(
            QStringLiteral("AI: %1 ready [%2]%3%4%5").arg(m_modelName, m_executionProviderName, warmupDiagnostic,
                                                          batch2Diagnostic, providerDiagnostics));
        if (!d3d11PreBindWarning.isEmpty()) {
            m_lastState.statusText += d3d11PreBindWarning;
        }
        return true;
    } catch (const Ort::Exception &exception) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("session init failed: %1").arg(QString::fromUtf8(exception.what()));
        }
        return false;
    }
}

QString AiVisionObserver::warmUpSession() const
{
    if (!m_session || m_inputName.empty() || m_outputNames.empty() || m_modelWidth == 0 || m_modelHeight == 0) {
        return QString();
    }

    try {
        QElapsedTimer timer;
        timer.start();

        const std::array<int64_t, 4> inputShape = {
            1,
            3,
            static_cast<int64_t>(m_modelHeight),
            static_cast<int64_t>(m_modelWidth),
        };
        const size_t tensorSize = m_modelWidth * m_modelHeight * 3;
        Ort::MemoryInfo memoryInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::Value inputTensor(nullptr);
        std::vector<float> fp32;
        std::vector<Ort::Float16_t> fp16;
        if (m_inputType == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
            fp16.assign(tensorSize, Ort::Float16_t(kInputFillValue));
            inputTensor = Ort::Value::CreateTensor<Ort::Float16_t>(
                memoryInfo, fp16.data(), fp16.size(), inputShape.data(), inputShape.size());
        } else {
            fp32.assign(tensorSize, kInputFillValue);
            inputTensor = Ort::Value::CreateTensor<float>(
                memoryInfo, fp32.data(), fp32.size(), inputShape.data(), inputShape.size());
        }

        const char *inputNames[] = { m_inputName.c_str() };
        std::vector<Ort::Value> outputs = m_session->Run(
            Ort::RunOptions{nullptr},
            inputNames,
            &inputTensor,
            1,
            m_outputNames.data(),
            m_outputNames.size());
        Q_UNUSED(outputs);
        return QStringLiteral(" | warmup %1ms").arg(timer.elapsed());
    } catch (const Ort::Exception &exception) {
        return QStringLiteral(" | warmup failed: %1").arg(QString::fromUtf8(exception.what()));
    }
}

QString AiVisionObserver::probeBatch2InferenceSupport() const
{
    m_batch2InferenceProbed = true;
    m_batch2InferenceSupported = false;
    m_batch2InferenceStatus.clear();
    if (!m_session || m_inputName.empty() || m_outputNames.empty() || m_modelWidth == 0 || m_modelHeight == 0) {
        m_batch2InferenceStatus = QStringLiteral("unavailable");
        return QStringLiteral(" | batch2 off: unavailable");
    }

    try {
        const std::array<int64_t, 4> inputShape = {
            2,
            3,
            static_cast<int64_t>(m_modelHeight),
            static_cast<int64_t>(m_modelWidth),
        };
        const size_t tensorSize = m_modelWidth * m_modelHeight * 3 * 2;
        Ort::MemoryInfo memoryInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::Value inputTensor(nullptr);
        std::vector<float> fp32;
        std::vector<Ort::Float16_t> fp16;
        if (m_inputType == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
            fp16.assign(tensorSize, Ort::Float16_t(kInputFillValue));
            inputTensor = Ort::Value::CreateTensor<Ort::Float16_t>(
                memoryInfo, fp16.data(), fp16.size(), inputShape.data(), inputShape.size());
        } else {
            fp32.assign(tensorSize, kInputFillValue);
            inputTensor = Ort::Value::CreateTensor<float>(
                memoryInfo, fp32.data(), fp32.size(), inputShape.data(), inputShape.size());
        }

        const char *inputNames[] = { m_inputName.c_str() };
        std::vector<Ort::Value> outputs = m_session->Run(
            Ort::RunOptions{nullptr},
            inputNames,
            &inputTensor,
            1,
            m_outputNames.data(),
            m_outputNames.size());

        size_t outputIndex = 0;
        size_t outputValueCount = 0;
        ONNXTensorElementDataType outputElementType = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
        std::vector<int64_t> outputShape;
        QString selectError;
        if (!selectDetectionOutput(outputs, 2, &outputIndex, &outputValueCount, &outputElementType, &outputShape, &selectError)) {
            m_batch2InferenceStatus = compactDiagnostic(selectError);
            return QStringLiteral(" | batch2 off: %1").arg(m_batch2InferenceStatus);
        }

        Q_UNUSED(outputIndex);
        Q_UNUSED(outputValueCount);
        Q_UNUSED(outputElementType);
        m_batch2InferenceSupported = true;
        m_batch2InferenceStatus = formatShape(outputShape);
        return QStringLiteral(" | batch2 on %1").arg(m_batch2InferenceStatus);
    } catch (const Ort::Exception &exception) {
        m_batch2InferenceStatus = compactDiagnostic(QString::fromUtf8(exception.what()));
        return QStringLiteral(" | batch2 off: %1").arg(m_batch2InferenceStatus);
    }
}

void AiVisionObserver::workerLoop()
{
    while (!m_stopWorker.load()) {
        PendingFrame frame;
        {
            std::unique_lock<std::mutex> lock(m_queueMutex);
            m_queueWake.wait(lock, [this]() { return m_stopWorker.load() || m_hasPendingFrame; });
            if (m_stopWorker.load()) {
                return;
            }
            frame = m_pendingFrame;
            m_hasPendingFrame = false;
        }

        m_workerBusy.store(true, std::memory_order_release);
        const AiOverlayState state = runInference(frame);
        m_workerBusy.store(false, std::memory_order_release);
        updateLastState(state);
        writeStatusLog(state);
        emit overlayUpdated(state);
        writePipelineProbe();
    }
}

void AiVisionObserver::parallelInferenceLoop()
{
    while (true) {
        const PendingFrame *frame = nullptr;
        FrameRegion region;
        {
            std::unique_lock<std::mutex> lock(m_parallelInferenceMutex);
            m_parallelInferenceWake.wait(lock, [this]() {
                return m_parallelStop || m_parallelHasJob;
            });
            if (m_parallelStop && !m_parallelHasJob) {
                return;
            }
            frame = m_parallelJobFrame;
            region = m_parallelJobRegion;
            m_parallelHasJob = false;
        }

        InferencePassResult result;
        if (frame && region.isValid()) {
            result = runInferencePass(*frame, region);
        } else {
            result.errorText = QStringLiteral("AI: invalid parallel inference job");
        }

        {
            std::lock_guard<std::mutex> guard(m_parallelInferenceMutex);
            m_parallelJobFrame = nullptr;
            m_parallelJobResult = result;
            m_parallelJobDone = true;
        }
        m_parallelInferenceWake.notify_all();
    }
}

bool AiVisionObserver::startParallelInferencePass(const PendingFrame &frame, const FrameRegion &region)
{
    if (!m_parallelInferenceThread.joinable() || !region.isValid()) {
        return false;
    }

    std::lock_guard<std::mutex> guard(m_parallelInferenceMutex);
    if (m_parallelStop || m_parallelHasJob || !m_parallelJobDone) {
        return false;
    }

    m_parallelJobFrame = &frame;
    m_parallelJobRegion = region;
    m_parallelJobResult = InferencePassResult();
    m_parallelJobDone = false;
    m_parallelHasJob = true;
    m_parallelInferenceWake.notify_one();
    return true;
}

AiVisionObserver::InferencePassResult AiVisionObserver::waitParallelInferencePass()
{
    std::unique_lock<std::mutex> lock(m_parallelInferenceMutex);
    m_parallelInferenceWake.wait(lock, [this]() {
        return m_parallelJobDone || m_parallelStop;
    });
    return m_parallelJobResult;
}

AiOverlayState AiVisionObserver::runInference(const PendingFrame &frame)
{
    if (!m_session) {
        return buildStatusState(QStringLiteral("AI: session unavailable"));
    }

    try {
        QElapsedTimer timer;
        timer.start();
        const qint64 inferenceStartNs = steadyNowNs();

        const FrameRegion fullRegion = { 0, 0, frame.width, frame.height };
        InferencePassResult primaryPass;
        InferencePassResult centerPass;
        FrameRegion centerRegion;
        bool ranCenterCrop = false;
        bool usedBatch2 = false;
        bool usedParallel2 = false;
        BatchedInferenceResult batchedPass;

        if (shouldRunCenterCropPass(frame, DecodeResult())) {
            centerRegion = buildCenterCropRegion(frame);
        }

        if (centerRegion.isValid() && m_batch2InferenceSupported && !frame.hasPreparedGpuNv12PlanesTexture()) {
            batchedPass = frame.hasPreparedGpuRgbaTexture()
                ? runPreparedBatchedInferencePasses(frame, fullRegion, centerRegion)
                : runBatchedInferencePasses(frame, fullRegion, centerRegion);
            if (batchedPass.usedBatch && batchedPass.errorText.isEmpty()) {
                primaryPass = batchedPass.primary;
                centerPass = batchedPass.secondary;
                ranCenterCrop = true;
                usedBatch2 = true;
            } else if (qEnvironmentVariableIntValue("QTSCRCPY_AI_BATCH2_STRICT") > 0
                       && !batchedPass.errorText.isEmpty()) {
                return buildStatusState(batchedPass.errorText, timer.elapsed());
            }
        }

        if (!usedBatch2) {
            primaryPass = runInferencePass(frame, fullRegion);
            if (!primaryPass.errorText.isEmpty()) {
                return buildStatusState(primaryPass.errorText, timer.elapsed());
            }

            if (shouldRunCenterCropPass(frame, primaryPass.decode) && !centerRegion.isValid()) {
                centerRegion = buildCenterCropRegion(frame);
            }
            if (centerRegion.isValid()) {
                centerPass = runInferencePass(frame, centerRegion);
                if (!centerPass.errorText.isEmpty()) {
                    return buildStatusState(centerPass.errorText, timer.elapsed());
                }
                ranCenterCrop = true;
            }
        }

        if (!usedBatch2 && !usedParallel2 && primaryPass.outputShape.empty()) {
            primaryPass = runInferencePass(frame, fullRegion);
            if (!primaryPass.errorText.isEmpty()) {
                return buildStatusState(primaryPass.errorText, timer.elapsed());
            }
            if (shouldRunCenterCropPass(frame, primaryPass.decode)) {
                if (!centerRegion.isValid()) {
                    centerRegion = buildCenterCropRegion(frame);
                }
                if (centerRegion.isValid()) {
                    centerPass = runInferencePass(frame, centerRegion);
                    if (!centerPass.errorText.isEmpty()) {
                        return buildStatusState(centerPass.errorText, timer.elapsed());
                    }
                    ranCenterCrop = true;
                }
            }
        }

        DecodeResult combinedDecode = primaryPass.decode;
        QVector<AiDetectionOverlayItem> mergedDetections = primaryPass.decode.detections;
        int centerRawCount = 0;
        if (ranCenterCrop) {
            centerRawCount = centerPass.decode.detections.size();
            if (centerPass.decode.peakConfidence > combinedDecode.peakConfidence) {
                combinedDecode.peakConfidence = centerPass.decode.peakConfidence;
                combinedDecode.peakClassId = centerPass.decode.peakClassId;
            }
            combinedDecode.classCount = std::max(combinedDecode.classCount, centerPass.decode.classCount);
            if (!centerPass.decode.decoderName.isEmpty()) {
                combinedDecode.decoderName = primaryPass.decode.decoderName.isEmpty()
                                                 ? centerPass.decode.decoderName
                                                 : QStringLiteral("%1+center").arg(primaryPass.decode.decoderName);
            }

            const QVector<AiDetectionOverlayItem> remappedCenterDetections =
                remapDetectionsToFullFrame(centerPass.decode.detections, centerRegion, QSize(frame.width, frame.height));
            mergedDetections = mergeDetections(mergedDetections, remappedCenterDetections);
        }

        const QVector<AiDetectionOverlayItem> filteredDetections = postFilterDetections(mergedDetections);
        const QVector<AiDetectionOverlayItem> continuityDetections =
            applyRawFrameHold(filteredDetections, m_rawFrameHoldFrames.load());
        int heldDetectionCount = 0;
        for (const AiDetectionOverlayItem &item : continuityDetections) {
            if (item.frameHeld) {
                ++heldDetectionCount;
            }
        }
        const qint64 inferenceDoneNs = steadyNowNs();
        const QSize frameSize(frame.width, frame.height);
        QVector<AiDetectionOverlayItem> trackedDetections;
        {
            std::lock_guard<std::mutex> guard(m_trackTrackerMutex);
            trackedDetections =
                m_trackTracker.update(continuityDetections, frameSize, frame.frameAcceptedNs, inferenceDoneNs);
        }
        const auto formatPassProfile = [](const QString &name, const InferencePassResult &pass) {
            QString profileName = name;
            if (pass.usedPreparedInput) {
                profileName += QStringLiteral("/prep");
            }
            if (pass.usedDirectD3D11Source) {
                profileName += QStringLiteral("/ds");
            }
            if (pass.usedNv12PlanePreprocess) {
                profileName += QStringLiteral("/nv12");
            }
            if (pass.usedCudaArrayPreprocess) {
                profileName += QStringLiteral("/arr");
            }
            if (pass.usedGpuPreprocess) {
                profileName += QStringLiteral("/gp");
            }
            if (pass.usedIoBinding) {
                profileName += QStringLiteral("/io");
            }
            return QStringLiteral("%1 p%2 u%3 k%4 t%5 r%6 o%7 d%8 all%9")
                .arg(profileName)
                .arg(pass.preprocessMs, 0, 'f', 1)
                .arg(pass.uploadMs, 0, 'f', 1)
                .arg(pass.kernelMs, 0, 'f', 1)
                .arg(pass.tensorMs, 0, 'f', 1)
                .arg(pass.runMs, 0, 'f', 1)
                .arg(pass.outputMs, 0, 'f', 1)
                .arg(pass.decodeMs, 0, 'f', 1)
                .arg(pass.totalMs, 0, 'f', 1);
        };
        AiOverlayState state;
        state.modelName = m_modelName;
        state.frameSize = frameSize;
        state.frameSequence = frame.sequence;
        state.frameAcceptedNs = frame.frameAcceptedNs;
        state.frameObservedNs = frame.frameObservedNs;
        state.framePtsUs = frame.framePtsUs;
        state.inferenceStartNs = inferenceStartNs;
        state.inferenceDoneNs = inferenceDoneNs;
        state.inferenceMs = static_cast<int>(timer.elapsed());
        const double aiTotalMs = frame.copyMs + static_cast<double>(state.inferenceMs);
        state.detections = trackedDetections;
        state.rawDetections = continuityDetections;
        state.rawDetectionCount = filteredDetections.size();
        state.detectionsAreTracks = true;
        state.active = true;
        const QString decoderName = combinedDecode.decoderName.isEmpty() ? QStringLiteral("unknown") : combinedDecode.decoderName;
        const QString peakText = combinedDecode.peakClassId >= 0
                                     ? QStringLiteral(" | parse %1 | top %2 %3")
                                           .arg(decoderName)
                                           .arg(combinedDecode.peakConfidence, 0, 'f', 2)
                                           .arg(classLabel(combinedDecode.peakClassId, combinedDecode.classCount > 0 ? combinedDecode.classCount : 80))
                                     : !combinedDecode.decoderName.isEmpty()
                                           ? QStringLiteral(" | parse %1").arg(decoderName)
                                           : QString()
                                     ;
        const QString rawSummary = ranCenterCrop
                                       ? QStringLiteral("%1+%2c").arg(primaryPass.decode.detections.size()).arg(centerRawCount)
                                       : QString::number(primaryPass.decode.detections.size());
        const QString centerText = ranCenterCrop
                                       ? QStringLiteral(" | center %1x%2").arg(centerRegion.width).arg(centerRegion.height)
                                       : QString();
        const QString holdText = heldDetectionCount > 0
                                     ? QStringLiteral(" | hold %1/%2")
                                           .arg(heldDetectionCount)
                                           .arg(boundedRawFrameHoldFrames(m_rawFrameHoldFrames.load()))
                                     : QString();
        state.statusText = QStringLiteral("AI %1 [%2] | %3 track | obs %4 | raw %5 | out %6 | %7x%8%9%10%11")
                               .arg(m_modelName)
                               .arg(m_executionProviderName)
                               .arg(state.detections.size())
                               .arg(state.rawDetectionCount)
                               .arg(rawSummary)
                               .arg(formatShape(primaryPass.outputShape))
                               .arg(frame.width)
                               .arg(frame.height)
                               .arg(peakText)
                               .arg(centerText)
                               .arg(holdText);
        state.profileText = usedBatch2
                                ? QStringLiteral("ai_total %1 | copy %2 | batch2 fullP %3 centerP %4 pack %5 run %6 out %7 fullD %8 centerD %9 all %10")
                                      .arg(aiTotalMs, 0, 'f', 1)
                                      .arg(frame.copyMs, 0, 'f', 1)
                                      .arg(primaryPass.preprocessMs, 0, 'f', 1)
                                      .arg(centerPass.preprocessMs, 0, 'f', 1)
                                      .arg(batchedPass.packMs, 0, 'f', 1)
                                      .arg(batchedPass.runMs, 0, 'f', 1)
                                      .arg(batchedPass.outputMs, 0, 'f', 1)
                                      .arg(primaryPass.decodeMs, 0, 'f', 1)
                                      .arg(centerPass.decodeMs, 0, 'f', 1)
                                      .arg(batchedPass.totalMs, 0, 'f', 1)
                                : QStringLiteral("ai_total %1 | copy %2 | %3%4")
                                      .arg(aiTotalMs, 0, 'f', 1)
                                      .arg(frame.copyMs, 0, 'f', 1)
                                      .arg(formatPassProfile(usedParallel2 ? QStringLiteral("full/par2") : QStringLiteral("full"), primaryPass))
                                      .arg(ranCenterCrop
                                               ? QStringLiteral(" | %1").arg(
                                                     formatPassProfile(usedParallel2 ? QStringLiteral("center/par2") : QStringLiteral("center"),
                                                                       centerPass))
                                               : QString());
        return state;
    } catch (const Ort::Exception &exception) {
        return buildStatusState(QStringLiteral("AI run failed: %1").arg(QString::fromUtf8(exception.what())));
    }
}

bool AiVisionObserver::selectDetectionOutput(std::vector<Ort::Value> &outputs, int64_t expectedBatch,
                                             size_t *selectedOutputIndex, size_t *selectedValueCount,
                                             ONNXTensorElementDataType *selectedElementType,
                                             std::vector<int64_t> *selectedShape,
                                             QString *errorText) const
{
    if (outputs.empty()) {
        if (errorText) {
            *errorText = QStringLiteral("model returned no tensor output");
        }
        return false;
    }

    for (size_t index = 0; index < outputs.size(); ++index) {
        if (!outputs[index].IsTensor()) {
            continue;
        }

        const auto candidateInfo = outputs[index].GetTensorTypeAndShapeInfo();
        const std::vector<int64_t> candidateShape = candidateInfo.GetShape();
        const size_t candidateValueCount = candidateInfo.GetElementCount();
        if (candidateShape.size() != 2 && candidateShape.size() != 3) {
            continue;
        }

        int64_t featureCount = 0;
        int64_t candidateCount = 0;
        if (candidateShape.size() == 3) {
            if (expectedBatch > 0 && candidateShape[0] != expectedBatch) {
                continue;
            }
            const int64_t dimA = candidateShape[1];
            const int64_t dimB = candidateShape[2];
            const bool channelsFirst = (dimA <= 512 && dimB > dimA) || !(dimB <= 512 && dimA > dimB);
            featureCount = channelsFirst ? dimA : dimB;
            candidateCount = channelsFirst ? dimB : dimA;
        } else if (candidateShape.size() == 2) {
            if (expectedBatch != 1) {
                continue;
            }
            featureCount = candidateShape[1];
            candidateCount = candidateShape[0];
        }

        if (featureCount < 5 || candidateCount <= 0) {
            continue;
        }

        if (selectedOutputIndex) {
            *selectedOutputIndex = index;
        }
        if (selectedValueCount) {
            *selectedValueCount = candidateValueCount;
        }
        if (selectedElementType) {
            *selectedElementType = candidateInfo.GetElementType();
        }
        if (selectedShape) {
            *selectedShape = candidateShape;
        }
        return true;
    }

    if (expectedBatch == 1 && outputs.front().IsTensor()) {
        const auto fallbackInfo = outputs.front().GetTensorTypeAndShapeInfo();
        if (selectedOutputIndex) {
            *selectedOutputIndex = 0;
        }
        if (selectedValueCount) {
            *selectedValueCount = fallbackInfo.GetElementCount();
        }
        if (selectedElementType) {
            *selectedElementType = fallbackInfo.GetElementType();
        }
        if (selectedShape) {
            *selectedShape = fallbackInfo.GetShape();
        }
        return true;
    }

    if (errorText) {
        *errorText = QStringLiteral("no compatible detection output for batch %1").arg(expectedBatch);
    }
    return false;
}

AiVisionObserver::BatchedInferenceResult AiVisionObserver::runBatchedInferencePasses(
    const PendingFrame &frame, const FrameRegion &primaryRegion, const FrameRegion &secondaryRegion) const
{
    BatchedInferenceResult result;
    if (!m_session || !primaryRegion.isValid() || !secondaryRegion.isValid() || !m_batch2InferenceSupported) {
        result.errorText = QStringLiteral("AI: batch2 inference unavailable");
        return result;
    }

    try {
        QElapsedTimer passTimer;
        QElapsedTimer stageTimer;
        passTimer.start();
        stageTimer.start();

        LetterboxParams primaryLetterbox;
        prepareInputTensor(frame, primaryRegion, &m_fullInputBuffer, &primaryLetterbox);
        result.primary.preprocessMs = elapsedMs(stageTimer);
        stageTimer.restart();

        LetterboxParams secondaryLetterbox;
        prepareInputTensor(frame, secondaryRegion, &m_centerInputBuffer, &secondaryLetterbox);
        result.secondary.preprocessMs = elapsedMs(stageTimer);
        stageTimer.restart();

        const size_t singleTensorSize = m_modelWidth * m_modelHeight * 3;
        const size_t batchTensorSize = singleTensorSize * 2;
        const std::array<int64_t, 4> inputShape = {
            2,
            3,
            static_cast<int64_t>(m_modelHeight),
            static_cast<int64_t>(m_modelWidth),
        };

        Ort::MemoryInfo memoryInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::Value inputTensor(nullptr);
        if (m_inputType == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
            if (m_fullInputBuffer.fp16.size() != singleTensorSize || m_centerInputBuffer.fp16.size() != singleTensorSize) {
                result.errorText = QStringLiteral("AI: batch2 input buffer size mismatch");
                return result;
            }
            m_batchInputFloat16Buffer.resize(batchTensorSize);
            std::copy(m_fullInputBuffer.fp16.begin(), m_fullInputBuffer.fp16.end(), m_batchInputFloat16Buffer.begin());
            std::copy(m_centerInputBuffer.fp16.begin(), m_centerInputBuffer.fp16.end(),
                      m_batchInputFloat16Buffer.begin() + static_cast<std::ptrdiff_t>(singleTensorSize));
            inputTensor = Ort::Value::CreateTensor<Ort::Float16_t>(
                memoryInfo, m_batchInputFloat16Buffer.data(), m_batchInputFloat16Buffer.size(), inputShape.data(), inputShape.size());
            m_batchInputFloatBuffer.clear();
        } else {
            if (m_fullInputBuffer.fp32.size() != singleTensorSize || m_centerInputBuffer.fp32.size() != singleTensorSize) {
                result.errorText = QStringLiteral("AI: batch2 input buffer size mismatch");
                return result;
            }
            m_batchInputFloatBuffer.resize(batchTensorSize);
            std::copy(m_fullInputBuffer.fp32.begin(), m_fullInputBuffer.fp32.end(), m_batchInputFloatBuffer.begin());
            std::copy(m_centerInputBuffer.fp32.begin(), m_centerInputBuffer.fp32.end(),
                      m_batchInputFloatBuffer.begin() + static_cast<std::ptrdiff_t>(singleTensorSize));
            inputTensor = Ort::Value::CreateTensor<float>(
                memoryInfo, m_batchInputFloatBuffer.data(), m_batchInputFloatBuffer.size(), inputShape.data(), inputShape.size());
            m_batchInputFloat16Buffer.clear();
        }
        result.packMs = elapsedMs(stageTimer);
        stageTimer.restart();

        const char *inputNames[] = { m_inputName.c_str() };
        std::vector<Ort::Value> outputs = m_session->Run(
            Ort::RunOptions{nullptr},
            inputNames,
            &inputTensor,
            1,
            m_outputNames.data(),
            m_outputNames.size());
        result.runMs = elapsedMs(stageTimer);
        stageTimer.restart();

        size_t selectedOutputIndex = 0;
        size_t selectedValueCount = 0;
        ONNXTensorElementDataType selectedElementType = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
        std::vector<int64_t> outputShape;
        QString selectError;
        if (!selectDetectionOutput(outputs, 2, &selectedOutputIndex, &selectedValueCount, &selectedElementType,
                                   &outputShape, &selectError)) {
            result.errorText = QStringLiteral("AI: batch2 %1").arg(selectError);
            m_batch2InferenceSupported = false;
            m_batch2InferenceStatus = compactDiagnostic(result.errorText);
            return result;
        }
        if (selectedValueCount % 2 != 0 || outputShape.size() != 3 || outputShape[0] != 2) {
            result.errorText = QStringLiteral("AI: batch2 unexpected output shape %1").arg(formatShape(outputShape));
            m_batch2InferenceSupported = false;
            m_batch2InferenceStatus = compactDiagnostic(result.errorText);
            return result;
        }

        Ort::Value &outputTensor = outputs[selectedOutputIndex];
        const float *decodeValues = nullptr;
        std::vector<float> outputFloatBuffer;
        switch (selectedElementType) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT: {
            decodeValues = outputTensor.GetTensorData<float>();
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16: {
            const Ort::Float16_t *tensorData = outputTensor.GetTensorData<Ort::Float16_t>();
            outputFloatBuffer.resize(selectedValueCount);
            for (size_t index = 0; index < selectedValueCount; ++index) {
                outputFloatBuffer[index] = static_cast<float>(tensorData[index]);
            }
            decodeValues = outputFloatBuffer.data();
            break;
        }
        default:
            result.errorText = QStringLiteral("AI: batch2 unsupported output tensor type");
            m_batch2InferenceSupported = false;
            m_batch2InferenceStatus = compactDiagnostic(result.errorText);
            return result;
        }
        result.outputMs = elapsedMs(stageTimer);
        stageTimer.restart();

        const size_t perSampleValueCount = selectedValueCount / 2;
        std::vector<int64_t> singleOutputShape = outputShape;
        singleOutputShape[0] = 1;
        result.primary.outputShape = singleOutputShape;
        result.secondary.outputShape = singleOutputShape;

        PendingFrame primaryViewFrame;
        primaryViewFrame.width = primaryRegion.width;
        primaryViewFrame.height = primaryRegion.height;
        result.primary.decode = decodeDetections(decodeValues, perSampleValueCount, singleOutputShape,
                                                 primaryViewFrame, primaryLetterbox);
        result.primary.decodeMs = elapsedMs(stageTimer);
        stageTimer.restart();

        PendingFrame secondaryViewFrame;
        secondaryViewFrame.width = secondaryRegion.width;
        secondaryViewFrame.height = secondaryRegion.height;
        result.secondary.decode = decodeDetections(decodeValues + perSampleValueCount, perSampleValueCount,
                                                   singleOutputShape, secondaryViewFrame, secondaryLetterbox);
        result.secondary.decodeMs = elapsedMs(stageTimer);
        result.totalMs = elapsedMs(passTimer);
        result.primary.totalMs = result.totalMs;
        result.secondary.totalMs = result.totalMs;
        result.usedBatch = true;
        return result;
    } catch (const Ort::Exception &exception) {
        result.errorText = QStringLiteral("AI: batch2 run failed: %1").arg(QString::fromUtf8(exception.what()));
        m_batch2InferenceSupported = false;
        m_batch2InferenceStatus = compactDiagnostic(result.errorText);
        return result;
    }
}

AiVisionObserver::BatchedInferenceResult AiVisionObserver::runPreparedBatchedInferencePasses(
    const PendingFrame &frame, const FrameRegion &primaryRegion, const FrameRegion &secondaryRegion) const
{
    BatchedInferenceResult result;
#if defined(Q_OS_WIN)
    if (!m_session || !m_batch2InferenceSupported || !frame.hasPreparedGpuRgbaTexture()
        || !primaryRegion.isValid() || !secondaryRegion.isValid()) {
        result.errorText = QStringLiteral("AI: prepared batch2 inference unavailable");
        return result;
    }
    if (qEnvironmentVariableIntValue("QTSCRCPY_AI_DISABLE_PREPARED_BATCH2") > 0) {
        result.errorText = QStringLiteral("AI: prepared batch2 disabled by env");
        return result;
    }

    try {
        QElapsedTimer passTimer;
        QElapsedTimer stageTimer;
        passTimer.start();
        stageTimer.start();

        const size_t singleElementCount = m_modelWidth * m_modelHeight * 3;
        const size_t singleInputBytes = singleElementCount * sizeof(float);
        const size_t batchInputBytes = singleInputBytes * 2;
        QString cudaErrorText;
        if (!ensureCudaIoBuffer(&m_fullCudaIoBuffer, singleInputBytes, &cudaErrorText)
            || !ensureCudaIoBuffer(&m_centerCudaIoBuffer, singleInputBytes, &cudaErrorText)
            || !ensureCudaIoBuffer(&m_batchCudaIoBuffer, batchInputBytes, &cudaErrorText)) {
            result.errorText = QStringLiteral("AI: prepared batch2 input buffer failed: %1").arg(cudaErrorText);
            return result;
        }

        PendingFrame primaryPreparedFrame;
        primaryPreparedFrame.width = frame.preparedModelWidth;
        primaryPreparedFrame.height = frame.preparedModelHeight;
        primaryPreparedFrame.linesizeRgba = frame.preparedFullLineSizeRgba;
        primaryPreparedFrame.gpuRgbaTexture = frame.gpuPreparedFullRgbaTexture;
        primaryPreparedFrame.sequence = frame.sequence * 4 + 1;
        const FrameRegion preparedRegion = { 0, 0, primaryPreparedFrame.width, primaryPreparedFrame.height };
        const LetterboxParams preparedLetterbox = buildLetterbox(primaryPreparedFrame.width, primaryPreparedFrame.height);
        const LetterboxParams primaryDecodeLetterbox = buildLetterbox(primaryRegion.width, primaryRegion.height);

        double primaryUploadMs = 0.0;
        double primaryKernelMs = 0.0;
        CudaStream fullStream = reinterpret_cast<CudaStream>(m_fullCudaIoBuffer.copyStream);
        if (!uploadFrameToCudaBuffer(primaryPreparedFrame, fullStream,
                                     &m_fullCudaIoBuffer.frameBuffer, &m_fullCudaIoBuffer.frameMutex,
                                     &primaryUploadMs, &cudaErrorText)
            || !launchCudaPreprocessKernelFromBuffer(primaryPreparedFrame, preparedRegion, preparedLetterbox,
                                                     &m_fullCudaIoBuffer, fullStream,
                                                     &m_fullCudaIoBuffer.frameBuffer, &m_fullCudaIoBuffer.frameMutex,
                                                     &primaryKernelMs, &cudaErrorText)) {
            result.errorText = QStringLiteral("AI: prepared batch2 full preprocess failed: %1").arg(cudaErrorText);
            return result;
        }
        result.primary.preprocessMs = elapsedMs(stageTimer);
        result.primary.uploadMs = primaryUploadMs;
        result.primary.kernelMs = primaryKernelMs;
        result.primary.usedPreparedInput = true;
        result.primary.usedDirectD3D11Source = frame.preparedDirectSource;
        result.primary.usedGpuPreprocess = true;
        result.primary.usedIoBinding = true;
        stageTimer.restart();

        PendingFrame secondaryPreparedFrame;
        secondaryPreparedFrame.width = frame.preparedModelWidth;
        secondaryPreparedFrame.height = frame.preparedModelHeight;
        secondaryPreparedFrame.linesizeRgba = frame.preparedCenterLineSizeRgba;
        secondaryPreparedFrame.gpuRgbaTexture = frame.gpuPreparedCenterRgbaTexture;
        secondaryPreparedFrame.sequence = frame.sequence * 4 + 2;
        const LetterboxParams secondaryDecodeLetterbox = buildLetterbox(secondaryRegion.width, secondaryRegion.height);

        double secondaryUploadMs = 0.0;
        double secondaryKernelMs = 0.0;
        CudaStream centerStream = reinterpret_cast<CudaStream>(m_centerCudaIoBuffer.copyStream);
        if (!uploadFrameToCudaBuffer(secondaryPreparedFrame, centerStream,
                                     &m_centerCudaIoBuffer.frameBuffer, &m_centerCudaIoBuffer.frameMutex,
                                     &secondaryUploadMs, &cudaErrorText)
            || !launchCudaPreprocessKernelFromBuffer(secondaryPreparedFrame, preparedRegion, preparedLetterbox,
                                                     &m_centerCudaIoBuffer, centerStream,
                                                     &m_centerCudaIoBuffer.frameBuffer, &m_centerCudaIoBuffer.frameMutex,
                                                     &secondaryKernelMs, &cudaErrorText)) {
            result.errorText = QStringLiteral("AI: prepared batch2 center preprocess failed: %1").arg(cudaErrorText);
            return result;
        }
        result.secondary.preprocessMs = elapsedMs(stageTimer);
        result.secondary.uploadMs = secondaryUploadMs;
        result.secondary.kernelMs = secondaryKernelMs;
        result.secondary.usedPreparedInput = true;
        result.secondary.usedDirectD3D11Source = frame.preparedDirectSource;
        result.secondary.usedGpuPreprocess = true;
        result.secondary.usedIoBinding = true;
        stageTimer.restart();

        CudaRuntimeApi &api = cudaRuntimeApi();
        if (!api.ensureLoaded(&cudaErrorText)) {
            result.errorText = QStringLiteral("AI: prepared batch2 CUDA unavailable: %1").arg(cudaErrorText);
            return result;
        }
        CudaError cudaError = api.cudaStreamSynchronize(fullStream);
        if (cudaError == kCudaSuccess) {
            cudaError = api.cudaStreamSynchronize(centerStream);
        }
        if (cudaError != kCudaSuccess) {
            result.errorText = api.errorString("prepared batch2 preprocess sync", cudaError);
            return result;
        }
        CudaStream batchStream = reinterpret_cast<CudaStream>(m_batchCudaIoBuffer.copyStream);
        char *batchDevice = static_cast<char *>(m_batchCudaIoBuffer.inputDevice);
        cudaError = api.cudaMemcpyAsync(batchDevice, m_fullCudaIoBuffer.inputDevice,
                                        singleInputBytes, kCudaMemcpyDeviceToDevice, batchStream);
        if (cudaError == kCudaSuccess) {
            cudaError = api.cudaMemcpyAsync(batchDevice + singleInputBytes, m_centerCudaIoBuffer.inputDevice,
                                            singleInputBytes, kCudaMemcpyDeviceToDevice, batchStream);
        }
        if (cudaError == kCudaSuccess) {
            cudaError = api.cudaStreamSynchronize(batchStream);
        }
        if (cudaError != kCudaSuccess) {
            result.errorText = api.errorString("prepared batch2 cudaMemcpy", cudaError);
            return result;
        }
        result.packMs = elapsedMs(stageTimer);
        stageTimer.restart();

        const std::array<int64_t, 4> inputShape = {
            2,
            3,
            static_cast<int64_t>(m_modelHeight),
            static_cast<int64_t>(m_modelWidth),
        };
        Ort::MemoryInfo cudaMemoryInfo("Cuda", OrtDeviceAllocator, 0, OrtMemTypeDefault);
        const OrtMemoryInfo *cudaMemoryInfoPtr = cudaMemoryInfo;
        Ort::Value inputTensor = Ort::Value::CreateTensor(
            cudaMemoryInfoPtr, m_batchCudaIoBuffer.inputDevice, batchInputBytes,
            inputShape.data(), inputShape.size(), m_inputType);

        Ort::IoBinding binding(*m_session);
        binding.BindInput(m_inputName.c_str(), inputTensor);
        for (const char *outputName : m_outputNames) {
            binding.BindOutput(outputName, cudaMemoryInfoPtr);
        }
        m_session->Run(Ort::RunOptions{nullptr}, binding);
        binding.SynchronizeOutputs();
        std::vector<Ort::Value> outputs = binding.GetOutputValues();
        result.runMs = elapsedMs(stageTimer);
        stageTimer.restart();

        size_t selectedOutputIndex = 0;
        size_t selectedValueCount = 0;
        ONNXTensorElementDataType selectedElementType = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
        std::vector<int64_t> outputShape;
        QString selectError;
        if (!selectDetectionOutput(outputs, 2, &selectedOutputIndex, &selectedValueCount, &selectedElementType,
                                   &outputShape, &selectError)
            || selectedValueCount % 2 != 0 || outputShape.size() != 3 || outputShape[0] != 2) {
            result.errorText = QStringLiteral("AI: prepared batch2 output %1 %2")
                                   .arg(selectError, formatShape(outputShape));
            m_batch2InferenceSupported = false;
            m_batch2InferenceStatus = compactDiagnostic(result.errorText);
            return result;
        }

        Ort::Value &outputTensor = outputs[selectedOutputIndex];
        const Ort::ConstMemoryInfo outputMemoryInfo = outputTensor.GetTensorMemoryInfo();
        const bool outputOnGpu = outputMemoryInfo.GetDeviceType() == OrtMemoryInfoDeviceType_GPU;
        std::vector<float> outputFloatBuffer;
        std::vector<Ort::Float16_t> outputFloat16Buffer;
        const float *decodeValues = nullptr;
        switch (selectedElementType) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT: {
            const float *tensorData = outputTensor.GetTensorData<float>();
            if (outputOnGpu) {
                outputFloatBuffer.resize(selectedValueCount);
                cudaError = api.cudaMemcpyAsync(outputFloatBuffer.data(), tensorData,
                                                selectedValueCount * sizeof(float),
                                                kCudaMemcpyDeviceToHost, batchStream);
                if (cudaError == kCudaSuccess) {
                    cudaError = api.cudaStreamSynchronize(batchStream);
                }
                if (cudaError != kCudaSuccess) {
                    result.errorText = api.errorString("prepared batch2 output copy", cudaError);
                    return result;
                }
                decodeValues = outputFloatBuffer.data();
            } else {
                decodeValues = tensorData;
            }
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16: {
            const Ort::Float16_t *tensorData = outputTensor.GetTensorData<Ort::Float16_t>();
            outputFloatBuffer.resize(selectedValueCount);
            if (outputOnGpu) {
                outputFloat16Buffer.resize(selectedValueCount);
                cudaError = api.cudaMemcpyAsync(outputFloat16Buffer.data(), tensorData,
                                                selectedValueCount * sizeof(Ort::Float16_t),
                                                kCudaMemcpyDeviceToHost, batchStream);
                if (cudaError == kCudaSuccess) {
                    cudaError = api.cudaStreamSynchronize(batchStream);
                }
                if (cudaError != kCudaSuccess) {
                    result.errorText = api.errorString("prepared batch2 fp16 output copy", cudaError);
                    return result;
                }
                tensorData = outputFloat16Buffer.data();
            }
            for (size_t index = 0; index < selectedValueCount; ++index) {
                outputFloatBuffer[index] = static_cast<float>(tensorData[index]);
            }
            decodeValues = outputFloatBuffer.data();
            break;
        }
        default:
            result.errorText = QStringLiteral("AI: prepared batch2 unsupported output tensor type");
            m_batch2InferenceSupported = false;
            m_batch2InferenceStatus = compactDiagnostic(result.errorText);
            return result;
        }
        result.outputMs = elapsedMs(stageTimer);
        stageTimer.restart();

        const size_t perSampleValueCount = selectedValueCount / 2;
        std::vector<int64_t> singleOutputShape = outputShape;
        singleOutputShape[0] = 1;
        result.primary.outputShape = singleOutputShape;
        result.secondary.outputShape = singleOutputShape;

        PendingFrame primaryViewFrame;
        primaryViewFrame.width = primaryRegion.width;
        primaryViewFrame.height = primaryRegion.height;
        result.primary.decode = decodeDetections(decodeValues, perSampleValueCount, singleOutputShape,
                                                 primaryViewFrame, primaryDecodeLetterbox);
        result.primary.decodeMs = elapsedMs(stageTimer);
        stageTimer.restart();

        PendingFrame secondaryViewFrame;
        secondaryViewFrame.width = secondaryRegion.width;
        secondaryViewFrame.height = secondaryRegion.height;
        result.secondary.decode = decodeDetections(decodeValues + perSampleValueCount, perSampleValueCount,
                                                   singleOutputShape, secondaryViewFrame, secondaryDecodeLetterbox);
        result.secondary.decodeMs = elapsedMs(stageTimer);
        result.totalMs = elapsedMs(passTimer);
        result.primary.totalMs = result.totalMs;
        result.secondary.totalMs = result.totalMs;
        result.usedBatch = true;
        return result;
    } catch (const Ort::Exception &exception) {
        result.errorText = QStringLiteral("AI: prepared batch2 run failed: %1").arg(QString::fromUtf8(exception.what()));
        m_batch2InferenceSupported = false;
        m_batch2InferenceStatus = compactDiagnostic(result.errorText);
        return result;
    }
#else
    Q_UNUSED(frame);
    Q_UNUSED(primaryRegion);
    Q_UNUSED(secondaryRegion);
    result.errorText = QStringLiteral("AI: prepared batch2 unavailable on this platform");
    return result;
#endif
}

bool AiVisionObserver::shouldUseCudaIoBinding() const
{
#if defined(Q_OS_WIN)
    if (qEnvironmentVariableIntValue("QTSCRCPY_AI_DISABLE_IO_BINDING") > 0) {
        return false;
    }
    return !m_cudaIoBindingDisabled.load()
           && (m_executionProviderName == QStringLiteral("cuda")
               || m_executionProviderName == QStringLiteral("tensorrt"));
#else
    return false;
#endif
}

bool AiVisionObserver::shouldUseCudaGpuPreprocess() const
{
#if defined(Q_OS_WIN)
    if (qEnvironmentVariableIntValue("QTSCRCPY_AI_DISABLE_GPU_PREPROCESS") > 0) {
        return false;
    }
    return shouldUseCudaIoBinding()
           && !m_cudaGpuPreprocessDisabled.load()
           && m_inputType == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT;
#else
    return false;
#endif
}

bool AiVisionObserver::ensureCudaIoBuffer(CudaIoBuffer *buffer, size_t inputBytes, QString *errorText) const
{
#if defined(Q_OS_WIN)
    CudaRuntimeApi &api = cudaRuntimeApi();
    if (!api.ensureLoaded(errorText)) {
        return false;
    }
    const CudaError setDeviceError = api.cudaSetDevice(0);
    if (setDeviceError != kCudaSuccess) {
        if (errorText) {
            *errorText = api.errorString("cudaSetDevice(0) before CUDA frame upload", setDeviceError);
        }
        return false;
    }

    if (!buffer || inputBytes == 0) {
        if (errorText) {
            *errorText = QStringLiteral("invalid CUDA IO buffer");
        }
        return false;
    }

    if (!buffer->copyStream) {
        CudaStream stream = nullptr;
        const CudaError error = api.cudaStreamCreateWithFlags(&stream, kCudaStreamNonBlocking);
        if (error != kCudaSuccess) {
            if (errorText) {
                *errorText = api.errorString("cudaStreamCreateWithFlags", error);
            }
            return false;
        }
        buffer->copyStream = stream;
    }

    if (buffer->inputBytes < inputBytes) {
        if (buffer->inputDevice) {
            api.cudaFree(buffer->inputDevice);
            buffer->inputDevice = nullptr;
            buffer->inputBytes = 0;
        }

        void *inputDevice = nullptr;
        const CudaError error = api.cudaMalloc(&inputDevice, inputBytes);
        if (error != kCudaSuccess) {
            if (errorText) {
                *errorText = api.errorString("cudaMalloc", error);
            }
            return false;
        }
        buffer->inputDevice = inputDevice;
        buffer->inputBytes = inputBytes;
    }

    return true;
#else
    Q_UNUSED(buffer);
    Q_UNUSED(inputBytes);
    if (errorText) {
        *errorText = QStringLiteral("CUDA IO binding unavailable on this platform");
    }
    return false;
#endif
}

void AiVisionObserver::releaseCudaIoBuffer(CudaIoBuffer *buffer) const
{
#if defined(Q_OS_WIN)
    if (!buffer) {
        return;
    }
    CudaRuntimeApi &api = cudaRuntimeApi();
    QString errorText;
    if (!api.ensureLoaded(&errorText)) {
        buffer->inputDevice = nullptr;
        buffer->inputBytes = 0;
        buffer->copyStream = nullptr;
        return;
    }
    if (buffer->inputDevice) {
        api.cudaFree(buffer->inputDevice);
        buffer->inputDevice = nullptr;
        buffer->inputBytes = 0;
    }
    if (buffer->copyStream) {
        api.cudaStreamDestroy(reinterpret_cast<CudaStream>(buffer->copyStream));
        buffer->copyStream = nullptr;
    }
    {
        std::lock_guard<std::mutex> guard(buffer->frameMutex);
        releaseCudaFrameBufferStorage(&buffer->frameBuffer);
    }
#else
    Q_UNUSED(buffer);
#endif
}

void AiVisionObserver::releaseCudaIoBuffers() const
{
    releaseCudaIoBuffer(&m_fullCudaIoBuffer);
    releaseCudaIoBuffer(&m_centerCudaIoBuffer);
    releaseCudaIoBuffer(&m_batchCudaIoBuffer);
}

bool AiVisionObserver::uploadFrameToCuda(const PendingFrame &frame, void *stream,
                                         double *uploadMs, QString *errorText) const
{
    return uploadFrameToCudaBuffer(frame, stream, &m_cudaFrameBuffer, &m_cudaFrameMutex, uploadMs, errorText);
}

bool AiVisionObserver::uploadFrameToCudaBuffer(const PendingFrame &frame, void *stream,
                                               CudaFrameBuffer *frameBuffer, std::mutex *frameMutex,
                                               double *uploadMs, QString *errorText) const
{
#if defined(Q_OS_WIN)
    if (uploadMs) {
        *uploadMs = 0.0;
    }
    if (!stream || !frameBuffer || !frameMutex || frame.width <= 0 || frame.height <= 0) {
        if (errorText) {
            *errorText = QStringLiteral("invalid CUDA frame upload input");
        }
        return false;
    }

    QElapsedTimer timer;
    timer.start();
    std::mutex &m_cudaFrameMutex = *frameMutex;
    CudaFrameBuffer &m_cudaFrameBuffer = *frameBuffer;
    std::lock_guard<std::mutex> guard(m_cudaFrameMutex);
    CudaRuntimeApi &api = cudaRuntimeApi();
    if (!api.ensureLoaded(errorText)) {
        return false;
    }

    const auto ensureDeviceBuffer = [&](void **devicePtr, size_t *capacity, size_t requiredBytes,
                                        const char *label) -> bool {
        if (!devicePtr || !capacity || requiredBytes == 0) {
            if (errorText) {
                *errorText = QStringLiteral("invalid CUDA frame buffer for %1").arg(QString::fromLatin1(label));
            }
            return false;
        }
        if (*capacity >= requiredBytes && *devicePtr) {
            return true;
        }
        if (*devicePtr) {
            api.cudaFree(*devicePtr);
            *devicePtr = nullptr;
            *capacity = 0;
        }
        void *newBuffer = nullptr;
        const CudaError error = api.cudaMalloc(&newBuffer, requiredBytes);
        if (error != kCudaSuccess) {
            if (errorText) {
                *errorText = api.errorString(label, error);
            }
            return false;
        }
        *devicePtr = newBuffer;
        *capacity = requiredBytes;
        return true;
    };

    if (m_cudaFrameBuffer.valid
        && m_cudaFrameBuffer.sequence == frame.sequence
        && m_cudaFrameBuffer.width == frame.width
        && m_cudaFrameBuffer.height == frame.height
        && ((frame.hasGpuRgbaTexture()
             && m_cudaFrameBuffer.rgbaSource
             && m_cudaFrameBuffer.linesizeRgba == frame.linesizeRgba)
            || (frame.hasGpuNv12Texture()
                && m_cudaFrameBuffer.nv12Source
                && m_cudaFrameBuffer.linesizeY == frame.linesizeY
                && m_cudaFrameBuffer.linesizeU == frame.linesizeU)
            || (!frame.hasGpuRgbaTexture()
                && !frame.hasGpuNv12Texture()
                && !m_cudaFrameBuffer.rgbaSource
                && !m_cudaFrameBuffer.nv12Source
                && m_cudaFrameBuffer.linesizeY == frame.linesizeY
                && m_cudaFrameBuffer.linesizeU == frame.linesizeU
                && m_cudaFrameBuffer.linesizeV == frame.linesizeV))) {
        if (uploadMs) {
            *uploadMs = elapsedMs(timer);
        }
        return true;
    }

    if (frame.hasGpuNv12Texture()) {
        if (!api.hasD3D11Interop()) {
            if (errorText) {
                *errorText = QStringLiteral("CUDA D3D11 interop symbols are unavailable");
            }
            return false;
        }

        ID3D11Texture2D *nv12Texture = static_cast<ID3D11Texture2D *>(frame.gpuNv12Texture.texture);
        D3D11_TEXTURE2D_DESC nv12Desc = {};
        nv12Texture->GetDesc(&nv12Desc);
        Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice;
        nv12Texture->GetDevice(d3dDevice.GetAddressOf());
        if (!d3dDevice) {
            if (errorText) {
                *errorText = QStringLiteral("D3D11 NV12 frame has no device");
            }
            return false;
        }
        QString d3dBindWarning;
        if (!m_cudaD3D11DeviceBoundBeforeSession.load()) {
            const CudaError bindError = api.cudaD3D11SetDirect3DDevice(d3dDevice.Get(), 0);
            if (bindError != kCudaSuccess) {
                d3dBindWarning = api.errorString("cudaD3D11SetDirect3DDevice", bindError);
            }
        }

        const int linesizeY = frame.width;
        const int linesizeUV = frame.width;
        const int uvHeight = (frame.height + 1) / 2;
        const size_t yBytes = static_cast<size_t>(linesizeY) * static_cast<size_t>(frame.height);
        const size_t uvBytes = static_cast<size_t>(linesizeUV) * static_cast<size_t>(uvHeight);
        if (nv12Desc.Format != DXGI_FORMAT_NV12
            || nv12Desc.Width < static_cast<UINT>(frame.width)
            || nv12Desc.Height < static_cast<UINT>(frame.height)
            || frame.gpuArraySlice >= nv12Desc.ArraySize
            || !ensureDeviceBuffer(&m_cudaFrameBuffer.yDevice, &m_cudaFrameBuffer.yBytes,
                                   yBytes, "cudaMalloc(NV12 Y)")
            || !ensureDeviceBuffer(&m_cudaFrameBuffer.uDevice, &m_cudaFrameBuffer.uBytes,
                                   uvBytes, "cudaMalloc(NV12 UV)")) {
            m_cudaFrameBuffer.valid = false;
            if (errorText && errorText->isEmpty()) {
                *errorText = QStringLiteral("invalid CUDA D3D11 NV12 frame");
            }
            return false;
        }

        CudaGraphicsResource graphicsResource = nullptr;
        bool newlyRegisteredResource = false;
        CudaStream cudaStream = reinterpret_cast<CudaStream>(stream);
        QString registerErrorText;
        CudaError error = kCudaSuccess;
        for (size_t i = 0; i < m_cudaFrameBuffer.registeredD3DTextures.size(); ++i) {
            if (m_cudaFrameBuffer.registeredD3DTextures[i].texture == nv12Texture
                && i < m_cudaFrameBuffer.registeredD3DResources.size()) {
                graphicsResource = reinterpret_cast<CudaGraphicsResource>(
                    m_cudaFrameBuffer.registeredD3DResources[i]);
                break;
            }
        }
        if (!graphicsResource) {
            error = api.cudaGraphicsD3D11RegisterResource(&graphicsResource,
                                                          nv12Texture,
                                                          kCudaGraphicsRegisterFlagsReadOnly);
            if (error != kCudaSuccess) {
                const QString readOnlyError =
                    api.errorString("cudaGraphicsD3D11RegisterResource(NV12 ReadOnly)", error);
                graphicsResource = nullptr;
                error = api.cudaGraphicsD3D11RegisterResource(&graphicsResource,
                                                              nv12Texture,
                                                              kCudaGraphicsRegisterFlagsNone);
                if (error != kCudaSuccess) {
                    registerErrorText =
                        QStringLiteral("%1; %2")
                            .arg(readOnlyError,
                                 api.errorString("cudaGraphicsD3D11RegisterResource(NV12 None)", error));
                }
            }
            if (error == kCudaSuccess && graphicsResource) {
                m_cudaFrameBuffer.registeredD3DTextures.emplace_back(nv12Texture);
                m_cudaFrameBuffer.registeredD3DResources.push_back(graphicsResource);
                newlyRegisteredResource = true;
            }
        }

        bool mapped = false;
        if (error == kCudaSuccess) {
            error = api.cudaGraphicsMapResources(1, &graphicsResource, cudaStream);
            mapped = error == kCudaSuccess;
        }
        CudaArray mappedArray = nullptr;
        if (error == kCudaSuccess) {
            error = api.cudaGraphicsSubResourceGetMappedArray(&mappedArray, graphicsResource, frame.gpuArraySlice, 0);
        }
        if (error == kCudaSuccess) {
            error = api.cudaMemcpy2DFromArrayAsync(m_cudaFrameBuffer.yDevice,
                                                   static_cast<size_t>(linesizeY),
                                                   mappedArray,
                                                   0,
                                                   0,
                                                   static_cast<size_t>(frame.width),
                                                   static_cast<size_t>(frame.height),
                                                   kCudaMemcpyDeviceToDevice,
                                                   cudaStream);
        }
        if (error == kCudaSuccess) {
            error = api.cudaMemcpy2DFromArrayAsync(m_cudaFrameBuffer.uDevice,
                                                   static_cast<size_t>(linesizeUV),
                                                   mappedArray,
                                                   0,
                                                   static_cast<size_t>(frame.height),
                                                   static_cast<size_t>(frame.width),
                                                   static_cast<size_t>(uvHeight),
                                                   kCudaMemcpyDeviceToDevice,
                                                   cudaStream);
        }
        if (error == kCudaSuccess) {
            error = api.cudaStreamSynchronize(cudaStream);
        }
        if (mapped) {
            const CudaError unmapError = api.cudaGraphicsUnmapResources(1, &graphicsResource, cudaStream);
            if (error == kCudaSuccess) {
                error = unmapError;
            }
        }
        if (error != kCudaSuccess && graphicsResource && newlyRegisteredResource) {
            const CudaError unregisterError = api.cudaGraphicsUnregisterResource(graphicsResource);
            Q_UNUSED(unregisterError);
            if (!m_cudaFrameBuffer.registeredD3DResources.empty()) {
                m_cudaFrameBuffer.registeredD3DTextures.pop_back();
                m_cudaFrameBuffer.registeredD3DResources.pop_back();
            }
        }
        if (error != kCudaSuccess) {
            m_cudaFrameBuffer.valid = false;
            if (errorText) {
                const QString uploadError = registerErrorText.isEmpty()
                    ? api.errorString("CUDA D3D11 NV12 upload", error)
                    : registerErrorText;
                *errorText = d3dBindWarning.isEmpty()
                    ? uploadError
                    : QStringLiteral("%1; %2").arg(d3dBindWarning, uploadError);
            }
            return false;
        }

        m_cudaFrameBuffer.sequence = frame.sequence;
        m_cudaFrameBuffer.width = frame.width;
        m_cudaFrameBuffer.height = frame.height;
        m_cudaFrameBuffer.linesizeY = linesizeY;
        m_cudaFrameBuffer.linesizeU = linesizeUV;
        m_cudaFrameBuffer.linesizeV = 0;
        m_cudaFrameBuffer.linesizeRgba = 0;
        m_cudaFrameBuffer.rgbaSource = false;
        m_cudaFrameBuffer.nv12Source = true;
        m_cudaFrameBuffer.valid = true;
        if (uploadMs) {
            *uploadMs = elapsedMs(timer);
        }
        return true;
    }

    if (frame.hasGpuRgbaTexture()) {
        if (!api.hasD3D11Interop()) {
            if (errorText) {
                *errorText = QStringLiteral("CUDA D3D11 interop symbols are unavailable");
            }
            return false;
        }

        ID3D11Texture2D *rgbaTexture = static_cast<ID3D11Texture2D *>(frame.gpuRgbaTexture.texture);
        D3D11_TEXTURE2D_DESC rgbaDesc = {};
        rgbaTexture->GetDesc(&rgbaDesc);
        Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice;
        rgbaTexture->GetDevice(d3dDevice.GetAddressOf());
        if (!d3dDevice) {
            if (errorText) {
                *errorText = QStringLiteral("D3D11 RGBA frame has no device");
            }
            return false;
        }
        QString d3dBindWarning;
        if (!m_cudaD3D11DeviceBoundBeforeSession.load()) {
            const CudaError bindError = api.cudaD3D11SetDirect3DDevice(d3dDevice.Get(), 0);
            if (bindError != kCudaSuccess) {
                // If this happens, the observer was not initialized through
                // the deferred D3D11 path, so keep the diagnostic explicit.
                d3dBindWarning = api.errorString("cudaD3D11SetDirect3DDevice", bindError);
            }
        }
        const size_t rgbaBytes = static_cast<size_t>(frame.linesizeRgba) * static_cast<size_t>(frame.height);
        if (rgbaDesc.Format != DXGI_FORMAT_R8G8B8A8_UNORM || rgbaDesc.Width < static_cast<UINT>(frame.width)
            || rgbaDesc.Height < static_cast<UINT>(frame.height)
            || !ensureDeviceBuffer(&m_cudaFrameBuffer.rgbaDevice, &m_cudaFrameBuffer.rgbaBytes,
                                   rgbaBytes, "cudaMalloc(RGBA)")) {
            m_cudaFrameBuffer.valid = false;
            if (errorText && errorText->isEmpty()) {
                *errorText = QStringLiteral("invalid CUDA D3D11 RGBA frame");
            }
            return false;
        }

        CudaGraphicsResource graphicsResource = nullptr;
        bool newlyRegisteredResource = false;
        CudaStream cudaStream = reinterpret_cast<CudaStream>(stream);
        QString registerErrorText;
        CudaError error = kCudaSuccess;
        for (size_t i = 0; i < m_cudaFrameBuffer.registeredD3DTextures.size(); ++i) {
            if (m_cudaFrameBuffer.registeredD3DTextures[i].texture == rgbaTexture
                && i < m_cudaFrameBuffer.registeredD3DResources.size()) {
                graphicsResource = reinterpret_cast<CudaGraphicsResource>(
                    m_cudaFrameBuffer.registeredD3DResources[i]);
                break;
            }
        }
        if (!graphicsResource) {
            error = api.cudaGraphicsD3D11RegisterResource(&graphicsResource,
                                                          rgbaTexture,
                                                          kCudaGraphicsRegisterFlagsReadOnly);
            if (error != kCudaSuccess) {
                const QString readOnlyError =
                    api.errorString("cudaGraphicsD3D11RegisterResource(ReadOnly)", error);
                graphicsResource = nullptr;
                error = api.cudaGraphicsD3D11RegisterResource(&graphicsResource,
                                                              rgbaTexture,
                                                              kCudaGraphicsRegisterFlagsNone);
                if (error != kCudaSuccess) {
                    registerErrorText =
                        QStringLiteral("%1; %2")
                            .arg(readOnlyError,
                                 api.errorString("cudaGraphicsD3D11RegisterResource(None)", error));
                }
            }
            if (error == kCudaSuccess && graphicsResource) {
                m_cudaFrameBuffer.registeredD3DTextures.emplace_back(rgbaTexture);
                m_cudaFrameBuffer.registeredD3DResources.push_back(graphicsResource);
                newlyRegisteredResource = true;
            }
        }
        bool mapped = false;
        if (error == kCudaSuccess) {
            error = api.cudaGraphicsMapResources(1, &graphicsResource, cudaStream);
            mapped = error == kCudaSuccess;
        }
        CudaArray mappedArray = nullptr;
        if (error == kCudaSuccess) {
            error = api.cudaGraphicsSubResourceGetMappedArray(&mappedArray, graphicsResource, 0, 0);
        }
        if (error == kCudaSuccess) {
            error = api.cudaMemcpy2DFromArrayAsync(m_cudaFrameBuffer.rgbaDevice,
                                                   static_cast<size_t>(frame.linesizeRgba),
                                                   mappedArray,
                                                   0,
                                                   0,
                                                   static_cast<size_t>(frame.width) * 4,
                                                   static_cast<size_t>(frame.height),
                                                   kCudaMemcpyDeviceToDevice,
                                                   cudaStream);
        }
        if (error == kCudaSuccess) {
            error = api.cudaStreamSynchronize(cudaStream);
        }
        if (mapped) {
            const CudaError unmapError = api.cudaGraphicsUnmapResources(1, &graphicsResource, cudaStream);
            if (error == kCudaSuccess) {
                error = unmapError;
            }
        }
        if (error != kCudaSuccess && graphicsResource && newlyRegisteredResource) {
            const CudaError unregisterError = api.cudaGraphicsUnregisterResource(graphicsResource);
            Q_UNUSED(unregisterError);
            if (!m_cudaFrameBuffer.registeredD3DResources.empty()) {
                m_cudaFrameBuffer.registeredD3DTextures.pop_back();
                m_cudaFrameBuffer.registeredD3DResources.pop_back();
            }
        }
        if (error != kCudaSuccess) {
            m_cudaFrameBuffer.valid = false;
            if (errorText) {
                const QString uploadError = registerErrorText.isEmpty()
                    ? api.errorString("CUDA D3D11 RGBA upload", error)
                    : registerErrorText;
                *errorText = d3dBindWarning.isEmpty()
                    ? uploadError
                    : QStringLiteral("%1; %2").arg(d3dBindWarning, uploadError);
            }
            return false;
        }

        m_cudaFrameBuffer.sequence = frame.sequence;
        m_cudaFrameBuffer.width = frame.width;
        m_cudaFrameBuffer.height = frame.height;
        m_cudaFrameBuffer.linesizeY = 0;
        m_cudaFrameBuffer.linesizeU = 0;
        m_cudaFrameBuffer.linesizeV = 0;
        m_cudaFrameBuffer.linesizeRgba = frame.linesizeRgba;
        m_cudaFrameBuffer.rgbaSource = true;
        m_cudaFrameBuffer.nv12Source = false;
        m_cudaFrameBuffer.valid = true;
        if (uploadMs) {
            *uploadMs = elapsedMs(timer);
        }
        return true;
    }

    if (frame.planeY.isEmpty() || frame.planeU.isEmpty() || frame.planeV.isEmpty()) {
        if (errorText) {
            *errorText = QStringLiteral("CPU YUV frame planes are empty");
        }
        return false;
    }

    const auto ensurePinnedHostBuffer = [&](void **hostPtr, size_t *capacity, size_t requiredBytes,
                                            const char *label) -> bool {
        if (!hostPtr || !capacity || requiredBytes == 0) {
            if (errorText) {
                *errorText = QStringLiteral("invalid pinned host buffer for %1").arg(QString::fromLatin1(label));
            }
            return false;
        }
        if (*capacity >= requiredBytes && *hostPtr) {
            return true;
        }
        if (*hostPtr) {
            api.cudaFreeHost(*hostPtr);
            *hostPtr = nullptr;
            *capacity = 0;
        }
        void *newBuffer = nullptr;
        const CudaError error = api.cudaHostAlloc(&newBuffer, requiredBytes, 0);
        if (error != kCudaSuccess) {
            if (errorText) {
                *errorText = api.errorString(label, error);
            }
            return false;
        }
        *hostPtr = newBuffer;
        *capacity = requiredBytes;
        return true;
    };

    const size_t yBytes = static_cast<size_t>(frame.planeY.size());
    const size_t uBytes = static_cast<size_t>(frame.planeU.size());
    const size_t vBytes = static_cast<size_t>(frame.planeV.size());
    if (!ensureDeviceBuffer(&m_cudaFrameBuffer.yDevice, &m_cudaFrameBuffer.yBytes, yBytes, "cudaMalloc(Y)")
        || !ensureDeviceBuffer(&m_cudaFrameBuffer.uDevice, &m_cudaFrameBuffer.uBytes, uBytes, "cudaMalloc(U)")
        || !ensureDeviceBuffer(&m_cudaFrameBuffer.vDevice, &m_cudaFrameBuffer.vBytes, vBytes, "cudaMalloc(V)")
        || !ensurePinnedHostBuffer(&m_cudaFrameBuffer.yHost, &m_cudaFrameBuffer.yHostBytes, yBytes, "cudaHostAlloc(Y)")
        || !ensurePinnedHostBuffer(&m_cudaFrameBuffer.uHost, &m_cudaFrameBuffer.uHostBytes, uBytes, "cudaHostAlloc(U)")
        || !ensurePinnedHostBuffer(&m_cudaFrameBuffer.vHost, &m_cudaFrameBuffer.vHostBytes, vBytes, "cudaHostAlloc(V)")) {
        m_cudaFrameBuffer.valid = false;
        return false;
    }

    memcpy(m_cudaFrameBuffer.yHost, frame.planeY.constData(), yBytes);
    memcpy(m_cudaFrameBuffer.uHost, frame.planeU.constData(), uBytes);
    memcpy(m_cudaFrameBuffer.vHost, frame.planeV.constData(), vBytes);

    CudaStream cudaStream = reinterpret_cast<CudaStream>(stream);
    CudaError error = api.cudaMemcpyAsync(m_cudaFrameBuffer.yDevice, m_cudaFrameBuffer.yHost, yBytes,
                                          kCudaMemcpyHostToDevice, cudaStream);
    if (error == kCudaSuccess) {
        error = api.cudaMemcpyAsync(m_cudaFrameBuffer.uDevice, m_cudaFrameBuffer.uHost, uBytes,
                                    kCudaMemcpyHostToDevice, cudaStream);
    }
    if (error == kCudaSuccess) {
        error = api.cudaMemcpyAsync(m_cudaFrameBuffer.vDevice, m_cudaFrameBuffer.vHost, vBytes,
                                    kCudaMemcpyHostToDevice, cudaStream);
    }
    if (error == kCudaSuccess) {
        error = api.cudaStreamSynchronize(cudaStream);
    }
    if (error != kCudaSuccess) {
        m_cudaFrameBuffer.valid = false;
        if (errorText) {
            *errorText = api.errorString("cudaMemcpyAsync(YUV)", error);
        }
        return false;
    }

    m_cudaFrameBuffer.sequence = frame.sequence;
    m_cudaFrameBuffer.width = frame.width;
    m_cudaFrameBuffer.height = frame.height;
    m_cudaFrameBuffer.linesizeY = frame.linesizeY;
    m_cudaFrameBuffer.linesizeU = frame.linesizeU;
    m_cudaFrameBuffer.linesizeV = frame.linesizeV;
    m_cudaFrameBuffer.linesizeRgba = 0;
    m_cudaFrameBuffer.rgbaSource = false;
    m_cudaFrameBuffer.nv12Source = false;
    m_cudaFrameBuffer.valid = true;
    if (uploadMs) {
        *uploadMs = elapsedMs(timer);
    }
    return true;
#else
    Q_UNUSED(frame);
    Q_UNUSED(stream);
    Q_UNUSED(frameBuffer);
    Q_UNUSED(frameMutex);
    Q_UNUSED(uploadMs);
    if (errorText) {
        *errorText = QStringLiteral("CUDA frame upload unavailable on this platform");
    }
    return false;
#endif
}

bool AiVisionObserver::launchCudaPreprocessKernel(const PendingFrame &frame, const FrameRegion &region,
                                                  const LetterboxParams &letterbox, CudaIoBuffer *ioBuffer,
                                                  void *stream, double *kernelMs, QString *errorText) const
{
    return launchCudaPreprocessKernelFromBuffer(frame, region, letterbox, ioBuffer, stream,
                                                &m_cudaFrameBuffer, &m_cudaFrameMutex,
                                                kernelMs, errorText);
}

bool AiVisionObserver::launchCudaPreprocessKernelFromBuffer(const PendingFrame &frame, const FrameRegion &region,
                                                            const LetterboxParams &letterbox, CudaIoBuffer *ioBuffer,
                                                            void *stream,
                                                            CudaFrameBuffer *frameBuffer, std::mutex *frameMutex,
                                                            double *kernelMs, QString *errorText) const
{
#if defined(Q_OS_WIN)
    if (kernelMs) {
        *kernelMs = 0.0;
    }
    if (!ioBuffer || !ioBuffer->inputDevice || !stream || !frameBuffer || !frameMutex || !region.isValid()
        || letterbox.resizedWidth <= 0 || letterbox.resizedHeight <= 0) {
        if (errorText) {
            *errorText = QStringLiteral("invalid CUDA preprocess launch input");
        }
        return false;
    }
    if (!cudaPreprocessKernel().ensureReady(errorText)) {
        return false;
    }

    QElapsedTimer timer;
    timer.start();
    CudaDriverApi &driver = cudaDriverApi();
    CudaRuntimeApi &runtime = cudaRuntimeApi();

    void *yDevice = nullptr;
    void *uDevice = nullptr;
    void *vDevice = nullptr;
    void *rgbaDevice = nullptr;
    bool rgbaSource = false;
    bool nv12Source = false;
    int linesizeRgba = 0;
    {
        std::mutex &m_cudaFrameMutex = *frameMutex;
        CudaFrameBuffer &m_cudaFrameBuffer = *frameBuffer;
        std::lock_guard<std::mutex> guard(m_cudaFrameMutex);
        if (!m_cudaFrameBuffer.valid || m_cudaFrameBuffer.sequence != frame.sequence) {
            if (errorText) {
                *errorText = QStringLiteral("CUDA frame buffer is not uploaded");
            }
            return false;
        }
        yDevice = m_cudaFrameBuffer.yDevice;
        uDevice = m_cudaFrameBuffer.uDevice;
        vDevice = m_cudaFrameBuffer.vDevice;
        rgbaDevice = m_cudaFrameBuffer.rgbaDevice;
        rgbaSource = m_cudaFrameBuffer.rgbaSource;
        nv12Source = m_cudaFrameBuffer.nv12Source;
        linesizeRgba = m_cudaFrameBuffer.linesizeRgba;
    }

    int frameWidth = frame.width;
    int frameHeight = frame.height;
    int linesizeY = frame.linesizeY;
    int linesizeU = frame.linesizeU;
    int linesizeV = frame.linesizeV;
    int regionLeft = region.left;
    int regionTop = region.top;
    int regionWidth = region.width;
    int regionHeight = region.height;
    int modelWidth = static_cast<int>(m_modelWidth);
    int modelHeight = static_cast<int>(m_modelHeight);
    int padLeft = static_cast<int>(std::round(letterbox.padX));
    int padTop = static_cast<int>(std::round(letterbox.padY));
    int resizedWidth = letterbox.resizedWidth;
    int resizedHeight = letterbox.resizedHeight;
    float invScale = letterbox.scale > 0.0f ? 1.0f / letterbox.scale : 1.0f;
    void *outputDevice = ioBuffer->inputDevice;

    constexpr unsigned int blockX = 16;
    constexpr unsigned int blockY = 16;
    const unsigned int gridX = static_cast<unsigned int>((modelWidth + static_cast<int>(blockX) - 1) / static_cast<int>(blockX));
    const unsigned int gridY = static_cast<unsigned int>((modelHeight + static_cast<int>(blockY) - 1) / static_cast<int>(blockY));
    CuFunction kernelFunction = nullptr;
    CuResult launchResult = kCuSuccess;
    if (nv12Source) {
        if (!yDevice || !uDevice || linesizeY <= 0 || linesizeU <= 0) {
            if (errorText) {
                *errorText = QStringLiteral("CUDA NV12 frame buffer is not uploaded");
            }
            return false;
        }
        kernelFunction = cudaPreprocessKernel().nv12Function;
        void *params[] = {
            &yDevice,
            &uDevice,
            &frameWidth,
            &frameHeight,
            &linesizeY,
            &linesizeU,
            &regionLeft,
            &regionTop,
            &regionWidth,
            &regionHeight,
            &modelWidth,
            &modelHeight,
            &padLeft,
            &padTop,
            &resizedWidth,
            &resizedHeight,
            &invScale,
            &outputDevice,
        };
        launchResult = driver.cuLaunchKernel(kernelFunction,
                                             gridX, gridY, 1,
                                             blockX, blockY, 1,
                                             0, stream, params, nullptr);
    } else if (rgbaSource) {
        if (!rgbaDevice || linesizeRgba <= 0) {
            if (errorText) {
                *errorText = QStringLiteral("CUDA RGBA frame buffer is not uploaded");
            }
            return false;
        }
        kernelFunction = cudaPreprocessKernel().rgbaFunction;
        void *params[] = {
            &rgbaDevice,
            &frameWidth,
            &frameHeight,
            &linesizeRgba,
            &regionLeft,
            &regionTop,
            &regionWidth,
            &regionHeight,
            &modelWidth,
            &modelHeight,
            &padLeft,
            &padTop,
            &resizedWidth,
            &resizedHeight,
            &invScale,
            &outputDevice,
        };
        launchResult = driver.cuLaunchKernel(kernelFunction,
                                             gridX, gridY, 1,
                                             blockX, blockY, 1,
                                             0, stream, params, nullptr);
    } else {
        kernelFunction = cudaPreprocessKernel().function;
        void *params[] = {
            &yDevice,
            &uDevice,
            &vDevice,
            &frameWidth,
            &frameHeight,
            &linesizeY,
            &linesizeU,
            &linesizeV,
            &regionLeft,
            &regionTop,
            &regionWidth,
            &regionHeight,
            &modelWidth,
            &modelHeight,
            &padLeft,
            &padTop,
            &resizedWidth,
            &resizedHeight,
            &invScale,
            &outputDevice,
        };
        launchResult = driver.cuLaunchKernel(kernelFunction,
                                             gridX, gridY, 1,
                                             blockX, blockY, 1,
                                             0, stream, params, nullptr);
    }
    if (launchResult != kCuSuccess) {
        if (errorText) {
            *errorText = driver.errorString("cuLaunchKernel(preprocess)", launchResult);
        }
        return false;
    }

    CudaError syncError = runtime.cudaStreamSynchronize(reinterpret_cast<CudaStream>(stream));
    if (syncError != kCudaSuccess) {
        if (errorText) {
            *errorText = runtime.errorString("cudaStreamSynchronize(preprocess)", syncError);
        }
        return false;
    }

    if (kernelMs) {
        *kernelMs = elapsedMs(timer);
    }
    return true;
#else
    Q_UNUSED(frame);
    Q_UNUSED(region);
    Q_UNUSED(letterbox);
    Q_UNUSED(ioBuffer);
    Q_UNUSED(stream);
    Q_UNUSED(frameBuffer);
    Q_UNUSED(frameMutex);
    Q_UNUSED(kernelMs);
    if (errorText) {
        *errorText = QStringLiteral("CUDA preprocess unavailable on this platform");
    }
    return false;
#endif
}

bool AiVisionObserver::launchCudaRgbaTexturePreprocess(const PendingFrame &frame, const FrameRegion &region,
                                                       const LetterboxParams &letterbox, CudaIoBuffer *ioBuffer,
                                                       void *stream,
                                                       CudaFrameBuffer *frameBuffer, std::mutex *frameMutex,
                                                       double *mapMs, double *kernelMs, QString *errorText) const
{
#if defined(Q_OS_WIN)
    if (mapMs) {
        *mapMs = 0.0;
    }
    if (kernelMs) {
        *kernelMs = 0.0;
    }
    if (!ioBuffer || !ioBuffer->inputDevice || !stream || !frameBuffer || !frameMutex
        || !frame.hasGpuRgbaTexture() || !region.isValid()
        || letterbox.resizedWidth <= 0 || letterbox.resizedHeight <= 0) {
        if (errorText) {
            *errorText = QStringLiteral("invalid CUDA RGBA texture preprocess input");
        }
        return false;
    }
    if (!cudaRgbaTexturePreprocessKernel().ensureReady(errorText)) {
        return false;
    }

    CudaRuntimeApi &api = cudaRuntimeApi();
    CudaDriverApi &driver = cudaDriverApi();
    if (!api.ensureLoaded(errorText) || !api.hasTextureObjectInterop()) {
        if (errorText && errorText->isEmpty()) {
            *errorText = QStringLiteral("CUDA RGBA texture object interop unavailable");
        }
        return false;
    }

    QElapsedTimer mapTimer;
    mapTimer.start();
    std::lock_guard<std::mutex> guard(*frameMutex);

    ID3D11Texture2D *rgbaTexture = static_cast<ID3D11Texture2D *>(frame.gpuRgbaTexture.texture);
    D3D11_TEXTURE2D_DESC rgbaDesc = {};
    rgbaTexture->GetDesc(&rgbaDesc);
    if (rgbaDesc.Format != DXGI_FORMAT_R8G8B8A8_UNORM
        || rgbaDesc.Width < static_cast<UINT>(frame.width)
        || rgbaDesc.Height < static_cast<UINT>(frame.height)) {
        if (errorText) {
            *errorText = QStringLiteral("invalid CUDA D3D11 RGBA texture frame");
        }
        return false;
    }

    Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice;
    rgbaTexture->GetDevice(d3dDevice.GetAddressOf());
    if (!d3dDevice) {
        if (errorText) {
            *errorText = QStringLiteral("D3D11 RGBA texture frame has no device");
        }
        return false;
    }

    QString d3dBindWarning;
    if (!m_cudaD3D11DeviceBoundBeforeSession.load()) {
        const CudaError bindError = api.cudaD3D11SetDirect3DDevice(d3dDevice.Get(), 0);
        if (bindError != kCudaSuccess) {
            d3dBindWarning = api.errorString("cudaD3D11SetDirect3DDevice", bindError);
        }
    }

    CudaGraphicsResource graphicsResource = nullptr;
    bool newlyRegisteredResource = false;
    QString registerErrorText;
    CudaError cudaError = kCudaSuccess;
    for (size_t i = 0; i < frameBuffer->registeredD3DTextures.size(); ++i) {
        if (frameBuffer->registeredD3DTextures[i].texture == rgbaTexture
            && i < frameBuffer->registeredD3DResources.size()) {
            graphicsResource = reinterpret_cast<CudaGraphicsResource>(
                frameBuffer->registeredD3DResources[i]);
            break;
        }
    }
    if (!graphicsResource) {
        cudaError = api.cudaGraphicsD3D11RegisterResource(&graphicsResource,
                                                          rgbaTexture,
                                                          kCudaGraphicsRegisterFlagsReadOnly);
        if (cudaError != kCudaSuccess) {
            const QString readOnlyError =
                api.errorString("cudaGraphicsD3D11RegisterResource(texture ReadOnly)", cudaError);
            graphicsResource = nullptr;
            cudaError = api.cudaGraphicsD3D11RegisterResource(&graphicsResource,
                                                              rgbaTexture,
                                                              kCudaGraphicsRegisterFlagsNone);
            if (cudaError != kCudaSuccess) {
                registerErrorText =
                    QStringLiteral("%1; %2")
                        .arg(readOnlyError,
                             api.errorString("cudaGraphicsD3D11RegisterResource(texture None)", cudaError));
            }
        }
        if (cudaError == kCudaSuccess && graphicsResource) {
            frameBuffer->registeredD3DTextures.emplace_back(rgbaTexture);
            frameBuffer->registeredD3DResources.push_back(graphicsResource);
            newlyRegisteredResource = true;
        }
    }

    bool mapped = false;
    CudaArray mappedArray = nullptr;
    CudaTextureObject textureObject = 0;
    CudaStream cudaStream = reinterpret_cast<CudaStream>(stream);
    if (cudaError == kCudaSuccess) {
        cudaError = api.cudaGraphicsMapResources(1, &graphicsResource, cudaStream);
        mapped = cudaError == kCudaSuccess;
    }
    if (cudaError == kCudaSuccess) {
        cudaError = api.cudaGraphicsSubResourceGetMappedArray(&mappedArray, graphicsResource, 0, 0);
    }
    if (cudaError == kCudaSuccess) {
        CudaResourceDesc resourceDesc = {};
        resourceDesc.resType = kCudaResourceTypeArray;
        resourceDesc.res.array.array = mappedArray;

        CudaTextureDesc textureDesc = {};
        textureDesc.addressMode[0] = kCudaAddressModeClamp;
        textureDesc.addressMode[1] = kCudaAddressModeClamp;
        textureDesc.addressMode[2] = kCudaAddressModeClamp;
        textureDesc.filterMode = kCudaFilterModePoint;
        textureDesc.readMode = kCudaReadModeElementType;
        textureDesc.normalizedCoords = 0;

        cudaError = api.cudaCreateTextureObject(&textureObject, &resourceDesc, &textureDesc, nullptr);
    }

    if (mapMs) {
        *mapMs = elapsedMs(mapTimer);
    }

    QString launchErrorText;
    if (cudaError == kCudaSuccess) {
        QElapsedTimer kernelTimer;
        kernelTimer.start();

        int frameWidth = frame.width;
        int frameHeight = frame.height;
        int regionLeft = region.left;
        int regionTop = region.top;
        int regionWidth = region.width;
        int regionHeight = region.height;
        int modelWidth = static_cast<int>(m_modelWidth);
        int modelHeight = static_cast<int>(m_modelHeight);
        int padLeft = static_cast<int>(std::round(letterbox.padX));
        int padTop = static_cast<int>(std::round(letterbox.padY));
        int resizedWidth = letterbox.resizedWidth;
        int resizedHeight = letterbox.resizedHeight;
        float invScale = letterbox.scale > 0.0f ? 1.0f / letterbox.scale : 1.0f;
        void *outputDevice = ioBuffer->inputDevice;

        constexpr unsigned int blockX = 16;
        constexpr unsigned int blockY = 16;
        const unsigned int gridX = static_cast<unsigned int>(
            (modelWidth + static_cast<int>(blockX) - 1) / static_cast<int>(blockX));
        const unsigned int gridY = static_cast<unsigned int>(
            (modelHeight + static_cast<int>(blockY) - 1) / static_cast<int>(blockY));
        void *params[] = {
            &textureObject,
            &frameWidth,
            &frameHeight,
            &regionLeft,
            &regionTop,
            &regionWidth,
            &regionHeight,
            &modelWidth,
            &modelHeight,
            &padLeft,
            &padTop,
            &resizedWidth,
            &resizedHeight,
            &invScale,
            &outputDevice,
        };
        const CuResult launchResult = driver.cuLaunchKernel(
            cudaRgbaTexturePreprocessKernel().function,
            gridX, gridY, 1,
            blockX, blockY, 1,
            0, stream, params, nullptr);
        if (launchResult != kCuSuccess) {
            launchErrorText = driver.errorString("cuLaunchKernel(rgba texture preprocess)", launchResult);
            cudaError = -1;
        }
        if (cudaError == kCudaSuccess) {
            cudaError = api.cudaStreamSynchronize(cudaStream);
            if (cudaError != kCudaSuccess) {
                launchErrorText = api.errorString("cudaStreamSynchronize(rgba texture preprocess)", cudaError);
            }
        }
        if (kernelMs) {
            *kernelMs = elapsedMs(kernelTimer);
        }
    }

    CudaError cleanupError = kCudaSuccess;
    if (textureObject) {
        cleanupError = api.cudaDestroyTextureObject(textureObject);
    }
    if (mapped) {
        const CudaError unmapError = api.cudaGraphicsUnmapResources(1, &graphicsResource, cudaStream);
        if (cleanupError == kCudaSuccess) {
            cleanupError = unmapError;
        }
    }
    if (cudaError == kCudaSuccess && cleanupError != kCudaSuccess) {
        cudaError = cleanupError;
        launchErrorText = api.errorString("CUDA RGBA texture cleanup", cleanupError);
    }

    if (cudaError != kCudaSuccess && graphicsResource && newlyRegisteredResource) {
        const CudaError unregisterError = api.cudaGraphicsUnregisterResource(graphicsResource);
        Q_UNUSED(unregisterError);
        if (!frameBuffer->registeredD3DResources.empty()) {
            frameBuffer->registeredD3DTextures.pop_back();
            frameBuffer->registeredD3DResources.pop_back();
        }
    }

    if (cudaError != kCudaSuccess) {
        if (errorText) {
            const QString textureError = !launchErrorText.isEmpty()
                ? launchErrorText
                : registerErrorText.isEmpty()
                      ? api.errorString("CUDA D3D11 RGBA texture preprocess", cudaError)
                      : registerErrorText;
            *errorText = d3dBindWarning.isEmpty()
                ? textureError
                : QStringLiteral("%1; %2").arg(d3dBindWarning, textureError);
        }
        return false;
    }

    return true;
#else
    Q_UNUSED(frame);
    Q_UNUSED(region);
    Q_UNUSED(letterbox);
    Q_UNUSED(ioBuffer);
    Q_UNUSED(stream);
    Q_UNUSED(frameBuffer);
    Q_UNUSED(frameMutex);
    Q_UNUSED(mapMs);
    Q_UNUSED(kernelMs);
    if (errorText) {
        *errorText = QStringLiteral("CUDA RGBA texture preprocess unavailable on this platform");
    }
    return false;
#endif
}

bool AiVisionObserver::launchCudaNv12PlaneTexturePreprocess(const PendingFrame &frame, const FrameRegion &region,
                                                            CudaIoBuffer *ioBuffer,
                                                            void *stream,
                                                            CudaFrameBuffer *frameBuffer, std::mutex *frameMutex,
                                                            double *mapMs, double *kernelMs, QString *errorText) const
{
#if defined(Q_OS_WIN)
    if (mapMs) {
        *mapMs = 0.0;
    }
    if (kernelMs) {
        *kernelMs = 0.0;
    }
    if (!ioBuffer || !ioBuffer->inputDevice || !stream || !frameBuffer || !frameMutex
        || !frame.gpuPreparedFullYTexture.isValid()
        || !frame.gpuPreparedFullUvTexture.isValid()
        || frame.preparedFullLineSizeY <= 0
        || frame.preparedFullLineSizeUv <= 0
        || !region.isValid()) {
        if (errorText) {
            *errorText = QStringLiteral("invalid CUDA NV12 plane texture preprocess input");
        }
        return false;
    }
    if (!cudaNv12PlaneTexturePreprocessKernel().ensureReady(errorText)) {
        return false;
    }

    CudaRuntimeApi &api = cudaRuntimeApi();
    CudaDriverApi &driver = cudaDriverApi();
    if (!api.ensureLoaded(errorText) || !api.hasTextureObjectInterop()) {
        if (errorText && errorText->isEmpty()) {
            *errorText = QStringLiteral("CUDA NV12 plane texture object interop unavailable");
        }
        return false;
    }

    QElapsedTimer mapTimer;
    mapTimer.start();
    std::lock_guard<std::mutex> guard(*frameMutex);

    ID3D11Texture2D *yTexture = static_cast<ID3D11Texture2D *>(frame.gpuPreparedFullYTexture.texture);
    ID3D11Texture2D *uvTexture = static_cast<ID3D11Texture2D *>(frame.gpuPreparedFullUvTexture.texture);
    D3D11_TEXTURE2D_DESC yDesc = {};
    D3D11_TEXTURE2D_DESC uvDesc = {};
    yTexture->GetDesc(&yDesc);
    uvTexture->GetDesc(&uvDesc);
    if (yDesc.Format != DXGI_FORMAT_R8_UNORM
        || uvDesc.Format != DXGI_FORMAT_R8G8_UNORM
        || yDesc.Width < static_cast<UINT>(frame.width)
        || yDesc.Height < static_cast<UINT>(frame.height)
        || uvDesc.Width < static_cast<UINT>(frame.width)
        || uvDesc.Height < static_cast<UINT>(frame.height)) {
        if (errorText) {
            *errorText = QStringLiteral("invalid CUDA D3D11 NV12 plane textures");
        }
        return false;
    }

    Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice;
    yTexture->GetDevice(d3dDevice.GetAddressOf());
    if (!d3dDevice) {
        if (errorText) {
            *errorText = QStringLiteral("D3D11 NV12 Y plane texture has no device");
        }
        return false;
    }

    QString d3dBindWarning;
    if (!m_cudaD3D11DeviceBoundBeforeSession.load()) {
        const CudaError bindError = api.cudaD3D11SetDirect3DDevice(d3dDevice.Get(), 0);
        if (bindError != kCudaSuccess) {
            d3dBindWarning = api.errorString("cudaD3D11SetDirect3DDevice", bindError);
        }
    }

    auto findRegisteredResource = [&](ID3D11Texture2D *texture) -> CudaGraphicsResource {
        for (size_t i = 0; i < frameBuffer->registeredD3DTextures.size(); ++i) {
            if (frameBuffer->registeredD3DTextures[i].texture == texture
                && i < frameBuffer->registeredD3DResources.size()) {
                return reinterpret_cast<CudaGraphicsResource>(frameBuffer->registeredD3DResources[i]);
            }
        }
        return nullptr;
    };

    auto registerResource = [&](ID3D11Texture2D *texture,
                                const char *label,
                                CudaGraphicsResource *resource,
                                bool *newlyRegistered,
                                QString *registerErrorText) -> CudaError {
        if (resource) {
            *resource = findRegisteredResource(texture);
        }
        if (newlyRegistered) {
            *newlyRegistered = false;
        }
        if (resource && *resource) {
            return kCudaSuccess;
        }

        CudaGraphicsResource created = nullptr;
        CudaError error = api.cudaGraphicsD3D11RegisterResource(&created,
                                                               texture,
                                                               kCudaGraphicsRegisterFlagsReadOnly);
        if (error != kCudaSuccess) {
            const QString readOnlyError =
                api.errorString(QStringLiteral("cudaGraphicsD3D11RegisterResource(%1 ReadOnly)")
                                    .arg(QString::fromLatin1(label))
                                    .toLatin1()
                                    .constData(),
                                error);
            created = nullptr;
            error = api.cudaGraphicsD3D11RegisterResource(&created,
                                                          texture,
                                                          kCudaGraphicsRegisterFlagsNone);
            if (error != kCudaSuccess && registerErrorText) {
                *registerErrorText =
                    QStringLiteral("%1; %2")
                        .arg(readOnlyError,
                             api.errorString(QStringLiteral("cudaGraphicsD3D11RegisterResource(%1 None)")
                                                 .arg(QString::fromLatin1(label))
                                                 .toLatin1()
                                                 .constData(),
                                             error));
            }
        }
        if (error == kCudaSuccess && created) {
            frameBuffer->registeredD3DTextures.emplace_back(texture);
            frameBuffer->registeredD3DResources.push_back(created);
            if (newlyRegistered) {
                *newlyRegistered = true;
            }
            if (resource) {
                *resource = created;
            }
        }
        return error;
    };

    CudaGraphicsResource yResource = nullptr;
    CudaGraphicsResource uvResource = nullptr;
    bool yNewlyRegistered = false;
    bool uvNewlyRegistered = false;
    QString registerErrorText;
    CudaError cudaError = registerResource(yTexture, "NV12 Y plane", &yResource, &yNewlyRegistered, &registerErrorText);
    if (cudaError == kCudaSuccess) {
        cudaError = registerResource(uvTexture, "NV12 UV plane", &uvResource, &uvNewlyRegistered, &registerErrorText);
    }

    bool mapped = false;
    CudaArray yArray = nullptr;
    CudaArray uvArray = nullptr;
    CudaTextureObject yTextureObject = 0;
    CudaTextureObject uvTextureObject = 0;
    CudaStream cudaStream = reinterpret_cast<CudaStream>(stream);
    CudaGraphicsResource resources[2] = { yResource, uvResource };
    if (cudaError == kCudaSuccess) {
        cudaError = api.cudaGraphicsMapResources(2, resources, cudaStream);
        mapped = cudaError == kCudaSuccess;
    }
    if (cudaError == kCudaSuccess) {
        cudaError = api.cudaGraphicsSubResourceGetMappedArray(&yArray, yResource, 0, 0);
    }
    if (cudaError == kCudaSuccess) {
        cudaError = api.cudaGraphicsSubResourceGetMappedArray(&uvArray, uvResource, 0, 0);
    }

    auto createTextureObject = [&](CudaArray array, CudaTextureObject *textureObject) -> CudaError {
        CudaResourceDesc resourceDesc = {};
        resourceDesc.resType = kCudaResourceTypeArray;
        resourceDesc.res.array.array = array;

        CudaTextureDesc textureDesc = {};
        textureDesc.addressMode[0] = kCudaAddressModeClamp;
        textureDesc.addressMode[1] = kCudaAddressModeClamp;
        textureDesc.addressMode[2] = kCudaAddressModeClamp;
        textureDesc.filterMode = kCudaFilterModePoint;
        textureDesc.readMode = kCudaReadModeNormalizedFloat;
        textureDesc.normalizedCoords = 0;

        return api.cudaCreateTextureObject(textureObject, &resourceDesc, &textureDesc, nullptr);
    };

    if (cudaError == kCudaSuccess) {
        cudaError = createTextureObject(yArray, &yTextureObject);
    }
    if (cudaError == kCudaSuccess) {
        cudaError = createTextureObject(uvArray, &uvTextureObject);
    }

    if (mapMs) {
        *mapMs = elapsedMs(mapTimer);
    }

    QString launchErrorText;
    if (cudaError == kCudaSuccess) {
        QElapsedTimer kernelTimer;
        kernelTimer.start();

        int modelWidth = static_cast<int>(m_modelWidth);
        int modelHeight = static_cast<int>(m_modelHeight);
        void *outputDevice = ioBuffer->inputDevice;

        constexpr unsigned int blockX = 16;
        constexpr unsigned int blockY = 16;
        const unsigned int gridX = static_cast<unsigned int>(
            (modelWidth + static_cast<int>(blockX) - 1) / static_cast<int>(blockX));
        const unsigned int gridY = static_cast<unsigned int>(
            (modelHeight + static_cast<int>(blockY) - 1) / static_cast<int>(blockY));
        void *params[] = {
            &yTextureObject,
            &uvTextureObject,
            &modelWidth,
            &modelHeight,
            &outputDevice,
        };
        const CuResult launchResult = driver.cuLaunchKernel(
            cudaNv12PlaneTexturePreprocessKernel().function,
            gridX, gridY, 1,
            blockX, blockY, 1,
            0, stream, params, nullptr);
        if (launchResult != kCuSuccess) {
            launchErrorText = driver.errorString("cuLaunchKernel(nv12 plane texture preprocess)", launchResult);
            cudaError = -1;
        }
        if (cudaError == kCudaSuccess) {
            cudaError = api.cudaStreamSynchronize(cudaStream);
            if (cudaError != kCudaSuccess) {
                launchErrorText = api.errorString("cudaStreamSynchronize(nv12 plane texture preprocess)", cudaError);
            }
        }
        if (kernelMs) {
            *kernelMs = elapsedMs(kernelTimer);
        }
    }

    CudaError cleanupError = kCudaSuccess;
    if (uvTextureObject) {
        cleanupError = api.cudaDestroyTextureObject(uvTextureObject);
    }
    if (yTextureObject) {
        const CudaError destroyError = api.cudaDestroyTextureObject(yTextureObject);
        if (cleanupError == kCudaSuccess) {
            cleanupError = destroyError;
        }
    }
    if (mapped) {
        const CudaError unmapError = api.cudaGraphicsUnmapResources(2, resources, cudaStream);
        if (cleanupError == kCudaSuccess) {
            cleanupError = unmapError;
        }
    }
    if (cudaError == kCudaSuccess && cleanupError != kCudaSuccess) {
        cudaError = cleanupError;
        launchErrorText = api.errorString("CUDA NV12 plane texture cleanup", cleanupError);
    }

    if (cudaError != kCudaSuccess) {
        const auto unregisterNewResource = [&](CudaGraphicsResource resource) {
            if (resource) {
                const CudaError unregisterError = api.cudaGraphicsUnregisterResource(resource);
                Q_UNUSED(unregisterError);
                for (size_t i = 0; i < frameBuffer->registeredD3DResources.size(); ++i) {
                    if (frameBuffer->registeredD3DResources[i] == resource) {
                        frameBuffer->registeredD3DResources.erase(frameBuffer->registeredD3DResources.begin() + static_cast<std::ptrdiff_t>(i));
                        if (i < frameBuffer->registeredD3DTextures.size()) {
                            frameBuffer->registeredD3DTextures.erase(frameBuffer->registeredD3DTextures.begin() + static_cast<std::ptrdiff_t>(i));
                        }
                        break;
                    }
                }
            }
        };
        if (uvNewlyRegistered) {
            unregisterNewResource(uvResource);
        }
        if (yNewlyRegistered) {
            unregisterNewResource(yResource);
        }

        if (errorText) {
            const QString textureError = !launchErrorText.isEmpty()
                ? launchErrorText
                : registerErrorText.isEmpty()
                      ? api.errorString("CUDA D3D11 NV12 plane texture preprocess", cudaError)
                      : registerErrorText;
            *errorText = d3dBindWarning.isEmpty()
                ? textureError
                : QStringLiteral("%1; %2").arg(d3dBindWarning, textureError);
        }
        return false;
    }

    return true;
#else
    Q_UNUSED(frame);
    Q_UNUSED(region);
    Q_UNUSED(ioBuffer);
    Q_UNUSED(stream);
    Q_UNUSED(frameBuffer);
    Q_UNUSED(frameMutex);
    Q_UNUSED(mapMs);
    Q_UNUSED(kernelMs);
    if (errorText) {
        *errorText = QStringLiteral("CUDA NV12 plane texture preprocess unavailable on this platform");
    }
    return false;
#endif
}

void AiVisionObserver::releaseCudaFrameBuffer() const
{
#if defined(Q_OS_WIN)
    std::lock_guard<std::mutex> guard(m_cudaFrameMutex);
    releaseCudaFrameBufferStorage(&m_cudaFrameBuffer);
#endif
}

void AiVisionObserver::releaseCudaFrameBufferStorage(CudaFrameBuffer *frameBuffer) const
{
#if defined(Q_OS_WIN)
    if (!frameBuffer) {
        return;
    }
    CudaRuntimeApi &api = cudaRuntimeApi();
    QString errorText;
    if (!api.ensureLoaded(&errorText)) {
        *frameBuffer = CudaFrameBuffer();
        return;
    }
    for (void *resource : frameBuffer->registeredD3DResources) {
        if (resource && api.hasD3D11Interop()) {
            api.cudaGraphicsUnregisterResource(reinterpret_cast<CudaGraphicsResource>(resource));
        }
    }
    frameBuffer->registeredD3DResources.clear();
    frameBuffer->registeredD3DTextures.clear();
    if (frameBuffer->yDevice) {
        api.cudaFree(frameBuffer->yDevice);
    }
    if (frameBuffer->uDevice) {
        api.cudaFree(frameBuffer->uDevice);
    }
    if (frameBuffer->vDevice) {
        api.cudaFree(frameBuffer->vDevice);
    }
    if (frameBuffer->rgbaDevice) {
        api.cudaFree(frameBuffer->rgbaDevice);
    }
    if (frameBuffer->yHost) {
        api.cudaFreeHost(frameBuffer->yHost);
    }
    if (frameBuffer->uHost) {
        api.cudaFreeHost(frameBuffer->uHost);
    }
    if (frameBuffer->vHost) {
        api.cudaFreeHost(frameBuffer->vHost);
    }
    *frameBuffer = CudaFrameBuffer();
#else
    Q_UNUSED(frameBuffer);
#endif
}

bool AiVisionObserver::runCudaBoundInference(CudaIoBuffer *ioBuffer, size_t inputBytes,
                                             const LetterboxParams &letterbox, const FrameRegion &region,
                                             const QElapsedTimer &passTimer, QElapsedTimer *stageTimer,
                                             InferencePassResult *result) const
{
#if defined(Q_OS_WIN)
    if (!ioBuffer || !ioBuffer->inputDevice || inputBytes == 0 || !stageTimer || !result || !m_session) {
        return false;
    }

    CudaRuntimeApi &api = cudaRuntimeApi();
    QString cudaLoadError;
    if (!api.ensureLoaded(&cudaLoadError)) {
        m_cudaIoBindingDisabled.store(true);
        return false;
    }

    try {
        const std::array<int64_t, 4> inputShape = {
            1,
            3,
            static_cast<int64_t>(m_modelHeight),
            static_cast<int64_t>(m_modelWidth),
        };
        Ort::MemoryInfo cudaMemoryInfo("Cuda", OrtDeviceAllocator, 0, OrtMemTypeDefault);
        const OrtMemoryInfo *cudaMemoryInfoPtr = cudaMemoryInfo;
        Ort::Value inputTensor = Ort::Value::CreateTensor(
            cudaMemoryInfoPtr, ioBuffer->inputDevice, inputBytes, inputShape.data(), inputShape.size(), m_inputType);

        Ort::IoBinding binding(*m_session);
        binding.BindInput(m_inputName.c_str(), inputTensor);
        for (const char *outputName : m_outputNames) {
            binding.BindOutput(outputName, cudaMemoryInfoPtr);
        }
        result->tensorMs = elapsedMs(*stageTimer);
        stageTimer->restart();

        m_session->Run(Ort::RunOptions{nullptr}, binding);
        binding.SynchronizeOutputs();
        std::vector<Ort::Value> outputs = binding.GetOutputValues();
        result->runMs = elapsedMs(*stageTimer);
        stageTimer->restart();

        size_t selectedOutputIndex = 0;
        size_t selectedValueCount = 0;
        ONNXTensorElementDataType selectedElementType = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
        QString selectError;
        if (!selectDetectionOutput(outputs, 1, &selectedOutputIndex, &selectedValueCount, &selectedElementType,
                                   &result->outputShape, &selectError)) {
            m_cudaIoBindingDisabled.store(true);
            return false;
        }

        Ort::Value &outputTensor = outputs[selectedOutputIndex];
        const Ort::ConstMemoryInfo outputMemoryInfo = outputTensor.GetTensorMemoryInfo();
        const bool outputOnGpu = outputMemoryInfo.GetDeviceType() == OrtMemoryInfoDeviceType_GPU;
        std::vector<float> outputFloatBuffer;
        std::vector<Ort::Float16_t> outputFloat16Buffer;
        const float *decodeValues = nullptr;
        size_t decodeValueCount = selectedValueCount;
        CudaStream stream = reinterpret_cast<CudaStream>(ioBuffer->copyStream);

        switch (selectedElementType) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT: {
            const float *tensorData = outputTensor.GetTensorData<float>();
            if (outputOnGpu) {
                outputFloatBuffer.resize(selectedValueCount);
                CudaError cudaError = api.cudaMemcpyAsync(outputFloatBuffer.data(), tensorData,
                                                          selectedValueCount * sizeof(float),
                                                          kCudaMemcpyDeviceToHost, stream);
                if (cudaError == kCudaSuccess) {
                    cudaError = api.cudaStreamSynchronize(stream);
                }
                if (cudaError != kCudaSuccess) {
                    m_cudaIoBindingDisabled.store(true);
                    return false;
                }
                decodeValues = outputFloatBuffer.data();
            } else {
                decodeValues = tensorData;
            }
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16: {
            const Ort::Float16_t *tensorData = outputTensor.GetTensorData<Ort::Float16_t>();
            outputFloatBuffer.resize(selectedValueCount);
            if (outputOnGpu) {
                outputFloat16Buffer.resize(selectedValueCount);
                CudaError cudaError = api.cudaMemcpyAsync(outputFloat16Buffer.data(), tensorData,
                                                          selectedValueCount * sizeof(Ort::Float16_t),
                                                          kCudaMemcpyDeviceToHost, stream);
                if (cudaError == kCudaSuccess) {
                    cudaError = api.cudaStreamSynchronize(stream);
                }
                if (cudaError != kCudaSuccess) {
                    m_cudaIoBindingDisabled.store(true);
                    return false;
                }
                tensorData = outputFloat16Buffer.data();
            }
            for (size_t index = 0; index < selectedValueCount; ++index) {
                outputFloatBuffer[index] = static_cast<float>(tensorData[index]);
            }
            decodeValues = outputFloatBuffer.data();
            break;
        }
        default:
            m_cudaIoBindingDisabled.store(true);
            return false;
        }

        result->outputMs = elapsedMs(*stageTimer);
        stageTimer->restart();

        PendingFrame viewFrame;
        viewFrame.width = region.width;
        viewFrame.height = region.height;
        result->decode = decodeDetections(decodeValues, decodeValueCount, result->outputShape, viewFrame, letterbox);
        result->decodeMs = elapsedMs(*stageTimer);
        result->totalMs = elapsedMs(passTimer);
        result->usedIoBinding = true;
        return true;
    } catch (const Ort::Exception &) {
        m_cudaIoBindingDisabled.store(true);
        return false;
    }
#else
    Q_UNUSED(ioBuffer);
    Q_UNUSED(inputBytes);
    Q_UNUSED(letterbox);
    Q_UNUSED(region);
    Q_UNUSED(passTimer);
    Q_UNUSED(stageTimer);
    Q_UNUSED(result);
    return false;
#endif
}

bool AiVisionObserver::tryRunInferencePassWithCudaGpuPreprocess(const PendingFrame &frame, const FrameRegion &region,
                                                                CudaIoBuffer *ioBuffer,
                                                                const QElapsedTimer &passTimer,
                                                                QElapsedTimer *stageTimer,
                                                                InferencePassResult *result) const
{
#if defined(Q_OS_WIN)
    if (!result || !stageTimer || !shouldUseCudaGpuPreprocess() || !m_session || m_inputName.empty() || m_outputNames.empty()) {
        return false;
    }

    const size_t inputElementCount = m_modelWidth * m_modelHeight * 3;
    const size_t inputBytes = inputElementCount * sizeof(float);
    QString cudaErrorText;
    if (!ensureCudaIoBuffer(ioBuffer, inputBytes, &cudaErrorText)) {
        m_cudaGpuPreprocessDisabled.store(true);
        return false;
    }

    CudaStream stream = reinterpret_cast<CudaStream>(ioBuffer->copyStream);
    LetterboxParams letterbox = buildLetterbox(region.width, region.height);
    double uploadMs = 0.0;
    double kernelMs = 0.0;
    const bool gpuFrameSource = frame.hasGpuRgbaTexture() || frame.hasGpuNv12Texture();
    if (!uploadFrameToCuda(frame, stream, &uploadMs, &cudaErrorText)
        || !launchCudaPreprocessKernel(frame, region, letterbox, ioBuffer, stream, &kernelMs, &cudaErrorText)) {
        if (!gpuFrameSource) {
            m_cudaGpuPreprocessDisabled.store(true);
        } else if (frame.hasGpuNv12Texture()) {
            m_directD3D11Nv12InputDisabled.store(true);
            result->errorText = QStringLiteral("AI: D3D11 NV12 direct input disabled: %1").arg(cudaErrorText);
        } else if (result) {
            m_gpuFrameInputDisabled.store(true);
            result->errorText = QStringLiteral("AI: gpu frame input disabled: %1").arg(cudaErrorText);
        }
        return false;
    }

    result->uploadMs = uploadMs;
    result->kernelMs = kernelMs;
    result->preprocessMs = elapsedMs(*stageTimer);
    stageTimer->restart();
    if (!runCudaBoundInference(ioBuffer, inputBytes, letterbox, region, passTimer, stageTimer, result)) {
        return false;
    }
    result->usedGpuPreprocess = true;
    return true;
#else
    Q_UNUSED(frame);
    Q_UNUSED(region);
    Q_UNUSED(ioBuffer);
    Q_UNUSED(passTimer);
    Q_UNUSED(stageTimer);
    Q_UNUSED(result);
    return false;
#endif
}

bool AiVisionObserver::tryRunInferencePassWithPreparedGpuRgba(const PendingFrame &frame, const FrameRegion &region,
                                                              CudaIoBuffer *ioBuffer,
                                                              const QElapsedTimer &passTimer,
                                                              QElapsedTimer *stageTimer,
                                                              InferencePassResult *result) const
{
#if defined(Q_OS_WIN)
    if (!result || !stageTimer || !frame.hasPreparedGpuRgbaTexture() || !m_session || m_inputName.empty() || m_outputNames.empty()) {
        return false;
    }

    const bool fullFrameRegion = region.left == 0 && region.top == 0 && region.width == frame.width && region.height == frame.height;
    const bool centerRegion = region.left == frame.preparedCenterLeft
                              && region.top == frame.preparedCenterTop
                              && region.width == frame.preparedCenterWidth
                              && region.height == frame.preparedCenterHeight
                              && frame.gpuPreparedCenterRgbaTexture.isValid()
                              && frame.preparedCenterLineSizeRgba > 0;
    if (!fullFrameRegion && !centerRegion) {
        return false;
    }

    const size_t inputElementCount = m_modelWidth * m_modelHeight * 3;
    const size_t inputBytes = inputElementCount * sizeof(float);
    QString cudaErrorText;
    if (!ensureCudaIoBuffer(ioBuffer, inputBytes, &cudaErrorText)) {
        result->errorText = QStringLiteral("AI: prepared GPU input buffer failed: %1").arg(cudaErrorText);
        return false;
    }

    PendingFrame preparedFrame;
    preparedFrame.width = frame.preparedModelWidth;
    preparedFrame.height = frame.preparedModelHeight;
    preparedFrame.linesizeRgba = fullFrameRegion ? frame.preparedFullLineSizeRgba : frame.preparedCenterLineSizeRgba;
    preparedFrame.gpuRgbaTexture = fullFrameRegion ? frame.gpuPreparedFullRgbaTexture : frame.gpuPreparedCenterRgbaTexture;
    preparedFrame.sequence = frame.sequence * 4 + (fullFrameRegion ? 1 : 2);

    const FrameRegion preparedRegion = { 0, 0, preparedFrame.width, preparedFrame.height };
    const LetterboxParams preparedLetterbox = buildLetterbox(preparedFrame.width, preparedFrame.height);
    const LetterboxParams decodeLetterbox = buildLetterbox(region.width, region.height);
    CudaStream stream = reinterpret_cast<CudaStream>(ioBuffer->copyStream);
    double uploadMs = 0.0;
    double kernelMs = 0.0;
    if (!uploadFrameToCudaBuffer(preparedFrame, stream,
                                 &ioBuffer->frameBuffer, &ioBuffer->frameMutex,
                                 &uploadMs, &cudaErrorText)
        || !launchCudaPreprocessKernelFromBuffer(preparedFrame, preparedRegion, preparedLetterbox,
                                                 ioBuffer, stream,
                                                 &ioBuffer->frameBuffer, &ioBuffer->frameMutex,
                                                 &kernelMs, &cudaErrorText)) {
        result->errorText = QStringLiteral("AI: prepared GPU preprocess failed: %1").arg(cudaErrorText);
        return false;
    }

    result->uploadMs = uploadMs;
    result->kernelMs = kernelMs;
    result->preprocessMs = elapsedMs(*stageTimer);
    stageTimer->restart();
    if (!runCudaBoundInference(ioBuffer, inputBytes, decodeLetterbox, region, passTimer, stageTimer, result)) {
        return false;
    }
    result->usedPreparedInput = true;
    result->usedDirectD3D11Source = frame.preparedDirectSource;
    result->usedGpuPreprocess = true;
    return true;
#else
    Q_UNUSED(frame);
    Q_UNUSED(region);
    Q_UNUSED(ioBuffer);
    Q_UNUSED(passTimer);
    Q_UNUSED(stageTimer);
    Q_UNUSED(result);
    return false;
#endif
}

bool AiVisionObserver::tryRunInferencePassWithPreparedGpuNv12Planes(const PendingFrame &frame, const FrameRegion &region,
                                                                    CudaIoBuffer *ioBuffer,
                                                                    const QElapsedTimer &passTimer,
                                                                    QElapsedTimer *stageTimer,
                                                                    InferencePassResult *result) const
{
#if defined(Q_OS_WIN)
    if (!result || !stageTimer
        || !frame.hasPreparedGpuNv12PlanesTexture() || !m_session || m_inputName.empty() || m_outputNames.empty()) {
        return false;
    }

    const bool fullFrameRegion = region.left == 0 && region.top == 0 && region.width == frame.width && region.height == frame.height;
    const bool centerRegion = region.left == frame.preparedCenterLeft
                              && region.top == frame.preparedCenterTop
                              && region.width == frame.preparedCenterWidth
                              && region.height == frame.preparedCenterHeight
                              && frame.gpuPreparedCenterYTexture.isValid()
                              && frame.gpuPreparedCenterUvTexture.isValid()
                              && frame.preparedCenterLineSizeY > 0
                              && frame.preparedCenterLineSizeUv > 0;
    if (!fullFrameRegion && !centerRegion) {
        return false;
    }

    const size_t inputElementCount = m_modelWidth * m_modelHeight * 3;
    const size_t inputBytes = inputElementCount * sizeof(float);
    QString cudaErrorText;
    if (!ensureCudaIoBuffer(ioBuffer, inputBytes, &cudaErrorText)) {
        result->errorText = QStringLiteral("AI: prepared NV12 plane input buffer failed: %1").arg(cudaErrorText);
        return false;
    }

    PendingFrame preparedFrame;
    preparedFrame.width = frame.preparedModelWidth;
    preparedFrame.height = frame.preparedModelHeight;
    preparedFrame.preparedFullLineSizeY = fullFrameRegion ? frame.preparedFullLineSizeY : frame.preparedCenterLineSizeY;
    preparedFrame.preparedFullLineSizeUv = fullFrameRegion ? frame.preparedFullLineSizeUv : frame.preparedCenterLineSizeUv;
    preparedFrame.gpuPreparedFullYTexture = fullFrameRegion ? frame.gpuPreparedFullYTexture : frame.gpuPreparedCenterYTexture;
    preparedFrame.gpuPreparedFullUvTexture = fullFrameRegion ? frame.gpuPreparedFullUvTexture : frame.gpuPreparedCenterUvTexture;
    preparedFrame.sequence = frame.sequence * 4 + (fullFrameRegion ? 1 : 2);

    const FrameRegion preparedRegion = { 0, 0, preparedFrame.width, preparedFrame.height };
    const LetterboxParams decodeLetterbox = buildLetterbox(region.width, region.height);
    CudaStream stream = reinterpret_cast<CudaStream>(ioBuffer->copyStream);
    double mapMs = 0.0;
    double kernelMs = 0.0;
    if (!launchCudaNv12PlaneTexturePreprocess(preparedFrame, preparedRegion,
                                             ioBuffer, stream,
                                             &ioBuffer->frameBuffer, &ioBuffer->frameMutex,
                                             &mapMs, &kernelMs, &cudaErrorText)) {
        result->errorText = QStringLiteral("AI: prepared NV12 plane preprocess failed: %1").arg(cudaErrorText);
        return false;
    }

    result->uploadMs = mapMs;
    result->kernelMs = kernelMs;
    result->preprocessMs = elapsedMs(*stageTimer);
    stageTimer->restart();
    if (!runCudaBoundInference(ioBuffer, inputBytes, decodeLetterbox, region, passTimer, stageTimer, result)) {
        return false;
    }
    result->usedPreparedInput = true;
    result->usedDirectD3D11Source = frame.preparedDirectSource;
    result->usedNv12PlanePreprocess = true;
    result->usedGpuPreprocess = true;
    return true;
#else
    Q_UNUSED(frame);
    Q_UNUSED(region);
    Q_UNUSED(ioBuffer);
    Q_UNUSED(passTimer);
    Q_UNUSED(stageTimer);
    Q_UNUSED(result);
    return false;
#endif
}

bool AiVisionObserver::tryRunInferencePassWithPreparedGpuRgbaArray(const PendingFrame &frame, const FrameRegion &region,
                                                                   CudaIoBuffer *ioBuffer,
                                                                   const QElapsedTimer &passTimer,
                                                                   QElapsedTimer *stageTimer,
                                                                   InferencePassResult *result) const
{
#if defined(Q_OS_WIN)
    if (!result || !stageTimer
        || !frame.hasPreparedGpuRgbaTexture() || !m_session || m_inputName.empty() || m_outputNames.empty()) {
        return false;
    }

    const bool fullFrameRegion = region.left == 0 && region.top == 0 && region.width == frame.width && region.height == frame.height;
    const bool centerRegion = region.left == frame.preparedCenterLeft
                              && region.top == frame.preparedCenterTop
                              && region.width == frame.preparedCenterWidth
                              && region.height == frame.preparedCenterHeight
                              && frame.gpuPreparedCenterRgbaTexture.isValid()
                              && frame.preparedCenterLineSizeRgba > 0;
    if (!fullFrameRegion && !centerRegion) {
        return false;
    }

    const size_t inputElementCount = m_modelWidth * m_modelHeight * 3;
    const size_t inputBytes = inputElementCount * sizeof(float);
    QString cudaErrorText;
    if (!ensureCudaIoBuffer(ioBuffer, inputBytes, &cudaErrorText)) {
        return false;
    }

    PendingFrame preparedFrame;
    preparedFrame.width = frame.preparedModelWidth;
    preparedFrame.height = frame.preparedModelHeight;
    preparedFrame.linesizeRgba = fullFrameRegion ? frame.preparedFullLineSizeRgba : frame.preparedCenterLineSizeRgba;
    preparedFrame.gpuRgbaTexture = fullFrameRegion ? frame.gpuPreparedFullRgbaTexture : frame.gpuPreparedCenterRgbaTexture;
    preparedFrame.sequence = frame.sequence * 4 + (fullFrameRegion ? 1 : 2);

    const FrameRegion preparedRegion = { 0, 0, preparedFrame.width, preparedFrame.height };
    const LetterboxParams preparedLetterbox = buildLetterbox(preparedFrame.width, preparedFrame.height);
    const LetterboxParams decodeLetterbox = buildLetterbox(region.width, region.height);
    CudaStream stream = reinterpret_cast<CudaStream>(ioBuffer->copyStream);
    double mapMs = 0.0;
    double kernelMs = 0.0;
    if (!launchCudaRgbaTexturePreprocess(preparedFrame, preparedRegion, preparedLetterbox,
                                         ioBuffer, stream,
                                         &ioBuffer->frameBuffer, &ioBuffer->frameMutex,
                                         &mapMs, &kernelMs, &cudaErrorText)) {
        result->errorText = QStringLiteral("AI: prepared CUDA-array preprocess failed: %1").arg(cudaErrorText);
        return false;
    }

    result->uploadMs = mapMs;
    result->kernelMs = kernelMs;
    result->preprocessMs = elapsedMs(*stageTimer);
    stageTimer->restart();
    if (!runCudaBoundInference(ioBuffer, inputBytes, decodeLetterbox, region, passTimer, stageTimer, result)) {
        return false;
    }
    result->usedPreparedInput = true;
    result->usedDirectD3D11Source = frame.preparedDirectSource;
    result->usedCudaArrayPreprocess = true;
    result->usedGpuPreprocess = true;
    return true;
#else
    Q_UNUSED(frame);
    Q_UNUSED(region);
    Q_UNUSED(ioBuffer);
    Q_UNUSED(passTimer);
    Q_UNUSED(stageTimer);
    Q_UNUSED(result);
    return false;
#endif
}

bool AiVisionObserver::tryRunInferencePassWithCudaIo(const PendingFrame &frame, const FrameRegion &region,
                                                     const InputTensorBuffer &inputBuffer,
                                                     const LetterboxParams &letterbox,
                                                     CudaIoBuffer *ioBuffer,
                                                     const QElapsedTimer &passTimer,
                                                     QElapsedTimer *stageTimer,
                                                     InferencePassResult *result) const
{
#if defined(Q_OS_WIN)
    Q_UNUSED(frame);
    if (!result || !stageTimer || !shouldUseCudaIoBinding() || !m_session || m_inputName.empty() || m_outputNames.empty()) {
        return false;
    }

    const size_t inputElementCount = m_modelWidth * m_modelHeight * 3;
    const size_t inputBytes = inputElementCount
                              * (m_inputType == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16
                                     ? sizeof(Ort::Float16_t)
                                     : sizeof(float));
    const void *hostInput = nullptr;
    if (m_inputType == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
        if (inputBuffer.fp16.size() != inputElementCount) {
            return false;
        }
        hostInput = inputBuffer.fp16.data();
    } else {
        if (inputBuffer.fp32.size() != inputElementCount) {
            return false;
        }
        hostInput = inputBuffer.fp32.data();
    }

    QString cudaErrorText;
    if (!ensureCudaIoBuffer(ioBuffer, inputBytes, &cudaErrorText)) {
        m_cudaIoBindingDisabled.store(true);
        return false;
    }

    CudaRuntimeApi &api = cudaRuntimeApi();
    QString cudaLoadError;
    if (!api.ensureLoaded(&cudaLoadError)) {
        m_cudaIoBindingDisabled.store(true);
        return false;
    }

    CudaStream stream = reinterpret_cast<CudaStream>(ioBuffer->copyStream);
    CudaError cudaError = api.cudaMemcpyAsync(ioBuffer->inputDevice, hostInput, inputBytes,
                                             kCudaMemcpyHostToDevice, stream);
    if (cudaError == kCudaSuccess) {
        cudaError = api.cudaStreamSynchronize(stream);
    }
    if (cudaError != kCudaSuccess) {
        m_cudaIoBindingDisabled.store(true);
        return false;
    }
    return runCudaBoundInference(ioBuffer, inputBytes, letterbox, region, passTimer, stageTimer, result);
#else
    Q_UNUSED(frame);
    Q_UNUSED(region);
    Q_UNUSED(inputBuffer);
    Q_UNUSED(letterbox);
    Q_UNUSED(ioBuffer);
    Q_UNUSED(passTimer);
    Q_UNUSED(stageTimer);
    Q_UNUSED(result);
    return false;
#endif
}

AiVisionObserver::InferencePassResult AiVisionObserver::runInferencePass(const PendingFrame &frame, const FrameRegion &region) const
{
    InferencePassResult result;
    if (!m_session || !region.isValid()) {
        result.errorText = QStringLiteral("AI: invalid inference region");
        return result;
    }

    QElapsedTimer passTimer;
    QElapsedTimer stageTimer;
    passTimer.start();
    stageTimer.start();

    const bool fullFrameRegion = region.left == 0 && region.top == 0 && region.width == frame.width && region.height == frame.height;
    CudaIoBuffer &cudaIoBuffer = fullFrameRegion ? m_fullCudaIoBuffer : m_centerCudaIoBuffer;
    if (frame.hasPreparedGpuNv12PlanesTexture()) {
        if (tryRunInferencePassWithPreparedGpuNv12Planes(frame, region, &cudaIoBuffer, passTimer, &stageTimer, &result)) {
            return result;
        }
        if (result.errorText.isEmpty()) {
            result.errorText = QStringLiteral("AI: prepared NV12 plane texture preprocess path unavailable");
        }
        return result;
    }
    if (frame.hasPreparedGpuRgbaTexture()) {
        static const bool useCudaArrayPreparedInput =
            qEnvironmentVariableIntValue("QTSCRCPY_AI_CUDA_ARRAY_PREPROCESS") > 0;
        if (useCudaArrayPreparedInput) {
            if (tryRunInferencePassWithPreparedGpuRgbaArray(frame, region, &cudaIoBuffer, passTimer, &stageTimer, &result)) {
                return result;
            }
            if (result.errorText.isEmpty()) {
                result.errorText = QStringLiteral("AI: prepared CUDA-array texture preprocess path unavailable");
            }
            return result;
        }
        if (tryRunInferencePassWithPreparedGpuRgba(frame, region, &cudaIoBuffer, passTimer, &stageTimer, &result)) {
            return result;
        }
        if (result.errorText.isEmpty()) {
            result.errorText = QStringLiteral("AI: prepared GPU texture preprocess path unavailable");
        }
        return result;
    }
    if (tryRunInferencePassWithCudaGpuPreprocess(frame, region, &cudaIoBuffer, passTimer, &stageTimer, &result)) {
        return result;
    }
    if (frame.hasGpuRgbaTexture() || frame.hasGpuNv12Texture()) {
        if (result.errorText.isEmpty()) {
            result.errorText = QStringLiteral("AI: gpu texture preprocess path unavailable");
        }
        return result;
    }
    stageTimer.restart();

    LetterboxParams letterbox;
    InputTensorBuffer &inputBuffer = fullFrameRegion ? m_fullInputBuffer : m_centerInputBuffer;
    prepareInputTensor(frame, region, &inputBuffer, &letterbox);
    result.preprocessMs = elapsedMs(stageTimer);
    stageTimer.restart();

    if (tryRunInferencePassWithCudaIo(frame, region, inputBuffer, letterbox,
                                      &cudaIoBuffer, passTimer, &stageTimer, &result)) {
        return result;
    }
    stageTimer.restart();

    const std::array<int64_t, 4> inputShape = {
        1,
        3,
        static_cast<int64_t>(m_modelHeight),
        static_cast<int64_t>(m_modelWidth),
    };

    Ort::MemoryInfo memoryInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    Ort::Value inputTensor(nullptr);
    if (m_inputType == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
        inputTensor = Ort::Value::CreateTensor<Ort::Float16_t>(
            memoryInfo, inputBuffer.fp16.data(), inputBuffer.fp16.size(), inputShape.data(), inputShape.size());
    } else {
        inputTensor = Ort::Value::CreateTensor<float>(
            memoryInfo, inputBuffer.fp32.data(), inputBuffer.fp32.size(), inputShape.data(), inputShape.size());
    }
    result.tensorMs = elapsedMs(stageTimer);
    stageTimer.restart();

    const char *inputNames[] = { m_inputName.c_str() };
    std::vector<Ort::Value> outputs = m_session->Run(
        Ort::RunOptions{nullptr},
        inputNames,
        &inputTensor,
        1,
        m_outputNames.data(),
        m_outputNames.size());
    result.runMs = elapsedMs(stageTimer);
    stageTimer.restart();

    if (outputs.empty()) {
        result.errorText = QStringLiteral("AI: model returned no tensor output");
        return result;
    }

    size_t selectedOutputIndex = 0;
    size_t selectedValueCount = 0;
    ONNXTensorElementDataType selectedElementType = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
    bool foundCandidateOutput = false;
    for (size_t index = 0; index < outputs.size(); ++index) {
        if (!outputs[index].IsTensor()) {
            continue;
        }

        const auto candidateInfo = outputs[index].GetTensorTypeAndShapeInfo();
        const std::vector<int64_t> candidateShape = candidateInfo.GetShape();
        const size_t candidateValueCount = candidateInfo.GetElementCount();
        if (candidateShape.size() != 2 && candidateShape.size() != 3) {
            continue;
        }

        int64_t featureCount = 0;
        int64_t candidateCount = 0;
        if (candidateShape.size() == 3 && candidateShape[0] == 1) {
            const int64_t dimA = candidateShape[1];
            const int64_t dimB = candidateShape[2];
            const bool channelsFirst = (dimA <= 512 && dimB > dimA) || !(dimB <= 512 && dimA > dimB);
            featureCount = channelsFirst ? dimA : dimB;
            candidateCount = channelsFirst ? dimB : dimA;
        } else if (candidateShape.size() == 2) {
            featureCount = candidateShape[1];
            candidateCount = candidateShape[0];
        }

        if (featureCount < 5 || candidateCount <= 0) {
            continue;
        }

        selectedOutputIndex = index;
        result.outputShape = candidateShape;
        selectedValueCount = candidateValueCount;
        selectedElementType = candidateInfo.GetElementType();
        foundCandidateOutput = true;
        break;
    }

    if (!foundCandidateOutput) {
        if (!outputs.front().IsTensor()) {
            result.errorText = QStringLiteral("AI: first output is not a tensor");
            return result;
        }
        const auto fallbackInfo = outputs.front().GetTensorTypeAndShapeInfo();
        result.outputShape = fallbackInfo.GetShape();
        selectedValueCount = fallbackInfo.GetElementCount();
        selectedElementType = fallbackInfo.GetElementType();
    }

    Ort::Value &outputTensor = outputs[selectedOutputIndex];
    const float *decodeValues = nullptr;
    std::vector<float> outputFloatBuffer;
    size_t decodeValueCount = selectedValueCount;
    switch (selectedElementType) {
    case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT: {
        decodeValues = outputTensor.GetTensorData<float>();
        break;
    }
    case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16: {
        const Ort::Float16_t *tensorData = outputTensor.GetTensorData<Ort::Float16_t>();
        outputFloatBuffer.resize(selectedValueCount);
        for (size_t index = 0; index < selectedValueCount; ++index) {
            outputFloatBuffer[index] = static_cast<float>(tensorData[index]);
        }
        decodeValues = outputFloatBuffer.data();
        break;
    }
    default:
        result.errorText = QStringLiteral("AI: unsupported output tensor type");
        return result;
    }
    result.outputMs = elapsedMs(stageTimer);
    stageTimer.restart();

    PendingFrame viewFrame;
    viewFrame.width = region.width;
    viewFrame.height = region.height;
    result.decode = decodeDetections(decodeValues, decodeValueCount, result.outputShape, viewFrame, letterbox);
    result.decodeMs = elapsedMs(stageTimer);
    result.totalMs = elapsedMs(passTimer);
    return result;
}

AiVisionObserver::LetterboxParams AiVisionObserver::buildLetterbox(int srcWidth, int srcHeight) const
{
    LetterboxParams params;
    if (srcWidth <= 0 || srcHeight <= 0 || m_modelWidth == 0 || m_modelHeight == 0) {
        return params;
    }

    const float scaleX = static_cast<float>(m_modelWidth) / static_cast<float>(srcWidth);
    const float scaleY = static_cast<float>(m_modelHeight) / static_cast<float>(srcHeight);
    params.scale = std::min(scaleX, scaleY);
    params.resizedWidth = std::max(1, static_cast<int>(std::round(srcWidth * params.scale)));
    params.resizedHeight = std::max(1, static_cast<int>(std::round(srcHeight * params.scale)));
    params.padX = static_cast<float>(static_cast<int>(m_modelWidth) - params.resizedWidth) * 0.5f;
    params.padY = static_cast<float>(static_cast<int>(m_modelHeight) - params.resizedHeight) * 0.5f;
    return params;
}

AiVisionObserver::FrameRegion AiVisionObserver::buildCenterCropRegion(const PendingFrame &frame) const
{
    FrameRegion region;
    if (frame.width <= 0 || frame.height <= 0) {
        return region;
    }

    const float cropScale = (m_modelWidth <= 320 || m_modelHeight <= 320) ? 0.48f : 0.55f;
    region.width = std::max(1, static_cast<int>(std::round(frame.width * cropScale)));
    region.height = std::max(1, static_cast<int>(std::round(frame.height * cropScale)));
    region.left = std::max(0, (frame.width - region.width) / 2);
    region.top = std::max(0, (frame.height - region.height) / 2);
    region.width = std::min(region.width, frame.width - region.left);
    region.height = std::min(region.height, frame.height - region.top);
    return region;
}

bool AiVisionObserver::shouldRunCenterCropPass(const PendingFrame &frame, const DecodeResult &primaryDecode) const
{
    Q_UNUSED(primaryDecode);
    if (!m_centerCropAssistEnabled || frame.width <= 0 || frame.height <= 0) {
        return false;
    }
    if (frame.width < static_cast<int>(m_modelWidth) * 2 || frame.height < static_cast<int>(m_modelHeight) * 2) {
        return false;
    }
    return true;
}

const AiVisionObserver::PreprocessMap &AiVisionObserver::preprocessMapFor(const PendingFrame &frame,
                                                                           const FrameRegion &region,
                                                                           const LetterboxParams &letterbox) const
{
    PreprocessMap &map = (region.left == 0 && region.top == 0 && region.width == frame.width && region.height == frame.height)
                             ? m_fullPreprocessMap
                             : m_centerPreprocessMap;
    const int padLeft = static_cast<int>(std::round(letterbox.padX));
    const int padTop = static_cast<int>(std::round(letterbox.padY));
    const bool cacheHit = map.valid
                          && map.frameWidth == frame.width
                          && map.frameHeight == frame.height
                          && map.modelWidth == m_modelWidth
                          && map.modelHeight == m_modelHeight
                          && map.region.left == region.left
                          && map.region.top == region.top
                          && map.region.width == region.width
                          && map.region.height == region.height
                          && map.resizedWidth == letterbox.resizedWidth
                          && map.resizedHeight == letterbox.resizedHeight
                          && map.padLeft == padLeft
                          && map.padTop == padTop;
    if (cacheHit) {
        return map;
    }

    map.frameWidth = frame.width;
    map.frameHeight = frame.height;
    map.modelWidth = m_modelWidth;
    map.modelHeight = m_modelHeight;
    map.region = region;
    map.resizedWidth = letterbox.resizedWidth;
    map.resizedHeight = letterbox.resizedHeight;
    map.padLeft = padLeft;
    map.padTop = padTop;
    map.srcX.resize(static_cast<size_t>(letterbox.resizedWidth));
    map.uvX.resize(static_cast<size_t>(letterbox.resizedWidth));
    map.srcY.resize(static_cast<size_t>(letterbox.resizedHeight));
    map.uvY.resize(static_cast<size_t>(letterbox.resizedHeight));

    for (int dstX = 0; dstX < letterbox.resizedWidth; ++dstX) {
        const int croppedSrcX = std::min(region.width - 1, std::max(0, static_cast<int>(dstX / letterbox.scale)));
        const int srcX = std::min(frame.width - 1, region.left + croppedSrcX);
        map.srcX[static_cast<size_t>(dstX)] = srcX;
        map.uvX[static_cast<size_t>(dstX)] = srcX / 2;
    }
    for (int dstY = 0; dstY < letterbox.resizedHeight; ++dstY) {
        const int croppedSrcY = std::min(region.height - 1, std::max(0, static_cast<int>(dstY / letterbox.scale)));
        const int srcY = std::min(frame.height - 1, region.top + croppedSrcY);
        map.srcY[static_cast<size_t>(dstY)] = srcY;
        map.uvY[static_cast<size_t>(dstY)] = srcY / 2;
    }
    map.valid = true;
    return map;
}

void AiVisionObserver::prepareInputTensor(const PendingFrame &frame, const FrameRegion &region,
                                          InputTensorBuffer *inputBuffer,
                                          LetterboxParams *letterbox) const
{
    if (!inputBuffer || !letterbox || !region.isValid()) {
        return;
    }

    *letterbox = buildLetterbox(region.width, region.height);
    const PreprocessMap &map = preprocessMapFor(frame, region, *letterbox);

    const size_t planeSize = m_modelWidth * m_modelHeight;
    const size_t tensorSize = planeSize * 3;
    const bool paddingStillValid = inputBuffer->paddingReady
                                   && inputBuffer->inputType == m_inputType
                                   && inputBuffer->tensorSize == tensorSize
                                   && inputBuffer->padLeft == map.padLeft
                                   && inputBuffer->padTop == map.padTop
                                   && inputBuffer->resizedWidth == map.resizedWidth
                                   && inputBuffer->resizedHeight == map.resizedHeight;
    if (m_inputType == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
        inputBuffer->fp16.resize(tensorSize);
        if (!paddingStillValid) {
            std::fill(inputBuffer->fp16.begin(), inputBuffer->fp16.end(), Ort::Float16_t(kInputFillValue));
            fillLetterboxPadding(inputBuffer->fp16.data(), m_modelWidth, m_modelHeight, map.padLeft, map.padTop,
                                 map.resizedWidth, map.resizedHeight, Ort::Float16_t(kInputFillValue));
        }
        inputBuffer->fp32.clear();
    } else {
        inputBuffer->fp32.resize(tensorSize);
        if (!paddingStillValid) {
            std::fill(inputBuffer->fp32.begin(), inputBuffer->fp32.end(), kInputFillValue);
            fillLetterboxPadding(inputBuffer->fp32.data(), m_modelWidth, m_modelHeight, map.padLeft, map.padTop,
                                 map.resizedWidth, map.resizedHeight, kInputFillValue);
        }
        inputBuffer->fp16.clear();
    }
    inputBuffer->inputType = m_inputType;
    inputBuffer->tensorSize = tensorSize;
    inputBuffer->padLeft = map.padLeft;
    inputBuffer->padTop = map.padTop;
    inputBuffer->resizedWidth = map.resizedWidth;
    inputBuffer->resizedHeight = map.resizedHeight;
    inputBuffer->paddingReady = true;

    const YuvLookupTables &tables = yuvLookupTables();
    if (m_inputType == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
        Ort::Float16_t *rPlane = inputBuffer->fp16.data();
        Ort::Float16_t *gPlane = rPlane + planeSize;
        Ort::Float16_t *bPlane = gPlane + planeSize;
        for (int dstY = 0; dstY < map.resizedHeight; ++dstY) {
            const int srcY = map.srcY[static_cast<size_t>(dstY)];
            const int uvY = map.uvY[static_cast<size_t>(dstY)];
            const int modelY = std::min(static_cast<int>(m_modelHeight) - 1, std::max(0, map.padTop + dstY));
            const size_t modelRow = static_cast<size_t>(modelY) * m_modelWidth;
            const char *yRow = frame.planeY.constData() + srcY * frame.linesizeY;
            const char *uRow = frame.planeU.constData() + uvY * frame.linesizeU;
            const char *vRow = frame.planeV.constData() + uvY * frame.linesizeV;
            for (int dstX = 0; dstX < map.resizedWidth; ++dstX) {
                const int srcX = map.srcX[static_cast<size_t>(dstX)];
                const int uvX = map.uvX[static_cast<size_t>(dstX)];
                const int yValue = static_cast<unsigned char>(yRow[srcX]);
                const int uValue = static_cast<unsigned char>(uRow[uvX]);
                const int vValue = static_cast<unsigned char>(vRow[uvX]);
                const int yTerm = tables.y[yValue];
                const size_t index = modelRow + static_cast<size_t>(
                                                   std::min(static_cast<int>(m_modelWidth) - 1, std::max(0, map.padLeft + dstX)));

                rPlane[index] = Ort::Float16_t(tables.normalized[clampByte((yTerm + tables.rv[vValue]) >> 8)]);
                gPlane[index] = Ort::Float16_t(tables.normalized[clampByte((yTerm + tables.gu[uValue] + tables.gv[vValue]) >> 8)]);
                bPlane[index] = Ort::Float16_t(tables.normalized[clampByte((yTerm + tables.bu[uValue]) >> 8)]);
            }
        }
        return;
    }

    float *rPlane = inputBuffer->fp32.data();
    float *gPlane = rPlane + planeSize;
    float *bPlane = gPlane + planeSize;
    for (int dstY = 0; dstY < map.resizedHeight; ++dstY) {
        const int srcY = map.srcY[static_cast<size_t>(dstY)];
        const int uvY = map.uvY[static_cast<size_t>(dstY)];
        const int modelY = std::min(static_cast<int>(m_modelHeight) - 1, std::max(0, map.padTop + dstY));
        const size_t modelRow = static_cast<size_t>(modelY) * m_modelWidth;
        const char *yRow = frame.planeY.constData() + srcY * frame.linesizeY;
        const char *uRow = frame.planeU.constData() + uvY * frame.linesizeU;
        const char *vRow = frame.planeV.constData() + uvY * frame.linesizeV;
        for (int dstX = 0; dstX < map.resizedWidth; ++dstX) {
            const int srcX = map.srcX[static_cast<size_t>(dstX)];
            const int uvX = map.uvX[static_cast<size_t>(dstX)];

            const int yValue = static_cast<unsigned char>(yRow[srcX]);
            const int uValue = static_cast<unsigned char>(uRow[uvX]);
            const int vValue = static_cast<unsigned char>(vRow[uvX]);

            const int yTerm = tables.y[yValue];

            const size_t index = modelRow + static_cast<size_t>(
                                               std::min(static_cast<int>(m_modelWidth) - 1, std::max(0, map.padLeft + dstX)));
            rPlane[index] = tables.normalized[clampByte((yTerm + tables.rv[vValue]) >> 8)];
            gPlane[index] = tables.normalized[clampByte((yTerm + tables.gu[uValue] + tables.gv[vValue]) >> 8)];
            bPlane[index] = tables.normalized[clampByte((yTerm + tables.bu[uValue]) >> 8)];
        }
    }
}

AiVisionObserver::DecodeResult AiVisionObserver::decodeDetections(const float *data, size_t valueCount,
                                                                  const std::vector<int64_t> &shape,
                                                                  const PendingFrame &frame,
                                                                  const LetterboxParams &letterbox) const
{
    if (!data || frame.width <= 0 || frame.height <= 0) {
        return DecodeResult();
    }

    int64_t candidateCount = 0;
    int64_t featureCount = 0;
    bool channelsFirst = false;

    if (shape.size() == 3 && shape[0] == 1) {
        const int64_t dimA = shape[1];
        const int64_t dimB = shape[2];
        channelsFirst = (dimA <= 512 && dimB > dimA) || !(dimB <= 512 && dimA > dimB);
        featureCount = channelsFirst ? dimA : dimB;
        candidateCount = channelsFirst ? dimB : dimA;
    } else if (shape.size() == 2) {
        candidateCount = shape[0];
        featureCount = shape[1];
        channelsFirst = false;
    } else {
        return DecodeResult();
    }

    if (featureCount < 5 || candidateCount <= 0) {
        return DecodeResult();
    }

    if (featureCount <= 7) {
        const DecodeResult nmsDecoded = decodeDetectionsNms(data, valueCount, candidateCount, featureCount,
                                                            channelsFirst, frame, letterbox);
        const DecodeResult rawDecoded = decodeDetectionsRawYolo(data, valueCount, candidateCount, featureCount,
                                                                channelsFirst, frame, letterbox);
        const bool preferNms =
            (nmsDecoded.detections.size() > rawDecoded.detections.size())
            || (nmsDecoded.detections.size() == rawDecoded.detections.size()
                && ((!qFuzzyCompare(nmsDecoded.peakConfidence + 1.0f, rawDecoded.peakConfidence + 1.0f)
                     && nmsDecoded.peakConfidence > rawDecoded.peakConfidence)
                    || (qFuzzyCompare(nmsDecoded.peakConfidence + 1.0f, rawDecoded.peakConfidence + 1.0f)
                        && (nmsDecoded.classCount > rawDecoded.classCount
                            || (nmsDecoded.classCount == rawDecoded.classCount
                                && nmsDecoded.decoderName < rawDecoded.decoderName)))));
        return preferNms ? nmsDecoded : rawDecoded;
    }

    return decodeDetectionsRawYolo(data, valueCount, candidateCount, featureCount, channelsFirst, frame, letterbox);
}

AiVisionObserver::DecodeResult AiVisionObserver::decodeDetectionsRawYolo(const float *data, size_t valueCount,
                                                                         int64_t candidateCount, int64_t featureCount,
                                                                         bool channelsFirst, const PendingFrame &frame,
                                                                         const LetterboxParams &letterbox) const
{
    DecodeResult result;
    result.decoderName = QStringLiteral("raw");
    const auto valueAt = [&](int64_t candidateIndex, int64_t featureIndex) -> float {
        const size_t offset = channelsFirst
                                  ? static_cast<size_t>(featureIndex * candidateCount + candidateIndex)
                                  : static_cast<size_t>(candidateIndex * featureCount + featureIndex);
        return offset < valueCount ? data[offset] : 0.0f;
    };

    const bool hasObjectness = (featureCount == 6 || featureCount == 10 || featureCount == 85);
    const int classCount = static_cast<int>(featureCount - (hasObjectness ? 5 : 4));
    result.classCount = classCount;
    if (classCount <= 0) {
        return result;
    }

    std::vector<RawDetection> candidates;
    candidates.reserve(static_cast<size_t>(candidateCount));

    for (int64_t index = 0; index < candidateCount; ++index) {
        const float cx = valueAt(index, 0);
        const float cy = valueAt(index, 1);
        const float w = valueAt(index, 2);
        const float h = valueAt(index, 3);

        float objectness = 1.0f;
        int classStart = 4;
        if (hasObjectness) {
            objectness = normalizeScore(valueAt(index, 4));
            classStart = 5;
        }

        int bestClassId = -1;
        float bestClassScore = 0.0f;
        for (int classOffset = 0; classOffset < classCount; ++classOffset) {
            const float classScore = normalizeScore(valueAt(index, classStart + classOffset));
            if (classScore > bestClassScore) {
                bestClassScore = classScore;
                bestClassId = classOffset;
            }
        }

        const float confidence = clamp01(objectness * bestClassScore);
        if (confidence > result.peakConfidence) {
            result.peakConfidence = confidence;
            result.peakClassId = bestClassId;
        }
        if (confidence < m_settings.confidenceThreshold || bestClassId < 0) {
            continue;
        }

        float scaledCx = cx;
        float scaledCy = cy;
        float scaledW = w;
        float scaledH = h;
        const float coordMax = std::max(std::max(std::fabs(cx), std::fabs(cy)),
                                        std::max(std::fabs(w), std::fabs(h)));
        if (coordMax <= 2.0f) {
            scaledCx *= static_cast<float>(m_modelWidth);
            scaledCy *= static_cast<float>(m_modelHeight);
            scaledW *= static_cast<float>(m_modelWidth);
            scaledH *= static_cast<float>(m_modelHeight);
        }

        float x0 = (scaledCx - scaledW * 0.5f - letterbox.padX) / letterbox.scale;
        float y0 = (scaledCy - scaledH * 0.5f - letterbox.padY) / letterbox.scale;
        float x1 = (scaledCx + scaledW * 0.5f - letterbox.padX) / letterbox.scale;
        float y1 = (scaledCy + scaledH * 0.5f - letterbox.padY) / letterbox.scale;
        x0 = std::max(0.0f, std::min(static_cast<float>(frame.width), x0));
        y0 = std::max(0.0f, std::min(static_cast<float>(frame.height), y0));
        x1 = std::max(0.0f, std::min(static_cast<float>(frame.width), x1));
        y1 = std::max(0.0f, std::min(static_cast<float>(frame.height), y1));
        if (x1 <= x0 || y1 <= y0) {
            continue;
        }

        RawDetection detection;
        detection.normalizedRect = QRectF(x0 / frame.width, y0 / frame.height,
                                          (x1 - x0) / frame.width, (y1 - y0) / frame.height);
        detection.confidence = confidence;
        detection.classId = bestClassId;
        candidates.push_back(detection);
    }

    std::sort(candidates.begin(), candidates.end(), [](const RawDetection &lhs, const RawDetection &rhs) {
        return lhs.confidence > rhs.confidence;
    });

    result.detections.reserve(std::min<size_t>(candidates.size(), 30));
    for (const RawDetection &candidate : candidates) {
        bool suppressed = false;
        for (const AiDetectionOverlayItem &kept : result.detections) {
            if (kept.classId == candidate.classId && iou(kept.normalizedRect, candidate.normalizedRect) > 0.45f) {
                suppressed = true;
                break;
            }
        }
        if (suppressed) {
            continue;
        }

        AiDetectionOverlayItem overlayItem;
        overlayItem.normalizedRect = candidate.normalizedRect;
        overlayItem.confidence = candidate.confidence;
        overlayItem.classId = candidate.classId;
        overlayItem.label = classLabel(candidate.classId, classCount);
        overlayItem.highlighted = result.detections.isEmpty();
        result.detections.push_back(overlayItem);
        if (result.detections.size() >= 30) {
            break;
        }
    }

    return result;
}

AiVisionObserver::DecodeResult AiVisionObserver::decodeDetectionsNms(const float *data, size_t valueCount,
                                                                     int64_t candidateCount, int64_t featureCount,
                                                                     bool channelsFirst, const PendingFrame &frame,
                                                                     const LetterboxParams &letterbox) const
{
    DecodeResult emptyResult;
    emptyResult.decoderName = QStringLiteral("nms");
    if (featureCount < 6) {
        return emptyResult;
    }

    const auto valueAt = [&](int64_t candidateIndex, int64_t featureIndex) -> float {
        const size_t offset = channelsFirst
                                  ? static_cast<size_t>(featureIndex * candidateCount + candidateIndex)
                                  : static_cast<size_t>(candidateIndex * featureCount + featureIndex);
        return offset < valueCount ? data[offset] : 0.0f;
    };

    const auto buildResultFromCandidates =
        [&](const std::vector<RawDetection> &inputCandidates, int classCount,
            float peakConfidence, int peakClassId, const QString &decoderName) -> DecodeResult {
            DecodeResult result;
            result.decoderName = decoderName;
            result.classCount = classCount;
            result.peakConfidence = peakConfidence;
            result.peakClassId = peakClassId;

            std::vector<RawDetection> candidates = inputCandidates;
            std::sort(candidates.begin(), candidates.end(), [](const RawDetection &lhs, const RawDetection &rhs) {
                return lhs.confidence > rhs.confidence;
            });

            result.detections.reserve(std::min<size_t>(candidates.size(), 30));
            for (const RawDetection &candidate : candidates) {
                bool suppressed = false;
                for (const AiDetectionOverlayItem &kept : result.detections) {
                    if (kept.classId == candidate.classId && iou(kept.normalizedRect, candidate.normalizedRect) > 0.45f) {
                        suppressed = true;
                        break;
                    }
                }
                if (suppressed) {
                    continue;
                }

                AiDetectionOverlayItem overlayItem;
                overlayItem.normalizedRect = candidate.normalizedRect;
                overlayItem.confidence = candidate.confidence;
                overlayItem.classId = candidate.classId;
                overlayItem.label = classLabel(candidate.classId,
                                               classCount > 0 ? classCount : (candidate.classId >= 0 && candidate.classId < 5 ? 5 : 80));
                overlayItem.highlighted = result.detections.isEmpty();
                result.detections.push_back(overlayItem);
                if (result.detections.size() >= 30) {
                    break;
                }
            }

            return result;
        };

    const auto tryAppendCandidate =
        [&](std::vector<RawDetection> *target, float p0, float p1, float p2, float p3,
            bool centerSize, float confidence, int classId) {
            if (!target || confidence < m_settings.confidenceThreshold || classId < 0) {
                return;
            }

            float x0 = 0.0f;
            float y0 = 0.0f;
            float x1 = 0.0f;
            float y1 = 0.0f;

            const float coordMax = std::max(std::max(std::fabs(p0), std::fabs(p1)),
                                            std::max(std::fabs(p2), std::fabs(p3)));
            if (centerSize) {
                float cx = p0;
                float cy = p1;
                float w = p2;
                float h = p3;
                if (coordMax <= 1.5f) {
                    cx *= frame.width;
                    cy *= frame.height;
                    w *= frame.width;
                    h *= frame.height;
                } else if (coordMax <= static_cast<float>(std::max(m_modelWidth, m_modelHeight)) * 1.5f
                           && letterbox.scale > 0.0f) {
                    cx = (cx - letterbox.padX) / letterbox.scale;
                    cy = (cy - letterbox.padY) / letterbox.scale;
                    w /= letterbox.scale;
                    h /= letterbox.scale;
                }
                x0 = cx - w * 0.5f;
                y0 = cy - h * 0.5f;
                x1 = cx + w * 0.5f;
                y1 = cy + h * 0.5f;
            } else {
                x0 = p0;
                y0 = p1;
                x1 = p2;
                y1 = p3;
                if (coordMax <= 1.5f) {
                    x0 *= frame.width;
                    x1 *= frame.width;
                    y0 *= frame.height;
                    y1 *= frame.height;
                } else if (coordMax <= static_cast<float>(std::max(m_modelWidth, m_modelHeight)) * 1.5f
                           && letterbox.scale > 0.0f) {
                    x0 = (x0 - letterbox.padX) / letterbox.scale;
                    x1 = (x1 - letterbox.padX) / letterbox.scale;
                    y0 = (y0 - letterbox.padY) / letterbox.scale;
                    y1 = (y1 - letterbox.padY) / letterbox.scale;
                }
            }

            x0 = std::max(0.0f, std::min(static_cast<float>(frame.width), x0));
            y0 = std::max(0.0f, std::min(static_cast<float>(frame.height), y0));
            x1 = std::max(0.0f, std::min(static_cast<float>(frame.width), x1));
            y1 = std::max(0.0f, std::min(static_cast<float>(frame.height), y1));
            if (x1 <= x0 || y1 <= y0) {
                return;
            }

            RawDetection detection;
            detection.normalizedRect = QRectF(x0 / frame.width, y0 / frame.height,
                                              (x1 - x0) / frame.width, (y1 - y0) / frame.height);
            detection.confidence = clamp01(confidence);
            detection.classId = classId;
            target->push_back(detection);
        };

    float peakConfidence = 0.0f;
    int peakClassId = -1;
    int classCount = 0;
    std::vector<RawDetection> xyxyCandidates;
    std::vector<RawDetection> xywhCandidates;
    xyxyCandidates.reserve(static_cast<size_t>(candidateCount));
    xywhCandidates.reserve(static_cast<size_t>(candidateCount));

    for (int64_t index = 0; index < candidateCount; ++index) {
        float p0 = 0.0f;
        float p1 = 0.0f;
        float p2 = 0.0f;
        float p3 = 0.0f;
        float confidence = 0.0f;
        int classId = -1;

        if (featureCount == 6) {
            p0 = valueAt(index, 0);
            p1 = valueAt(index, 1);
            p2 = valueAt(index, 2);
            p3 = valueAt(index, 3);
            confidence = normalizeScore(valueAt(index, 4));
            classId = static_cast<int>(std::round(valueAt(index, 5)));
        } else {
            classId = static_cast<int>(std::round(valueAt(index, 1)));
            confidence = normalizeScore(valueAt(index, 2));
            p0 = valueAt(index, 3);
            p1 = valueAt(index, 4);
            p2 = valueAt(index, 5);
            p3 = valueAt(index, 6);
        }

        classCount = std::max(classCount, classId + 1);
        if (confidence > peakConfidence) {
            peakConfidence = confidence;
            peakClassId = classId;
        }

        tryAppendCandidate(&xyxyCandidates, p0, p1, p2, p3, false, confidence, classId);
        if (featureCount == 6) {
            tryAppendCandidate(&xywhCandidates, p0, p1, p2, p3, true, confidence, classId);
        }
    }

    const DecodeResult xyxyResult = buildResultFromCandidates(xyxyCandidates, classCount, peakConfidence, peakClassId,
                                                              QStringLiteral("nms-xyxy"));
    if (featureCount != 6) {
        return xyxyResult;
    }

    const DecodeResult xywhResult = buildResultFromCandidates(xywhCandidates, classCount, peakConfidence, peakClassId,
                                                              QStringLiteral("nms-xywh"));
    const bool preferXywh =
        (xywhResult.detections.size() > xyxyResult.detections.size())
        || (xywhResult.detections.size() == xyxyResult.detections.size()
            && ((!qFuzzyCompare(xywhResult.peakConfidence + 1.0f, xyxyResult.peakConfidence + 1.0f)
                 && xywhResult.peakConfidence > xyxyResult.peakConfidence)
                || (qFuzzyCompare(xywhResult.peakConfidence + 1.0f, xyxyResult.peakConfidence + 1.0f)
                    && xywhResult.decoderName < xyxyResult.decoderName)));
    return preferXywh ? xywhResult : xyxyResult;
}

QVector<AiDetectionOverlayItem> AiVisionObserver::remapDetectionsToFullFrame(const QVector<AiDetectionOverlayItem> &detections,
                                                                              const FrameRegion &region,
                                                                              const QSize &fullFrameSize) const
{
    QVector<AiDetectionOverlayItem> remapped;
    if (!region.isValid() || !fullFrameSize.isValid()) {
        return remapped;
    }

    remapped.reserve(detections.size());
    for (AiDetectionOverlayItem detection : detections) {
        const QRectF rect = detection.normalizedRect.normalized();
        const float x0 = static_cast<float>(region.left) + static_cast<float>(rect.left() * region.width);
        const float y0 = static_cast<float>(region.top) + static_cast<float>(rect.top() * region.height);
        const float x1 = static_cast<float>(region.left) + static_cast<float>(rect.right() * region.width);
        const float y1 = static_cast<float>(region.top) + static_cast<float>(rect.bottom() * region.height);
        const float clampedX0 = std::max(0.0f, std::min(static_cast<float>(fullFrameSize.width()), x0));
        const float clampedY0 = std::max(0.0f, std::min(static_cast<float>(fullFrameSize.height()), y0));
        const float clampedX1 = std::max(0.0f, std::min(static_cast<float>(fullFrameSize.width()), x1));
        const float clampedY1 = std::max(0.0f, std::min(static_cast<float>(fullFrameSize.height()), y1));
        if (clampedX1 <= clampedX0 || clampedY1 <= clampedY0) {
            continue;
        }

        detection.normalizedRect = QRectF(clampedX0 / fullFrameSize.width(),
                                          clampedY0 / fullFrameSize.height(),
                                          (clampedX1 - clampedX0) / fullFrameSize.width(),
                                          (clampedY1 - clampedY0) / fullFrameSize.height());
        detection.zoomedPass = true;
        detection.highlighted = false;
        remapped.push_back(detection);
    }

    return remapped;
}

QVector<AiDetectionOverlayItem> AiVisionObserver::mergeDetections(const QVector<AiDetectionOverlayItem> &primary,
                                                                  const QVector<AiDetectionOverlayItem> &secondary) const
{
    QVector<AiDetectionOverlayItem> combined = primary;
    for (const AiDetectionOverlayItem &candidate : secondary) {
        int bestMatchIndex = -1;
        float bestMatchIou = 0.0f;
        for (int index = 0; index < combined.size(); ++index) {
            if (combined[index].classId != candidate.classId) {
                continue;
            }
            const float overlap = iou(combined[index].normalizedRect, candidate.normalizedRect);
            if (overlap > 0.35f && overlap > bestMatchIou) {
                bestMatchIndex = index;
                bestMatchIou = overlap;
            }
        }

        if (bestMatchIndex >= 0) {
            if (candidate.confidence > combined[bestMatchIndex].confidence) {
                combined[bestMatchIndex] = candidate;
            }
            continue;
        }

        combined.push_back(candidate);
    }

    std::sort(combined.begin(), combined.end(), [](const AiDetectionOverlayItem &lhs, const AiDetectionOverlayItem &rhs) {
        return lhs.confidence > rhs.confidence;
    });
    if (combined.size() > 40) {
        combined.resize(40);
    }
    return combined;
}

QVector<AiDetectionOverlayItem> AiVisionObserver::postFilterDetections(const QVector<AiDetectionOverlayItem> &detections)
{
    QVector<AiDetectionOverlayItem> rawDetections = detections;
    std::sort(rawDetections.begin(), rawDetections.end(), [](const AiDetectionOverlayItem &lhs, const AiDetectionOverlayItem &rhs) {
        return lhs.confidence > rhs.confidence;
    });

    for (int index = 0; index < rawDetections.size(); ++index) {
        rawDetections[index].highlighted = (index == 0);
    }

    if (!rawDetections.isEmpty()) {
        m_recentAcceptedDetections = rawDetections;
        m_recentEmptyFrames = 0;
    } else if (++m_recentEmptyFrames >= 2) {
        m_recentAcceptedDetections.clear();
    }

    return rawDetections;
}

QVector<AiDetectionOverlayItem> AiVisionObserver::applyRawFrameHold(
    const QVector<AiDetectionOverlayItem> &detections,
    int maxHoldFrames)
{
    const int boundedHoldFrames = boundedRawFrameHoldFrames(maxHoldFrames);
    if (boundedHoldFrames <= 0) {
        m_rawFrameHoldDetections.clear();
        return detections;
    }

    QVector<AiDetectionOverlayItem> output;
    output.reserve(detections.size() + m_rawFrameHoldDetections.size());
    QVector<HeldRawDetection> nextHeld;
    nextHeld.reserve(detections.size() + m_rawFrameHoldDetections.size());
    QVector<bool> usedHeld(m_rawFrameHoldDetections.size(), false);

    for (AiDetectionOverlayItem detection : detections) {
        detection.frameHeld = false;
        detection.frameHoldFrames = 0;
        const QRectF detectionRect = detection.normalizedRect.normalized();
        int bestIndex = -1;
        qreal bestScore = -999.0;
        for (int index = 0; index < m_rawFrameHoldDetections.size(); ++index) {
            if (usedHeld.value(index, false)) {
                continue;
            }

            const AiDetectionOverlayItem &held = m_rawFrameHoldDetections.at(index).item;
            if (held.classId != detection.classId) {
                continue;
            }

            const QRectF heldRect = held.normalizedRect.normalized();
            if (!heldRect.isValid() || heldRect.isEmpty()
                || !detectionRect.isValid() || detectionRect.isEmpty()) {
                continue;
            }

            const qreal overlap = iou(heldRect, detectionRect);
            const qreal distance = rectCenterDistance(heldRect, detectionRect);
            const qreal distanceGate =
                std::max(kRawFrameHoldDistanceMin,
                         std::max(rectDiagonal(heldRect), rectDiagonal(detectionRect)) * kRawFrameHoldDistanceScale);
            if (overlap < kRawFrameHoldIouGate && distance > distanceGate) {
                continue;
            }

            const qreal score = overlap * 4.0 - distance;
            if (score > bestScore) {
                bestScore = score;
                bestIndex = index;
            }
        }

        if (bestIndex >= 0) {
            usedHeld[bestIndex] = true;
        }
        output.push_back(detection);
        nextHeld.push_back(HeldRawDetection{detection, 0});
    }

    for (int index = 0; index < m_rawFrameHoldDetections.size(); ++index) {
        if (usedHeld.value(index, false)) {
            continue;
        }

        HeldRawDetection held = m_rawFrameHoldDetections.at(index);
        ++held.missingFrames;
        if (held.missingFrames > boundedHoldFrames) {
            continue;
        }

        held.item.frameHeld = true;
        held.item.frameHoldFrames = held.missingFrames;
        held.item.highlighted = false;
        held.item.tracked = false;
        held.item.predictedTrack = false;
        held.item.trackId = -1;
        held.item.trackHitCount = 0;
        held.item.trackMissCount = 0;
        held.item.trackVelocityPxS = QPointF();
        output.push_back(held.item);
        nextHeld.push_back(held);
    }

    std::sort(output.begin(), output.end(), [](const AiDetectionOverlayItem &lhs,
                                               const AiDetectionOverlayItem &rhs) {
        return lhs.confidence > rhs.confidence;
    });
    if (output.size() > 40) {
        output.resize(40);
    }
    for (int index = 0; index < output.size(); ++index) {
        output[index].highlighted = (index == 0);
    }

    if (nextHeld.size() > 40) {
        nextHeld.resize(40);
    }
    m_rawFrameHoldDetections = nextHeld;
    return output;
}

bool AiVisionObserver::passesHumanShapeHeuristic(const AiDetectionOverlayItem &detection) const
{
    const QRectF rect = detection.normalizedRect.normalized();
    const float area = rectArea(rect);
    const float aspectRatio = rectAspectRatio(rect);
    const float height = static_cast<float>(rect.height());
    const float width = static_cast<float>(rect.width());

    if (rect.isEmpty() || area <= 0.0f) {
        return false;
    }
    if (aspectRatio < 1.05f || aspectRatio > 4.6f) {
        return false;
    }
    if (area > 0.22f && aspectRatio < 1.25f) {
        return false;
    }
    if (width > 0.28f && aspectRatio < 1.35f) {
        return false;
    }
    const float smallHeightThreshold = detection.zoomedPass ? 0.48f : 0.60f;
    const float tinyAreaThreshold = detection.zoomedPass ? 0.52f : 0.62f;
    if (height < 0.045f && detection.confidence < smallHeightThreshold) {
        return false;
    }
    if (area < 0.0010f && detection.confidence < tinyAreaThreshold) {
        return false;
    }
    return true;
}

bool AiVisionObserver::overlapsRecentDetection(const AiDetectionOverlayItem &detection) const
{
    for (const AiDetectionOverlayItem &recentDetection : m_recentAcceptedDetections) {
        if (recentDetection.classId != detection.classId) {
            continue;
        }
        if (iou(recentDetection.normalizedRect, detection.normalizedRect) >= 0.25f) {
            return true;
        }
    }
    return false;
}

AiOverlayState AiVisionObserver::buildStatusState(const QString &statusText, int inferenceMs) const
{
    AiOverlayState state;
    state.modelName = m_modelName;
    state.statusText = statusText;
    state.inferenceMs = inferenceMs;
    state.active = false;
    return state;
}

qint64 AiVisionObserver::mapSourceFrameTimeNs(qint64 framePtsUs, qint64 observedNs)
{
    if (framePtsUs <= 0 || observedNs <= 0) {
        return observedNs;
    }

    const qint64 sourceNs = framePtsUs * 1000;
    const qint64 candidateOffsetNs = observedNs - sourceNs;
    if (!m_sourcePtsToSteadyOffsetReady || candidateOffsetNs < m_sourcePtsToSteadyOffsetNs) {
        m_sourcePtsToSteadyOffsetNs = candidateOffsetNs;
        m_sourcePtsToSteadyOffsetReady = true;
    }

    const qint64 mappedNs = sourceNs + m_sourcePtsToSteadyOffsetNs;
    return qMin(mappedNs, observedNs);
}

void AiVisionObserver::stampPendingFrameTiming(qint64 framePtsUs,
                                               std::chrono::steady_clock::time_point observedAt)
{
    const qint64 observedNs = steadyClockNs(observedAt);
    m_pendingFrame.frameObservedNs = observedNs;
    m_pendingFrame.framePtsUs = framePtsUs;
    m_pendingFrame.frameAcceptedNs = mapSourceFrameTimeNs(framePtsUs, observedNs);
    m_pendingFrame.sourceLease = {};
}

void AiVisionObserver::writePipelineProbe(bool force, bool queueMutexHeld)
{
    if (!force && !aiPipelineProbeEnabled()) {
        return;
    }

    const qint64 nowNs = steadyNowNs();
    if (!force) {
        qint64 lastNs = m_lastPipelineProbeNs.load(std::memory_order_acquire);
        if (lastNs > 0 && (nowNs - lastNs) < 1000000000LL) {
            return;
        }
        if (!m_lastPipelineProbeNs.compare_exchange_strong(lastNs, nowNs, std::memory_order_acq_rel)) {
            return;
        }
    } else {
        m_lastPipelineProbeNs.store(nowNs, std::memory_order_release);
    }

    bool hasPendingFrame = false;
    quint64 pendingSequence = 0;
    if (queueMutexHeld) {
        hasPendingFrame = m_hasPendingFrame;
        pendingSequence = m_pendingFrame.sequence;
    } else {
        std::lock_guard<std::mutex> guard(m_queueMutex);
        hasPendingFrame = m_hasPendingFrame;
        pendingSequence = m_pendingFrame.sequence;
    }

    bool hasPendingGpuFrame = false;
    {
        std::lock_guard<std::mutex> guard(m_gpuIngestMutex);
        hasPendingGpuFrame = m_hasPendingGpuFrame;
    }

    appendAiPipelineProbeLog(
        QStringLiteral("AI_PIPELINE_PROBE session=%1 serial=%2 ready=%3 shutdown=%4 workerBusy=%5 pendingGpu=%6 pendingPrepared=%7 pendingSeq=%8 queued=%9 coalesced=%10 processed=%11 accepted=%12 published=%13 droppedBusy=%14 droppedPending=%15 droppedInterval=%16 deviceExecId=%17 d3dPath=%18")
            .arg(m_sessionId)
            .arg(m_settings.serial.isEmpty() ? QStringLiteral("-") : m_settings.serial)
            .arg(m_sessionReady ? 1 : 0)
            .arg(m_shutdownStarted.load(std::memory_order_acquire) ? 1 : 0)
            .arg(m_workerBusy.load(std::memory_order_acquire) ? 1 : 0)
            .arg(hasPendingGpuFrame ? 1 : 0)
            .arg(hasPendingFrame ? 1 : 0)
            .arg(pendingSequence)
            .arg(m_gpuIngestQueuedFrames.load(std::memory_order_acquire))
            .arg(m_gpuIngestCoalescedFrames.load(std::memory_order_acquire))
            .arg(m_gpuIngestProcessedFrames.load(std::memory_order_acquire))
            .arg(m_pipelineAcceptedFrames.load(std::memory_order_acquire))
            .arg(m_pipelinePublishedFrames.load(std::memory_order_acquire))
            .arg(m_pipelineDroppedBusyFrames.load(std::memory_order_acquire))
            .arg(m_pipelineDroppedPendingFrames.load(std::memory_order_acquire))
            .arg(m_pipelineDroppedIntervalFrames.load(std::memory_order_acquire))
            .arg(m_lastPipelineDeviceExecutionId.load(std::memory_order_acquire))
            .arg(aiD3dPathName(m_lastPipelineD3dPath.load(std::memory_order_acquire))),
        force);
}

void AiVisionObserver::updateLastState(const AiOverlayState &state)
{
    std::lock_guard<std::mutex> guard(m_stateMutex);
    m_lastState = state;
}

void AiVisionObserver::writeStatusLog(const AiOverlayState &state)
{
    if (!qsc::diagnostics::aiBoxLogEnabled() || m_statusLogPath.isEmpty()) {
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    const QString statusKey = QStringLiteral("%1|%2|%3|%4|%5x%6")
                                  .arg(state.modelName)
                                  .arg(state.statusText)
                                  .arg(state.active ? 1 : 0)
                                  .arg(state.detections.size())
                                  .arg(state.frameSize.width())
                                  .arg(state.frameSize.height());
    {
        std::lock_guard<std::mutex> guard(m_logMutex);
        if (statusKey == m_lastLoggedStatusLine
            && std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastLoggedAt).count() < 1000) {
            return;
        }
        m_lastLoggedStatusLine = statusKey;
        m_lastLoggedAt = now;
    }

    QString line;
    QTextStream stream(&line);
    stream << QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
    stream << " | serial " << (m_settings.serial.isEmpty() ? QStringLiteral("-") : m_settings.serial);
    stream << " | model " << (state.modelName.isEmpty() ? QStringLiteral("-") : state.modelName);
    stream << " | active " << (state.active ? 1 : 0);
    if (state.frameSequence > 0) {
        stream << " | seq " << state.frameSequence;
    }
    if (state.frameAcceptedNs > 0) {
        stream << " | tImgNs " << state.frameAcceptedNs;
    }
    if (state.framePtsUs > 0) {
        stream << " | ptsUs " << state.framePtsUs;
    }
    if (state.frameObservedNs > 0 && state.frameAcceptedNs > 0) {
        const qreal srcAgeMs = static_cast<qreal>(state.frameObservedNs - state.frameAcceptedNs) / 1000000.0;
        stream << " | srcAge " << QString::number(qMax<qreal>(0.0, srcAgeMs), 'f', 2) << "ms";
    }
    if (state.inferenceDoneNs > 0) {
        stream << " | tOutNs " << state.inferenceDoneNs;
        if (state.frameAcceptedNs > 0 && state.inferenceDoneNs >= state.frameAcceptedNs) {
            const qreal outAgeMs = static_cast<qreal>(steadyNowNs() - state.inferenceDoneNs) / 1000000.0;
            const qreal tauMs = static_cast<qreal>(state.inferenceDoneNs - state.frameAcceptedNs) / 1000000.0;
            stream << " | tauRaw " << QString::number(tauMs, 'f', 2) << "ms";
            stream << " | outAge " << QString::number(qMax<qreal>(0.0, outAgeMs), 'f', 2) << "ms";
        }
    }
    if (state.inferenceMs >= 0) {
        stream << " | infer " << state.inferenceMs << "ms";
    }
    if (state.frameSize.isValid()) {
        stream << " | frame " << state.frameSize.width() << "x" << state.frameSize.height();
    }
    if (!state.profileText.isEmpty()) {
        stream << " | profile " << state.profileText;
    }
    stream << " | det " << state.detections.size();
    if (state.detectionsAreTracks) {
        stream << " | track 1 | rawDet " << state.rawDetectionCount;
    }
    int heldRawCount = 0;
    for (const AiDetectionOverlayItem &item : state.rawDetections) {
        if (item.frameHeld) {
            ++heldRawCount;
        }
    }
    if (heldRawCount > 0) {
        stream << " | rawHold " << heldRawCount;
    }
    if (!state.detections.isEmpty()) {
        const AiDetectionOverlayItem &best = state.detections.first();
        stream << " | best " << best.label << ' ' << QString::number(best.confidence, 'f', 2);
        if (best.tracked && best.trackId >= 0) {
            stream << " | bestTrack " << best.trackId << " miss " << best.trackMissCount;
        }
    }
    stream << " | status " << state.statusText;
    qsc::diagnostics::enqueueLine(m_statusLogPath, line);
}

QString AiVisionObserver::classLabel(int classId, int classCount) const
{
    static const QStringList projectLabels = {
        QStringLiteral("enemy"),
        QStringLiteral("e_head"),
        QStringLiteral("teammate"),
        QStringLiteral("xiaobing"),
        QStringLiteral("daodi"),
        QStringLiteral("bachang"),
        QStringLiteral("bachangtou"),
    };

    if (classCount == 80 && classId >= 0 && classId < 80) {
        return QString::fromLatin1(kCocoClassNames[classId]);
    }
    if (classId >= 0 && classId < projectLabels.size()) {
        return projectLabels.at(classId);
    }
    return QStringLiteral("cls %1").arg(classId);
}
