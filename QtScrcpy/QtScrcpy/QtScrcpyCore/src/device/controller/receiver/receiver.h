#ifndef RECEIVER_H
#define RECEIVER_H

#include <QPointer>
#include <QString>

class DeviceMsg;
class Receiver : public QObject
{
    Q_OBJECT
public:
    explicit Receiver(QObject *parent = Q_NULLPTR);
    virtual ~Receiver();

    void recvDeviceMsg(DeviceMsg *deviceMsg);
    void recvClipboardText(const QString &text);
};

#endif // RECEIVER_H
