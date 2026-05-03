#ifndef CONFIG_H
#define CONFIG_H

#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QRect>
#include "../ai/aicontrolsettings.h"
#include "steerpidtuning.h"

static constexpr int kAiUiControlStreamMaxSize = 1280;

struct UserBootConfig
{
    QString recordPath = "";
    QString bootSerial = "";
    QString bootGameScript = "";
    QString aiModelPath = "";
    QString aiAimTriggerKey = "mouse:right";
    QString aiTargetPriority = AiControlSettings::defaultAiTargetPriority();
    quint32 bitRate = 2000000;
    int maxSizeIndex = 0;
    int recordFormatIndex = 0;
    int recordMaxFps = 0;
    int lockOrientationIndex = 0;
    double aiConfidenceThreshold = 0.30;
    double aiTouchGain = AiControlSettings::kAiTouchDefaultGain;
    double aiTouchVerticalGain = AiControlSettings::kAiTouchDefaultVerticalGain;
    double aiTouchVelocityLead = AiControlSettings::kAiTouchDefaultVelocityLead;
    double aiTouchIntegralGain = AiControlSettings::kAiTouchDefaultIntegralGain;
    double aiTouchDerivativeGain = AiControlSettings::kAiTouchDefaultDerivativeGain;
    double aiTouchMaxStepScale = AiControlSettings::kAiTouchDefaultMaxStepScale;
    double aiTouchDeadzonePx = AiControlSettings::kAiTouchDefaultDeadzonePx;
    double aiFilterResponseScale = AiControlSettings::kAiFilterDefaultResponseScale;
    double aiPredictionLeadScale = AiControlSettings::kAiPredictionDefaultLeadScale;
    int aiLostPredictionFrames = AiControlSettings::kAiPredictionMaxLostFrames;
    int aiVisionMaxSize = 1920;
    int aiVisionMaxFps = 120;
    quint32 aiVisionBitRate = 45000000;
    int aiUiMaxSize = kAiUiControlStreamMaxSize;
    int aiUiMaxFps = 120;
    quint32 aiUiBitRate = 20000000;
    QString recordCodecName = "";
    QString recordCodecOptions = "";
    bool aiDetectionEnabled = false;
    bool aiControlEnabled = false;
    bool aiControlDryRun = true;
    bool aiAimCoexistWithFreeLook = true;
    bool aiRawObservation = AiControlSettings::kAiFilterDefaultRawObservation;
    bool aiDualStreamEnabled = true;
    bool recordScreen     = false;
    bool recordBackground = false;
    bool reverseConnect   = true;
    bool showFPS          = false;
    bool windowOnTop      = false;
    bool autoOffScreen    = false;
    bool framelessWindow  = false;
    bool keepAlive        = false;
    bool simpleMode       = false;
    bool autoUpdateDevice = true;
    bool showToolbar      = true;
    bool autoBootStart    = false;
};

struct AiPanelConfigSnapshot
{
    QString aiModelPath = "";
    QString aiAimTriggerKey = "mouse:right";
    QString aiTargetPriority = AiControlSettings::defaultAiTargetPriority();
    double aiConfidenceThreshold = 0.30;
    double aiTouchGain = AiControlSettings::kAiTouchDefaultGain;
    double aiTouchVerticalGain = AiControlSettings::kAiTouchDefaultVerticalGain;
    double aiTouchVelocityLead = AiControlSettings::kAiTouchDefaultVelocityLead;
    double aiTouchIntegralGain = AiControlSettings::kAiTouchDefaultIntegralGain;
    double aiTouchDerivativeGain = AiControlSettings::kAiTouchDefaultDerivativeGain;
    double aiTouchMaxStepScale = AiControlSettings::kAiTouchDefaultMaxStepScale;
    double aiTouchDeadzonePx = AiControlSettings::kAiTouchDefaultDeadzonePx;
    double aiFilterResponseScale = AiControlSettings::kAiFilterDefaultResponseScale;
    double aiPredictionLeadScale = AiControlSettings::kAiPredictionDefaultLeadScale;
    int aiLostPredictionFrames = AiControlSettings::kAiPredictionMaxLostFrames;
    int aiVisionMaxSize = 1920;
    int aiVisionMaxFps = 120;
    quint32 aiVisionBitRate = 45000000;
    int aiUiMaxFps = 120;
    quint32 aiUiBitRate = 20000000;
    bool aiDetectionEnabled = false;
    bool aiControlEnabled = false;
    bool aiControlDryRun = true;
    bool aiAimCoexistWithFreeLook = true;
    bool aiRawObservation = AiControlSettings::kAiFilterDefaultRawObservation;
    bool aiDualStreamEnabled = true;

    static AiPanelConfigSnapshot fromUserBootConfig(const UserBootConfig &config);
    void applyTo(UserBootConfig *config) const;
};

class QSettings;
class Config : public QObject
{
    Q_OBJECT
public:

    static Config &getInstance();

    // config
    QString getLanguage();
    QString getTitle();
    int getMaxFps();
    int getDesktopOpenGL();
    int getSkin();
    int getRenderExpiredFrames();
    QString getPushFilePath();
    QString getServerPath();
    QString getAdbPath();
    QString getLogLevel();
    QString getCodecOptions();
    QString getCodecName();
    QStringList getConnectedGroups();

    // user data:common
    void setUserBootConfig(const UserBootConfig &config);
    UserBootConfig getUserBootConfig();
    void setAiPanelConfigSnapshot(const AiPanelConfigSnapshot &snapshot);
    AiPanelConfigSnapshot getAiPanelConfigSnapshot();
    void setAiCalibrationMatrix(bool valid, const QString &quality, const QPointF &colX, const QPointF &colY);
    bool getAiCalibrationMatrix(QString *quality, QPointF *colX, QPointF *colY);
    void setSteerPidTuningProfile(const SteerPidTuningProfile &profile);
    SteerPidTuningProfile getSteerPidTuningProfile();
    void setTrayMessageShown(bool shown);
    bool getTrayMessageShown();

    // user data:device
    void setNickName(const QString &serial, const QString &name);
    QString getNickName(const QString &serial);
    void setRect(const QString &serial, const QRect &rc);
    QRect getRect(const QString &serial);

    void deleteGroup(const QString &serial);

    // IP history methods
    void saveIpHistory(const QString &ip);
    QStringList getIpHistory(); 
    void clearIpHistory();

    // Port history methods
    void savePortHistory(const QString &port);
    QStringList getPortHistory(); 
    void clearPortHistory();

    void saveRecordPathHistory(const QString &path);
    QStringList getRecordPathHistory();
    void clearRecordPathHistory();

private:
    explicit Config(QObject *parent = nullptr);
    const QString &getConfigPath();

private:
    static QString s_configPath;
    QPointer<QSettings> m_settings;
    QPointer<QSettings> m_userData;
};

#endif // CONFIG_H
