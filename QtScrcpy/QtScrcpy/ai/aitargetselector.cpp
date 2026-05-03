#include "aitargetselector.h"

#include <QVector>

#include <QtGlobal>
#include <QtMath>

namespace {

qreal pointDistance(const QPointF &a, const QPointF &b)
{
    const qreal dx = a.x() - b.x();
    const qreal dy = a.y() - b.y();
    return qSqrt(dx * dx + dy * dy);
}

qreal rectArea(const QRectF &rect)
{
    const QRectF normalized = rect.normalized();
    return qMax<qreal>(0.0, normalized.width()) * qMax<qreal>(0.0, normalized.height());
}

qreal rectDiagonal(const QRectF &rect)
{
    const QRectF normalized = rect.normalized();
    return qSqrt(normalized.width() * normalized.width()
                 + normalized.height() * normalized.height());
}

QString targetFamilyForLabel(const QString &label)
{
    if (label == QStringLiteral("e_head")
        || label == QStringLiteral("bachangtou")
        || label == QStringLiteral("enemy")
        || label == QStringLiteral("bachang")) {
        return QStringLiteral("opponent");
    }
    return label;
}

bool isOpponentLabel(const QString &label)
{
    return targetFamilyForLabel(label) == QStringLiteral("opponent");
}

bool isBodyLabel(const QString &label)
{
    return label == QStringLiteral("enemy") || label == QStringLiteral("bachang");
}

bool isHeadLabel(const QString &label)
{
    return label == QStringLiteral("e_head") || label == QStringLiteral("bachangtou");
}

QPointF rectCenter(const QRectF &rect)
{
    const QRectF normalized = rect.normalized();
    return normalized.center();
}

bool bodyBodyAssociation(const QRectF &a, const QRectF &b)
{
    const QRectF ar = a.normalized();
    const QRectF br = b.normalized();
    const qreal overlap = AiTargetSelector::intersectionOverUnion(ar, br);
    const qreal distance = pointDistance(ar.center(), br.center());
    const qreal distanceGate = qMax<qreal>(0.035, qMax(rectDiagonal(ar), rectDiagonal(br)) * 0.60);
    return overlap >= 0.18 || distance <= distanceGate;
}

qreal headBodyAssociationScore(const QRectF &head, const QRectF &body)
{
    const QRectF hr = head.normalized();
    const QRectF br = body.normalized();
    if (!hr.isValid() || hr.isEmpty() || !br.isValid() || br.isEmpty()) {
        return -1.0;
    }

    const QPointF headCenter = hr.center();
    const qreal left = br.left() - br.width() * 0.22;
    const qreal right = br.right() + br.width() * 0.22;
    const qreal top = br.top() - br.height() * 0.16;
    const qreal bottom = br.top() + br.height() * 0.54;
    if (headCenter.x() < left || headCenter.x() > right
        || headCenter.y() < top || headCenter.y() > bottom) {
        return -1.0;
    }

    const qreal bodyHeight = qMax<qreal>(br.height(), 1e-5);
    const qreal bodyWidth = qMax<qreal>(br.width(), 1e-5);
    const qreal headHeightRatio = hr.height() / bodyHeight;
    const qreal headWidthRatio = hr.width() / bodyWidth;
    if (headHeightRatio < 0.045 || headHeightRatio > 0.62
        || headWidthRatio < 0.045 || headWidthRatio > 0.72) {
        return -1.0;
    }

    const QPointF expected(br.center().x(), br.top() + br.height() * 0.24);
    const qreal distance = pointDistance(headCenter, expected);
    const qreal distanceScale = qMax<qreal>(0.035, rectDiagonal(br) * 0.45);
    return qBound<qreal>(0.0, 1.0 - distance / distanceScale, 1.0);
}

bool headHeadAssociation(const QRectF &a, const QRectF &b)
{
    const QRectF ar = a.normalized();
    const QRectF br = b.normalized();
    const qreal overlap = AiTargetSelector::intersectionOverUnion(ar, br);
    const qreal distance = pointDistance(ar.center(), br.center());
    const qreal distanceGate = qMax<qreal>(0.025, qMax(rectDiagonal(ar), rectDiagonal(br)) * 0.75);
    return overlap >= 0.10 || distance <= distanceGate;
}

qreal detectionHoldPenalty(const AiDetectionOverlayItem &detection)
{
    if (!detection.frameHeld) {
        return 0.0;
    }
    return 0.18 + qMin(4, qMax(0, detection.frameHoldFrames)) * 0.06;
}

struct PersonGroup
{
    QVector<int> indices;
    QVector<AiDetectionOverlayItem> detections;
    QVector<QString> labels;
    int bodySlot = -1;
    int headSlot = -1;
};

void rememberBestSlot(const QVector<AiDetectionOverlayItem> &detections,
                      const QVector<QString> &labels,
                      int *slot,
                      bool (*predicate)(const QString &),
                      int candidateSlot)
{
    if (!slot || candidateSlot < 0 || candidateSlot >= detections.size()
        || !predicate(labels.value(candidateSlot))) {
        return;
    }
    if (*slot < 0
        || detections.at(candidateSlot).confidence > detections.at(*slot).confidence
        || (detections.at(candidateSlot).confidence == detections.at(*slot).confidence
            && rectArea(detections.at(candidateSlot).normalizedRect)
                > rectArea(detections.at(*slot).normalizedRect))) {
        *slot = candidateSlot;
    }
}

bool detectionMatchesGroup(const AiDetectionOverlayItem &detection,
                           const QString &label,
                           const PersonGroup &group)
{
    for (int i = 0; i < group.detections.size(); ++i) {
        const AiDetectionOverlayItem &existing = group.detections.at(i);
        const QString existingLabel = group.labels.value(i);
        if (detection.trackId >= 0 && existing.trackId >= 0 && detection.trackId == existing.trackId) {
            return true;
        }
        if (!AiTargetSelector::labelsShareTargetFamily(label, existingLabel)) {
            continue;
        }
        if (isBodyLabel(label) && isBodyLabel(existingLabel)
            && bodyBodyAssociation(detection.normalizedRect, existing.normalizedRect)) {
            return true;
        }
        if (isHeadLabel(label) && isHeadLabel(existingLabel)
            && headHeadAssociation(detection.normalizedRect, existing.normalizedRect)) {
            return true;
        }
        if (isHeadLabel(label) && isBodyLabel(existingLabel)
            && headBodyAssociationScore(detection.normalizedRect, existing.normalizedRect) >= 0.0) {
            return true;
        }
        if (isBodyLabel(label) && isHeadLabel(existingLabel)
            && headBodyAssociationScore(existing.normalizedRect, detection.normalizedRect) >= 0.0) {
            return true;
        }
    }

    return false;
}

void appendToGroup(PersonGroup *group,
                   int index,
                   const AiDetectionOverlayItem &detection,
                   const QString &label)
{
    if (!group) {
        return;
    }
    const int slot = group->detections.size();
    group->indices.append(index);
    group->detections.append(detection);
    group->labels.append(label);
    rememberBestSlot(group->detections, group->labels, &group->bodySlot, isBodyLabel, slot);
    rememberBestSlot(group->detections, group->labels, &group->headSlot, isHeadLabel, slot);
}

int chooseAnchorSlot(const PersonGroup &group, const AiTargetSelector::LockState &lock)
{
    if (lock.trackId >= 0) {
        for (int i = 0; i < group.detections.size(); ++i) {
            if (group.detections.at(i).trackId == lock.trackId) {
                return i;
            }
        }
    }
    if (group.bodySlot >= 0) {
        return group.bodySlot;
    }
    if (group.headSlot >= 0) {
        return group.headSlot;
    }
    return group.detections.isEmpty() ? -1 : 0;
}

bool rawHeadMatchesGroup(const AiDetectionOverlayItem &raw,
                         const PersonGroup &group,
                         qreal *score)
{
    const QString rawLabel = AiTargetSelector::normalizedLabel(raw);
    if (!isHeadLabel(rawLabel)
        || !raw.normalizedRect.isValid()
        || raw.normalizedRect.isEmpty()
        || raw.confidence <= 0.0f) {
        return false;
    }

    qreal best = -1.0;
    for (int i = 0; i < group.detections.size(); ++i) {
        const AiDetectionOverlayItem &item = group.detections.at(i);
        const QString label = group.labels.value(i);
        qreal candidateScore = -1.0;
        if (isBodyLabel(label)) {
            candidateScore = headBodyAssociationScore(raw.normalizedRect, item.normalizedRect);
        } else if (isHeadLabel(label) && headHeadAssociation(raw.normalizedRect, item.normalizedRect)) {
            const qreal overlap = AiTargetSelector::intersectionOverUnion(
                raw.normalizedRect.normalized(), item.normalizedRect.normalized());
            const qreal distance = pointDistance(raw.normalizedRect.normalized().center(),
                                                 item.normalizedRect.normalized().center());
            candidateScore = qBound<qreal>(0.0, overlap + (0.08 - distance) * 4.0, 1.0);
        }
        if (candidateScore > best) {
            best = candidateScore;
        }
    }

    if (best < 0.0) {
        return false;
    }
    if (score) {
        *score = best + qBound<qreal>(0.0, raw.confidence, 1.0) - detectionHoldPenalty(raw);
    }
    return true;
}

QPointF bestAimPointForGroup(const AiOverlayState &state,
                             const PersonGroup &group,
                             const AiDetectionOverlayItem &anchor)
{
    int bestRawIndex = -1;
    qreal bestRawScore = -999.0;
    bool bestRawHeld = true;
    for (int i = 0; i < state.rawDetections.size(); ++i) {
        const AiDetectionOverlayItem &raw = state.rawDetections.at(i);
        qreal score = -999.0;
        if (!rawHeadMatchesGroup(raw, group, &score)) {
            continue;
        }
        const bool rawHeld = raw.frameHeld;
        if (bestRawIndex < 0
            || (bestRawHeld && !rawHeld)
            || (bestRawHeld == rawHeld && score > bestRawScore)) {
            bestRawScore = score;
            bestRawIndex = i;
            bestRawHeld = rawHeld;
        }
    }

    if (bestRawIndex >= 0) {
        return rectCenter(state.rawDetections.at(bestRawIndex).normalizedRect);
    }
    if (group.headSlot >= 0) {
        return rectCenter(group.detections.at(group.headSlot).normalizedRect);
    }
    return AiTargetSelector::aimPointFor(anchor);
}

bool betterByPersonProximity(const AiTargetSelector::Candidate &candidate,
                             const AiTargetSelector::Candidate &best)
{
    if (best.index < 0) {
        return true;
    }
    constexpr qreal kDistanceEpsilon = 1e-5;
    if (candidate.crosshairCenterDistance < best.crosshairCenterDistance - kDistanceEpsilon) {
        return true;
    }
    if (candidate.crosshairCenterDistance > best.crosshairCenterDistance + kDistanceEpsilon) {
        return false;
    }

    if (candidate.priorityRank != best.priorityRank) {
        return candidate.priorityRank < best.priorityRank;
    }

    constexpr qreal kConfidenceEpsilon = 0.02;
    if (candidate.confidenceMultiplier > best.confidenceMultiplier + kConfidenceEpsilon) {
        return true;
    }
    if (candidate.confidenceMultiplier + kConfidenceEpsilon < best.confidenceMultiplier) {
        return false;
    }

    constexpr qreal kAreaEpsilon = 1e-6;
    if (candidate.normalizedArea > best.normalizedArea + kAreaEpsilon) {
        return true;
    }
    if (candidate.normalizedArea + kAreaEpsilon < best.normalizedArea) {
        return false;
    }

    return candidate.score > best.score;
}

bool betterLockedCandidate(const AiTargetSelector::Candidate &candidate,
                           const AiTargetSelector::Candidate &best)
{
    if (best.index < 0) {
        return true;
    }

    constexpr qreal kAssociationEpsilon = 250.0;
    if (candidate.lockedAssociationScore > best.lockedAssociationScore + kAssociationEpsilon) {
        return true;
    }
    if (candidate.lockedAssociationScore + kAssociationEpsilon < best.lockedAssociationScore) {
        return false;
    }

    return betterByPersonProximity(candidate, best);
}

} // namespace

AiTargetSelector::Candidate AiTargetSelector::select(const AiOverlayState &state,
                                                     const QStringList &priority,
                                                     const LockState &lock,
                                                     const Weights &weights)
{
    Candidate best;
    Candidate bestLocked;
    QVector<Candidate> candidates;
    const QPointF frameCenter(0.5, 0.5);
    const bool hasLock = lock.hasLock();
    const bool suppressRetargetForLock = hasLock
        && lock.retargetAfterMissingMs > 0.0
        && lock.missingMs <= lock.retargetAfterMissingMs;

    QVector<PersonGroup> groups;
    for (int i = 0; i < state.detections.size(); ++i) {
        const AiDetectionOverlayItem &detection = state.detections.at(i);
        if (!detection.normalizedRect.isValid() || detection.confidence <= 0.0f) {
            continue;
        }
        if (detection.predictedTrack) {
            continue;
        }

        const QString label = normalizedLabel(detection);
        if (label == QStringLiteral("teammate")) {
            continue;
        }
        if (!isOpponentLabel(label)) {
            PersonGroup group;
            appendToGroup(&group, i, detection, label);
            groups.append(group);
            continue;
        }

        int bestGroupIndex = -1;
        for (int groupIndex = 0; groupIndex < groups.size(); ++groupIndex) {
            if (detectionMatchesGroup(detection,
                                      label,
                                      groups.at(groupIndex))) {
                bestGroupIndex = groupIndex;
                break;
            }
        }
        if (bestGroupIndex < 0) {
            PersonGroup group;
            appendToGroup(&group, i, detection, label);
            groups.append(group);
        } else {
            appendToGroup(&groups[bestGroupIndex], i, detection, label);
        }
    }

    for (const PersonGroup &group : groups) {
        const int anchorSlot = chooseAnchorSlot(group, lock);
        if (anchorSlot < 0 || anchorSlot >= group.detections.size()) {
            continue;
        }
        const int anchorIndex = group.indices.value(anchorSlot, -1);
        const AiDetectionOverlayItem &detection = group.detections.at(anchorSlot);
        const QString label = group.labels.value(anchorSlot);
        Candidate candidate;
        candidate.index = anchorIndex;
        candidate.detection = detection;
        candidate.label = label;
        candidate.priorityRank = 999;
        candidate.confidenceMultiplier = 0.0;
        candidate.normalizedArea = 0.0;
        for (int groupSlot = 0; groupSlot < group.detections.size(); ++groupSlot) {
            candidate.priorityRank = qMin(candidate.priorityRank,
                                          priorityRankFor(group.detections.at(groupSlot), priority));
            candidate.confidenceMultiplier = qMax<qreal>(
                candidate.confidenceMultiplier,
                qBound<qreal>(0.0, group.detections.at(groupSlot).confidence, 1.0));
            candidate.normalizedArea = qMax<qreal>(
                candidate.normalizedArea,
                qBound<qreal>(0.0, rectArea(group.detections.at(groupSlot).normalizedRect), 1.0));
        }
        candidate.aimPoint = bestAimPointForGroup(state, group, detection);
        candidate.error = candidate.aimPoint - frameCenter;
        candidate.crosshairCenterDistance = pointDistance(candidate.aimPoint, frameCenter);

        const bool sameTargetFamily = hasLock && labelsShareTargetFamily(label, lock.label);
        bool sameTrackId = false;
        candidate.lockedIou = 0.0;
        for (const AiDetectionOverlayItem &groupDetection : group.detections) {
            sameTrackId = sameTrackId
                || (hasLock
                    && lock.trackId >= 0
                    && groupDetection.trackId >= 0
                    && groupDetection.trackId == lock.trackId);
            if (hasLock) {
                candidate.lockedIou = qMax(candidate.lockedIou,
                                           intersectionOverUnion(groupDetection.normalizedRect, lock.rect));
            }
        }
        candidate.lockedAimDistance = hasLock ? pointDistance(candidate.aimPoint, lock.aimPoint) : 999.0;
        const qreal detectionDiag = qSqrt(detection.normalizedRect.width() * detection.normalizedRect.width()
                                          + detection.normalizedRect.height() * detection.normalizedRect.height());
        const qreal stickyAimGate = qBound<qreal>(
            lock.age >= 12 ? 0.045 : 0.050,
            detectionDiag * (lock.age >= 12 ? 0.72 : 0.85) + 0.014,
            lock.age >= 12 ? 0.060 : 0.080);
        const qreal stickyIouGate = lock.age >= 12 ? 0.025 : 0.04;
        candidate.nearLockedTarget =
            hasLock && (candidate.lockedIou > stickyIouGate || candidate.lockedAimDistance < stickyAimGate);
        candidate.sameLockTarget =
            sameTrackId || (candidate.nearLockedTarget && sameTargetFamily);
        candidate.likelyDifferentTarget =
            hasLock && !sameTrackId && (!sameTargetFamily || !candidate.nearLockedTarget);

        const qreal priorityScore = candidate.priorityRank < priority.size()
            ? static_cast<qreal>(priority.size() - candidate.priorityRank) * weights.uiPriorityStep
            : 0.0;
        const qreal areaScore = qSqrt(candidate.normalizedArea) * weights.boxArea;
        constexpr qreal kMaxNormalizedCrosshairDistance = 0.70710678118;
        const qreal crosshairScore = qBound<qreal>(
            0.0,
            1.0 - candidate.crosshairCenterDistance / kMaxNormalizedCrosshairDistance,
            1.0)
            * weights.crosshairProximity;
        qreal sameEnemyScore = 0.0;
        if (candidate.sameLockTarget) {
            const qreal trackDistanceScore = qBound<qreal>(0.0,
                                                           1.0 - candidate.lockedAimDistance
                                                               / qMax<qreal>(stickyAimGate, 1e-4),
                                                           1.0)
                * weights.sameEnemyTrackProximity;
            const qreal trackIouScore = qBound<qreal>(0.0, candidate.lockedIou / 0.35, 1.0)
                * weights.sameEnemyIou;
            candidate.lockedAssociationScore = trackDistanceScore + trackIouScore;
            if (sameTrackId) {
                candidate.lockedAssociationScore += weights.sameTrackIdentity;
                sameEnemyScore += weights.sameTrackIdentity;
            }
            sameEnemyScore += weights.sameEnemyContinuity;
            sameEnemyScore += candidate.lockedAssociationScore;
            if (candidate.lockedAimDistance < 0.08 || candidate.lockedIou > 0.12) {
                sameEnemyScore += weights.sameEnemyVeryClose;
            }
        }

        candidate.score =
            (sameEnemyScore + priorityScore + crosshairScore + areaScore)
            * candidate.confidenceMultiplier;
        candidates.append(candidate);
    }

    if (candidates.isEmpty()) {
        return Candidate();
    }

    best = Candidate();
    bestLocked = Candidate();
    for (const Candidate &candidate : candidates) {
        if (betterByPersonProximity(candidate, best)) {
            best = candidate;
        }
        if (candidate.sameLockTarget) {
            if (betterLockedCandidate(candidate, bestLocked)) {
                bestLocked = candidate;
            }
        }
    }

    if (bestLocked.index >= 0) {
        return bestLocked;
    }
    if (suppressRetargetForLock) {
        return Candidate();
    }
    return best;
}

QString AiTargetSelector::classLabelForId(int classId)
{
    switch (classId) {
    case 0:
        return QStringLiteral("enemy");
    case 1:
        return QStringLiteral("e_head");
    case 2:
        return QStringLiteral("teammate");
    case 3:
        return QStringLiteral("xiaobing");
    case 4:
        return QStringLiteral("daodi");
    case 5:
        return QStringLiteral("bachang");
    case 6:
        return QStringLiteral("bachangtou");
    default:
        return QString();
    }
}

QString AiTargetSelector::normalizedLabel(const AiDetectionOverlayItem &detection)
{
    const QString classLabel = classLabelForId(detection.classId);
    if (!classLabel.isEmpty()) {
        return classLabel;
    }
    return detection.label.trimmed();
}

QPointF AiTargetSelector::aimPointFor(const AiDetectionOverlayItem &detection)
{
    const QRectF rect = detection.normalizedRect;
    const QString label = normalizedLabel(detection);
    qreal yRatio = 0.50;
    if (label == QStringLiteral("enemy") || label == QStringLiteral("bachang")) {
        yRatio = 0.30;
    } else if (label == QStringLiteral("xiaobing")) {
        yRatio = 0.38;
    } else if (label == QStringLiteral("daodi")) {
        yRatio = 0.45;
    }
    return QPointF(qBound<qreal>(0.0, rect.center().x(), 1.0),
                   qBound<qreal>(0.0, rect.top() + rect.height() * yRatio, 1.0));
}

int AiTargetSelector::priorityRankFor(const AiDetectionOverlayItem &detection, const QStringList &priority)
{
    const int rank = priority.indexOf(normalizedLabel(detection));
    return rank >= 0 ? rank : 999;
}

qreal AiTargetSelector::intersectionOverUnion(const QRectF &a, const QRectF &b)
{
    const QRectF inter = a.intersected(b);
    const qreal interArea = qMax<qreal>(0.0, inter.width()) * qMax<qreal>(0.0, inter.height());
    const qreal unionArea = qMax<qreal>(0.0, a.width()) * qMax<qreal>(0.0, a.height())
        + qMax<qreal>(0.0, b.width()) * qMax<qreal>(0.0, b.height())
        - interArea;
    if (unionArea <= 1e-8) {
        return 0.0;
    }
    return interArea / unionArea;
}

bool AiTargetSelector::labelsShareTargetFamily(const QString &a, const QString &b)
{
    return !a.isEmpty() && !b.isEmpty() && targetFamilyForLabel(a) == targetFamilyForLabel(b);
}
