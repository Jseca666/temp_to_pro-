#ifndef AITRACKTRACKER_H
#define AITRACKTRACKER_H

#include "aidetectiontypes.h"

#include <QPointF>
#include <QSize>
#include <QString>
#include <QVector>

class AiTrackTracker
{
public:
    void reset();

    QVector<AiDetectionOverlayItem> update(const QVector<AiDetectionOverlayItem> &detections,
                                           const QSize &frameSize,
                                           qint64 captureNs,
                                           qint64 nowNs);
    QVector<AiDetectionOverlayItem> predict(const QSize &frameSize, qint64 nowNs) const;
    int trackCount() const { return m_tracks.size(); }

    struct Box
    {
        qreal cx = 0.0;
        qreal cy = 0.0;
        qreal w = 0.0;
        qreal h = 0.0;
    };

private:
    enum class TrackState
    {
        Tentative,
        Confirmed,
        Lost
    };

    struct Track
    {
        int id = -1;
        Box box;
        qreal vx = 0.0;
        qreal vy = 0.0;
        int classId = -1;
        QString label;
        float confidence = 0.0f;
        bool zoomedPass = false;
        qint64 stateNs = 0;
        qint64 lastUpdateNs = 0;
        int hitCount = 0;
        int missCount = 0;
        TrackState state = TrackState::Tentative;
    };

    struct Detection
    {
        Box box;
        QString label;
        float confidence = 0.0f;
        int classId = -1;
        bool zoomedPass = false;
    };

    struct Match
    {
        int trackIndex = -1;
        int detectionIndex = -1;
    };

    QVector<Detection> buildDetections(const QVector<AiDetectionOverlayItem> &items,
                                       const QSize &frameSize) const;
    QVector<Match> matchTracks(const QVector<Detection> &detections, qint64 captureNs, qint64 nowNs) const;
    void updateTrack(Track *track, const Detection &detection, qint64 captureNs, qint64 nowNs);
    void createTrack(const Detection &detection, qint64 nowNs);
    bool isDuplicateObservationOfMatchedTrack(const Detection &detection,
                                              const QVector<bool> &trackMatched,
                                              qint64 captureNs,
                                              qint64 nowNs) const;
    Box predictBox(const Track &track, qint64 nowNs) const;
    AiDetectionOverlayItem toOverlayItem(const Track &track, const QSize &frameSize, qint64 nowNs) const;

private:
    QVector<Track> m_tracks;
    int m_nextTrackId = 1;
};

#endif // AITRACKTRACKER_H
