#include "aitracktracker.h"

#include <algorithm>

#include <QtGlobal>
#include <QtMath>

namespace {

constexpr qreal kNsToSeconds = 1.0 / 1000000000.0;
constexpr qreal kMaxPredictS = 0.033;
constexpr qreal kMaxDelayCompensationS = 0.050;
constexpr int kMaxMissCount = 6;
constexpr qreal kNewTrackConfidence = 0.45;
constexpr qreal kIouGate = 0.25;
constexpr qreal kDistanceGateMinPx = 40.0;
constexpr qreal kDistanceGateSizeScale = 0.70;
constexpr qreal kDuplicateIouGate = 0.10;
constexpr qreal kDuplicateDistanceGateMinPx = 30.0;
constexpr qreal kDuplicateDistanceGateSizeScale = 0.45;
constexpr qreal kDeadbandPx = 2.0;
constexpr qreal kFastResidualPx = 12.0;
constexpr qreal kFastSpeedPxS = 600.0;
constexpr qreal kAlphaStatic = 0.35;
constexpr qreal kBetaStatic = 0.04;
constexpr qreal kAlphaMove = 0.75;
constexpr qreal kBetaMove = 0.12;
constexpr qreal kMaxSpeedPxS = 5000.0;

qreal nsDeltaS(qint64 startNs, qint64 endNs)
{
    if (startNs <= 0 || endNs <= startNs) {
        return 0.0;
    }
    return static_cast<qreal>(endNs - startNs) * kNsToSeconds;
}

qreal softDeadband(qreal value)
{
    return qAbs(value) < kDeadbandPx ? value * 0.2 : value;
}

bool isOpponentClass(int classId)
{
    switch (classId) {
    case 0: // enemy
    case 1: // e_head
    case 5: // bachang
    case 6: // bachangtou
        return true;
    default:
        return false;
    }
}

bool canAssociateClass(int trackClassId, int detectionClassId)
{
    if (trackClassId == detectionClassId) {
        return true;
    }
    return isOpponentClass(trackClassId) && isOpponentClass(detectionClassId);
}

qreal targetPriorityBonus(int classId)
{
    switch (classId) {
    case 1: // e_head
        return 0.60;
    case 6: // bachangtou
        return 0.45;
    case 0: // enemy
        return 0.30;
    case 5: // bachang
        return 0.15;
    default:
        return 0.0;
    }
}

qreal boxIou(const AiTrackTracker::Box &a, const AiTrackTracker::Box &b)
{
    const qreal ax1 = a.cx - a.w * 0.5;
    const qreal ay1 = a.cy - a.h * 0.5;
    const qreal ax2 = a.cx + a.w * 0.5;
    const qreal ay2 = a.cy + a.h * 0.5;
    const qreal bx1 = b.cx - b.w * 0.5;
    const qreal by1 = b.cy - b.h * 0.5;
    const qreal bx2 = b.cx + b.w * 0.5;
    const qreal by2 = b.cy + b.h * 0.5;

    const qreal ix1 = qMax(ax1, bx1);
    const qreal iy1 = qMax(ay1, by1);
    const qreal ix2 = qMin(ax2, bx2);
    const qreal iy2 = qMin(ay2, by2);
    const qreal iw = qMax<qreal>(0.0, ix2 - ix1);
    const qreal ih = qMax<qreal>(0.0, iy2 - iy1);
    const qreal inter = iw * ih;
    const qreal areaA = qMax<qreal>(0.0, a.w) * qMax<qreal>(0.0, a.h);
    const qreal areaB = qMax<qreal>(0.0, b.w) * qMax<qreal>(0.0, b.h);
    return inter / qMax<qreal>(areaA + areaB - inter, 1e-6);
}

qreal boxCenterDistance(const AiTrackTracker::Box &a, const AiTrackTracker::Box &b)
{
    const qreal dx = a.cx - b.cx;
    const qreal dy = a.cy - b.cy;
    return qSqrt(dx * dx + dy * dy);
}

QRectF normalizedRectForBox(const AiTrackTracker::Box &box, const QSize &frameSize)
{
    const qreal frameWidth = qMax(1, frameSize.width());
    const qreal frameHeight = qMax(1, frameSize.height());
    qreal left = (box.cx - box.w * 0.5) / frameWidth;
    qreal top = (box.cy - box.h * 0.5) / frameHeight;
    qreal right = (box.cx + box.w * 0.5) / frameWidth;
    qreal bottom = (box.cy + box.h * 0.5) / frameHeight;
    left = qBound<qreal>(0.0, left, 1.0);
    top = qBound<qreal>(0.0, top, 1.0);
    right = qBound<qreal>(0.0, right, 1.0);
    bottom = qBound<qreal>(0.0, bottom, 1.0);
    if (right < left) {
        std::swap(left, right);
    }
    if (bottom < top) {
        std::swap(top, bottom);
    }
    return QRectF(QPointF(left, top), QPointF(right, bottom)).normalized();
}

} // namespace

void AiTrackTracker::reset()
{
    m_tracks.clear();
    m_nextTrackId = 1;
}

QVector<AiDetectionOverlayItem> AiTrackTracker::update(const QVector<AiDetectionOverlayItem> &detections,
                                                       const QSize &frameSize,
                                                       qint64 captureNs,
                                                       qint64 nowNs)
{
    if (!frameSize.isValid() || nowNs <= 0) {
        reset();
        return {};
    }

    if (captureNs <= 0 || captureNs > nowNs) {
        captureNs = nowNs;
    }

    const QVector<Detection> observations = buildDetections(detections, frameSize);
    const QVector<Match> matches = matchTracks(observations, captureNs, nowNs);

    QVector<bool> trackMatched(m_tracks.size(), false);
    QVector<bool> detectionMatched(observations.size(), false);

    for (const Match &match : matches) {
        if (match.trackIndex < 0 || match.trackIndex >= m_tracks.size()
            || match.detectionIndex < 0 || match.detectionIndex >= observations.size()) {
            continue;
        }
        updateTrack(&m_tracks[match.trackIndex], observations[match.detectionIndex], captureNs, nowNs);
        trackMatched[match.trackIndex] = true;
        detectionMatched[match.detectionIndex] = true;
    }

    for (int i = 0; i < m_tracks.size(); ++i) {
        if (!trackMatched.value(i, false)) {
            ++m_tracks[i].missCount;
            if (m_tracks[i].missCount > 0) {
                m_tracks[i].state = TrackState::Lost;
            }
        }
    }

    for (int i = 0; i < observations.size(); ++i) {
        if (!detectionMatched.value(i, false)
            && observations[i].confidence >= kNewTrackConfidence
            && !isDuplicateObservationOfMatchedTrack(observations[i], trackMatched, captureNs, nowNs)) {
            createTrack(observations[i], nowNs);
        }
    }

    m_tracks.erase(std::remove_if(m_tracks.begin(),
                                  m_tracks.end(),
                                  [](const Track &track) {
                                      return track.missCount > kMaxMissCount;
                                  }),
                   m_tracks.end());

    return predict(frameSize, nowNs);
}

QVector<AiDetectionOverlayItem> AiTrackTracker::predict(const QSize &frameSize, qint64 nowNs) const
{
    QVector<AiDetectionOverlayItem> output;
    if (!frameSize.isValid() || nowNs <= 0) {
        return output;
    }

    bool hasObservedTrack = false;
    for (const Track &track : m_tracks) {
        if (track.hitCount >= 1 && track.missCount == 0 && track.state != TrackState::Lost) {
            hasObservedTrack = true;
            break;
        }
    }

    for (const Track &track : m_tracks) {
        if (track.hitCount < 1) {
            continue;
        }
        if (hasObservedTrack && (track.missCount > 0 || track.state == TrackState::Lost)) {
            continue;
        }
        const AiDetectionOverlayItem item = toOverlayItem(track, frameSize, nowNs);
        if (item.normalizedRect.isValid() && !item.normalizedRect.isEmpty()) {
            output.push_back(item);
        }
    }

    std::sort(output.begin(), output.end(), [](const AiDetectionOverlayItem &lhs,
                                               const AiDetectionOverlayItem &rhs) {
        return lhs.confidence > rhs.confidence;
    });
    return output;
}

QVector<AiTrackTracker::Detection> AiTrackTracker::buildDetections(
    const QVector<AiDetectionOverlayItem> &items,
    const QSize &frameSize) const
{
    QVector<Detection> detections;
    const qreal frameWidth = qMax(1, frameSize.width());
    const qreal frameHeight = qMax(1, frameSize.height());
    detections.reserve(items.size());

    for (const AiDetectionOverlayItem &item : items) {
        const QRectF rect = item.normalizedRect.normalized();
        if (!rect.isValid() || rect.isEmpty() || item.confidence <= 0.0f) {
            continue;
        }
        Detection detection;
        detection.box.cx = rect.center().x() * frameWidth;
        detection.box.cy = rect.center().y() * frameHeight;
        detection.box.w = qMax<qreal>(1.0, rect.width() * frameWidth);
        detection.box.h = qMax<qreal>(1.0, rect.height() * frameHeight);
        detection.label = item.label;
        detection.confidence = item.confidence;
        detection.classId = item.classId;
        detection.zoomedPass = item.zoomedPass;
        detections.push_back(detection);
    }
    return detections;
}

QVector<AiTrackTracker::Match> AiTrackTracker::matchTracks(const QVector<Detection> &detections,
                                                           qint64 captureNs,
                                                           qint64 nowNs) const
{
    struct Candidate
    {
        int trackIndex = -1;
        int detectionIndex = -1;
        qreal score = 0.0;
    };

    QVector<Candidate> candidates;
    for (int ti = 0; ti < m_tracks.size(); ++ti) {
        const Track &track = m_tracks[ti];
        if (track.missCount > kMaxMissCount) {
            continue;
        }

        const Box predicted = predictBox(track, nowNs);
        const qreal delayS = qBound<qreal>(0.0, nsDeltaS(captureNs, nowNs), kMaxDelayCompensationS);
        for (int di = 0; di < detections.size(); ++di) {
            const Detection &detection = detections[di];
            if (!canAssociateClass(track.classId, detection.classId)) {
                continue;
            }

            Box detectionNow = detection.box;
            detectionNow.cx += track.vx * delayS;
            detectionNow.cy += track.vy * delayS;

            const qreal overlap = boxIou(predicted, detectionNow);
            const qreal distance = boxCenterDistance(predicted, detectionNow);
            const qreal sizeRef = qMax(predicted.w, predicted.h);
            const qreal distanceGate = qMax(kDistanceGateMinPx, sizeRef * kDistanceGateSizeScale);
            if (overlap < kIouGate && distance > distanceGate) {
                continue;
            }

            const qreal sameClassBonus = track.classId == detection.classId ? 0.05 : 0.0;
            candidates.push_back(Candidate{ti,
                                           di,
                                           overlap - 0.001 * distance + 0.1 * detection.confidence
                                               + sameClassBonus + targetPriorityBonus(detection.classId)});
        }
    }

    std::sort(candidates.begin(), candidates.end(), [](const Candidate &lhs, const Candidate &rhs) {
        return lhs.score > rhs.score;
    });

    QVector<bool> trackUsed(m_tracks.size(), false);
    QVector<bool> detectionUsed(detections.size(), false);
    QVector<Match> matches;
    for (const Candidate &candidate : candidates) {
        if (trackUsed.value(candidate.trackIndex, false)
            || detectionUsed.value(candidate.detectionIndex, false)) {
            continue;
        }
        trackUsed[candidate.trackIndex] = true;
        detectionUsed[candidate.detectionIndex] = true;
        matches.push_back(Match{candidate.trackIndex, candidate.detectionIndex});
    }
    return matches;
}

void AiTrackTracker::updateTrack(Track *track,
                                 const Detection &detection,
                                 qint64 captureNs,
                                 qint64 nowNs)
{
    if (!track) {
        return;
    }

    const Box predicted = predictBox(*track, nowNs);
    const qreal delayS = qBound<qreal>(0.0, nsDeltaS(captureNs, nowNs), kMaxDelayCompensationS);
    const qreal zcx = detection.box.cx + track->vx * delayS;
    const qreal zcy = detection.box.cy + track->vy * delayS;

    const qreal rx = softDeadband(zcx - predicted.cx);
    const qreal ry = softDeadband(zcy - predicted.cy);
    const qreal residual = qSqrt(rx * rx + ry * ry);
    const qreal speed = qSqrt(track->vx * track->vx + track->vy * track->vy);
    const bool fastMotion = residual > kFastResidualPx || speed > kFastSpeedPxS;

    qreal alpha = fastMotion ? kAlphaMove : kAlphaStatic;
    qreal beta = fastMotion ? kBetaMove : kBetaStatic;
    if (detection.confidence > 0.75f) {
        alpha += 0.10;
        beta += 0.03;
    } else if (detection.confidence < 0.45f) {
        alpha -= 0.15;
        beta -= 0.03;
    }
    alpha = qBound<qreal>(0.20, alpha, 0.90);
    beta = qBound<qreal>(0.01, beta, 0.25);

    const qreal updateDt = qBound<qreal>(1.0 / 120.0,
                                         nsDeltaS(track->lastUpdateNs, nowNs),
                                         0.100);
    track->box.cx = predicted.cx + alpha * rx;
    track->box.cy = predicted.cy + alpha * ry;
    track->vx = qBound<qreal>(-kMaxSpeedPxS, track->vx + beta * rx / updateDt, kMaxSpeedPxS);
    track->vy = qBound<qreal>(-kMaxSpeedPxS, track->vy + beta * ry / updateDt, kMaxSpeedPxS);

    qreal alphaSize = 0.25;
    if (detection.confidence > 0.75f) {
        alphaSize = 0.35;
    } else if (detection.confidence < 0.45f) {
        alphaSize = 0.15;
    }
    track->box.w += alphaSize * (detection.box.w - track->box.w);
    track->box.h += alphaSize * (detection.box.h - track->box.h);

    track->label = detection.label;
    track->classId = detection.classId;
    track->confidence = detection.confidence;
    track->zoomedPass = detection.zoomedPass;
    track->stateNs = nowNs;
    track->lastUpdateNs = nowNs;
    ++track->hitCount;
    track->missCount = 0;
    track->state = TrackState::Confirmed;
}

void AiTrackTracker::createTrack(const Detection &detection, qint64 nowNs)
{
    Track track;
    track.id = m_nextTrackId++;
    track.box = detection.box;
    track.classId = detection.classId;
    track.label = detection.label;
    track.confidence = detection.confidence;
    track.zoomedPass = detection.zoomedPass;
    track.stateNs = nowNs;
    track.lastUpdateNs = nowNs;
    track.hitCount = 1;
    track.state = detection.confidence >= 0.60f ? TrackState::Confirmed : TrackState::Tentative;
    m_tracks.push_back(track);
}

bool AiTrackTracker::isDuplicateObservationOfMatchedTrack(const Detection &detection,
                                                          const QVector<bool> &trackMatched,
                                                          qint64 captureNs,
                                                          qint64 nowNs) const
{
    const qreal delayS = qBound<qreal>(0.0, nsDeltaS(captureNs, nowNs), kMaxDelayCompensationS);
    for (int ti = 0; ti < m_tracks.size(); ++ti) {
        if (!trackMatched.value(ti, false)) {
            continue;
        }
        const Track &track = m_tracks[ti];
        if (!canAssociateClass(track.classId, detection.classId)) {
            continue;
        }

        Box detectionNow = detection.box;
        detectionNow.cx += track.vx * delayS;
        detectionNow.cy += track.vy * delayS;

        const Box predicted = predictBox(track, nowNs);
        const qreal overlap = boxIou(predicted, detectionNow);
        const qreal distance = boxCenterDistance(predicted, detectionNow);
        const qreal sizeRef = qMax(predicted.w, predicted.h);
        const qreal distanceGate = qMax(kDuplicateDistanceGateMinPx,
                                        sizeRef * kDuplicateDistanceGateSizeScale);
        if (overlap >= kDuplicateIouGate || distance <= distanceGate) {
            return true;
        }
    }
    return false;
}

AiTrackTracker::Box AiTrackTracker::predictBox(const Track &track, qint64 nowNs) const
{
    const qreal dt = qBound<qreal>(0.0, nsDeltaS(track.stateNs, nowNs), kMaxPredictS);
    Box box = track.box;
    box.cx += track.vx * dt;
    box.cy += track.vy * dt;
    return box;
}

AiDetectionOverlayItem AiTrackTracker::toOverlayItem(const Track &track,
                                                     const QSize &frameSize,
                                                     qint64 nowNs) const
{
    const Box predicted = predictBox(track, nowNs);
    AiDetectionOverlayItem item;
    item.normalizedRect = normalizedRectForBox(predicted, frameSize);
    item.label = track.label;
    item.confidence = track.missCount > 0 ? track.confidence * 0.70f : track.confidence;
    item.classId = track.classId;
    item.zoomedPass = track.zoomedPass;
    item.tracked = true;
    item.predictedTrack = track.missCount > 0 || track.state == TrackState::Lost;
    item.trackId = track.id;
    item.trackHitCount = track.hitCount;
    item.trackMissCount = track.missCount;
    item.trackVelocityPxS = QPointF(track.vx, track.vy);
    item.trackStateNs = nowNs;
    return item;
}
