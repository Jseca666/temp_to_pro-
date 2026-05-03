#pragma once

#include <QDialog>
#include <QString>
#include <QVector>
#include "steerpidtuning.h"

class QCheckBox;
class QCloseEvent;
class QDoubleSpinBox;
class QGridLayout;
class QSlider;
class QTimer;
class QVBoxLayout;

class SteerPidTuningDialog : public QDialog
{
    Q_OBJECT

public:
    explicit SteerPidTuningDialog(QWidget *parent = nullptr);
    ~SteerPidTuningDialog() override = default;

signals:
    void profileChanged(const SteerPidTuningProfile &profile);

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    struct ParamSpec
    {
        QString label;
        QString note;
        SteerTuningEntry SteerPidTuningProfile::*field = nullptr;
        qreal minValue = 0.0;
        qreal maxValue = 1.0;
        int decimals = 3;
        qreal step = 0.01;
    };

    struct ParamRow
    {
        const ParamSpec *spec = nullptr;
        QDoubleSpinBox *percentSpin = nullptr;
        QSlider *percentSlider = nullptr;
        QDoubleSpinBox *absoluteSpin = nullptr;
        QCheckBox *absoluteCheck = nullptr;
    };

    void buildUi();
    void addParamGroup(QVBoxLayout *rootLayout,
                       const QString &title,
                       int firstSpecIndex,
                       int specCount);
    ParamRow addParamRow(QGridLayout *layout,
                         int row,
                         const ParamSpec &spec);
    void loadProfile(const SteerPidTuningProfile &profile);
    SteerPidTuningProfile currentProfile() const;
    void syncRowMode(const ParamRow &row) const;
    void queueApply();
    void flushPendingProfile();

    static const QVector<ParamSpec> &paramSpecs();

    QVector<ParamRow> m_rows;
    QTimer *m_applyTimer = nullptr;
    bool m_loading = false;
};
