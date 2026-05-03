#ifndef AIDETECTIONTYPES_H
#define AIDETECTIONTYPES_H

#include <QMetaType>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QVector>

#include "../QtScrcpyCore/include/QtScrcpyCoreDef.h"

struct AiDetectionOverlayItem
{
    QRectF normalizedRect;
    QString label;
    float confidence = 0.0f;
    int classId = -1;
    bool highlighted = false;
    bool zoomedPass = false;
    bool tracked = false;
    bool predictedTrack = false;
    bool frameHeld = false;
    int frameHoldFrames = 0;
    int trackId = -1;
    int trackHitCount = 0;
    int trackMissCount = 0;
    QPointF trackVelocityPxS;
    qint64 trackStateNs = 0;
};
Q_DECLARE_METATYPE(AiDetectionOverlayItem)

struct AiControlDryRunState
{
    bool visible = false;
    bool controlEnabled = false;
    bool dryRun = true;
    bool hasTarget = false;
    QString statusText;
    QString targetLabel;
    QRectF targetRect;
    QPointF aimPoint = QPointF(0.5, 0.5);
    QPointF frameCenter = QPointF(0.5, 0.5);
    QPointF error;
    QPointF errorPx;
    QPointF observedErrorPx;
    QPointF filteredErrorPx;
    QPointF estimatedErrorVelocityPxS;
    QPointF estimatedErrorAccelPxS2;
    double observationJitterPx = 0.0;
    double observationBlend = 1.0;
    bool observationDamped = false;
    double filterResidualPx = 0.0;
    double filterAlpha = 0.0;
    double filterBeta = 0.0;
    double filterResponseScale = 1.0;
    double predictionLeadScale = 1.0;
    int lostPredictionMaxFrames = 4;
    bool rawObservation = false;
    QString pidPreviewText;
    double aiLatencyMs = 0.0;
    double imageAgeMs = 0.0;
    double measurementDtMs = 0.0;
    quint64 frameSequence = 0;
    bool predictedTarget = false;
    float targetConfidence = 0.0f;
    float targetScore = 0.0f;
    int targetClassId = -1;
    int targetTrackId = -1;
    quint64 targetEpoch = 0;
    bool targetChanged = false;
    bool targetReacquired = false;
    int lockedAge = 0;
    int lostFrames = 0;
};
Q_DECLARE_METATYPE(AiControlDryRunState)

struct AiOverlayState
{
    QString modelName;
    QString statusText;
    QString profileText;
    QSize frameSize;
    QVector<AiDetectionOverlayItem> detections;
    QVector<AiDetectionOverlayItem> rawDetections;
    int rawDetectionCount = 0;
    bool detectionsAreTracks = false;
    AiControlDryRunState control;
    quint64 frameSequence = 0;
    qint64 frameAcceptedNs = 0;
    qint64 frameObservedNs = 0;
    qint64 framePtsUs = -1;
    qint64 inferenceStartNs = 0;
    qint64 inferenceDoneNs = 0;
    int inferenceMs = -1;
    bool active = false;
};
Q_DECLARE_METATYPE(AiOverlayState)

struct AiControlSemanticPacket
{
    AiOverlayState overlayState;
    qsc::ControlSemanticsContext controlContext;
};
Q_DECLARE_METATYPE(AiControlSemanticPacket)

#endif // AIDETECTIONTYPES_H
