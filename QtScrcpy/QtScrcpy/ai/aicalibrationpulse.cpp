#include "aicalibrationpulse.h"

#include "aicontrolsettings.h"

#include <QtGlobal>
#include <QtMath>

namespace {

QString formatPoint(const QPointF &point, int precision)
{
    return QStringLiteral("%1,%2")
        .arg(point.x(), 0, 'f', precision)
        .arg(point.y(), 0, 'f', precision);
}

qreal pointLength(const QPointF &point)
{
    return qSqrt(point.x() * point.x() + point.y() * point.y());
}

bool finitePoint(const QPointF &point)
{
    return qIsFinite(point.x()) && qIsFinite(point.y());
}

} // namespace

AiCalibrationPulse::Snapshot AiCalibrationPulse::snapshot() const
{
    Snapshot snap;
    snap.active = m_active;
    snap.fingerDown = m_fingerDown;
    snap.anchorNorm = m_anchorNorm;
    snap.frameSize = m_frameSize;
    snap.matrixText = m_matrixText;
    snap.quality = m_quality;
    snap.matrixColX = m_matrixColX;
    snap.matrixColY = m_matrixColY;
    snap.matrixReady = m_matrixReady;
    return snap;
}

void AiCalibrationPulse::begin(const BeginConfig &config)
{
    m_anchorNorm = config.anchorNorm;
    m_anchorNorm.setX(qBound<qreal>(0.02, m_anchorNorm.x(), 0.98));
    m_anchorNorm.setY(qBound<qreal>(0.02, m_anchorNorm.y(), 0.98));

    const qreal halfWidth = qBound<qreal>(0.04, config.halfWidth, 0.46);
    const qreal halfHeight = qBound<qreal>(0.04, config.halfHeight, 0.46);
    m_pulseNorm = qBound<qreal>(0.006, qMin<qreal>(0.018, qMin(halfWidth, halfHeight) * 0.18), 0.018);
    m_frameSize = config.frameSize;
    m_stepIndex = 0;
    m_fingerDown = false;
    resetEstimate();
    m_active = true;
}

AiCalibrationPulse::AdvanceResult AiCalibrationPulse::advance(const AiOverlayState &state)
{
    AdvanceResult result;
    if (!m_active) {
        return result;
    }

    constexpr int kTotalSteps =
        AiControlSettings::kAiCalibrationStepsPerDirection
        * AiControlSettings::kAiCalibrationDirectionCount
        * AiControlSettings::kAiCalibrationCycleCount;
    if (m_stepIndex >= kTotalSteps) {
        result.complete = true;
        return result;
    }

    const int direction = (m_stepIndex / AiControlSettings::kAiCalibrationStepsPerDirection)
        % AiControlSettings::kAiCalibrationDirectionCount;
    const int phase = m_stepIndex % AiControlSettings::kAiCalibrationStepsPerDirection;

    TouchAction action = TouchAction::Move;
    int nextDelayMs = 40;
    QPointF offset;
    switch (phase) {
    case 0:
        action = TouchAction::Down;
        nextDelayMs = 50;
        offset = QPointF();
        break;
    case 1:
        action = TouchAction::Move;
        nextDelayMs = 110;
        offset = stepOffset(m_stepIndex);
        break;
    case 2:
        action = TouchAction::Move;
        nextDelayMs = 50;
        offset = QPointF();
        break;
    case 3:
    default:
        action = TouchAction::Up;
        nextDelayMs = 170;
        offset = QPointF();
        break;
    }

    const QString name = stepName(m_stepIndex);
    if (phase == 1) {
        result.logs += recordPreSample(state, direction, name);
    } else if (phase == 2) {
        bool matrixChanged = false;
        result.logs += recordPostSample(state, direction, name, &matrixChanged);
        result.matrixChanged = matrixChanged;
    }

    QPointF targetNorm = m_anchorNorm + offset;
    targetNorm.setX(qBound<qreal>(0.0, targetNorm.x(), 1.0));
    targetNorm.setY(qBound<qreal>(0.0, targetNorm.y(), 1.0));
    result.command = TouchCommand{true, action, targetNorm, m_frameSize, name, nextDelayMs};
    ++m_stepIndex;
    return result;
}

AiCalibrationPulse::TouchCommand AiCalibrationPulse::abortCommand() const
{
    if (!m_fingerDown || !m_frameSize.isValid()) {
        return TouchCommand();
    }
    return TouchCommand{true, TouchAction::Up, m_anchorNorm, m_frameSize, QStringLiteral("abort"), 0};
}

void AiCalibrationPulse::markPosted(TouchAction action)
{
    m_fingerDown = action != TouchAction::Up;
}

void AiCalibrationPulse::stop()
{
    m_active = false;
    m_fingerDown = false;
    m_stepIndex = 0;
    m_frameSize = QSize();
}

void AiCalibrationPulse::resetEstimate()
{
    m_preReady = false;
    m_preErrorPx = QPointF();
    m_preRawErrorPx = QPointF();
    m_preVelocityPxS = QPointF();
    m_preFilterResidualPx = 0.0;
    m_preAimPoint = QPointF();
    m_preTargetLabel.clear();
    m_preTargetClassId = -1;
    m_preConfidence = 0.0f;
    m_responses[0].clear();
    m_responses[1].clear();
    m_rejectedCount[0] = 0;
    m_rejectedCount[1] = 0;
    m_matrixText.clear();
    m_quality = QStringLiteral("wait");
    m_matrixColX = QPointF();
    m_matrixColY = QPointF();
    m_matrixReady = false;
}

void AiCalibrationPulse::setMatrixEstimate(const QString &quality, const QPointF &colX, const QPointF &colY)
{
    const bool usableQuality = quality == QStringLiteral("good") || quality == QStringLiteral("warn");
    if (!usableQuality || !finitePoint(colX) || !finitePoint(colY)) {
        return;
    }

    const qreal det = colX.x() * colY.y() - colY.x() * colX.y();
    if (colX.x() <= 350.0 || colY.y() <= 350.0 || det <= 120000.0) {
        return;
    }

    const qreal crossX = qAbs(colX.y()) / qMax<qreal>(1.0, qAbs(colX.x()));
    const qreal crossY = qAbs(colY.x()) / qMax<qreal>(1.0, qAbs(colY.y()));
    if (crossX >= 1.20 || crossY >= 1.20) {
        return;
    }

    m_matrixColX = colX;
    m_matrixColY = colY;
    m_quality = quality;
    m_matrixReady = true;
    m_matrixText =
        QStringLiteral("calibB [[%1,%2],[%3,%4]] loaded det %5 cross %6/%7 calibQ %8")
            .arg(colX.x(), 0, 'f', 1)
            .arg(colY.x(), 0, 'f', 1)
            .arg(colX.y(), 0, 'f', 1)
            .arg(colY.y(), 0, 'f', 1)
            .arg(det, 0, 'f', 1)
            .arg(crossX, 0, 'f', 2)
            .arg(crossY, 0, 'f', 2)
            .arg(quality);
}

QString AiCalibrationPulse::actionText(TouchAction action)
{
    switch (action) {
    case TouchAction::Down:
        return QStringLiteral("down");
    case TouchAction::Move:
        return QStringLiteral("move");
    case TouchAction::Up:
        return QStringLiteral("up");
    }
    return QStringLiteral("unknown");
}

QPointF AiCalibrationPulse::stepOffset(int stepIndex) const
{
    const int direction = (stepIndex / AiControlSettings::kAiCalibrationStepsPerDirection)
        % AiControlSettings::kAiCalibrationDirectionCount;
    switch (direction) {
    case 0:
        return QPointF(m_pulseNorm, 0.0);
    case 1:
        return QPointF(-m_pulseNorm, 0.0);
    case 2:
        return QPointF(0.0, m_pulseNorm);
    case 3:
    default:
        return QPointF(0.0, -m_pulseNorm);
    }
}

QString AiCalibrationPulse::stepName(int stepIndex) const
{
    const int pulseIndex = stepIndex / AiControlSettings::kAiCalibrationStepsPerDirection;
    const int cycle = pulseIndex / AiControlSettings::kAiCalibrationDirectionCount;
    const int direction = pulseIndex % AiControlSettings::kAiCalibrationDirectionCount;
    const int phase = stepIndex % AiControlSettings::kAiCalibrationStepsPerDirection;
    QString directionText;
    switch (direction) {
    case 0:
        directionText = QStringLiteral("x+");
        break;
    case 1:
        directionText = QStringLiteral("x-");
        break;
    case 2:
        directionText = QStringLiteral("y+");
        break;
    case 3:
    default:
        directionText = QStringLiteral("y-");
        break;
    }

    QString phaseText;
    switch (phase) {
    case 0:
        phaseText = QStringLiteral("down");
        break;
    case 1:
        phaseText = QStringLiteral("pulse");
        break;
    case 2:
        phaseText = QStringLiteral("return");
        break;
    case 3:
    default:
        phaseText = QStringLiteral("up");
        break;
    }
    return QStringLiteral("c%1/%2/%3").arg(cycle + 1).arg(directionText, phaseText);
}

QPointF AiCalibrationPulse::columnMean(int axis) const
{
    if (axis < 0 || axis > 1 || m_responses[axis].isEmpty()) {
        return QPointF();
    }

    QPointF sum;
    for (const QPointF &sample : m_responses[axis]) {
        sum += sample;
    }
    return sum / static_cast<qreal>(m_responses[axis].size());
}

qreal AiCalibrationPulse::columnSpread(int axis, const QPointF &mean) const
{
    if (axis < 0 || axis > 1 || m_responses[axis].size() < 2) {
        return 0.0;
    }

    qreal sumSq = 0.0;
    for (const QPointF &sample : m_responses[axis]) {
        const QPointF delta = sample - mean;
        sumSq += delta.x() * delta.x() + delta.y() * delta.y();
    }
    const qreal rms = qSqrt(sumSq / static_cast<qreal>(m_responses[axis].size()));
    const qreal main = axis == 0 ? qAbs(mean.x()) : qAbs(mean.y());
    return rms / qMax<qreal>(1.0, main);
}

QPointF AiCalibrationPulse::calibrationErrorPx(const AiControlDryRunState &control) const
{
    if (finitePoint(control.filteredErrorPx)) {
        return control.filteredErrorPx;
    }
    return control.errorPx;
}

qreal AiCalibrationPulse::filterResidualPx(const AiControlDryRunState &control) const
{
    const QPointF filtered = calibrationErrorPx(control);
    if (!finitePoint(control.errorPx) || !finitePoint(filtered)) {
        return 0.0;
    }
    return pointLength(control.errorPx - filtered);
}

QString AiCalibrationPulse::sampleRejectReason(const AiOverlayState &state,
                                               int direction,
                                               const QPointF &deltaErrorPx,
                                               const QPointF &responseColumn) const
{
    const AiControlDryRunState &control = state.control;
    if (m_preConfidence < AiControlSettings::kAiCalibrationMinConfidence
        || control.targetConfidence < AiControlSettings::kAiCalibrationMinConfidence) {
        return QStringLiteral("low-conf %1/%2")
            .arg(static_cast<double>(m_preConfidence), 0, 'f', 2)
            .arg(static_cast<double>(control.targetConfidence), 0, 'f', 2);
    }

    const qreal preSpeedPxS = pointLength(m_preVelocityPxS);
    if (preSpeedPxS > AiControlSettings::kAiCalibrationMaxPreSpeedPxS) {
        return QStringLiteral("moving-pre %1px/s").arg(preSpeedPxS, 0, 'f', 0);
    }

    const QSize frameSize = m_frameSize.isValid() ? m_frameSize : state.frameSize;
    if (frameSize.isValid()) {
        const QPointF aimDeltaPx((control.aimPoint.x() - m_preAimPoint.x()) * frameSize.width(),
                                 (control.aimPoint.y() - m_preAimPoint.y()) * frameSize.height());
        if (pointLength(aimDeltaPx) > AiControlSettings::kAiCalibrationMaxAimShiftPx) {
            return QStringLiteral("target-jump %1px").arg(pointLength(aimDeltaPx), 0, 'f', 1);
        }
    }

    const qreal deltaLen = pointLength(deltaErrorPx);
    if (deltaLen < AiControlSettings::kAiCalibrationMinDeltaPx) {
        return QStringLiteral("too-small %1px").arg(deltaLen, 0, 'f', 1);
    }
    if (deltaLen > AiControlSettings::kAiCalibrationMaxDeltaPx) {
        return QStringLiteral("too-large %1px").arg(deltaLen, 0, 'f', 1);
    }

    const qreal responseLen = pointLength(responseColumn);
    if (responseLen < AiControlSettings::kAiCalibrationMinResponsePxPerNorm) {
        return QStringLiteral("weak-response %1").arg(responseLen, 0, 'f', 0);
    }
    if (responseLen > AiControlSettings::kAiCalibrationMaxResponsePxPerNorm) {
        return QStringLiteral("huge-response %1").arg(responseLen, 0, 'f', 0);
    }

    const int axis = direction < 2 ? 0 : 1;
    if (m_responses[axis].size() >= 2) {
        const QPointF mean = columnMean(axis);
        const qreal meanNorm = qMax<qreal>(1.0, pointLength(mean));
        const qreal outlierRatio = pointLength(responseColumn - mean) / meanNorm;
        if (outlierRatio > 1.35) {
            return QStringLiteral("outlier %1").arg(outlierRatio, 0, 'f', 2);
        }

        const qreal meanMain = axis == 0 ? mean.x() : mean.y();
        const qreal sampleMain = axis == 0 ? responseColumn.x() : responseColumn.y();
        if (qAbs(meanMain) > 450.0 && qAbs(sampleMain) > 450.0 && meanMain * sampleMain < 0.0) {
            return QStringLiteral("main-sign-flip");
        }
    }

    return QString();
}

QVector<AiCalibrationPulse::LogEvent> AiCalibrationPulse::recordPreSample(const AiOverlayState &state,
                                                                          int direction,
                                                                          const QString &name)
{
    Q_UNUSED(direction);
    QVector<LogEvent> logs;
    const AiControlDryRunState &control = state.control;
    if (!control.hasTarget) {
        m_preReady = false;
        logs.append(LogEvent{QStringLiteral("calib %1 pre no-target").arg(name), m_anchorNorm});
        return logs;
    }

    if (control.targetConfidence < AiControlSettings::kAiCalibrationMinConfidence) {
        m_preReady = false;
        logs.append(LogEvent{QStringLiteral("calib %1 pre reject low-conf %2")
                                 .arg(name, QString::number(control.targetConfidence, 'f', 2)),
                             m_anchorNorm});
        return logs;
    }

    m_preErrorPx = calibrationErrorPx(control);
    m_preRawErrorPx = control.errorPx;
    m_preVelocityPxS = control.estimatedErrorVelocityPxS;
    m_preFilterResidualPx = filterResidualPx(control);

    const qreal preSpeedPxS = pointLength(m_preVelocityPxS);
    if (preSpeedPxS > AiControlSettings::kAiCalibrationMaxPreSpeedPxS) {
        m_preReady = false;
        logs.append(LogEvent{QStringLiteral("calib %1 pre reject moving-pre %2px/s est %3")
                                 .arg(name)
                                 .arg(preSpeedPxS, 0, 'f', 0)
                                 .arg(formatPoint(m_preErrorPx, 2)),
                             m_anchorNorm});
        return logs;
    }

    m_preAimPoint = control.aimPoint;
    m_preTargetLabel = control.targetLabel;
    m_preTargetClassId = control.targetClassId;
    m_preConfidence = control.targetConfidence;
    m_preReady = true;
    logs.append(LogEvent{QStringLiteral("calib %1 pre est %2 raw %3 fltGap %4 vo %5%6")
                             .arg(name)
                             .arg(formatPoint(m_preErrorPx, 2),
                                  formatPoint(m_preRawErrorPx, 2))
                             .arg(m_preFilterResidualPx, 0, 'f', 1)
                             .arg(formatPoint(m_preVelocityPxS, 1))
                             .arg(m_preFilterResidualPx > AiControlSettings::kAiCalibrationMaxFilterResidualPx
                                      ? QStringLiteral(" flt-warn")
                                      : QString()),
                         m_anchorNorm});
    return logs;
}

QVector<AiCalibrationPulse::LogEvent> AiCalibrationPulse::recordPostSample(const AiOverlayState &state,
                                                                           int direction,
                                                                           const QString &name,
                                                                           bool *matrixChanged)
{
    if (matrixChanged) {
        *matrixChanged = false;
    }
    QVector<LogEvent> logs;
    if (!m_preReady) {
        logs.append(LogEvent{QStringLiteral("calib %1 post skipped no-pre").arg(name), m_anchorNorm});
        return logs;
    }
    m_preReady = false;

    if (!state.control.hasTarget) {
        logs.append(LogEvent{QStringLiteral("calib %1 post no-target").arg(name), m_anchorNorm});
        return logs;
    }

    const QPointF postErrorPx = calibrationErrorPx(state.control);
    const QPointF postRawErrorPx = state.control.errorPx;
    const qreal postFilterResidualPx = filterResidualPx(state.control);
    const QPointF filteredDeltaErrorPx = postErrorPx - m_preErrorPx;
    const QPointF deltaErrorPx = postRawErrorPx - m_preRawErrorPx;
    const int axis = direction < 2 ? 0 : 1;
    const qreal sign = (direction == 0 || direction == 2) ? 1.0 : -1.0;
    const qreal denom = sign * qMax<qreal>(0.000001, m_pulseNorm);
    const QPointF responseColumn = deltaErrorPx * (-1.0 / denom);

    const QString rejectReason = sampleRejectReason(state, direction, deltaErrorPx, responseColumn);
    if (rejectReason.isEmpty()) {
        m_responses[axis].append(responseColumn);
    } else {
        ++m_rejectedCount[axis];
    }
    updateMatrixText();
    if (matrixChanged) {
        *matrixChanged = true;
    }

    logs.append(LogEvent{QStringLiteral("calib %1 dErr %2 fltD %3 fltGap %4/%5 Bcol %6 %7")
                             .arg(name)
                             .arg(formatPoint(deltaErrorPx, 2))
                             .arg(formatPoint(filteredDeltaErrorPx, 2))
                             .arg(m_preFilterResidualPx, 0, 'f', 1)
                             .arg(postFilterResidualPx, 0, 'f', 1)
                             .arg(formatPoint(responseColumn, 1))
                             .arg(rejectReason.isEmpty()
                                      ? QStringLiteral("accept")
                                      : QStringLiteral("reject %1").arg(rejectReason)),
                         m_anchorNorm});
    return logs;
}

void AiCalibrationPulse::updateMatrixText()
{
    const int countX = m_responses[0].size();
    const int countY = m_responses[1].size();
    const bool haveX = countX > 0;
    const bool haveY = countY > 0;
    if (!haveX && !haveY) {
        m_quality = QStringLiteral("wait");
        m_matrixReady = false;
        m_matrixColX = QPointF();
        m_matrixColY = QPointF();
        if (m_rejectedCount[0] > 0 || m_rejectedCount[1] > 0) {
            m_matrixText = QStringLiteral("calibB wait n 0/0 rej %1/%2 calibQ wait")
                .arg(m_rejectedCount[0])
                .arg(m_rejectedCount[1]);
        } else {
            m_matrixText.clear();
        }
        return;
    }

    const QPointF colX = haveX ? columnMean(0) : QPointF();
    const QPointF colY = haveY ? columnMean(1) : QPointF();
    const qreal det = haveX && haveY ? colX.x() * colY.y() - colY.x() * colX.y() : 0.0;
    const qreal crossX = haveX ? qAbs(colX.y()) / qMax<qreal>(1.0, qAbs(colX.x())) : 0.0;
    const qreal crossY = haveY ? qAbs(colY.x()) / qMax<qreal>(1.0, qAbs(colY.y())) : 0.0;
    const qreal spreadX = haveX ? columnSpread(0, colX) : 0.0;
    const qreal spreadY = haveY ? columnSpread(1, colY) : 0.0;
    QString quality = QStringLiteral("wait");
    if (countX >= 2 && countY >= 2) {
        const bool mainLooksValid = colX.x() > 350.0 && colY.y() > 350.0 && det > 120000.0;
        const bool noisy = spreadX > 0.95 || spreadY > 0.95 || crossX > 1.10 || crossY > 1.10;
        const bool stable = spreadX < 0.55 && spreadY < 0.55 && crossX < 0.55 && crossY < 0.55;
        if (!mainLooksValid || noisy) {
            quality = QStringLiteral("bad");
        } else if (countX >= 3 && countY >= 3 && stable) {
            quality = QStringLiteral("good");
        } else {
            quality = QStringLiteral("warn");
        }
    }

    m_matrixText =
        QStringLiteral("calibB [[%1,%2],[%3,%4]] n %5/%6 rej %7/%8 det %9 cross %10/%11 spread %12/%13 calibQ %14")
            .arg(colX.x(), 0, 'f', 1)
            .arg(colY.x(), 0, 'f', 1)
            .arg(colX.y(), 0, 'f', 1)
            .arg(colY.y(), 0, 'f', 1)
            .arg(countX)
            .arg(countY)
            .arg(m_rejectedCount[0])
            .arg(m_rejectedCount[1])
            .arg(det, 0, 'f', 1)
            .arg(crossX, 0, 'f', 2)
            .arg(crossY, 0, 'f', 2)
            .arg(spreadX, 0, 'f', 2)
            .arg(spreadY, 0, 'f', 2)
            .arg(quality);
    m_quality = quality;
    m_matrixReady = quality == QStringLiteral("good") || quality == QStringLiteral("warn");
    m_matrixColX = colX;
    m_matrixColY = colY;
}
