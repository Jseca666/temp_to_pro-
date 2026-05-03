#ifndef AIOVERLAYWIDGET_H
#define AIOVERLAYWIDGET_H

#include <QTimer>
#include <QWidget>

#include "aidetectiontypes.h"

class QPainter;
class QSize;

class AiOverlayWidget : public QWidget
{
    Q_OBJECT
public:
    explicit AiOverlayWidget(QWidget *parent = nullptr);

    void setOverlayState(const AiOverlayState &state);
    void clearOverlay();
    static void paintOverlay(QPainter &painter, const AiOverlayState &state, const QSize &renderSize);
    static QRectF predictedTrackRect(const AiDetectionOverlayItem &item,
                                     const AiOverlayState &state,
                                     qint64 nowNs = 0);
    static qreal trackPredictionDtS(const AiDetectionOverlayItem &item, qint64 nowNs = 0);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    AiOverlayState m_state;
    QTimer m_predictRepaintTimer;
};

#endif // AIOVERLAYWIDGET_H
