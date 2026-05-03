#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QStringList>

#include <chrono>

#include "aioverlaywidget.h"

namespace {

constexpr qint64 kNsPerSecond = 1000000000LL;
constexpr qint64 kTrackRepaintStaleNs = 120LL * 1000000LL;

qint64 steadyNowNs()
{
    const auto now = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
}

QColor colorFromClassId(int classId)
{
    switch (classId) {
    case 0:
        return QColor(255, 84, 84);
    case 1:
        return QColor(255, 96, 176);
    case 2:
        return QColor(96, 227, 144);
    case 3:
        return QColor(84, 214, 255);
    case 4:
        return QColor(255, 153, 84);
    case 5:
        return QColor(255, 208, 84);
    case 6:
        return QColor(184, 128, 255);
    default: {
        const int hue = ((classId >= 0 ? classId : 1) * 47) % 360;
        return QColor::fromHsv(hue, 220, 255);
    }
    }
}

QColor rawDetectionColor(int classId)
{
    QColor color = colorFromClassId(classId);
    color.setAlpha(150);
    return color;
}

void drawRawDetectionBoxes(QPainter &painter,
                           const AiOverlayState &state,
                           int overlayWidth,
                           int overlayHeight)
{
    const int count = qMin(10, state.rawDetections.size());
    for (int index = 0; index < count; ++index) {
        const AiDetectionOverlayItem &item = state.rawDetections.at(index);
        const QRectF normalizedRect = item.normalizedRect.normalized();
        if (!normalizedRect.isValid() || normalizedRect.isEmpty()) {
            continue;
        }
        const QRectF rect(normalizedRect.left() * overlayWidth,
                          normalizedRect.top() * overlayHeight,
                          normalizedRect.width() * overlayWidth,
                          normalizedRect.height() * overlayHeight);
        if (rect.isEmpty()) {
            continue;
        }
        painter.setPen(QPen(rawDetectionColor(item.classId), 1.2, Qt::DashLine));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(rect);
    }
}

} // namespace

QRectF AiOverlayWidget::predictedTrackRect(const AiDetectionOverlayItem &item,
                                           const AiOverlayState &state,
                                           qint64 nowNs)
{
    QRectF rect = item.normalizedRect.normalized();
    if (!item.tracked || item.trackStateNs <= 0 || !state.frameSize.isValid()) {
        return rect;
    }

    const qreal dt = trackPredictionDtS(item, nowNs);
    rect.translate(item.trackVelocityPxS.x() * dt / qMax(1, state.frameSize.width()),
                   item.trackVelocityPxS.y() * dt / qMax(1, state.frameSize.height()));
    if (rect.left() < 0.0) {
        rect.moveLeft(0.0);
    }
    if (rect.top() < 0.0) {
        rect.moveTop(0.0);
    }
    if (rect.right() > 1.0) {
        rect.moveRight(1.0);
    }
    if (rect.bottom() > 1.0) {
        rect.moveBottom(1.0);
    }
    return rect;
}

qreal AiOverlayWidget::trackPredictionDtS(const AiDetectionOverlayItem &item, qint64 nowNs)
{
    if (!item.tracked || item.trackStateNs <= 0) {
        return 0.0;
    }
    const qint64 now = nowNs > 0 ? nowNs : steadyNowNs();
    return qBound<qreal>(0.0,
                         static_cast<qreal>(now - item.trackStateNs)
                             / static_cast<qreal>(kNsPerSecond),
                         0.033);
}

namespace {

bool shouldRepaintPredictedTracks(const AiOverlayState &state)
{
    if (!state.active || !state.detectionsAreTracks || state.detections.isEmpty()) {
        return false;
    }
    return state.inferenceDoneNs <= 0 || steadyNowNs() - state.inferenceDoneNs <= kTrackRepaintStaleNs;
}

} // namespace

AiOverlayWidget::AiOverlayWidget(QWidget *parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    m_predictRepaintTimer.setInterval(8);
    m_predictRepaintTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_predictRepaintTimer, &QTimer::timeout, this, [this]() {
        if (shouldRepaintPredictedTracks(m_state)) {
            update();
        } else {
            m_predictRepaintTimer.stop();
        }
    });
}

void AiOverlayWidget::setOverlayState(const AiOverlayState &state)
{
    m_state = state;
    if (shouldRepaintPredictedTracks(m_state)) {
        if (!m_predictRepaintTimer.isActive()) {
            m_predictRepaintTimer.start();
        }
    } else {
        m_predictRepaintTimer.stop();
    }
    update();
}

void AiOverlayWidget::clearOverlay()
{
    m_state = AiOverlayState();
    m_predictRepaintTimer.stop();
    update();
}

void AiOverlayWidget::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)

    QPainter painter(this);
    paintOverlay(painter, m_state, size());
}

void AiOverlayWidget::paintOverlay(QPainter &painter, const AiOverlayState &state, const QSize &renderSize)
{
    const int overlayWidth = renderSize.width();
    const int overlayHeight = renderSize.height();
    if (overlayWidth <= 0 || overlayHeight <= 0) {
        return;
    }

    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    drawRawDetectionBoxes(painter, state, overlayWidth, overlayHeight);

    for (const AiDetectionOverlayItem &item : state.detections) {
        const QRectF normalizedRect = predictedTrackRect(item, state);
        if (!normalizedRect.isValid()) {
            continue;
        }

        const QRectF rect(normalizedRect.left() * overlayWidth,
                          normalizedRect.top() * overlayHeight,
                          normalizedRect.width() * overlayWidth,
                          normalizedRect.height() * overlayHeight);
        if (rect.isEmpty()) {
            continue;
        }

        const QColor baseColor = colorFromClassId(item.classId);
        QPen pen(baseColor, item.highlighted ? 3.0 : 2.0,
                 item.predictedTrack ? Qt::DashLine : Qt::SolidLine);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(rect, 6, 6);

        const QString text = item.tracked && item.trackId >= 0
            ? QStringLiteral("%1 #%2  %3%")
                  .arg(item.label)
                  .arg(item.trackId)
                  .arg(static_cast<int>(item.confidence * 100.0f))
            : QStringLiteral("%1  %2%")
                  .arg(item.label)
                  .arg(static_cast<int>(item.confidence * 100.0f));
        const QFontMetrics metrics = painter.fontMetrics();
        const QRect textRect = metrics.boundingRect(text).adjusted(-8, -4, 8, 4);
        QRectF badgeRect(rect.left(), qMax<qreal>(0.0, rect.top() - textRect.height() - 4.0),
                         textRect.width(), textRect.height());
        if (badgeRect.right() > overlayWidth) {
            badgeRect.moveRight(overlayWidth);
        }

        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(baseColor.red(), baseColor.green(), baseColor.blue(), 220));
        painter.drawRoundedRect(badgeRect, 6, 6);
        painter.setPen(Qt::black);
        painter.drawText(badgeRect.adjusted(8, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft, text);
    }

    const AiControlDryRunState &control = state.control;
    if (control.visible) {
        const QColor controlColor = control.hasTarget
            ? (control.predictedTarget ? QColor(255, 208, 84) : QColor(84, 214, 255))
            : QColor(255, 208, 84);
        if (control.hasTarget) {
            const QPointF center(control.frameCenter.x() * overlayWidth, control.frameCenter.y() * overlayHeight);
            const QPointF aim(control.aimPoint.x() * overlayWidth, control.aimPoint.y() * overlayHeight);
            const QRectF targetRect(control.targetRect.left() * overlayWidth,
                                    control.targetRect.top() * overlayHeight,
                                    control.targetRect.width() * overlayWidth,
                                    control.targetRect.height() * overlayHeight);

            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(controlColor, 2.0, Qt::DashLine));
            painter.drawLine(center, aim);
            painter.setPen(QPen(controlColor, 2.4));
            painter.drawEllipse(aim, 7.0, 7.0);
            painter.drawLine(QPointF(aim.x() - 12.0, aim.y()), QPointF(aim.x() - 4.0, aim.y()));
            painter.drawLine(QPointF(aim.x() + 4.0, aim.y()), QPointF(aim.x() + 12.0, aim.y()));
            painter.drawLine(QPointF(aim.x(), aim.y() - 12.0), QPointF(aim.x(), aim.y() - 4.0));
            painter.drawLine(QPointF(aim.x(), aim.y() + 4.0), QPointF(aim.x(), aim.y() + 12.0));
            painter.setPen(QPen(controlColor, 3.0, control.predictedTarget ? Qt::DashLine : Qt::SolidLine));
            painter.drawRoundedRect(targetRect, 8, 8);
            painter.setPen(QPen(QColor(255, 255, 255, 180), 1.4));
            painter.drawEllipse(center, 5.0, 5.0);

        }

    }
}
