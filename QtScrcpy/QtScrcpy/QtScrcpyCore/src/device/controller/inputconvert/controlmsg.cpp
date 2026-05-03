#include <QDebug>
#include <QtMath>

#include "bufferutil.h"
#include "controlmsg.h"

#define MIN(X, Y) ((X) < (Y) ? (X) : (Y))
#define MAX(X, Y) ((X) > (Y) ? (X) : (Y))
#define CLAMP(V, X, Y) MIN(MAX((V), (X)), (Y))

namespace {

static quint16 encodeScaledU16(float value, float scale, float maxValue)
{
    const float clamped = CLAMP(value, 0.0f, maxValue);
    const quint32 scaled = static_cast<quint32>(qRound(clamped * scale));
    return static_cast<quint16>(qMin<quint32>(scaled, 0xffff));
}

}

ControlMsg::ControlMsg(ControlMsgType controlMsgType) : QScrcpyEvent(Control)
{
    m_data.type = controlMsgType;
}

ControlMsg::~ControlMsg()
{
    if (CMT_SET_CLIPBOARD == m_data.type && Q_NULLPTR != m_data.setClipboard.text) {
        delete m_data.setClipboard.text;
        m_data.setClipboard.text = Q_NULLPTR;
    } else if (CMT_INJECT_TEXT == m_data.type && Q_NULLPTR != m_data.injectText.text) {
        delete m_data.injectText.text;
        m_data.injectText.text = Q_NULLPTR;
    }
}

void ControlMsg::setInjectKeycodeMsgData(AndroidKeyeventAction action, AndroidKeycode keycode, quint32 repeat, AndroidMetastate metastate)
{
    m_data.injectKeycode.action = action;
    m_data.injectKeycode.keycode = keycode;
    m_data.injectKeycode.repeat = repeat;
    m_data.injectKeycode.metastate = metastate;
}

void ControlMsg::setInjectTextMsgData(QString &text)
{
    // write length (2 byte) + string (non nul-terminated)
    if (CONTROL_MSG_INJECT_TEXT_MAX_LENGTH < text.length()) {
        // injecting a text takes time, so limit the text length
        text = text.left(CONTROL_MSG_INJECT_TEXT_MAX_LENGTH);
    }
    QByteArray tmp = text.toUtf8();
    m_data.injectText.text = new char[tmp.length() + 1];
    memcpy(m_data.injectText.text, tmp.data(), tmp.length());
    m_data.injectText.text[tmp.length()] = '\0';
}

void ControlMsg::setInjectTouchMsgData(
    quint64 id,
    AndroidMotioneventAction action,
    AndroidMotioneventButtons actionButtons,
    AndroidMotioneventButtons buttons,
    QRect position,
    float pressure)
{
    m_data.injectTouch.id = id;
    m_data.injectTouch.action = action;
    m_data.injectTouch.actionButtons = actionButtons;
    m_data.injectTouch.buttons = buttons;
    m_data.injectTouch.position = position;
    m_data.injectTouch.pressure = pressure;
}

void ControlMsg::setInjectTouchSampleMsgData(
    quint64 id,
    AndroidMotioneventAction action,
    AndroidMotioneventButtons actionButtons,
    AndroidMotioneventButtons buttons,
    QRect position,
    const TouchRuntime::Sample &sample,
    const TouchRuntime::SampleConfig &config,
    quint8 positionFracX,
    quint8 positionFracY)
{
    m_data.injectTouchSample.id = id;
    m_data.injectTouchSample.action = action;
    m_data.injectTouchSample.actionButtons = actionButtons;
    m_data.injectTouchSample.buttons = buttons;
    m_data.injectTouchSample.position = position;
    m_data.injectTouchSample.positionFracX = positionFracX;
    m_data.injectTouchSample.positionFracY = positionFracY;
    m_data.injectTouchSample.pressure = sample.pressure;
    m_data.injectTouchSample.touchMajor = sample.touchMajor;
    m_data.injectTouchSample.touchMinor = sample.touchMinor;
    m_data.injectTouchSample.orientation = sample.orientation;
    m_data.injectTouchSample.sampleHz = sample.sampleHz ? sample.sampleHz : config.sampleHz;
    m_data.injectTouchSample.syncWindowMs = config.syncWindowMs;
    m_data.injectTouchSample.releaseHoldMs = config.releaseHoldMs;
    m_data.injectTouchSample.positionSmoothingPermille = encodeScaledU16(config.positionSmoothing, 1000.0f, 65.535f);
    m_data.injectTouchSample.minMoveDistanceCenti = encodeScaledU16(config.minMoveDistance, 100.0f, 655.35f);
    m_data.injectTouchSample.velocityGainPermille = encodeScaledU16(config.velocityGain, 1000.0f, 65.535f);
    m_data.injectTouchSample.pressureScalePermille = encodeScaledU16(config.pressureScale, 1000.0f, 65.535f);
    m_data.injectTouchSample.orientationMode = static_cast<quint8>(config.orientationMode);
    m_data.injectTouchSample.motionProfile = static_cast<quint8>(config.motionProfile);
    m_data.injectTouchSample.gestureKind = config.gestureKind;
    m_data.injectTouchSample.richTouchFlags = config.richTouchFlags;
}

void ControlMsg::setInjectScrollMsgData(QRect position, float hScroll, float vScroll, AndroidMotioneventButtons buttons)
{
    m_data.injectScroll.position = position;
    m_data.injectScroll.hScroll = hScroll;
    m_data.injectScroll.vScroll = vScroll;
    m_data.injectScroll.buttons = buttons;
}

void ControlMsg::setGetClipboardMsgData(ControlMsg::GetClipboardCopyKey copyKey) 
{
    m_data.getClipboard.copyKey = copyKey;
}

void ControlMsg::setSetClipboardMsgData(QString &text, bool paste)
{
    if (text.isEmpty()) {
        m_data.setClipboard.text = Q_NULLPTR;
        return;
    }
    if (CONTROL_MSG_CLIPBOARD_TEXT_MAX_LENGTH < text.length()) {
        text = text.left(CONTROL_MSG_CLIPBOARD_TEXT_MAX_LENGTH);
    }

    QByteArray tmp = text.toUtf8();
    m_data.setClipboard.text = new char[tmp.length() + 1];
    memcpy(m_data.setClipboard.text, tmp.data(), tmp.length());
    m_data.setClipboard.text[tmp.length()] = '\0';
    m_data.setClipboard.paste = paste;
    m_data.setClipboard.sequence = 0;
}

void ControlMsg::setDisplayPowerData(bool on)
{
    m_data.setDisplayPower.on = on;
}

void ControlMsg::setBackOrScreenOnData(bool down)
{
    m_data.backOrScreenOn.action = down ? AKEY_EVENT_ACTION_DOWN : AKEY_EVENT_ACTION_UP;
}

void ControlMsg::writePosition(QBuffer &buffer, const QRect &value)
{
    BufferUtil::write32(buffer, value.left());
    BufferUtil::write32(buffer, value.top());
    BufferUtil::write16(buffer, value.width());
    BufferUtil::write16(buffer, value.height());
}

quint16 ControlMsg::flostToU16fp(float f)
{
    Q_ASSERT(f >= 0.0f && f <= 1.0f);
    quint32 u = f * 0x1p16f; // 2^16
    if (u >= 0xffff) {
        u = 0xffff;
    }
    return (quint16)u;
}

qint16 ControlMsg::flostToI16fp(float f)
{
    Q_ASSERT(f >= -1.0f && f <= 1.0f);
    qint32 i = f * 0x1p15f; // 2^15
    Q_ASSERT(i >= -0x8000);
    if (i >= 0x7fff) {
        Q_ASSERT(i == 0x8000); // for f == 1.0f
        i = 0x7fff;
    }
    return (qint16)i;
}

QByteArray ControlMsg::serializeData()
{
    QByteArray byteArray;
    switch (m_data.type) {
    case CMT_INJECT_KEYCODE:
        byteArray.reserve(14);
        break;
    case CMT_INJECT_TOUCH:
        byteArray.reserve(32);
        break;
    case CMT_INJECT_TOUCH_SAMPLE:
        byteArray.reserve(56);
        break;
    case CMT_INJECT_TOUCH_SAMPLE_PRECISE:
        byteArray.reserve(58);
        break;
    case CMT_INJECT_SCROLL:
        byteArray.reserve(21);
        break;
    case CMT_BACK_OR_SCREEN_ON:
    case CMT_GET_CLIPBOARD:
    case CMT_SET_DISPLAY_POWER:
        byteArray.reserve(2);
        break;
    case CMT_INJECT_TEXT:
        byteArray.reserve(5 + static_cast<int>(strlen(m_data.injectText.text)));
        break;
    case CMT_SET_CLIPBOARD:
        byteArray.reserve(14 + (m_data.setClipboard.text != Q_NULLPTR ? static_cast<int>(strlen(m_data.setClipboard.text)) : 0));
        break;
    default:
        byteArray.reserve(16);
        break;
    }
    QBuffer buffer(&byteArray);
    buffer.open(QBuffer::WriteOnly);
    buffer.putChar(m_data.type);

    switch (m_data.type) {
    case CMT_INJECT_KEYCODE:
        buffer.putChar(m_data.injectKeycode.action);
        BufferUtil::write32(buffer, m_data.injectKeycode.keycode);
        BufferUtil::write32(buffer, m_data.injectKeycode.repeat);
        BufferUtil::write32(buffer, m_data.injectKeycode.metastate);
        break;
    case CMT_INJECT_TEXT:
        BufferUtil::write32(buffer, static_cast<quint32>(strlen(m_data.injectText.text)));
        buffer.write(m_data.injectText.text, strlen(m_data.injectText.text));
        break;
    case CMT_INJECT_TOUCH: {
        buffer.putChar(m_data.injectTouch.action);
        BufferUtil::write64(buffer, m_data.injectTouch.id);
        writePosition(buffer, m_data.injectTouch.position);
        quint16 pressure = flostToU16fp(m_data.injectTouch.pressure);
        BufferUtil::write16(buffer, pressure);
        BufferUtil::write32(buffer, m_data.injectTouch.actionButtons);
        BufferUtil::write32(buffer, m_data.injectTouch.buttons);
    } break;
    case CMT_INJECT_TOUCH_SAMPLE:
    case CMT_INJECT_TOUCH_SAMPLE_PRECISE: {
        const bool precisePosition = m_data.type == CMT_INJECT_TOUCH_SAMPLE_PRECISE;
        buffer.putChar(m_data.injectTouchSample.action);
        BufferUtil::write64(buffer, m_data.injectTouchSample.id);
        writePosition(buffer, m_data.injectTouchSample.position);
        if (precisePosition) {
            buffer.putChar(static_cast<char>(m_data.injectTouchSample.positionFracX));
            buffer.putChar(static_cast<char>(m_data.injectTouchSample.positionFracY));
        }
        const quint16 pressure = flostToU16fp(m_data.injectTouchSample.pressure);
        BufferUtil::write16(buffer, pressure);
        BufferUtil::write32(buffer, m_data.injectTouchSample.actionButtons);
        BufferUtil::write32(buffer, m_data.injectTouchSample.buttons);
        BufferUtil::write16(buffer, m_data.injectTouchSample.touchMajor);
        BufferUtil::write16(buffer, m_data.injectTouchSample.touchMinor);
        BufferUtil::write16(buffer, m_data.injectTouchSample.orientation);
        BufferUtil::write16(buffer, m_data.injectTouchSample.sampleHz);
        BufferUtil::write16(buffer, m_data.injectTouchSample.syncWindowMs);
        BufferUtil::write16(buffer, m_data.injectTouchSample.releaseHoldMs);
        BufferUtil::write16(buffer, m_data.injectTouchSample.positionSmoothingPermille);
        BufferUtil::write16(buffer, m_data.injectTouchSample.minMoveDistanceCenti);
        BufferUtil::write16(buffer, m_data.injectTouchSample.velocityGainPermille);
        BufferUtil::write16(buffer, m_data.injectTouchSample.pressureScalePermille);
        buffer.putChar(static_cast<char>(m_data.injectTouchSample.orientationMode));
        buffer.putChar(static_cast<char>(m_data.injectTouchSample.motionProfile));
        buffer.putChar(static_cast<char>(m_data.injectTouchSample.gestureKind));
        buffer.putChar(static_cast<char>(m_data.injectTouchSample.richTouchFlags));
    } break;
    case CMT_INJECT_SCROLL: {
        writePosition(buffer, m_data.injectScroll.position);
        // Accept values in the range [-16, 16].
        // Normalize to [-1, 1] in order to use sc_float_to_i16fp().
        float hscrollNorm = m_data.injectScroll.hScroll / 16;
        hscrollNorm = CLAMP(hscrollNorm, -1, 1);
        float vscrollNorm = m_data.injectScroll.vScroll / 16;
        vscrollNorm = CLAMP(vscrollNorm, -1, 1);
        qint16 hScroll = flostToI16fp(hscrollNorm);
        qint16 vScroll = flostToI16fp(vscrollNorm);
        BufferUtil::write16(buffer, (quint16)hScroll);
        BufferUtil::write16(buffer, (quint16)vScroll);
        BufferUtil::write32(buffer, m_data.injectScroll.buttons);
    } break;
    case CMT_BACK_OR_SCREEN_ON:
        buffer.putChar(m_data.backOrScreenOn.action);
        break;
    case CMT_GET_CLIPBOARD:
        buffer.putChar(m_data.getClipboard.copyKey);
        break;
    case CMT_SET_CLIPBOARD:
        BufferUtil::write64(buffer, m_data.setClipboard.sequence);
        buffer.putChar(!!m_data.setClipboard.paste);
        if (m_data.setClipboard.text != Q_NULLPTR) {
            BufferUtil::write32(buffer, static_cast<quint32>(strlen(m_data.setClipboard.text)));
            buffer.write(m_data.setClipboard.text, strlen(m_data.setClipboard.text));
        } else {
            BufferUtil::write32(buffer, 0);
            buffer.write(m_data.setClipboard.text, 0);
        }
        break;
    case CMT_SET_DISPLAY_POWER:
        buffer.putChar(m_data.setDisplayPower.on);
        break;
    case CMT_EXPAND_NOTIFICATION_PANEL:
    case CMT_EXPAND_SETTINGS_PANEL:
    case CMT_COLLAPSE_PANELS:
    case CMT_ROTATE_DEVICE:
        break;
    default:
        qDebug() << "Unknown event type:" << m_data.type;
        break;
    }
    buffer.close();
    return byteArray;
}
