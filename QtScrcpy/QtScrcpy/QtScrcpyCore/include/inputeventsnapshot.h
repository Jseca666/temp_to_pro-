#pragma once

#include <QEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPoint>
#include <QPointF>
#include <QString>
#include <QWheelEvent>
#include <QtGlobal>

namespace qsc {

struct MouseInputSnapshot
{
    QEvent::Type eventType = QEvent::None;
    QPointF localPosition;
    QPointF globalPositionValue;
    Qt::MouseButton changedButton = Qt::NoButton;
    Qt::MouseButtons buttonState = Qt::NoButton;
    Qt::KeyboardModifiers keyboardModifiers = Qt::NoModifier;

    static MouseInputSnapshot fromEvent(const QMouseEvent &event)
    {
        MouseInputSnapshot snapshot;
        snapshot.eventType = event.type();
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
        snapshot.localPosition = event.localPos();
        snapshot.globalPositionValue = event.globalPos();
#else
        snapshot.localPosition = event.position();
        snapshot.globalPositionValue = event.globalPosition();
#endif
        snapshot.changedButton = event.button();
        snapshot.buttonState = event.buttons();
        snapshot.keyboardModifiers = event.modifiers();
        return snapshot;
    }

    QEvent::Type type() const { return eventType; }
    QPointF localPos() const { return localPosition; }
    QPointF position() const { return localPosition; }
    QPoint pos() const { return localPosition.toPoint(); }
    QPointF globalPosition() const { return globalPositionValue; }
    QPoint globalPos() const { return globalPositionValue.toPoint(); }
    Qt::MouseButton button() const { return changedButton; }
    Qt::MouseButtons buttons() const { return buttonState; }
    Qt::KeyboardModifiers modifiers() const { return keyboardModifiers; }
};

struct WheelInputSnapshot
{
    QPointF localPosition;
    QPointF globalPositionValue;
    QPoint pixelDeltaValue;
    QPoint angleDeltaValue;
    Qt::MouseButtons buttonState = Qt::NoButton;
    Qt::KeyboardModifiers keyboardModifiers = Qt::NoModifier;
    Qt::ScrollPhase scrollPhase = Qt::NoScrollPhase;
    bool invertedValue = false;

    static WheelInputSnapshot fromEvent(const QWheelEvent &event)
    {
        WheelInputSnapshot snapshot;
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
        snapshot.localPosition = event.position();
        snapshot.globalPositionValue = event.globalPosition();
#else
        snapshot.localPosition = event.posF();
        snapshot.globalPositionValue = event.globalPosF();
#endif
        snapshot.pixelDeltaValue = event.pixelDelta();
        snapshot.angleDeltaValue = event.angleDelta();
        snapshot.buttonState = event.buttons();
        snapshot.keyboardModifiers = event.modifiers();
        snapshot.scrollPhase = event.phase();
        snapshot.invertedValue = event.inverted();
        return snapshot;
    }

    QPointF position() const { return localPosition; }
    QPointF posF() const { return localPosition; }
    QPoint pos() const { return localPosition.toPoint(); }
    QPointF globalPosition() const { return globalPositionValue; }
    QPointF globalPosF() const { return globalPositionValue; }
    QPoint globalPos() const { return globalPositionValue.toPoint(); }
    QPoint pixelDelta() const { return pixelDeltaValue; }
    QPoint angleDelta() const { return angleDeltaValue; }
    Qt::MouseButtons buttons() const { return buttonState; }
    Qt::KeyboardModifiers modifiers() const { return keyboardModifiers; }
    Qt::ScrollPhase phase() const { return scrollPhase; }
    bool inverted() const { return invertedValue; }
};

struct KeyInputSnapshot
{
    QEvent::Type eventType = QEvent::None;
    int keyValue = 0;
    Qt::KeyboardModifiers keyboardModifiers = Qt::NoModifier;
    QString textValue;
    bool autoRepeat = false;
    ushort countValue = 0;
    quint32 nativeScanCodeValue = 0;
    quint32 nativeVirtualKeyValue = 0;
    quint32 nativeModifiersValue = 0;

    static KeyInputSnapshot fromEvent(const QKeyEvent &event)
    {
        KeyInputSnapshot snapshot;
        snapshot.eventType = event.type();
        snapshot.keyValue = event.key();
        snapshot.keyboardModifiers = event.modifiers();
        snapshot.textValue = event.text();
        snapshot.autoRepeat = event.isAutoRepeat();
        snapshot.countValue = static_cast<ushort>(event.count());
        snapshot.nativeScanCodeValue = event.nativeScanCode();
        snapshot.nativeVirtualKeyValue = event.nativeVirtualKey();
        snapshot.nativeModifiersValue = event.nativeModifiers();
        return snapshot;
    }

    QEvent::Type type() const { return eventType; }
    int key() const { return keyValue; }
    Qt::KeyboardModifiers modifiers() const { return keyboardModifiers; }
    QString text() const { return textValue; }
    bool isAutoRepeat() const { return autoRepeat; }
    ushort count() const { return countValue; }
    quint32 nativeScanCode() const { return nativeScanCodeValue; }
    quint32 nativeVirtualKey() const { return nativeVirtualKeyValue; }
    quint32 nativeModifiers() const { return nativeModifiersValue; }
};

} // namespace qsc

Q_DECLARE_METATYPE(qsc::MouseInputSnapshot)
Q_DECLARE_METATYPE(qsc::WheelInputSnapshot)
Q_DECLARE_METATYPE(qsc::KeyInputSnapshot)
