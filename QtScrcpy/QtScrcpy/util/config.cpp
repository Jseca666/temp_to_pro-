#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>

#include "../ai/aimodelcatalog.h"
#include "QtScrcpyCoreDef.h"
#include "config.h"
#ifdef Q_OS_OSX
#include "path.h"
#endif

#define GROUP_COMMON "common"

// config
#define COMMON_LANGUAGE_KEY "Language"
#define COMMON_LANGUAGE_DEF "Auto"

#define COMMON_TITLE_KEY "WindowTitle"
#define COMMON_TITLE_DEF QCoreApplication::applicationName()

#define COMMON_PUSHFILE_KEY "PushFilePath"
#define COMMON_PUSHFILE_DEF "/sdcard/"

#define COMMON_SERVER_PATH_KEY "ServerPath"
#define COMMON_SERVER_PATH_DEF QSC_SCRCPY_SERVER_REMOTE_PATH

#define COMMON_MAX_FPS_KEY "MaxFps"
#define COMMON_MAX_FPS_DEF 0

#define COMMON_DESKTOP_OPENGL_KEY "UseDesktopOpenGL"
#define COMMON_DESKTOP_OPENGL_DEF 2

#define COMMON_SKIN_KEY "UseSkin"
#define COMMON_SKIN_DEF 1

#define COMMON_RENDER_EXPIRED_FRAMES_KEY "RenderExpiredFrames"
#define COMMON_RENDER_EXPIRED_FRAMES_DEF 0

#define COMMON_ADB_PATH_KEY "AdbPath"
#define COMMON_ADB_PATH_DEF ""

#define COMMON_LOG_LEVEL_KEY "LogLevel"
#define COMMON_LOG_LEVEL_DEF "info"

#define COMMON_CODEC_OPTIONS_KEY "CodecOptions"
#define COMMON_CODEC_OPTIONS_DEF ""

#define COMMON_CODEC_NAME_KEY "CodecName"
#define COMMON_CODEC_NAME_DEF ""

// user config
#define COMMON_RECORD_KEY "RecordPath"
#define COMMON_RECORD_DEF ""

#define COMMON_BOOT_SERIAL_KEY "BootSerial"
#define COMMON_BOOT_SERIAL_DEF ""

#define COMMON_BOOT_GAME_SCRIPT_KEY "BootGameScript"
#define COMMON_BOOT_GAME_SCRIPT_DEF ""

#define COMMON_AUTO_BOOT_START_KEY "AutoBootStart"
#define COMMON_AUTO_BOOT_START_DEF false

#define COMMON_BITRATE_KEY "BitRate"
#define COMMON_BITRATE_DEF 2000000

#define COMMON_MAX_SIZE_INDEX_KEY "MaxSizeIndex"
#define COMMON_MAX_SIZE_INDEX_DEF 2

#define COMMON_RECORD_FORMAT_INDEX_KEY "RecordFormatIndex"
#define COMMON_RECORD_FORMAT_INDEX_DEF 0

#define COMMON_RECORD_MAX_FPS_KEY "RecordMaxFps"
#define COMMON_RECORD_MAX_FPS_DEF 0

#define COMMON_LOCK_ORIENTATION_INDEX_KEY "LockDirectionIndex"
#define COMMON_LOCK_ORIENTATION_INDEX_DEF 0

#define COMMON_RECORD_CODEC_NAME_KEY "RecordCodecName"
#define COMMON_RECORD_CODEC_NAME_DEF ""

#define COMMON_RECORD_CODEC_OPTIONS_KEY "RecordCodecOptions"
#define COMMON_RECORD_CODEC_OPTIONS_DEF ""

#define COMMON_AI_DETECTION_ENABLED_KEY "AiDetectionEnabled"
#define COMMON_AI_DETECTION_ENABLED_DEF false

#define COMMON_AI_MODEL_PATH_KEY "AiModelPath"
#define COMMON_AI_MODEL_PATH_DEF ""

#define COMMON_AI_CONFIDENCE_THRESHOLD_KEY "AiConfidenceThreshold"
#define COMMON_AI_CONFIDENCE_THRESHOLD_DEF 0.30

#define COMMON_AI_TOUCH_GAIN_KEY "AiTouchGain"
#define COMMON_AI_TOUCH_GAIN_DEF AiControlSettings::kAiTouchDefaultGain

#define COMMON_AI_TOUCH_VERTICAL_GAIN_KEY "AiTouchVerticalGain"
#define COMMON_AI_TOUCH_VERTICAL_GAIN_DEF AiControlSettings::kAiTouchDefaultVerticalGain

#define COMMON_AI_TOUCH_VELOCITY_LEAD_KEY "AiTouchVelocityLead"
#define COMMON_AI_TOUCH_VELOCITY_LEAD_DEF AiControlSettings::kAiTouchDefaultVelocityLead

#define COMMON_AI_TOUCH_INTEGRAL_GAIN_KEY "AiTouchIntegralGain"
#define COMMON_AI_TOUCH_INTEGRAL_GAIN_DEF AiControlSettings::kAiTouchDefaultIntegralGain

#define COMMON_AI_TOUCH_DERIVATIVE_GAIN_KEY "AiTouchDerivativeGain"
#define COMMON_AI_TOUCH_DERIVATIVE_GAIN_DEF AiControlSettings::kAiTouchDefaultDerivativeGain

#define COMMON_AI_TOUCH_MAX_STEP_SCALE_KEY "AiTouchMaxStepScale"
#define COMMON_AI_TOUCH_MAX_STEP_SCALE_DEF AiControlSettings::kAiTouchDefaultMaxStepScale

#define COMMON_AI_TOUCH_DEADZONE_PX_KEY "AiTouchDeadzonePx"
#define COMMON_AI_TOUCH_DEADZONE_PX_DEF AiControlSettings::kAiTouchDefaultDeadzonePx

#define COMMON_AI_FILTER_RESPONSE_SCALE_KEY "AiFilterResponseScale"
#define COMMON_AI_FILTER_RESPONSE_SCALE_DEF AiControlSettings::kAiFilterDefaultResponseScale

#define COMMON_AI_PREDICTION_LEAD_SCALE_KEY "AiPredictionLeadScale"
#define COMMON_AI_PREDICTION_LEAD_SCALE_DEF AiControlSettings::kAiPredictionDefaultLeadScale

#define COMMON_AI_LOST_PREDICTION_FRAMES_KEY "AiLostPredictionFrames"
#define COMMON_AI_LOST_PREDICTION_FRAMES_DEF AiControlSettings::kAiPredictionMaxLostFrames

#define COMMON_AI_RAW_OBSERVATION_KEY "AiRawObservation"
#define COMMON_AI_RAW_OBSERVATION_DEF AiControlSettings::kAiFilterDefaultRawObservation

#define COMMON_AI_CONTROL_ENABLED_KEY "AiControlEnabled"
#define COMMON_AI_CONTROL_ENABLED_DEF false

#define COMMON_AI_CONTROL_DRY_RUN_KEY "AiControlDryRun"
#define COMMON_AI_CONTROL_DRY_RUN_DEF true

#define COMMON_AI_AIM_TRIGGER_KEY_KEY "AiAimTriggerKey"
#define COMMON_AI_AIM_TRIGGER_KEY_DEF "mouse:right"

#define COMMON_AI_AIM_COEXIST_WITH_FREE_LOOK_KEY "AiAimCoexistWithFreeLook"
#define COMMON_AI_AIM_COEXIST_WITH_FREE_LOOK_DEF true

#define COMMON_AI_TARGET_PRIORITY_KEY "AiTargetPriority"
#define COMMON_AI_TARGET_PRIORITY_DEF AiControlSettings::defaultAiTargetPriority()

#define COMMON_AI_DUAL_STREAM_ENABLED_KEY "AiDualStreamEnabled"
#define COMMON_AI_DUAL_STREAM_ENABLED_DEF true
#define COMMON_AI_VISION_MAX_SIZE_KEY "AiVisionStreamMaxSize"
#define COMMON_AI_VISION_MAX_SIZE_DEF 1920
#define COMMON_AI_VISION_MAX_FPS_KEY "AiVisionStreamMaxFps"
#define COMMON_AI_VISION_MAX_FPS_DEF 120
#define COMMON_AI_VISION_BITRATE_KEY "AiVisionStreamBitRate"
#define COMMON_AI_VISION_BITRATE_DEF 45000000
#define COMMON_AI_UI_MAX_SIZE_KEY "AiUiStreamMaxSize"
#define COMMON_AI_UI_MAX_SIZE_DEF kAiUiControlStreamMaxSize
#define COMMON_AI_UI_MAX_FPS_KEY "AiUiStreamMaxFps"
#define COMMON_AI_UI_MAX_FPS_DEF 120
#define COMMON_AI_UI_BITRATE_KEY "AiUiStreamBitRate"
#define COMMON_AI_UI_BITRATE_DEF 20000000

#define COMMON_AI_CALIBRATION_MATRIX_VALID_KEY "AiCalibrationMatrixValid"
#define COMMON_AI_CALIBRATION_MATRIX_VALID_DEF false
#define COMMON_AI_CALIBRATION_SEMANTIC_KEY "AiCalibrationSemantic"
#define COMMON_AI_CALIBRATION_SEMANTIC_DEF ""
#define COMMON_AI_CALIBRATION_SEMANTIC_CURRENT "freelook-view-delta-v1"
#define COMMON_AI_CALIBRATION_MATRIX_QUALITY_KEY "AiCalibrationMatrixQuality"
#define COMMON_AI_CALIBRATION_MATRIX_QUALITY_DEF ""
#define COMMON_AI_CALIBRATION_BXX_KEY "AiCalibrationBxx"
#define COMMON_AI_CALIBRATION_BXX_DEF 0.0
#define COMMON_AI_CALIBRATION_BXY_KEY "AiCalibrationBxy"
#define COMMON_AI_CALIBRATION_BXY_DEF 0.0
#define COMMON_AI_CALIBRATION_BYX_KEY "AiCalibrationByx"
#define COMMON_AI_CALIBRATION_BYX_DEF 0.0
#define COMMON_AI_CALIBRATION_BYY_KEY "AiCalibrationByy"
#define COMMON_AI_CALIBRATION_BYY_DEF 0.0

#define COMMON_RECORD_SCREEN_KEY "RecordScreen"
#define COMMON_RECORD_SCREEN_DEF false

#define COMMON_RECORD_BACKGROUD_KEY "RecordBackGround"
#define COMMON_RECORD_BACKGROUD_DEF false

#define COMMON_REVERSE_CONNECT_KEY "ReverseConnect"
#define COMMON_REVERSE_CONNECT_DEF true

#define COMMON_SHOW_FPS_KEY "ShowFPS"
#define COMMON_SHOW_FPS_DEF false

#define COMMON_WINDOW_ON_TOP_KEY "WindowOnTop"
#define COMMON_WINDOW_ON_TOP_DEF false

#define COMMON_AUTO_OFF_SCREEN_KEY "AutoOffScreen"
#define COMMON_AUTO_OFF_SCREEN_DEF false

#define COMMON_FRAMELESS_WINDOW_KEY "FramelessWindow"
#define COMMON_FRAMELESS_WINDOW_DEF false

#define COMMON_KEEP_ALIVE_KEY "KeepAlive"
#define COMMON_KEEP_ALIVE_DEF false

#define COMMON_SIMPLE_MODE_KEY "SimpleMode"
#define COMMON_SIMPLE_MODE_DEF false

#define COMMON_AUTO_UPDATE_DEVICE_KEY "AutoUpdateDevice"
#define COMMON_AUTO_UPDATE_DEVICE_DEF true

#define COMMON_TRAY_MESSAGE_SHOWN_KEY "TrayMessageShown"
#define COMMON_TRAY_MESSAGE_SHOWN_DEF false

#define COMMON_SHOW_TOOLBAR_KEY "showToolbar"
#define COMMON_SHOW_TOOLBAR_DEF true

#define COMMON_STEER_PID_TUNING_JSON_KEY "SteerContinuousTuningJson"
#define COMMON_STEER_PID_TUNING_JSON_DEF ""

// device config
#define SERIAL_WINDOW_RECT_KEY_X "WindowRectX"
#define SERIAL_WINDOW_RECT_KEY_Y "WindowRectY"
#define SERIAL_WINDOW_RECT_KEY_W "WindowRectW"
#define SERIAL_WINDOW_RECT_KEY_H "WindowRectH"
#define SERIAL_WINDOW_RECT_KEY_DEF -1
#define SERIAL_NICK_NAME_KEY "NickName"
#define SERIAL_NICK_NAME_DEF "Phone"

// IP history
#define IP_HISTORY_KEY "IpHistory"
#define IP_HISTORY_DEF ""
#define IP_HISTORY_MAX 10

// Port history  
#define PORT_HISTORY_KEY "PortHistory"
#define PORT_HISTORY_DEF ""
#define PORT_HISTORY_MAX 10

// Record path history
#define RECORD_PATH_HISTORY_KEY "RecordPathHistory"
#define RECORD_PATH_HISTORY_DEF ""
#define RECORD_PATH_HISTORY_MAX 10

AiPanelConfigSnapshot AiPanelConfigSnapshot::fromUserBootConfig(const UserBootConfig &config)
{
    AiPanelConfigSnapshot snapshot;
    snapshot.aiModelPath = config.aiModelPath;
    snapshot.aiAimTriggerKey = config.aiAimTriggerKey;
    snapshot.aiTargetPriority = config.aiTargetPriority;
    snapshot.aiConfidenceThreshold = config.aiConfidenceThreshold;
    snapshot.aiTouchGain = config.aiTouchGain;
    snapshot.aiTouchVerticalGain = config.aiTouchVerticalGain;
    snapshot.aiTouchVelocityLead = config.aiTouchVelocityLead;
    snapshot.aiTouchIntegralGain = config.aiTouchIntegralGain;
    snapshot.aiTouchDerivativeGain = config.aiTouchDerivativeGain;
    snapshot.aiTouchMaxStepScale = config.aiTouchMaxStepScale;
    snapshot.aiTouchDeadzonePx = config.aiTouchDeadzonePx;
    snapshot.aiFilterResponseScale = config.aiFilterResponseScale;
    snapshot.aiPredictionLeadScale = config.aiPredictionLeadScale;
    snapshot.aiLostPredictionFrames = config.aiLostPredictionFrames;
    snapshot.aiVisionMaxSize = config.aiVisionMaxSize;
    snapshot.aiVisionMaxFps = config.aiVisionMaxFps;
    snapshot.aiVisionBitRate = config.aiVisionBitRate;
    snapshot.aiUiMaxFps = config.aiUiMaxFps;
    snapshot.aiUiBitRate = config.aiUiBitRate;
    snapshot.aiDetectionEnabled = config.aiDetectionEnabled;
    snapshot.aiControlEnabled = config.aiControlEnabled;
    snapshot.aiControlDryRun = config.aiControlDryRun;
    snapshot.aiAimCoexistWithFreeLook = config.aiAimCoexistWithFreeLook;
    snapshot.aiRawObservation = config.aiRawObservation;
    snapshot.aiDualStreamEnabled = config.aiDualStreamEnabled;
    return snapshot;
}

void AiPanelConfigSnapshot::applyTo(UserBootConfig *config) const
{
    if (!config) {
        return;
    }

    if (!aiModelPath.trimmed().isEmpty()) {
        config->aiModelPath = aiModelPath.trimmed();
    }
    config->aiAimTriggerKey = AiControlSettings::normalizeAiAimTriggerKey(aiAimTriggerKey);
    config->aiTargetPriority = AiControlSettings::normalizeAiTargetPriority(aiTargetPriority);
    config->aiConfidenceThreshold = aiConfidenceThreshold;
    config->aiTouchGain = aiTouchGain;
    config->aiTouchVerticalGain = aiTouchVerticalGain;
    config->aiTouchVelocityLead = aiTouchVelocityLead;
    config->aiTouchIntegralGain = aiTouchIntegralGain;
    config->aiTouchDerivativeGain = aiTouchDerivativeGain;
    config->aiTouchMaxStepScale = aiTouchMaxStepScale;
    config->aiTouchDeadzonePx = aiTouchDeadzonePx;
    config->aiFilterResponseScale = qBound(AiControlSettings::kAiFilterMinResponseScale,
                                           aiFilterResponseScale,
                                           AiControlSettings::kAiFilterMaxResponseScale);
    config->aiPredictionLeadScale = qBound(AiControlSettings::kAiPredictionMinLeadScale,
                                           aiPredictionLeadScale,
                                           AiControlSettings::kAiPredictionMaxLeadScale);
    config->aiLostPredictionFrames = qBound(0,
                                            aiLostPredictionFrames,
                                            AiControlSettings::kAiPredictionMaxLostFrames);
    config->aiVisionMaxSize = qBound(0, aiVisionMaxSize, 4096);
    config->aiVisionMaxFps = qBound(0, aiVisionMaxFps, 240);
    config->aiVisionBitRate = qBound<quint32>(1000000u, aiVisionBitRate, 200000000u);
    config->aiUiMaxSize = kAiUiControlStreamMaxSize;
    config->aiUiMaxFps = qBound(0, aiUiMaxFps, 240);
    config->aiUiBitRate = qBound<quint32>(1000000u, aiUiBitRate, 200000000u);
    config->aiDetectionEnabled = aiDetectionEnabled;
    config->aiControlEnabled = aiControlEnabled;
    config->aiControlDryRun = aiControlDryRun;
    config->aiAimCoexistWithFreeLook = aiAimCoexistWithFreeLook;
    config->aiRawObservation = aiRawObservation;
    config->aiDualStreamEnabled = aiDualStreamEnabled;
}

QString Config::s_configPath = "";

namespace {

QString resolveVisibleBootConfigPath(const QString &fallbackConfigPath)
{
    QDir dir(QCoreApplication::applicationDirPath());
    while (true) {
        if (QFileInfo(dir.filePath(QStringLiteral("AGENTS.md"))).exists()) {
            return dir.filePath(QStringLiteral("startup_boot/boot_preload.ini"));
        }

        QDir parent = dir;
        if (!parent.cdUp() || parent.absolutePath() == dir.absolutePath()) {
            break;
        }
        dir = parent;
    }

    return QDir(fallbackConfigPath).filePath(QStringLiteral("startup_boot/boot_preload.ini"));
}

void writeVisibleBootConfigFile(const UserBootConfig &config, const QString &fallbackConfigPath)
{
    const QString filePath = resolveVisibleBootConfigPath(fallbackConfigPath);
    QFileInfo fileInfo(filePath);
    QDir dir = fileInfo.dir();
    if (!dir.exists()) {
        dir.mkpath(QStringLiteral("."));
    }

    QSettings settings(filePath, QSettings::IniFormat);
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
    settings.setIniCodec("UTF-8");
#endif
    settings.beginGroup(QStringLiteral("boot"));
    settings.setValue(QStringLiteral("Serial"), config.bootSerial.trimmed());
    settings.setValue(QStringLiteral("GameScript"), config.bootGameScript.trimmed());
    settings.setValue(QStringLiteral("AutoStart"), config.autoBootStart);
    settings.endGroup();
    settings.sync();
}

void applyVisibleBootConfigFile(UserBootConfig *config, const QString &fallbackConfigPath)
{
    if (!config) {
        return;
    }

    const QString filePath = resolveVisibleBootConfigPath(fallbackConfigPath);
    if (!QFileInfo(filePath).exists()) {
        return;
    }

    QSettings settings(filePath, QSettings::IniFormat);
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
    settings.setIniCodec("UTF-8");
#endif
    settings.beginGroup(QStringLiteral("boot"));
    config->bootSerial = settings.value(QStringLiteral("Serial"), config->bootSerial).toString().trimmed();
    config->bootGameScript = settings.value(QStringLiteral("GameScript"), config->bootGameScript).toString().trimmed();
    config->autoBootStart = settings.value(QStringLiteral("AutoStart"), config->autoBootStart).toBool();
    settings.endGroup();
}

void writeAiPanelConfigValues(QSettings *settings, const UserBootConfig &config)
{
    if (!settings) {
        return;
    }

    settings->setValue(COMMON_AI_DETECTION_ENABLED_KEY, config.aiDetectionEnabled);
    settings->setValue(COMMON_AI_MODEL_PATH_KEY, config.aiModelPath);
    settings->setValue(COMMON_AI_CONFIDENCE_THRESHOLD_KEY, config.aiConfidenceThreshold);
    settings->setValue(COMMON_AI_TOUCH_GAIN_KEY, config.aiTouchGain);
    settings->setValue(COMMON_AI_TOUCH_VERTICAL_GAIN_KEY, config.aiTouchVerticalGain);
    settings->setValue(COMMON_AI_TOUCH_VELOCITY_LEAD_KEY, config.aiTouchVelocityLead);
    settings->setValue(COMMON_AI_TOUCH_INTEGRAL_GAIN_KEY, config.aiTouchIntegralGain);
    settings->setValue(COMMON_AI_TOUCH_DERIVATIVE_GAIN_KEY, config.aiTouchDerivativeGain);
    settings->setValue(COMMON_AI_TOUCH_MAX_STEP_SCALE_KEY, config.aiTouchMaxStepScale);
    settings->setValue(COMMON_AI_TOUCH_DEADZONE_PX_KEY, config.aiTouchDeadzonePx);
    settings->setValue(COMMON_AI_FILTER_RESPONSE_SCALE_KEY, config.aiFilterResponseScale);
    settings->setValue(COMMON_AI_PREDICTION_LEAD_SCALE_KEY, config.aiPredictionLeadScale);
    settings->setValue(COMMON_AI_LOST_PREDICTION_FRAMES_KEY, config.aiLostPredictionFrames);
    settings->setValue(COMMON_AI_RAW_OBSERVATION_KEY, config.aiRawObservation);
    settings->setValue(COMMON_AI_CONTROL_ENABLED_KEY, config.aiControlEnabled);
    settings->setValue(COMMON_AI_CONTROL_DRY_RUN_KEY, config.aiControlDryRun);
    settings->setValue(COMMON_AI_AIM_TRIGGER_KEY_KEY, config.aiAimTriggerKey);
    settings->setValue(COMMON_AI_AIM_COEXIST_WITH_FREE_LOOK_KEY, config.aiAimCoexistWithFreeLook);
    settings->setValue(COMMON_AI_TARGET_PRIORITY_KEY, config.aiTargetPriority);
    settings->setValue(COMMON_AI_DUAL_STREAM_ENABLED_KEY, config.aiDualStreamEnabled);
    settings->setValue(COMMON_AI_VISION_MAX_SIZE_KEY, config.aiVisionMaxSize);
    settings->setValue(COMMON_AI_VISION_MAX_FPS_KEY, config.aiVisionMaxFps);
    settings->setValue(COMMON_AI_VISION_BITRATE_KEY, config.aiVisionBitRate);
    settings->setValue(COMMON_AI_UI_MAX_SIZE_KEY, config.aiUiMaxSize);
    settings->setValue(COMMON_AI_UI_MAX_FPS_KEY, config.aiUiMaxFps);
    settings->setValue(COMMON_AI_UI_BITRATE_KEY, config.aiUiBitRate);
}

QJsonObject steerTuningEntryToJson(const SteerTuningEntry &entry)
{
    QJsonObject json;
    json.insert(QStringLiteral("percent"), entry.percent);
    json.insert(QStringLiteral("absoluteValue"), entry.absoluteValue);
    json.insert(QStringLiteral("useAbsoluteValue"), entry.useAbsoluteValue);
    return json;
}

SteerTuningEntry steerTuningEntryFromJson(const QJsonValue &value, const SteerTuningEntry &defaults)
{
    if (!value.isObject()) {
        return defaults;
    }

    const QJsonObject object = value.toObject();
    SteerTuningEntry entry = defaults;
    entry.percent = object.value(QStringLiteral("percent")).toDouble(defaults.percent);
    entry.absoluteValue = object.value(QStringLiteral("absoluteValue")).toDouble(defaults.absoluteValue);
    entry.useAbsoluteValue = object.value(QStringLiteral("useAbsoluteValue")).toBool(defaults.useAbsoluteValue);
    return entry;
}

SteerTuningEntry steerTuningEntryFromJsonWithLegacy(const QJsonObject &root,
                                                    const QString &key,
                                                    const QString &legacyKey,
                                                    const SteerTuningEntry &defaults)
{
    QJsonValue value = root.value(key);
    if (!value.isObject() && !legacyKey.isEmpty()) {
        value = root.value(legacyKey);
    }
    return steerTuningEntryFromJson(value, defaults);
}

} // namespace

Config::Config(QObject *parent) : QObject(parent)
{
    m_settings = new QSettings(getConfigPath() + "/config.ini", QSettings::IniFormat);
    m_userData = new QSettings(getConfigPath() + "/userdata.ini", QSettings::IniFormat);
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
    m_settings->setIniCodec("UTF-8");
    m_userData->setIniCodec("UTF-8");
#endif

    qDebug()<<m_userData->childGroups();
}

Config &Config::getInstance()
{
    static Config config;
    return config;
}

const QString &Config::getConfigPath()
{
    if (s_configPath.isEmpty()) {
        s_configPath = QString::fromLocal8Bit(qgetenv("QTSCRCPY_CONFIG_PATH"));
        QFileInfo fileInfo(s_configPath);
        if (s_configPath.isEmpty() || !fileInfo.isDir()) {
            // default application dir
            // mac系统当从finder打开app时，默认工作目录不再是可执行程序的目录了，而是"/"
            // 而Qt的获取工作目录的api都依赖QCoreApplication的初始化，所以使用mac api获取当前目录
#ifdef Q_OS_OSX
            // get */QtScrcpy.app path
            s_configPath = Path::GetCurrentPath();
            s_configPath += "/Contents/MacOS/config";
#else
            s_configPath = "config";
#endif
        }
    }
    return s_configPath;
}

void Config::setUserBootConfig(const UserBootConfig &config)
{
    UserBootConfig storedConfig = config;
    storedConfig.aiUiMaxSize = kAiUiControlStreamMaxSize;

    m_userData->beginGroup(GROUP_COMMON);
    m_userData->setValue(COMMON_RECORD_KEY, storedConfig.recordPath);
    m_userData->setValue(COMMON_BOOT_SERIAL_KEY, storedConfig.bootSerial);
    m_userData->setValue(COMMON_BOOT_GAME_SCRIPT_KEY, storedConfig.bootGameScript);
    m_userData->setValue(COMMON_AUTO_BOOT_START_KEY, storedConfig.autoBootStart);
    m_userData->setValue(COMMON_BITRATE_KEY, storedConfig.bitRate);
    m_userData->setValue(COMMON_MAX_SIZE_INDEX_KEY, storedConfig.maxSizeIndex);
    m_userData->setValue(COMMON_RECORD_FORMAT_INDEX_KEY, storedConfig.recordFormatIndex);
    m_userData->setValue(COMMON_RECORD_MAX_FPS_KEY, storedConfig.recordMaxFps);
    m_userData->setValue(COMMON_FRAMELESS_WINDOW_KEY, storedConfig.framelessWindow);
    m_userData->setValue(COMMON_LOCK_ORIENTATION_INDEX_KEY, storedConfig.lockOrientationIndex);
    m_userData->setValue(COMMON_RECORD_CODEC_NAME_KEY, storedConfig.recordCodecName);
    m_userData->setValue(COMMON_RECORD_CODEC_OPTIONS_KEY, storedConfig.recordCodecOptions);
    m_userData->setValue(COMMON_RECORD_SCREEN_KEY, storedConfig.recordScreen);
    m_userData->setValue(COMMON_RECORD_BACKGROUD_KEY, storedConfig.recordBackground);
    m_userData->setValue(COMMON_REVERSE_CONNECT_KEY, storedConfig.reverseConnect);
    m_userData->setValue(COMMON_SHOW_FPS_KEY, storedConfig.showFPS);
    m_userData->setValue(COMMON_WINDOW_ON_TOP_KEY, storedConfig.windowOnTop);
    m_userData->setValue(COMMON_AUTO_OFF_SCREEN_KEY, storedConfig.autoOffScreen);
    m_userData->setValue(COMMON_KEEP_ALIVE_KEY, storedConfig.keepAlive);
    m_userData->setValue(COMMON_SIMPLE_MODE_KEY, storedConfig.simpleMode);
    m_userData->setValue(COMMON_AUTO_UPDATE_DEVICE_KEY, storedConfig.autoUpdateDevice);
    m_userData->setValue(COMMON_SHOW_TOOLBAR_KEY, storedConfig.showToolbar);
    m_userData->endGroup();
    m_userData->sync();
    writeVisibleBootConfigFile(storedConfig, getConfigPath());
}

UserBootConfig Config::getUserBootConfig()
{
    UserBootConfig config;
    m_userData->beginGroup(GROUP_COMMON);
    config.recordPath = m_userData->value(COMMON_RECORD_KEY, COMMON_RECORD_DEF).toString();
    config.bootSerial = m_userData->value(COMMON_BOOT_SERIAL_KEY, COMMON_BOOT_SERIAL_DEF).toString();
    config.bootGameScript = m_userData->value(COMMON_BOOT_GAME_SCRIPT_KEY, COMMON_BOOT_GAME_SCRIPT_DEF).toString();
    config.autoBootStart = m_userData->value(COMMON_AUTO_BOOT_START_KEY, COMMON_AUTO_BOOT_START_DEF).toBool();
    config.bitRate = m_userData->value(COMMON_BITRATE_KEY, COMMON_BITRATE_DEF).toUInt();
    config.maxSizeIndex = m_userData->value(COMMON_MAX_SIZE_INDEX_KEY, COMMON_MAX_SIZE_INDEX_DEF).toInt();
    config.recordFormatIndex = m_userData->value(COMMON_RECORD_FORMAT_INDEX_KEY, COMMON_RECORD_FORMAT_INDEX_DEF).toInt();
    config.recordMaxFps = m_userData->value(COMMON_RECORD_MAX_FPS_KEY, COMMON_RECORD_MAX_FPS_DEF).toInt();
    config.lockOrientationIndex = m_userData->value(COMMON_LOCK_ORIENTATION_INDEX_KEY, COMMON_LOCK_ORIENTATION_INDEX_DEF).toInt();
    config.recordCodecName = m_userData->value(COMMON_RECORD_CODEC_NAME_KEY, COMMON_RECORD_CODEC_NAME_DEF).toString();
    config.recordCodecOptions = m_userData->value(COMMON_RECORD_CODEC_OPTIONS_KEY, COMMON_RECORD_CODEC_OPTIONS_DEF).toString();
    config.aiDetectionEnabled = m_userData->value(COMMON_AI_DETECTION_ENABLED_KEY, COMMON_AI_DETECTION_ENABLED_DEF).toBool();
    config.aiModelPath = AiModelCatalog::resolvePreferredModelPath(
        m_userData->value(COMMON_AI_MODEL_PATH_KEY, COMMON_AI_MODEL_PATH_DEF).toString());
    config.aiConfidenceThreshold = m_userData->value(COMMON_AI_CONFIDENCE_THRESHOLD_KEY, COMMON_AI_CONFIDENCE_THRESHOLD_DEF).toDouble();
    // AI tuning values are user-owned: startup may fill missing keys with
    // current defaults, but must not migrate or reset already saved tuning.
    config.aiTouchGain = m_userData->value(COMMON_AI_TOUCH_GAIN_KEY, COMMON_AI_TOUCH_GAIN_DEF).toDouble();
    config.aiTouchVerticalGain = m_userData->value(COMMON_AI_TOUCH_VERTICAL_GAIN_KEY, COMMON_AI_TOUCH_VERTICAL_GAIN_DEF).toDouble();
    config.aiTouchVelocityLead = m_userData->value(COMMON_AI_TOUCH_VELOCITY_LEAD_KEY, COMMON_AI_TOUCH_VELOCITY_LEAD_DEF).toDouble();
    config.aiTouchIntegralGain = m_userData->value(COMMON_AI_TOUCH_INTEGRAL_GAIN_KEY, COMMON_AI_TOUCH_INTEGRAL_GAIN_DEF).toDouble();
    config.aiTouchDerivativeGain = m_userData->value(COMMON_AI_TOUCH_DERIVATIVE_GAIN_KEY, COMMON_AI_TOUCH_DERIVATIVE_GAIN_DEF).toDouble();
    config.aiTouchMaxStepScale = m_userData->value(COMMON_AI_TOUCH_MAX_STEP_SCALE_KEY, COMMON_AI_TOUCH_MAX_STEP_SCALE_DEF).toDouble();
    config.aiTouchDeadzonePx = m_userData->value(COMMON_AI_TOUCH_DEADZONE_PX_KEY, COMMON_AI_TOUCH_DEADZONE_PX_DEF).toDouble();
    config.aiFilterResponseScale = qBound(AiControlSettings::kAiFilterMinResponseScale,
                                          m_userData->value(COMMON_AI_FILTER_RESPONSE_SCALE_KEY,
                                                            COMMON_AI_FILTER_RESPONSE_SCALE_DEF).toDouble(),
                                          AiControlSettings::kAiFilterMaxResponseScale);
    config.aiPredictionLeadScale = qBound(AiControlSettings::kAiPredictionMinLeadScale,
                                          m_userData->value(COMMON_AI_PREDICTION_LEAD_SCALE_KEY,
                                                            COMMON_AI_PREDICTION_LEAD_SCALE_DEF).toDouble(),
                                          AiControlSettings::kAiPredictionMaxLeadScale);
    config.aiLostPredictionFrames = qBound(0,
                                           m_userData->value(COMMON_AI_LOST_PREDICTION_FRAMES_KEY,
                                                             COMMON_AI_LOST_PREDICTION_FRAMES_DEF).toInt(),
                                           AiControlSettings::kAiPredictionMaxLostFrames);
    config.aiRawObservation = m_userData->value(COMMON_AI_RAW_OBSERVATION_KEY,
                                                COMMON_AI_RAW_OBSERVATION_DEF).toBool();
    config.aiControlEnabled = m_userData->value(COMMON_AI_CONTROL_ENABLED_KEY, COMMON_AI_CONTROL_ENABLED_DEF).toBool();
    config.aiControlDryRun = m_userData->value(COMMON_AI_CONTROL_DRY_RUN_KEY, COMMON_AI_CONTROL_DRY_RUN_DEF).toBool();
    config.aiAimTriggerKey = m_userData->value(COMMON_AI_AIM_TRIGGER_KEY_KEY, COMMON_AI_AIM_TRIGGER_KEY_DEF).toString();
    config.aiAimCoexistWithFreeLook = m_userData->value(COMMON_AI_AIM_COEXIST_WITH_FREE_LOOK_KEY,
                                                        COMMON_AI_AIM_COEXIST_WITH_FREE_LOOK_DEF).toBool();
    config.aiTargetPriority = m_userData->value(COMMON_AI_TARGET_PRIORITY_KEY, COMMON_AI_TARGET_PRIORITY_DEF).toString();
    config.aiDualStreamEnabled = m_userData->value(COMMON_AI_DUAL_STREAM_ENABLED_KEY,
                                                   COMMON_AI_DUAL_STREAM_ENABLED_DEF).toBool();
    config.aiVisionMaxSize = qBound(0,
                                    m_userData->value(COMMON_AI_VISION_MAX_SIZE_KEY,
                                                      COMMON_AI_VISION_MAX_SIZE_DEF).toInt(),
                                    4096);
    config.aiVisionMaxFps = qBound(0,
                                   m_userData->value(COMMON_AI_VISION_MAX_FPS_KEY,
                                                     COMMON_AI_VISION_MAX_FPS_DEF).toInt(),
                                   240);
    config.aiVisionBitRate = qBound<quint32>(1000000,
                                             m_userData->value(COMMON_AI_VISION_BITRATE_KEY,
                                                               COMMON_AI_VISION_BITRATE_DEF).toUInt(),
                                             200000000);
    config.aiUiMaxSize = kAiUiControlStreamMaxSize;
    config.aiUiMaxFps = qBound(0,
                               m_userData->value(COMMON_AI_UI_MAX_FPS_KEY,
                                                 COMMON_AI_UI_MAX_FPS_DEF).toInt(),
                               240);
    config.aiUiBitRate = qBound<quint32>(1000000,
                                         m_userData->value(COMMON_AI_UI_BITRATE_KEY,
                                                           COMMON_AI_UI_BITRATE_DEF).toUInt(),
                                         200000000);
    config.framelessWindow = m_userData->value(COMMON_FRAMELESS_WINDOW_KEY, COMMON_FRAMELESS_WINDOW_DEF).toBool();
    config.recordScreen = m_userData->value(COMMON_RECORD_SCREEN_KEY, COMMON_RECORD_SCREEN_DEF).toBool();
    config.recordBackground = m_userData->value(COMMON_RECORD_BACKGROUD_KEY, COMMON_RECORD_BACKGROUD_DEF).toBool();
    config.reverseConnect = m_userData->value(COMMON_REVERSE_CONNECT_KEY, COMMON_REVERSE_CONNECT_DEF).toBool();
    config.showFPS = m_userData->value(COMMON_SHOW_FPS_KEY, COMMON_SHOW_FPS_DEF).toBool();
    config.windowOnTop = m_userData->value(COMMON_WINDOW_ON_TOP_KEY, COMMON_WINDOW_ON_TOP_DEF).toBool();
    config.autoOffScreen = m_userData->value(COMMON_AUTO_OFF_SCREEN_KEY, COMMON_AUTO_OFF_SCREEN_DEF).toBool();
    config.keepAlive = m_userData->value(COMMON_KEEP_ALIVE_KEY, COMMON_KEEP_ALIVE_DEF).toBool();
    config.simpleMode = m_userData->value(COMMON_SIMPLE_MODE_KEY, COMMON_SIMPLE_MODE_DEF).toBool();
    config.autoUpdateDevice = m_userData->value(COMMON_AUTO_UPDATE_DEVICE_KEY, COMMON_AUTO_UPDATE_DEVICE_DEF).toBool();
    config.showToolbar =m_userData->value(COMMON_SHOW_TOOLBAR_KEY,COMMON_SHOW_TOOLBAR_DEF).toBool();
    m_userData->endGroup();
    applyVisibleBootConfigFile(&config, getConfigPath());
    config.aiUiMaxSize = kAiUiControlStreamMaxSize;
    return config;
}

void Config::setAiPanelConfigSnapshot(const AiPanelConfigSnapshot &snapshot)
{
    UserBootConfig config = getUserBootConfig();
    snapshot.applyTo(&config);
    setUserBootConfig(config);
    m_userData->beginGroup(GROUP_COMMON);
    writeAiPanelConfigValues(m_userData, config);
    m_userData->endGroup();
    m_userData->sync();
}

AiPanelConfigSnapshot Config::getAiPanelConfigSnapshot()
{
    return AiPanelConfigSnapshot::fromUserBootConfig(getUserBootConfig());
}

void Config::setAiCalibrationMatrix(bool valid, const QString &quality, const QPointF &colX, const QPointF &colY)
{
    m_userData->beginGroup(GROUP_COMMON);
    m_userData->setValue(COMMON_AI_CALIBRATION_MATRIX_VALID_KEY, valid);
    m_userData->setValue(COMMON_AI_CALIBRATION_SEMANTIC_KEY,
                         valid ? QStringLiteral(COMMON_AI_CALIBRATION_SEMANTIC_CURRENT) : QString());
    m_userData->setValue(COMMON_AI_CALIBRATION_MATRIX_QUALITY_KEY, valid ? quality : QString());
    m_userData->setValue(COMMON_AI_CALIBRATION_BXX_KEY, valid ? colX.x() : 0.0);
    m_userData->setValue(COMMON_AI_CALIBRATION_BXY_KEY, valid ? colY.x() : 0.0);
    m_userData->setValue(COMMON_AI_CALIBRATION_BYX_KEY, valid ? colX.y() : 0.0);
    m_userData->setValue(COMMON_AI_CALIBRATION_BYY_KEY, valid ? colY.y() : 0.0);
    m_userData->endGroup();
    m_userData->sync();
}

bool Config::getAiCalibrationMatrix(QString *quality, QPointF *colX, QPointF *colY)
{
    m_userData->beginGroup(GROUP_COMMON);
    const bool valid = m_userData->value(COMMON_AI_CALIBRATION_MATRIX_VALID_KEY,
                                         COMMON_AI_CALIBRATION_MATRIX_VALID_DEF).toBool();
    const QString semantic = m_userData->value(COMMON_AI_CALIBRATION_SEMANTIC_KEY,
                                               COMMON_AI_CALIBRATION_SEMANTIC_DEF).toString();
    const QString storedQuality = m_userData->value(COMMON_AI_CALIBRATION_MATRIX_QUALITY_KEY,
                                                    COMMON_AI_CALIBRATION_MATRIX_QUALITY_DEF).toString();
    const QPointF storedColX(m_userData->value(COMMON_AI_CALIBRATION_BXX_KEY,
                                               COMMON_AI_CALIBRATION_BXX_DEF).toDouble(),
                             m_userData->value(COMMON_AI_CALIBRATION_BYX_KEY,
                                               COMMON_AI_CALIBRATION_BYX_DEF).toDouble());
    const QPointF storedColY(m_userData->value(COMMON_AI_CALIBRATION_BXY_KEY,
                                               COMMON_AI_CALIBRATION_BXY_DEF).toDouble(),
                             m_userData->value(COMMON_AI_CALIBRATION_BYY_KEY,
                                               COMMON_AI_CALIBRATION_BYY_DEF).toDouble());
    m_userData->endGroup();

    if (quality) {
        *quality = storedQuality;
    }
    if (colX) {
        *colX = storedColX;
    }
    if (colY) {
        *colY = storedColY;
    }
    if (valid && semantic != QStringLiteral(COMMON_AI_CALIBRATION_SEMANTIC_CURRENT)) {
        setAiCalibrationMatrix(false, QString(), QPointF(), QPointF());
        return false;
    }
    return valid;
}

void Config::setSteerPidTuningProfile(const SteerPidTuningProfile &profile)
{
    const SteerPidTuningProfile sanitized = sanitizeSteerPidTuningProfile(profile);
    QJsonObject root;
#define WRITE_STEER_TUNING_JSON(name, defaultValue, minValue, maxValue) \
    root.insert(QStringLiteral(#name), steerTuningEntryToJson(sanitized.name));
    STEER_PID_TUNING_PARAM_LIST(WRITE_STEER_TUNING_JSON)
#undef WRITE_STEER_TUNING_JSON

    m_userData->beginGroup(GROUP_COMMON);
    m_userData->setValue(COMMON_STEER_PID_TUNING_JSON_KEY,
                         QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact)));
    m_userData->endGroup();
    m_userData->sync();
}

SteerPidTuningProfile Config::getSteerPidTuningProfile()
{
    SteerPidTuningProfile profile;
    const SteerPidTuningProfile defaults;
    m_userData->beginGroup(GROUP_COMMON);
    const QString rawJson = m_userData->value(COMMON_STEER_PID_TUNING_JSON_KEY,
                                              COMMON_STEER_PID_TUNING_JSON_DEF).toString();
    m_userData->endGroup();

    const QJsonDocument document = QJsonDocument::fromJson(rawJson.toUtf8());
    if (document.isObject()) {
        const QJsonObject root = document.object();
#define READ_STEER_TUNING_JSON(name, defaultValue, minValue, maxValue) \
        profile.name = steerTuningEntryFromJson(root.value(QStringLiteral(#name)), defaults.name);
        STEER_PID_TUNING_PARAM_LIST(READ_STEER_TUNING_JSON)
#undef READ_STEER_TUNING_JSON
        profile.c_arc = steerTuningEntryFromJsonWithLegacy(root,
                                                           QStringLiteral("c_arc"),
                                                           QStringLiteral("c_kappa"),
                                                           defaults.c_arc);
    }
    return sanitizeSteerPidTuningProfile(profile);
}

void Config::setTrayMessageShown(bool shown)
{
    m_userData->beginGroup(GROUP_COMMON);
    m_userData->setValue(COMMON_TRAY_MESSAGE_SHOWN_KEY, shown);
    m_userData->endGroup();
    m_userData->sync();
}

bool Config::getTrayMessageShown()
{
    bool shown;
    m_userData->beginGroup(GROUP_COMMON);
    shown = m_userData->value(COMMON_TRAY_MESSAGE_SHOWN_KEY, COMMON_TRAY_MESSAGE_SHOWN_DEF).toBool();
    m_userData->endGroup();
    return shown;
}

void Config::setRect(const QString &serial, const QRect &rc)
{
    m_userData->beginGroup(serial);
    m_userData->setValue(SERIAL_WINDOW_RECT_KEY_X, rc.left());
    m_userData->setValue(SERIAL_WINDOW_RECT_KEY_Y, rc.top());
    m_userData->setValue(SERIAL_WINDOW_RECT_KEY_W, rc.width());
    m_userData->setValue(SERIAL_WINDOW_RECT_KEY_H, rc.height());
    m_userData->endGroup();
    m_userData->sync();
}

QRect Config::getRect(const QString &serial)
{
    QRect rc;
    m_userData->beginGroup(serial);
    rc.setX(m_userData->value(SERIAL_WINDOW_RECT_KEY_X, SERIAL_WINDOW_RECT_KEY_DEF).toInt());
    rc.setY(m_userData->value(SERIAL_WINDOW_RECT_KEY_Y, SERIAL_WINDOW_RECT_KEY_DEF).toInt());
    rc.setWidth(m_userData->value(SERIAL_WINDOW_RECT_KEY_W, SERIAL_WINDOW_RECT_KEY_DEF).toInt());
    rc.setHeight(m_userData->value(SERIAL_WINDOW_RECT_KEY_H, SERIAL_WINDOW_RECT_KEY_DEF).toInt());
    m_userData->endGroup();
    return rc;
}

void Config::setNickName(const QString &serial, const QString &name)
{
    m_userData->beginGroup(serial);
    m_userData->setValue(SERIAL_NICK_NAME_KEY, name);
    m_userData->endGroup();
    m_userData->sync();
}

QString Config::getNickName(const QString &serial)
{
    QString name;
    m_userData->beginGroup(serial);
    name = m_userData->value(SERIAL_NICK_NAME_KEY, SERIAL_NICK_NAME_DEF).toString();
    m_userData->endGroup();
    return name;
}

int Config::getMaxFps()
{
    int fps = 0;
    m_settings->beginGroup(GROUP_COMMON);
    fps = m_settings->value(COMMON_MAX_FPS_KEY, COMMON_MAX_FPS_DEF).toInt();
    m_settings->endGroup();
    return fps;
}

int Config::getDesktopOpenGL()
{
    int opengl = 0;
    m_settings->beginGroup(GROUP_COMMON);
    opengl = m_settings->value(COMMON_DESKTOP_OPENGL_KEY, COMMON_DESKTOP_OPENGL_DEF).toInt();
    m_settings->endGroup();
    return opengl;
}

int Config::getSkin()
{
    // force disable skin
    return 0;
    int skin = 1;
    m_settings->beginGroup(GROUP_COMMON);
    skin = m_settings->value(COMMON_SKIN_KEY, COMMON_SKIN_DEF).toInt();
    m_settings->endGroup();
    return skin;
}

int Config::getRenderExpiredFrames()
{
    int renderExpiredFrames = 1;
    m_settings->beginGroup(GROUP_COMMON);
    renderExpiredFrames = m_settings->value(COMMON_RENDER_EXPIRED_FRAMES_KEY, COMMON_RENDER_EXPIRED_FRAMES_DEF).toInt();
    m_settings->endGroup();
    return renderExpiredFrames;
}

QString Config::getPushFilePath()
{
    QString pushFile;
    m_settings->beginGroup(GROUP_COMMON);
    pushFile = m_settings->value(COMMON_PUSHFILE_KEY, COMMON_PUSHFILE_DEF).toString();
    m_settings->endGroup();
    return pushFile;
}

QString Config::getServerPath()
{
    QString serverPath;
    m_settings->beginGroup(GROUP_COMMON);
    serverPath = m_settings->value(COMMON_SERVER_PATH_KEY, COMMON_SERVER_PATH_DEF).toString();
    m_settings->endGroup();
    return serverPath;
}

QString Config::getAdbPath()
{
    QString adbPath;
    m_settings->beginGroup(GROUP_COMMON);
    adbPath = m_settings->value(COMMON_ADB_PATH_KEY, COMMON_ADB_PATH_DEF).toString();
    m_settings->endGroup();
    return adbPath;
}

QString Config::getLogLevel()
{
    QString logLevel;
    m_settings->beginGroup(GROUP_COMMON);
    logLevel = m_settings->value(COMMON_LOG_LEVEL_KEY, COMMON_LOG_LEVEL_DEF).toString();
    m_settings->endGroup();
    return logLevel;
}

QString Config::getCodecOptions()
{
    QString codecOptions;
    m_settings->beginGroup(GROUP_COMMON);
    codecOptions = m_settings->value(COMMON_CODEC_OPTIONS_KEY, COMMON_CODEC_OPTIONS_DEF).toString();
    m_settings->endGroup();
    return codecOptions;
}

QString Config::getCodecName()
{
    QString codecName;
    m_settings->beginGroup(GROUP_COMMON);
    codecName = m_settings->value(COMMON_CODEC_NAME_KEY, COMMON_CODEC_NAME_DEF).toString();
    m_settings->endGroup();
    return codecName;
}

QStringList Config::getConnectedGroups()
{
    return m_userData->childGroups();
}

void Config::deleteGroup(const QString &serial)
{
    m_userData->remove(serial);
}

QString Config::getLanguage()
{
    QString language;
    m_settings->beginGroup(GROUP_COMMON);
    language = m_settings->value(COMMON_LANGUAGE_KEY, COMMON_LANGUAGE_DEF).toString();
    m_settings->endGroup();
    return language;
}

QString Config::getTitle()
{
    QString title;
    m_settings->beginGroup(GROUP_COMMON);
    title = m_settings->value(COMMON_TITLE_KEY, COMMON_TITLE_DEF).toString();
    m_settings->endGroup();
    return title;
}

void Config::saveIpHistory(const QString &ip)
{
    QStringList ipList = getIpHistory();
    
    // 移除已存在的相同IP（避免重复）
    ipList.removeAll(ip);
    
    // 将新IP添加到开头
    ipList.prepend(ip);
    
    // 限制历史记录数量
    while (ipList.size() > IP_HISTORY_MAX) {
        ipList.removeLast();
    }
    
    m_userData->setValue(IP_HISTORY_KEY, ipList);
    m_userData->sync();
}

QStringList Config::getIpHistory()
{
    QStringList ipList = m_userData->value(IP_HISTORY_KEY, IP_HISTORY_DEF).toStringList();
    ipList.removeAll("");
    return ipList;
}

void Config::clearIpHistory()
{
    m_userData->remove(IP_HISTORY_KEY);
    m_userData->sync();
}

void Config::savePortHistory(const QString &port)
{
    QStringList portList = getPortHistory();
    
    // 移除已存在的相同Port（避免重复）
    portList.removeAll(port);
    
    // 将新Port添加到开头
    portList.prepend(port);
    
    // 限制历史记录数量
    while (portList.size() > PORT_HISTORY_MAX) {
        portList.removeLast();
    }
    
    m_userData->setValue(PORT_HISTORY_KEY, portList);
    m_userData->sync();
}

QStringList Config::getPortHistory()
{
    QStringList portList = m_userData->value(PORT_HISTORY_KEY, PORT_HISTORY_DEF).toStringList();
    portList.removeAll("");
    return portList;
}

void Config::clearPortHistory()
{
    m_userData->remove(PORT_HISTORY_KEY);
    m_userData->sync();
}

void Config::saveRecordPathHistory(const QString &path)
{
    const QString normalizedPath = path.trimmed();
    if (normalizedPath.isEmpty()) {
        return;
    }

    QStringList pathList = getRecordPathHistory();
    pathList.removeAll(normalizedPath);
    pathList.prepend(normalizedPath);
    while (pathList.size() > RECORD_PATH_HISTORY_MAX) {
        pathList.removeLast();
    }

    m_userData->setValue(RECORD_PATH_HISTORY_KEY, pathList);
    m_userData->sync();
}

QStringList Config::getRecordPathHistory()
{
    QStringList pathList = m_userData->value(RECORD_PATH_HISTORY_KEY, RECORD_PATH_HISTORY_DEF).toStringList();
    pathList.removeAll("");
    return pathList;
}

void Config::clearRecordPathHistory()
{
    m_userData->remove(RECORD_PATH_HISTORY_KEY);
    m_userData->sync();
}
