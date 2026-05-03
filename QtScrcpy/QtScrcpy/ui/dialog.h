#ifndef DIALOG_H
#define DIALOG_H

#include <QWidget>
#include <QPointer>
#include <QMessageBox>
#include <QMenu>
#include <QSystemTrayIcon>
#include <QListWidget>
#include <QTimer>
#include <QHash>


#include "adbprocess.h"
#include "../QtScrcpyCore/include/QtScrcpyCore.h"
#include "audio/audiooutput.h"

namespace Ui
{
    class Widget;
}

class QYUVOpenGLWidget;
class SteerPidTuningDialog;
struct SteerPidTuningProfile;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLineEdit;
class QSpinBox;
class QToolButton;
class VideoForm;
struct UserBootConfig;
class Dialog : public QWidget
{
    Q_OBJECT

public:
    explicit Dialog(QWidget *parent = 0);
    ~Dialog();

    void outLog(const QString &log, bool newLine = true);
    bool filterLog(const QString &log);
    void getIPbyIp();

private slots:
    void onDeviceConnected(bool success, const QString& serial, const QString& deviceName, const QSize& size);
    void onDeviceDisconnected(QString serial);

    void on_updateDevice_clicked();
    void on_startServerBtn_clicked();
    void on_stopServerBtn_clicked();
    void on_wirelessConnectBtn_clicked();
    void on_startAdbdBtn_clicked();
    void on_getIPBtn_clicked();
    void on_wirelessDisConnectBtn_clicked();
    void on_selectRecordPathBtn_clicked();
    void on_recordPathEdt_textChanged(const QString &arg1);
    void on_adbCommandBtn_clicked();
    void on_stopAdbBtn_clicked();
    void on_clearOut_clicked();
    void on_stopAllServerBtn_clicked();
    void on_refreshGameScriptBtn_clicked();
    void on_applyScriptBtn_clicked();
    void on_recordScreenCheck_clicked(bool checked);
    void on_usbConnectBtn_clicked();
    void on_wifiConnectBtn_clicked();
    void on_connectedPhoneList_itemDoubleClicked(QListWidgetItem *item);
    void on_updateNameBtn_clicked();
    void on_useSingleModeCheck_clicked();
    void on_serialBox_currentIndexChanged(const QString &arg1);

    void on_startAudioBtn_clicked();

    void on_stopAudioBtn_clicked();

    void on_installSndcpyBtn_clicked();

    void on_autoUpdatecheckBox_toggled(bool checked);

    void showIpEditMenu(const QPoint &pos);

private:
    bool checkAdbRun();
    void initUI();
    void updateBootConfig(bool toView = true);
    void maybeStartBootRequest();
    void continuePendingServerStartAfterDeviceRefresh(const QStringList &devices);
    void execAdbCmd();
    void delayMs(int ms);
    QString getGameScript(const QString &fileName);
    void slotActivated(QSystemTrayIcon::ActivationReason reason);
    int findDeviceFromeSerialBox(bool wifi);
    quint32 getBitRate();
    int getRecordMaxFps() const;
    QString getRecordCodecName() const;
    QString getRecordCodecOptions() const;
    const QString &getServerPath();
    void loadIpHistory();
    void saveIpHistory(const QString &ip);
    void loadPortHistory();
    void savePortHistory(const QString &port);
    void refreshRecordPathHistoryMenu();
    void refreshAiModelList(const QString &selectedPath = QString());
    void reconfigureAiObservers();
    void applyDatasetRecordingPreset();
    void applySteerPidTuningProfile(const SteerPidTuningProfile &profile);
    VideoForm *videoFormForSerial(const QString &serial) const;
    QString selectedAiModelPath() const;

    void showPortEditMenu(const QPoint &pos);

protected:
    void closeEvent(QCloseEvent *event);

private:
    Ui::Widget *ui;
    qsc::AdbProcess m_adb;
    QSystemTrayIcon *m_hideIcon;
    QMenu *m_menu;
    QAction *m_showWindow;
    QAction *m_quit;
    AudioOutput m_audioOutput;
    QTimer m_autoUpdatetimer;
    QPointer<QMenu> m_recordPathHistoryMenu;
    QPointer<QToolButton> m_recordPathHistoryBtn;
    QPointer<QCheckBox> m_aiDetectCheck;
    QPointer<QCheckBox> m_aiControlCheck;
    QPointer<QCheckBox> m_aiControlDryRunCheck;
    QPointer<QComboBox> m_aiModelBox;
    QPointer<QDoubleSpinBox> m_aiConfidenceSpin;
    QPointer<QLineEdit> m_aiTargetPriorityEdt;
    QPointer<QSpinBox> m_recordMaxFpsSpin;
    QPointer<QLineEdit> m_recordCodecNameEdt;
    QPointer<QLineEdit> m_recordCodecOptionsEdt;
    QPointer<SteerPidTuningDialog> m_steerPidTuningDialog;
    QHash<QString, qsc::DeviceParams> m_lastDeviceParams;
    QString m_aiModelDir;
    bool m_bootStartPending = false;
    bool m_bootStartTriggered = false;
    bool m_startServerPendingAfterDeviceRefresh = false;
};

#endif // DIALOG_H
