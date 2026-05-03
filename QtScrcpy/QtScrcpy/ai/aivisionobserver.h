#ifndef AIVISIONOBSERVER_H
#define AIVISIONOBSERVER_H

#include <atomic>
#include <array>
#include <condition_variable>
#include <chrono>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QElapsedTimer>
#include <QObject>
#include <QPointF>
#include <QSize>
#include <QString>

#include <onnxruntime_cxx_api.h>

#include "../QtScrcpyCore/include/QtScrcpyCore.h"
#include "aidetectiontypes.h"
#include "aitracktracker.h"

#if defined(Q_OS_WIN)
#include <Unknwn.h>
#endif

class AiVisionObserver : public QObject, public qsc::DeviceObserver
{
    Q_OBJECT
public:
    struct Settings
    {
        QString serial;
        QString modelPath;
        float confidenceThreshold = 0.35f;
        int rawFrameHoldFrames = 0;
    };

    explicit AiVisionObserver(const Settings &settings, QObject *parent = nullptr);
    ~AiVisionObserver() override;

    AiOverlayState currentOverlayState() const;
    void setRawFrameHoldFrames(int frames);
    void shutdown();
    bool acceptsGpuFrameOnDecoderThread() const override { return true; }

public:
    struct GpuTextureRef
    {
        void *texture = nullptr;

        GpuTextureRef() = default;
        explicit GpuTextureRef(void *value)
        {
            reset(value);
        }
        GpuTextureRef(const GpuTextureRef &other)
            : texture(other.texture)
        {
            addRef(texture);
        }
        GpuTextureRef(GpuTextureRef &&other) noexcept
            : texture(other.texture)
        {
            other.texture = nullptr;
        }
        ~GpuTextureRef()
        {
            release(texture);
        }
        GpuTextureRef &operator=(const GpuTextureRef &other)
        {
            if (this != &other) {
                reset(other.texture);
            }
            return *this;
        }
        GpuTextureRef &operator=(GpuTextureRef &&other) noexcept
        {
            if (this != &other) {
                release(texture);
                texture = other.texture;
                other.texture = nullptr;
            }
            return *this;
        }
        void reset(void *value = nullptr)
        {
            addRef(value);
            release(texture);
            texture = value;
        }
        bool isValid() const
        {
            return texture != nullptr;
        }

    private:
        static void addRef(void *value)
        {
#if defined(Q_OS_WIN)
            if (value) {
                reinterpret_cast<IUnknown *>(value)->AddRef();
            }
#else
            Q_UNUSED(value)
#endif
        }
        static void release(void *value)
        {
#if defined(Q_OS_WIN)
            if (value) {
                reinterpret_cast<IUnknown *>(value)->Release();
            }
#else
            Q_UNUSED(value)
#endif
        }
    };

private:
    struct PendingFrame
    {
        int width = 0;
        int height = 0;
        int linesizeY = 0;
        int linesizeU = 0;
        int linesizeV = 0;
        double copyMs = 0.0;
        QByteArray planeY;
        QByteArray planeU;
        QByteArray planeV;
        int linesizeRgba = 0;
        GpuTextureRef gpuRgbaTexture;
        GpuTextureRef gpuNv12Texture;
        qsc::VideoFrameLease sourceLease;
        quint32 gpuArraySlice = 0;
        int preparedModelWidth = 0;
        int preparedModelHeight = 0;
        int preparedFullLineSizeRgba = 0;
        GpuTextureRef gpuPreparedFullRgbaTexture;
        int preparedFullLineSizeY = 0;
        int preparedFullLineSizeUv = 0;
        GpuTextureRef gpuPreparedFullYTexture;
        GpuTextureRef gpuPreparedFullUvTexture;
        int preparedCenterLineSizeRgba = 0;
        GpuTextureRef gpuPreparedCenterRgbaTexture;
        int preparedCenterLineSizeY = 0;
        int preparedCenterLineSizeUv = 0;
        GpuTextureRef gpuPreparedCenterYTexture;
        GpuTextureRef gpuPreparedCenterUvTexture;
        int preparedCenterLeft = 0;
        int preparedCenterTop = 0;
        int preparedCenterWidth = 0;
        int preparedCenterHeight = 0;
        bool preparedDirectSource = false;
        quint64 sequence = 0;
        qint64 frameAcceptedNs = 0;
        qint64 frameObservedNs = 0;
        qint64 framePtsUs = -1;

        bool hasGpuRgbaTexture() const
        {
            return gpuRgbaTexture.isValid() && linesizeRgba > 0;
        }

        bool hasGpuNv12Texture() const
        {
            return gpuNv12Texture.isValid();
        }

        bool hasPreparedGpuRgbaTexture() const
        {
            return gpuPreparedFullRgbaTexture.isValid()
                && preparedFullLineSizeRgba > 0
                && preparedModelWidth > 0
                && preparedModelHeight > 0;
        }

        bool hasPreparedGpuNv12PlanesTexture() const
        {
            return gpuPreparedFullYTexture.isValid()
                && gpuPreparedFullUvTexture.isValid()
                && preparedFullLineSizeY > 0
                && preparedFullLineSizeUv > 0
                && preparedModelWidth > 0
                && preparedModelHeight > 0;
        }
    };

    struct LetterboxParams
    {
        float scale = 1.0f;
        float padX = 0.0f;
        float padY = 0.0f;
        int resizedWidth = 0;
        int resizedHeight = 0;
    };

    struct FrameRegion
    {
        int left = 0;
        int top = 0;
        int width = 0;
        int height = 0;

        bool isValid() const
        {
            return width > 0 && height > 0;
        }
    };

    struct DecodeResult
    {
        QVector<AiDetectionOverlayItem> detections;
        float peakConfidence = 0.0f;
        int peakClassId = -1;
        int classCount = 0;
        QString decoderName;
    };

    struct InferencePassResult
    {
        DecodeResult decode;
        std::vector<int64_t> outputShape;
        QString errorText;
        double preprocessMs = 0.0;
        double uploadMs = 0.0;
        double kernelMs = 0.0;
        double tensorMs = 0.0;
        double runMs = 0.0;
        double outputMs = 0.0;
        double decodeMs = 0.0;
        double totalMs = 0.0;
        bool usedPreparedInput = false;
        bool usedNv12PlanePreprocess = false;
        bool usedCudaArrayPreprocess = false;
        bool usedIoBinding = false;
        bool usedGpuPreprocess = false;
        bool usedDirectD3D11Source = false;
    };

    struct BatchedInferenceResult
    {
        InferencePassResult primary;
        InferencePassResult secondary;
        QString errorText;
        double packMs = 0.0;
        double runMs = 0.0;
        double outputMs = 0.0;
        double totalMs = 0.0;
        bool usedBatch = false;
    };

    struct PreprocessMap
    {
        int frameWidth = 0;
        int frameHeight = 0;
        size_t modelWidth = 0;
        size_t modelHeight = 0;
        FrameRegion region;
        int resizedWidth = 0;
        int resizedHeight = 0;
        int padLeft = 0;
        int padTop = 0;
        std::vector<int> srcX;
        std::vector<int> uvX;
        std::vector<int> srcY;
        std::vector<int> uvY;
        bool valid = false;
    };

    struct InputTensorBuffer
    {
        std::vector<float> fp32;
        std::vector<Ort::Float16_t> fp16;
        ONNXTensorElementDataType inputType = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
        size_t tensorSize = 0;
        int padLeft = 0;
        int padTop = 0;
        int resizedWidth = 0;
        int resizedHeight = 0;
        bool paddingReady = false;
    };

    struct CudaFrameBuffer
    {
        void *yDevice = nullptr;
        void *uDevice = nullptr;
        void *vDevice = nullptr;
        void *yHost = nullptr;
        void *uHost = nullptr;
        void *vHost = nullptr;
        size_t yBytes = 0;
        size_t uBytes = 0;
        size_t vBytes = 0;
        void *rgbaDevice = nullptr;
        size_t rgbaBytes = 0;
        size_t yHostBytes = 0;
        size_t uHostBytes = 0;
        size_t vHostBytes = 0;
        std::vector<GpuTextureRef> registeredD3DTextures;
        std::vector<void *> registeredD3DResources;
        quint64 sequence = 0;
        int width = 0;
        int height = 0;
        int linesizeY = 0;
        int linesizeU = 0;
        int linesizeV = 0;
        int linesizeRgba = 0;
        bool rgbaSource = false;
        bool nv12Source = false;
        bool valid = false;
    };

    struct CudaIoBuffer
    {
        void *inputDevice = nullptr;
        size_t inputBytes = 0;
        void *copyStream = nullptr;
        mutable std::mutex frameMutex;
        CudaFrameBuffer frameBuffer;
    };

private:
    void onFrame(int width, int height, uint8_t *dataY, uint8_t *dataU, uint8_t *dataV,
                 int linesizeY, int linesizeU, int linesizeV, qint64 framePtsUs = -1) override;
    void onGpuFrame(const qsc::GpuVideoFrame &frame) override;
#if defined(Q_OS_WIN)
    bool copyGpuFrameToCpuYuv(const qsc::GpuVideoFrame &frame, PendingFrame *output,
                              double *copyMs, QString *errorText) const;
#endif

signals:
    void overlayUpdated(const AiOverlayState &state);

private:
    bool initializeSession(QString *errorMessage, void *d3d11Device = nullptr);
#if defined(Q_OS_WIN)
    bool initializeSessionForGpuFrame(const qsc::GpuVideoFrame &frame);
    bool bindCudaD3D11DeviceBeforeSession(void *d3d11Device, QString *errorMessage);
#endif
    void startWorkerThreads();
    void startGpuIngestThread();
    void stopGpuIngestThread();
    void gpuIngestLoop();
    void processGpuFrameOnIngestThread(const qsc::GpuVideoFrame &frame);
    QString warmUpSession() const;
    QString probeBatch2InferenceSupport() const;
    void workerLoop();
    void parallelInferenceLoop();
    AiOverlayState runInference(const PendingFrame &frame);
    bool startParallelInferencePass(const PendingFrame &frame, const FrameRegion &region);
    InferencePassResult waitParallelInferencePass();
    InferencePassResult runInferencePass(const PendingFrame &frame, const FrameRegion &region) const;
    bool tryRunInferencePassWithCudaGpuPreprocess(const PendingFrame &frame, const FrameRegion &region,
                                                  CudaIoBuffer *ioBuffer,
                                                  const QElapsedTimer &passTimer,
                                                  QElapsedTimer *stageTimer,
                                                  InferencePassResult *result) const;
    bool tryRunInferencePassWithPreparedGpuRgba(const PendingFrame &frame, const FrameRegion &region,
                                                CudaIoBuffer *ioBuffer,
                                                const QElapsedTimer &passTimer,
                                                QElapsedTimer *stageTimer,
                                                InferencePassResult *result) const;
    bool tryRunInferencePassWithPreparedGpuNv12Planes(const PendingFrame &frame, const FrameRegion &region,
                                                      CudaIoBuffer *ioBuffer,
                                                      const QElapsedTimer &passTimer,
                                                      QElapsedTimer *stageTimer,
                                                      InferencePassResult *result) const;
    bool tryRunInferencePassWithPreparedGpuRgbaArray(const PendingFrame &frame, const FrameRegion &region,
                                                     CudaIoBuffer *ioBuffer,
                                                     const QElapsedTimer &passTimer,
                                                     QElapsedTimer *stageTimer,
                                                     InferencePassResult *result) const;
    bool tryRunInferencePassWithCudaIo(const PendingFrame &frame, const FrameRegion &region,
                                       const InputTensorBuffer &inputBuffer,
                                       const LetterboxParams &letterbox,
                                       CudaIoBuffer *ioBuffer,
                                       const QElapsedTimer &passTimer,
                                       QElapsedTimer *stageTimer,
                                       InferencePassResult *result) const;
    bool runCudaBoundInference(CudaIoBuffer *ioBuffer, size_t inputBytes,
                               const LetterboxParams &letterbox, const FrameRegion &region,
                               const QElapsedTimer &passTimer, QElapsedTimer *stageTimer,
                               InferencePassResult *result) const;
    BatchedInferenceResult runBatchedInferencePasses(const PendingFrame &frame,
                                                     const FrameRegion &primaryRegion,
                                                     const FrameRegion &secondaryRegion) const;
    BatchedInferenceResult runPreparedBatchedInferencePasses(const PendingFrame &frame,
                                                             const FrameRegion &primaryRegion,
                                                             const FrameRegion &secondaryRegion) const;
    bool shouldUseCudaIoBinding() const;
    bool shouldUseCudaGpuPreprocess() const;
    bool ensureCudaIoBuffer(CudaIoBuffer *buffer, size_t inputBytes, QString *errorText) const;
    bool uploadFrameToCuda(const PendingFrame &frame, void *stream, double *uploadMs, QString *errorText) const;
    bool uploadFrameToCudaBuffer(const PendingFrame &frame, void *stream,
                                 CudaFrameBuffer *frameBuffer, std::mutex *frameMutex,
                                 double *uploadMs, QString *errorText) const;
    bool launchCudaPreprocessKernel(const PendingFrame &frame, const FrameRegion &region,
                                    const LetterboxParams &letterbox, CudaIoBuffer *ioBuffer,
                                    void *stream, double *kernelMs, QString *errorText) const;
    bool launchCudaPreprocessKernelFromBuffer(const PendingFrame &frame, const FrameRegion &region,
                                              const LetterboxParams &letterbox, CudaIoBuffer *ioBuffer,
                                              void *stream,
                                              CudaFrameBuffer *frameBuffer, std::mutex *frameMutex,
                                              double *kernelMs, QString *errorText) const;
    bool launchCudaRgbaTexturePreprocess(const PendingFrame &frame, const FrameRegion &region,
                                         const LetterboxParams &letterbox, CudaIoBuffer *ioBuffer,
                                         void *stream,
                                         CudaFrameBuffer *frameBuffer, std::mutex *frameMutex,
                                         double *mapMs, double *kernelMs, QString *errorText) const;
    bool launchCudaNv12PlaneTexturePreprocess(const PendingFrame &frame, const FrameRegion &region,
                                              CudaIoBuffer *ioBuffer,
                                              void *stream,
                                              CudaFrameBuffer *frameBuffer, std::mutex *frameMutex,
                                              double *mapMs, double *kernelMs, QString *errorText) const;
    void releaseCudaIoBuffer(CudaIoBuffer *buffer) const;
    void releaseCudaIoBuffers() const;
    void releaseCudaFrameBuffer() const;
    void releaseCudaFrameBufferStorage(CudaFrameBuffer *frameBuffer) const;
    bool selectDetectionOutput(std::vector<Ort::Value> &outputs, int64_t expectedBatch,
                               size_t *selectedOutputIndex, size_t *selectedValueCount,
                               ONNXTensorElementDataType *selectedElementType,
                               std::vector<int64_t> *selectedShape,
                               QString *errorText) const;
    LetterboxParams buildLetterbox(int srcWidth, int srcHeight) const;
    FrameRegion buildCenterCropRegion(const PendingFrame &frame) const;
    bool shouldRunCenterCropPass(const PendingFrame &frame, const DecodeResult &primaryDecode) const;
    const PreprocessMap &preprocessMapFor(const PendingFrame &frame, const FrameRegion &region,
                                          const LetterboxParams &letterbox) const;
    void prepareInputTensor(const PendingFrame &frame, const FrameRegion &region, InputTensorBuffer *inputBuffer,
                            LetterboxParams *letterbox) const;
    DecodeResult decodeDetections(const float *data, size_t valueCount,
                                  const std::vector<int64_t> &shape,
                                  const PendingFrame &frame,
                                  const LetterboxParams &letterbox) const;
    DecodeResult decodeDetectionsRawYolo(const float *data, size_t valueCount,
                                         int64_t candidateCount, int64_t featureCount,
                                         bool channelsFirst, const PendingFrame &frame,
                                         const LetterboxParams &letterbox) const;
    DecodeResult decodeDetectionsNms(const float *data, size_t valueCount,
                                     int64_t candidateCount, int64_t featureCount,
                                     bool channelsFirst, const PendingFrame &frame,
                                     const LetterboxParams &letterbox) const;
    QVector<AiDetectionOverlayItem> remapDetectionsToFullFrame(const QVector<AiDetectionOverlayItem> &detections,
                                                               const FrameRegion &region,
                                                               const QSize &fullFrameSize) const;
    QVector<AiDetectionOverlayItem> mergeDetections(const QVector<AiDetectionOverlayItem> &primary,
                                                    const QVector<AiDetectionOverlayItem> &secondary) const;
    QVector<AiDetectionOverlayItem> postFilterDetections(const QVector<AiDetectionOverlayItem> &detections);
    QVector<AiDetectionOverlayItem> applyRawFrameHold(const QVector<AiDetectionOverlayItem> &detections,
                                                      int maxHoldFrames);
    bool passesHumanShapeHeuristic(const AiDetectionOverlayItem &detection) const;
    bool overlapsRecentDetection(const AiDetectionOverlayItem &detection) const;
    AiOverlayState buildStatusState(const QString &statusText, int inferenceMs = -1) const;
    void updateLastState(const AiOverlayState &state);
    void writeStatusLog(const AiOverlayState &state);
    void writePipelineProbe(bool force = false, bool queueMutexHeld = false);
    QString classLabel(int classId, int classCount) const;
    qint64 mapSourceFrameTimeNs(qint64 framePtsUs, qint64 observedNs);
    void stampPendingFrameTiming(qint64 framePtsUs, std::chrono::steady_clock::time_point observedAt);

private:
    Settings m_settings;
    Ort::Env m_env;
    Ort::SessionOptions m_sessionOptions;
    std::unique_ptr<Ort::Session> m_session;
    std::string m_inputName;
    std::vector<std::string> m_outputNamesStorage;
    std::vector<const char *> m_outputNames;
    size_t m_modelWidth = 0;
    size_t m_modelHeight = 0;
    ONNXTensorElementDataType m_inputType = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
    bool m_hasObjectness = false;
    int m_classCount = 0;
    QString m_modelName;
    QString m_executionProviderName = QStringLiteral("cpu");
    QString m_initError;
    quint64 m_sessionId = 0;
    std::atomic<bool> m_shutdownStarted{false};
    std::atomic<bool> m_stopWorker{false};
    std::atomic<bool> m_stopGpuIngest{false};
    std::atomic<bool> m_workerBusy{false};
    bool m_sessionReady = false;
    std::thread m_gpuIngestThread;
    std::thread m_workerThread;
    mutable std::mutex m_stateMutex;
    mutable std::mutex m_queueMutex;
    mutable std::mutex m_gpuIngestMutex;
    mutable std::mutex m_logMutex;
    mutable std::mutex m_trackTrackerMutex;
    std::condition_variable m_queueWake;
    std::condition_variable m_gpuIngestWake;
    mutable std::mutex m_parallelInferenceMutex;
    std::mutex m_sessionInitMutex;
    std::condition_variable m_parallelInferenceWake;
    std::thread m_parallelInferenceThread;
    const PendingFrame *m_parallelJobFrame = nullptr;
    FrameRegion m_parallelJobRegion;
    InferencePassResult m_parallelJobResult;
    bool m_parallelStop = false;
    bool m_parallelHasJob = false;
    bool m_parallelJobDone = true;
    PendingFrame m_pendingFrame;
    bool m_hasPendingFrame = false;
    qsc::GpuVideoFrame m_pendingGpuFrame;
    bool m_hasPendingGpuFrame = false;
    std::atomic<quint64> m_gpuIngestQueuedFrames{0};
    std::atomic<quint64> m_gpuIngestCoalescedFrames{0};
    std::atomic<quint64> m_gpuIngestProcessedFrames{0};
    std::atomic<quint64> m_pipelineAcceptedFrames{0};
    std::atomic<quint64> m_pipelinePublishedFrames{0};
    std::atomic<quint64> m_pipelineDroppedBusyFrames{0};
    std::atomic<quint64> m_pipelineDroppedPendingFrames{0};
    std::atomic<quint64> m_pipelineDroppedIntervalFrames{0};
    std::atomic<qint64> m_lastPipelineProbeNs{0};
    std::atomic<quint64> m_lastPipelineDeviceExecutionId{0};
    std::atomic<int> m_lastPipelineD3dPath{0};
    std::chrono::steady_clock::time_point m_lastAcceptedFrameAt;
    std::chrono::steady_clock::time_point m_acceptFramesAfter;
    int m_frameIntervalMs = 120;
    bool m_centerCropAssistEnabled = false;
    AiOverlayState m_lastState;
    AiTrackTracker m_trackTracker;
    QVector<AiDetectionOverlayItem> m_recentAcceptedDetections;
    struct HeldRawDetection
    {
        AiDetectionOverlayItem item;
        int missingFrames = 0;
    };
    QVector<HeldRawDetection> m_rawFrameHoldDetections;
    std::atomic<int> m_rawFrameHoldFrames{0};
    int m_recentEmptyFrames = 0;
    QString m_statusLogPath;
    QString m_lastLoggedStatusLine;
    std::chrono::steady_clock::time_point m_lastLoggedAt;
    qint64 m_sourcePtsToSteadyOffsetNs = 0;
    bool m_sourcePtsToSteadyOffsetReady = false;
    mutable std::vector<float> m_batchInputFloatBuffer;
    mutable std::vector<Ort::Float16_t> m_batchInputFloat16Buffer;
    mutable PreprocessMap m_fullPreprocessMap;
    mutable PreprocessMap m_centerPreprocessMap;
    mutable InputTensorBuffer m_fullInputBuffer;
    mutable InputTensorBuffer m_centerInputBuffer;
    mutable CudaIoBuffer m_fullCudaIoBuffer;
    mutable CudaIoBuffer m_centerCudaIoBuffer;
    mutable CudaIoBuffer m_batchCudaIoBuffer;
    mutable std::mutex m_cudaFrameMutex;
    mutable CudaFrameBuffer m_cudaFrameBuffer;
    mutable std::atomic<bool> m_cudaIoBindingDisabled{false};
    mutable std::atomic<bool> m_cudaGpuPreprocessDisabled{false};
    mutable std::atomic<bool> m_gpuFrameInputDisabled{false};
    mutable std::atomic<bool> m_directD3D11Nv12InputDisabled{false};
    std::atomic<bool> m_gpuReadbackFallbackReported{false};
    std::atomic<bool> m_deferSessionUntilGpuFrame{false};
    mutable std::atomic<bool> m_cudaD3D11DeviceBoundBeforeSession{false};
    GpuTextureRef m_boundD3D11Device;
    mutable bool m_batch2InferenceProbed = false;
    mutable bool m_batch2InferenceSupported = false;
    mutable QString m_batch2InferenceStatus;
};

#endif // AIVISIONOBSERVER_H
