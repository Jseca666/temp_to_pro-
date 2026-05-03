#ifndef INPUTCONVERT_H
#define INPUTCONVERT_H

#include "inputconvertbase.h"

class InputConvertNormal : public InputConvertBase
{
    Q_OBJECT
public:
    InputConvertNormal(Controller *controller);
    virtual ~InputConvertNormal();

    using InputConvertBase::mouseEvent;
    using InputConvertBase::wheelEvent;
    using InputConvertBase::keyEvent;

    virtual void mouseEvent(const qsc::MouseInputSnapshot &from, const qsc::ControlSemanticsContext &context);
    virtual void mouseRawRelativeEvent(const QPointF &delta, const qsc::ControlSemanticsContext &context);
    virtual void wheelEvent(const qsc::WheelInputSnapshot &from, const qsc::ControlSemanticsContext &context);
    virtual void keyEvent(const qsc::KeyInputSnapshot &from, const qsc::ControlSemanticsContext &context);

private:
    AndroidMotioneventButtons convertMouseButtons(Qt::MouseButtons buttonState);
    AndroidMotioneventButtons convertMouseButton(Qt::MouseButton button);
    AndroidKeycode convertKeyCode(int key, Qt::KeyboardModifiers modifiers);
    AndroidMetastate convertMetastate(Qt::KeyboardModifiers modifiers);
};

#endif // INPUTCONVERT_H
