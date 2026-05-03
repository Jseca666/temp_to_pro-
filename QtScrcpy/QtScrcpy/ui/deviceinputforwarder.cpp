#include "deviceinputforwarder.h"

#include <QMetaObject>
#include <QtGlobal>

#include "../QtScrcpyCore/include/QtScrcpyCore.h"

DeviceInputForwarder::DeviceInputForwarder(QObject *parent)
    : QObject(parent)
{
}

void DeviceInputForwarder::reset()
{
}

void DeviceInputForwarder::forwardMouseInput(qsc::IDevice *device,
                                             const qsc::MouseInputSnapshot &snapshot,
                                             const QSize &frameSize,
                                             const QSize &showSize)
{
    if (!device) {
        return;
    }

    device->mouseEvent(snapshot, frameSize, showSize);
}

void DeviceInputForwarder::forwardWheelInput(qsc::IDevice *device,
                                             const qsc::WheelInputSnapshot &snapshot,
                                             const QSize &frameSize,
                                             const QSize &showSize)
{
    if (!device) {
        return;
    }

    device->wheelEvent(snapshot, frameSize, showSize);
}

void DeviceInputForwarder::forwardKeyInput(qsc::IDevice *device,
                                           const qsc::KeyInputSnapshot &snapshot,
                                           const QSize &frameSize,
                                           const QSize &showSize)
{
    if (!device) {
        return;
    }

    device->keyEvent(snapshot, frameSize, showSize);
}

void DeviceInputForwarder::forwardMouseRawRelativeDelta(qsc::IDevice *device,
                                                        const QPointF &delta,
                                                        const QSize &frameSize,
                                                        const QSize &showSize)
{
    if (!device || (qAbs(delta.x()) < 1e-9 && qAbs(delta.y()) < 1e-9)) {
        return;
    }

    device->mouseRawRelativeEvent(delta, frameSize, showSize);
}
