#ifndef INPUTCONVERTGAME_H
#define INPUTCONVERTGAME_H

#include <QPointF>
#include <QQueue>
#include <QHash>
#include <QString>
#include "inputconvertnormal.h"
#include "keymap.h"
#include "tapmodel.h"
#include "touchruntime.h"
#include "steerpidtuning.h"
#include "QtScrcpyCoreDef.h"
#define MULTI_TOUCH_MAX_NUM 10

struct SteerHumanStyle
{
    qreal anchorRadialPx = 0.0;
    qreal anchorTangentialPx = 0.0;
    qreal engageMidRatio = 0.66;
    qreal engageFinalRatio = 0.92;
    qreal seatPressureGain = 1.0;
    qreal turnThresholdRad = 0.52;
    qreal turnLagPx = 0.0;
    qreal turnCatchupRatio = 0.93;
    qreal holdPressureBias = 0.0;
    qreal reachBiasX = 0.0;
    qreal reachBiasY = 0.0;
    qreal diagonalReachBias = 0.0;
    qreal thumbRollBias = 1.0;
    qreal turnAggression = 1.0;
    qreal padSoftness = 1.0;
    qreal mountAngleRad = 0.0;
    qreal mountOffsetPx = 0.0;
    qreal rollPreference = 1.0;
    qreal reachEllipseX = 1.0;
    qreal reachEllipseY = 1.0;
    qreal releaseCrispness = 1.0;
    qreal creepPx = 0.18;
    quint32 loadRiseUs = 9000;
    quint32 loadDecayUs = 24000;
    quint32 turnDecayUs = 14000;
};

struct SteerPolarGoal
{
    qreal thetaTarget = 0.0;
    qreal radiusTargetPx = 0.0;
    qreal thetaBias = 0.0;
    qreal radiusBiasPx = 0.0;
};

struct SteerPolarTransient
{
    int kind = 0;
    bool active = false;
    quint64 startUs = 0;
    quint32 durationUs = 0;
    qreal theta0 = 0.0;
    qreal theta1 = 0.0;
    qreal r0Px = 0.0;
    qreal r1Px = 0.0;
    qreal rDipPx = 0.0;
    qreal thetaGamma = 1.0;
    qreal rGamma = 1.0;
    qreal seatGain = 0.0;
};

struct SteerEvalState
{
    qreal theta = 0.0;
    qreal rPx = 0.0;
    qreal omega = 0.0;
    qreal vrPx = 0.0;
    qreal seatPulse = 0.0;
    qreal regripPulse = 0.0;
    qreal turnEnergy = 0.0;
    qreal tension = 0.0;
};

struct SteerSegmentCtx
{
    QPointF p_goal;
    qreal r_goal = 0.0;
    qreal Theta_goal = 0.0;
    bool active = false;
};

struct SteerContinuousState
{
    QPointF p;
    QPointF v;
    QPointF I;
    QPointF xi;
    QPointF p_goal_prev;
    qreal phi_mem = 0.0;
    qreal phi_rate = 0.0;
    qreal I_phi = 0.0;
    qreal sigma = 1.0;
    qreal beta = 0.0;
    qreal ell0 = 0.05;
    qreal Lf = 0.0;
    qreal Ls = 0.0;
    qreal n = 0.20;
    qreal A = 0.035;
    qreal rho = 1.0;
    qreal chi = 0.04;
    qreal psi = 0.0;
    qreal theta = 0.0;
    qreal r = 0.0;
    qreal omega = 0.0;
    qreal v_r = 0.0;
    bool goal_arrived = false;
    qreal goal_arrived_age = 0.0;
    quint32 settle_noise_index = 0;
    qreal settle_pos_x = 0.0;
    qreal settle_pos_y = 0.0;
    qreal settle_Lf_base = 0.0;
    qreal settle_Ls_base = 0.0;
    qreal settle_n_base = 0.20;
    qreal settle_A_base = 0.035;
    qreal settle_xi_base_x = 0.0;
    qreal settle_xi_base_y = 0.0;
    qreal settle_rho_base = 1.0;
    qreal settle_chi_base = 0.04;
    qreal settle_psi_base = 0.0;
    qreal settle_Lf_delta = 0.0;
    qreal settle_Ls_delta = 0.0;
    qreal settle_n_delta = 0.0;
    qreal settle_A_delta = 0.0;
    qreal settle_xi_delta_x = 0.0;
    qreal settle_xi_delta_y = 0.0;
    qreal settle_rho_delta = 0.0;
    qreal settle_chi_delta = 0.0;
    qreal settle_psi_delta = 0.0;
};

struct SteerContinuousParams
{
    qreal h_nom = 1.0 / 336.0;
    qreal h_min = 1.0 / 480.0;
    qreal h_max = 1.0 / 288.0;

    qreal r_max = 1.00;
    qreal r_safe_hi = 0.94;
    qreal r_ui_lo = 0.0;
    qreal r_ui_hi = 1.00;

    qreal eps_h = 1e-4;
    qreal eps_d = 1e-4;
    qreal eps_r = 1e-4;
    qreal eps_v = 1e-4;
    qreal eps_m = 1e-4;
    qreal eps_ell = 1e-4;

    qreal T_goal = 0.10;
    qreal rho_path = 1.18;
    qreal ell_stop_ratio = 0.16;
    qreal ell_stop_min = 0.012;
    qreal k_phi = 1.8;
    qreal goal_reset_eps = 0.020;
    qreal ell0_min = 0.05;
    qreal s0 = 0.22;

    qreal Kp_phi = 900.0;
    qreal Kd_phi = 48.0;
    qreal Ki_phi = 0.0;
    qreal leak_Iphi = 6.0;
    qreal Iphi_max = 0.20;

    qreal beta_max = 0.50;
    qreal nu_curve = 1.00;
    qreal g0_arc = 0.22;
    qreal T_beta = 0.012;
    qreal T_sigma = 0.020;

    qreal Kp_t = 220.0;
    qreal Kd_t = 34.0;
    qreal Ki_t = 0.0;
    qreal Kp_n = 140.0;
    qreal Kd_n = 22.0;
    qreal Ki_n = 0.0;
    qreal leak_It = 6.0;
    qreal leak_In = 6.0;
    qreal It_max = 0.20;
    qreal In_max = 0.20;

    qreal goal_snap_dist = 0.015;
    qreal goal_snap_speed = 0.10;
    qreal v_clip = 12.0;
    qreal settle_pos_tau = 0.150;
    qreal settle_pos_std = 0.0016;
    qreal settle_pos_clip = 0.0045;
    qreal settle_v_tau = 0.120;
    qreal settle_v_clip = 0.35;
    qreal settle_Lf_tau = 0.120;
    qreal settle_Lf_std = 0.0030;
    qreal settle_Ls_tau = 0.150;
    qreal settle_Ls_std = 0.0020;
    qreal settle_n_tau = 0.120;
    qreal settle_n_std = 0.0020;
    qreal settle_A_tau = 0.150;
    qreal settle_A_rel_std = 0.0050;
    qreal settle_xi_tau = 0.120;
    qreal settle_xi_std = 0.0012;
    qreal settle_rho_tau = 0.170;
    qreal settle_rho_std = 0.0025;
    qreal settle_chi_tau = 0.160;
    qreal settle_chi_std = 0.0030;
    qreal settle_psi_tau = 0.180;
    qreal settle_psi_std = 0.0050;

    qreal T_Lf = 0.030;
    qreal T_Ls = 0.220;
    qreal l_v = 1.00;
    qreal l_a = 0.08;

    qreal n_b = 0.20;
    qreal n_min = 0.08;
    qreal n_max = 1.20;
    qreal c_r = 0.55;
    qreal c_f = 0.35;
    qreal c_s = 0.18;
    qreal T_n = 0.020;

    qreal A0 = 0.035;
    qreal A_min = 0.010;
    qreal A_max = 0.120;
    qreal a_n = 0.10;
    qreal a_s = 0.020;
    qreal T_A = 0.045;

    qreal T_xi = 0.045;
    qreal rho_min = 0.15;
    qreal c_xi = 1.20;

    qreal xi0 = 0.06;
    qreal xi_n = 0.10;
    qreal xi_A = 0.10;
    qreal eps_xi = 1e-4;
    qreal T_rho = 0.060;

    qreal chi0 = 0.04;
    qreal c_chi = 0.40;
    qreal c_arc = 0.20;
    qreal chi_max = 0.60;
    qreal T_chi = 0.040;
    qreal n_eps = 0.05;

    qreal eta0 = 0.16;
    qreal eta_w = 0.10;
    qreal xi_dir = 0.01;
    qreal delta0 = 0.0;
    qreal T_psi = 0.055;

    qreal p0 = 0.10;
    qreal p_n = 0.65;
    qreal p_f = 0.18;
    qreal p_a = 0.10;
    qreal area_scale_ratio = 0.80;
    qreal R_js_px = 1.0;
    qreal sA = 1.0;
    qreal area_readout_ref = 0.035;
    qreal area_readout_exp = 0.92;
};

struct FreeLookContinuousState
{
    QPointF vHat;
    QPointF xi;
    qreal phi = 0.0;
    qreal conf = 0.0;
    qreal Lf = 0.0;
    qreal Ls = 0.0;
    qreal n = 0.20;
    qreal area = 0.035;
    qreal rho = 1.0;
    qreal chi = 0.04;
    qreal psi = 0.0;
};

struct FreeLookContinuousParams
{
    qreal h_nom = 1.0 / 336.0;
    qreal h_min = 1.0 / 480.0;
    qreal h_max = 1.0 / 288.0;

    qreal eps_h = 1e-4;
    qreal eps_d = 1e-4;
    qreal T_v = 0.014;
    qreal v_off = 0.015;
    qreal v_on = 0.060;
    qreal v_dir = 0.020;
    qreal T_conf = 0.035;
    qreal T_phi = 0.060;

    qreal lambda_j = 0.12;
    qreal T_Lf = 0.030;
    qreal T_Ls = 0.250;

    qreal n_b = 0.20;
    qreal n_min = 0.08;
    qreal n_max = 1.20;
    qreal c_f = 0.45;
    qreal c_s = 0.25;
    qreal c_r = 0.00;
    qreal T_n = 0.020;

    qreal A0 = 0.035;
    qreal A_min = 0.010;
    qreal A_max = 0.120;
    qreal a_n = 0.10;
    qreal a_s = 0.020;
    qreal T_A = 0.045;

    qreal T_xi = 0.045;
    qreal rho_min = 0.15;
    qreal c_xi = 1.20;
    qreal xi0 = 0.06;
    qreal xi_n = 0.10;
    qreal xi_A = 0.10;
    qreal eps_xi = 1e-4;
    qreal T_rho = 0.060;

    qreal chi0 = 0.04;
    qreal c_chi = 0.40;
    qreal chi_max = 0.60;
    qreal T_chi = 0.040;
    qreal n_eps = 0.05;
    qreal eta0 = 0.16;
    qreal eta_w = 0.10;
    qreal xi_dir = 0.01;
    qreal delta0 = 0.0;
    qreal T_psi = 0.055;

    qreal p0 = 0.10;
    qreal p_n = 0.65;
    qreal p_f = 0.18;
    qreal p_a = 0.10;

    qreal area_scale_ratio = 0.80;
    qreal sA = 1.0;

    qreal restart_center_gap_s = 1.0;
    qreal max_touch_life_s = 30.0;
    qreal immediate_tick_fraction = 0.28;
    qreal T_pos = 0.0032;
    qreal pos_snap_ratio = 0.28;
    qreal low_delta_tau_gain = 1.20;
    qreal low_delta_range_scale = 1.80;
    qreal low_delta_snap_ratio = 0.08;
    qreal settle_speed_thr = 0.012;
    qreal settle_conf_thr = 0.08;
    qreal settle_load_thr = 0.016;
    qreal settle_xi_thr = 0.008;
    qreal settle_n_thr = 0.015;
    qreal settle_area_thr = 0.004;

    qreal handoff_velocity_keep = 0.18;
    qreal handoff_conf_keep = 0.55;
    qreal handoff_load_keep = 0.82;
    qreal handoff_xi_keep = 0.45;
    qreal handoff_n_keep = 0.90;
    qreal handoff_area_keep = 0.92;
    qreal handoff_rho_keep = 0.80;
    qreal handoff_chi_keep = 0.88;
};

class InputConvertGame : public InputConvertNormal
{
    Q_OBJECT
public:
    InputConvertGame(Controller *controller);
    virtual ~InputConvertGame();

    using InputConvertNormal::mouseEvent;
    using InputConvertNormal::wheelEvent;
    using InputConvertNormal::keyEvent;

    virtual void mouseEvent(const qsc::MouseInputSnapshot &from, const qsc::ControlSemanticsContext &context);
    virtual void mouseRawRelativeEvent(const QPointF &delta, const qsc::ControlSemanticsContext &context);
    virtual void wheelEvent(const qsc::WheelInputSnapshot &from, const qsc::ControlSemanticsContext &context);
    virtual void keyEvent(const qsc::KeyInputSnapshot &from, const qsc::ControlSemanticsContext &context);
    virtual bool isCurrentCustomKeymap();

    void loadKeyMap(const QString &json);
    void setSteerPidTuningProfile(const SteerPidTuningProfile &profile);
    qsc::AiAimTouchConfig aiAimTouchConfig() const;
    void setAiAimTouchActive(bool active,
                             quint64 sessionId = 0,
                             const qsc::ControlSemanticsContext &context = qsc::ControlSemanticsContext());
    void setAiAimCoexistWithManualView(bool coexist);
    void postAiViewControlDelta(const QPointF &deltaNorm,
                                const qsc::ControlSemanticsContext &context,
                                quint64 sessionId = 0);
    void setCustomKeymapActive(bool active);
    void releaseAllTouchesForReset();

protected:
    
    void updateContext(const qsc::ControlSemanticsContext &context);
    void updateSize(const QSize &frameSize, const QSize &showSize);
    void sendTouchDownEvent(int id, QPointF pos, float pressure = 1.0f, const KeyMap::TouchProfile *profile = nullptr);
    void sendTouchMoveEvent(int id, QPointF pos, float pressure = 0.0f, const KeyMap::TouchProfile *profile = nullptr);
    void sendTouchUpEvent(int id, QPointF pos, float pressure = 0.0f, const KeyMap::TouchProfile *profile = nullptr);
    void sendTouchEvent(int id, QPointF pos, AndroidMotioneventAction action, float pressure = -1.0f,
                        const KeyMap::TouchProfile *profile = nullptr);
    void sendTouchMoveEventWithConfig(int id, QPointF pos, float pressure,
                                      const KeyMap::TouchProfile *profile,
                                      const TouchRuntime::SampleConfig *sampleConfig);
    void sendTouchEventWithConfig(int id, QPointF pos, AndroidMotioneventAction action, float pressure,
                                  const KeyMap::TouchProfile *profile,
                                  const TouchRuntime::SampleConfig *sampleConfig);
    void sendKeyEvent(AndroidKeyeventAction action, AndroidKeycode keyCode);
    QPointF calcFrameAbsolutePos(QPointF relativePos);
    QPointF calcScreenAbsolutePos(QPointF relativePos);

    // multi touch id
    int attachTouchID(int key);
    void detachTouchID(int key);
    int getTouchID(int key) const;

    // steer wheel
    void processSteerWheel(const KeyMap::KeyMapNode &node, const qsc::KeyInputSnapshot *from);

    // click
    void processKeyClick(const QPointF &clickPos, bool clickTwice, bool switchMap, const qsc::KeyInputSnapshot *from,
                         const KeyMap::DelayClickNode::TouchTapParams &touch);
    void startPressuredTapGesture(qint64 stateKey, int touchKey, const QPointF &clickPos,
                                  const KeyMap::DelayClickNode::TouchTapParams &touch);
    void stopPressuredTapGesture(qint64 stateKey, int touchKey, const QPointF &clickPos,
                                 const KeyMap::DelayClickNode::TouchTapParams &touch);
    //presure
    void startKeyClickPressureEnvelope(qint64 sourceKey, int touchId, const QPointF &pos,
                                       const KeyMap::DelayClickNode::TouchTapParams &touch,
                                       const TouchRuntime::SampleConfig &sampleConfig,
                                       bool includeFallPhase = false);
    void stopKeyClickPressureEnvelope(qint64 sourceKey);
    // click mutil
    void processKeyClickMulti(const KeyMap::DelayClickNode *nodes, const int count,
                              const KeyMap::DelayClickNode::TouchTapParams &sharedTouch, const qsc::KeyInputSnapshot *from);
    void processClickMultiNodes(const KeyMap::DelayClickNode *nodes, int count,
                                const KeyMap::DelayClickNode::TouchTapParams &sharedTouch,
                                QEvent::Type triggerType, int sourceKey,
                                bool applyOrdinalDecay = false);
    bool processWheelClickSequence(const qsc::WheelInputSnapshot *from);
    bool triggerWheelClickSequenceAction(int action);
    void resetWheelClickSequenceState();

    // drag
    void processKeyDrag(const QPointF &startPos, QPointF endPos, quint32 startDelay, float dragSpeed,
                        const KeyMap::TouchDragParams &touch, const qsc::KeyInputSnapshot *from);

    // android key
    void processAndroidKey(AndroidKeycode androidKey, const qsc::KeyInputSnapshot *from);

    // mouse
    bool processMouseClick(const qsc::MouseInputSnapshot *from);
    bool processMouseMove(const qsc::MouseInputSnapshot *from);
    bool processMouseMoveDelta(const QPointF &distanceRaw, quint64 currentUs = 0);
    bool enqueueMouseMoveDeltaNorm(const QPointF &delta, quint64 currentUs = 0);
    void moveCursorTo(const qsc::MouseInputSnapshot *from, const QPoint &localPosPixel);
    void resetMouseMoveInputBoundary(quint64 currentUs = 0,
                                     bool clearPendingDelta = true,
                                     int rawPacketDropCount = 0);
    void mouseMoveStartTouchAt(const QPointF &startPos, bool preserveFreeLookLatents = false);
    void mouseMoveStopTouch(bool preserveFreeLookState = false, bool detachSlot = true);
    void mouseMoveHandoffTouch(const QPointF &releasePos, const QPointF &nextPos);
    void mouseMoveRestartFreshSessionAt(const QPointF &startPos, quint64 currentUs = 0,
                                        bool preserveFreeLookLatents = false);
    void releaseManualMouseCapture(bool temporaryRelease, const char *reason);
    void restoreManualMouseCapture(const char *reason);
    void startMouseMoveTimer();
    void stopMouseMoveTimer();
    void startFreeLookContinuousTimer();
    void stopFreeLookContinuousTimer();
    void resetFreeLookContinuousState();
    const KeyMap::TouchDragParams *aiAimFreeLookTouch() const;
    QPointF aiAimFreeLookOrigin() const;
    bool startIndependentAiAimTouch();
    bool restartIndependentAiAimTouch();
    bool stopIndependentAiAimTouch(bool detachSlot = true);
    bool postIndependentAiAimViewDelta(const QPointF &deltaNorm);
    void resetIndependentAiAimTouchState();
    bool sendIndependentAiAimTouchEvent(const QPointF &pos,
                                        AndroidMotioneventAction action,
                                        float pressure,
                                        const KeyMap::TouchDragParams &touch,
                                        const TouchRuntime::SampleConfig &sampleConfig);

    bool switchGameMap();
    bool checkCursorPos(const qsc::MouseInputSnapshot *from);
    bool isMouseMoveInputQuarantined(quint64 currentUs) const;
    bool hasRecentRawMouseMoveInput(quint64 currentUs) const;
    void hideMouseCursor(bool hide);

    void buildStrokeQueue(const QPointF& start, const QPointF& end,
                         const double& distanceStep, const double& posStepconst,
                         quint32 lowestTimer, quint32 highestTimer,
                         const KeyMap::TouchDragParams &touch,
                         const TouchRuntime::SampleConfig &touchConfig,
                         QQueue<QPointF>& queuePos, QQueue<quint32>& queueTimer, QQueue<float> &queuePressure,
                         bool append = false);

protected:
    void timerEvent(QTimerEvent *event);

private slots:
    void onSteerWheelTimer();
    void onSteerWheelReleaseTimer();
    void onDragTimer();
    void onFreeLookTimer();
    void onSinglePointTimer();

private:
    int tapDurationMs(const KeyMap::DelayClickNode::TouchTapParams &touch, bool includeFallPhase) const;
    int tapRecoveryMs(const KeyMap::DelayClickNode::TouchTapParams &touch) const;
    qint64 nextTouchPointerToken();
    quint64 touchPointerIdForSlot(int id) const;
    qint64 nextSyntheticTapStateId();
    int nextSyntheticTapTouchKey();
    void processClickTwiceCompat(const QPointF &clickPos,
                                 const KeyMap::DelayClickNode::TouchTapParams &touch,
                                 QEvent::Type triggerType,
                                 int sourceKey);
    qint64 mouseButtonTapStateKey(Qt::MouseButton button) const;
    void detachTouchIDBySlot(int id);
    void cancelAllTouchesForRecovery();
    void clearSteerWheelQueues();
    void stopSteerWheelReleaseTimer();
    void scheduleSteerWheelRelease();
    void releaseSteerWheelTouch();
    void resetSteerWheelState(bool resetPressedState = false);
    void refreshSteerContinuousParams(const KeyMap::KeyMapNode &node,
                                      const TouchRuntime::SampleConfig &touchConfig,
                                      const QSize &steerBasisSize);
    void primeSteerContinuousKernel(const QPointF &centerPos,
                                    const QPointF &initialPos,
                                    const QSize &steerBasisSize);
    void syncSteerTouchPoseFromContinuousState(const QSize &steerBasisSize);
    void retargetSteerContinuousKernel(qreal targetRadiusPx,
                                       qreal targetAngle,
                                       const QSize &steerBasisSize,
                                       bool newTouch);
    bool isSteerTouchSlot(int id) const;
    bool isMouseMoveTouchSlot(int id) const;
    bool isDirectSpatialTransportConfig(const TouchRuntime::SampleConfig &config) const;
    int activeTouchContactCount() const;
    QString touchOwnerForSlot(int id, const TouchRuntime::SampleConfig &config) const;
    void recordTouchLifecycleProbe(const QString &owner,
                                   quint64 pointerId,
                                   AndroidMotioneventAction action,
                                   int slot,
                                   const QPointF &normPos,
                                   const QPoint &absolutePos,
                                   int activeCount,
                                   const QString &reason = QString()) const;
    TouchRuntime::SampleConfig buildMouseMoveDirectConfig(const KeyMap::TouchDragParams &touch,
                                                          TouchRuntime::GestureKind gestureKind) const;
    enum class MouseMoveOwnerKind {
        None = 0,
        FreeLook,
        AnchoredLook,
        AiAim,
    };
    void armFreeLookLatentHandoff(quint64 currentUs = 0);
    bool takeFreeLookLatentHandoff(MouseMoveOwnerKind ownerKind, quint64 currentUs = 0);
    void clearFreeLookLatentHandoff();
    quint64 effectiveFreeLookIdleStartUs(quint64 currentUs) const;
    static bool isViewMouseMoveOwner(MouseMoveOwnerKind ownerKind);
    MouseMoveOwnerKind manualMouseMoveOwnerKind() const;
    MouseMoveOwnerKind activeMouseMoveOwnerKind() const;
    TouchRuntime::GestureKind activeMouseMoveGestureKind() const;
    const KeyMap::TouchDragParams *activeMouseMoveTouch() const;
    QPointF activeMouseMoveOrigin() const;
    qreal currentSteerCombatFactor(quint64 currentUs);
    qreal updateSteerLoadLevel(quint64 currentUs, qreal tension);
    QPointF currentSteerHoldCreep(quint64 currentUs, qreal tension, const QSize &basisSize);
    TouchRuntime::SampleRequest buildSteerTouchSampleRequest(const TouchRuntime::SampleConfig &config,
                                                             const TouchRuntime::SlotState &slotState,
                                                             const QPoint &absolutePos,
                                                             float pressure,
                                                             AndroidMotioneventAction action,
                                                             quint64 currentUs);
    TouchRuntime::SampleRequest buildFreeLookTouchSampleRequest(const TouchRuntime::SampleConfig &config,
                                                                float pressure,
                                                                AndroidMotioneventAction action,
                                                                quint64 currentUs);
    void scheduleAutoTapGesture(qint64 stateKey,
                                int touchKey,
                                const QPointF &clickPos,
                                const KeyMap::DelayClickNode::TouchTapParams &touch,
                                int delayMs,
                                bool includeFallPhase = false);
    qreal singlePointDownDurationMs(const KeyMap::DelayClickNode::TouchTapParams &touch) const;
    qreal singlePointReleaseDurationMs(const KeyMap::DelayClickNode::TouchTapParams &touch) const;

    QSize m_frameSize;
    QSize m_showSize;
    QSize m_hostInputSize;
    QSize m_sensitivityBasisSize;
    quint64 m_controlGeneration = 1;
    quint64 m_inputEpoch = 1;
    bool m_gameMap = false;
    bool m_needBackMouseMove = false;
    bool m_mouseCursorHidden = false;
    int m_multiTouchID[MULTI_TOUCH_MAX_NUM] = { 0 };
    qint64 m_touchPointerTokens[MULTI_TOUCH_MAX_NUM] = { 0 };
    qint64 m_nextTouchPointerToken = 1;
    QHash<int, int> m_touchPreferredSlots;
    KeyMap m_keyMap;
    TouchRuntime::SampleConfig m_defaultTouchSampleConfig;
    TouchRuntime::SampleConfig m_touchSlotConfigs[MULTI_TOUCH_MAX_NUM];
    TouchRuntime::SamplingRuntime m_touchSlotRuntimes[MULTI_TOUCH_MAX_NUM];
    bool m_touchSlotConfigured[MULTI_TOUCH_MAX_NUM] = { false };
    TouchRuntime::SlotState m_touchSlotStates[MULTI_TOUCH_MAX_NUM];
    QPoint m_touchSlotLastPreciseAbsPos[MULTI_TOUCH_MAX_NUM];
    quint8 m_touchSlotLastPreciseFracX[MULTI_TOUCH_MAX_NUM] = { 0 };
    quint8 m_touchSlotLastPreciseFracY[MULTI_TOUCH_MAX_NUM] = { 0 };
    bool m_touchSlotLastPreciseValid[MULTI_TOUCH_MAX_NUM] = { false };
    SteerPidTuningProfile m_steerPidTuningProfile;

    bool m_processMouseMove = true;
    bool m_aiAimSuppressMouseMove = false;
    bool m_aiAimCoexistWithManualView = true;
    bool m_aiAimManualInputWhileActive = false;
    quint64 m_aiAimSessionId = 0;
    struct {
        bool touching = false;
        QPointF currentPos = { 0.0, 0.0 };
        TouchRuntime::SampleConfig config;
        TouchRuntime::SamplingRuntime runtime;
        TouchRuntime::SlotState slotState;
        QPoint lastPreciseAbsPos;
        quint8 lastPreciseFracX = 0;
        quint8 lastPreciseFracY = 0;
        bool lastPreciseValid = false;
    } m_aiAimTouch;

    // steer wheel
    struct
    {
        // the first key pressed
        int touchKey = Qt::Key_unknown;
        bool pressedUp = false;
        bool pressedDown = false;
        bool pressedLeft = false;
        bool pressedRight = false;

        // for delay
        struct {
            QPointF centerPos;
            QPointF currentPos;
            QPointF anchorPos;
            QPointF holdPos;
            QTimer* timer = nullptr;
            QTimer* releaseTimer = nullptr;
            QQueue<QPointF> queuePos;
            QQueue<quint32> queueTimer;
            QQueue<float> queuePressure;
            int pressedNum = 0;
            int releaseGraceMs = 20;
            int releaseFadeMs = 5;
            bool releaseFading = false;
            quint32 sessionSeed = 0;
            quint32 targetSerial = 0;
            quint32 holdCycle = 0;
            qreal currentAngle = 0.0;
            qreal currentRadiusPx = 0.0;
            qreal targetAngle = 0.0;
            qreal targetRadiusPx = 0.0;
            qreal restRadiusPx = 0.0;
            qreal angularVelocity = 0.0;
            qreal radialVelocityPx = 0.0;
            qreal transitionKick = 0.0;
            quint64 engageStartUs = 0;
            quint64 lastTurnUs = 0;
            qreal turnCarryAngle = 0.0;
            qreal turnCarryMagnitude = 0.0;
            qreal recentTurnEnergy = 0.0;
            int lastTurnSign = 0;
            quint64 lastLoadUs = 0;
            quint64 highLoadStartUs = 0;
            quint64 retargetSeatUs = 0;
            quint64 combatUntilUs = 0;
            quint64 lastCombatUs = 0;
            qreal loadLevel = 0.0;
            qreal loadTarget = 0.0;
            qreal fastLoadLevel = 0.0;
            qreal slowLoadLevel = 0.0;
            qreal fastLoadTarget = 0.0;
            qreal slowLoadTarget = 0.0;
            qreal combatIntensity = 0.0;
            qreal combatTarget = 0.0;
            quint64 lastEvalUs = 0;
            quint64 lastModelUs = 0;
            quint64 lastIntentUs = 0;
            int intentMode = 0;
            int microCorrectionStreak = 0;
            int phase = 0;
            bool polarReady = false;
            bool continuousReady = false;
            qreal radiusReferencePx = 1.0;
            SteerPolarGoal polarGoal;
            SteerPolarTransient polarTransient;
            SteerEvalState evalState;
            SteerSegmentCtx continuousSegment;
            SteerContinuousState continuousState;
            SteerContinuousParams continuousParams;
            SteerHumanStyle style;
            KeyMap::TouchDragParams touch;
        } delayData;
    } m_ctrlSteerWheel;

    // mouse move
    struct
    {
        QPointF lastPos = { 0.0, 0.0 };
        QPointF currentPos = { 0.0, 0.0 };
        QPointF freeLookLocalPos = { 0.0, 0.0 };
        QPointF freeLookInputPos = { 0.0, 0.0 };
        QPointF freeLookStepInputPos = { 0.0, 0.0 };
        QPointF freeLookPendingDelta = { 0.0, 0.0 };
        bool touching = false;
        int timer = 0;
        QTimer* continuousTimer = nullptr;
        quint64 touchStartUs = 0;
        quint64 lastModelUs = 0;
        quint64 lastInputUs = 0;
        quint64 lastRawMoveUs = 0;
        quint64 freeLookProbeLastTimerUs = 0;
        quint64 inputQuarantineUntilUs = 0;
        int rawPacketsToDrop = 0;
        bool freeLookContinuousReady = false;
        bool freeLookLatentHandoffPending = false;
        quint64 freeLookLatentHandoffUntilUs = 0;
        FreeLookContinuousState freeLookState;
        FreeLookContinuousParams freeLookParams;
        bool anchoredPressed = false;
        MouseMoveOwnerKind ownerKind = MouseMoveOwnerKind::None;
    } m_ctrlMouseMove;

    // for drag delay
    struct {
        QPointF currentPos;
        QTimer* timer = nullptr;
        QQueue<QPointF> queuePos;
        QQueue<quint32> queueTimer;
        QQueue<float> queuePressure;
        int pressKey = 0;
        float movePressure = 0.0f;
        float upPressure = 0.0f;
        KeyMap::TouchProfile profile;
    } m_dragDelayData;
    struct ClickPressureState {
        int touchId = -1;
        QPointF pos;
        bool active = false;
        TouchRuntime::SampleConfig sampleConfig;
        TapModel::PressureSeed pressureSeed;
        TapModel::OffsetSeed offsetSeed;
        TapModel::TapStyle style;
    };
    QHash<qint64, ClickPressureState> m_keyClickPressure;
    enum class SinglePointPhase {
        PendingStart = 0,
        Down,
        Hold,
        Release,
    };
    struct SinglePointTouchState {
        int touchId = -1;
        int touchKey = 0;
        QPointF anchorPos;
        KeyMap::DelayClickNode::TouchTapParams touch;
        TouchRuntime::SampleConfig sampleConfig;
        TapModel::PressureSeed pressureSeed;
        TapModel::OffsetSeed offsetSeed;
        TapModel::TapStyle style;
        SinglePointPhase phase = SinglePointPhase::Down;
        bool pressed = false;
        quint64 pressStartUs = 0;
        quint64 phaseStartUs = 0;
        quint64 scheduledStartUs = 0;
        quint64 lastEmitUs = 0;
        qreal sampleIntervalUs = 1000000.0 / 90.0;
        qreal currentPressure = 0.0;
        QPointF currentOffset;
        qreal holdBasePressure = 0.0;
        QPointF holdBaseOffset;
        qreal releaseStartPressure = 0.0;
        QPointF releaseStartOffset;
        quint32 holdNoiseSeed = 0;
        quint32 holdNoiseIndex = 0;
        qreal holdOffsetX = 0.0;
        qreal holdOffsetY = 0.0;
        qreal holdPressureDelta = 0.0;
    };
    struct PendingSinglePointDetach {
        int touchKey = 0;
        int touchId = -1;
        quint64 pointerId = 0;
        quint64 releasedUs = 0;
        quint64 deadlineUs = 0;
    };
    void startSinglePointTouch(qint64 stateKey, int touchKey, const QPointF &clickPos,
                               const KeyMap::DelayClickNode::TouchTapParams &touch);
    void requestSinglePointRelease(qint64 stateKey);
    void stopSinglePointTouch(qint64 stateKey, bool sendUp);
    void initSinglePointTouchState(SinglePointTouchState &state,
                                   int touchKey,
                                   const QPointF &clickPos,
                                   const KeyMap::DelayClickNode::TouchTapParams &touch,
                                   quint64 nowUs) const;
    bool armSinglePointTouchState(qint64 stateKey, SinglePointTouchState &state, quint64 nowUs);
    void deferSinglePointSlotDetach(int touchKey, int slot, quint64 pointerId);
    void flushExpiredSinglePointSlotDetaches(quint64 nowUs);
    bool findPendingSinglePointDetachForKey(int touchKey, PendingSinglePointDetach *pending = nullptr) const;
    bool hasSinglePointStateOnSlot(int slot) const;
    QTimer *m_singlePointTimer = nullptr;
    QHash<qint64, SinglePointTouchState> m_singlePointTouches;
    QHash<int, PendingSinglePointDetach> m_pendingSinglePointSlotDetaches;
    qint64 m_nextSyntheticTapStateId = 1;
    int m_nextSyntheticTapTouchKey = -1;
    struct {
        int currentIndex = 0;
        int accumulatedDelta = 0;
        bool initialized = false;
    } m_wheelClickSequence;
};

#endif // INPUTCONVERTGAME_H
