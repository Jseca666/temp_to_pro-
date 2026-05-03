# AI 控制链条模型指引

本文件是当前 AI 控制链条、状态模型、单位约定和维护清单的入口。只要 AI 控制
链条或模型有改动，就同步更新这里；不要只改 `AGENTS.md`、代码注释或单个调参
记录。

需要更新本文件的常见改动包括：

- 识别、tracker、target selector、control runtime、control loop、touch driver 的
  数据流或职责变化。
- `AiTrackTracker`、`AiControlRuntime`、`AiAimTouchDriver`、`AiCalibrationPulse`
  的状态变量、单位、时间戳、滤波或控制模型变化。
- AI aim 从一个输出语义切到另一个输出语义，例如 direct pointer、raw mouse、
  free-look view delta。
- `cmdPx`、`view_control_delta`、manual free-look、AI aim 输出是否参与 tracker/filter
  的策略变化。
- 目标类别、优先级、aim-point ratio、teammate 排除、lock/lost 规则变化。
- `calibB` 的采样、解释、持久化或 `B^-1` 应用方式变化。
- 新增保护层、限幅、deadzone、计时器 cadence、stale gating、预测/补偿模型。

## 相关文档

- `aicontrol/AI_SYSTEM_BOUNDARIES.md`
  - 短版模块 ownership map。需要保持很短。
- `aicontrol/AI_CONTROL_PARAM_MODEL.md`
  - 参数、调参背景、历史坑和公式细节。长说明放那里。
- `aicontrol/AI_CONTROL_TEST_GUIDE.md`
  - 自动 probe、JSONL、live log 和测试流程。
- `aicontrol/AI_RECOGNITION_PROFILES.md`
  - 识别 profile、模型运行环境和 provider 选择。
- `QtScrcpy/QtScrcpy/ai/README.md`
  - Qt AI 目录局部说明。

## 当前主链路

正常 AI aim 控制链路是：

```text
decoded YUV frame
  -> AiVisionObserver
  -> AiTrackTracker
  -> AiOverlayState
  -> AiCoordinateBridge (AI-stream space to control semantic space)
  -> AiRecognitionStateHub
  -> AiTargetSelector
  -> AiControlRuntime
  -> AiAimControlLoop
  -> AiAimTouchDriver
  -> IDevice::postAiViewControlDelta()
  -> Controller::postAiViewControlDelta()
  -> InputConvertGame::postAiViewControlDelta()
  -> free-look continuous timer / contact model
  -> Android server UHID touch output
```

When dual video stream is enabled, the decoded frame above may come from the
hidden AI vision stream, but everything after `AiCoordinateBridge` must be in
the UI/control stream coordinate basis. `AiRecognitionStateHub`,
`AiTargetSelector`, `AiControlRuntime`, PID, and touch output must never consume
raw AI-stream frame sizes or raw AI-stream pixel coordinates directly.

Qt-side input/control execution is split from the projection/UI loop:

- Each connected `Device` owns one `qsc-control-<serial>` `QThread`.
  `Controller`, `InputConvertGame`, and `InputConvertGame`'s timers live on
  that thread.
- UI/render entry points must pass value snapshots (`MouseInputSnapshot`,
  `WheelInputSnapshot`, `KeyInputSnapshot`) or scalar AI deltas into the
  control thread. Do not queue raw `QMouseEvent` / `QWheelEvent` /
  `QKeyEvent` pointers across threads.
- PC script input from `VideoForm` is scheduled through `ManualControlPlane`
  on `ScriptInputThread` before it reaches `Device -> Controller`. The worker
  owns dispatch, generation/reset, and a low-rate `ControlContextSnapshot`
  only; it must not own keymap semantics, free-look formulas, sensitivity,
  PID, or touch-state decisions. Windows custom-mode raw-relative mouse input
  normally enters through a persistent `RawInputService` hidden HWND/thread,
  then posts each scalar raw delta to `ManualControlPlane` on
  `ScriptInputThread`. `ManualControlPlane` forwards those deltas with
  `IDevice::postManualRawRelativeDelta()`. `Device` coalesces pending raw
  deltas before one controller-thread dispatch, preserving total delta while
  avoiding one controller-thread event per WM_INPUT packet. That manual fast
  path deliberately bypasses `DeviceObserver` callbacks so high-rate free-look
  input does not queue back onto the projection/UI thread. Non-raw
  mouse/key/wheel snapshots still use the existing `Device`
  observer-compatible paths.
- `ManualControlPlane` forwards a merged `ControlSemanticsContext` with each
  manual dispatch. That context is the single desktop owner for
  `controlFrameSize`, host-input mapping size, gesture basis, optional
  sensitivity basis, plus `controlGeneration` / `inputEpoch`.
- High-rate AI aim `view_delta` output also bypasses the projection/UI thread:
  `Device::postAiViewControlDelta()` coalesces deltas by active handoff session
  and posts one accumulated delta to `Controller::postAiViewControlDelta()` on
  `qsc-control-<serial>`. Do not add `Device`-thread or `VideoForm`-thread work
  to this path; logs/probes should observe it without becoming part of the
  control cadence.
- Control socket output is split from the long-lived UI/server queue:
  `Controller::sendControl()` calls `Server::writeControlSocket()` from the
  `qsc-control-<serial>` thread, and `Server::writeControlSocket()` is
  thread-safe while batching pending control bytes into a single drain on the
  dedicated `qsc-control-socket-<serial>` thread. Preserve byte order, but do
  not restore one queued lambda per control packet or add a
  `Device`/`Server`/GUI-thread hop back into this path. Receiver/clipboard
  handling stays on the GUI thread.

AI aim and manual free-look arbitration is switchable:

- `AiAimCoexistWithFreeLook=true` (default, floating-panel `共存自由视角`):
  AI `viewDeltaNorm` output uses a fixed `POINTER_ID_AI_AIM` second finger.
  Manual free-look/anchored-look keeps its normal touch slot. AI arm creates the
  fixed AI relay finger immediately; AI release stops accepting AI deltas and
  immediately sends the relay `UP`. The relay manager state may remain as normal
  C++ object state, but the Android contact must not stay physically down after
  trigger release because that pollutes the next manual free-look gesture.
- `AiAimCoexistWithFreeLook=false`: restores the older exclusive handoff.
  `InputConvertGame::setAiAimTouchActive(true)` suppresses manual mouse
  movement, releases any existing manual view finger, and lets `AiAim` own the
  slot until release.
- Both modes still use free-look view-delta units and the free-look
  center/rectangle semantics. Coexist mode has two Android fingers with
  separate pointer identities while AI is held; exclusive mode has one handoff
  finger. Coexist boundary re-grab may send an internal AI `UP -> DOWN` while
  the trigger/session is active, but final trigger release must still send the
  relay `UP` immediately.
- `postAiViewControlDelta(..., sessionId)` is not an arm signal. The arm edge is
  `setAiAimTouchActive(true, sessionId)` from `AiAimControlLoop::arm()` or
  calibration start. `InputConvertGame` stores the active session id and drops
  deltas whose id does not match, so a queued delta from a released or
  superseded hold cannot move or re-arm a `POINTER_ID_AI_AIM` finger. In
  coexist mode the relay finger must be physically up while no session is armed.
  `setAiAimTouchActive(false, 0, ...)` is reserved for teardown/cleanup and must
  release any lingering AI contact even when the previous arm used a nonzero
  session id.
- Stale overlay/image and fresh no-target while the trigger is still held are
  output pauses, not release edges for the real touch owner.
  `AiAimControlLoop` resets control motion, stops the high-rate timer, and
  keeps the current handoff session armed until a fresh target returns or the
  trigger/teardown path releases it.
- Independent AI touch release is stateful: if the UP/CANCEL cannot be queued
  because frame state is invalid, Qt keeps the local AI-touch state instead of
  forgetting it. A later cleanup with a valid frame can then retry the UP.
- `Controller::updateScript()` and `Controller` destruction are control-reset
  boundaries. They must call `InputConvertGame::releaseAllTouchesForReset()`
  before replacing/deleting the converter so active manual free-look, coexist
  AI second-finger, timers, cursor grab, and sidecar handoff state all receive
  one explicit cleanup pass.
- `Device::disconnectDevice()` and projection safety exits
  (`VideoForm` close/hide/window-deactivate) are also reset boundaries. They
  must request the same full touch reset before the control socket/server is
  torn down, so service stop, video-stream stop, and window focus loss cannot
  leave a virtual finger down on Android.
- Manual free-look cursor capture is owned by `InputConvertGame` as one
  coherent state transition. `switchMap` temporary cursor release must call
  `releaseManualMouseCapture(true, ...)`; restore must call
  `restoreManualMouseCapture(...)`. Do not update only `m_needBackMouseMove`,
  cursor visibility, or `ClipCursor`, because that can leave the keymap in
  custom mode while Qt mouse ingress, free-look touch ownership, and Windows
  cursor clipping disagree. Projection-side `VideoForm` re-applies
  `ClipCursor` only while its expected-grab latch is true, not merely because
  `isCurrentCustomKeymap()` is true. The Windows custom-mode grab rectangle is
  the projection image only; AI floating panels or other side windows must not
  be unioned into the cursor clip.
- Projection-side AI release must be a full disarm. If `VideoForm` clears the
  trigger/device latch, it must call `AiAimControlLoop::disarm()`, not only
  `release()`, or `m_aimHeld` can survive while the downstream session has
  already been cleared.
- `AiAimTouchConfig::sidecar.handoffPending` is true only while the free-look
  latent handoff is still inside its fixed `150ms` expiry window. Expired
  handoff flags must not be exported as live sidecar continuity.

普通 AI aim 和 calibration 当前都走 free-look view-delta 语义。旧的
direct target-pixel `postAiTouchEvent()` 是 legacy 诊断入口，不是正常 aim 控制
路径，也不能调用 `setAiAimTouchActive()` 去创建/释放 coexist relay。共存模式内部
会使用 `POINTER_ID_AI_AIM` 作为第二根 AI 手指的稳定 pointer identity。

## 分层模型

- `AiVisionObserver`
  - `onGpuFrame()` is a lightweight latest-frame mailbox handoff from the
    demux/decode path. D3D11/CUDA preparation runs on the AI GPU ingest thread,
    then inference uses the existing single latest-frame overwrite buffer. Do
    not move GPU preprocessing back onto the decoder thread or build an
    unbounded YOLO/frame queue here.
  - On Windows D3D11 zero-copy, AI preprocess/readback work must serialize only
    with the matching decoder device, not with every other D3D11 stream in the
    process. The D3D11VA decoder callbacks and app-side AI/UI immediate-context
    work share the same per-device recursive execution lock.
  - 读取 decoded frame，维护 frame timestamps，做 preprocessing、ONNX/TensorRT/CUDA/DML
    推理、YOLO decode/NMS 和 raw detections。
  - 使用 single latest-frame overwrite buffer。不要在这里积 YOLO 队列。
  - 输出 raw detections 和识别 timing，不拥有 target lock、PID 或 touch 输出。
- `AiRecognitionStateHub`
  - Receives `AiControlSemanticPacket` (`AiOverlayState +
    qsc::ControlSemanticsContext`) from `AiVisionObserver`/bridge fanout and
    sends it to the control sink plus projection display sink on
    `AiControlThread`.
  - The control sink calls `AiAimControlLoop::updateOverlayState(packet)`; the
    hub then queues the returned display packet's overlay state to
    `VideoForm::setAiOverlayState()`. Both the recognition-state hop into the
    hub and the display hop into `VideoForm` must be latest-state/coalesced,
    not one queued event per recognition result carrying a full packet/state.
  - It is a bridge only. It must not change tracker/YOLO/PID math or own touch
    output semantics.
- `AiTrackTracker`
  - 从 raw YOLO observations 维护 track identity/lifecycle。
  - 当前 Track V1 状态是 `[cx, cy, w, h, vx, vy]`，中心用轻量 alpha-beta，尺寸用
    EMA，最多短预测 `6` 个 missed YOLO updates。
  - 输出层优先当前观测：只要存在 `missCount == 0` 的 observed track，就不把 lost /
    predicted tracks 混进 overlay/control candidate 列表；只有完全没有当前观测时才输出短
    lost prediction。
  - 当前是 observation-only。它不消费 AI aim、manual free-look、`cmdPx` 或
    `view_control_delta`。
  - 同一敌人类别族 `enemy/e_head/bachang/bachangtou` 可以更新同一 track，避免一个人被
    分裂成多个短 track。
- `AiVisionObserver` raw frame hold
  - Runs before `AiTrackTracker` and target selection when `rawObservation=true`.
  - Uses the persisted `lostPredictionFrames` / panel `hold` value as a simple
    hold-last-N-recognition-frames count. `0` disables it.
  - It does not smooth, run alpha-beta/Kalman, extrapolate velocity, or touch
    PID/control math. A held raw box is fed forward as an ordinary candidate and
    is not marked `predictedTrack`; diagnostics mark it as `hold` / `holdAge`.
- `AiTargetSelector`
  - Current policy: group observed tracker boxes into same-person candidates
    before ranking. Target ownership is lock-first, then selected aim-point
    proximity to the crosshair; UI class priority is only a tie-breaker and
    must not let a far head box steal a nearer enemy person.
  - Same-person head aim may come from post-hold `rawDetections`; current-frame
    `e_head` / `bachangtou` wins over held head boxes, and no compatible head
    falls back to the selected tracker/body aim ratio.
  - 根据当前观测到的 tracked boxes、same-person grouping、same-target association
    和 retarget gating 选目标。
  - `predictedTrack` / lost-track boxes 可以继续用于 overlay 显示，但不参与正常 target
    selection. In raw-observation gameplay, short YOLO dropouts are first
    covered by `AiVisionObserver` raw frame hold before selection; the old
    `AiControlRuntime` lost-target bridge remains a non-raw compatibility path.
  - 新目标排序是硬顺序：先保持同一锁定目标，再按同一个人候选的瞄点离准星距离，
    UI target priority、confidence/area/score 只做平局兜底。
  - 已锁定目标优先保持：同一 `trackId` 或 same-family spatial association 命中的候选
    会继续作为当前目标，不因为别的候选更高分而切走。
  - 如果旧锁目标暂时没有命中，但 missing time 还没有超过 50ms，selector 返回空
    candidate，让 `AiControlRuntime` 的 hold / lost-target bridge 接管；超过 50ms 后
    才允许按优先级和距离切到新的候选。
  - `trackId` 是最强连续性信号；没有稳定 track 时才退回 same-family spatial fallback。
  - 不拥有 filter state、PID、校准或输出保护层。
- `AiControlRuntime`
  - Consumes `AiOverlayState` through `AiRecognitionStateHub` on
    `AiControlThread`, not on the projection/UI event loop.
  - 拥有 target lock、screen-error alpha-beta estimator、短 lost-target prediction、
    measurement timing 和 executed-command history。
  - Owns target continuity events: `targetEpoch` advances on target reselection
    or reacquire after no-target, and `targetChanged` / `targetReacquired`
    expose that decision to downstream PID diagnostics.
  - target geometry 和 error estimator 分离：`targetRect`、`aimPoint`、lock
    association 立即跟随当前选中的 tracked detection；alpha-beta 只平滑
    `filteredErrorPx`。不要把 control target rectangle 平移到 `obs` / `est`，否则快速
    吸附时 cyan/yellow 控制框会滞后于 raw/track 框。
  - `obs/obsJ/obsA/obsD` 是 selected-target measurement 诊断：`obs` 是当前
    estimator 测量输入，`obsJ` 是 raw observation 相对上一测量的跳变量。当前模型下
    `obsA` 通常应为 `1.0`，`obsD` 通常应为 `0`。
  - 当前 estimator 在 screen-error pixels 坐标工作，不能为了补偿本机控制而减掉 AI
    `cmdPx`。
- `AiAimControlLoop`
  - Runs on `AiControlThread`, not the projection/UI event loop. It owns the
  high-rate AI timer, consumes recognition states from
  `AiRecognitionStateHub`, and calls `IDevice::postAiViewControlDelta()`.
    `Device` coalesces those deltas before controller-thread dispatch. The
    normal live path must not queue each tick through `Device` or `VideoForm`;
    those threads are display and lifecycle owners, not high-rate AI output
    schedulers.
  - Receives a single armed/disarmed hold state from `VideoForm`; it does not
    know whether that hold came from a single trigger or a grouped trigger such
    as `mouse:left+right`.
  - Handoff control uses the packet's `ControlSemanticsContext` instead of
    reading UI widget sizes per tick. Compatibility frame/show-size providers
    may remain as fallback shims, but live
    `postAiViewControlDelta()` / `setAiAimControlActive()` should treat packet
    context as authoritative.
  - UI code updates snapshots for active device, control-semantic context, PID
    tuning, and calibration matrix. Do not read floating-panel widgets or
    projection widget geometry from each high-rate tick.
  - Each `arm()` creates a fresh `AiControlRuntime` control session. Target
    lock, lost-target bridge, and alpha-beta estimator state are reset before
    the latest overlay state is re-consumed, so idle overlay updates cannot
    be inherited by the next real touch hold.
  - 拥有单个 projection 的实时控制 session：trigger hold、high-rate precise timer、
    stale overlay gating、runtime-to-driver 调度和实际 view-delta 提交。
  - 不放 target estimator 或 PID 方程。
- `AiAimTouchDriver`
  - 拥有 prediction-aware visual PID、variable-`dt` 积分、`B^-1` 映射、free-look 矩形
    边界/回中和 applied-command reporting。
  - 输入是 `AiControlRuntime` 给出的 `filteredErrorPx`，输出是 free-look
    `viewDeltaNorm`。
  - PID state is refreshed by `targetEpoch` changes from `AiControlRuntime`,
    not by driver-local target-label guessing and not by touch release/re-arm.
  - 不改变 target selection、filter estimates 或 predicted target validity。
- `AiCalibrationPulse`
  - 拥有 calibration pulse、pre/post YOLO sample、样本拒绝和 `calibB` 质量文本。
  - `B` 使用 raw pre/post YOLO error delta。filtered estimate 只做稳定性诊断。
- `VideoForm`
  - Publishes live `ControlSemanticsContext` through
    `currentControlSemanticsContext()` / the `controlSemanticsContext`
    property. `Dialog` and AI-attach code must read that thread-safe snapshot
    context when bridging AI-stream results back into control space; they must
    not block on the UI thread with `BlockingQueuedConnection` just to fetch the
    current control context.
  - 只做 projection bridge、panel value handoff、trigger forwarding、overlay
    rendering、diagnostic log、calibration command posting 和对 probe runner 的
    委托入口。
  - Owns trigger-group state before calling `AiAimControlLoop::arm()` /
    `disarm()`. For `mouse:left+right`, only the first pressed button arms the
    hold, and the hold is released only after both left/right buttons are up.
  - Owns only coalesced UI delivery for AI overlay display and AI control
    diagnostics. It may keep one pending latest display state and one pending
    latest log state, but it must not accumulate an unbounded queue of
    recognition/control states on the main event loop.
  - 不拥有悬浮窗控件树，也不解析 probe JSON。
  - 不把 AI 控制数学、高频状态或 PID 状态搬回这里。
- `AiControlPanel`
  - 拥有 AI 悬浮窗 UI：控件树、模型选择、PID/filter 参数编辑、目标优先级拖拽、
    状态文本、拖拽和几何。
- `AiControlProbeRunner`
  - 拥有 AI 自动测试 JSON：probe step 解析/调度、JSONL 输出、snapshot、
    `view_control_delta` 记录和 reverse replay 命令缓存。
  - `view_control_delta` is diagnostic/probe output only. It is emitted back
    toward `VideoForm` only when `QTSCRCPY_AI_CONTROL_PROBE_OUTPUT` is set, so
    normal gameplay does not create high-rate UI feedback callbacks from
    free-look touch output.

## 单位和状态约定

- Frame / box
  - `normalizedRect` 是归一化 frame 坐标。
  - `frameSize` 是当前识别/显示 frame 像素尺寸。
  - raw detections 是 YOLO 观察；overlay/control 正常消费 tracked detections。
  - overlay 额外画 thin dashed raw YOLO boxes，仅用于截图诊断；class-colored solid
    boxes 仍是 tracked detections，cyan/yellow aim box 仍是 control target。
  - `boxDraw` / `boxDrawDt` 是 overlay repaint-time track extrapolation 诊断，用来区分
    raw-model lag、tracker lag 和实际绘制框 lag。
- Timing
  - `frameAcceptedNs` 是图像时间戳，优先来自 Android video PTS 映射到 desktop
    steady-clock epoch。
  - `inferenceDoneNs` 是识别输出时间戳。
  - controller 使用 `tau = inferenceDoneNs - frameAcceptedNs`，当前 clamp 到 `8~14ms`。
  - control tick 使用 high-rate timer 实测 `dt`，不能用固定 requested interval 当真实
    积分步长。
- Target error
  - `aimPoint - frameCenter` 得到 normalized error。
  - `errorPx` 是 frame pixel error。
  - `observedErrorPx` 是当前选中目标的测量误差，直接来自该 detection 的
    `aimPoint`。它不是第二个低通后的几何状态。
  - `filteredErrorPx` 是 alpha-beta corrected/predicted screen error，也是 PID 主输入。
  - `estimatedErrorVelocityPxS` / `estimatedErrorAccelPxS2` 是 screen-error 坐标下的诊断。
- Touch/control output
  - PID 先产生期望 screen-error closing velocity，再乘以实测 `dt` 得到 screen step。
  - 有可用 `calibB` 时通过 `B^-1` 转成 touch-normalized delta。
  - 没有可用 `calibB` 时使用 fallback `kNormPerPx ~= 0.000075`。
  - `stepNorm` / `lastStepNorm` 是实际 touch-normalized step。
  - `cmdPx` 是已执行输出的 screen displacement 诊断，不是 tracker/filter 的输入。
- Free-look sidecar
  - AI aim 不单独复制一套触点伴随公式；`InputConvertGame` 继续拥有
    `FreeLookContinuousState` 和 `buildFreeLookTouchSampleRequest()`。
  - `AiAimTouchConfig::sidecar` 把当前 free-look sidecar snapshot 暴露给 AI 诊断：
    `Lf/Ls/n/area/rho/chi/psi/xi/vHat/conf/phi`。
  - `AiAimTouchDriver` 只缓存这份 snapshot 用于日志；它不让 sidecar 慢状态反向改变
    PID 几何方向。
  - AI/manual free-look 互相接管时，通过 `preserveFreeLookContinuousState()` 保留
    sidecar latents，并在固定 `150ms` latent handoff 窗口内交给下一根
    free-look/AiAim 手指。

## 当前关键常量和策略

- Tracker lost prediction：最多 `6` 个 YOLO updates；只有没有当前观测 track 时才输出到
  overlay/diagnostics。
- Raw frame hold：raw-observation gameplay only, before tracker/selector; holds
  last raw boxes for panel `hold` / `lostPredictionFrames` recognition frames,
  with `0` disabling it.
- Control lost-target bridge：最多 `4` 个 YOLO updates，且有 frame margin 和速度上限。
- High-rate AI timer：由 `AiControlThread` 上的 `AiAimControlLoop` 拥有，
  目标约 `336Hz`，实测 `dt` clamp 跟随 free-look 的 `288~480Hz`。
- Stale overlay gating：约 `120ms` 没有新 overlay 时停止 high-rate timer，但保持 owner
  语义到新状态或 trigger release。
- 当前默认目标优先级：

```text
e_head,bachangtou,enemy,bachang,xiaobing,daodi,teammate
```

- `teammate` 当前不参与目标选择，即使出现在 priority 字符串里。
- 当前类别名：

```text
0 enemy
1 e_head
2 teammate
3 xiaobing
4 daodi
5 bachang
6 bachangtou
```

## Runtime filter tuning

`AiControlRuntime` still owns the persisted filter/prediction fields, but the
normal gameplay path is now documented as raw-observation-first:

- `raw obs` maps to `rawObservation`. With it enabled, observed targets keep the
  current low-latency hand feel: `filteredErrorPx` is the fresh selected-target
  error (`est ~= err/obs`), and alpha-beta correction plus lead extrapolation
  are bypassed.
- `obs` / `filterResponseScale` and `lead` / `predictionLeadScale` remain
  compatibility fields for non-raw experiments. They are hidden from the normal
  floating panel and should not be treated as active raw-mode tuning knobs.
- `hold` / persisted `lostPredictionFrames` remains visible as the raw
  frame-hold count. With `rawObservation=true`, `AiVisionObserver` repeats last
  raw boxes for up to this many recognition frames before tracker/target
  selection. `0` disables the layer. The old `AiControlRuntime` lost bridge is
  still not enabled while `rawObservation=true`.

Selected-target geometry is immediate even when `raw obs` is off. The
cyan/yellow control target should stay on the selected tracked detection; only
`filteredErrorPx` is smoothed/predicted for PID.

These fields are runtime-estimator parameters, not touch/PID output parameters.
Raw-mode live logs intentionally suppress inactive alpha-beta/lead diagnostics
such as `fObs`, `fLead`, `obsA`, `obsD`, and `abA/abB`; probe JSON keeps legacy
fields for compatibility. Raw detection snapshots add `hold` / `holdAge` so
tests can separate true YOLO observations from held raw boxes.

Persistence rule:

- AI floating-panel persistence is owned by `AI_UI_OWNERSHIP.md`.
- Saved panel snapshots are merged through `UserBootConfig` /
  `QtScrcpy/config/userdata.ini` only from the explicit floating-panel `Save`
  path.
- Startup may use current defaults only for missing keys. It must not migrate
  or reset already saved `AiTouch*`, filter/prediction, trigger, dry-run, or
  priority values, even when they happen to match an older default profile.
- Runtime panel-change notifications, stop-service, start-service,
  disconnect, app-close, and probe paths must not persist AI panel values.

## PID tuning bounds

`AiAimTouchDriver` consumes the floating-panel `Kp`, `Y`, `Ki`, `Kd`, and
`dead` values with lower-bound sanitizing only. The panel passes
`std::numeric_limits<qreal>::max()` to `QDoubleSpinBox` only because Qt
requires a numeric maximum; the control path must not add PID upper caps back.

## 不变量

- Tracker 是 observation-only。
  - 不把 AI aim、manual free-look、`cmdPx`、`view_control_delta` 或 calibration pulse
    位移喂给 `AiTrackTracker`。
  - 如果未来要做 own-motion model，必须先从 raw-vs-track 证据设计独立模块，再更新本
    文件。
- Target selection 使用当前观测 track，不用 tracker 的 lost/predicted boxes 抢目标。
  - predicted boxes 属于显示和诊断层。
  - 控制层的短时丢帧预测由 `AiControlRuntime` 维护，避免 tracker ghost 和新观测同时
    存在时把 PID 拖向旧目标。
  - 当 tracker 在快速视角运动中丢掉原 `trackId` 时，same-family spatial association
    命中的当前观测应继续接上旧锁；没有命中时，50ms 内不切换到别的候选，避免目标框在
    短暂分类/track 抖动中跳到下一个目标。
- AI aim 不通过 `QMouseEvent` 回灌。
  - 正常路径是 `postAiViewControlDelta()`，由 free-look continuous path 拥有触点语义。
- AI aim 与 manual free-look/anchored-look 的触点关系由
  `AiAimCoexistWithFreeLook` 决定。
  - coexist=true 时，manual 保持正常 free-look slot，AI 使用固定
    `POINTER_ID_AI_AIM` 第二手指。AI arm 立即创建这根中转手指；
    AI release 停止接收 AI delta，并立即发送最终 `UP`，不能把物理 AI
    触点继续留在 Android 侧。
  - coexist=false 时，AI 与 manual 是同一 free-look touch slot 的不同 owner。
    允许 owner 切换时 `UP -> DOWN`，但 sidecar latents 应连续交接。
  - `postAiViewControlDelta(..., sessionId)` only consumes deltas for the
    already armed AI session id. Do not use it to implicitly arm AI aim; queued
    deltas after trigger release or a newer session must be ignored so a
    released cycle cannot move or recreate the AI relay finger. Fresh no-target
    while the trigger remains held should only pause output and reset control
    motion, not release the session. Stale overlay/image uses the same hold
    behavior and leaves release to trigger/teardown edges.
  - Independent AI release should clear desktop `touching` state only after the
    release message is actually queued; otherwise Android UHID can retain a
    stale `POINTER_ID_AI_AIM` contact while Qt has no state left to clean.
  - 新增 AI sidecar 字段时，应从 `InputConvertGame` 的实际 free-look 状态导出，不要在
    PID 层另建一套与真实触点读出可能分叉的公式。
- 不用 `mouseMoveMap.sensitivity` 当 AI screen-error gain。
  - 它是 host input 到 touch-space 的映射，不是闭环视觉控制增益。
  - `mouseMoveMap.autoSensitivity` 也只属于手动自由视角校准。AI aim
    输出已经是 normalized `viewDeltaNorm`，不要再按鼠标 DPI、平板原生尺寸、
    投屏窗口尺寸或 raw-mouse 标定二次缩放。
  - `AiAim` owner 在 free-look timer 内的小步 smoothing/snap envelope 固定回
    DPI 改动前等价 `sensitivity: 0.25` 的尺度；不要让 `speedRatioX/Y = 0.25`
    被解析成的 `4.0` 改变 AI 吸附力度。
- `AiAimTouchDriver` 不用额外 sign guard、confidence bin、warm-up ramp、hidden cap 或
  damping 去掩盖 estimator bug。
  - 先看 `AiControlRuntime` 的 `errPx/estPx/abRes/abA/abB/tau/imgAge/measDt`。
- `VideoForm` 不承载新控制数学。
  - 新的 target/filter/PID/calibration 逻辑应进入对应 owner。
  - 新的悬浮窗控件进入 `AiControlPanel`；新的 probe JSON step / JSONL 字段进入
    `AiControlProbeRunner`，并同步 `AI_UI_OWNERSHIP.md` 和 `AI_CONTROL_TEST_GUIDE.md`。

## 改动后检查清单

AI 控制链条或模型改完后，至少核对：

- 本文件的主链路是否仍然准确。
- `AI_SYSTEM_BOUNDARIES.md` 的短 ownership map 是否同步。
- `AI_CONTROL_PARAM_MODEL.md` 是否需要补公式、参数、调参背景或历史坑。
- `AI_CONTROL_TEST_GUIDE.md` 的 probe/log 字段是否因模型输出变化而需要更新。
- `QtScrcpy/QtScrcpy/ai/README.md` 是否还和当前 module owner 一致。
- `ai_control_live.log`、probe JSONL、overlay 状态字段是否能观察到新模型的关键状态。
- 任何新增保护层、补偿项或输出变换，都明确写出 owner、输入单位、输出单位和诊断字段。
