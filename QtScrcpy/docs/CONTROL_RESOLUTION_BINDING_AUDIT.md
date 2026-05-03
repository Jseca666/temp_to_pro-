# Control Resolution Binding Audit

Task evidence banner: this file records task-specific evidence, risk, and
handoff context. It does not define global workflow policy. Promote workflow
changes only through the Workflow Evolution Loop in
`REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md`.

Date: 2026-05-01

This is a read-only architecture audit. It records where control semantics are
bound to resolution, frame pixels, widget pixels, native device pixels, touch
normalization, or PID pixels. It does not propose a behavior change for the
current branch and must not be treated as permission to retune PID, keymap,
free-look, touch protocol, or the single/dual-stream topology.

Current baseline assumption:

- UI/control stream is the legacy control semantic baseline.
- `AiUiStreamMaxSize` is intentionally fixed at `1280`.
- `1280x856` observed in the status bar is treated as the current control
  frame, not as a bug by itself.
- `QtScrcpy/keymap/sanjiaozhou.json` is a legacy-compatible keymap. Its
  `speedRatioX/Y = 0.25` must continue to mean effective sensitivity `4.0`,
  and `autoSensitivity` is manual free-look only.

Audit provenance:

- This document was produced by a read-only multi-agent audit pass and then
  reviewed for coverage. This note records provenance only; it is not a global
  workflow rule.
- Agent role policy, model policy, and final-review gates live in
  `MULTI_AGENT_AUTOMATION_WORKFLOW.md` and
  `REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md`, not in this technical audit.

## Classification

- Necessary boundary: frame size is required by protocol, renderer mapping, or
  stream-space conversion.
- Historical compatibility: legacy keymap or API behavior that must be
  preserved.
- Migration risk: correct today, but would drift if UI/control resolution or
  control space changes.
- Suspected bug: behavior can plausibly become wrong when resolution changes
  without a matching context/generation reset.
- Excluded UI-only: drawing/layout/log display that does not feed touch output
  or AI control.

## Audit Items

### R01 - Canonical Control Context

- Location:
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/include/QtScrcpyCoreDef.h:145`
    `ControlSemanticsContext`
  - `QtScrcpy/QtScrcpy/ui/videoform.cpp:2741`
    `VideoForm::buildControlSemanticsContext()`
  - `QtScrcpy/QtScrcpy/ui/dialog.cpp:517`
    `resolveAiBridgeControlContext()`
  - legacy overloads through `ControlSemanticsContext::fromLegacy()`
- Current unit: `controlFrameSize` is control frame px; `hostInputSize`,
  `gestureBasisSize`, and `sensitivityBasisSize` are host/widget or explicit
  basis px.
- Binding type: necessary boundary plus migration choke point.
- Affects: manual click, wheel, keymap, free-look, AI aim handoff, probe/replay.
- User impact if resolution changes: if every caller carries a complete
  context, behavior can stay intentional; if a path falls back through
  `fromLegacy(frameSize, showSize)`, control may silently rebase from fixed
  legacy control space to current video/widget size.
- Recommended disposition: keep this as the canonical carrier. New control
  code should prefer `ControlSemanticsContext`; legacy `(frameSize, showSize)`
  overloads should be treated as compatibility-only entry points.
- Priority: P0 guardrail before changing UI/control max-size.

### R02 - Normal Mouse And Wheel Absolute Mapping

- Location:
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertnormal.cpp:11`
    `InputConvertNormal::mouseEvent()`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertnormal.cpp:66`
    `InputConvertNormal::wheelEvent()`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertnormal.cpp:55`
    and `:93` use `QRect(pos.toPoint(), frameSize)`
- Current unit: host input px -> control frame px -> Android position rect.
- Binding type: necessary boundary.
- Affects: manual click, drag, wheel, non-game mode absolute input.
- User impact if resolution changes: click location stays correct only when
  `hostInputSize` and `controlFrameSize` describe the same projected content.
  A stale or fallback host size causes visible click offset.
- Recommended disposition: keep the conversion, but eventually wrap the scale
  step in a named helper so future call sites cannot pick arbitrary
  `(frameSize, showSize)` pairs.
- Priority: P1 validation item, not a bug today.

### R03 - Control Wire Protocol Frame Rect

- Location:
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/controller.cpp:142`
    `Controller::postAiTouchEvent()`
  - `InputConvertNormal` and `InputConvertGame` calls to
    `ControlMsg::setInjectTouchMsgData(QRect(point, frameSize), ...)`
- Current unit: touch point is frame px; `QRect` size is the control frame sent
  to the Android side for display-to-device mapping.
- Binding type: necessary boundary.
- Affects: manual click, keymap touches, AI direct touch, calibration pulse,
  Android server position mapping.
- User impact if resolution changes: this field must change when the intended
  control frame changes. Removing it or replacing it with widget size would
  break touch placement.
- Recommended disposition: preserve protocol semantics. The cleanup target is
  to ensure the frame rect always comes from canonical control context.
- Priority: P0 invariant.

### R04 - Keymap Normalized Positions

- Location:
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/keymap/keymap.cpp:840`
    `mouseMoveMap.freeLook.centerPos`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/keymap/keymap.cpp:879`
    `anchoredLook.anchorPos` / legacy `pos`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/keymap/keymap.cpp:1105`
    `steerWheel.centerPos`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp:3915`
    `calcFrameAbsolutePos()`
  - `QtScrcpy/keymap/sanjiaozhou.json`
- Current unit: keymap stores normalized positions; runtime converts them to
  control frame px or show/widget px depending on the operation.
- Binding type: necessary boundary plus historical compatibility.
- Affects: keymap fixed buttons, free-look start position, steering wheel,
  drag/touch nodes.
- User impact if resolution changes: normalized keymap positions scale with
  the chosen control frame. That is usually correct. Drift appears only if the
  chosen control frame stops matching the legacy control baseline or the
  projected aspect ratio changes unexpectedly.
- Recommended disposition: keep keymap positions normalized and preserve
  `sanjiaozhou.json`. Do not rewrite legacy positions into absolute px.
- Priority: P1, mainly a regression-test target.

### R05 - Legacy `speedRatioX/Y`, New `sensitivity`, And `autoSensitivity`

- Location:
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/keymap/keymap.cpp:773`
    parses `sensitivity`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/keymap/keymap.cpp:782`
    parses legacy `speedRatio*`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/keymap/keymap.cpp:806`
    parses `autoSensitivity`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp:1374`
    `mouseMoveSensitivityBasisSize()`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp:1391`
    `effectiveMouseMoveSensitivity()`
  - `QtScrcpy/keymap/sanjiaozhou.json:916`, `:930`, `:931`
- Current unit: stored sensitivity is normalized per basis px; legacy
  `speedRatioX/Y` is inverted into effective sensitivity; `autoSensitivity`
  derives sensitivity from mouse DPI and native/device/control basis.
- Binding type: historical compatibility and high migration risk.
- Affects: manual free-look feel, anchored look, small-eyes/free-look variants.
- User impact if resolution changes: if native device basis is available,
  manual feel should remain stable. If code falls back to frame/show size,
  changing `1280x856` to `1920x1280` can make the same mouse delta feel slower
  or faster depending on the axis and fallback path.
- Recommended disposition: keep legacy parser and editor preservation. Before
  changing control baseline, add evidence that all normal gameplay launches
  have a valid native or explicit sensitivity basis.
- Priority: P0 for hand-feel protection.

### R06 - Free-Look Gesture Shape, Pressure, And Cursor Bounds

- Location:
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp:1430`
    `buildFreeLookContinuousParams()`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp:3053`
    `buildContinuousMovePressure()`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp:3167`
    `buildStrokeStartPressure()`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp:6740`
    and `:6900` rebuild free-look params from `m_showSize`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp:6796`
    cursor edge clamp uses `m_showSize`
- Current unit: show/widget px for gesture envelope, pressure heuristics, and
  cursor containment; control frame px for final touch injection.
- Binding type: migration risk.
- Affects: free-look, anchored look, virtual stroke shape, manual cursor grab.
- User impact if resolution changes: even if raw sensitivity is stable, the
  virtual touch envelope, pressure model, and cursor edge behavior may shift
  when the projection widget size changes. If widget/show basis grows with
  `1280x856 -> 1920x1280`, the same raw movement can produce about `2/3` of
  the previous normalized impulse in the pressure/envelope model.
- Recommended disposition: do not change during this audit. Future cleanup
  should decide whether each show-size use is truly a host-input concern or
  should move to `gestureBasisSize` / fixed legacy control space.
- Priority: P1.

### R07 - AI Stream To Control Stream Bridge

- Location:
  - `QtScrcpy/QtScrcpy/ai/aicoordinatebridge.cpp:32`
    `AiCoordinateBridge::toControlSpace()`
  - `QtScrcpy/QtScrcpy/ai/aicoordinatebridge.cpp:53`
    `convertDetection()`
  - `QtScrcpy/QtScrcpy/ui/dialog.cpp:562`
    `makeAiControlSemanticPacket()`
- Current unit: AI frame px and normalized boxes are converted to control
  frame px/normalized control boxes. `trackVelocityPxS` is scaled from AI
  frame px/s to control frame px/s.
- Binding type: necessary boundary.
- Affects: AI aim, target selection, tracker velocity, overlay packet sent to
  control runtime.
- User impact if resolution changes: correct if `controlFrameSize` is the
  intended control semantic space. Wrong context means AI aim will target the
  wrong screen scale even while boxes look plausible.
- Recommended disposition: keep as the only legal AI-space -> control-space
  handoff. Raw AI-space coordinates should remain diagnostic-only.
- Priority: P0 for dual-stream safety.

### R08 - AI Control Runtime Pixel Error And Filter State

- Location:
  - `QtScrcpy/QtScrcpy/ai/aicontrolruntime.cpp:49`
    `targetSizeProxyPx()`
  - `QtScrcpy/QtScrcpy/ai/aicontrolruntime.cpp:221`
    normalized error -> px error
  - `QtScrcpy/QtScrcpy/ai/aicontrolruntime.cpp:540`
    `updateObservationPreview()`
  - `QtScrcpy/QtScrcpy/ai/aicontrolruntime.cpp:582`
    `updatePredictionPreview()`
  - `QtScrcpy/QtScrcpy/ai/aidetectiontypes.h:45`
    `errorPx`, `filteredErrorPx`
- Current unit: PID/control preview error is frame px; filter velocity is px/s;
  target size proxy is px.
- Binding type: migration risk.
- Affects: AI aim target selection, prediction, dry-run preview, PID input.
- User impact if resolution changes: the same normalized miss becomes about
  1.5x larger in px when moving from `1280x856` to `1920x1280`. Fixed px
  thresholds become relatively smaller, and the aim loop can feel more
  aggressive or more jitter-sensitive.
- Recommended disposition: keep while the control baseline is locked. Before
  any control-resolution change, either normalize tuning by a reference control
  size or explicitly scale the px thresholds/gains from the legacy baseline.
- Priority: P0 for AI aim feel.

### R09 - AI Aim Touch Driver PID And Calibration Matrix

- Location:
  - `QtScrcpy/QtScrcpy/ai/aiaimtouchdriver.cpp:195`
    `AiAimTouchDriver::advance()`
  - `QtScrcpy/QtScrcpy/ai/aiaimtouchdriver.cpp:220`
    consumes `errorPx` / `filteredErrorPx`
  - `QtScrcpy/QtScrcpy/ai/aiaimtouchdriver.cpp:242`
    `deadzonePx`
  - `QtScrcpy/QtScrcpy/ai/aiaimtouchdriver.cpp:247`
    frame diagonal based `maxControlErrorPx`
  - `QtScrcpy/QtScrcpy/ai/aiaimtouchdriver.cpp:291`
    fallback `stepPx`
  - `QtScrcpy/QtScrcpy/ai/aiaimtouchdriver.cpp:23`
    `responseColX/Y`
- Current unit: screen/control error px, px/s derivative, and calibration
  matrix columns in screen px per touch-normalized unit.
- Binding type: high migration risk.
- Affects: AI aim real touch strength, deadzone, snap behavior, recovery from
  prediction error.
- User impact if resolution changes: existing calibration and PID values no
  longer mean the same thing. The user may see aim overshoot/undershoot, deadzone
  feeling too small, or output becoming too strong at high control resolution.
- Recommended disposition: tag calibration and driver state with
  `controlFrameSize`. Clear/recompute calibration on control-space generation
  change, or migrate the driver to normalized/reference-size tuning later.
- Priority: P0 before any control baseline unlock.

### R10 - AI Calibration Pulse And `calibB`

- Location:
  - `QtScrcpy/QtScrcpy/ui/videoform.cpp:922`
    calibration begins with current `m_frameSize`
  - `QtScrcpy/QtScrcpy/ai/aicalibrationpulse.cpp:53`
    stores pulse `frameSize`
  - `QtScrcpy/QtScrcpy/ai/aicalibrationpulse.cpp:302`
    `calibrationErrorPx()`
  - `QtScrcpy/QtScrcpy/ai/aicalibrationpulse.cpp:337`
    normalized aim delta -> px
  - `QtScrcpy/QtScrcpy/ai/aicalibrationpulse.cpp:464`
    response column estimate
  - `QtScrcpy/QtScrcpy/ai/aicalibrationpulse.cpp:534`
    `calibB` status text
  - `QtScrcpy/QtScrcpy/util/config.cpp:625`
    persisted AI calibration matrix load/save
- Current unit: px error, px delta, and `calibB` response matrix in px per
  touch-normalized unit. Persisted config stores matrix values and quality, but
  not the control-frame basis used to collect them.
- Binding type: suspected bug if reused across a changed control frame.
- Affects: calibration pulse, AI aim PID tuning input, probe interpretation.
- User impact if resolution changes: calibration collected at one frame size can
  produce wrong touch response at another frame size. A matrix learned at
  `1280` scale and reused at `1920` scale can under-drive; the reverse can
  over-drive. It may pass UI loading but behave like stale math.
- Recommended disposition: persist or compare calibration frame size alongside
  `calibB`; invalidate or rescale the matrix when control frame changes.
- Priority: P0 if resolution becomes user-selectable.

### R11 - Tracker Velocity Pixel State

- Location:
  - `QtScrcpy/QtScrcpy/ai/aitracktracker.cpp:140`
    update with `frameSize`
  - `QtScrcpy/QtScrcpy/ai/aitracktracker.cpp:442`
    `toOverlayItem()`
  - `QtScrcpy/QtScrcpy/ai/aitracktracker.cpp:457`
    `trackVelocityPxS`
  - `QtScrcpy/QtScrcpy/ai/aicoordinatebridge.cpp:63`
    velocity scale from AI frame to control frame
- Current unit: normalized boxes plus velocity in frame px/s.
- Binding type: migration risk.
- Affects: AI aim prediction, overlay prediction, target continuity.
- User impact if resolution changes mid-session: existing velocity state can
  carry the old pixel scale into the new frame. That can make prediction lead
  too much or too little for a few frames.
- Recommended disposition: reset tracker state on AI-frame or control-frame
  size changes, or store velocity normalized per second and scale only at the
  consumer boundary.
- Priority: P1.

### R12 - AI Aim Loop Context Fallbacks

- Location:
  - `QtScrcpy/QtScrcpy/ai/aiaimcontrolloop.cpp:327`
    display packet frame follows control context
  - `QtScrcpy/QtScrcpy/ai/aiaimcontrolloop.cpp:354`
    fallback context from overlay state
  - `QtScrcpy/QtScrcpy/ai/aiaimcontrolloop.cpp:659`
    drive touch with `controlFrameSize`
  - `QtScrcpy/QtScrcpy/ai/aiaimcontrolloop.cpp:793`
    `normalizeControlContext()`
- Current unit: control frame px, with fallback to overlay frame when context is
  incomplete.
- Binding type: migration risk.
- Affects: AI aim, touch activation/release, view delta callback.
- User impact if resolution changes: a missing context can make the AI loop
  rebase itself on whatever overlay frame is available. In single-stream this
  may look fine; in dual-stream or future shared-stream designs it can become a
  scale bug.
- Recommended disposition: treat missing `controlFrameSize` as a validation
  failure in future control tests. Keep fallback only for legacy resilience.
- Priority: P1.

### R13 - Probe And Replay Frame-Size Binding

- Location:
  - `QtScrcpy/QtScrcpy/ui/aicontrolproberunner.cpp:142`
    `normalizedPointFromCommand()`
  - `QtScrcpy/QtScrcpy/ui/aicontrolproberunner.cpp:221`
    probe writes `frameSize`
  - `QtScrcpy/QtScrcpy/ui/aicontrolproberunner.cpp:920`
    replay `ai_touch` accepts `x/y` or `normX/normY`
  - `QtScrcpy/QtScrcpy/ui/aicontrolproberunner.cpp:928`
    posts frame px to `postAiTouchEvent()`
  - `QtScrcpy/QtScrcpy/ui/aicontrolproberunner.cpp:979`
    records `touchNorm` and `displacementPx`
  - `QtScrcpy/QtScrcpy/ui/aicontrolproberunner.cpp:254`
    snapshot writes mixed normalized and px fields
  - `QtScrcpy/QtScrcpy/ui/aicontrolproberunner.cpp:487`
    `raw_relative` / `raw_view`
  - `QtScrcpy/QtScrcpy/ui/aicontrolproberunner.cpp:518`
    `view_control`
  - `QtScrcpy/QtScrcpy/ui/aicontrolproberunner.cpp:591`
    `replay_ai_cmd_reverse`
- Current unit: probe records both frame size and px/normalized fields; replay
  converts normalized fields using the current frame size, but absolute `x/y`
  are current-frame px. Snapshot `rect`, `normPos`, and `lastStepNorm` are
  normalized; `errPx`, `obsPx`, `estPx`, `cmdPx`, and `displacementPx` are
  session-local frame/control px.
- Binding type: test/probe format risk.
- Affects: probe/replay, calibration experiments, AI touch script tests, raw
  relative replay, and AI view-control replay.
- User impact if resolution changes: old replay files using `x/y` may touch a
  different relative location. For example, `x=640,y=428` moves from center on
  `1280x856` to about `(0.333,0.334)` on `1920x1280`; `normX=0.5,normY=0.5`
  remains centered. `raw_relative/raw_view` and `view_control` build legacy
  `(frameSize, showSize)` contexts from the live projection, so their replay is
  session-context-bound. Pixel diagnostics scale by about `1.5x` and should not
  be compared across sessions without `frameSize`.
- Recommended disposition: prefer `normX/normY` in new probe scripts; keep
  recording `frameSize` so old absolute-px captures remain diagnosable. Treat
  `touchNorm` / `deltaNorm` as the portable replay units and `displacementPx`
  as analysis-only unless paired with its session frame size. Document reverse
  replay as normalized-delta undo, not pixel-exact restoration.
- Priority: P1 for shared probes; P2 for local one-off captures.

### R14 - AI Direct Touch Commands From UI

- Location:
  - `QtScrcpy/QtScrcpy/ui/videoform.cpp:1045`
    `postAiCalibrationViewControl()` uses command frame size or `m_frameSize`
  - `QtScrcpy/QtScrcpy/ui/aicontrolproberunner.cpp:920`
    direct replay touch frame size
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/controller.cpp:142`
    direct AI touch clamp and send
- Current unit: frame px and touch norm after command conversion.
- Binding type: migration risk.
- Affects: calibration, AI probe direct touch, future scripted AI touch.
- User impact if resolution changes: command-local frame size is correct only
  if it matches current control context. Stale command frame size can place or
  release the AI finger at a shifted location.
- Recommended disposition: for future cleanup, route direct touch commands
  through `ControlSemanticsContext` or reject stale frame-size commands after a
  control generation change.
- Priority: P1.

### R15 - Fixed UI/Control Stream Baseline

- Location:
  - `QtScrcpy/QtScrcpy/ui/aicontrolpanel.cpp:32`
    `kFixedUiControlStreamMaxSize = 1280`
  - `QtScrcpy/QtScrcpy/ui/videoform.cpp:1940`
    UI stream max-size fallback
  - `AGENTS.md:355` and `aicontrol/AI_UI_OWNERSHIP.md:35`
    document the fixed baseline
- Current unit: fixed control stream `max_size=1280`.
- Binding type: intentional guardrail.
- Affects: manual control, keymap, AI aim, probe assumptions, startup defaults.
- User impact if resolution changes: unlocking this without migrating the items
  above can change manual feel, AI aim strength, replay placement, and
  calibration meaning at the same time.
- Recommended disposition: keep fixed for now. If ADB sends only one video
  stream in the future, still pin control semantics to a legacy control space or
  complete a controlled migration first.
- Priority: P0.

### R16 - Keymap Editor Schema Preservation

- Location:
  - `QtScrcpy/QtScrcpy/ui/keymapeditordialog.cpp:579`
    detects new `sensitivity`
  - `QtScrcpy/QtScrcpy/ui/keymapeditordialog.cpp:586`
    detects legacy `speedRatio*`
  - `QtScrcpy/QtScrcpy/ui/keymapeditordialog.cpp:3303`
    preserves `autoSensitivity`
  - `QtScrcpy/QtScrcpy/ui/keymapeditordialog.cpp:3311`
    writes legacy `speedRatioX/Y` when the source used it
- Current unit: authoring stores normalized positions and schema-level
  sensitivity fields.
- Binding type: historical compatibility.
- Affects: keymap, manual free-look, saved gameplay scripts.
- User impact if resolution changes: the editor itself is not a runtime binding
  problem. The risk is accidental schema rewrite: saving
  `speedRatioX/Y = 0.25` as `sensitivity = 0.25` changes effective free-look
  sensitivity from `4.0` to `0.25`.
- Recommended disposition: keep schema preservation and run
  `QtScrcpy/ci/win/verify_keymap_compat.ps1` after keymap/control edits.
- Priority: P0 compatibility guard.

### R17 - Manual Control Plane Context Cache

- Location:
  - `QtScrcpy/QtScrcpy/ui/manualcontrolplane.cpp:67`
    `ManualControlPlane::forwardMouseInput()`
  - `QtScrcpy/QtScrcpy/ui/manualcontrolplane.cpp:103`
    `forwardMouseRawRelativeDelta()`
  - `QtScrcpy/QtScrcpy/ui/manualcontrolplane.cpp:135`
    `effectiveContext()`
  - `QtScrcpy/QtScrcpy/ui/videoform.cpp:2647`
    forwards manual input through the plane
- Current unit: cached `ControlSemanticsContext` fields, including
  `controlFrameSize`, `hostInputSize`, `gestureBasisSize`, and
  `sensitivityBasisSize`.
- Binding type: necessary boundary plus migration risk.
- Affects: manual click, wheel, keymap/raw relative input, generation-based
  cursor/input reset.
- User impact if resolution changes: if the cached context generation lags a
  frame-size or widget-size change, manual input can be forwarded with old
  control dimensions. The cached context also overwrites fallback event context,
  so an event captured under the old widget/frame can execute under the new
  cached basis, or a new event can still be forced back to old cached sizes
  until `setContext()` lands.
- Recommended disposition: keep it as the manual-input owner, but include it in
  any future control-resolution migration test. A control size change should
  refresh this context before accepting new deltas, and queued raw deltas should
  be checked against the context generation they were captured under.
- Priority: P1.

### R18 - Group Controller Legacy Fanout

- Location:
  - `QtScrcpy/QtScrcpy/groupcontroller/groupcontroller.cpp:82`
    `GroupController::mouseEvent()`
  - `QtScrcpy/QtScrcpy/groupcontroller/groupcontroller.cpp:98`
    `GroupController::wheelEvent()`
  - `QtScrcpy/QtScrcpy/groupcontroller/groupcontroller.cpp:114`
    `GroupController::keyEvent()`
- Current unit: host event snapshot plus each target device's frame px from
  `getFrameSize(serial)` and the host `showSize`.
- Binding type: historical compatibility and migration risk.
- Affects: group-control click, wheel, keymap/key dispatch to follower devices.
- User impact if resolution changes: follower devices inherit the same host
  input coordinates but substitute their own frame size. This is acceptable only
  when follower projections are equivalent in aspect/control semantics. Mixed
  resolutions or aspect ratios can cause follower-device click offsets.
- Recommended disposition: leave behavior unchanged for this audit. Future
  group-control cleanup should pass full `ControlSemanticsContext` per follower
  instead of legacy `(frameSize, showSize)` pairs.
- Priority: P2 unless group control is part of the gameplay validation path.

### R19 - Android Server Position Mapper

- Location:
  - `scrcpy/server/src/main/java/com/genymobile/scrcpy/control/PositionMapper.java:18`
    `PositionMapper.create()`
  - `scrcpy/server/src/main/java/com/genymobile/scrcpy/control/PositionMapper.java:31`
    `getVideoSize()`
  - `scrcpy/server/src/main/java/com/genymobile/scrcpy/control/PositionMapper.java:36`
    `map()`
  - `scrcpy/server/src/main/java/com/genymobile/scrcpy/control/PositionMapper.java:51`
    `mapPrecise()`
  - `scrcpy/server/src/main/java/com/genymobile/scrcpy/video/ScreenCapture.java:157`
    creates the mapper from `videoSize`, transform, and target device/input size
  - `scrcpy/server/src/main/java/com/genymobile/scrcpy/device/Streamer.java:65`
    writes the video header size
  - `scrcpy/server/src/main/java/com/genymobile/scrcpy/control/ControlMessageReader.java:276`
    parses `Position.screenSize`
- Current unit: client video/control frame px is checked against Android
  server `videoSize`; optional affine transform maps video px to target display
  or touchscreen px. The Java field name `screenSize` is wire-level client video
  size, not necessarily Android display size.
- Binding type: necessary boundary and hard validation point.
- Affects: every injected Android touch, precise touch, and scroll after the
  desktop sends `Position(point, screenSize)`.
- User impact if resolution changes: if the desktop sends a `screenSize` that
  does not equal the server-side `videoSize`, Android drops the event. If the
  mapper updates but the desktop keeps an old header/frame size, touch appears
  to stop even though sockets are alive. If the sizes match but represent the
  wrong semantic space, touches can map to the wrong target display area.
- Recommended disposition: preserve this guard. Any future fixed-legacy control
  space while video uses another size must include an explicit, documented
  mapper strategy on the Android side; otherwise keep desktop `frameSize`
  aligned with server `videoSize`. Android scroll should be considered part of
  the same mapping contract, not a separate UI-only path.
- Priority: P0 protocol boundary.

### R20 - Manual Raw Delta Queue And Context Generation Gaps

- Location:
  - `QtScrcpy/QtScrcpy/ui/videoform.cpp:495`
    Windows raw-input delta sink
  - `QtScrcpy/QtScrcpy/ui/manualcontrolplane.cpp:117`
    `ManualControlPlane::enqueueRawRelativeDelta()`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/device.cpp:880`
    `Device::queueManualRawRelativeDelta()`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp:3689`
    `InputConvertGame::updateContext()`
- Current unit: raw mouse px are queued and later interpreted through the latest
  `ControlSemanticsContext`; `controlGeneration` and `inputEpoch` are carried
  but not used by `InputConvertGame` to fence/reset active state.
- Binding type: suspected bug around live control-context changes.
- Affects: manual free-look raw relative input, queued deltas, active free-look
  or steer state during a frame/show-size transition.
- User impact if resolution changes: multiple raw deltas can be summed while
  only the last context survives, so earlier deltas may be emitted under a
  later frame/show/native basis. Active free-look/steer state may continue after
  `1280x856 -> 1920x1280` without an explicit context-generation reset.
- Recommended disposition: do not fix in this audit. Record as a P1 follow-up:
  if control size can change live, queued raw deltas and active gesture state
  need a context-generation fence or deterministic reset.
- Priority: P1.

### R21 - Steer And Continuous Touch Basis

- Location:
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp:916`
    `effectiveSteerBasisSize()`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp:3637`
    steer basis use
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp:5080`
    and `:5189`, `:5281` steer call sites
- Current unit: steer-wheel radius and continuous-state thresholds use frame px
  when valid, with show px fallback.
- Binding type: migration risk, not a confirmed bug in current normalized steer
  semantics.
- Affects: steer wheel, continuous touch pressure/shape, keymap steer paths.
- User impact if resolution changes: normalized steer output is intended to stay
  stable, but pixel radii and continuous-state thresholds move from a min-side
  basis of `856` to `1280` (`~1.495x`) when frame size is valid.
- Recommended disposition: keep normalized steer semantics, but document that
  any future steer retune must account for the px basis change separately from
  keymap coordinates.
- Priority: P2 unless steer is part of the target game script.

### R22 - Android UHID Touchscreen Fallback And Precision Split

- Location:
  - `scrcpy/server/src/main/java/com/genymobile/scrcpy/control/Controller.java:1159`
    `injectTouchAsUhid()`
  - `scrcpy/server/src/main/java/com/genymobile/scrcpy/control/Controller.java:1391`
    `getTouchscreenSize()`
  - `scrcpy/server/src/main/java/com/genymobile/scrcpy/control/PositionMapper.java:51`
    `mapPrecise()`
  - `scrcpy/server/src/main/java/com/genymobile/scrcpy/util/AffineMatrix.java:86`
    integer-point transform
- Current unit: mapped point is render-display logical px before UHID remap;
  touchscreen size is display/touchscreen px. Precise path can preserve
  subpixel fractions; coarse path uses integer pixels.
- Binding type: suspected fallback-space mixup plus precision boundary.
- Affects: Android UHID touch output, especially fallback paths when display
  info is unavailable.
- User impact if resolution changes: once a point is promoted from client video
  px into render-display px, falling back to `Position.screenSize` can apply a
  second scale. Coarse mapping also truncates fractional transform output, while
  precise mapping only remains precise on the rich precise direct-spatial path.
- Recommended disposition: document `Position.screenSize` as client-video size
  only, never as a safe display/touchscreen fallback after mapping.
- Priority: P1.

### R23 - Android Video Transform Versus Event Transform

- Location:
  - `scrcpy/server/src/main/java/com/genymobile/scrcpy/video/NewDisplayCapture.java:145`
    prepares `eventTransform`
  - `scrcpy/server/src/main/java/com/genymobile/scrcpy/video/NewDisplayCapture.java:224`
    creates `PositionMapper`
  - `scrcpy/server/src/main/java/com/genymobile/scrcpy/video/ScreenCapture.java:157`
    main/virtual display mapper selection
- Current unit: video presentation transform and event transform are separate;
  `videoSize` is encoded video px, while mapper target is display/input px.
- Binding type: necessary boundary.
- Affects: Android touch mapping on transformed/rotated displays.
- User impact if resolution changes: normalized placement can stay stable while
  raw pixel deltas scale. Collapsing display/video transform into event mapping
  can transpose or offset touch even if the video image still looks correct.
- Recommended disposition: keep this as an explicit mapping invariant in the
  audit so future resolution work does not merge video and event transforms.
- Priority: P1 for Android-side resolution work.

### R24 - AI View-Control Delta Path

- Location:
  - `QtScrcpy/QtScrcpy/ai/aiaimcontrolloop.cpp:711`
    emits `postAiViewControlDelta(result.viewDeltaNorm, handoffContext, ...)`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/device.cpp:934`
    `Device::queueAiViewControlDelta()`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/controller.cpp:177`
    `Controller::postAiViewControlDelta()`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp:3457`
    `InputConvertGame::postAiViewControlDelta()`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp:7267`
    `postIndependentAiAimViewDelta()`
- Current unit: AI output is `viewDeltaNorm` / touch-normalized delta, but the
  session activation and conversion path still carries `ControlSemanticsContext`
  or legacy `(frameSize, showSize)`.
- Binding type: necessary AI-control boundary plus migration risk.
- Affects: real AI aim view control, AI activation/release, calibration pulse
  view movement, probe `view_control`, and reverse replay.
- User impact if resolution changes: the normalized delta can remain portable,
  but it is applied through the current free-look/control context. A stale or
  silently rebased context changes how that normalized delta becomes real touch
  movement and can make AI aim feel stronger/weaker.
- Recommended disposition: keep AI output normalized, but validate that every
  activation and delta call carries a complete current `ControlSemanticsContext`.
  Legacy `(frameSize, showSize)` overloads are compatibility-only risk points.
- Priority: P0 for AI aim semantics.

### R25 - Rich Touch Sample / Precise Endpoint

- Location:
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/controlmsg.cpp:75`
    `ControlMsg::setInjectTouchSampleMsgData()`
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp:3845`
    keymap/free-look rich touch samples
  - `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp:7368`
    independent AI aim rich touch sample
  - `scrcpy/server/src/main/java/com/genymobile/scrcpy/control/ControlMessage.java:114`
    rich touch message creation
- Current unit: rich touch sample uses `Position(point, screenSize)` plus
  optional fractional point fields and touch-shape metadata. Position size is
  still control frame/client video px; sample pressure/shape fields have their
  own units.
- Binding type: necessary wire boundary and migration risk.
- Affects: keymap/free-look rich touch, steer/free-look humanized samples,
  independent AI aim touch, precise/direct-spatial Android paths.
- User impact if resolution changes: even if normalized touch position is
  correct, the rich sample endpoint still drops or remaps according to the same
  frame-size contract as plain touch. Fractional precision is preserved only on
  precise/direct-spatial paths; coarse paths truncate mapped integer pixels.
- Recommended disposition: include rich touch sample endpoint whenever auditing
  `setInjectTouchMsgData()`. Do not treat sample metadata as a replacement for
  correct frame-size mapping.
- Priority: P0 protocol boundary.

## Excluded UI-Only Matches

These matches mention `frameSize`, `showSize`, or pixel dimensions, but are not
control-resolution risks unless their output is later fed back into touch or AI
control:

- `QtScrcpy/QtScrcpy/ai/aioverlaywidget.cpp`: overlay drawing scales normalized
  boxes to widget pixels. This is display-only.
- `QtScrcpy/QtScrcpy/ui/videoform.cpp` status/log formatting such as frame-size
  text and overlay debug strings. These are diagnostics only.
- Generic Qt layout/window geometry and panel placement. These affect visual
  arrangement, not control output.
- `QtScrcpy/QtScrcpy/render/*`: renderer texture allocation and presentation
  sizes are display/video-path concerns unless the value is read back into
  `ControlSemanticsContext` or touch output.
- Generated build files under `QtScrcpy/build/**` are excluded; source owners
  are audited instead.
- `scrcpy/server/src/main/java/com/genymobile/scrcpy/video/CameraCapture.java`
  is video-only for this control audit. It creates video transforms and
  `videoSize`, but does not construct a `PositionMapper` or feed touch
  injection.
- `InputConvertNormal::keyEvent()` is keycode-only and resolution independent.
- Currently unused helper paths such as `legacyMouseMoveSensitivity()` and
  `calcScreenAbsolutePos()` are excluded from current runtime risk, but should
  be rechecked if new call sites appear.
- `QtScrcpy/QtScrcpy/ui/deviceinputforwarder.*` is compiled but no active call
  site was found in this branch. Its legacy `(frameSize, showSize)` forwarding
  is excluded as unused; if reintroduced, it should be treated like R17/R18.

## Uncategorized Hit Log

Status after the GPT-5.5 merge pass: no open uncategorized control-related hit
remains from the required keyword set. Each hit was placed into one of these
buckets:

- R01-R06: desktop control context, absolute input mapping, keymap/free-look,
  pressure/envelope, cursor/show-size, and legacy sensitivity semantics.
- R07-R12: AI stream bridge, AI control px state, touch driver PID/calibration,
  tracker velocity, and AI context fallback.
- R13-R14: probe/replay, direct AI touch, calibration touch commands, and mixed
  normalized/px probe fields.
- R15-R18 and R20-R21: fixed control baseline, keymap editor preservation,
  manual control cache/fanout, raw-delta batching, and steer basis.
- R19/R22/R23: Android wire frame size, mapper acceptance/drop behavior, UHID
  fallback, precision split, and video-vs-event transform boundaries.
- R24-R25: AI view-control delta path and rich touch sample/precise wire
  endpoint.
- Excluded UI-only/generated/video-only hits are listed in the section above.

## What Changes If `1280x856` Becomes `1920x1280`

- Manual absolute click/wheel: should stay correct if `hostInputSize` is the
  actual projected widget and `controlFrameSize` is the intended control frame.
  Wrong or fallback context causes click offset.
- Keymap fixed buttons: normalized keymap positions scale to the new frame. This
  is not a bug by itself, but it changes the physical px coordinates sent to
  Android.
- Manual free-look: safest path is native/explicit sensitivity basis. If runtime
  falls back to frame/show basis, sensitivity and gesture envelope can drift
  roughly by the axis scale factor; for this size pair the same raw mouse delta
  can become about `0.667x` horizontally and `0.669x` vertically in normalized
  output.
- Manual queued raw deltas: if size changes while raw deltas are queued, older
  deltas can be emitted under a newer context because batching keeps only the
  latest context.
- AI aim: normalized target error becomes larger in px. PID thresholds,
  deadzone, target-size proxy, and calibration matrix all change meaning unless
  scaled from a reference size or migrated to normalized units. Cached AI
  estimator/driver/tracker state also needs a frame-basis boundary.
- Calibration: `calibB` is px-per-touch-norm. Reusing a matrix learned at one
  control frame on another can under-drive or over-drive.
- Probe/replay: `normX/normY` remains portable; absolute `x/y` replays become
  frame-size-bound. Snapshot px fields such as `errPx`, `obsPx`, `estPx`,
  `cmdPx`, and `displacementPx` are session-local diagnostics.
- AI view-control replay: `viewDeltaNorm` / `touchNorm` is the portable unit,
  but activation/release and application still require the current complete
  control context.
- Android protocol: still needs `QRect(point, frameSize)`. The cleanup is about
  choosing the correct frame size, not removing frame size from the wire format.
  If client and server frame sizes disagree, Android can drop touch events.
- Rich touch samples: the richer sample endpoint still uses the same
  `Position(point, screenSize)` mapping contract as plain touch.
- Android mapping: `Position.screenSize` is client video/control size, not
  Android display size. After a point is mapped into display/touchscreen space,
  using client video size as fallback can create a second-scale error.

## Recommended Migration Order

1. Keep `AiUiStreamMaxSize = 1280` as the current control baseline until the
   high-risk AI/manual items are migrated.
2. Add static or runtime assertions around complete `ControlSemanticsContext`
   in control paths; leave legacy overloads for compatibility only.
3. Treat free-look sensitivity and AI PID separately. Manual `autoSensitivity`
   must not be reused as AI aim gain.
4. Make calibration state frame-size-aware before allowing user-visible control
   frame changes.
5. Prefer normalized probe commands for new replay fixtures, while preserving
   old frame-size-tagged captures for diagnosis.
6. Treat live control-size changes as a context-generation boundary for queued
   raw deltas, active free-look/steer state, AI filter state, and Android size
   sync.

## Static Search Coverage

The audit was seeded from these terms:

`controlFrameSize|hostInputSize|gestureBasisSize|sensitivityBasisSize|fromLegacy|frameSize|showSize|m_frameSize|m_showSize|getFrameSize|speedRatio|autoSensitivity|errorPx|filteredErrorPx|observedErrorPx|trackVelocityPxS|deadzonePx|calibB|responseCol|PositionMapper|screenSize|videoSize|inputSize|deviceSize|touchscreenSize|normX|normY`

Coverage notes:

- Control-related hits are covered by R01-R06, R14-R18, and R20-R21.
- Manual-control fanout/cache hits are covered by R17-R18.
- Manual raw-delta batching and generation gaps are covered by R20.
- AI-related hits are covered by R07-R12; persisted calibration storage is
  covered by R10.
- Probe/replay hits are covered by R13-R14.
- Android server position mapping is covered by R19, R22, R23, and R25.
- AI view-control delta path is covered by R24.
- Rich touch sample / precise endpoint is covered by R25.
- UI-only hits are intentionally excluded above unless they feed control output.
