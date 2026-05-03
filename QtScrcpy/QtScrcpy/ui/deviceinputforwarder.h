#ifndef DEVICEINPUTFORWARDER_H
#define DEVICEINPUTFORWARDER_H

#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QSize>

#include "../QtScrcpyCore/include/QtScrcpyCore.h"

class DeviceInputForwarder : public QObject
{
    Q_OBJECT

public:
    explicit DeviceInputForwarder(QObject *parent = nullptr);

public slots:
    void reset();

    void forwardMouseInput(qsc::IDevice *device,
                           const qsc::MouseInputSnapshot &snapshot,
                           const QSize &frameSize,
                           const QSize &showSize);
    void forwardWheelInput(qsc::IDevice *device,
                           const qsc::WheelInputSnapshot &snapshot,
                           const QSize &frameSize,
                           const QSize &showSize);
    void forwardKeyInput(qsc::IDevice *device,
                         const qsc::KeyInputSnapshot &snapshot,
                         const QSize &frameSize,
                         const QSize &showSize);
    void forwardMouseRawRelativeDelta(qsc::IDevice *device,
                                      const QPointF &delta,
                                      const QSize &frameSize,
                                      const QSize &showSize);

};

#endif // DEVICEINPUTFORWARDER_H
