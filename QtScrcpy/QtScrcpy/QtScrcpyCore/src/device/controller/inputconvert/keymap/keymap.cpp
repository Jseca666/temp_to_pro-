#include <QByteArray>
#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaEnum>

#include <cstring>

#include "keymap.h"

namespace {
bool hasJsonDouble(const QJsonObject &node, const char *name)
{
    return node.contains(QLatin1String(name)) && node.value(QLatin1String(name)).isDouble();
}

bool hasJsonString(const QJsonObject &node, const char *name)
{
    return node.contains(QLatin1String(name)) && node.value(QLatin1String(name)).isString();
}

bool hasJsonObject(const QJsonObject &node, const char *name)
{
    return node.contains(QLatin1String(name)) && node.value(QLatin1String(name)).isObject();
}

double jsonDouble(const QJsonObject &node, const char *name)
{
    return node.value(QLatin1String(name)).toDouble();
}

QString jsonString(const QJsonObject &node, const char *name)
{
    return node.value(QLatin1String(name)).toString();
}

QJsonObject jsonObject(const QJsonObject &node, const char *name)
{
    return node.value(QLatin1String(name)).toObject();
}

int parseWheelClickSequenceActionToken(const QString &value, bool *ok = nullptr)
{
    const QString normalized = value.trimmed().toLower();
    const bool valid = normalized == QLatin1String("next")
        || normalized == QLatin1String("prev")
        || normalized == QLatin1String("previous")
        || normalized == QLatin1String("none");
    if (ok) {
        *ok = valid;
    }
    if (!valid) {
        return 0;
    }
    if (normalized == QLatin1String("next")) {
        return 1;
    }
    if (normalized == QLatin1String("prev") || normalized == QLatin1String("previous")) {
        return -1;
    }
    return 0;
}

template <size_t N>
void copyProfileToken(char (&dest)[N], const QString &value)
{
    std::memset(dest, 0, N);
    const QByteArray utf8 = value.toUtf8();
    const int count = qMin(static_cast<int>(N) - 1, utf8.size());
    if (count > 0) {
        std::memcpy(dest, utf8.constData(), static_cast<size_t>(count));
    }
}

int readNonNegativeInt(const QJsonObject &node, const char *name, int current)
{
    if (!hasJsonDouble(node, name)) {
        return current;
    }
    return qMax(0, qRound(jsonDouble(node, name)));
}

int readInt(const QJsonObject &node, const char *name, int current)
{
    if (!hasJsonDouble(node, name)) {
        return current;
    }
    return qRound(jsonDouble(node, name));
}

qreal readNonNegativeReal(const QJsonObject &node, const char *name, qreal current)
{
    if (!hasJsonDouble(node, name)) {
        return current;
    }
    return qMax<qreal>(0.0, jsonDouble(node, name));
}

void readTouchProfileObject(const QJsonObject &source, KeyMap::TouchProfile &profile)
{
    auto readAliases = [&](const QJsonObject &obj) {
        profile.sampleHz = readNonNegativeReal(obj, "sample_hz", profile.sampleHz);
        profile.sampleHz = readNonNegativeReal(obj, "sampleHz", profile.sampleHz);
        profile.syncWindowMs = readNonNegativeReal(obj, "sync_window_ms", profile.syncWindowMs);
        profile.syncWindowMs = readNonNegativeReal(obj, "syncWindowMs", profile.syncWindowMs);
        profile.releaseHoldMs = readNonNegativeReal(obj, "release_hold_ms", profile.releaseHoldMs);
        profile.releaseHoldMs = readNonNegativeReal(obj, "releaseHoldMs", profile.releaseHoldMs);
        profile.smoothing = readNonNegativeReal(obj, "smoothing", profile.smoothing);
        profile.moveThreshold = readNonNegativeReal(obj, "move_threshold", profile.moveThreshold);
        profile.moveThreshold = readNonNegativeReal(obj, "moveThreshold", profile.moveThreshold);
        profile.velocityGain = readNonNegativeReal(obj, "velocity_gain", profile.velocityGain);
        profile.velocityGain = readNonNegativeReal(obj, "velocityGain", profile.velocityGain);
        profile.pressureScale = readNonNegativeReal(obj, "pressure_scale", profile.pressureScale);
        profile.pressureScale = readNonNegativeReal(obj, "pressureScale", profile.pressureScale);
        profile.majorDefault = readNonNegativeInt(obj, "major_default", profile.majorDefault);
        profile.majorDefault = readNonNegativeInt(obj, "majorDefault", profile.majorDefault);
        profile.majorDefault = readNonNegativeInt(obj, "touch_major", profile.majorDefault);
        profile.majorDefault = readNonNegativeInt(obj, "touchMajor", profile.majorDefault);
        profile.minorDefault = readNonNegativeInt(obj, "minor_default", profile.minorDefault);
        profile.minorDefault = readNonNegativeInt(obj, "minorDefault", profile.minorDefault);
        profile.minorDefault = readNonNegativeInt(obj, "touch_minor", profile.minorDefault);
        profile.minorDefault = readNonNegativeInt(obj, "touchMinor", profile.minorDefault);
        profile.azimuthDefault = readInt(obj, "azimuth_default", profile.azimuthDefault);
        profile.azimuthDefault = readInt(obj, "azimuthDefault", profile.azimuthDefault);
        profile.azimuthDefault = readInt(obj, "azimuth", profile.azimuthDefault);
        profile.majorJitter = readNonNegativeReal(obj, "major_jitter", profile.majorJitter);
        profile.majorJitter = readNonNegativeReal(obj, "majorJitter", profile.majorJitter);
        profile.majorJitter = readNonNegativeReal(obj, "touchMajorJitter", profile.majorJitter);
        profile.minorJitter = readNonNegativeReal(obj, "minor_jitter", profile.minorJitter);
        profile.minorJitter = readNonNegativeReal(obj, "minorJitter", profile.minorJitter);
        profile.minorJitter = readNonNegativeReal(obj, "touchMinorJitter", profile.minorJitter);
        profile.azimuthJitter = readNonNegativeReal(obj, "azimuth_jitter", profile.azimuthJitter);
        profile.azimuthJitter = readNonNegativeReal(obj, "azimuthJitter", profile.azimuthJitter);

        if (hasJsonString(obj, "orientation_mode")) {
            copyProfileToken(profile.orientationMode, jsonString(obj, "orientation_mode"));
        }
        if (hasJsonString(obj, "orientationMode")) {
            copyProfileToken(profile.orientationMode, jsonString(obj, "orientationMode"));
        }
        if (hasJsonString(obj, "motion_profile")) {
            copyProfileToken(profile.motionProfile, jsonString(obj, "motion_profile"));
        }
        if (hasJsonString(obj, "motionProfile")) {
            copyProfileToken(profile.motionProfile, jsonString(obj, "motionProfile"));
        }

        if (hasJsonObject(obj, "position_jitter")) {
            const QJsonObject pos = jsonObject(obj, "position_jitter");
            if (hasJsonDouble(pos, "x")) {
                profile.positionJitter.setX(jsonDouble(pos, "x"));
            }
            if (hasJsonDouble(pos, "y")) {
                profile.positionJitter.setY(jsonDouble(pos, "y"));
            }
        }
        if (hasJsonObject(obj, "positionJitter")) {
            const QJsonObject pos = jsonObject(obj, "positionJitter");
            if (hasJsonDouble(pos, "x")) {
                profile.positionJitter.setX(jsonDouble(pos, "x"));
            }
            if (hasJsonDouble(pos, "y")) {
                profile.positionJitter.setY(jsonDouble(pos, "y"));
            }
        }
        if (hasJsonDouble(obj, "position_jitter_x")) {
            profile.positionJitter.setX(jsonDouble(obj, "position_jitter_x"));
        }
        if (hasJsonDouble(obj, "position_jitter_y")) {
            profile.positionJitter.setY(jsonDouble(obj, "position_jitter_y"));
        }
        if (hasJsonDouble(obj, "positionJitterX")) {
            profile.positionJitter.setX(jsonDouble(obj, "positionJitterX"));
        }
        if (hasJsonDouble(obj, "positionJitterY")) {
            profile.positionJitter.setY(jsonDouble(obj, "positionJitterY"));
        }

        if (hasJsonObject(obj, "size_jitter")) {
            const QJsonObject size = jsonObject(obj, "size_jitter");
            profile.majorJitter = readNonNegativeReal(size, "major", profile.majorJitter);
            profile.majorJitter = readNonNegativeReal(size, "touchMajor", profile.majorJitter);
            profile.minorJitter = readNonNegativeReal(size, "minor", profile.minorJitter);
            profile.minorJitter = readNonNegativeReal(size, "touchMinor", profile.minorJitter);
        }
        if (hasJsonObject(obj, "sizeJitter")) {
            const QJsonObject size = jsonObject(obj, "sizeJitter");
            profile.majorJitter = readNonNegativeReal(size, "major", profile.majorJitter);
            profile.majorJitter = readNonNegativeReal(size, "touchMajor", profile.majorJitter);
            profile.minorJitter = readNonNegativeReal(size, "minor", profile.minorJitter);
            profile.minorJitter = readNonNegativeReal(size, "touchMinor", profile.minorJitter);
        }
    };

    readAliases(source);

    if (hasJsonObject(source, "profile")) {
        readAliases(jsonObject(source, "profile"));
    }
}

enum class HumanTouchPreset {
    None,
    ThumbTap,
    ThumbMultiTap,
    ThumbDrag,
    ThumbJoystick,
    LookDrag,
    ThumbLookPad,
};

HumanTouchPreset resolveHumanTouchPreset(const KeyMap::HumanTouchProfile &human)
{
    const QString preset = QString::fromLatin1(human.preset).trimmed().toLower();
    if (preset == QLatin1String("thumb_tap")) {
        return HumanTouchPreset::ThumbTap;
    }
    if (preset == QLatin1String("thumb_multi_tap")) {
        return HumanTouchPreset::ThumbMultiTap;
    }
    if (preset == QLatin1String("thumb_drag")) {
        return HumanTouchPreset::ThumbDrag;
    }
    if (preset == QLatin1String("thumb_joystick")) {
        return HumanTouchPreset::ThumbJoystick;
    }
    if (preset == QLatin1String("look_drag")) {
        return HumanTouchPreset::LookDrag;
    }
    if (preset == QLatin1String("thumb_look_pad")) {
        return HumanTouchPreset::ThumbLookPad;
    }
    return HumanTouchPreset::None;
}

QString humanTouchPresetToken(HumanTouchPreset preset)
{
    switch (preset) {
        case HumanTouchPreset::ThumbTap:
            return QStringLiteral("thumb_tap");
        case HumanTouchPreset::ThumbMultiTap:
            return QStringLiteral("thumb_multi_tap");
        case HumanTouchPreset::ThumbDrag:
            return QStringLiteral("thumb_drag");
        case HumanTouchPreset::ThumbJoystick:
            return QStringLiteral("thumb_joystick");
        case HumanTouchPreset::LookDrag:
            return QStringLiteral("look_drag");
        case HumanTouchPreset::ThumbLookPad:
            return QStringLiteral("thumb_look_pad");
        case HumanTouchPreset::None:
            return QString();
    }

    return QString();
}

void readHumanTouchLeaf(const QJsonObject &source, KeyMap::HumanTouchProfile &human)
{
    if (hasJsonString(source, "preset")) {
        copyProfileToken(human.preset, jsonString(source, "preset"));
    }
    if (hasJsonString(source, "kind")) {
        copyProfileToken(human.preset, jsonString(source, "kind"));
    }

    if (hasJsonDouble(source, "down")) {
        human.downPressure = readNonNegativeReal(source, "down", human.downPressure);
    }
    if (hasJsonDouble(source, "down_pressure")) {
        human.downPressure = readNonNegativeReal(source, "down_pressure", human.downPressure);
    }
    if (hasJsonDouble(source, "downPressure")) {
        human.downPressure = readNonNegativeReal(source, "downPressure", human.downPressure);
    }
    if (hasJsonDouble(source, "move")) {
        human.movePressure = readNonNegativeReal(source, "move", human.movePressure);
    }
    if (hasJsonDouble(source, "move_pressure")) {
        human.movePressure = readNonNegativeReal(source, "move_pressure", human.movePressure);
    }
    if (hasJsonDouble(source, "movePressure")) {
        human.movePressure = readNonNegativeReal(source, "movePressure", human.movePressure);
    }
    if (hasJsonDouble(source, "peak")) {
        human.peakPressure = readNonNegativeReal(source, "peak", human.peakPressure);
    }
    if (hasJsonDouble(source, "peak_pressure")) {
        human.peakPressure = readNonNegativeReal(source, "peak_pressure", human.peakPressure);
    }
    if (hasJsonDouble(source, "peakPressure")) {
        human.peakPressure = readNonNegativeReal(source, "peakPressure", human.peakPressure);
    }
    if (hasJsonDouble(source, "up")) {
        human.upPressure = readNonNegativeReal(source, "up", human.upPressure);
    }
    if (hasJsonDouble(source, "up_pressure")) {
        human.upPressure = readNonNegativeReal(source, "up_pressure", human.upPressure);
    }
    if (hasJsonDouble(source, "upPressure")) {
        human.upPressure = readNonNegativeReal(source, "upPressure", human.upPressure);
    }

    human.onsetMs = readNonNegativeReal(source, "onset_ms", human.onsetMs);
    human.onsetMs = readNonNegativeReal(source, "onsetMs", human.onsetMs);
    human.riseMs = readNonNegativeReal(source, "rise_ms", human.riseMs);
    human.riseMs = readNonNegativeReal(source, "riseMs", human.riseMs);
    human.holdMs = readNonNegativeReal(source, "hold_ms", human.holdMs);
    human.holdMs = readNonNegativeReal(source, "holdMs", human.holdMs);
    human.fallMs = readNonNegativeReal(source, "fall_ms", human.fallMs);
    human.fallMs = readNonNegativeReal(source, "fallMs", human.fallMs);
    human.tremorAmp = readNonNegativeReal(source, "tremor_amp", human.tremorAmp);
    human.tremorAmp = readNonNegativeReal(source, "tremorAmp", human.tremorAmp);
    human.tremorAmp = readNonNegativeReal(source, "jitter_amp", human.tremorAmp);
    human.tremorAmp = readNonNegativeReal(source, "jitterAmp", human.tremorAmp);
    human.tremorHz = readNonNegativeReal(source, "tremor_hz", human.tremorHz);
    human.tremorHz = readNonNegativeReal(source, "tremorHz", human.tremorHz);
    human.tremorHz = readNonNegativeReal(source, "jitter_hz", human.tremorHz);
    human.tremorHz = readNonNegativeReal(source, "jitterHz", human.tremorHz);

    human.major = readNonNegativeInt(source, "major", human.major);
    human.major = readNonNegativeInt(source, "touch_major", human.major);
    human.major = readNonNegativeInt(source, "touchMajor", human.major);
    human.minor = readNonNegativeInt(source, "minor", human.minor);
    human.minor = readNonNegativeInt(source, "touch_minor", human.minor);
    human.minor = readNonNegativeInt(source, "touchMinor", human.minor);
    human.azimuth = readInt(source, "azimuth", human.azimuth);

    if (hasJsonObject(source, "position")) {
        const QJsonObject pos = jsonObject(source, "position");
        if (hasJsonDouble(pos, "x")) {
            human.positionNoise.setX(qMax<qreal>(0.0, jsonDouble(pos, "x")));
        }
        if (hasJsonDouble(pos, "y")) {
            human.positionNoise.setY(qMax<qreal>(0.0, jsonDouble(pos, "y")));
        }
    }
    if (hasJsonObject(source, "position_jitter")) {
        const QJsonObject pos = jsonObject(source, "position_jitter");
        if (hasJsonDouble(pos, "x")) {
            human.positionNoise.setX(qMax<qreal>(0.0, jsonDouble(pos, "x")));
        }
        if (hasJsonDouble(pos, "y")) {
            human.positionNoise.setY(qMax<qreal>(0.0, jsonDouble(pos, "y")));
        }
    }
    if (hasJsonObject(source, "positionJitter")) {
        const QJsonObject pos = jsonObject(source, "positionJitter");
        if (hasJsonDouble(pos, "x")) {
            human.positionNoise.setX(qMax<qreal>(0.0, jsonDouble(pos, "x")));
        }
        if (hasJsonDouble(pos, "y")) {
            human.positionNoise.setY(qMax<qreal>(0.0, jsonDouble(pos, "y")));
        }
    }
    human.majorNoise = readNonNegativeReal(source, "major_noise", human.majorNoise);
    human.majorNoise = readNonNegativeReal(source, "majorNoise", human.majorNoise);
    human.minorNoise = readNonNegativeReal(source, "minor_noise", human.minorNoise);
    human.minorNoise = readNonNegativeReal(source, "minorNoise", human.minorNoise);
    human.azimuthNoise = readNonNegativeReal(source, "azimuth_noise", human.azimuthNoise);
    human.azimuthNoise = readNonNegativeReal(source, "azimuthNoise", human.azimuthNoise);
}

void readHumanTouchObject(const QJsonObject &source, KeyMap::HumanTouchProfile &human)
{
    readHumanTouchLeaf(source, human);

    if (hasJsonObject(source, "pressure")) {
        readHumanTouchLeaf(jsonObject(source, "pressure"), human);
    }
    if (hasJsonObject(source, "contact")) {
        readHumanTouchLeaf(jsonObject(source, "contact"), human);
    }
    if (hasJsonObject(source, "noise")) {
        readHumanTouchLeaf(jsonObject(source, "noise"), human);
    }
}

void applyHumanPresetToTap(HumanTouchPreset preset, KeyMap::DelayClickNode::TouchTapParams &params)
{
    switch (preset) {
        case HumanTouchPreset::ThumbTap:
            copyProfileToken(params.profile.motionProfile, QStringLiteral("natural"));
            copyProfileToken(params.profile.orientationMode, QStringLiteral("fixed"));
            params.profile.sampleHz = 200.0;
            params.profile.syncWindowMs = 5.0;
            params.profile.releaseHoldMs = 2.0;
            params.profile.smoothing = 0.16;
            params.profile.moveThreshold = 0.68;
            params.profile.velocityGain = 1.02;
            params.profile.pressureScale = 1.00;
            params.profile.majorDefault = 990;
            params.profile.minorDefault = 740;
            params.profile.azimuthDefault = 9000;
            params.profile.positionJitter = QPointF(0.00032, 0.00046);
            params.profile.majorJitter = 16.0;
            params.profile.minorJitter = 12.0;
            params.profile.azimuthJitter = 68.0;
            params.downPressure = 0.14f;
            params.upPressure = 0.015f;
            params.onsetMs = 14.0;
            params.riseMs = 18.0;
            params.holdMs = 28.0;
            params.fallMs = 24.0;
            params.peak = 0.96;
            params.jitterAmp = 0.012;
            params.jitterHz = 24.0;
            break;
        case HumanTouchPreset::ThumbMultiTap:
            copyProfileToken(params.profile.motionProfile, QStringLiteral("natural"));
            copyProfileToken(params.profile.orientationMode, QStringLiteral("fixed"));
            params.profile.sampleHz = 180.0;
            params.profile.syncWindowMs = 5.0;
            params.profile.releaseHoldMs = 2.0;
            params.profile.smoothing = 0.14;
            params.profile.moveThreshold = 0.64;
            params.profile.velocityGain = 1.02;
            params.profile.pressureScale = 0.93;
            params.profile.majorDefault = 920;
            params.profile.minorDefault = 680;
            params.profile.azimuthDefault = 9000;
            params.profile.positionJitter = QPointF(0.00026, 0.00038);
            params.profile.majorJitter = 10.0;
            params.profile.minorJitter = 8.0;
            params.profile.azimuthJitter = 48.0;
            params.downPressure = 0.11f;
            params.upPressure = 0.011f;
            params.onsetMs = 12.0;
            params.riseMs = 16.0;
            params.holdMs = 20.0;
            params.fallMs = 17.0;
            params.peak = 0.89;
            params.jitterAmp = 0.007;
            params.jitterHz = 26.0;
            break;
        case HumanTouchPreset::ThumbLookPad:
            copyProfileToken(params.profile.motionProfile, QStringLiteral("stable"));
            copyProfileToken(params.profile.orientationMode, QStringLiteral("half_range"));
            params.profile.sampleHz = 150.0;
            params.profile.syncWindowMs = 4.0;
            params.profile.releaseHoldMs = 18.0;
            params.profile.smoothing = 0.09;
            params.profile.moveThreshold = 0.34;
            params.profile.velocityGain = 1.00;
            params.profile.pressureScale = 1.05;
            params.profile.majorDefault = 910;
            params.profile.minorDefault = 670;
            params.profile.azimuthDefault = 9000;
            params.profile.positionJitter = QPointF(0.00012, 0.00016);
            params.profile.majorJitter = 4.0;
            params.profile.minorJitter = 3.5;
            params.profile.azimuthJitter = 20.0;
            params.downPressure = 0.29f;
            params.upPressure = 0.014f;
            params.onsetMs = 20.0;
            params.riseMs = 24.0;
            params.holdMs = 68.0;
            params.fallMs = 24.0;
            params.peak = 0.96;
            params.jitterAmp = 0.003;
            params.jitterHz = 14.0;
            break;
        case HumanTouchPreset::None:
        case HumanTouchPreset::ThumbDrag:
        case HumanTouchPreset::ThumbJoystick:
        case HumanTouchPreset::LookDrag:
            break;
    }
}

void applyHumanPresetToDrag(HumanTouchPreset preset, KeyMap::TouchDragParams &params)
{
    switch (preset) {
        case HumanTouchPreset::ThumbDrag:
            copyProfileToken(params.profile.motionProfile, QStringLiteral("natural"));
            copyProfileToken(params.profile.orientationMode, QStringLiteral("half_range"));
            params.profile.sampleHz = 156.0;
            params.profile.syncWindowMs = 4.0;
            params.profile.releaseHoldMs = 8.0;
            params.profile.smoothing = 0.13;
            params.profile.moveThreshold = 0.40;
            params.profile.velocityGain = 1.06;
            params.profile.pressureScale = 1.01;
            params.profile.majorDefault = 1120;
            params.profile.minorDefault = 1480;
            params.profile.azimuthDefault = 9000;
            params.profile.positionJitter = QPointF(0.00030, 0.00046);
            params.profile.majorJitter = 16.0;
            params.profile.minorJitter = 20.0;
            params.profile.azimuthJitter = 96.0;
            params.downPressure = 0.22f;
            params.movePressure = 0.34f;
            params.upPressure = 0.024f;
            break;
        case HumanTouchPreset::ThumbJoystick:
            copyProfileToken(params.profile.motionProfile, QStringLiteral("stable"));
            copyProfileToken(params.profile.orientationMode, QStringLiteral("half_range"));
            params.profile.sampleHz = 336.0;
            params.profile.syncWindowMs = 3.0;
            params.profile.releaseHoldMs = 2.0;
            params.profile.smoothing = 0.01;
            params.profile.moveThreshold = 0.02;
            params.profile.velocityGain = 1.28;
            params.profile.pressureScale = 1.02;
            params.profile.majorDefault = 132;
            params.profile.minorDefault = 110;
            params.profile.azimuthDefault = 9000;
            params.profile.positionJitter = QPointF(0.0, 0.0);
            params.profile.majorJitter = 0.0;
            params.profile.minorJitter = 0.0;
            params.profile.azimuthJitter = 0.0;
            params.downPressure = 0.24f;
            params.movePressure = 0.33f;
            params.upPressure = 0.018f;
            break;
        case HumanTouchPreset::LookDrag:
            copyProfileToken(params.profile.motionProfile, QStringLiteral("responsive"));
            copyProfileToken(params.profile.orientationMode, QStringLiteral("follow_motion"));
            params.profile.sampleHz = 336.0;
            params.profile.syncWindowMs = 2.0;
            params.profile.releaseHoldMs = 4.0;
            params.profile.smoothing = 0.12;
            params.profile.moveThreshold = 1.04;
            params.profile.velocityGain = 1.48;
            params.profile.pressureScale = 0.88;
            params.profile.majorDefault = 700;
            params.profile.minorDefault = 1060;
            params.profile.azimuthDefault = 9000;
            params.profile.positionJitter = QPointF(0.00038, 0.00058);
            params.profile.majorJitter = 10.0;
            params.profile.minorJitter = 15.0;
            params.profile.azimuthJitter = 144.0;
            params.downPressure = 0.115f;
            params.movePressure = 0.19f;
            params.upPressure = 0.016f;
            break;
        case HumanTouchPreset::ThumbLookPad:
            copyProfileToken(params.profile.motionProfile, QStringLiteral("stable"));
            copyProfileToken(params.profile.orientationMode, QStringLiteral("half_range"));
            params.profile.sampleHz = 156.0;
            params.profile.syncWindowMs = 4.0;
            params.profile.releaseHoldMs = 18.0;
            params.profile.smoothing = 0.07;
            params.profile.moveThreshold = 0.32;
            params.profile.velocityGain = 1.00;
            params.profile.pressureScale = 1.08;
            params.profile.majorDefault = 960;
            params.profile.minorDefault = 720;
            params.profile.azimuthDefault = 9000;
            params.profile.positionJitter = QPointF(0.00012, 0.00016);
            params.profile.majorJitter = 5.0;
            params.profile.minorJitter = 4.0;
            params.profile.azimuthJitter = 20.0;
            params.downPressure = 0.30f;
            params.movePressure = 0.31f;
            params.upPressure = 0.016f;
            break;
        case HumanTouchPreset::ThumbTap:
        case HumanTouchPreset::None:
            break;
    }
}

void compileHumanTouchTap(const KeyMap::HumanTouchProfile &human, KeyMap::DelayClickNode::TouchTapParams &params)
{
    applyHumanPresetToTap(resolveHumanTouchPreset(human), params);

    if (human.downPressure >= 0.0) {
        params.downPressure = qBound(0.0f, static_cast<float>(human.downPressure), 1.0f);
    }
    if (human.upPressure >= 0.0) {
        params.upPressure = qBound(0.0f, static_cast<float>(human.upPressure), 1.0f);
    }
    if (human.peakPressure >= 0.0) {
        params.peak = qBound<qreal>(0.0, human.peakPressure, 1.0);
    }
    if (human.onsetMs >= 0.0) {
        params.onsetMs = human.onsetMs;
    }
    if (human.riseMs >= 0.0) {
        params.riseMs = qMax<qreal>(1.0, human.riseMs);
    }
    if (human.holdMs >= 0.0) {
        params.holdMs = qMax<qreal>(1.0, human.holdMs);
    }
    if (human.fallMs >= 0.0) {
        params.fallMs = qMax<qreal>(1.0, human.fallMs);
    }
    if (human.tremorAmp >= 0.0) {
        params.jitterAmp = human.tremorAmp;
    }
    if (human.tremorHz >= 0.0) {
        params.jitterHz = qMax<qreal>(0.1, human.tremorHz);
    }
    if (human.major >= 0) {
        params.profile.majorDefault = human.major;
    }
    if (human.minor >= 0) {
        params.profile.minorDefault = human.minor;
    }
    if (human.azimuth != (std::numeric_limits<int>::min)()) {
        params.profile.azimuthDefault = human.azimuth;
    }
    if (human.positionNoise.x() >= 0.0) {
        params.profile.positionJitter.setX(human.positionNoise.x());
    }
    if (human.positionNoise.y() >= 0.0) {
        params.profile.positionJitter.setY(human.positionNoise.y());
    }
    if (human.majorNoise >= 0.0) {
        params.profile.majorJitter = human.majorNoise;
    }
    if (human.minorNoise >= 0.0) {
        params.profile.minorJitter = human.minorNoise;
    }
    if (human.azimuthNoise >= 0.0) {
        params.profile.azimuthJitter = human.azimuthNoise;
    }
}

void compileHumanTouchDrag(const KeyMap::HumanTouchProfile &human, KeyMap::TouchDragParams &params)
{
    applyHumanPresetToDrag(resolveHumanTouchPreset(human), params);

    if (human.downPressure >= 0.0) {
        params.downPressure = qBound(0.0f, static_cast<float>(human.downPressure), 1.0f);
    }
    if (human.movePressure >= 0.0) {
        params.movePressure = qBound(0.0f, static_cast<float>(human.movePressure), 1.0f);
    }
    if (human.upPressure >= 0.0) {
        params.upPressure = qBound(0.0f, static_cast<float>(human.upPressure), 1.0f);
    }
    if (human.major >= 0) {
        params.profile.majorDefault = human.major;
    }
    if (human.minor >= 0) {
        params.profile.minorDefault = human.minor;
    }
    if (human.azimuth != (std::numeric_limits<int>::min)()) {
        params.profile.azimuthDefault = human.azimuth;
    }
    if (human.positionNoise.x() >= 0.0) {
        params.profile.positionJitter.setX(human.positionNoise.x());
    }
    if (human.positionNoise.y() >= 0.0) {
        params.profile.positionJitter.setY(human.positionNoise.y());
    }
    if (human.majorNoise >= 0.0) {
        params.profile.majorJitter = human.majorNoise;
    }
    if (human.minorNoise >= 0.0) {
        params.profile.minorJitter = human.minorNoise;
    }
    if (human.azimuthNoise >= 0.0) {
        params.profile.azimuthJitter = human.azimuthNoise;
    }
}

KeyMap::DelayClickNode::TouchTapParams makeTapParamsWithPreset(
    HumanTouchPreset preset,
    const KeyMap::DelayClickNode::TouchTapParams &defaults)
{
    KeyMap::DelayClickNode::TouchTapParams params = defaults;
    const QString presetToken = humanTouchPresetToken(preset);
    if (!presetToken.isEmpty() && !params.human.preset[0]) {
        copyProfileToken(params.human.preset, presetToken);
    }
    if (params.human.preset[0]) {
        compileHumanTouchTap(params.human, params);
    }
    return params;
}

KeyMap::DelayClickNode::TouchTapParams makeTapParamsWithPreset(HumanTouchPreset preset)
{
    return makeTapParamsWithPreset(preset, KeyMap::DelayClickNode::TouchTapParams{});
}

KeyMap::TouchDragParams makeDragParamsWithPreset(
    HumanTouchPreset preset,
    const KeyMap::TouchDragParams &defaults)
{
    KeyMap::TouchDragParams params = defaults;
    const QString presetToken = humanTouchPresetToken(preset);
    if (!presetToken.isEmpty() && !params.human.preset[0]) {
        copyProfileToken(params.human.preset, presetToken);
    }
    if (params.human.preset[0]) {
        compileHumanTouchDrag(params.human, params);
    }
    return params;
}

KeyMap::TouchDragParams makeDragParamsWithPreset(HumanTouchPreset preset)
{
    return makeDragParamsWithPreset(preset, KeyMap::TouchDragParams{});
}

void readTapTimingObject(const QJsonObject &source, KeyMap::DelayClickNode::TouchTapParams &params)
{
    params.onsetMs = readNonNegativeReal(source, "onset_ms", params.onsetMs);
    params.onsetMs = readNonNegativeReal(source, "onsetMs", params.onsetMs);
    params.onsetMs = readNonNegativeReal(source, "onset_offset_ms", params.onsetMs);
    params.onsetMs = readNonNegativeReal(source, "onsetOffsetMs", params.onsetMs);
    params.riseMs = qMax<qreal>(1.0, readNonNegativeReal(source, "rise_ms", params.riseMs));
    params.riseMs = qMax<qreal>(1.0, readNonNegativeReal(source, "riseMs", params.riseMs));
    params.holdMs = qMax<qreal>(1.0, readNonNegativeReal(source, "hold_ms", params.holdMs));
    params.holdMs = qMax<qreal>(1.0, readNonNegativeReal(source, "holdMs", params.holdMs));
    params.fallMs = qMax<qreal>(1.0, readNonNegativeReal(source, "fall_ms", params.fallMs));
    params.fallMs = qMax<qreal>(1.0, readNonNegativeReal(source, "fallMs", params.fallMs));
    params.peak = qBound<qreal>(0.0, readNonNegativeReal(source, "peak", params.peak), 1.0);
    params.jitterAmp = readNonNegativeReal(source, "jitter_amp", params.jitterAmp);
    params.jitterAmp = readNonNegativeReal(source, "jitterAmp", params.jitterAmp);
    params.jitterHz = qMax<qreal>(0.1, readNonNegativeReal(source, "jitter_hz", params.jitterHz));
    params.jitterHz = qMax<qreal>(0.1, readNonNegativeReal(source, "jitterHz", params.jitterHz));
}
} // namespace

KeyMap::KeyMap(QObject *parent) : QObject(parent) {}

KeyMap::~KeyMap() {}

void KeyMap::loadKeyMap(const QString &json)
{
    QString errorString;
    QJsonParseError jsonError;
    QJsonDocument jsonDoc;
    QJsonObject rootObj;
    QPair<ActionType, int> switchKey;

    m_keyMapNodes.clear();
    m_rmapKey.clear();
    m_rmapMouse.clear();
    m_idxMouseMove = -1;
    m_idxSteerWheel = -1;
    m_idxWheelClickSequence = -1;
    m_switchKey = { AT_KEY, Qt::Key_QuoteLeft };

    jsonDoc = QJsonDocument::fromJson(json.toUtf8(), &jsonError);
    //解析json，验证其格式是否满足规则
    if (jsonError.error != QJsonParseError::NoError) {
        errorString = QString("json error: %1").arg(jsonError.errorString());
        goto parseError;
    }

    // switchKey
    rootObj = jsonDoc.object();

    if (!checkItemString(rootObj, "switchKey")) {
        errorString = QString("json error: no find switchKey");
        goto parseError;
    }

    switchKey = getItemKey(rootObj, "switchKey");
    if (switchKey.first == AT_INVALID) {
        errorString = QString("json error: switchKey invalid");
        goto parseError;
    }

    m_switchKey.type = switchKey.first;
    m_switchKey.key = switchKey.second;

    // mouseMoveMap
    if (checkItemObject(rootObj, "mouseMoveMap")) {
        QJsonObject mouseMoveMap = getItemObject(rootObj, "mouseMoveMap");
        KeyMapNode keyMapNode;
        keyMapNode.type = KMT_MOUSE_MOVE;

        if (checkItemObject(mouseMoveMap, "sensitivity")) {
            const QJsonObject sensitivity = mouseMoveMap.value("sensitivity").toObject();
            if (!checkItemDouble(sensitivity, "x") || !checkItemDouble(sensitivity, "y")) {
                errorString = QString("json error: mouseMoveMap.sensitivity.x/y are required");
                goto parseError;
            }
            keyMapNode.data.mouseMove.sensitivity.setX(static_cast<float>(getItemDouble(sensitivity, "x")));
            keyMapNode.data.mouseMove.sensitivity.setY(static_cast<float>(getItemDouble(sensitivity, "y")));
        } else {
            qreal speedRatioX = 0.0;
            qreal speedRatioY = 0.0;
            if (checkItemDouble(mouseMoveMap, "speedRatio")) {
                const qreal ratio = getItemDouble(mouseMoveMap, "speedRatio");
                speedRatioX = ratio;
                speedRatioY = ratio / 2.25;
            }
            if (checkItemDouble(mouseMoveMap, "speedRatioX")) {
                speedRatioX = getItemDouble(mouseMoveMap, "speedRatioX");
            }
            if (checkItemDouble(mouseMoveMap, "speedRatioY")) {
                speedRatioY = getItemDouble(mouseMoveMap, "speedRatioY");
            }
            if (speedRatioX <= 0.0 || speedRatioY <= 0.0) {
                errorString = QString("json error: mouseMoveMap.sensitivity or speedRatioX/Y is required");
                goto parseError;
            }
            keyMapNode.data.mouseMove.sensitivity.setX(static_cast<float>(1.0 / speedRatioX));
            keyMapNode.data.mouseMove.sensitivity.setY(static_cast<float>(1.0 / speedRatioY));
        }
        if (keyMapNode.data.mouseMove.sensitivity.x() < 0.0001f || keyMapNode.data.mouseMove.sensitivity.y() < 0.0001f) {
            errorString = QString("json error: mouseMoveMap.sensitivity minimum is 0.0001");
            goto parseError;
        }
        if (checkItemObject(mouseMoveMap, "autoSensitivity")) {
            const QJsonObject autoSensitivity = mouseMoveMap.value("autoSensitivity").toObject();
            bool enabled = true;
            if (autoSensitivity.contains("enabled")) {
                if (!autoSensitivity.value("enabled").isBool()) {
                    errorString = QString("json error: mouseMoveMap.autoSensitivity.enabled must be bool");
                    goto parseError;
                }
                enabled = autoSensitivity.value("enabled").toBool();
            }
            keyMapNode.data.mouseMove.autoSensitivity.enabled = enabled;
            if (enabled) {
                if (!checkItemDouble(autoSensitivity, "mouseDpi")) {
                    errorString = QString("json error: mouseMoveMap.autoSensitivity.mouseDpi is required when autoSensitivity is enabled");
                    goto parseError;
                }
                const qreal mouseDpi = getItemDouble(autoSensitivity, "mouseDpi");
                if (mouseDpi <= 0.0) {
                    errorString = QString("json error: mouseMoveMap.autoSensitivity.mouseDpi must be > 0");
                    goto parseError;
                }
                keyMapNode.data.mouseMove.autoSensitivity.mouseDpi = mouseDpi;
                if (checkItemDouble(autoSensitivity, "desktopDpiX")) {
                    keyMapNode.data.mouseMove.autoSensitivity.desktopDpiX = getItemDouble(autoSensitivity, "desktopDpiX");
                }
                if (checkItemDouble(autoSensitivity, "desktopDpiY")) {
                    keyMapNode.data.mouseMove.autoSensitivity.desktopDpiY = getItemDouble(autoSensitivity, "desktopDpiY");
                }
            }
        }

        QJsonObject freeLook;
        if (checkItemObject(mouseMoveMap, "freeLook")) {
            freeLook = mouseMoveMap.value("freeLook").toObject();
            if (!checkItemPos(freeLook, "centerPos")) {
                errorString = QString("json error: mouseMoveMap.freeLook.centerPos is required");
                goto parseError;
            }
            if (!checkItemDouble(freeLook, "width") || !checkItemDouble(freeLook, "height")) {
                errorString = QString("json error: mouseMoveMap.freeLook.width/height are required");
                goto parseError;
            }
            keyMapNode.data.mouseMove.freeLook.centerPos = getItemPos(freeLook, "centerPos");
            keyMapNode.data.mouseMove.freeLook.width = getItemDouble(freeLook, "width");
            keyMapNode.data.mouseMove.freeLook.height = getItemDouble(freeLook, "height");
        } else {
            if (!checkItemPos(mouseMoveMap, "startPos")) {
                errorString = QString("json error: mouseMoveMap.freeLook or legacy startPos is required");
                goto parseError;
            }
            keyMapNode.data.mouseMove.freeLook.centerPos = getItemPos(mouseMoveMap, "startPos");
            keyMapNode.data.mouseMove.freeLook.width = 0.90;
            keyMapNode.data.mouseMove.freeLook.height = 0.90;
        }
        if (keyMapNode.data.mouseMove.freeLook.width <= 0.0 || keyMapNode.data.mouseMove.freeLook.height <= 0.0
            || keyMapNode.data.mouseMove.freeLook.width > 1.0 || keyMapNode.data.mouseMove.freeLook.height > 1.0) {
            errorString = QString("json error: mouseMoveMap.freeLook.width/height must stay inside (0, 1]");
            goto parseError;
        }
        keyMapNode.data.mouseMove.freeLook.touch =
            getItemTouchDragParams(freeLook, "touch",
                                   makeDragParamsWithPreset(HumanTouchPreset::LookDrag));

        if (checkItemObject(mouseMoveMap, "anchoredLook") || checkItemObject(mouseMoveMap, "smallEyes")) {
            const bool legacySmallEyes = !checkItemObject(mouseMoveMap, "anchoredLook")
                && checkItemObject(mouseMoveMap, "smallEyes");
            const QJsonObject anchoredLook = legacySmallEyes
                ? mouseMoveMap.value("smallEyes").toObject()
                : mouseMoveMap.value("anchoredLook").toObject();
            if (!anchoredLook.contains("key") || !anchoredLook.value("key").isString()) {
                errorString = QString("json error: mouseMoveMap.anchoredLook.key is required");
                goto parseError;
            }
            const char *anchorPosKey = legacySmallEyes ? "pos" : "anchorPos";
            if (!checkItemPos(anchoredLook, anchorPosKey)) {
                errorString = QString("json error: mouseMoveMap.anchoredLook.anchorPos is required");
                goto parseError;
            }
            if (!checkItemBool(anchoredLook, "switchMap")) {
                errorString = QString("json error: mouseMoveMap.anchoredLook.switchMap is required");
                goto parseError;
            }

            const QPair<ActionType, int> key = getItemKey(anchoredLook, "key");
            if (key.first == AT_INVALID) {
                errorString = QString("json error: mouseMoveMap.anchoredLook invalid key: %1").arg(anchoredLook.value("key").toString());
                goto parseError;
            }

            keyMapNode.data.mouseMove.anchoredLook.type = key.first;
            keyMapNode.data.mouseMove.anchoredLook.key = key.second;
            keyMapNode.data.mouseMove.anchoredLook.anchorPos = getItemPos(anchoredLook, anchorPosKey);
            keyMapNode.data.mouseMove.anchoredLook.switchMap = getItemBool(anchoredLook, "switchMap");
            keyMapNode.data.mouseMove.anchoredLook.touch =
                getItemTouchDragParams(anchoredLook, "touch",
                                       makeDragParamsWithPreset(HumanTouchPreset::ThumbLookPad));
        }

        m_idxMouseMove = m_keyMapNodes.size();
        m_keyMapNodes.push_back(keyMapNode);
    }

    // keyMapNodes
    if (rootObj.contains("keyMapNodes") && rootObj.value("keyMapNodes").isArray()) {
        QJsonArray keyMapNodes = rootObj.value("keyMapNodes").toArray();
        QJsonObject node;
        int size = keyMapNodes.size();
        for (int i = 0; i < size; i++) {
            if (!keyMapNodes.at(i).isObject()) {
                errorString = QString("json error: keyMapNodes node must be json object");
                goto parseError;
            }
            node = keyMapNodes.at(i).toObject();
            if (!node.contains("type") || !node.value("type").isString()) {
                errorString = QString("json error: keyMapNodes no find node type");
                goto parseError;
            }

            KeyMap::KeyMapType type = getItemKeyMapType(node, "type");
            switch (type) {
            case KeyMap::KMT_CLICK: {
                // safe check
                if (!checkForClick(node)) {
                    qWarning() << "json error: keyMapNodes node format error";
                    break;
                }
                QPair<ActionType, int> key = getItemKey(node, "key");
                if (key.first == AT_INVALID) {
                    qWarning() << "json error: keyMapNodes node invalid key: " << node.value("key").toString();
                    break;
                }
                KeyMapNode keyMapNode;
                keyMapNode.type = type;
                keyMapNode.data.click.keyNode.type = key.first;
                keyMapNode.data.click.keyNode.key = key.second;
                keyMapNode.data.click.keyNode.pos = getItemPos(node, "pos");
                keyMapNode.data.click.switchMap = getItemBool(node, "switchMap");
                keyMapNode.data.click.keyNode.androidKey = static_cast<AndroidKeycode>(getItemDouble(node, "androidKey"));
                keyMapNode.data.click.keyNode.touch =
                    getItemTouchTapParams(node, "touch",
                                          makeTapParamsWithPreset(HumanTouchPreset::ThumbTap));
                m_keyMapNodes.push_back(keyMapNode);
            } break;
            case KeyMap::KMT_CLICK_TWICE: {
                // safe check
                if (!checkForClickTwice(node)) {
                    qWarning() << "json error: keyMapNodes node format error";
                    break;
                }

                QPair<ActionType, int> key = getItemKey(node, "key");
                if (key.first == AT_INVALID) {
                    qWarning() << "json error: keyMapNodes node invalid key: " << node.value("key").toString();
                    break;
                }
                KeyMapNode keyMapNode;
                keyMapNode.type = type;
                keyMapNode.data.clickTwice.keyNode.type = key.first;
                keyMapNode.data.clickTwice.keyNode.key = key.second;
                keyMapNode.data.clickTwice.keyNode.pos = getItemPos(node, "pos");
                keyMapNode.data.clickTwice.keyNode.androidKey = static_cast<AndroidKeycode>(getItemDouble(node, "androidKey"));
                keyMapNode.data.clickTwice.keyNode.touch =
                    getItemTouchTapParams(node, "touch",
                                          makeTapParamsWithPreset(HumanTouchPreset::ThumbTap));
                m_keyMapNodes.push_back(keyMapNode);
            } break;
            case KeyMap::KMT_CLICK_MULTI: {
                // safe check
                if (!checkForClickMulti(node)) {
                    qWarning() << "json error: keyMapNodes node format error";
                    break;
                }
                QPair<ActionType, int> key = getItemKey(node, "key");
                if (key.first == AT_INVALID) {
                    qWarning() << "json error: keyMapNodes node invalid key: " << node.value("key").toString();
                    break;
                }
                KeyMapNode keyMapNode;
                keyMapNode.type = type;
                keyMapNode.data.clickMulti.keyNode.type = key.first;
                keyMapNode.data.clickMulti.keyNode.key = key.second;
                keyMapNode.data.clickMulti.keyNode.touch =
                    getItemTouchTapParams(node, "touch",
                                          makeTapParamsWithPreset(HumanTouchPreset::ThumbMultiTap));

                QJsonArray clickNodes = node.value("clickNodes").toArray();
                QJsonObject clickNode;
                keyMapNode.data.clickMulti.keyNode.delayClickNodesCount = 0;

                for (int i = 0; i < clickNodes.size(); i++) {
                    if (i >= MAX_DELAY_CLICK_NODES) {
                        qInfo() << "clickNodes too much, up to " << MAX_DELAY_CLICK_NODES;
                        break;
                    }
                    clickNode = clickNodes.at(i).toObject();
                    DelayClickNode delayClickNode;
                    delayClickNode.delay = getItemDouble(clickNode, "delay");
                    delayClickNode.pos = getItemPos(clickNode, "pos");
                    delayClickNode.touch =
                        getItemTouchTapParams(clickNode, "touch", keyMapNode.data.clickMulti.keyNode.touch);
                    keyMapNode.data.clickMulti.keyNode.delayClickNodes[i] = delayClickNode;
                    keyMapNode.data.clickMulti.keyNode.delayClickNodesCount++;
                }

                m_keyMapNodes.push_back(keyMapNode);
            } break;
            case KeyMap::KMT_WHEEL_CLICK_SEQUENCE: {
                if (m_idxWheelClickSequence != -1) {
                    qWarning() << "json error: KMT_WHEEL_CLICK_SEQUENCE can appear at most once";
                    break;
                }
                if (!checkForWheelClickSequence(node)) {
                    qWarning() << "json error: keyMapNodes node format error";
                    break;
                }

                KeyMapNode keyMapNode;
                keyMapNode.type = type;
                keyMapNode.data.wheelClickSequence.touch =
                    getItemTouchTapParams(node, "touch",
                                          makeTapParamsWithPreset(HumanTouchPreset::ThumbTap));
                keyMapNode.data.wheelClickSequence.startIndex =
                    node.contains("startIndex") ? qRound(getItemDouble(node, "startIndex")) : 0;
                keyMapNode.data.wheelClickSequence.wrap =
                    node.contains("wrap") ? getItemBool(node, "wrap") : true;

                if (checkItemString(node, "wheelUp")) {
                    bool ok = false;
                    const int action = parseWheelClickSequenceActionToken(getItemString(node, "wheelUp"), &ok);
                    if (!ok) {
                        qWarning() << "json error: keyMapNodes node invalid wheelUp:" << node.value("wheelUp").toString();
                        break;
                    }
                    keyMapNode.data.wheelClickSequence.wheelUpAction = action;
                }
                if (checkItemString(node, "wheelDown")) {
                    bool ok = false;
                    const int action = parseWheelClickSequenceActionToken(getItemString(node, "wheelDown"), &ok);
                    if (!ok) {
                        qWarning() << "json error: keyMapNodes node invalid wheelDown:" << node.value("wheelDown").toString();
                        break;
                    }
                    keyMapNode.data.wheelClickSequence.wheelDownAction = action;
                }

                QJsonArray sequenceNodes = node.value("sequenceNodes").toArray();
                keyMapNode.data.wheelClickSequence.sequenceNodesCount = 0;
                for (int i = 0; i < sequenceNodes.size(); ++i) {
                    if (i >= MAX_DELAY_CLICK_NODES) {
                        qInfo() << "sequenceNodes too much, up to " << MAX_DELAY_CLICK_NODES;
                        break;
                    }
                    const QJsonObject sequenceNode = sequenceNodes.at(i).toObject();
                    DelayClickNode clickNode;
                    clickNode.pos = getItemPos(sequenceNode, "pos");
                    clickNode.touch =
                        getItemTouchTapParams(sequenceNode, "touch",
                                              keyMapNode.data.wheelClickSequence.touch);
                    keyMapNode.data.wheelClickSequence.sequenceNodes[i] = clickNode;
                    keyMapNode.data.wheelClickSequence.sequenceNodesCount++;
                }

                m_idxWheelClickSequence = m_keyMapNodes.size();
                m_keyMapNodes.push_back(keyMapNode);
            } break;
            case KeyMap::KMT_STEER_WHEEL: {
                // safe check
                if (!checkForSteerWhell(node)) {
                    qWarning() << "json error: keyMapNodes node format error";
                    break;
                }
                QPair<ActionType, int> leftKey = getItemKey(node, "leftKey");
                QPair<ActionType, int> rightKey = getItemKey(node, "rightKey");
                QPair<ActionType, int> upKey = getItemKey(node, "upKey");
                QPair<ActionType, int> downKey = getItemKey(node, "downKey");
                if (leftKey.first == AT_INVALID || rightKey.first == AT_INVALID || upKey.first == AT_INVALID || downKey.first == AT_INVALID) {
                    if (leftKey.first == AT_INVALID) {
                        qWarning() << "json error: keyMapNodes node invalid key: " << node.value("leftKey").toString();
                    }
                    if (rightKey.first == AT_INVALID) {
                        qWarning() << "json error: keyMapNodes node invalid key: " << node.value("rightKey").toString();
                    }
                    if (upKey.first == AT_INVALID) {
                        qWarning() << "json error: keyMapNodes node invalid key: " << node.value("upKey").toString();
                    }
                    if (downKey.first == AT_INVALID) {
                        qWarning() << "json error: keyMapNodes node invalid key: " << node.value("downKey").toString();
                    }
                    break;
                }

                KeyMapNode keyMapNode;
                keyMapNode.type = type;

                keyMapNode.data.steerWheel.left = { leftKey.first, leftKey.second, QPointF(0, 0), QPointF(0, 0), getItemDouble(node, "leftOffset") };
                keyMapNode.data.steerWheel.right = { rightKey.first, rightKey.second, QPointF(0, 0), QPointF(0, 0), getItemDouble(node, "rightOffset") };
                keyMapNode.data.steerWheel.up = { upKey.first, upKey.second, QPointF(0, 0), QPointF(0, 0), getItemDouble(node, "upOffset") };
                keyMapNode.data.steerWheel.down = { downKey.first, downKey.second, QPointF(0, 0), QPointF(0, 0), getItemDouble(node, "downOffset") };

                keyMapNode.data.steerWheel.centerPos = getItemPos(node, "centerPos");
                if (checkItemDouble(node, "radiusMin")) {
                    keyMapNode.data.steerWheel.radiusMin = qMax<qreal>(0.01, getItemDouble(node, "radiusMin"));
                }
                if (checkItemDouble(node, "radiusMax")) {
                    keyMapNode.data.steerWheel.radiusMax = qMax<qreal>(keyMapNode.data.steerWheel.radiusMin,
                                                                       getItemDouble(node, "radiusMax"));
                }
                keyMapNode.data.steerWheel.touch =
                    getItemTouchDragParams(node, "touch",
                                           makeDragParamsWithPreset(HumanTouchPreset::ThumbJoystick));
                m_idxSteerWheel = m_keyMapNodes.size();
                m_keyMapNodes.push_back(keyMapNode);
            } break;
            case KeyMap::KMT_DRAG: {
                // safe check
                if (!checkForDrag(node)) {
                    qWarning() << "json error: keyMapNodes node format error";
                    break;
                }

                QPair<ActionType, int> key = getItemKey(node, "key");
                if (key.first == AT_INVALID) {
                    qWarning() << "json error: keyMapNodes node invalid key: " << node.value("key").toString();
                    break;
                }
                KeyMapNode keyMapNode;
                keyMapNode.type = type;
                keyMapNode.data.drag.keyNode.type = key.first;
                keyMapNode.data.drag.keyNode.key = key.second;
                keyMapNode.data.drag.keyNode.pos = getItemPos(node, "startPos");
                keyMapNode.data.drag.keyNode.extendPos = getItemPos(node, "endPos");
                // Read optional drag delay parameters
                keyMapNode.data.drag.startDelay = node.contains("startDelay") ? 
                    static_cast<quint32>(getItemDouble(node, "startDelay")) : 0;
                keyMapNode.data.drag.dragSpeed = node.contains("dragSpeed") ? 
                    static_cast<float>(getItemDouble(node, "dragSpeed")) : 1.0f;
                keyMapNode.data.drag.touch =
                    getItemTouchDragParams(node, "touch",
                                           makeDragParamsWithPreset(HumanTouchPreset::ThumbDrag));
                m_keyMapNodes.push_back(keyMapNode);
                break;
            }
            case KeyMap::KMT_ANDROID_KEY: {
                // safe check
                if (!checkForAndroidKey(node)) {
                    qWarning() << "json error: keyMapNodes node format error";
                    break;
                }

                QPair<ActionType, int> key = getItemKey(node, "key");
                if (key.first == AT_INVALID) {
                    qWarning() << "json error: keyMapNodes node invalid key: " << node.value("key").toString();
                    break;
                }
                KeyMapNode keyMapNode;
                keyMapNode.type = type;
                keyMapNode.data.androidKey.keyNode.type = key.first;
                keyMapNode.data.androidKey.keyNode.key = key.second;
                keyMapNode.data.androidKey.keyNode.androidKey = static_cast<AndroidKeycode>(getItemDouble(node, "androidKey"));
                m_keyMapNodes.push_back(keyMapNode);
            } break;
            default:
                qWarning() << "json error: keyMapNodes invalid node type:" << node.value("type").toString();
                break;
            }
        }
    }
    // this must be called after m_keyMapNodes is stable
    makeReverseMap();
    qInfo() << "Script updated, current keymap mode:normal, Press ` key to switch keymap mode";

parseError:
    if (!errorString.isEmpty()) {
        qWarning() << errorString;
    }
    return;
}

const KeyMap::KeyMapNode &KeyMap::getKeyMapNode(int key) const
{
    auto *invalidNode = const_cast<KeyMapNode *>(&m_invalidNode);
    auto *p = m_rmapKey.value(key, invalidNode);
    if (p == invalidNode) {
        return *m_rmapMouse.value(key, invalidNode);
    }
    return *p;
}

const KeyMap::KeyMapNode &KeyMap::getKeyMapNodeKey(int key) const
{
    auto *invalidNode = const_cast<KeyMapNode *>(&m_invalidNode);
    return *m_rmapKey.value(key, invalidNode);
}

const KeyMap::KeyMapNode &KeyMap::getKeyMapNodeMouse(int key) const
{
    auto *invalidNode = const_cast<KeyMapNode *>(&m_invalidNode);
    return *m_rmapMouse.value(key, invalidNode);
}

bool KeyMap::isSwitchOnKeyboard() const
{
    return m_switchKey.type == AT_KEY;
}

int KeyMap::getSwitchKey() const
{
    return m_switchKey.key;
}

const KeyMap::KeyMapNode &KeyMap::getMouseMoveMap() const
{
    return m_keyMapNodes[m_idxMouseMove];
}

bool KeyMap::isValidMouseMoveMap() const
{
    return m_idxMouseMove != -1;
}

bool KeyMap::isValidSteerWheelMap() const
{
    return m_idxSteerWheel != -1;
}

bool KeyMap::isValidWheelClickSequenceMap() const
{
    return m_idxWheelClickSequence != -1;
}

const KeyMap::KeyMapNode &KeyMap::getSteerWheelMap() const
{
    return m_keyMapNodes[m_idxSteerWheel];
}

const KeyMap::KeyMapNode &KeyMap::getWheelClickSequenceMap() const
{
    return m_keyMapNodes[m_idxWheelClickSequence];
}

void KeyMap::makeReverseMap()
{
    m_rmapKey.clear();
    m_rmapMouse.clear();
    for (int i = 0; i < m_keyMapNodes.size(); ++i) {
        auto &node = m_keyMapNodes[i];
        switch (node.type) {
        case KMT_CLICK: {
            QMultiHash<int, KeyMapNode *> &m = node.data.click.keyNode.type == AT_KEY ? m_rmapKey : m_rmapMouse;
            m.insert(node.data.click.keyNode.key, &node);
        } break;
        case KMT_CLICK_TWICE: {
            QMultiHash<int, KeyMapNode *> &m = node.data.clickTwice.keyNode.type == AT_KEY ? m_rmapKey : m_rmapMouse;
            m.insert(node.data.clickTwice.keyNode.key, &node);
        } break;
        case KMT_CLICK_MULTI: {
            QMultiHash<int, KeyMapNode *> &m = node.data.clickMulti.keyNode.type == AT_KEY ? m_rmapKey : m_rmapMouse;
            m.insert(node.data.clickMulti.keyNode.key, &node);
        } break;
        case KMT_WHEEL_CLICK_SEQUENCE:
            break;
        case KMT_STEER_WHEEL: {
            QMultiHash<int, KeyMapNode *> &ml = node.data.steerWheel.left.type == AT_KEY ? m_rmapKey : m_rmapMouse;
            ml.insert(node.data.steerWheel.left.key, &node);
            QMultiHash<int, KeyMapNode *> &mr = node.data.steerWheel.right.type == AT_KEY ? m_rmapKey : m_rmapMouse;
            mr.insert(node.data.steerWheel.right.key, &node);
            QMultiHash<int, KeyMapNode *> &mu = node.data.steerWheel.up.type == AT_KEY ? m_rmapKey : m_rmapMouse;
            mu.insert(node.data.steerWheel.up.key, &node);
            QMultiHash<int, KeyMapNode *> &md = node.data.steerWheel.down.type == AT_KEY ? m_rmapKey : m_rmapMouse;
            md.insert(node.data.steerWheel.down.key, &node);
        } break;
        case KMT_DRAG: {
            QMultiHash<int, KeyMapNode *> &m = node.data.drag.keyNode.type == AT_KEY ? m_rmapKey : m_rmapMouse;
            m.insert(node.data.drag.keyNode.key, &node);
        } break;
        case KMT_ANDROID_KEY: {
            QMultiHash<int, KeyMapNode *> &m = node.data.androidKey.keyNode.type == AT_KEY ? m_rmapKey : m_rmapMouse;
            m.insert(node.data.androidKey.keyNode.key, &node);
        } break;
        default:
            break;
        }
    }
}

QString KeyMap::getItemString(const QJsonObject &node, const QString &name)
{
    return node.value(name).toString();
}

double KeyMap::getItemDouble(const QJsonObject &node, const QString &name)
{
    return node.value(name).toDouble();
}

bool KeyMap::getItemBool(const QJsonObject &node, const QString &name)
{
    return node.value(name).toBool(false);
}

QJsonObject KeyMap::getItemObject(const QJsonObject &node, const QString &name)
{
    return node.value(name).toObject();
}

QPointF KeyMap::getItemPos(const QJsonObject &node, const QString &name)
{
    QJsonObject pos = node.value(name).toObject();
    return QPointF(pos.value("x").toDouble(), pos.value("y").toDouble());
}

KeyMap::DelayClickNode::TouchTapParams KeyMap::getItemTouchTapParams(const QJsonObject &node, const QString &name, const DelayClickNode::TouchTapParams &defaults)
{
    DelayClickNode::TouchTapParams params = defaults;

    auto readTapParams = [&](const QJsonObject &source) {
        if (hasJsonObject(source, "human")) {
            readHumanTouchObject(jsonObject(source, "human"), params.human);
            compileHumanTouchTap(params.human, params);
        }
        if (hasJsonObject(source, "humanTouch")) {
            readHumanTouchObject(jsonObject(source, "humanTouch"), params.human);
            compileHumanTouchTap(params.human, params);
        }

        if (hasJsonDouble(source, "down_pressure")) {
            params.downPressure = qBound(0.0f, static_cast<float>(jsonDouble(source, "down_pressure")), 1.0f);
        }
        if (hasJsonDouble(source, "downPressure")) {
            params.downPressure = qBound(0.0f, static_cast<float>(jsonDouble(source, "downPressure")), 1.0f);
        }
        if (hasJsonDouble(source, "up_pressure")) {
            params.upPressure = qBound(0.0f, static_cast<float>(jsonDouble(source, "up_pressure")), 1.0f);
        }
        if (hasJsonDouble(source, "upPressure")) {
            params.upPressure = qBound(0.0f, static_cast<float>(jsonDouble(source, "upPressure")), 1.0f);
        }

        readTapTimingObject(source, params);
        readTouchProfileObject(source, params.profile);

        if (hasJsonObject(source, "timing")) {
            readTapTimingObject(jsonObject(source, "timing"), params);
        }
    };

    // Top-level aliases are kept for migration convenience.
    readTapParams(node);

    if (checkItemObject(node, name)) {
        readTapParams(getItemObject(node, name));
    }

    return params;
}

KeyMap::TouchDragParams KeyMap::getItemTouchDragParams(const QJsonObject &node, const QString &name, const TouchDragParams &defaults)
{
    TouchDragParams params = defaults;

    auto readDragParams = [&](const QJsonObject &source) {
        if (hasJsonObject(source, "human")) {
            readHumanTouchObject(jsonObject(source, "human"), params.human);
            compileHumanTouchDrag(params.human, params);
        }
        if (hasJsonObject(source, "humanTouch")) {
            readHumanTouchObject(jsonObject(source, "humanTouch"), params.human);
            compileHumanTouchDrag(params.human, params);
        }

        if (hasJsonDouble(source, "down_pressure")) {
            params.downPressure = qBound(0.0f, static_cast<float>(jsonDouble(source, "down_pressure")), 1.0f);
        }
        if (hasJsonDouble(source, "downPressure")) {
            params.downPressure = qBound(0.0f, static_cast<float>(jsonDouble(source, "downPressure")), 1.0f);
        }
        if (hasJsonDouble(source, "move_pressure")) {
            params.movePressure = qBound(0.0f, static_cast<float>(jsonDouble(source, "move_pressure")), 1.0f);
        }
        if (hasJsonDouble(source, "movePressure")) {
            params.movePressure = qBound(0.0f, static_cast<float>(jsonDouble(source, "movePressure")), 1.0f);
        }
        if (hasJsonDouble(source, "up_pressure")) {
            params.upPressure = qBound(0.0f, static_cast<float>(jsonDouble(source, "up_pressure")), 1.0f);
        }
        if (hasJsonDouble(source, "upPressure")) {
            params.upPressure = qBound(0.0f, static_cast<float>(jsonDouble(source, "upPressure")), 1.0f);
        }

        readTouchProfileObject(source, params.profile);
    };

    // Top-level aliases are kept for migration convenience.
    readDragParams(node);

    if (checkItemObject(node, name)) {
        readDragParams(getItemObject(node, name));
    }

    return params;
}

QPair<KeyMap::ActionType, int> KeyMap::getItemKey(const QJsonObject &node, const QString &name)
{
    QString value = getItemString(node, name);
    int key = m_metaEnumKey.keyToValue(value.toStdString().c_str());
    int btn = m_metaEnumMouseButtons.keyToValue(value.toStdString().c_str());
    if (key == -1 && btn == -1) {
        return { AT_INVALID, -1 };
    } else if (key != -1) {
        return { AT_KEY, key };
    } else {
        return { AT_MOUSE, btn };
    }
}

KeyMap::KeyMapType KeyMap::getItemKeyMapType(const QJsonObject &node, const QString &name)
{
    QString value = getItemString(node, name);
    return static_cast<KeyMap::KeyMapType>(m_metaEnumKeyMapType.keyToValue(value.toStdString().c_str()));
}

bool KeyMap::checkItemString(const QJsonObject &node, const QString &name)
{
    return node.contains(name) && node.value(name).isString();
}

bool KeyMap::checkItemDouble(const QJsonObject &node, const QString &name)
{
    return node.contains(name) && node.value(name).isDouble();
}

bool KeyMap::checkItemBool(const QJsonObject &node, const QString &name)
{
    return node.contains(name) && node.value(name).isBool();
}

bool KeyMap::checkItemObject(const QJsonObject &node, const QString &name)
{
    return node.contains(name) && node.value(name).isObject();
}

bool KeyMap::checkItemPos(const QJsonObject &node, const QString &name)
{
    if (node.contains(name) && node.value(name).isObject()) {
        QJsonObject pos = node.value(name).toObject();
        return pos.contains("x") && pos.value("x").isDouble() && pos.contains("y") && pos.value("y").isDouble();
    }
    return false;
}

bool KeyMap::checkForClick(const QJsonObject &node)
{
    return checkForClickTwice(node) && checkItemBool(node, "switchMap");
}

bool KeyMap::checkForClickMulti(const QJsonObject &node)
{
    bool ret = true;

    if (!node.contains("clickNodes") || !node.value("clickNodes").isArray()) {
        qWarning("json error: no find clickNodes");
        return false;
    }

    QJsonArray clickNodes = node.value("clickNodes").toArray();
    QJsonObject clickNode;
    int size = clickNodes.size();
    if (0 == size) {
        qWarning("json error: clickNodes is empty");
        return false;
    }

    for (int i = 0; i < size; i++) {
        if (!clickNodes.at(i).isObject()) {
            qWarning("json error: clickNodes node must be json object");
            ret = false;
            break;
        }

        clickNode = clickNodes.at(i).toObject();
        if (!checkForDelayClickNode(clickNode)) {
            ret = false;
            break;
        }
    }

    return ret;
}

bool KeyMap::checkForDelayClickNode(const QJsonObject &node)
{
    return checkItemPos(node, "pos") && checkItemDouble(node, "delay");
}

bool KeyMap::checkForWheelClickSequence(const QJsonObject &node)
{
    if (!node.contains("sequenceNodes") || !node.value("sequenceNodes").isArray()) {
        qWarning("json error: no find sequenceNodes");
        return false;
    }

    const QJsonArray sequenceNodes = node.value("sequenceNodes").toArray();
    if (sequenceNodes.isEmpty()) {
        qWarning("json error: sequenceNodes is empty");
        return false;
    }

    if (node.contains("startIndex") && !node.value("startIndex").isDouble()) {
        qWarning("json error: startIndex must be number");
        return false;
    }
    if (node.contains("wrap") && !node.value("wrap").isBool()) {
        qWarning("json error: wrap must be bool");
        return false;
    }
    if (node.contains("wheelUp") && !node.value("wheelUp").isString()) {
        qWarning("json error: wheelUp must be string");
        return false;
    }
    if (node.contains("wheelDown") && !node.value("wheelDown").isString()) {
        qWarning("json error: wheelDown must be string");
        return false;
    }

    for (int i = 0; i < sequenceNodes.size(); ++i) {
        if (!sequenceNodes.at(i).isObject()) {
            qWarning("json error: sequenceNodes node must be json object");
            return false;
        }
        const QJsonObject sequenceNode = sequenceNodes.at(i).toObject();
        if (!checkItemPos(sequenceNode, "pos")) {
            qWarning("json error: sequenceNodes node must contain pos");
            return false;
        }
    }

    return true;
}

bool KeyMap::checkForClickTwice(const QJsonObject &node)
{
    return checkItemString(node, "key") && checkItemPos(node, "pos");
}

bool KeyMap::checkForAndroidKey(const QJsonObject &node)
{
    return checkItemString(node, "key") && checkItemDouble(node, "androidKey");
}

bool KeyMap::checkForSteerWhell(const QJsonObject &node)
{
    return checkItemString(node, "leftKey") && checkItemString(node, "rightKey") && checkItemString(node, "upKey") && checkItemString(node, "downKey")
           && checkItemDouble(node, "leftOffset") && checkItemDouble(node, "rightOffset") && checkItemDouble(node, "upOffset")
           && checkItemDouble(node, "downOffset") && checkItemPos(node, "centerPos");
}

bool KeyMap::checkForDrag(const QJsonObject &node)
{
    return checkItemString(node, "key") && checkItemPos(node, "startPos") && checkItemPos(node, "endPos");
}
