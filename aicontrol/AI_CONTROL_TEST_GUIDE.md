# AI 调控测试指引

Scope note:

- This file is the AI probe/test guide: probe startup, JSON steps, JSONL
  fields, AI live logs, calibration, aim, replay, and AI validation commands.
- Global agent workflow and role governance live in
  `../QtScrcpy/docs/REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md`.
- System-wide transport, render, timer, or Android-server triage notes should
  move to `../QtScrcpy/docs/` when they become general observability guidance.

本文件是 AI 调控自动测试、校准测试、日志采集和 probe JSON 维护入口。只要
AI 测试链路有改动，就同步更新这里；不要只改 `AGENTS.md` 或代码里的注释。

需要更新本文件的常见改动包括：

- `start_qtscrcpy_ai_control_probe.ps1` 的参数、默认值、启动环境变量或稳定 profile。
- `aicontrolproberunner.cpp` 支持的 probe step、字段名、调度语义或 JSONL 输出字段。
- AI 控制日志、识别日志、probe JSONL 的路径或字段含义。
- 校准、AI aim hold、reverse replay、raw view / view control 测试方式。
- 新增共享 probe 文件、分析脚本、测试输出目录或推荐命令。

## 当前文件分工

- `start_qtscrcpy_ai_control_probe.ps1`
  - 自动测试启动入口。
  - 负责清理旧 QtScrcpy 运行态、选择 keymap、设置 AI probe 环境变量，并使用当前稳定
    D3D11/TensorRT FP16 prepared-RGBA profile 启动 QtScrcpy。
  - 默认输出到 `aicontrol/test_runs/ai_control_probe_<timestamp>.jsonl`。
- `QtScrcpy/QtScrcpy/ui/aicontrolproberunner.cpp`
  - Qt 内部 probe 执行器。
  - 在设备连接后读取 `QTSCRCPY_AI_CONTROL_PROBE`，执行 JSON steps，并写 JSONL。
- `QtScrcpy/QtScrcpy/ui/dialog.cpp`
  - 设备连接成功后调用 `VideoForm::startAiControlProbeFromEnv(device)`。
  - 这里还有旧的通用 `QTSCRCPY_SCRIPT_PROBE` 触摸/keymap probe；它不是 AI 调控
    JSONL probe。
- `QtScrcpy/QtScrcpy/ui/videoform.cpp`
  - 写 `QtScrcpy/output/x64/RelWithDebInfo/ai_control_live.log`。
  - `VideoForm::startAiControlProbeFromEnv()` / `runAiControlProbeScript()`
    只保留兼容委托入口，实际 JSON step 调度在 `AiControlProbeRunner`。
  - probe 输出开启时，`VideoForm` 将实际 view-control delta 反馈交给
    `AiControlProbeRunner::recordViewControlDelta()`，由 runner 写
    `view_control_delta` JSON 行并保存 reverse replay 命令。
- Probe feedback rule:
  - `view_control_delta` feedback is emitted only when
    `QTSCRCPY_AI_CONTROL_PROBE_OUTPUT` is non-empty. Normal gameplay keeps
    free-look view deltas out of the UI/probe feedback path so high-rate
    diagnostic callbacks do not compete with render/input events.
  - Normal AI aim `view_delta` packets should appear as control-thread work,
    not as a per-tick `VideoForm`/UI-thread queue. If projection FPS falls
    while `recv/decode` stay healthy, first check that this path still goes
    `AiAimControlLoop -> Device::postAiViewControlDelta() -> Controller`.
    `Device` should coalesce same-session `view_delta` samples before one
    controller-thread dispatch; do not expect one Qt queued event per AI tick.
- Log gate rule:
  - Qt runtime messages from `qDebug`, `qInfo`, `qWarning`, `qCritical`, and
    `qFatal` are always appended to
    `QtScrcpy/output/x64/RelWithDebInfo/qtscrcpy_runtime.log`. This file is
    independent of tuning-mode gates and is the first place to check for
    startup, server, socket, decoder, renderer, and `qCritical` failures.
  - Normal gameplay launchers now clear stale log/probe variables and persistent
    logs stay off unless tuning mode is explicitly enabled.
  - Master switch: `QTSCRCPY_TUNING_MODE=1`.
  - AI box/recognition logs: `QTSCRCPY_TUNING_AI_BOX_LOG=1`, currently
    `ai_status_live.log` and D3D AI overlay timing rows.
  - Other diagnostics: `QTSCRCPY_TUNING_SYSTEM_LOG=1`, currently
    `ai_control_live.log`, `video_latency_live.log`, `transport_probe_live.log`,
    AI view-delta JSONL capture outside a dedicated probe, single-point trace,
    and Android server video/transport diagnostic files.
  - `QTSCRCPY_TRANSPORT_PROBE`, `QTSCRCPY_TIMER_DIAG_PROBE`,
    `QTSCRCPY_TOUCH_LIFECYCLE_PROBE*`, and `QTSCRCPY_SINGLE_POINT_*` are now
    legacy implementation details behind system-log tuning. Setting them alone
    is not enough for normal gameplay logs.
  - Recommended manual diagnostics launch:
    `powershell -NoProfile -ExecutionPolicy Bypass -File .\start_qtscrcpy_with_script.ps1 -Script sanjiaozhou.json -TuningMode -AiBoxLog -SystemLog`.
  - The AI floating panel exposes the same switches as log-only checkboxes:
    `调控模式`, `AI框框日志`, and `其他日志`. These must not be reused for AI
    model/control/PID/keymap settings.
  - `start_qtscrcpy_ai_control_probe.ps1` is a dedicated probe launcher. It
    sets tuning mode plus both log categories and clears unrelated stale timer,
    touch-lifecycle, and single-point probe switches.
- `QtScrcpy/QtScrcpy/ai/aivisionobserver.cpp`
  - Writes `QtScrcpy/output/x64/RelWithDebInfo/ai_status_live.log` through
    `diagnostics/asyncboundedlogwriter.*`. Status content stays compatible,
    but recognition/ingest threads must not do synchronous file append.

当前共享 probe：

- `aicontrol/probes/ai_snap_filter_lag_probe.json`
  - 用于测试快速 AI aim 吸附时 raw detections、tracked detections、filtered error 和
    real touch output 是否出现滞后、错位或过度预测。
  - 当前分析重点是 `errPx -> obsPx -> estPx -> touch.cmdPx`：`errPx` 是 raw selected
    target error，`obsPx` 是当前选中目标测量，`estPx` 是 alpha-beta/PID 输入。
    如果 `errPx/obsPx` 已经贴住目标但 `estPx` 明显滞后，优先查
    `AiControlRuntime` 滤波/预测参数，而不是改 PID 输出保护。
  - 流程是 pre-aim 采样、真实 aim hold、释放、`replay_ai_cmd_reverse` 反向复原视角、
    post-reverse 采样。
  - 重点检查 aim hold 期间 target 是否切到 `pred=true` 的旧 track；正常 target
    selection 不应让 tracker predicted/lost boxes 抢过当前观测。
  - 也要检查当前观测存在时是否还在靠 runtime lost prediction 维持旧目标；如果有观测
    candidate，target 应该来自当前观测。
  - overlay/control 输出里当前观测和 tracker lost prediction 不应混在一起；有 observed
    track 时，predicted/lost track 数应为 `0`。

当前仓库树内没有 `aicontrol/tools/analyze_ai_control_log.ps1`。如果后续新增共享
probe 或分析脚本，需要把文件路径、命令和字段说明补到本指引。

## 启动命令

推荐从仓库根目录运行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\start_qtscrcpy_ai_control_probe.ps1 -Probe <probe-json-path-or-inline-json> -Keymap sanjiaozhou.json
```

常用参数：

- `-Probe`
  - probe JSON 文件路径、文件名，或 inline JSON 字符串。
  - 文件名会按当前目录、QtScrcpy app 目录、workspace root、`aicontrol/probes` 搜索。
  - 当前可直接使用 `aicontrol/probes/ai_snap_filter_lag_probe.json`。
  - 脚本默认值是 `ai_recalibrate_then_aim_probe.json`，但当前仓库没有提交这个文件；
    使用默认值前必须先提供对应 JSON 或显式传入上面的共享 probe。
- `-Keymap`
  - 默认是 `gameforpeace.json`。
  - 普通三角洲验证建议显式传 `sanjiaozhou.json`。
- `-Serial`
  - 只有多设备或自动选择错误时传。
- `-Output`
  - 覆盖 JSONL 输出路径。
  - 不传时启动脚本会创建 `aicontrol/test_runs/ai_control_probe_<timestamp>.jsonl`。
- `-KeepExisting`
  - 不调用 `stop_qtscrcpy_runtime.ps1` 清理旧运行态。只在明确需要复用当前实例时用。

启动脚本会设置这些关键环境变量：

- `QTSCRCPY_BOOT_GAME_SCRIPT`
- `QTSCRCPY_BOOT_SERIAL`
- `QTSCRCPY_BOOT_START=1`
- `QTSCRCPY_KEYMAP_PATH`
- `QTSCRCPY_AI_CONTROL_PROBE`
- `QTSCRCPY_AI_CONTROL_PROBE_OUTPUT`

普通手测不要残留 `QTSCRCPY_AI_CONTROL_PROBE` 或
`QTSCRCPY_AI_CONTROL_PROBE_OUTPUT`，否则 QtScrcpy 连接设备后会自动跑 probe。
普通启动脚本会清掉这些变量。

## Probe JSON 格式

根对象常用字段：

```json
{
  "keymap": "sanjiaozhou.json",
  "activateKeymap": true,
  "output": "aicontrol/test_runs/example.jsonl",
  "steps": []
}
```

调度规则：

- 每个 step 用 `op`，也兼容 `type`。
- 如果 step 有 `atMs`，它是相对 probe 开始的绝对时间。
- 否则调度游标只会累加 `delayMs`。
- `watch.durationMs`、`view_control.durationMs`、`raw_relative.steps` 这些动作自己的持续时间
  不会自动推进后续 step 的调度游标；后续动作需要显式写 `delayMs` 或 `atMs`。

最小被动采样例子：

```json
{
  "keymap": "sanjiaozhou.json",
  "steps": [
    {"op": "set_ai", "detection": true, "control": true, "dryRun": true},
    {"op": "watch", "durationMs": 2000, "intervalMs": 100, "label": "passive"},
    {"delayMs": 2200, "op": "snapshot", "label": "passive_done"}
  ]
}
```

一次真实 aim hold 加 reverse replay 的骨架：

```json
{
  "keymap": "sanjiaozhou.json",
  "steps": [
    {"op": "set_ai", "detection": true, "control": true, "dryRun": false, "trigger": "RButton"},
    {"op": "calib", "action": "start"},
    {"delayMs": 3500, "op": "snapshot", "label": "after_calib"},
    {"op": "clear_ai_cmd_record"},
    {"delayMs": 200, "op": "aim", "held": true},
    {"delayMs": 1800, "op": "aim", "held": false},
    {"delayMs": 300, "op": "replay_ai_cmd_reverse", "recordedTiming": true, "signX": -1, "signY": -1}
  ]
}
```

支持的主要 step：

- `set_ai`
  - 字段：`detection`, `model`, `conf`, `control`, `dryRun`, `trigger`,
    `priority`, `gain`, `yGain`, `iGain`, `dGain`, `deadPx`,
    `filterResponse`/`fObs`, `predictionLead`/`fLead`,
    `lostPredictionFrames`/`fLost`, `rawObservation`/`rawObs`/`fRaw`。
  - 会更新 AI 面板暂存设置并触发配置变更。
  - `trigger` 支持规范值 `mouse:right`, `mouse:left`,
    `mouse:left+right`, `mouse:middle`, `mouse:x1`, `mouse:x2`,
    `key:shift`, `key:ctrl`, `key:alt`, `key:space`, `key:f`。其中
    `mouse:left+right` 是左右键组合吸附：只由第一个按下的按钮接管
    AI aim hold，两个按钮都抬起后才结束。
  - `filterResponse`、`predictionLead`、`lostPredictionFrames`、
    `rawObservation` 是 `AiControlRuntime` 的专家滤波/预测参数，不是
    touch/PID 输出参数。`rawObservation=true` 用于 raw-vs-filter A/B，对观测目标
    绕过 alpha-beta correction / lead prediction，并禁用 lost bridge。
- `set_ai` also accepts `aimCoexistWithFreeLook` / `coexist`. It defaults to
  the current panel value. `true` gives AI aim a fixed `POINTER_ID_AI_AIM`
  second finger while manual free-look/anchored-look keeps the normal slot;
  `false` restores the old exclusive AI handoff.
- Compatibility note: probe JSON still accepts `filterResponse` / `fObs` and
  `predictionLead` / `fLead`, but the normal raw-observation gameplay panel no
  longer exposes those as active tuning knobs. `lostPredictionFrames` / `fLost`
  is the panel `hold` count: with `rawObservation=true`, it enables the
  recognition-layer raw frame hold for N YOLO/recognition frames; `0` disables
  it. The current runtime still preserves existing raw-observation PID/control
  behavior.
- `watch`
  - 字段：`durationMs`, `intervalMs`, `label`。
  - 周期性写 `snapshot`。
- `snapshot`
  - 字段：`label`。
  - 写当前 overlay / track / control / touch 状态。
- `calib` / `calibration`
  - 字段：`action`，支持 `start`, `stop`, `abort`。
  - 启停 `AiCalibrationPulse`。
- `aim` / `aim_hold`
  - 字段：`held`。
  - `held=true` 会 arm AI aim 并启动高频控制 timer；`held=false` 会释放。
  - 没有自动 hold 时长；用后续 `delayMs` step 显式释放。
- After `held=false`, later queued `postAiViewControlDelta()` samples must not
  re-arm or move AI aim. In coexist tests, the `POINTER_ID_AI_AIM` relay finger
  must send `UP` at release; if `aimHeld=0` but the AI DOWN/UP pair is still
  unbalanced, treat that as a regression because the next manual free-look move
  can become a two-finger game-side gesture.
- During a held session, fresh no-target or stale overlay/image should pause
  output, reset control motion, and stop the high-rate timer until a
  target-bearing fresh overlay state returns. It must not be treated as trigger
  release and must not schedule the coexist relay finger for release while the
  hold is still active.
- Target reselection/reacquire is observable as `tgtEp` / `tgtChg` /
  `tgtRe` in `ai_control_live.log` and `targetEpoch` / `targetChanged` /
  `targetReacquired` in probe JSON. PID state should refresh on epoch changes,
  not on AI touch release/re-arm.
- Coexist cleanup regression checks:
  - hold/release AI while manual free-look is active, then move the mouse and
    verify the AI relay finger does not emit MOVE or steal manual free-look
    after `aimHeld=0`
  - change/reload the keymap or stop/start custom mode while a hold was
    recently active; `Controller::updateScript()` must run
    `releaseAllTouchesForReset()` before replacing `InputConvertGame`
  - close the projection or clear the AI device latch and verify
    `VideoForm::releaseAiTouchControl()` disarms the loop, not just releases
    the downstream touch session
  - in transport probe logs, `AI_AIM_TOUCH` DOWN/UP pairs should balance at the
    trigger release edge. The only acceptable delay is a retry when the frame
    was invalid when UP was first requested, and the local touch state must stay
    present so the next cleanup can retry.
  - cleanup/teardown paths may call `setAiAimTouchActive(false, 0, ...)`; that
    zero session id is intentional and should release any lingering AI contact
    instead of being filtered as a stale session.
- `clear_ai_cmd_record`
  - 清空 reverse replay 使用的 AI command 记录。
- `replay_ai_cmd_reverse`
  - 字段：`intervalMs`, `maxSamples`, `scale`, `signX`, `signY`,
    `recordedTiming`, `aggregate`, `aggregateSteps`, `settleMs`。
  - 当前默认 sign 是 `(-1, -1)`，因为 AI aim 和 reverse replay 都走同一套
    free-look view-delta 语义。
- `raw_relative` / `raw_view`
  - 字段：`dx`, `dy`, `steps`, `intervalMs`。
  - 通过 `IDevice::mouseRawRelativeEvent()` 送 raw mouse 相对运动，适合和普通
    free-look/keymap 行为对比。
- `view_control`
  - 字段：`dxPx`, `dyPx`, `steps`, `intervalMs`, `durationMs`。
  - 目标是屏幕像素位移；有可用 `calibB` 时用 `B^-1` 转 touch norm，否则用
    fallback scale。
  - 输出会标记 `tracker: observation_only`；这些位移只用于诊断和控制输出，不喂给 tracker。
- `view_control` explicitly arms AI aim before posting view deltas and releases
  it at `view_control_done`; `postAiViewControlDelta()` is not an implicit arm
  entry. The normal AI loop uses non-zero session ids; legacy/sessionless probe
  steps use the default id `0` but still require the explicit arm bracket.
- `keymap_active`
  - 字段：`active`。
  - 开关当前自定义 keymap。
- `ai_touch`
  - legacy 诊断入口。普通 AI aim 不应走直接 AI pointer。
  - This path posts exactly the requested direct touch event and must not arm
    `setAiAimTouchActive()` or create the coexist relay finger.

## JSONL 输出怎么看

probe JSONL 是一行一个紧凑 JSON，每行都有：

- `type`
- `tMs`
- `wallTime`

常见 `type`：

- `start`
- `keymap` / `keymap_not_found`
- `set_ai`
- `snapshot`
- `calib`
- `aim`
- `raw_relative_start` / `raw_relative_done`
- `view_control_start` / `view_control_done`
- `view_control_delta`
- `replay_ai_cmd_reverse_start` / `replay_ai_cmd_reverse_done`
- `unknown_op`

`snapshot` 里的关键字段：

- `rawDet`, `rawDetections`
  - YOLO 原始观察加 raw frame-hold 后处理，最多输出前 12 个。
  - `rawDet` 仍是真实 YOLO 原始观察数量；`rawDetections[*].hold` /
    `holdAge` 标记这一行是否来自补针器。
- `trackCount`, `tracks`, `detections`
  - tracker 输出，包含 `trackId`, `label`, `conf`, `miss`, `hit`, `pred`,
    `vel`, `rect`。
- `control`
  - AI 控制估计，包括 `enabled`, `dryRun`, `hasTarget`, `trackId`, `errPx`,
    `obsPx`, `obsJ`, `obsA`, `obsD`, `estPx`, `velPxS`, `accPxS2`, `abRes`,
    `abA`, `abB`, `fObs`, `fLead`, `fLost`, `fRaw`, `tau`, `imgAge`, `measDt`。
    Raw-observation live logs suppress inactive alpha-beta/lead fields, but
    probe snapshots keep these keys for compatibility.
  - `obsPx` 是 selected-target measurement；`obsJ` 是 raw observation 相对上一
    测量的跳变量。当前模型下 `obsA` 通常应为 `1.0`，`obsD` 通常应为 `0`。
- `touch`
  - touch/PID 输出，包括 `active`, `normPos`, `lastStepNorm`, `estMismatch`,
    `tickReqMs`, `tickDtMs`, `pidI`, `pidD`, `matrix`, `matrixDet`,
    `applyScale`, `cmdPx`, `bound`, `suppress`。
  - `touch.sidecar` 来自实际 free-look contact state，包括 `active`,
    `handoffPending`, `vHat`, `xi`, `phi`, `conf`, `Lf`, `Ls`, `n`, `area`,
    `rho`, `chi`, `psi`。它是 AI/manual free-look handoff 连续性诊断，
    不是 PID 几何输入。
  - `touch.sidecar.handoffPending` 只应在固定 `150ms` free-look latent
    handoff 窗口内为真；超过窗口后应按 `false` 分析。

`view_control_delta` 行来自真实 free-look / AI view-control 输出反馈，包含：

- `touchNorm`
- `displacementPx`
- `matrix`
- `elapsedUs`
- `startNs`, `endNs`
- `tracker: observation_only`

这些行只用于分析 raw-vs-track、控制输出和 reverse replay，不代表 tracker 有控制位移输入。
They are probe-output gated. If reverse replay or view-control analysis needs
fresh `view_control_delta` rows, launch with
`QTSCRCPY_AI_CONTROL_PROBE_OUTPUT=<jsonl path>`. If that variable is empty,
touch output still runs, but normal free-look/AI gameplay does not feed those
high-rate diagnostic deltas back to `VideoForm`.

## Live 日志

两个 live log 都是 append-only，文件会很大。分析当前测试时优先使用本轮 probe JSONL；
如果必须看 live log，要记录本轮开始时间，避免把旧行当成本轮结果。

- `QtScrcpy/output/x64/RelWithDebInfo/ai_control_live.log`
  - The line format is unchanged, but the append is now queued through
    `QtScrcpy/QtScrcpy/diagnostics/asyncboundedlogwriter.*` so the AI control
    timer path does not synchronously open/append/flush the file.
  - AI 控制、PID、校准、trigger、target lock、`stepNorm`、`cmdPx`、
    `tickReqMs/tickDtMs`、`err/obs/est`、`obsJ/obsA/obsD`、
    `abRes/abA/abB`、`fObs/fLead/fLost/fRaw`、
    raw-observation mode keeps live logs focused on active `err/obs/est` and
    `fLost/fRaw` while probe JSON retains compatibility keys,
    free-look sidecar `flAct/flHo/flLf/flLs/flN/flA/flRho/flChi/flPsi/flXi`
    等，其中 `flHo` 对应固定 `150ms` latent handoff 窗口。
- `QtScrcpy/output/x64/RelWithDebInfo/ai_status_live.log`
  - AI 识别 profile、模型、推理耗时、rawDet、track 数、best target 等。
- D3D overlay A/B switch:
  - Set `QTSCRCPY_AI_DISABLE_D3D_OVERLAY=1` before launching QtScrcpy to
    keep AI detection/control state updates active but skip the D3D AI
    boxes/target overlay upload/render path.
  - Use it together with AI-box/system log tuning
    (`-TuningMode -AiBoxLog -SystemLog`) when checking whether
    `AI_LOOP_PROBE tickGapAvgMs` slowing down is caused by the display
    overlay path. The log should include
    `client d3d11-ai-overlay disabled=1`, and `client d3d11-present` should
    show no D3D overlay upload frames in that mode.
- `TOUCH_LIFECYCLE_PROBE owner=... pointerId=... action=DOWN|UP|CANCEL slot=... active=...`
  - With system-log tuning (`-TuningMode -SystemLog`), desktop touch owner lifetimes are
    recorded in `QtScrcpy/output/x64/RelWithDebInfo/transport_probe_live.log`.
    Use these rows to identify which owner failed to emit a matching
    `UP`/`CANCEL`.
  - High-rate `MOVE` rows are disabled by default. Enable them only for a short
    tuning-mode repro with `QTSCRCPY_TOUCH_LIFECYCLE_PROBE=full` or
    `QTSCRCPY_TOUCH_LIFECYCLE_PROBE_MOVES=1`; those legacy switches require
    `QTSCRCPY_TUNING_MODE=1` plus `QTSCRCPY_TUNING_SYSTEM_LOG=1`.
- `QtScrcpy/output/x64/RelWithDebInfo/video_latency_live.log`
  - Current `client decode` lines include
    `newFrameQueueAvgMs/MaxMs` and `onNewFrameCostAvgMs/MaxMs`. Use them to
    distinguish "decoder produced frames but Qt queued delivery is late" from
    "UI-thread frame callbacks are expensive".
  - Stream-stop lifecycle rows are also written here:
    `demuxer recv header short`, `demuxer recv payload short`,
    `demuxer thread stopping`, `device disconnect source=stream_stop`,
    `device disconnect source=server_stopped`, and
    `videoform close ... afterDeviceDisconnect=<0|1>`. Use these rows to
    separate "Android/video socket ended first" from "desktop cleanup closed
    the projection". These rows are diagnostic only and must not change AI
    control math.
  - 投屏开始花屏、延迟、越用越粘时先看这个，再判断是不是 AI 控制问题。
  - 正常 AI 调控手测应是 `renderExpired=0`，也就是实时最新帧路径。
  - `renderExpired=1 queue=<n>` 表示桌面解码/渲染在 FIFO 保留旧帧；如果
    `queue` 接近 `17~18`，即使 FPS 看起来很高，用户看到的也可能是旧画面。
  - `RenderExpiredFrames=1` 只用于明确的 no-drop/吞吐量对照，不用于普通吸附调参。
  - `client decode` 现在还带 `offers`, `skippedOffers`, `emits`,
    `onNewFrame`, `onNewFrameGapMaxMs`, `queueMax`,
    `newFrameQueueAvgMs/MaxMs`, `onNewFrameCostAvgMs/MaxMs`。如果接收/解码高但
    GPU/render 低，用这些字段区分是 decoder 已产出但 queued `newFrame`
    没及时消费，还是源头就没产出帧。
  - `client gpu-frame` 现在还带 `gapAvgMs`, `gapMaxMs`, `idDeltaMax`，
    用来确认 `VideoForm::onGpuFrame()` 的实际回调间隔。
- `QtScrcpy/output/x64/RelWithDebInfo/transport_probe_live.log`
  - Desktop transport/timer probe lines are written through the bounded async
    writer in `QtScrcpy/QtScrcpy/diagnostics/asyncboundedlogwriter.*`, not by
    synchronous `QFile` open/append/flush on the UI or AI timer hot path. Under
    pressure, non-forced lines may be dropped and summarized as
    `ASYNC_LOG_DROPPED lines=<n>`; forced lifecycle lines are retained by
    dropping older queued lines first.
  - `AI_PIPELINE_PROBE ...` is written here by
    `QtScrcpy/QtScrcpy/ai/aivisionobserver.cpp` when tuning mode and
    system-log diagnostics are enabled. It reports the AI session id,
    `queued/coalesced/processed` GPU-frame counts, `accepted/published`
    AI-job counts, `pendingGpu/pendingPrepared`, `workerBusy`,
    `droppedBusy/droppedPending/droppedInterval`, plus
    `deviceExecId` and `d3dPath`.
  - Read `AI_PIPELINE_PROBE` together with `ai_status_live.log`:
    if probe counters keep advancing while `ai_status_live.log` sequence/output
    stalls, the stall is inside the AI worker/inference path; if
    `pendingPrepared` or the drop counters spike first, the stall is earlier
    in AI frame publish/preprocess backpressure.
  - In dual-stream diagnosis, compare `AI_PIPELINE_PROBE deviceExecId=...`
    against `client d3d11-present deviceExecId=...` in the same
    `transport_probe_live.log`. They should differ for the hidden AI stream
    versus the UI/control stream; if they match, you are on a same-device path
    or a fallback path and should expect serialization.
  - `QtScrcpy/QtScrcpy/ui/dialog.cpp` now logs
    `ai bridge control-context source=snapshot blockingUi=0` (or `fallback`)
    to `transport_probe_live.log` under system-log tuning. The AI bridge must
    not reintroduce a `BlockingQueuedConnection` UI round-trip for control
    context reads.
  - Windows custom-keymap gameplay now acquires 1ms timer resolution only
    while the projection is actively grabbed for gameplay. Use
    `QTSCRCPY_GAMEPLAY_TIMER_RESOLUTION_1MS=0` for an opt-out A/B against the
    old default. This scoped gameplay path is separate from the
    process-lifetime diagnostic switch `QTSCRCPY_TIMER_RESOLUTION_1MS=1`.
  - 启动 Qt 前设置 `QTSCRCPY_TRANSPORT_PROBE=1` 时写入 transport/render/control
    probe；只做空 timer A/B 时，`QTSCRCPY_TIMER_DIAG_PROBE=1` 或
    `QTSCRCPY_TIMER_RESOLUTION_1MS=1` 也会向同一文件写入 timer diagnostic 行。
  - 用来拆分桌面端 GPU present、overlay upload 和控制 socket 写入耗时。
  - 关键行包括：
    - `client d3d11-present ... presentAvgMs=... overlayUploadAvgMs=...`
      - D3D11 overlay upload 还会拆出
        `overlayRasterAvgMs/MaxMs`, `overlayMapAvgMs/MaxMs`,
        `overlayCopyAvgMs/MaxMs`, `overlayRecreates`。
        如果同一组 `Kp/Ki/Kd/fObs/fLead/fRaw` 下，刚启动和运行一段时间后的
        AI aim 体感不同，先把这些字段和
        `client ui-frame ... totalMaxMs=...`, `imgAge`, `boxDrawDt`
        放在同一时间段对照，再判断是否需要怀疑 PID、滤波器或 sidecar 状态。
    - `client gl-present ... uploadAvgMs=... presentAvgMs=...`
    - `AI_LOOP_PROBE ticks=... controlAllowed=... advanced=... staleOverlay=... staleImage=... noTarget=... overlayAgeMaxMs=... tickGapAvgMs=... tickGapMaxMs=...`
      - 只在 `QTSCRCPY_TRANSPORT_PROBE=1` 时写入。
      - 用 `advanced` / `ticks` 看高频 AI timer 是否真的在推进控制；
        用 `overlayAgeMaxMs` 对照 `boxDrawDt` / `imgAge`，判断越用越粘
        是视觉反馈变旧，还是 PID/滤波参数本身的问题。
    - `AI_TICK_COST samples=... advanceAvgUs=... driveAvgUs=... logAvgUs=... intervalAvgUs=... totalAvgUs=...`
      - 拆分 `AiAimControlLoop::onTimer()` 内部耗时。若 `tickGapAvgMs`
        变大但这些耗时仍很小，说明问题在 Qt 事件循环调度，而不是 AI
        timer 回调里的控制数学。
    - `MAIN_EVENT_PROBE awake=... block=... wakeGapAvgMs=... sleepAvgMs=... activeAvgMs=... heartbeatGapMs=...`
      - Qt 主线程 event dispatcher 探针，来自 `aboutToBlock` / `awake`。
        用来判断高频 AI/free-look timer 变慢时，主线程是睡眠等待过长
        (`sleepAvg/MaxMs` 变大)，还是醒着处理事件过长 (`activeAvg/MaxMs` 变大)。
        `heartbeatGapMs` 是 1 秒汇总 timer 的实际间隔；如果它也明显漂移，
        说明主事件循环整体调度已经受影响。
    - `QT_EMPTY_TIMER_PROBE intervalMs=... ticks=... gapAvgMs=... gapP95Ms=... gapP99Ms=... over6Ms=... over10Ms=...`
      - 只在启动 Qt 前设置 `QTSCRCPY_TIMER_DIAG_PROBE=1` 时写入。
      - 这是 `QtScrcpy/QtScrcpy/diagnostics/timerdiagnosticprobe.*` 里的
        空主线程 `Qt::PreciseTimer` 诊断，不调用 AI、touch、renderer 或 socket
        控制路径。
      - 用来和 `AI_LOOP_PROBE` / `FREELOOK_TIMER_PROBE` 对齐。如果空 timer
        也从约 `3ms` 漂到 `7~10ms`，优先怀疑 Qt/Windows timer 唤醒或主事件
        分发，而不是 AI/PID 控制数学。
      - 可选 `QTSCRCPY_TIMER_DIAG_INTERVAL_MS=<ms>` 覆盖默认 `3ms`。
    - `QT_TIMER_RESOLUTION_PROBE requestMs=1 active=...`
      - 只在 Windows 上设置 `QTSCRCPY_TIMER_RESOLUTION_1MS=1` 时写入。
      - 这是 timer-resolution A/B 验证开关，会在进程生命周期内调用
        `timeBeginPeriod(1)`，退出时恢复。只用于定位 timer coalescing /
        resolution 问题，不用于普通手测启动。
    - `GAMEPLAY_TIMER_RESOLUTION_PROBE requested=... active=... refs=... result=...`
      - 记录 scoped Windows gameplay timer-resolution lease，它跟随
        custom-keymap cursor grab 状态启停。
      - 做普通自由视角 A/B 时，用
        `QTSCRCPY_GAMEPLAY_TIMER_RESOLUTION_1MS=0` 关闭这个默认修复路径；
        不要拿 `QTSCRCPY_TIMER_RESOLUTION_1MS=1` 去替代，因为后者会把
        1ms resolution 固定到整个进程生命周期。
    - `PROCESS_RESOURCE_PROBE privateMB=... workingMB=... handles=... gdi=... user=... threads=... cpuTotalPct=...`
      - Windows 进程资源快照。手感随时间变粘且闲置不恢复时，和
        `AI_LOOP_PROBE` / `FREELOOK_TIMER_PROBE` 同时间段对齐，看是否存在
        内存、句柄、GDI/USER 对象、线程数或进程 CPU 单调爬升。
    - `AI_DRIVE_COST samples=... configAvgUs=... tuningAvgUs=... driverAvgUs=... callbackAvgUs=... postAvgUs=... totalAvgUs=...`
      - 拆分一次真实 AI view-delta 输出从配置读取到
        `postAiViewControlDelta()` 的耗时。
    - `CTRL_PROBE ai_delta_post samples=... queued=... direct=... avgUs=... maxUs=...`
      - 判断 AI 视角 delta 是跨线程排队，还是直接在 controller 线程执行。
    - `FREELOOK_ENQUEUE_PROBE samples=... timerActive=... timerStarted=... pendingMax=... costAvgUs=... costMaxUs=...`
      - 观察 AI/manual free-look delta 进入 `InputConvertGame` 的排队状态。
    - `UI_MOUSE_INGRESS_PROBE kind=qt_move|raw_relative samples=... gapAvgMs=... gapMaxMs=... deltaAvg=... deltaMax=...`
      - 观察 GUI 线程鼠标输入进入自由视角前的节奏。
      - `kind=qt_move` 是默认 Qt `mouseMoveEvent` 路径；
        `kind=raw_relative` 是显式开启 raw mouse A/B 时的 `WM_INPUT` 路径。
      - 把它和 `FREELOOK_ENQUEUE_PROBE` 一起看，可以区分“GUI 线程已经把
        输入合并/拖稀了”还是“下游 controller/free-look timer 才开始排队”。
    - `RAW_INPUT_SERVICE status=enabled|fallback|disabled serial=...`
      - Windows custom-mode raw input receiver state. `enabled` means the
        hidden-HWND `RawInputService` is active; `fallback` means the old
        `VideoForm::nativeEvent(WM_INPUT)` path is handling raw input.
      - Set `QTSCRCPY_MANUAL_RAW_INPUT_SERVICE=0` only for A/B fallback tests.
    - `MANUAL_CONTROL_PLANE_PROBE samples=... accepted=... dropped=... gen=... custom=... focus=... deltaAvg=... deltaMax=... frame=... show=...`
      - Written from `ManualControlPlane` on `ScriptInputThread`, not from the
        UI thread. Use it to confirm hidden raw input is still arriving and to
        detect stale generation drops after custom exit, stop service, focus
        loss, or reset.
    - `AI_UI_QUEUE_PROBE displayIn=... displayPosted=... displayCoalesced=... displayDelivered=... displayPending=... logIn=... logPosted=... logCoalesced=... logDelivered=... logPending=...`
      - Written by `VideoForm` when AI overlay display states or AI control
        diagnostic-log states cross into the UI thread. Under heavy recognition
        or aim logging pressure, `displayCoalesced` / `logCoalesced` may rise,
        but `displayPending` / `logPending` should not stay stuck and process
        memory should not climb monotonically. If decode/recv stay healthy
        while UI FPS falls, check this line beside `PROCESS_RESOURCE_PROBE`.
    - `FREELOOK_TIMER_PROBE samples=... gapAvgMs=... gapMaxMs=... modelElapsedAvgMs=... pendingMax=... stepMax=... costAvgUs=... costMaxUs=...`
      - 观察下游 free-look continuous timer 是否和 AI control thread 一起变慢。
        手感变粘时同时看它和 `AI_LOOP_PROBE`，区分是 AI control thread、
        free-look timer、controller/socket 排队，还是更广的进程调度压力。
    - `CTRL_PROBE qt_socket ... maxBytesToWriteAfter=... shortWrites=...`
      - Desktop control socket writes now run on the dedicated
        `qsc-control-socket-<serial>` thread. Service start/stop should bracket
        this with `CTRL_PROBE socket_thread status=started|stopped serial=...`.
        During high-rate coexist tests, rising `qt_socket` volume should not by
        itself correlate with `client ui-frame` / `client gpu-frame` collapse.
- `QtScrcpy/output/x64/RelWithDebInfo/video_latency_live.log`
  - With `QTSCRCPY_TRANSPORT_PROBE=1`, this log also includes
    `client ui-heartbeat ticks=... driftAvgMs=... driftMaxMs=... intervalMs=16`.
    Use it to confirm whether the Qt UI thread itself is being delayed while
    decode/GPU callbacks still look healthy.
  - 设置 `QTSCRCPY_TRANSPORT_PROBE=1` 后，还会额外写入桌面上层 UI frame 聚合：
    `client ui-frame ... updateTexturesAvgMs=... totalAvgMs=...`。
  - 分析显示链路时把它和 `transport_probe_live.log` 的
    `client d3d11-present` / `client gl-present` 放在同一时间段一起看。
- `/data/local/tmp/qtscrcpy_transport_probe.log`
  - Qt 以 `QTSCRCPY_TRANSPORT_PROBE=1` 启动时，server startup 会自动创建
    `/data/local/tmp/qtscrcpy_transport_probe_on`，并在 scrcpy server 启动前清掉上一轮
    Android probe log。没有该环境变量时会移除 flag，避免普通会话误开高频日志。
  - 投屏卡死后先读取这个文件，再启动下一轮带 probe 的服务；新的 probed startup
    会故意清掉旧 Android 日志，保证下一轮时间线干净。
  - 只在 Android 端 flag 文件存在时写入：
    `adb shell touch /data/local/tmp/qtscrcpy_transport_probe_on`
  - 关闭：
    `adb shell rm /data/local/tmp/qtscrcpy_transport_probe_on`
  - 读取：
    `adb shell cat /data/local/tmp/qtscrcpy_transport_probe.log`
  - 用来拆分 Android 编码输出、ADB/socket 写出、控制消息解析/注入、UHID 写入耗时。
  - 关键行包括：
    - `TRANSPORT_PROBE heartbeat`
    - `VID_PROBE codec_dequeue_begin ...`
    - `VID_PROBE codec_dequeue_end ... id=... waitUs=...`
    - `VID_PROBE codec_get_output_begin ...`
    - `VID_PROBE codec_get_output_end ... null=...`
    - `VID_PROBE codec_out ... dequeueWaitUs=... outputGapUs=... writeUs=...`
    - `VID_PROBE codec_release_begin ...`
    - `VID_PROBE packet_write_begin ...`
    - `VID_PROBE packet_write ... headerUs=... payloadUs=... totalUs=... ptsDeltaUs=...`
    - `CTRL_PROBE recv_begin ... readStartNs=...`
    - `CTRL_PROBE recv_type ... type=... waitTypeUs=...`
    - `CTRL_PROBE recv ... interArrivalUs=... waitTypeUs=... parseUs=...`
    - `CTRL_PROBE phase ... phase=dispatch_begin ...`
    - `CTRL_PROBE touch_begin/touch_lock_wait/touch_lock_acquired/touch_reports/touch_done ...`
    - `CTRL_PROBE touch_flush_begin/touch_flush_lock_acquired/touch_flush_done ...`
    - `CTRL_PROBE inject ... injectUs=...`
    - `UHID_PROBE open_begin/open_fd/create_write_begin/create_write_end/open_end ...`
    - `UHID_PROBE write_begin ...`
    - `UHID_PROBE write ... writeElapsedUs=... shortWrite=...`
  - 卡死时重点看最后一个没有配对完成行的阶段标记：
    `codec_dequeue_begin` 后没有 `codec_dequeue_end` 表示 MediaCodec 输出等待没返回；
    `codec_dequeue_end` 后没有 `codec_get_output_end` 表示 output buffer 获取没返回；
    `packet_write_begin` 后没有 `packet_write` 表示视频 socket 写没返回；
    `CTRL_PROBE recv_begin` 后没有 `CTRL_PROBE recv_type` 表示控制流等 type byte；
    `CTRL_PROBE recv_type` 后没有 `CTRL_PROBE recv` 表示控制包 body 读取/解析卡住；
    `touch_lock_wait` 后没有 `touch_lock_acquired` 表示触控锁被别的触控工作持有；
    `UHID_PROBE open_begin/create_write_begin` 后没有对应完成行表示 `/dev/uhid`
    打开或创建事件写入没返回；
    `UHID_PROBE write_begin` 后没有 `UHID_PROBE write` 表示 `/dev/uhid` 写没返回。
    transport probe 自带 heartbeat/flush 线程，所以线程写完 begin 后即使阻塞，
    begin 行也应尽量落盘。
  - 这是高频观测探针，普通调参不要常开。读取这些日志时只判断链路瓶颈，不顺手改
    AI/PID/target selection/renderer queueing/control socket cadence。

如果新增 log analyzer，必须在本文件补充：

- 脚本路径。
- 输入 log。
- 是否会启动 QtScrcpy 或发触摸事件。
- 推荐命令。
- 输出指标和误判边界。

## 测试边界和坑

- 不要覆盖 `QtScrcpy/keymap/sanjiaozhou.json` 来跑 probe。需要临时 keymap 时放到单独
  probe/keymap 文件。
- Windows raw mouse A/B sessions use a persistent hidden-HWND
  `RawInputService` thread. Custom/focus changes register or unregister raw
  input on that thread; they should not create/join the thread on every
  transition.
- Windows raw mouse A/B sessions post `WM_INPUT` relative packets individually
  into `ManualControlPlane`, then coalesce pending deltas at the
  `Device::postManualRawRelativeDelta()` controller boundary before forwarding
  one accumulated delta to the normal `mouseRawRelativeEvent()` path. While raw input is registered, Qt position
  `mouseMoveEvent` movement is ignored for keymap free-look so raw and Qt
  deltas cannot double-count the same physical mouse movement.
- raw-view 和 AI-aim 测试尽量分开。raw view 会先改变场景，后续 AI aim 结果可能变成
  target-loss 或场景变化，而不是 tracker/PID 证据。
- 会移动相机/视角的动作要安排 reverse 或恢复动作，否则后续固定目标可能离开视野。
- active probe 会真实调用内部控制接口；普通手动会话不要带 probe 环境变量。
- `AiTrackTracker` 当前是 observation-only。不要把 AI aim、manual free-look、
  `cmdPx`、`view_control_delta` 重新接回 tracker。
- 校准 `B` 用 raw pre/post YOLO error delta；filtered estimate 只做稳定性参考。
- `aim` step 只模拟 AI trigger hold 的 owner 状态，不等同于 OS 鼠标右键事件。
- `watch` 和 `snapshot` 只采样当前 Qt 内部状态，不保证 detector 已经产生新帧；需要
  观察新 YOLO 结果时，给足 `delayMs` 或用多个 watch 样本。

## 改动后检查清单

AI 测试相关代码改完后，至少核对：

- 本文件里的命令还能启动。
- `QTSCRCPY_AI_CONTROL_PROBE` 搜索路径和默认输出路径仍然准确。
- 所有新增/删除/改名的 probe step 都在“支持的主要 step”里更新。
- JSONL `snapshot.control` / `snapshot.touch` 字段说明和代码一致。
- live log 字段说明和 `ai_control_live.log` / `ai_status_live.log` 实际输出一致。
- `AGENTS.md` 仍只保留入口和维护规则，详细测试说明以本文件为准。

## Live box coordinate fields

`QtScrcpy/output/x64/RelWithDebInfo/ai_control_live.log` includes extra box
diagnostics whenever the current control state has a target:

- `boxT cx,cy,w,h`: control target rectangle in frame pixels, from
  `AiControlDryRunState::targetRect`. It should follow the selected tracked
  detection immediately even in normal filtered mode; filtering/prediction is
  for `filteredErrorPx`, not for moving this geometry.
- `boxTrk cx,cy,w,h`: tracked overlay detection matched by `targetTrackId`
  when present, otherwise the nearest tracked detection to `boxT`.
- `boxTrkV vx,vy`: tracked box velocity in pixels per second.
- `boxTrkMiss`: tracker missed-frame count for the matched tracked box.
- `boxTrkPred`: `1` when the matched tracked box is a tracker predicted/lost
  box, otherwise `0`.
- `boxDraw cx,cy,w,h`: the actual track rectangle that the overlay would draw
  after repaint-time velocity extrapolation.
- `boxDrawDt`: milliseconds of repaint-time extrapolation applied to
  `boxTrk`.
- `boxRaw cx,cy,w,h`: nearest raw YOLO observation to `boxT` in frame pixels.
- `boxRawLabel`, `boxRawCls`, `boxRawConf`: raw observation identity fields.
- `boxRawHold`: present when the nearest raw box came from the raw frame-hold
  layer; value is the hold age in recognition frames.
- `boxRawDist`: center distance from `boxRaw` to `boxT`, in pixels.
- `boxRawIou`: normalized-rectangle IoU between `boxRaw` and `boxT`.
- `boxRawDrawDist` / `boxRawDrawIou`: nearest raw observation compared with
  `boxDraw`, so screenshots can separate raw-model lag from overlay/tracker
  draw extrapolation.

Use these fields for raw-vs-track-vs-control box jitter analysis together with
`err/obs/est`. If `boxRaw` is stable but `boxTrk` runs ahead, inspect tracker
prediction. If `boxRaw` and `boxDraw` stay close but `boxT` lags by tens of
pixels, inspect `AiControlRuntime` geometry/error coupling before touching PID
output behavior. If `boxT` is correct but `est` lags, inspect alpha-beta
tuning.
The on-screen overlay draws raw YOLO boxes as thin dashed boxes, tracked boxes
as class-colored boxes, and the control target as the cyan/yellow aim box.

## Control-Thread Validation Notes

Current AI recognition/control fanout is split from projection rendering:

- `AiVisionObserver` emits raw recognition `AiOverlayState`.
- `AiRecognitionStateHub` runs on `AiControlThread`; it feeds
  `AiAimControlLoop::updateOverlayState()` with an
  `AiControlSemanticPacket` (`AiOverlayState + ControlSemanticsContext`) and
  then queues the display-ready overlay state to `VideoForm::setAiOverlayState()`.
  The cross-thread recognition hop is latest-state/coalesced; a slow
  `AiControlThread` should drop older pending recognition states instead of
  accumulating one full `AiOverlayState` event per inference result.
- `VideoForm::setAiOverlayState()` is display-only. It should not advance the
  AI target filter, PID state, or high-rate touch cadence.
- `VideoForm` publishes snapshots for active device, control-semantic context,
  PID tuning, and calibration state. High-rate control ticks must read those
  snapshots through `AiAimControlLoop`, not UI widgets.
- When debugging AI/control ownership drift, verify that
  `VideoForm::currentControlSemanticsContext()` returns the expected
  `controlFrameSize`, host-input size, and generation for the active
  projection before tuning PID or touch output.

When testing sticky aim or time-dependent control feel, compare these groups:

- `AI_LOOP_PROBE tickGap*`, `tickReqMs`, and `tickDtMs` for AI control-thread
  cadence.
- `FREELOOK_TIMER_PROBE` and `CTRL_PROBE ai_delta_post/qt_socket` for the
  downstream controller/socket/free-look leg.
- `client d3d11-present`, `client ui-frame`, `imgAge`, and `boxDrawDt` for
  projection/render delay.

If projection present/render stalls but `AI_LOOP_PROBE` remains near the target
cadence, the control thread is isolated and the issue is visual latency. If
`AI_LOOP_PROBE` and `FREELOOK_TIMER_PROBE` both drift while callback cost stays
small, investigate controller/socket/process scheduling pressure before
changing tracker, target selector, alpha-beta, or PID math.

`GpuVideoFrame` now carries `qsc::VideoFrameLease` so D3D11 zero-copy consumers
can keep an `AVFrame` reference while async work is pending. Keep this in any
zero-copy probe coverage; do not pass bare `ID3D11Texture2D*` across async
boundaries without a lease.

Live diagnostic log producers use the bounded async writer in
`QtScrcpy/QtScrcpy/diagnostics/asyncboundedlogwriter.*`. Under pressure normal
high-rate rows may be dropped and reported as `ASYNC_LOG_DROPPED`; forced
boundary rows should still be preserved.
`AiAimControlLoop` throttles non-forced live-log callbacks before they reach
`VideoForm`; discarded ticks must not call blocking snapshot helpers such as
`touchSnapshot()`.
