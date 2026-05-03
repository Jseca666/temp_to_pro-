# AI UI Ownership

This note is the handoff for AI floating-panel UI and AI probe JSON plumbing.
Update it in the same round when panel controls, panel persistence, probe steps,
or probe JSONL fields change.

## Current Owners

- `QtScrcpy/QtScrcpy/ui/aicontrolpanel.h/.cpp`
  - Owns the standalone AI floating settings window.
  - Owns panel construction, expand/collapse, drag handling, model picker,
    confidence/control/dry-run/trigger editors, PID editors, filter/prediction
    expert editors, the `共存自由视角` arbitration checkbox, target-priority
    list UI, status text, and panel geometry. The trigger dropdown may expose
    grouped values such as `mouse:left+right`, but the button latch/state
    machine remains in `VideoForm`.
  - Owns the log-control widgets `调控模式`, `AI框框日志`, and `其他日志`, but
    these are runtime diagnostics gates only. They must update
    `diagnosticsloggate` in-process state and must not mutate control settings,
    sensitivity, PID, or persisted AI panel history. Do not implement these
    toggles by changing process environment variables after startup; render,
    AI, and control threads may read the same gate concurrently.
  - PID editors keep lower bounds only. `QDoubleSpinBox` still receives
    `std::numeric_limits<qreal>::max()` as its required numeric maximum; this
    is not a PID tuning cap.
  - The normal panel hides legacy `obs` / `lead` alpha-beta knobs while keeping
    their widgets and persisted values alive for compatibility. The visible
    `hold` control uses the persisted `lostPredictionFrames` value as the
    raw-observation frame-hold count; `0` disables it. This does not change PID,
    sensitivity, or touch-output math.
  - Emits `configChanged`, `triggerChanged`, and `calibrationRequested`.
  - Owns the dual-video-stream parameter section and presets. These controls
    are resource scheduling only: AI vision stream enable/max-size/fps/bitrate
    and UI/control stream fps/bitrate. `UI/control stream` max-size is locked
    at `1280` because it is the control semantic baseline. They must not
    change keymap, PID, free-look sensitivity, target priority, or touch
    semantics.
  - Emits `geometryChanged` when the floating window moves/resizes/shows/hides
    so `VideoForm` can refresh ownership state. Windows custom-mode cursor
    clipping must remain limited to the projection image; do not include the
    floating panel in `ClipCursor`. If panel tuning needs mouse access while
    custom mode is active, use the explicit manual-capture release / restore
    path instead of widening the grab rectangle.
  - Must not own AI math, target selection, calibration pulse sequencing,
    touch posting, or JSON probe execution.

- `QtScrcpy/QtScrcpy/ui/aicontrolproberunner.h/.cpp`
  - Owns AI-control probe JSON parsing, step scheduling, JSONL probe output,
    keymap activation for probes, snapshot generation, and reverse-replay
    command recording.
  - Reads `QTSCRCPY_AI_CONTROL_PROBE` /
    `QTSCRCPY_AI_CONTROL_PROBE_SCRIPT` and optional
    `QTSCRCPY_AI_CONTROL_PROBE_OUTPUT`.
  - Records real `view_control_delta` feedback through
    `recordViewControlDelta()` and keeps those samples for
    `replay_ai_cmd_reverse`.
    `view_control_delta` feedback is available only when
    `QTSCRCPY_AI_CONTROL_PROBE_OUTPUT` is non-empty; normal gameplay must not
    send free-look MOVE deltas back through the UI/probe bridge.
  - Probe `view_control` owns its own explicit AI aim arm/release bracket before
    sending view deltas; do not rely on `postAiViewControlDelta()` to arm a
    control session implicitly.
  - May temporarily use `VideoForm` as a friend bridge for projection-local
    state and actions, but new JSON parsing or step semantics should stay in
    this runner.

- `QtScrcpy/QtScrcpy/ui/videoform.h/.cpp`
  - Owns projection-window bridging only: receives `AiOverlayState`, forwards
    trigger/key/mouse events, publishes thread-safe snapshots for the
    `AiControlThread`, posts calibration/AI view-control commands to the
    device, writes `ai_control_live.log`, and exposes compatibility
    getters/setters used by `Dialog`.
  - Exposes live control ownership through
    `currentControlSemanticsContext()` and the
    `controlSemanticsContext` property. This bridge is for reading the current
    `qsc::ControlSemanticsContext` snapshot; it must not grow new control math
    or panel persistence logic, and it must stay safe to read off the UI thread.
  - Creates `AiControlThread` and moves `AiRecognitionStateHub` plus
    `AiAimControlLoop` there. `VideoForm::setAiOverlayState()` is
    display-only; new recognition fanout, high-rate control cadence, or target
    math should not be added to `VideoForm`.
  - Emits complete AI floating-panel changes after both panel settings and
    stream settings have been hydrated. It applies runtime settings and
    notifies `Dialog`; that runtime notification is not a persistence signal.
    Persistent writes must first pass through
    `VideoForm::collectAiPanelConfigSnapshot()` from the explicit `Save` path,
    which requires a live `AiControlPanel`, commits editor values, and reads
    real widget state. Runtime default getters are display/control fallbacks
    only and must never be used to write `userdata.ini`.
  - Applies `AiAimCoexistWithFreeLook` to the active device bridge when panel
    settings change and again before AI aim/calibration arms.
  - Delegates floating-panel UI to `AiControlPanel`.
  - Stores the hidden AI vision `Device` pointer only as lifecycle ownership
    for the projection session. It must keep the primary UI/control device as
    the only control socket and script/touch target.
  - Delegates AI probe JSON execution to `AiControlProbeRunner`.
  - On direct projection-window close, commits and emits the panel config
    before hiding the panel or disconnecting the device.
  - On device/server/stream disconnect cleanup, `Dialog` must first sync the
    live panel values, then `VideoForm` uses `closeAfterDeviceDisconnected()`
    so the forced close does not recursively disconnect the already-stopped
    device.
  - Must not grow new panel widget members, priority-list UI, probe JSON parser
    logic, or replay command storage again.

- `QtScrcpy/QtScrcpy/ui/dialog.h/.cpp`
  - Owns runtime propagation between active `VideoForm` instances and
    recognition observers. Runtime panel changes must not be treated as
    persisted config writes.
  - When attaching AI observers or rebuilding bridge state, it must read the
    live `VideoForm` control snapshot instead of capturing one static control
    frame size for the entire session.
  - AI bridge context resolution must stay non-blocking: read the
    `VideoForm` snapshot/property directly and fall back to the provided control
    frame size when the snapshot is unavailable. Do not reintroduce
    `BlockingQueuedConnection` from AI/control threads back into `VideoForm`
    just to fetch context.
  - Config persistence diagnostics should use low-rate `AI_CONFIG_PERSIST`
    lines gated by the normal system-log/tuning controls. Do not add
    high-frequency logging around panel getters, control ticks, PID, or
    sensitivity code.
  - Owns startup orchestration for dual stream: the primary device is the
    UI/control stream, while the optional hidden AI vision device is
    `control=false` and exists only for `AiVisionObserver`. If the hidden
    stream fails, `Dialog` must fall back to the single-stream observer path
    without changing control behavior.
  - `onDeviceDisconnected()`, stop-service, start-service, and app close paths
    must not persist AI panel values. These lifecycle paths may update runtime
    observers or detach resources, but they must never rewrite the saved AI
    floating-panel history.
  - Persists AI floating-panel values only through the explicit `Save` button
    as one complete snapshot merge into `UserBootConfig` / `userdata.ini`.
    That manual save path must commit all active editors first, read the live
    floating-panel widgets directly, and overwrite the previous AI panel
    archive atomically; default widget state, lifecycle sync, and probe/runtime
    broadcasts must never rewrite saved AI panel history.
  - Generic boot-config saves must preserve the archived AI panel fields.
    `Config::setUserBootConfig()` is for ordinary startup state only; AI panel
    keys in `userdata.ini` may be written only by
    `Config::setAiPanelConfigSnapshot()` after a hydrated panel snapshot has
    been collected.
  - Main startup UI bitrate/size/fps controls are not a mirror or alias for AI
    panel stream settings. `Dialog::updateBootConfig(false)` must not copy
    startup-widget values into stream ownership, and `Dialog::on_startServerBtn_clicked()`
    must always build the UI/control stream from `AiUiStreamBitRate`,
    `AiUiStreamMaxFps`, and the fixed `1280` `AiUiStreamMaxSize`, regardless of
    single-stream or dual-stream mode.
  - Still calls `VideoForm::startAiControlProbeFromEnv()` after device
    connection; that method is a stable delegate into `AiControlProbeRunner`.

## Change Rules

- Add a new floating-panel control in `AiControlPanel`, persist/sync it through
  the complete AI panel snapshot path in `Dialog`/`Config`, then apply it in
  the real owner module such as
  `AiControlRuntime` or `AiAimTouchDriver`.
- For dual-stream controls, convert all AI-stream recognition geometry through
  `AiCoordinateBridge` before it reaches `AiRecognitionStateHub` or any
  control module. Raw AI-stream coordinates may only appear in clearly tagged
  diagnostics.
- Add or rename a probe step in `AiControlProbeRunner`, then update
  `AI_CONTROL_TEST_GUIDE.md` with the step schema and JSONL fields.
- If a UI knob changes the target/filter/control model, update
  `AI_CONTROL_CHAIN_MODEL.md` and `AI_SYSTEM_BOUNDARIES.md` in the same round.
- Keep `VideoForm` as a bridge. If a new change needs persistent widget state
  or JSON state, put that state in `AiControlPanel` or `AiControlProbeRunner`.
