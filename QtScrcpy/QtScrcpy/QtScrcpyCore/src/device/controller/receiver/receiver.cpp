#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QMetaObject>
#include <QThread>

#include "devicemsg.h"
#include "receiver.h"

Receiver::Receiver(QObject *parent) : QObject(parent) {}

Receiver::~Receiver() {}

void Receiver::recvDeviceMsg(DeviceMsg *deviceMsg)
{
    switch (deviceMsg->type()) {
    case DeviceMsg::DMT_GET_CLIPBOARD: {
        QString text;
        deviceMsg->getClipboardMsgData(text);
        recvClipboardText(text);
        break;
    }
    default:
        break;
    }
}

void Receiver::recvClipboardText(const QString &text)
{
    QCoreApplication *app = QCoreApplication::instance();
    if (app && app->thread() != QThread::currentThread()) {
        QPointer<Receiver> self(this);
        QMetaObject::invokeMethod(app, [self, text]() {
            if (self) {
                self->recvClipboardText(text);
            }
        }, Qt::QueuedConnection);
        return;
    }

    qInfo("Device clipboard copied");
    QClipboard *board = QApplication::clipboard();
    if (board->text() == text) {
        qDebug("Computer clipboard unchanged");
        return;
    }
    board->setText(text);
}
