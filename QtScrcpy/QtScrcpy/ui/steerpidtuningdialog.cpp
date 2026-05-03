#include "steerpidtuningdialog.h"

#include <QCheckBox>
#include <QCloseEvent>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>
#include <QtGlobal>

#include "config.h"

namespace {

constexpr int kGeometryCoreSpecCount = 28;
constexpr int kGeometryShellSpecCount = 3;
constexpr int kLoadContactSpecCount = 17;
constexpr int kDeformationSpecCount = 17;
constexpr int kReadoutSpecCount = 5;

QString tuningIntroText()
{
    return QObject::tr("这个面板对应当前 steer 连续模型：航向内环 PID + 平移内环 PID + touch sidecar。"
                       "建议按顺序调：先几何主环，再压感/接触面，再滑移/形变/方向，最后才调 pressure 和 major/minor/orientation。"
                       "“百分比”是在当前基线基础上缩放；勾选“直接值”后，这一行按内部原始参数值生效。所有改动都会自动保存并热更新到已连接设备。");
}

QString mappingText()
{
    return QObject::tr("<b>手册映射提示</b><br/>"
                       "1. 手册里的 <code>eps_goal</code>，当前代码里对应 <code>goal_reset_eps</code>。<br/>"
                       "2. 手册里的 <code>sA</code>，当前代码里通过 <code>area_scale_ratio</code> 编译得到：<code>sA = area_scale_ratio * R_js_px</code>。<br/>"
                       "3. 当前 steer 几何核仍按轮盘半径归一化坐标工作，所以像 <code>ell_stop_min</code>、<code>goal_reset_eps</code>、<code>c_r</code>、<code>c_xi</code> 这些值，界面里看到的是内部值，不是手册里的 px 版数值；但调大/调小后的手感方向是一致的。<br/>"
                       "4. <code>h_min / h_max</code> 由发送采样策略自动编译，这个面板不单独调。当前代码还保留 <code>goal_snap_dist</code>、<code>goal_snap_speed</code>、<code>v_clip</code> 这层收口壳参数。<br/>"
                       "5. 手册里提到的 <code>u_phi_max / a_t_max / a_n_max</code>，这一版代码还没拆成独立热调项，所以面板暂时不单列。");
}

QString tuningOrderText()
{
    return QObject::tr("<b>推荐调参顺序</b><br/>"
                       "1. 先看几何主环：观察 p(t)、|v|、phi、phi_rate、beta、sigma、ell0、g_arc。目标是 100ms 左右能到位，同时过程里有明显曲线感，不折线、不拖尾、也不要太像小车。<br/>"
                       "2. 再看负载 / 压感 / 面积：观察 Lf、Ls、n、A。让 pressure 和接触大小跟着动作走，但别一惊一乍。<br/>"
                       "3. 最后看滑移 / 形变 / 朝向：观察 xi、rho、chi、psi。这一层应该跟着几何走，不要反过来把几何味道打散。<br/>"
                       "4. 输出读出最后再调：pressure / major / minor / orientation 只是读 latent，不应该先于前面几层乱动。");
}

QString observeText()
{
    return QObject::tr("<b>建议同时看这些量</b><br/>"
                       "p_x(t)、p_y(t)、|p(t)|<br/>"
                       "|v(t)|、v_t(t)、v_n(t)，以及径向 / 角向运动<br/>"
                       "phi(t)、phi_rate(t)、beta(t)、sigma(t)、ell0(t)、g_arc(t)<br/>"
                       "Lf(t)、Ls(t)、n(t)、A(t)<br/>"
                       "xi(t)、rho(t)、chi(t)、psi(t)<br/>"
                       "如果轨迹还是太直，重点看中段时 beta 有没有真正起来、航向滞后有没有出来、以及法向环是不是把曲线又硬拉直了。"
                       "<br/>有条件的话再看带符号曲率 κ：折线感强时通常会出现很多高频尖峰。");
}

QString symptomText()
{
    return QObject::tr("<b>症状速查</b><br/>"
                       "折线感强：这版先从“航向变化太硬 / 法向回拉太猛”去找。优先试 <code>Kd_phi ↑</code>、<code>beta_max ↓</code> 少量，或适当减小 <code>Kp_n / Kd_n</code>，再看 <code>goal_snap</code> 是否过硬。<br/>"
                       "太直、弧不够：先加 <code>beta_max</code>，再减 <code>T_beta</code>，必要时略降 <code>Kp_n / Kd_n</code>，避免法向环把曲线硬拉直。<br/>"
                       "太像小车、转不过来：先加 <code>s0</code>，再加 <code>Kp_phi</code> 或略降 <code>Kd_phi</code>，让航向更愿意朝目标转过去。<br/>"
                       "推进拖、像没力：先减 <code>T_goal</code> 或加 <code>rho_path</code>，再加 <code>Kd_t</code> / <code>Kp_t</code>。<br/>"
                       "末端收不住、会冲：先加 <code>goal_snap_dist</code> / <code>goal_snap_speed</code>，再看 <code>v_clip</code> 要不要收一点。<br/>"
                       "pressure 太平：先加 <code>c_r</code> / <code>c_f</code> / <code>c_s</code>，整体都偏低再加 <code>n_b</code> 或 <code>p_n</code>。<br/>"
                       "pressure 太跳：先加 <code>T_n</code>，再加 <code>T_Lf</code> 或 <code>T_A</code>。<br/>"
                       "major/minor 太圆：先加 <code>c_chi</code>，再减 <code>T_chi</code>；如果源头形变就很弱，再加 <code>c_xi</code>。<br/>"
                       "orientation 太死：先减 <code>T_psi</code>，再减 <code>eta0</code> 或 <code>xi_dir</code>。<br/>"
                       "orientation 太乱：先加 <code>T_psi</code>，再加 <code>eta_w</code>。");
}

} // namespace

SteerPidTuningDialog::SteerPidTuningDialog(QWidget *parent)
    : QDialog(parent)
{
    setAttribute(Qt::WA_DeleteOnClose, false);
    setAttribute(Qt::WA_QuitOnClose, false);
    setWindowModality(Qt::NonModal);
    setWindowFlag(Qt::Window, true);
    setWindowTitle(tr("Steer 连续调参"));
    resize(1480, 980);

    m_applyTimer = new QTimer(this);
    m_applyTimer->setSingleShot(true);
    m_applyTimer->setInterval(120);
    connect(m_applyTimer, &QTimer::timeout, this, &SteerPidTuningDialog::flushPendingProfile);

    buildUi();
    loadProfile(Config::getInstance().getSteerPidTuningProfile());
}

void SteerPidTuningDialog::closeEvent(QCloseEvent *event)
{
    flushPendingProfile();
    QDialog::closeEvent(event);
}

void SteerPidTuningDialog::buildUi()
{
    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(14, 14, 14, 14);
    rootLayout->setSpacing(12);

    auto *introLabel = new QLabel(tuningIntroText(), this);
    introLabel->setWordWrap(true);
    rootLayout->addWidget(introLabel);

    auto *infoGroup = new QGroupBox(tr("调参说明"), this);
    auto *infoLayout = new QVBoxLayout(infoGroup);
    infoLayout->setContentsMargins(10, 10, 10, 10);
    infoLayout->setSpacing(8);

    auto *mappingLabel = new QLabel(mappingText(), infoGroup);
    mappingLabel->setWordWrap(true);
    mappingLabel->setTextFormat(Qt::RichText);
    infoLayout->addWidget(mappingLabel);

    auto *orderLabel = new QLabel(tuningOrderText(), infoGroup);
    orderLabel->setWordWrap(true);
    orderLabel->setTextFormat(Qt::RichText);
    infoLayout->addWidget(orderLabel);

    auto *observeLabel = new QLabel(observeText(), infoGroup);
    observeLabel->setWordWrap(true);
    observeLabel->setTextFormat(Qt::RichText);
    infoLayout->addWidget(observeLabel);

    auto *symptomLabel = new QLabel(symptomText(), infoGroup);
    symptomLabel->setWordWrap(true);
    symptomLabel->setTextFormat(Qt::RichText);
    infoLayout->addWidget(symptomLabel);

    rootLayout->addWidget(infoGroup);

    auto *scrollArea = new QScrollArea(this);
    scrollArea->setWidgetResizable(true);
    auto *scrollWidget = new QWidget(scrollArea);
    auto *scrollLayout = new QVBoxLayout(scrollWidget);
    scrollLayout->setContentsMargins(0, 0, 0, 0);
    scrollLayout->setSpacing(10);

    int specIndex = 0;
    addParamGroup(scrollLayout, tr("第 1 轮：几何主环"), specIndex, kGeometryCoreSpecCount);
    specIndex += kGeometryCoreSpecCount;
    addParamGroup(scrollLayout, tr("壳层补充：收口 / 限速"), specIndex, kGeometryShellSpecCount);
    specIndex += kGeometryShellSpecCount;
    addParamGroup(scrollLayout, tr("第 2 轮：负载 / 压感 / 面积"), specIndex, kLoadContactSpecCount);
    specIndex += kLoadContactSpecCount;
    addParamGroup(scrollLayout, tr("第 3 轮：滑移 / 形变 / 朝向"), specIndex, kDeformationSpecCount);
    specIndex += kDeformationSpecCount;
    addParamGroup(scrollLayout, tr("第 4 轮：输出读出"), specIndex, kReadoutSpecCount);
    specIndex += kReadoutSpecCount;
    Q_ASSERT(specIndex == paramSpecs().size());
    scrollLayout->addStretch(1);

    scrollArea->setWidget(scrollWidget);
    rootLayout->addWidget(scrollArea, 1);

    auto *buttonLayout = new QHBoxLayout();
    buttonLayout->addStretch(1);

    auto *resetButton = new QPushButton(tr("恢复默认"), this);
    connect(resetButton, &QPushButton::clicked, this, [this]() {
        loadProfile(SteerPidTuningProfile {});
        queueApply();
    });
    buttonLayout->addWidget(resetButton);

    auto *closeButton = new QPushButton(tr("关闭"), this);
    connect(closeButton, &QPushButton::clicked, this, &QDialog::close);
    buttonLayout->addWidget(closeButton);

    rootLayout->addLayout(buttonLayout);
}

void SteerPidTuningDialog::addParamGroup(QVBoxLayout *rootLayout,
                                         const QString &title,
                                         int firstSpecIndex,
                                         int specCount)
{
    auto *group = new QGroupBox(title, this);
    auto *layout = new QGridLayout(group);
    layout->setColumnStretch(2, 1);
    layout->setColumnStretch(5, 2);
    layout->addWidget(new QLabel(tr("参数"), group), 0, 0);
    layout->addWidget(new QLabel(tr("百分比"), group), 0, 1);
    layout->addWidget(new QLabel(tr("百分比滑条"), group), 0, 2);
    layout->addWidget(new QLabel(tr("直接值"), group), 0, 3);
    layout->addWidget(new QLabel(tr("覆盖"), group), 0, 4);
    layout->addWidget(new QLabel(tr("中文备注"), group), 0, 5);

    const QVector<ParamSpec> &specs = paramSpecs();
    for (int i = 0; i < specCount; ++i) {
        m_rows.push_back(addParamRow(layout, i + 1, specs[firstSpecIndex + i]));
    }

    rootLayout->addWidget(group);
}

SteerPidTuningDialog::ParamRow SteerPidTuningDialog::addParamRow(QGridLayout *layout,
                                                                 int row,
                                                                 const ParamSpec &spec)
{
    ParamRow widgets;
    widgets.spec = &spec;

    auto *nameLabel = new QLabel(spec.label, this);
    nameLabel->setToolTip(spec.note);
    layout->addWidget(nameLabel, row, 0);

    widgets.percentSpin = new QDoubleSpinBox(this);
    widgets.percentSpin->setRange(10.0, 500.0);
    widgets.percentSpin->setDecimals(1);
    widgets.percentSpin->setSingleStep(1.0);
    widgets.percentSpin->setSuffix(QStringLiteral("%"));
    widgets.percentSpin->setAlignment(Qt::AlignRight);
    widgets.percentSpin->setToolTip(spec.note);
    layout->addWidget(widgets.percentSpin, row, 1);

    widgets.percentSlider = new QSlider(Qt::Horizontal, this);
    widgets.percentSlider->setRange(10, 500);
    widgets.percentSlider->setSingleStep(1);
    widgets.percentSlider->setPageStep(10);
    widgets.percentSlider->setToolTip(spec.note);
    layout->addWidget(widgets.percentSlider, row, 2);

    widgets.absoluteSpin = new QDoubleSpinBox(this);
    widgets.absoluteSpin->setRange(spec.minValue, spec.maxValue);
    widgets.absoluteSpin->setDecimals(spec.decimals);
    widgets.absoluteSpin->setSingleStep(spec.step);
    widgets.absoluteSpin->setAlignment(Qt::AlignRight);
    widgets.absoluteSpin->setToolTip(spec.note);
    layout->addWidget(widgets.absoluteSpin, row, 3);

    widgets.absoluteCheck = new QCheckBox(tr("直接值"), this);
    widgets.absoluteCheck->setToolTip(tr("勾上后这一行按“直接值”覆盖生效，不再按百分比缩放当前基线。"));
    layout->addWidget(widgets.absoluteCheck, row, 4);

    auto *noteLabel = new QLabel(spec.note, this);
    noteLabel->setWordWrap(true);
    noteLabel->setMinimumWidth(520);
    noteLabel->setToolTip(spec.note);
    layout->addWidget(noteLabel, row, 5);

    connect(widgets.percentSpin,
            qOverload<double>(&QDoubleSpinBox::valueChanged),
            this,
            [this, slider = widgets.percentSlider](double value) {
                const int rounded = qRound(value);
                if (slider->value() != rounded) {
                    QSignalBlocker blocker(slider);
                    slider->setValue(rounded);
                }
                if (!m_loading) {
                    queueApply();
                }
            });

    connect(widgets.percentSlider, &QSlider::valueChanged, this, [this, spin = widgets.percentSpin](int value) {
        if (!qFuzzyCompare(spin->value() + 1.0, static_cast<double>(value) + 1.0)) {
            QSignalBlocker blocker(spin);
            spin->setValue(static_cast<double>(value));
        }
        if (!m_loading) {
            queueApply();
        }
    });

    connect(widgets.absoluteSpin,
            qOverload<double>(&QDoubleSpinBox::valueChanged),
            this,
            [this](double) {
                if (!m_loading) {
                    queueApply();
                }
            });

    connect(widgets.absoluteCheck,
            &QCheckBox::toggled,
            this,
            [this, rowWidgets = widgets](bool) {
                syncRowMode(rowWidgets);
                if (!m_loading) {
                    queueApply();
                }
            });

    syncRowMode(widgets);
    return widgets;
}

void SteerPidTuningDialog::loadProfile(const SteerPidTuningProfile &profile)
{
    const SteerPidTuningProfile sanitized = sanitizeSteerPidTuningProfile(profile);
    m_loading = true;
    for (const ParamRow &row : m_rows) {
        const SteerTuningEntry &entry = sanitized.*(row.spec->field);
        row.percentSpin->setValue(entry.percent);
        row.percentSlider->setValue(qRound(entry.percent));
        row.absoluteSpin->setValue(entry.absoluteValue);
        row.absoluteCheck->setChecked(entry.useAbsoluteValue);
        syncRowMode(row);
    }
    m_loading = false;
}

SteerPidTuningProfile SteerPidTuningDialog::currentProfile() const
{
    SteerPidTuningProfile profile;
    for (const ParamRow &row : m_rows) {
        SteerTuningEntry &entry = profile.*(row.spec->field);
        entry.percent = row.percentSpin ? row.percentSpin->value() : 100.0;
        entry.absoluteValue = row.absoluteSpin ? row.absoluteSpin->value() : entry.absoluteValue;
        entry.useAbsoluteValue = row.absoluteCheck && row.absoluteCheck->isChecked();
    }
    return sanitizeSteerPidTuningProfile(profile);
}

void SteerPidTuningDialog::syncRowMode(const ParamRow &row) const
{
    const bool directEnabled = row.absoluteCheck && row.absoluteCheck->isChecked();
    if (row.absoluteSpin) {
        row.absoluteSpin->setEnabled(directEnabled);
    }
    if (row.percentSpin) {
        row.percentSpin->setEnabled(!directEnabled);
    }
    if (row.percentSlider) {
        row.percentSlider->setEnabled(!directEnabled);
    }
}

void SteerPidTuningDialog::queueApply()
{
    if (m_loading || !m_applyTimer) {
        return;
    }
    m_applyTimer->start();
}

void SteerPidTuningDialog::flushPendingProfile()
{
    if (!m_applyTimer) {
        return;
    }
    if (m_loading) {
        m_applyTimer->stop();
        return;
    }

    m_applyTimer->stop();
    const SteerPidTuningProfile profile = currentProfile();
    Config::getInstance().setSteerPidTuningProfile(profile);
    emit profileChanged(profile);
}

const QVector<SteerPidTuningDialog::ParamSpec> &SteerPidTuningDialog::paramSpecs()
{
    static const QVector<ParamSpec> specs = {
        { QStringLiteral("T_goal（到位时间）"), QObject::tr("目标段总时间预算。减小更快到位，增大更稳但更拖；想先解决“像没力”时优先动它。"),
          &SteerPidTuningProfile::T_goal, 0.04, 0.30, 3, 0.005 },
        { QStringLiteral("rho_path（路径余量）"), QObject::tr("给曲线路径预留的长度余量。弧更明显时通常需要略增，不然容易到点前就开始显得没劲。"),
          &SteerPidTuningProfile::rho_path, 0.50, 2.50, 3, 0.01 },
        { QStringLiteral("ell_stop_ratio（减速比例）"), QObject::tr("终点减速门控相对当前段跨度 ell0 的比例。增大更早收，减小更敢冲。"),
          &SteerPidTuningProfile::ell_stop_ratio, 0.02, 1.00, 3, 0.01 },
        { QStringLiteral("ell_stop_min（最小减速距离）"), QObject::tr("终点减速最小阈值。内部是归一化值，对应手册里的 ell_stop_min(px) 概念。"),
          &SteerPidTuningProfile::ell_stop_min, 0.0, 0.25, 4, 0.001 },
        { QStringLiteral("k_phi（航向误差减速）"), QObject::tr("航向还没对准时，纵向速度预算衰减得有多狠。增大更稳，减小更敢顶着角差往前冲。"),
          &SteerPidTuningProfile::k_phi, 0.0, 8.0, 3, 0.05 },
        { QStringLiteral("s0（低速方向混合）"), QObject::tr("低速时“当前速度方向”和“目标方向”的混合尺度。增大更早朝目标转，减小更容易像小车拉宽弧。"),
          &SteerPidTuningProfile::s0, 0.01, 3.00, 3, 0.01 },
        { QStringLiteral("goal_reset_eps / eps_goal（新目标阈值）"), QObject::tr("目标变化多大时重开新一段 ell0 记忆。内部字段是 goal_reset_eps，对应手册里的 eps_goal。"),
          &SteerPidTuningProfile::goal_reset_eps, 0.001, 0.300, 4, 0.001 },
        { QStringLiteral("ell0_min（最小跨度记忆）"), QObject::tr("即使是很小的 retarget，也至少保留多大的段跨度记忆，避免中段弧度包络直接塌掉。"),
          &SteerPidTuningProfile::ell0_min, 0.005, 1.00, 3, 0.005 },
        { QStringLiteral("Kp_phi（航向 P）"), QObject::tr("航向内环比例。增大后内在朝向更积极地转向期望航向；太大容易显得急。"),
          &SteerPidTuningProfile::Kp_phi, 0.0, 4000.0, 1, 5.0 },
        { QStringLiteral("Kd_phi（航向 D）"), QObject::tr("航向内环阻尼。增大能压住甩头和折线感，过大则会让弯建立得发硬、发闷。"),
          &SteerPidTuningProfile::Kd_phi, 0.0, 400.0, 2, 0.5 },
        { QStringLiteral("Ki_phi（航向 I）"), QObject::tr("航向积分。一般保持很小；只有明显存在持续偏航时再考虑加。"),
          &SteerPidTuningProfile::Ki_phi, 0.0, 200.0, 3, 0.1 },
        { QStringLiteral("leak_Iphi（航向积分泄漏）"), QObject::tr("航向积分遗忘速度。增大表示记忆更短、更不容易长期堆积。"),
          &SteerPidTuningProfile::leak_Iphi, 0.0, 30.0, 3, 0.1 },
        { QStringLiteral("Iphi_max（航向积分上限）"), QObject::tr("航向积分夹限。过大容易让历史残留太久，过小则积分几乎不起作用。"),
          &SteerPidTuningProfile::Iphi_max, 0.01, 2.00, 3, 0.01 },
        { QStringLiteral("beta_max（最大 inward 偏角）"), QObject::tr("这版最直接的“曲线感”旋钮。增大更弯，减小更直。"),
          &SteerPidTuningProfile::beta_max, 0.0, 1.50, 3, 0.01 },
        { QStringLiteral("nu_curve（角差 shaping）"), QObject::tr("sin^nu(|Δθ|/2) 的指数。减小会让中等角差时也更早长出弧度。"),
          &SteerPidTuningProfile::nu_curve, 1.00, 2.00, 2, 0.01 },
        { QStringLiteral("g0_arc（弧度底座）"), QObject::tr("弧度包络底座。增大后起点和终点附近也会保留更多 inward 偏置。"),
          &SteerPidTuningProfile::g0_arc, 0.0, 0.95, 3, 0.01 },
        { QStringLiteral("T_beta（偏角时间常数）"), QObject::tr("beta 建立速度。减小会更早弯进去，增大则弧度起得更慢。"),
          &SteerPidTuningProfile::T_beta, 0.001, 0.200, 4, 0.001 },
        { QStringLiteral("T_sigma（inward 侧向记忆）"), QObject::tr("inward 侧记忆切换速度。减小会更快重新判定弯向，增大则更稳、更不乱跳边。"),
          &SteerPidTuningProfile::T_sigma, 0.001, 0.200, 4, 0.001 },
        { QStringLiteral("Kp_t（切向 P）"), QObject::tr("平移环切向位置项。增大推进更主动，过大则近目标时容易显得躁。"),
          &SteerPidTuningProfile::Kp_t, 0.0, 1500.0, 1, 2.0 },
        { QStringLiteral("Kd_t（切向 D / 速度跟随）"), QObject::tr("切向速度跟随主旋钮。想让推进更硬、更像 100ms 到位，通常先看它。"),
          &SteerPidTuningProfile::Kd_t, 0.0, 300.0, 2, 0.5 },
        { QStringLiteral("Ki_t（切向 I）"), QObject::tr("切向积分。通常保持很小，只有明显长期欠推时再加。"),
          &SteerPidTuningProfile::Ki_t, 0.0, 200.0, 3, 0.1 },
        { QStringLiteral("Kp_n（法向 P）"), QObject::tr("法向位置修正力度。增大后更愿意贴住当前航向坐标系纠偏；过大可能把弧又硬拉直。"),
          &SteerPidTuningProfile::Kp_n, 0.0, 1500.0, 1, 2.0 },
        { QStringLiteral("Kd_n（法向 D）"), QObject::tr("法向阻尼。增大可压横向抽动，减小会更放、更容易长出弧。"),
          &SteerPidTuningProfile::Kd_n, 0.0, 300.0, 2, 0.5 },
        { QStringLiteral("Ki_n（法向 I）"), QObject::tr("法向积分。一般保持接近 0，除非存在长期偏一边的稳态误差。"),
          &SteerPidTuningProfile::Ki_n, 0.0, 200.0, 3, 0.1 },
        { QStringLiteral("leak_It（切向积分泄漏）"), QObject::tr("切向积分遗忘速度。增大代表更短记忆。"),
          &SteerPidTuningProfile::leak_It, 0.0, 30.0, 3, 0.1 },
        { QStringLiteral("leak_In（法向积分泄漏）"), QObject::tr("法向积分遗忘速度。增大代表更短记忆。"),
          &SteerPidTuningProfile::leak_In, 0.0, 30.0, 3, 0.1 },
        { QStringLiteral("It_max（切向积分上限）"), QObject::tr("切向积分夹限。"),
          &SteerPidTuningProfile::It_max, 0.01, 2.00, 3, 0.01 },
        { QStringLiteral("In_max（法向积分上限）"), QObject::tr("法向积分夹限。"),
          &SteerPidTuningProfile::In_max, 0.01, 2.00, 3, 0.01 },

        { QStringLiteral("goal_snap_dist（收口距离）"), QObject::tr("接近目标时触发吸附收口的距离阈值。增大更容易干净到点，但太大像被吸过去。"),
          &SteerPidTuningProfile::goal_snap_dist, 0.0, 0.10, 4, 0.001 },
        { QStringLiteral("goal_snap_speed（收口速度）"), QObject::tr("接近目标时触发吸附收口的速度阈值。增大更容易提前收住。"),
          &SteerPidTuningProfile::goal_snap_speed, 0.01, 1.00, 3, 0.01 },
        { QStringLiteral("v_clip（整体限速）"), QObject::tr("外层速度壳限幅。通常不用先动；如果末端总是冲或大角转向太躁，可以稍微收一点。"),
          &SteerPidTuningProfile::v_clip, 1.0, 40.0, 2, 0.1 },

        { QStringLiteral("T_Lf（快负载时间常数）"), QObject::tr("快负载 Lf 的建立速度。减小更跟手，增大更肉。"),
          &SteerPidTuningProfile::T_Lf, 0.001, 0.300, 4, 0.001 },
        { QStringLiteral("T_Ls（慢负载时间常数）"), QObject::tr("慢负载 Ls 的建立速度。增大后会更有慢记忆、压实感。"),
          &SteerPidTuningProfile::T_Ls, 0.010, 1.000, 4, 0.005 },
        { QStringLiteral("l_v（速度进负载）"), QObject::tr("速度对快负载的贡献。动得越快越容易抬 pressure。"),
          &SteerPidTuningProfile::l_v, 0.0, 5.0, 3, 0.05 },
        { QStringLiteral("l_a（加速度进负载）"), QObject::tr("加速度对快负载的贡献。急转急停时更容易有压实感。"),
          &SteerPidTuningProfile::l_a, 0.0, 1.0, 3, 0.01 },
        { QStringLiteral("n_b（基础压紧）"), QObject::tr("法向压紧底座。整体 pressure 发虚时先看它。"),
          &SteerPidTuningProfile::n_b, 0.0, 1.5, 3, 0.01 },
        { QStringLiteral("n_min（最小压紧）"), QObject::tr("法向压紧下限。防止某些情况下 pressure 过低。"),
          &SteerPidTuningProfile::n_min, 0.0, 1.5, 3, 0.01 },
        { QStringLiteral("n_max（最大压紧）"), QObject::tr("法向压紧上限。太低会封顶发闷，太高则可能偏重。"),
          &SteerPidTuningProfile::n_max, 0.1, 3.0, 3, 0.01 },
        { QStringLiteral("c_r（半径进压紧）"), QObject::tr("半径越大，压紧增加多少。虽然内部是归一化半径，不是手册里的 px，但调感方向一致。"),
          &SteerPidTuningProfile::c_r, 0.0, 2.5, 3, 0.01 },
        { QStringLiteral("c_f（快负载进压紧）"), QObject::tr("快负载对压紧的贡献。急动时更容易有“压下去”的生命感。"),
          &SteerPidTuningProfile::c_f, 0.0, 2.0, 3, 0.01 },
        { QStringLiteral("c_s（慢负载进压紧）"), QObject::tr("慢负载对压紧的贡献。增大更容易有持续压实感。"),
          &SteerPidTuningProfile::c_s, 0.0, 2.0, 3, 0.01 },
        { QStringLiteral("T_n（压紧时间常数）"), QObject::tr("法向压紧 latent 的跟手速度。pressure 跳就加它，pressure 肉就减它。"),
          &SteerPidTuningProfile::T_n, 0.005, 0.150, 4, 0.001 },
        { QStringLiteral("A0（基础面积）"), QObject::tr("有效接触面积底座。"),
          &SteerPidTuningProfile::A0, 0.001, 0.300, 4, 0.001 },
        { QStringLiteral("A_min（最小面积）"), QObject::tr("有效接触面积下限。防止 major/minor 太小。"),
          &SteerPidTuningProfile::A_min, 0.001, 0.200, 4, 0.001 },
        { QStringLiteral("A_max（最大面积）"), QObject::tr("有效接触面积上限。太低会早早顶满，太高则可能显得接触过大。"),
          &SteerPidTuningProfile::A_max, 0.010, 0.400, 4, 0.001 },
        { QStringLiteral("a_n（压紧进面积）"), QObject::tr("压得更紧时面积增长多少。"),
          &SteerPidTuningProfile::a_n, 0.0, 1.0, 3, 0.01 },
        { QStringLiteral("a_s（慢负载进面积）"), QObject::tr("慢负载对面积的额外贡献。"),
          &SteerPidTuningProfile::a_s, 0.0, 1.0, 3, 0.01 },
        { QStringLiteral("T_A（面积时间常数）"), QObject::tr("有效面积建立速度。增大更黏、更慢记忆，减小更利落。"),
          &SteerPidTuningProfile::T_A, 0.005, 0.300, 4, 0.001 },

        { QStringLiteral("T_xi（剪切时间常数）"), QObject::tr("剪切应变 xi 的记忆时间。增大更拖拽，减小更清脆。"),
          &SteerPidTuningProfile::T_xi, 0.005, 0.300, 4, 0.001 },
        { QStringLiteral("rho_min（最小保留附着）"), QObject::tr("xi 更新里保留旧剪切的最低 stick 权重。增大更不容易一下子塌。"),
          &SteerPidTuningProfile::rho_min, 0.0, 1.0, 3, 0.01 },
        { QStringLiteral("c_xi（速度进剪切）"), QObject::tr("速度积累成剪切的强度。内部是归一化速度单位；调大就是更容易出现被拖着走的感觉。"),
          &SteerPidTuningProfile::c_xi, 0.0, 5.0, 3, 0.05 },
        { QStringLiteral("xi0（基础 stick 容量）"), QObject::tr("基础不滑阈值。增大更难滑。"),
          &SteerPidTuningProfile::xi0, 0.01, 0.50, 3, 0.01 },
        { QStringLiteral("xi_n（压紧加成）"), QObject::tr("压得更紧时额外增加多少 stick 容量。"),
          &SteerPidTuningProfile::xi_n, 0.0, 0.60, 3, 0.01 },
        { QStringLiteral("xi_A（面积加成）"), QObject::tr("面积更大时额外增加多少 stick 容量。"),
          &SteerPidTuningProfile::xi_A, 0.0, 0.60, 3, 0.01 },
        { QStringLiteral("T_rho（stick 比例时间常数）"), QObject::tr("rho 变化速度。增大更稳，减小更敏感。"),
          &SteerPidTuningProfile::T_rho, 0.005, 0.300, 4, 0.001 },
        { QStringLiteral("chi0（基础椭圆率）"), QObject::tr("基础形变底座。"),
          &SteerPidTuningProfile::chi0, 0.0, 0.40, 3, 0.01 },
        { QStringLiteral("c_chi（剪切进形变）"), QObject::tr("剪切越大，major/minor 拉长得越明显。想要“不那么圆”优先加它。"),
          &SteerPidTuningProfile::c_chi, 0.0, 2.0, 3, 0.02 },
        { QStringLiteral("c_arc（弧度进形变）"), QObject::tr("把中段弧度包络 g_arc 额外耦合进形变。增大后弯得明显时接触也更有姿态味。"),
          &SteerPidTuningProfile::c_arc, 0.0, 1.5, 3, 0.01 },
        { QStringLiteral("chi_max（最大椭圆率）"), QObject::tr("形变上限。"),
          &SteerPidTuningProfile::chi_max, 0.0, 1.5, 3, 0.01 },
        { QStringLiteral("T_chi（形变时间常数）"), QObject::tr("形变变化速度。减小更跟手，增大更圆润、更拖。"),
          &SteerPidTuningProfile::T_chi, 0.005, 0.200, 4, 0.001 },
        { QStringLiteral("eta0（朝向切换阈值）"), QObject::tr("orientation 从姿态方向切向剪切方向的起始阈值。减小会更早受剪切主导。"),
          &SteerPidTuningProfile::eta0, 0.0, 1.0, 3, 0.01 },
        { QStringLiteral("eta_w（朝向混合宽度）"), QObject::tr("姿态 / 剪切朝向混合带宽。增大更稳，减小更利落但更容易抖。"),
          &SteerPidTuningProfile::eta_w, 0.01, 1.0, 3, 0.01 },
        { QStringLiteral("xi_dir（剪切主导门槛）"), QObject::tr("xi 多大时才允许剪切方向真正接管 orientation。减小更早跟剪切，增大更保守。"),
          &SteerPidTuningProfile::xi_dir, 0.0, 0.20, 3, 0.005 },
        { QStringLiteral("delta0（基础朝向偏置）"), QObject::tr("姿态方向的固定偏置。一般不常动。"),
          &SteerPidTuningProfile::delta0, -3.141592653589793, 3.141592653589793, 3, 0.01 },
        { QStringLiteral("T_psi（朝向时间常数）"), QObject::tr("orientation 跟手速度。减小更灵，增大更稳。"),
          &SteerPidTuningProfile::T_psi, 0.005, 0.200, 4, 0.001 },

        { QStringLiteral("p0（pressure 底座）"), QObject::tr("pressure 读出偏置。整体偏低或偏高时先看它。"),
          &SteerPidTuningProfile::p0, -6.0, 6.0, 3, 0.05 },
        { QStringLiteral("p_n（pressure 对压紧）"), QObject::tr("pressure 对法向压紧 n 的灵敏度。"),
          &SteerPidTuningProfile::p_n, 0.0, 8.0, 3, 0.05 },
        { QStringLiteral("p_f（pressure 对快负载）"), QObject::tr("pressure 对快负载 Lf 的灵敏度。急动时更容易跳出生命感。"),
          &SteerPidTuningProfile::p_f, 0.0, 3.0, 3, 0.05 },
        { QStringLiteral("p_a（pressure 对面积）"), QObject::tr("pressure 对面积 A 的灵敏度。"),
          &SteerPidTuningProfile::p_a, 0.0, 3.0, 3, 0.05 },
        { QStringLiteral("area_scale_ratio / sA（接触尺寸缩放）"), QObject::tr("把 latent 面积读成 major/minor 像素大小的缩放。当前运行时会编译成 sA = area_scale_ratio * R_js_px。"),
          &SteerPidTuningProfile::area_scale_ratio, 0.20, 2.0, 3, 0.02 },
    };

    return specs;
}
