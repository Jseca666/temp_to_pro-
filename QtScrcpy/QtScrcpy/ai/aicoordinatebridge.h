#ifndef AICOORDINATEBRIDGE_H
#define AICOORDINATEBRIDGE_H

#include <QSize>

#include "aidetectiontypes.h"

class AiCoordinateBridge
{
public:
    static AiOverlayState toControlSpace(const AiOverlayState &aiState,
                                         const QSize &controlFrameSize);

private:
    static AiDetectionOverlayItem convertDetection(const AiDetectionOverlayItem &item,
                                                   const QSize &aiFrameSize,
                                                   const QSize &controlFrameSize);
};

#endif // AICOORDINATEBRIDGE_H
