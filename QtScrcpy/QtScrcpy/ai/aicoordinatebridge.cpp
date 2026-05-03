#include "aicoordinatebridge.h"

#include <QtGlobal>

namespace {

bool validSize(const QSize &size)
{
    return size.width() > 0 && size.height() > 0;
}

QString appendBridgeProfileText(const QString &profileText,
                                const QSize &aiFrameSize,
                                const QSize &controlFrameSize)
{
    if (!validSize(aiFrameSize) || !validSize(controlFrameSize) || aiFrameSize == controlFrameSize) {
        return profileText;
    }

    const QString bridgeText = QStringLiteral("bridge ai %1x%2 -> control %3x%4")
        .arg(aiFrameSize.width())
        .arg(aiFrameSize.height())
        .arg(controlFrameSize.width())
        .arg(controlFrameSize.height());
    return profileText.trimmed().isEmpty()
        ? bridgeText
        : profileText + QStringLiteral(" | ") + bridgeText;
}

} // namespace

AiOverlayState AiCoordinateBridge::toControlSpace(const AiOverlayState &aiState,
                                                  const QSize &controlFrameSize)
{
    if (!validSize(controlFrameSize) || !validSize(aiState.frameSize)) {
        return aiState;
    }

    AiOverlayState result = aiState;
    const QSize aiFrameSize = aiState.frameSize;
    result.profileText = appendBridgeProfileText(result.profileText, aiFrameSize, controlFrameSize);
    result.frameSize = controlFrameSize;
    for (int i = 0; i < result.detections.size(); ++i) {
        result.detections[i] = convertDetection(result.detections.at(i), aiFrameSize, controlFrameSize);
    }
    for (int i = 0; i < result.rawDetections.size(); ++i) {
        result.rawDetections[i] = convertDetection(result.rawDetections.at(i), aiFrameSize, controlFrameSize);
    }
    result.control = AiControlDryRunState();
    return result;
}

AiDetectionOverlayItem AiCoordinateBridge::convertDetection(const AiDetectionOverlayItem &item,
                                                            const QSize &aiFrameSize,
                                                            const QSize &controlFrameSize)
{
    AiDetectionOverlayItem result = item;
    if (!validSize(aiFrameSize) || !validSize(controlFrameSize)) {
        return result;
    }

    result.normalizedRect = item.normalizedRect.normalized();
    result.trackVelocityPxS = QPointF(
        item.trackVelocityPxS.x() * static_cast<qreal>(controlFrameSize.width()) / aiFrameSize.width(),
        item.trackVelocityPxS.y() * static_cast<qreal>(controlFrameSize.height()) / aiFrameSize.height());
    return result;
}
