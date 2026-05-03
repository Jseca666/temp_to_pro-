#ifndef AITARGETSELECTOR_H
#define AITARGETSELECTOR_H

#include "aidetectiontypes.h"

#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>

class AiTargetSelector
{
public:
    struct Weights
    {
        qreal sameEnemyContinuity = 5000.0;
        qreal sameTrackIdentity = 9000.0;
        qreal sameEnemyVeryClose = 1000.0;
        qreal sameEnemyTrackProximity = 3500.0;
        qreal sameEnemyIou = 2200.0;
        qreal uiPriorityStep = 6000.0;
        qreal crosshairProximity = 1600.0;
        qreal boxArea = 450.0;
    };

    struct LockState
    {
        QRectF rect;
        QPointF aimPoint = QPointF(0.5, 0.5);
        QString label;
        int classId = -1;
        int trackId = -1;
        int age = 0;
        int missedFrames = 0;
        qreal missingMs = 0.0;
        qreal retargetAfterMissingMs = 0.0;

        bool hasLock() const { return classId >= 0 && !label.isEmpty(); }
    };

    struct Candidate
    {
        int index = -1;
        AiDetectionOverlayItem detection;
        QPointF aimPoint = QPointF(0.5, 0.5);
        QPointF error;
        qreal score = 0.0;
        int priorityRank = 999;
        QString label;
        qreal confidenceMultiplier = 0.0;
        qreal normalizedArea = 0.0;
        qreal crosshairCenterDistance = 0.0;
        qreal lockedIou = 0.0;
        qreal lockedAimDistance = 999.0;
        qreal lockedAssociationScore = 0.0;
        bool sameLockTarget = false;
        bool nearLockedTarget = false;
        bool likelyDifferentTarget = false;
    };

    static Candidate select(const AiOverlayState &state,
                            const QStringList &priority,
                            const LockState &lock,
                            const Weights &weights = Weights());

    static QString classLabelForId(int classId);
    static QString normalizedLabel(const AiDetectionOverlayItem &detection);
    static QPointF aimPointFor(const AiDetectionOverlayItem &detection);
    static int priorityRankFor(const AiDetectionOverlayItem &detection, const QStringList &priority);
    static qreal intersectionOverUnion(const QRectF &a, const QRectF &b);
    static bool labelsShareTargetFamily(const QString &a, const QString &b);
};

#endif // AITARGETSELECTOR_H
