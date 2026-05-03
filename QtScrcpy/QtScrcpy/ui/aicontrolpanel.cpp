#include "aicontrolpanel.h"

#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QGridLayout>
#include <QGuiApplication>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QRegularExpression>
#include <QScreen>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>
#include <QtWidgets/QHBoxLayout>

#include "../ai/aicontrolsettings.h"
#include "../ai/aimodelcatalog.h"
#include "diagnosticsloggate.h"

namespace {

constexpr int kFixedUiControlStreamMaxSize = 1280;

} // namespace

AiControlPanel::AiControlPanel(QWidget *ownerWidget,
                               std::function<QWidget *()> videoWidgetProvider,
                               std::function<QWindow *()> windowHandleProvider,
                               QObject *parent)
    : QObject(parent)
    , m_ownerWidget(ownerWidget)
    , m_videoWidgetProvider(std::move(videoWidgetProvider))
    , m_windowHandleProvider(std::move(windowHandleProvider))
{
    init();
}

AiControlPanel::~AiControlPanel()
{
    if (m_widget) {
        QWidget *panel = m_widget.data();
        m_widget = nullptr;
        panel->close();
        delete panel;
    }
}

void AiControlPanel::init()
{
    m_modelDir = AiModelCatalog::resolveAiModelDir();

    m_widget = new QWidget(nullptr,
                           Qt::Tool
                               | Qt::WindowStaysOnTopHint
                               | Qt::FramelessWindowHint);
    m_widget->setObjectName(QStringLiteral("aiConfigPanel"));
    m_widget->setWindowTitle(tr("AI 设置"));
    m_widget->setAttribute(Qt::WA_ShowWithoutActivating, true);
    m_widget->setAttribute(Qt::WA_DeleteOnClose, false);
    m_widget->installEventFilter(this);
    m_widget->setStyleSheet(R"(
        QWidget#aiConfigPanel {
            background-color: #101218;
            border: 1px solid rgba(255, 255, 255, 62);
            border-radius: 10px;
            color: #f5f7fb;
        }
        QWidget#aiConfigPanel QLabel,
        QWidget#aiConfigPanel QCheckBox {
            color: #f5f7fb;
        }
        QWidget#aiConfigPanel QComboBox,
        QWidget#aiConfigPanel QDoubleSpinBox {
            background-color: rgba(255, 255, 255, 28);
            border: 1px solid rgba(255, 255, 255, 54);
            border-radius: 5px;
            color: #f5f7fb;
            padding: 3px 6px;
        }
        QWidget#aiConfigPanel QToolButton {
            background-color: rgba(255, 255, 255, 30);
            border: 1px solid rgba(255, 255, 255, 55);
            border-radius: 5px;
            color: #f5f7fb;
            padding: 3px 8px;
        }
        QWidget#aiConfigPanel QToolButton:hover {
            background-color: rgba(255, 255, 255, 48);
        }
        QWidget#aiConfigPanel QWidget#aiConfigSection {
            background-color: rgba(255, 255, 255, 14);
            border: 1px solid rgba(255, 255, 255, 28);
            border-radius: 8px;
        }
        QWidget#aiConfigPanel QListWidget {
            background-color: rgba(255, 255, 255, 24);
            border: 1px solid rgba(255, 255, 255, 45);
            border-radius: 6px;
            color: #f5f7fb;
            outline: none;
        }
        QWidget#aiConfigPanel QListWidget::item {
            border-radius: 4px;
            padding: 5px 8px;
        }
        QWidget#aiConfigPanel QListWidget::item:selected {
            background-color: rgba(84, 214, 255, 92);
            color: #ffffff;
        }
    )");

    auto *outerLayout = new QVBoxLayout(m_widget);
    outerLayout->setContentsMargins(8, 7, 8, 8);
    outerLayout->setSpacing(6);

    m_headerWidget = new QWidget(m_widget);
    m_headerWidget->setProperty("aiPanelDragHandle", true);
    m_headerWidget->installEventFilter(this);
    auto *headerLayout = new QHBoxLayout(m_headerWidget);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(6);
    m_toggleButton = new QToolButton(m_widget);
    m_toggleButton->setText(QStringLiteral("AI"));
    m_toggleButton->setToolTip(tr("展开/收起 AI 设置"));
    headerLayout->addWidget(m_toggleButton);
    auto *titleLabel = new QLabel(tr("AI 设置"), m_widget);
    titleLabel->setProperty("aiPanelDragHandle", true);
    titleLabel->installEventFilter(this);
    titleLabel->setStyleSheet(QStringLiteral("font-weight: 600;"));
    headerLayout->addWidget(titleLabel);
    m_saveButton = new QToolButton(m_widget);
    m_saveButton->setText(QStringLiteral("Save"));
    m_saveButton->setToolTip(QStringLiteral("Save current AI panel settings to userdata.ini."));
    headerLayout->addWidget(m_saveButton);
    m_statusLabel = new QLabel(tr("AI 空闲"), m_widget);
    m_statusLabel->setProperty("aiPanelDragHandle", true);
    m_statusLabel->installEventFilter(this);
    m_statusLabel->setMinimumWidth(120);
    m_statusLabel->setMaximumWidth(260);
    m_statusLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_statusLabel->setStyleSheet(QStringLiteral("color: rgba(84, 214, 255, 220); font-weight: 600;"));
    headerLayout->addStretch(1);
    headerLayout->addWidget(m_statusLabel);
    outerLayout->addWidget(m_headerWidget);
    connect(m_saveButton, &QToolButton::clicked, this, [this]() {
        commitEditorValues();
        emit saveRequested();
    });

    m_bodyWidget = new QWidget(m_widget);
    auto *bodyLayout = new QVBoxLayout(m_bodyWidget);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(6);

    const auto addSection = [&](const QString &title, const QString &hint) -> QVBoxLayout * {
        auto *section = new QWidget(m_bodyWidget);
        section->setObjectName(QStringLiteral("aiConfigSection"));
        auto *sectionLayout = new QVBoxLayout(section);
        sectionLayout->setContentsMargins(8, 7, 8, 8);
        sectionLayout->setSpacing(5);
        auto *sectionTitle = new QLabel(title, section);
        sectionTitle->setStyleSheet(QStringLiteral("color: rgba(84, 214, 255, 230); font-weight: 700;"));
        sectionLayout->addWidget(sectionTitle);
        if (!hint.isEmpty()) {
            auto *hintLabel = new QLabel(hint, section);
            hintLabel->setWordWrap(true);
            hintLabel->setStyleSheet(QStringLiteral("color: rgba(245, 247, 251, 168); font-size: 11px;"));
            sectionLayout->addWidget(hintLabel);
        }
        bodyLayout->addWidget(section);
        return sectionLayout;
    };

    auto *runtimeSectionLayout = addSection(tr("运行 / 识别"),
                                           tr("模型和置信度决定 AI 能锁到什么目标。关闭只预览后，按住触发键会启动真实 AI 控制。"));
    auto *detectLayout = new QHBoxLayout();
    detectLayout->setContentsMargins(0, 0, 0, 0);
    detectLayout->setSpacing(6);
    m_detectCheck = new QCheckBox(tr("识别"), m_bodyWidget);
    m_detectCheck->setToolTip(tr("开启当前投屏窗口的本地 AI 识别和框选显示。"));
    detectLayout->addWidget(m_detectCheck);
    detectLayout->addWidget(new QLabel(tr("模型:"), m_bodyWidget));
    m_modelBox = new QComboBox(m_bodyWidget);
    m_modelBox->setMinimumContentsLength(18);
    m_modelBox->setSizeAdjustPolicy(QComboBox::AdjustToContentsOnFirstShow);
    detectLayout->addWidget(m_modelBox, 1);
    auto *refreshModelButton = new QToolButton(m_bodyWidget);
    refreshModelButton->setText(tr("刷新"));
    detectLayout->addWidget(refreshModelButton);
    runtimeSectionLayout->addLayout(detectLayout);

    auto *tuningLayout = new QHBoxLayout();
    tuningLayout->setContentsMargins(0, 0, 0, 0);
    tuningLayout->setSpacing(6);
    tuningLayout->addWidget(new QLabel(tr("置信:"), m_bodyWidget));
    m_confidenceSpin = new QDoubleSpinBox(m_bodyWidget);
    m_confidenceSpin->setDecimals(2);
    m_confidenceSpin->setCorrectionMode(QAbstractSpinBox::CorrectToNearestValue);
    m_confidenceSpin->setRange(0.05, 0.95);
    m_confidenceSpin->setSingleStep(0.05);
    m_confidenceSpin->setValue(0.30);
    m_confidenceSpin->setToolTip(tr("识别框和目标选择的最低置信度。调高会更干净，调低会更容易框到远处目标。"));
    tuningLayout->addWidget(m_confidenceSpin);
    m_controlCheck = new QCheckBox(tr("AI 控制"), m_bodyWidget);
    m_controlCheck->setToolTip(tr("开启 AI 触控吸附控制。第一次测试建议先开只预览确认目标选择。"));
    tuningLayout->addWidget(m_controlCheck);
    m_dryRunCheck = new QCheckBox(tr("只预览"), m_bodyWidget);
    m_dryRunCheck->setChecked(true);
    m_dryRunCheck->setToolTip(tr("只看目标选择和规划，不发送真实触控。关闭后按住触发键才会真实吸附。"));
    tuningLayout->addWidget(m_dryRunCheck);
    tuningLayout->addWidget(new QLabel(tr("触发:"), m_bodyWidget));
    m_aimTriggerBox = new QComboBox(m_bodyWidget);
    m_aimTriggerBox->setMinimumWidth(86);
    m_aimTriggerBox->setToolTip(tr("按住所选键位时 AI 吸附工作；单键松开即释放，L+R 会等左右键都抬起才释放。普通鼠标/键盘事件仍会传给游戏。"));
    m_aimTriggerBox->addItem(tr("鼠标右键"), QStringLiteral("mouse:right"));
    m_aimTriggerBox->addItem(tr("鼠标左键"), QStringLiteral("mouse:left"));
    m_aimTriggerBox->addItem(QStringLiteral("L+R"), QStringLiteral("mouse:left+right"));
    m_aimTriggerBox->addItem(tr("鼠标中键"), QStringLiteral("mouse:middle"));
    m_aimTriggerBox->addItem(tr("侧键1"), QStringLiteral("mouse:x1"));
    m_aimTriggerBox->addItem(tr("侧键2"), QStringLiteral("mouse:x2"));
    m_aimTriggerBox->addItem(tr("Shift"), QStringLiteral("key:shift"));
    m_aimTriggerBox->addItem(tr("Ctrl"), QStringLiteral("key:ctrl"));
    m_aimTriggerBox->addItem(tr("Alt"), QStringLiteral("key:alt"));
    m_aimTriggerBox->addItem(tr("Space"), QStringLiteral("key:space"));
    m_aimTriggerBox->addItem(tr("F"), QStringLiteral("key:f"));
    tuningLayout->addWidget(m_aimTriggerBox);
    m_aimCoexistCheck = new QCheckBox(QStringLiteral("共存自由视角"), m_bodyWidget);
    m_aimCoexistCheck->setChecked(true);
    m_aimCoexistCheck->setToolTip(QStringLiteral("开启后 AI 吸附与手动自由视角同时输入；关闭后恢复旧的互斥接管。"));
    tuningLayout->addWidget(m_aimCoexistCheck);
    m_calibrationButton = new QToolButton(m_bodyWidget);
    m_calibrationButton->setText(tr("校准脉冲"));
    m_calibrationButton->setToolTip(tr("发送很小的 X/Y 真实触控脉冲，用来估计响应方向、比例、延迟和死区。需要开启 AI 控制并关闭只预览。"));
    tuningLayout->addWidget(m_calibrationButton);
    tuningLayout->addStretch(1);
    runtimeSectionLayout->addLayout(tuningLayout);

    auto *logSectionLayout = addSection(QStringLiteral("日志"),
                                        QStringLiteral("只控制持久诊断日志写入，不改变识别、控制、灵敏度或触控语义。"));
    auto *logLayout = new QHBoxLayout();
    logLayout->setContentsMargins(0, 0, 0, 0);
    logLayout->setSpacing(6);
    m_logTuningCheck = new QCheckBox(QStringLiteral("调控模式"), m_bodyWidget);
    m_logTuningCheck->setToolTip(QStringLiteral("开启后日志分类按钮才生效。关闭会清掉本轮持久诊断日志开关。"));
    logLayout->addWidget(m_logTuningCheck);
    m_logAiBoxCheck = new QCheckBox(QStringLiteral("AI框框日志"), m_bodyWidget);
    m_logAiBoxCheck->setToolTip(QStringLiteral("写入识别框、跟踪框、AI overlay 相关诊断日志。"));
    logLayout->addWidget(m_logAiBoxCheck);
    m_logSystemCheck = new QCheckBox(QStringLiteral("其他日志"), m_bodyWidget);
    m_logSystemCheck->setToolTip(QStringLiteral("写入视频延迟、传输、触控生命周期、AI控制诊断、Android server 诊断日志。"));
    logLayout->addWidget(m_logSystemCheck);
    logLayout->addStretch(1);
    logSectionLayout->addLayout(logLayout);
    syncLogControlChecks(false);

    auto *streamSectionLayout = addSection(QStringLiteral("双流"),
                                           QStringLiteral("AI 流只用于识别；UI/control 流仍是唯一控制坐标基准。参数默认下次启动生效。"));
    auto *streamEnableLayout = new QHBoxLayout();
    streamEnableLayout->setContentsMargins(0, 0, 0, 0);
    streamEnableLayout->setSpacing(6);
    m_dualStreamCheck = new QCheckBox(QStringLiteral("启用双流"), m_bodyWidget);
    m_dualStreamCheck->setToolTip(QStringLiteral("开启后启动隐藏 AI 识别流；关闭后回退单流识别。"));
    streamEnableLayout->addWidget(m_dualStreamCheck);
    auto *aiPriorityPreset = new QToolButton(m_bodyWidget);
    aiPriorityPreset->setText(QStringLiteral("AI优先"));
    streamEnableLayout->addWidget(aiPriorityPreset);
    auto *uiSavePreset = new QToolButton(m_bodyWidget);
    uiSavePreset->setText(QStringLiteral("UI省资源"));
    streamEnableLayout->addWidget(uiSavePreset);
    auto *singlePreset = new QToolButton(m_bodyWidget);
    singlePreset->setText(QStringLiteral("单流"));
    streamEnableLayout->addWidget(singlePreset);
    streamEnableLayout->addStretch(1);
    streamSectionLayout->addLayout(streamEnableLayout);

    auto *streamGrid = new QGridLayout();
    streamGrid->setContentsMargins(0, 0, 0, 0);
    streamGrid->setHorizontalSpacing(6);
    streamGrid->setVerticalSpacing(4);
    const auto addStreamSpin = [&](int row,
                                   int column,
                                   const QString &label,
                                   int minValue,
                                   int maxValue,
                                   int step,
                                   int value) -> QSpinBox * {
        auto *labelWidget = new QLabel(label, m_bodyWidget);
        auto *spin = new QSpinBox(m_bodyWidget);
        spin->setRange(minValue, maxValue);
        spin->setSingleStep(step);
        spin->setValue(value);
        spin->setCorrectionMode(QAbstractSpinBox::CorrectToNearestValue);
        streamGrid->addWidget(labelWidget, row, column * 2);
        streamGrid->addWidget(spin, row, column * 2 + 1);
        connect(spin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int) {
            emitConfigChanged();
        });
        return spin;
    };
    m_aiVisionMaxSizeSpin = addStreamSpin(0, 0, QStringLiteral("AI size"), 0, 4096, 64, 1920);
    m_aiVisionMaxFpsSpin = addStreamSpin(0, 1, QStringLiteral("AI fps"), 0, 240, 10, 120);
    m_aiVisionBitRateSpin = addStreamSpin(0, 2, QStringLiteral("AI Mbps"), 1, 200, 5, 45);
    auto *uiSizeLabel = new QLabel(QStringLiteral("UI size"), m_bodyWidget);
    uiSizeLabel->setToolTip(QStringLiteral("UI/control stream size is locked because it is the control coordinate baseline."));
    auto *uiSizeValue = new QLabel(QString::number(kFixedUiControlStreamMaxSize), m_bodyWidget);
    uiSizeValue->setToolTip(uiSizeLabel->toolTip());
    streamGrid->addWidget(uiSizeLabel, 1, 0);
    streamGrid->addWidget(uiSizeValue, 1, 1);
    m_uiStreamMaxFpsSpin = addStreamSpin(1, 1, QStringLiteral("UI fps"), 0, 240, 10, 120);
    m_uiStreamBitRateSpin = addStreamSpin(1, 2, QStringLiteral("UI Mbps"), 1, 200, 5, 20);
    streamSectionLayout->addLayout(streamGrid);
    m_streamStatusLabel = new QLabel(QStringLiteral("stream idle"), m_bodyWidget);
    m_streamStatusLabel->setStyleSheet(QStringLiteral("color: rgba(245, 247, 251, 168); font-size: 11px;"));
    streamSectionLayout->addWidget(m_streamStatusLabel);

    connect(m_dualStreamCheck, &QCheckBox::toggled, this, [this](bool) {
        updateEnabledState();
        emitConfigChanged();
    });
    connect(aiPriorityPreset, &QToolButton::clicked, this, [this]() {
        setStreamSettings(true, 1920, 120, 45000000, kFixedUiControlStreamMaxSize, 120, 20000000);
        emitConfigChanged();
    });
    connect(uiSavePreset, &QToolButton::clicked, this, [this]() {
        setStreamSettings(true, 1920, 120, 45000000, kFixedUiControlStreamMaxSize, 60, 12000000);
        emitConfigChanged();
    });
    connect(singlePreset, &QToolButton::clicked, this, [this]() {
        setStreamSettings(false, aiVisionMaxSize(), aiVisionMaxFps(), aiVisionBitRate(),
                          kFixedUiControlStreamMaxSize, uiStreamMaxFps(), uiStreamBitRate());
        emitConfigChanged();
    });

    const auto addControlSpin = [&](QGridLayout *grid,
                                    int row,
                                    int column,
                                    const QString &label,
                                    double minValue,
                                    double maxValue,
                                    double step,
                                    double value,
                                    const QString &tooltip) -> QDoubleSpinBox * {
        auto *labelWidget = new QLabel(label, m_bodyWidget);
        labelWidget->setToolTip(tooltip);
        grid->addWidget(labelWidget, row, column * 2);
        auto *spin = new QDoubleSpinBox(m_bodyWidget);
        const bool integerValue = qAbs(step - 1.0) < 0.0001;
        spin->setDecimals(integerValue ? 0 : 2);
        spin->setCorrectionMode(QAbstractSpinBox::CorrectToNearestValue);
        spin->setRange(minValue, maxValue);
        spin->setSingleStep(step);
        spin->setValue(value);
        const bool wideValue = label == QStringLiteral("dead") || label == QStringLiteral("lost")
            || maxValue >= AiControlSettings::kAiTouchPidUiSpinMaximum;
        spin->setMinimumWidth(wideValue ? 96 : 72);
        spin->setMaximumWidth(wideValue ? 132 : 78);
        spin->setToolTip(tooltip);
        grid->addWidget(spin, row, column * 2 + 1);
        connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double) {
            emitConfigChanged();
        });
        connect(spin, &QAbstractSpinBox::editingFinished, this, [this]() {
            emitConfigChanged();
        });
        return spin;
    };

    auto *pidSectionLayout = addSection(tr("视觉 PID 输出"),
                                        tr("YOLO->Track->滤波->PID 已闭环；这里只调真实触控 PID。"));
    auto *pidGrid = new QGridLayout();
    pidGrid->setContentsMargins(0, 0, 0, 0);
    pidGrid->setHorizontalSpacing(6);
    pidGrid->setVerticalSpacing(4);
    m_touchGainSpin = addControlSpin(pidGrid,
                                     0,
                                     0,
                                     QStringLiteral("Kp"),
                                     0.40,
                                     AiControlSettings::kAiTouchPidUiSpinMaximum,
                                     0.05,
                                     AiControlSettings::kAiTouchDefaultGain,
                                     tr("输出 PID 比例项。目标稳定但追不上时逐步调高。"));
    m_touchVerticalGainSpin = addControlSpin(pidGrid,
                                             0,
                                             1,
                                             QStringLiteral("Y"),
                                             0.50,
                                             AiControlSettings::kAiTouchPidUiSpinMaximum,
                                             0.05,
                                             AiControlSettings::kAiTouchDefaultVerticalGain,
                                             tr("输出 PID 垂直误差倍率。上下方向跟不上时调高。"));
    m_touchIntegralGainSpin = addControlSpin(pidGrid,
                                             1,
                                             0,
                                             QStringLiteral("Ki"),
                                             0.00,
                                             AiControlSettings::kAiTouchPidUiSpinMaximum,
                                             0.05,
                                             AiControlSettings::kAiTouchDefaultIntegralGain,
                                             tr("输出 PID 积分项。默认 0；只有稳定后仍长期偏一侧时少量增加。"));
    m_touchDerivativeGainSpin = addControlSpin(pidGrid,
                                               1,
                                               1,
                                               QStringLiteral("Kd"),
                                               0.00,
                                               AiControlSettings::kAiTouchPidUiSpinMaximum,
                                               0.05,
                                               AiControlSettings::kAiTouchDefaultDerivativeGain,
                                               tr("输出 PID 微分项。冲过头或来回摆时调高；迟钝时降低。"));
    m_touchDeadzoneSpin = addControlSpin(pidGrid,
                                         2,
                                         0,
                                         QStringLiteral("dead"),
                                         0.0,
                                         AiControlSettings::kAiTouchDeadzoneUiSpinMaximum,
                                         0.5,
                                         AiControlSettings::kAiTouchDefaultDeadzonePx,
                                         tr("输出 PID 输入死区。调低会更贴近目标，调高会更抗检测抖动。"));
    pidSectionLayout->addLayout(pidGrid);

    auto *filterSectionLayout = addSection(QStringLiteral("Raw continuity"),
                                           QStringLiteral("Raw obs keeps the live-aim path unchanged. Hold repeats last raw boxes for short YOLO dropouts."));
    auto *filterGrid = new QGridLayout();
    filterGrid->setContentsMargins(0, 0, 0, 0);
    filterGrid->setHorizontalSpacing(6);
    filterGrid->setVerticalSpacing(4);
    m_filterResponseSpin = addControlSpin(filterGrid,
                                          0,
                                          0,
                                          QStringLiteral("obs"),
                                          AiControlSettings::kAiFilterMinResponseScale,
                                          AiControlSettings::kAiFilterMaxResponseScale,
                                          0.05,
                                          AiControlSettings::kAiFilterDefaultResponseScale,
                                          QStringLiteral("Alpha-beta observation response scale. Higher tracks new detections faster; lower smooths more."));
    m_predictionLeadSpin = addControlSpin(filterGrid,
                                          0,
                                          1,
                                          QStringLiteral("lead"),
                                          AiControlSettings::kAiPredictionMinLeadScale,
                                          AiControlSettings::kAiPredictionMaxLeadScale,
                                          0.05,
                                          AiControlSettings::kAiPredictionDefaultLeadScale,
                                          QStringLiteral("Prediction horizon scale for latency/output-age compensation. 0 disables lead extrapolation."));
    const auto hideControlPair = [](QGridLayout *grid, int row, int column) {
        if (!grid) {
            return;
        }
        for (int offset = 0; offset < 2; ++offset) {
            if (QLayoutItem *item = grid->itemAtPosition(row, column * 2 + offset)) {
                if (QWidget *widget = item->widget()) {
                    widget->hide();
                }
            }
        }
    };
    hideControlPair(filterGrid, 0, 0);
    hideControlPair(filterGrid, 0, 1);
    m_lostPredictionFramesSpin = addControlSpin(filterGrid,
                                                1,
                                                0,
                                                QStringLiteral("hold"),
                                                0.0,
                                                AiControlSettings::kAiPredictionMaxLostFrames,
                                                1.0,
                                                AiControlSettings::kAiPredictionMaxLostFrames,
                                                QStringLiteral("Raw-observation frame hold count. 0 disables the frame-hold layer."));
    m_rawObservationCheck = new QCheckBox(QStringLiteral("raw obs"), m_bodyWidget);
    m_rawObservationCheck->setToolTip(QStringLiteral("Use fresh observed target error as the primary PID input. Current control behavior is unchanged."));
    filterGrid->addWidget(m_rawObservationCheck, 1, 2, 1, 2);
    connect(m_rawObservationCheck, &QCheckBox::toggled, this, [this](bool) {
        emitConfigChanged();
    });
    filterSectionLayout->addLayout(filterGrid);

    auto *adviceLabel = new QLabel(tr("调参建议：每次只改一个参数。先保持 Ki=0。追不上：加 Kp。过冲/来回摆：加 Kd 或降 Kp。上下方向慢：加 Y。近处抖：升 dead 或降 Kp。稳定后仍长期偏一侧，再少量加 Ki。"), m_bodyWidget);
    adviceLabel->setWordWrap(true);
    adviceLabel->setStyleSheet(QStringLiteral("color: rgba(255, 216, 128, 220); font-size: 11px;"));
    bodyLayout->addWidget(adviceLabel);

    m_profileLabel = new QLabel(tr("AI 状态和耗时会显示在这里。"), m_bodyWidget);
    m_profileLabel->setMaximumHeight(44);
    m_profileLabel->setWordWrap(false);
    m_profileLabel->setStyleSheet(QStringLiteral("color: rgba(245, 247, 251, 176); font-size: 11px;"));
    bodyLayout->addWidget(m_profileLabel);

    auto *prioritySectionLayout = addSection(tr("目标优先级"),
                                             tr("拖动类别排序，上方优先级最高。默认优先锁头部类别。"));
    auto *priorityHeaderLayout = new QHBoxLayout();
    priorityHeaderLayout->setContentsMargins(0, 0, 0, 0);
    priorityHeaderLayout->setSpacing(6);
    m_priorityToggleButton = new QToolButton(m_bodyWidget);
    m_priorityToggleButton->setText(tr("优先级>"));
    m_priorityToggleButton->setToolTip(tr("展开/收起可拖动的目标优先级列表。"));
    priorityHeaderLayout->addWidget(m_priorityToggleButton);
    m_prioritySummaryLabel = new QLabel(m_bodyWidget);
    m_prioritySummaryLabel->setToolTip(tr("展开后拖动列表即可调整目标优先级。"));
    priorityHeaderLayout->addWidget(m_prioritySummaryLabel, 1);
    auto *resetPriorityButton = new QToolButton(m_bodyWidget);
    resetPriorityButton->setText(tr("默认"));
    resetPriorityButton->setToolTip(tr("恢复默认类别优先级。"));
    priorityHeaderLayout->addWidget(resetPriorityButton);
    prioritySectionLayout->addLayout(priorityHeaderLayout);

    m_priorityBody = new QWidget(m_bodyWidget);
    auto *priorityBodyLayout = new QVBoxLayout(m_priorityBody);
    priorityBodyLayout->setContentsMargins(0, 0, 0, 0);
    priorityBodyLayout->setSpacing(4);
    auto *dragHintLabel = new QLabel(tr("拖动行排序：上方优先级最高，下方最低。"), m_priorityBody);
    dragHintLabel->setStyleSheet(QStringLiteral("color: rgba(245, 247, 251, 170);"));
    priorityBodyLayout->addWidget(dragHintLabel);
    m_priorityList = new QListWidget(m_priorityBody);
    m_priorityList->setDragDropMode(QAbstractItemView::InternalMove);
    m_priorityList->setDefaultDropAction(Qt::MoveAction);
    m_priorityList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_priorityList->setDropIndicatorShown(true);
    m_priorityList->setFixedHeight(226);
    m_priorityList->setToolTip(tr("最上方的类别会被优先选择。"));
    priorityBodyLayout->addWidget(m_priorityList);
    prioritySectionLayout->addWidget(m_priorityBody);

    outerLayout->addWidget(m_bodyWidget);

    connect(m_toggleButton, &QToolButton::clicked, this, [this]() {
        setExpanded(!m_expanded);
    });
    connect(m_priorityToggleButton, &QToolButton::clicked, this, [this]() {
        setPriorityExpanded(!m_priorityExpanded);
    });
    connect(refreshModelButton, &QToolButton::clicked, this, [this]() {
        refreshModelList(selectedModelPath());
        emitConfigChanged();
    });
    connect(m_detectCheck, &QCheckBox::toggled, this, [this](bool) {
        updateEnabledState();
        emitConfigChanged();
    });
    connect(m_modelBox, &QComboBox::currentTextChanged, this, [this](const QString &) {
        emitConfigChanged();
    });
    connect(m_confidenceSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double) {
        emitConfigChanged();
    });
    connect(m_confidenceSpin, &QAbstractSpinBox::editingFinished, this, [this]() {
        emitConfigChanged();
    });
    connect(m_controlCheck, &QCheckBox::toggled, this, [this](bool) {
        updateEnabledState();
        emitConfigChanged();
    });
    connect(m_dryRunCheck, &QCheckBox::toggled, this, [this](bool) {
        updateEnabledState();
        emitConfigChanged();
    });
    connect(m_aimTriggerBox, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        emit triggerChanged();
        emitConfigChanged();
    });
    connect(m_aimCoexistCheck, &QCheckBox::toggled, this, [this](bool) {
        emitConfigChanged();
    });
    connect(m_calibrationButton, &QToolButton::clicked, this, &AiControlPanel::calibrationRequested);
    connect(m_logTuningCheck, &QCheckBox::toggled, this, [this](bool) {
        syncLogControlChecks(true);
    });
    connect(m_logAiBoxCheck, &QCheckBox::toggled, this, [this](bool) {
        syncLogControlChecks(true);
    });
    connect(m_logSystemCheck, &QCheckBox::toggled, this, [this](bool) {
        syncLogControlChecks(true);
    });
    connect(resetPriorityButton, &QToolButton::clicked, this, [this]() {
        setPriorityListFromString(AiControlSettings::defaultAiTargetPriority());
        emitConfigChanged();
    });
    connect(m_priorityList->model(),
            &QAbstractItemModel::rowsMoved,
            this,
            [this](const QModelIndex &, int, int, const QModelIndex &, int) {
                updatePrioritySummary();
                updateGeometry();
                emitConfigChanged();
            });
    connect(m_priorityList->model(), &QAbstractItemModel::modelReset, this, [this]() {
        updatePrioritySummary();
        emitConfigChanged();
    });

    refreshModelList();
    setPriorityListFromString(AiControlSettings::defaultAiTargetPriority());
    setPriorityExpanded(false);
    setExpanded(false);
    updateEnabledState();
    m_widget->hide();
}

void AiControlPanel::setExpanded(bool expanded)
{
    m_expanded = expanded;
    if (m_bodyWidget) {
        m_bodyWidget->setVisible(expanded);
    }
    if (m_toggleButton) {
        m_toggleButton->setText(expanded ? QStringLiteral("AI -") : QStringLiteral("AI"));
    }
    updateGeometry();
}

void AiControlPanel::setPriorityExpanded(bool expanded)
{
    m_priorityExpanded = expanded;
    if (m_priorityBody) {
        m_priorityBody->setVisible(expanded);
    }
    if (m_priorityToggleButton) {
        m_priorityToggleButton->setText(expanded ? tr("优先级-") : tr("优先级>"));
    }
    updateGeometry();
}

void AiControlPanel::setPriorityListFromString(const QString &priority)
{
    if (!m_priorityList) {
        return;
    }

    QSignalBlocker listBlocker(m_priorityList);
    QSignalBlocker modelBlocker(m_priorityList->model());
    m_priorityList->clear();

    const QStringList labels = AiControlSettings::normalizeAiTargetPriorityLabels(priority);
    for (const QString &label : labels) {
        auto *item = new QListWidgetItem(AiControlSettings::aiPriorityDisplayText(label), m_priorityList);
        item->setData(Qt::UserRole, label);
        item->setFlags((item->flags() | Qt::ItemIsDragEnabled | Qt::ItemIsSelectable | Qt::ItemIsEnabled)
                       & ~Qt::ItemIsEditable);
    }

    updatePrioritySummary();
    updateGeometry();
}

void AiControlPanel::updatePrioritySummary()
{
    if (!m_prioritySummaryLabel) {
        return;
    }

    const QString priority = normalizedPriority();
    const QString summary = priority.split(QLatin1Char(','), Qt::SkipEmptyParts).join(QStringLiteral(" > "));
    m_prioritySummaryLabel->setText(summary);
    m_prioritySummaryLabel->setToolTip(summary);
}

void AiControlPanel::updateEnabledState(bool calibrationActive, bool frameReady)
{
    m_calibrationActive = calibrationActive;
    m_frameReady = frameReady;
    updateEnabledState();
}

void AiControlPanel::updateEnabledState()
{
    const bool hasValidModel = m_modelBox
        && m_modelBox->count() > 0
        && m_modelBox->currentData().isValid();
    const bool detection = detectionEnabled();
    const bool control = controlEnabled();

    if (m_detectCheck) {
        m_detectCheck->setEnabled(hasValidModel);
    }
    if (m_modelBox) {
        m_modelBox->setEnabled(hasValidModel && detection);
    }
    if (m_confidenceSpin) {
        m_confidenceSpin->setEnabled(detection);
    }
    if (m_dryRunCheck) {
        m_dryRunCheck->setEnabled(control);
    }
    if (m_aimCoexistCheck) {
        m_aimCoexistCheck->setEnabled(control);
    }
    if (m_touchGainSpin) {
        m_touchGainSpin->setEnabled(control);
    }
    if (m_touchVerticalGainSpin) {
        m_touchVerticalGainSpin->setEnabled(control);
    }
    if (m_touchIntegralGainSpin) {
        m_touchIntegralGainSpin->setEnabled(control);
    }
    if (m_touchDerivativeGainSpin) {
        m_touchDerivativeGainSpin->setEnabled(control);
    }
    if (m_touchDeadzoneSpin) {
        m_touchDeadzoneSpin->setEnabled(control);
    }
    if (m_filterResponseSpin) {
        m_filterResponseSpin->setEnabled(control);
    }
    if (m_predictionLeadSpin) {
        m_predictionLeadSpin->setEnabled(control);
    }
    if (m_lostPredictionFramesSpin) {
        m_lostPredictionFramesSpin->setEnabled(control);
    }
    if (m_rawObservationCheck) {
        m_rawObservationCheck->setEnabled(control);
    }
    const bool dualStream = m_dualStreamCheck && m_dualStreamCheck->isChecked();
    if (m_aiVisionMaxSizeSpin) {
        m_aiVisionMaxSizeSpin->setEnabled(dualStream);
    }
    if (m_aiVisionMaxFpsSpin) {
        m_aiVisionMaxFpsSpin->setEnabled(dualStream);
    }
    if (m_aiVisionBitRateSpin) {
        m_aiVisionBitRateSpin->setEnabled(dualStream);
    }
    if (m_uiStreamMaxFpsSpin) {
        m_uiStreamMaxFpsSpin->setEnabled(dualStream);
    }
    if (m_uiStreamBitRateSpin) {
        m_uiStreamBitRateSpin->setEnabled(dualStream);
    }
    if (m_calibrationButton) {
        const bool dryRunOff = m_dryRunCheck && !m_dryRunCheck->isChecked();
        m_calibrationButton->setEnabled(m_calibrationActive || (control && dryRunOff && m_frameReady));
        m_calibrationButton->setText(m_calibrationActive ? tr("停止校准") : tr("校准脉冲"));
    }
}

void AiControlPanel::updateStatus(const AiOverlayState &state,
                                  const QString &calibrationText,
                                  bool calibrationActive,
                                  bool force)
{
    if (!m_statusLabel && !m_profileLabel) {
        return;
    }
    if (!m_statusClock.isValid()) {
        m_statusClock.start();
    }

    const qint64 nowMs = m_statusClock.elapsed();
    if (!force && nowMs - m_statusLastUpdateMs < 200) {
        return;
    }
    m_statusLastUpdateMs = nowMs;

    const QFileInfo modelInfo(state.modelName);
    const QString modelName = modelInfo.fileName().isEmpty() ? QStringLiteral("AI") : modelInfo.fileName();

    QString compact = state.active ? modelName : tr("AI 空闲");
    if (state.inferenceMs >= 0) {
        compact += QStringLiteral(" | %1ms").arg(state.inferenceMs);
    }
    if (state.active || !state.detections.isEmpty()) {
        compact += tr(" | 目标 %1").arg(state.detections.size());
    }
    if (calibrationActive) {
        compact += QStringLiteral(" | CAL");
    }

    const QRegularExpression copyPattern(QStringLiteral("\\bcopy\\s+([0-9.]+)"));
    const QRegularExpressionMatch copyMatch = copyPattern.match(state.profileText);
    if (copyMatch.hasMatch()) {
        compact += QStringLiteral(" | copy %1ms").arg(copyMatch.captured(1));
    }

    QStringList detailLines;
    if (!state.statusText.trimmed().isEmpty()) {
        detailLines << state.statusText.trimmed();
    }
    if (!state.profileText.trimmed().isEmpty()) {
        detailLines << state.profileText.trimmed();
    }
    if (!state.control.statusText.trimmed().isEmpty()) {
        detailLines << state.control.statusText.trimmed();
    }
    if (!calibrationText.isEmpty()) {
        detailLines << calibrationText;
    }
    if (detailLines.isEmpty()) {
        detailLines << tr("等待画面和 AI 状态。");
    }

    QString detail = detailLines.join(QStringLiteral(" | "));
    if (m_profileLabel) {
        const int textWidth = qMax(120, m_profileLabel->width() - 8);
        detail = m_profileLabel->fontMetrics().elidedText(detail, Qt::ElideRight, textWidth);
    }

    if (m_statusLabel && (force || compact != m_statusLastText)) {
        m_statusLabel->setText(compact);
        m_statusLabel->setToolTip(compact);
        m_statusLastText = compact;
    }
    if (m_profileLabel && (force || detail != m_profileLastText)) {
        m_profileLabel->setText(detail);
        m_profileLabel->setToolTip(detailLines.join(QStringLiteral("\n")));
        m_profileLastText = detail;
    }
    if (m_streamStatusLabel) {
        const QString streamText = state.frameSize.isValid()
            ? QStringLiteral("control-space %1x%2 | age %3ms")
                  .arg(state.frameSize.width())
                  .arg(state.frameSize.height())
                  .arg(state.control.imageAgeMs, 0, 'f', 1)
            : QStringLiteral("stream idle");
        m_streamStatusLabel->setText(streamText);
    }
}

void AiControlPanel::refreshModelList(const QString &selectedPath)
{
    if (!m_modelBox) {
        return;
    }

    const bool wasUpdating = m_updating;
    m_updating = true;

    const QString requestedPath = selectedPath.trimmed().isEmpty()
        ? selectedModelPath()
        : selectedPath.trimmed();
    const QString wantedPath = AiModelCatalog::resolvePreferredModelPath(requestedPath);
    const QString previousText = m_modelBox->currentText().trimmed();
    QStringList skippedModelNotes;

    m_modelBox->clear();

    QDir modelDir(m_modelDir.trimmed().isEmpty() ? AiModelCatalog::resolveAiModelDir() : m_modelDir);
    const QFileInfoList modelFiles = modelDir.entryInfoList(QStringList() << QStringLiteral("*.onnx"),
                                                            QDir::Files | QDir::Readable,
                                                            QDir::Name | QDir::IgnoreCase);
    for (const QFileInfo &modelInfo : modelFiles) {
        const QString incompatibilityReason = AiModelCatalog::probeModelCompatibility(modelInfo.absoluteFilePath());
        if (!incompatibilityReason.isEmpty()) {
            skippedModelNotes << QStringLiteral("%1: %2").arg(modelInfo.fileName(), incompatibilityReason);
            continue;
        }
        m_modelBox->addItem(modelInfo.fileName(), modelInfo.absoluteFilePath());
    }

    if (!wantedPath.isEmpty() && QFileInfo(wantedPath).exists() && m_modelBox->findData(wantedPath) < 0) {
        const QFileInfo modelInfo(wantedPath);
        const QString incompatibilityReason = AiModelCatalog::probeModelCompatibility(modelInfo.absoluteFilePath());
        if (incompatibilityReason.isEmpty()) {
            m_modelBox->addItem(modelInfo.fileName(), modelInfo.absoluteFilePath());
        } else {
            skippedModelNotes << QStringLiteral("%1: %2").arg(modelInfo.fileName(), incompatibilityReason);
        }
    }

    if (m_modelBox->count() == 0) {
        m_modelBox->addItem(skippedModelNotes.isEmpty() ? tr("未找到 ONNX 模型")
                                                       : tr("未找到兼容 ONNX 模型"));
        m_modelBox->setItemData(0, QVariant());
        m_modelBox->setToolTip(skippedModelNotes.isEmpty()
                                   ? tr("当前模型目录里没有可读取的 ONNX 模型。")
                                   : tr("已跳过不兼容模型：\n%1").arg(skippedModelNotes.join(QStringLiteral("\n"))));
        if (m_detectCheck) {
            m_detectCheck->setChecked(false);
        }
        m_updating = wasUpdating;
        updateEnabledState();
        updateGeometry();
        return;
    }

    int targetIndex = -1;
    if (!wantedPath.isEmpty()) {
        targetIndex = m_modelBox->findData(wantedPath);
    }
    if (targetIndex < 0 && !previousText.isEmpty()) {
        targetIndex = m_modelBox->findText(previousText);
    }
    if (targetIndex < 0) {
        targetIndex = m_modelBox->findText(AiModelCatalog::defaultModelFileName(), Qt::MatchFixedString);
    }
    if (targetIndex < 0) {
        targetIndex = 0;
    }
    m_modelBox->setCurrentIndex(targetIndex);
    m_modelBox->setToolTip(skippedModelNotes.isEmpty()
                               ? tr("为当前投屏选择一个兼容的本地 ONNX 模型。")
                               : tr("仅显示兼容模型。已跳过：\n%1").arg(skippedModelNotes.join(QStringLiteral("\n"))));

    m_updating = wasUpdating;
    updateEnabledState();
    updateGeometry();
}

QString AiControlPanel::selectedModelPath() const
{
    if (!m_modelBox || m_modelBox->currentIndex() < 0) {
        return QString();
    }

    const QVariant pathData = m_modelBox->currentData();
    if (!pathData.isValid()) {
        return QString();
    }

    return pathData.toString().trimmed();
}

QString AiControlPanel::normalizedPriority() const
{
    if (!m_priorityList) {
        return AiControlSettings::defaultAiTargetPriority();
    }

    QStringList labels;
    for (int row = 0; row < m_priorityList->count(); ++row) {
        const QListWidgetItem *item = m_priorityList->item(row);
        if (!item) {
            continue;
        }
        const QString label = item->data(Qt::UserRole).toString().trimmed();
        if (!label.isEmpty()) {
            labels.append(label);
        }
    }

    return AiControlSettings::normalizeAiTargetPriority(labels.join(QStringLiteral(",")));
}

void AiControlPanel::syncLogControlChecks(bool applyEnv)
{
    if (!m_logTuningCheck || !m_logAiBoxCheck || !m_logSystemCheck) {
        return;
    }

    if (!applyEnv) {
        const QSignalBlocker tuningBlocker(m_logTuningCheck);
        const QSignalBlocker aiBoxBlocker(m_logAiBoxCheck);
        const QSignalBlocker systemBlocker(m_logSystemCheck);
        m_logTuningCheck->setChecked(qsc::diagnostics::tuningModeEnabled());
        m_logAiBoxCheck->setChecked(qsc::diagnostics::aiBoxLogEnabled());
        m_logSystemCheck->setChecked(qsc::diagnostics::systemLogEnabled());
    } else {
        const bool tuning = m_logTuningCheck->isChecked();
        qsc::diagnostics::setTuningModeEnabled(tuning);
        if (!tuning) {
            const QSignalBlocker aiBoxBlocker(m_logAiBoxCheck);
            const QSignalBlocker systemBlocker(m_logSystemCheck);
            m_logAiBoxCheck->setChecked(false);
            m_logSystemCheck->setChecked(false);
        }
        qsc::diagnostics::setAiBoxLogEnabled(tuning && m_logAiBoxCheck->isChecked());
        qsc::diagnostics::setSystemLogEnabled(tuning && m_logSystemCheck->isChecked());
        emit logControlChanged();
    }

    const bool tuning = m_logTuningCheck->isChecked();
    m_logAiBoxCheck->setEnabled(tuning);
    m_logSystemCheck->setEnabled(tuning);
}

void AiControlPanel::commitEditorValues()
{
    if (m_committingEditors) {
        return;
    }
    m_committingEditors = true;
    const auto commit = [](const QPointer<QDoubleSpinBox> &spin) {
        if (spin) {
            spin->interpretText();
        }
    };
    const auto commitInt = [](const QPointer<QSpinBox> &spin) {
        if (spin) {
            spin->interpretText();
        }
    };
    commit(m_confidenceSpin);
    commit(m_touchGainSpin);
    commit(m_touchVerticalGainSpin);
    commit(m_touchIntegralGainSpin);
    commit(m_touchDerivativeGainSpin);
    commit(m_touchDeadzoneSpin);
    commit(m_filterResponseSpin);
    commit(m_predictionLeadSpin);
    commit(m_lostPredictionFramesSpin);
    commitInt(m_aiVisionMaxSizeSpin);
    commitInt(m_aiVisionMaxFpsSpin);
    commitInt(m_aiVisionBitRateSpin);
    commitInt(m_uiStreamMaxFpsSpin);
    commitInt(m_uiStreamBitRateSpin);
    m_committingEditors = false;
}

void AiControlPanel::emitConfigChanged()
{
    if (m_updating) {
        return;
    }
    commitEditorValues();
    emit configChanged();
}

void AiControlPanel::setModelDir(const QString &modelDir)
{
    m_modelDir = modelDir.trimmed().isEmpty() ? AiModelCatalog::resolveAiModelDir() : modelDir.trimmed();
    refreshModelList(selectedModelPath());
}

void AiControlPanel::setSerial(const QString &serial)
{
    if (!m_widget) {
        return;
    }
    m_widget->setWindowTitle(serial.trimmed().isEmpty()
                                 ? tr("AI Settings")
                                 : tr("AI Settings - %1").arg(serial.trimmed()));
}

void AiControlPanel::setSettings(bool detectionEnabled,
                                 const QString &modelPath,
                                 double confidenceThreshold,
                                 bool controlEnabled,
                                 bool controlDryRun,
                                 const QString &aimTriggerKey,
                                 bool aimCoexistWithFreeLook,
                                 const QString &targetPriority,
                                 double touchGain,
                                 double touchVerticalGain,
                                 double touchVelocityLead,
                                 double touchIntegralGain,
                                 double touchDerivativeGain,
                                 double touchMaxStepScale,
                                 double touchDeadzonePx,
                                 double filterResponseScale,
                                 double predictionLeadScale,
                                 int lostPredictionFrames,
                                 bool rawObservation)
{
    Q_UNUSED(touchVelocityLead)
    Q_UNUSED(touchMaxStepScale)
    const bool wasUpdating = m_updating;
    m_updating = true;

    refreshModelList(modelPath);
    if (m_detectCheck) {
        m_detectCheck->setChecked(detectionEnabled && !selectedModelPath().isEmpty());
    }
    if (m_confidenceSpin) {
        m_confidenceSpin->setValue(qBound(0.05, confidenceThreshold, 0.95));
    }
    if (m_controlCheck) {
        m_controlCheck->setChecked(controlEnabled);
    }
    if (m_dryRunCheck) {
        m_dryRunCheck->setChecked(controlDryRun);
    }
    if (m_aimTriggerBox) {
        const QString normalizedTrigger = AiControlSettings::normalizeAiAimTriggerKey(aimTriggerKey);
        const int triggerIndex = m_aimTriggerBox->findData(normalizedTrigger);
        m_aimTriggerBox->setCurrentIndex(triggerIndex >= 0 ? triggerIndex : 0);
    }
    if (m_aimCoexistCheck) {
        m_aimCoexistCheck->setChecked(aimCoexistWithFreeLook);
    }
    if (m_touchGainSpin) {
        m_touchGainSpin->setValue(qMax(0.40, touchGain));
    }
    if (m_touchVerticalGainSpin) {
        m_touchVerticalGainSpin->setValue(qMax(0.50, touchVerticalGain));
    }
    if (m_touchIntegralGainSpin) {
        m_touchIntegralGainSpin->setValue(qMax(0.0, touchIntegralGain));
    }
    if (m_touchDerivativeGainSpin) {
        m_touchDerivativeGainSpin->setValue(qMax(0.0, touchDerivativeGain));
    }
    if (m_touchDeadzoneSpin) {
        m_touchDeadzoneSpin->setValue(qMax(0.0, touchDeadzonePx));
    }
    if (m_filterResponseSpin) {
        m_filterResponseSpin->setValue(qBound(AiControlSettings::kAiFilterMinResponseScale,
                                              filterResponseScale,
                                              AiControlSettings::kAiFilterMaxResponseScale));
    }
    if (m_predictionLeadSpin) {
        m_predictionLeadSpin->setValue(qBound(AiControlSettings::kAiPredictionMinLeadScale,
                                             predictionLeadScale,
                                             AiControlSettings::kAiPredictionMaxLeadScale));
    }
    if (m_lostPredictionFramesSpin) {
        m_lostPredictionFramesSpin->setValue(qBound(0,
                                                    lostPredictionFrames,
                                                    AiControlSettings::kAiPredictionMaxLostFrames));
    }
    if (m_rawObservationCheck) {
        m_rawObservationCheck->setChecked(rawObservation);
    }
    setPriorityListFromString(targetPriority);

    m_updating = wasUpdating;
    updateEnabledState();
    updateGeometry();
}

void AiControlPanel::setStreamSettings(bool dualStreamEnabled,
                                       int aiVisionMaxSize,
                                       int aiVisionMaxFps,
                                       quint32 aiVisionBitRate,
                                       int uiMaxSize,
                                       int uiMaxFps,
                                       quint32 uiBitRate)
{
    Q_UNUSED(uiMaxSize);
    const bool wasUpdating = m_updating;
    m_updating = true;
    if (m_dualStreamCheck) {
        m_dualStreamCheck->setChecked(dualStreamEnabled);
    }
    if (m_aiVisionMaxSizeSpin) {
        m_aiVisionMaxSizeSpin->setValue(qBound(0, aiVisionMaxSize, 4096));
    }
    if (m_aiVisionMaxFpsSpin) {
        m_aiVisionMaxFpsSpin->setValue(qBound(0, aiVisionMaxFps, 240));
    }
    if (m_aiVisionBitRateSpin) {
        m_aiVisionBitRateSpin->setValue(qBound(1, static_cast<int>(aiVisionBitRate / 1000000), 200));
    }
    if (m_uiStreamMaxFpsSpin) {
        m_uiStreamMaxFpsSpin->setValue(qBound(0, uiMaxFps, 240));
    }
    if (m_uiStreamBitRateSpin) {
        m_uiStreamBitRateSpin->setValue(qBound(1, static_cast<int>(uiBitRate / 1000000), 200));
    }
    m_updating = wasUpdating;
    updateEnabledState();
    updateGeometry();
}

bool AiControlPanel::detectionEnabled() const
{
    return m_detectCheck && m_detectCheck->isChecked();
}

QString AiControlPanel::modelPath() const
{
    return selectedModelPath();
}

double AiControlPanel::confidenceThreshold() const
{
    return m_confidenceSpin ? m_confidenceSpin->value() : 0.30;
}

bool AiControlPanel::controlEnabled() const
{
    return m_controlCheck && m_controlCheck->isChecked();
}

bool AiControlPanel::controlDryRunEnabled() const
{
    return m_dryRunCheck ? m_dryRunCheck->isChecked() : true;
}

QString AiControlPanel::aimTriggerKey() const
{
    return AiControlSettings::normalizeAiAimTriggerKey(m_aimTriggerBox ? m_aimTriggerBox->currentData().toString() : QString());
}

bool AiControlPanel::aimCoexistWithFreeLook() const
{
    return m_aimCoexistCheck ? m_aimCoexistCheck->isChecked() : true;
}

QString AiControlPanel::targetPriority() const
{
    return normalizedPriority();
}

double AiControlPanel::touchGain() const
{
    return m_touchGainSpin ? m_touchGainSpin->value() : AiControlSettings::kAiTouchDefaultGain;
}

double AiControlPanel::touchVerticalGain() const
{
    return m_touchVerticalGainSpin ? m_touchVerticalGainSpin->value() : AiControlSettings::kAiTouchDefaultVerticalGain;
}

double AiControlPanel::touchVelocityLead() const
{
    return AiControlSettings::kAiTouchDefaultVelocityLead;
}

double AiControlPanel::touchIntegralGain() const
{
    return m_touchIntegralGainSpin ? m_touchIntegralGainSpin->value() : AiControlSettings::kAiTouchDefaultIntegralGain;
}

double AiControlPanel::touchDerivativeGain() const
{
    return m_touchDerivativeGainSpin ? m_touchDerivativeGainSpin->value() : AiControlSettings::kAiTouchDefaultDerivativeGain;
}

double AiControlPanel::touchMaxStepScale() const
{
    return AiControlSettings::kAiTouchDefaultMaxStepScale;
}

double AiControlPanel::touchDeadzonePx() const
{
    return m_touchDeadzoneSpin ? m_touchDeadzoneSpin->value() : AiControlSettings::kAiTouchDefaultDeadzonePx;
}

double AiControlPanel::filterResponseScale() const
{
    return m_filterResponseSpin
        ? m_filterResponseSpin->value()
        : AiControlSettings::kAiFilterDefaultResponseScale;
}

double AiControlPanel::predictionLeadScale() const
{
    return m_predictionLeadSpin
        ? m_predictionLeadSpin->value()
        : AiControlSettings::kAiPredictionDefaultLeadScale;
}

int AiControlPanel::lostPredictionFrames() const
{
    return m_lostPredictionFramesSpin
        ? qRound(m_lostPredictionFramesSpin->value())
        : AiControlSettings::kAiPredictionMaxLostFrames;
}

bool AiControlPanel::rawObservationEnabled() const
{
    return m_rawObservationCheck ? m_rawObservationCheck->isChecked()
                                 : AiControlSettings::kAiFilterDefaultRawObservation;
}

bool AiControlPanel::dualStreamEnabled() const
{
    return m_dualStreamCheck ? m_dualStreamCheck->isChecked() : true;
}

int AiControlPanel::aiVisionMaxSize() const
{
    return m_aiVisionMaxSizeSpin ? m_aiVisionMaxSizeSpin->value() : 1920;
}

int AiControlPanel::aiVisionMaxFps() const
{
    return m_aiVisionMaxFpsSpin ? m_aiVisionMaxFpsSpin->value() : 120;
}

quint32 AiControlPanel::aiVisionBitRate() const
{
    return static_cast<quint32>((m_aiVisionBitRateSpin ? m_aiVisionBitRateSpin->value() : 45) * 1000000);
}

int AiControlPanel::uiStreamMaxSize() const
{
    return kFixedUiControlStreamMaxSize;
}

int AiControlPanel::uiStreamMaxFps() const
{
    return m_uiStreamMaxFpsSpin ? m_uiStreamMaxFpsSpin->value() : 120;
}

quint32 AiControlPanel::uiStreamBitRate() const
{
    return static_cast<quint32>((m_uiStreamBitRateSpin ? m_uiStreamBitRateSpin->value() : 20) * 1000000);
}

void AiControlPanel::updateGeometry()
{
    QWidget *videoWidget = m_videoWidgetProvider ? m_videoWidgetProvider() : nullptr;
    if (!m_widget || !videoWidget) {
        return;
    }

    m_widget->setMinimumSize(QSize(0, 0));
    m_widget->setMaximumSize(QSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX));
    if (QLayout *panelLayout = m_widget->layout()) {
        panelLayout->invalidate();
        panelLayout->activate();
    }
    QSize panelSize = m_widget->sizeHint();
    if (m_expanded) {
        panelSize.setWidth(qMax(panelSize.width(), 560));
    } else {
        panelSize.setWidth(qMax(panelSize.width(), 96));
    }
    panelSize.setHeight(qMax(panelSize.height(), 32));

    const int gap = 12;
    const QPoint videoTopLeft = videoWidget->mapToGlobal(QPoint(0, 0));
    const QPoint videoRightTop = videoWidget->mapToGlobal(QPoint(videoWidget->width(), 0));
    QScreen *screen = QGuiApplication::screenAt(videoRightTop);
    QWindow *ownerWindow = m_windowHandleProvider ? m_windowHandleProvider() : nullptr;
    if (!screen && ownerWindow) {
        screen = ownerWindow->screen();
    }
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    const QRect available = screen ? screen->availableGeometry() : QRect(videoRightTop, panelSize);

    panelSize.setWidth(qMin(panelSize.width(), qMax(96, available.width() - gap * 2)));
    panelSize.setHeight(qMin(panelSize.height(), qMax(32, available.height() - gap * 2)));

    QPoint panelPos(videoRightTop.x() + gap, videoRightTop.y());
    if (panelPos.x() + panelSize.width() > available.right() + 1) {
        panelPos.setX(videoTopLeft.x() - panelSize.width() - gap);
    }
    const int maxX = qMax(available.left(), available.right() - panelSize.width() + 1);
    const int maxY = qMax(available.top(), available.bottom() - panelSize.height() + 1);
    panelPos.setX(qBound(available.left(), panelPos.x(), maxX));
    panelPos.setY(qBound(available.top(), panelPos.y(), maxY));

    const QRect previousGeometry = m_widget->frameGeometry();
    m_widget->setFixedSize(panelSize);
    m_widget->move(panelPos);
    if (m_widget->frameGeometry() != previousGeometry) {
        emit geometryChanged();
    }
}

void AiControlPanel::hide()
{
    if (m_widget) {
        m_widget->hide();
        emit geometryChanged();
    }
}

void AiControlPanel::show()
{
    if (!m_widget) {
        return;
    }
    updateGeometry();
    m_widget->show();
    emit geometryChanged();
}

bool AiControlPanel::isVisible() const
{
    return m_widget && m_widget->isVisible();
}

QRect AiControlPanel::globalGeometry() const
{
    return m_widget ? m_widget->frameGeometry() : QRect();
}

bool AiControlPanel::eventFilter(QObject *watched, QEvent *event)
{
    const bool isAiPanel = watched == m_widget;
    const bool isAiDragHandle = watched && watched->property("aiPanelDragHandle").toBool();
    if (m_widget && (isAiPanel || isAiDragHandle)) {
        switch (event->type()) {
        case QEvent::MouseButtonPress: {
            auto *mouseEvent = static_cast<QMouseEvent *>(event);
            if (mouseEvent->button() == Qt::LeftButton) {
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
                const QPoint globalPos = mouseEvent->globalPos();
#else
                const QPoint globalPos = mouseEvent->globalPosition().toPoint();
#endif
                m_dragging = true;
                m_dragOffset = globalPos - m_widget->frameGeometry().topLeft();
                mouseEvent->accept();
                return true;
            }
            break;
        }
        case QEvent::MouseMove: {
            if (m_dragging) {
                auto *mouseEvent = static_cast<QMouseEvent *>(event);
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
                const QPoint globalPos = mouseEvent->globalPos();
#else
                const QPoint globalPos = mouseEvent->globalPosition().toPoint();
#endif
                m_widget->move(globalPos - m_dragOffset);
                mouseEvent->accept();
                return true;
            }
            break;
        }
        case QEvent::MouseButtonRelease:
            if (m_dragging) {
                m_dragging = false;
                event->accept();
                return true;
            }
            break;
        default:
            break;
        }
    }
    return QObject::eventFilter(watched, event);
}
