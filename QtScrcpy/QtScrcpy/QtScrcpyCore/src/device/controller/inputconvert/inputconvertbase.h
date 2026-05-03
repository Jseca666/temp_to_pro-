#ifndef INPUTCONVERTBASE_H
#define INPUTCONVERTBASE_H

#include <QPointer>

#include "QtScrcpyCoreDef.h"
#include "controlmsg.h"
#include "inputeventsnapshot.h"

class Controller;
class InputConvertBase : public QObject
{
    Q_OBJECT
public:
    InputConvertBase(Controller *controller);
    virtual ~InputConvertBase();

    // the frame size may be different from the real device size, so we need the size
    // to which the absolute position apply, to scale it accordingly
    virtual void mouseEvent(const qsc::MouseInputSnapshot &from, const qsc::ControlSemanticsContext &context) = 0;
    virtual void mouseEvent(const qsc::MouseInputSnapshot &from, const QSize &frameSize, const QSize &showSize)
    {
        mouseEvent(from, qsc::ControlSemanticsContext::fromLegacy(frameSize, showSize));
    }
    virtual void mouseEvent(const QMouseEvent *from, const QSize &frameSize, const QSize &showSize)
    {
        if (!from) {
            return;
        }
        mouseEvent(qsc::MouseInputSnapshot::fromEvent(*from), frameSize, showSize);
    }
    virtual void mouseRawRelativeEvent(const QPointF &delta, const qsc::ControlSemanticsContext &context) = 0;
    virtual void mouseRawRelativeEvent(const QPointF &delta, const QSize &frameSize, const QSize &showSize)
    {
        mouseRawRelativeEvent(delta, qsc::ControlSemanticsContext::fromLegacy(frameSize, showSize));
    }
    virtual void wheelEvent(const qsc::WheelInputSnapshot &from, const qsc::ControlSemanticsContext &context) = 0;
    virtual void wheelEvent(const qsc::WheelInputSnapshot &from, const QSize &frameSize, const QSize &showSize)
    {
        wheelEvent(from, qsc::ControlSemanticsContext::fromLegacy(frameSize, showSize));
    }
    virtual void wheelEvent(const QWheelEvent *from, const QSize &frameSize, const QSize &showSize)
    {
        if (!from) {
            return;
        }
        wheelEvent(qsc::WheelInputSnapshot::fromEvent(*from), frameSize, showSize);
    }
    virtual void keyEvent(const qsc::KeyInputSnapshot &from, const qsc::ControlSemanticsContext &context) = 0;
    virtual void keyEvent(const qsc::KeyInputSnapshot &from, const QSize &frameSize, const QSize &showSize)
    {
        keyEvent(from, qsc::ControlSemanticsContext::fromLegacy(frameSize, showSize));
    }
    virtual void keyEvent(const QKeyEvent *from, const QSize &frameSize, const QSize &showSize)
    {
        if (!from) {
            return;
        }
        keyEvent(qsc::KeyInputSnapshot::fromEvent(*from), frameSize, showSize);
    }
    virtual bool isCurrentCustomKeymap()
    {
        return false;
    }

signals:
    void grabCursor(bool grab);
    void viewControlTouchDelta(const QPointF &touchDeltaNorm, quint64 elapsedUs);

protected:
    void sendControlMsg(ControlMsg *msg);

    QPointer<Controller> m_controller;
    // Qt reports repeated events as a boolean, but Android expects the actual
    // number of repetitions. This variable keeps track of the count.
    unsigned m_repeat = 0;
};

#endif // INPUTCONVERTBASE_H
