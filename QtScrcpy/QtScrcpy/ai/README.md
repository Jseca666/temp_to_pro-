# AI Control Module Boundary

This directory is the owner for desktop-side AI recognition and aim-control
logic. Keep AI math, AI defaults, model parsing, target selection, and AI-only
diagnostics here when possible.

Short ownership map: `aicontrol/AI_SYSTEM_BOUNDARIES.md`.
End-to-end chain/state model: `aicontrol/AI_CONTROL_CHAIN_MODEL.md`.

## Current Module Files

- `aicontrolsettings.h/.cpp`
  - Owns AI control defaults, priority normalization, trigger-key parsing, and
    high-cadence AI control timer interval shaping.
  - Trigger parsing includes grouped mouse triggers such as
    `mouse:left+right`; `VideoForm` owns the runtime latch semantics for those
    groups.
  - Owns the live filter/PID defaults and timing/cache constants used by both
    the floating panel and `AiControlRuntime`; keep UI ranges and runtime
    clamps in sync through these constants.
  - Owns timing/cache constants such as the `60000ms` timestamp history
    retention used for AI recognition/control bookkeeping.
  - UI and config code should read defaults from here instead of duplicating
    literals.
  - Startup must treat saved AI tuning as user-owned. `Config` may use these
    defaults for missing keys only; it must not migrate or reset existing
    `AiTouch*`, filter/prediction, trigger, dry-run, or priority values in
    `userdata.ini`.
- `aitargetselector.h/.cpp`
  - Owns person-level target grouping, lock-aware selection, and same-person
    head aim selection.
  - Normal target selection consumes observed tracks only. Tracker predicted /
    lost boxes remain visible in overlay diagnostics but should not compete
    with current observations; short control loss prediction belongs to
    `AiControlRuntime`.
  - If tracker identity breaks during fast view movement, a new observed
    candidate should win immediately instead of returning an empty candidate
    and continuing to drive an old prediction.
  - Current concrete weights are high-score-better:
    - observed tracker boxes are first grouped into same-person candidates.
      New target ownership is chosen by active lock continuity, then selected
      aim-point proximity to the crosshair. UI priority, confidence, area, and
      legacy score are only tie-breakers, so a far head cannot steal ownership
      from a nearer enemy person.
    - final diagnostic score remains `(sameEnemy + uiPriority + crosshairProximity + boxArea) * confidence`
    - active lock ownership is a hard gate: while a detection can still be
      associated with the current locked enemy, keep that target even if another
      visible target has a higher UI priority score
    - for a selected person, compatible `e_head` / `bachangtou` boxes from
      post-hold `rawDetections` can provide the aim point. Current-frame heads
      beat held heads; without a compatible head, aim falls back to the selected
      tracker/body aim ratio.
    - if the current lock is no longer associated, `AiControlRuntime` holds the
      old lock/prediction path for `50ms`; only after that missing window can
      `AiTargetSelector` choose the highest-scoring visible target again
    - within the active lock, distance/IoU association to the current lock is
      stronger than box area. If multiple person candidates can be associated
      with the current locked enemy, choose by association first, then
      aim/crosshair proximity and normal tie-breakers.
    - same-enemy association radius is intentionally tight (`~0.045..0.080`
      normalized aim distance plus IoU; mature locks cap around `0.060`).
      Broader mature-lock gates can merge nearby same-family boxes/parts into
      one high-age lock, feed the filter a discontinuous target track, and then make
      the controller appear to reverse while it catches the bad measurement.
    - same enemy continuity: `+5000`, plus `+3500` normalized aim-point proximity, `+2200` IoU association, and `+1000` when the lock is very close or has strong IoU
    - UI priority: `+6000` per rank step, with higher draggable UI rank
      receiving more score; this is now a tie-breaker after person proximity.
    - crosshair proximity: up to `+1600`, based on the selected person aim point
    - box area: `sqrt(normalizedArea) * 450`, so area remains a late tie-break
      after priority and distance/proximity
    - confidence has no hard bins; the detector confidence is only the multiplicative probability weight
    - no tiny-box penalty, center-crop/zoom bonus, same-head-group bonus, body-to-head upgrade, low-confidence switch penalty, or unrelated low-confidence penalty
  - `AiControlRuntime::selectTarget()` may feed an alpha-beta-predicted lock
    position to the selector so moving targets can stay associated. The
    estimator design itself is owned by `AiControlRuntime`; do not compensate
    selector/model jitter by adding output-side guards in `AiAimTouchDriver`.
  - Keep selection policy here instead of mixing target switching with filtering,
    prediction, or touch-output code.
- `aitracktracker.h/.cpp`
  - Owns the expert-direction YOLO-observation tracker between recognition and
    target selection.
  - Maintains per-target `[cx, cy, w, h, vx, vy]`, greedy class/IoU/distance
    association, short lost-track lifecycle, YOLO-delay compensation, alpha-beta
    position/velocity correction, and EMA width/height smoothing.
  - Observation-only: it does not consume AI aim, manual free-look, or any other
    own-control displacement.
  - Output prioritizes current observations. When observed tracks exist,
    lost/predicted tracks stay out of the overlay/control output list; short
    tracker prediction is emitted only when no current track is observed.
  - Emits Track prediction boxes with stable `trackId`; downstream overlay,
    selector, and control should consume these boxes instead of raw YOLO boxes.
  - It must not own aim priority, PID output, calibration, or touch posting.
- `aicontrolruntime.h/.cpp`
  - Owns lock continuity, timestamped alpha-beta target-state prediction, and
    per-control-tick dry-run state.
  - The current estimator is a lightweight async alpha-beta filter over
    `[errorPx, velocityPxS]`. It predicts by measured image-time deltas,
    updates with adaptive alpha/beta from residual, speed, confidence, and
    target size, and compensates YOLO delay by projecting from image time to
    output/current time.
  - This is the only place where the target-state filter should be redesigned.
    Filter changes should expose their diagnostics through `AiControlDryRunState`
    and the AI log, rather than changing target selection or touch output to
    hide bad estimates.
  - Timing is asynchronous:
    - YOLO/overlay updates carry `frameAcceptedNs` as the image timestamp and
      `inferenceDoneNs` as the output timestamp. `frameAcceptedNs` prefers the
      Android video PTS mapped into the desktop steady-clock epoch; raw
      `framePtsUs` and desktop accept time `frameObservedNs` are preserved for
      diagnostics.
    - Alpha-beta prediction uses `frameAcceptedNs` deltas, not the AI timer's
      nominal cadence.
    - A normal short AI aim release/re-arm only resets control motion; a long
      hold release resets runtime history.
    - Control ticks use measured `dt` only to extrapolate the filter state
      while the real AI finger is down. There is no separate motion generator
      in the runtime path.
  - It may bridge very short detector dropouts by predicting the locked target
    from the filter state. Keep those states marked as predicted and bounded;
    do not turn them into long blind tracking.
  - It should stay geometry/control-model focused and should not post touch
    messages directly.
- `aiaimtouchdriver.h/.cpp`
  - Owns high-cadence real AI aim-touch state, variable-`dt` timing, calibrated
    `B^-1` touch mapping, free-look rectangle boundary/re-grab semantics, and
    applied-command reporting.
  - AI aim output is already normalized `viewDeltaNorm`. Manual
    `mouseMoveMap.autoSensitivity` / mouse-DPI / native-tablet-size calibration
    must not be applied to PID output; it is only for human free-look input.
    The downstream `AiAim` free-look timer also keeps the pre-retune
    `sensitivity: 0.25` smoothing/snap envelope so keymap `speedRatioX/Y`
    changes do not alter AI aim force.
  - Caches the current `AiAimTouchConfig::sidecar` snapshot for diagnostics
    only. The sidecar comes from `InputConvertGame`'s real free-look
    `FreeLookContinuousState`; do not build a second AI-only
    `Lf/Ls/n/area/rho/chi/psi/xi` formula in the PID driver.
  - Boundary behavior should match free-look rather than becoming a separate
    AI-only drag model: the active AI stroke is bounded by the configured
    free-look rectangle; when a step hits that boundary, emit `MOVE` to the
    edge, then `UP -> DOWN` at the configured center so later ticks continue
    from a fresh view-control finger.
  - In calibrated mode, real control is prediction-aware visual PID:
    - use `filteredErrorPx` from `AiControlRuntime` as the PID error, so
      alpha-beta prediction and timestamped target state still define the target
    - convert PID output to desired screen-error closing velocity
    - expose PID output knobs `Kp`, `Ki`, `Kd`, `dead`, and vertical error gain
      `Y` in the floating panel; legacy touch `lead` / `maxScale` config keys
      are neutral and do not affect real PID output
    - PID tuning is lower-bound sanitized only in the runtime path. The UI
      uses `std::numeric_limits<qreal>::max()` only because Qt spin boxes
      require a numeric maximum; this is not a PID tuning cap.
    - expose estimator expert knobs `obs`, `lead`, `lost`, and `raw obs` through
      `AiControlRuntime::Settings`; these tune alpha-beta response,
      prediction horizon, lost-target bridge length, and raw-observation A/B
      mode, not touch output
    - `Ki` defaults to `0.0`; keep it there for first-pass real testing and
      only raise it slightly after Track/PID response is otherwise stable
    - multiply the PID velocity by measured `dt` directly; real touch PID does
      not add a hidden velocity cap, derivative low-pass, integral hard clamp,
      or acceleration shaping
    - map the PID screen step through calibrated `B^-1`
  - When calibration has produced a usable `calibB` matrix, `B^-1` is only the
    screen-step-to-touch mapping; otherwise it uses a simple scalar visual-error
    proportional fallback.
  - Predicted targets from `AiControlRuntime` are real short-horizon targets,
    not display-only weak targets. The runtime owns prediction validity gates;
    once `AiAimTouchDriver` receives `target 1`, it keeps driving toward the
    predicted error and does not turn `predictedTarget` into output
    suppression.
  - It does not add a second residual PID layer, separate forward attraction
    floor, or output-side lateral projection after the PID command. Keep
    the configured free-look rectangle boundary/re-grab behavior as the touch
    boundary rule.
  - It returns touch commands for `VideoForm` to post; it should not include UI,
    device lookup, or `QMouseEvent` plumbing.
- `aicalibrationpulse.h/.cpp`
  - Owns calibration pulse sequencing, pre/post YOLO sample capture, sample
    rejection, and `calibB` matrix text/quality estimation.
  - Calibration samples should use raw pre/post YOLO error delta as the `B`
    response signal. Keep filtered `filteredErrorPx` as `fltD/fltGap` diagnostics
    and stability reference, but do not let it filter away the deliberate
    pulse response.
  - `calibQ good` and `calibQ warn` are both usable by the controller. `warn`
    keeps the caution visible in the panel/log while still allowing provisional
    `B^-1` compensation during manual tuning.
  - Usable matrix estimates are persisted through `Config` as independent
    `AiCalibrationMatrix*` keys so they survive app restarts without being
    coupled to ordinary AI panel saves.
  - It returns pulse touch commands/log events for `VideoForm` to bridge.
- `aimodelcatalog.h/.cpp`
  - Owns AI model directory resolution and ONNX compatibility probing.
  - UI code should call this module instead of including ONNX Runtime headers
    or duplicating `QTSCRCPY_AI_MODEL_DIR` / `aicontrol/onnx` fallback logic.
- `aivisionobserver.h/.cpp`
  - Owns decoded-frame observation, preprocessing, ONNX Runtime execution,
    YOLO decode/NMS, handoff into `AiTrackTracker`, and AI status/profile
    logging.
  - It stamps each accepted frame with `frameAcceptedNs` from mapped Android
    video PTS when available, falling back to desktop accept time. It also
    keeps raw `framePtsUs`, desktop `frameObservedNs`, and
    `inferenceStartNs` / `inferenceDoneNs` around the ONNX pass before emitting
    `AiOverlayState`.
  - It should not own UI widgets or touch injection.
- `aicoordinatebridge.h/.cpp`
  - Owns the single legal conversion from AI-stream recognition geometry to
    UI/control semantic geometry.
  - Convert AI-stream frame size, detections, raw detections, target geometry,
    and track velocities before `AiOverlayState` reaches
    `AiRecognitionStateHub`, target selection, PID, or touch output.
  - It must not alter target priority, sensitivity, PID gains, or touch
    lifecycle semantics.
- `airecognitionstatehub.h/.cpp`
  - Owns the recognition-result fanout between `AiVisionObserver`,
    `AiAimControlLoop`, and projection display.
  - Runs on `AiControlThread`. Control-space `AiOverlayState` enters the hub;
    the control sink runs `AiAimControlLoop::updateOverlayState()`; the
    resulting display state is then queued to the projection overlay path.
  - Keep this as a bridge. It must not change tracker, target selection,
    alpha-beta, PID, or touch-output math.
- `aioverlaywidget.h/.cpp`
  - Owns AI box/preview rendering only.
  - Repaints Track prediction boxes between YOLO returns; raw YOLO boxes are
    not drawn directly in the normal path.
  - It should not decide target priority, write config, or send touch events.
- `aidetectiontypes.h`
  - Shared lightweight state structs crossing detection, control preview, and
    overlay rendering.
  - `AiOverlayState` carries the timing identifiers (`frameSequence`,
    `frameAcceptedNs`, `frameObservedNs`, `framePtsUs`, `inferenceStartNs`,
    `inferenceDoneNs`), raw/track counts, and Track metadata; downstream
    control code must preserve those fields instead of inventing local
    fixed-tick timestamps.

## Bridge Owners Outside This Directory

- `ui/videoform.*`
  - Allowed bridge responsibilities:
    - create and delegate to the floating AI settings panel for the projection
      window
    - receive display-ready `AiOverlayState` from `AiRecognitionStateHub`
    - create `AiControlThread`, publish projection-local snapshots for active
      device, frame size, show size, PID tuning, and calibration state, and
      bridge normal aim-control output to `IDevice::postAiViewControlDelta()`
    - keep legacy diagnostic `IDevice::postAiTouchEvent()` plumbing out of the
      normal aim path
    - keep AI settings synchronized with the active projection
    - delegate AI-control probe JSON execution to `AiControlProbeRunner`
    - bridge `AiAimCoexistWithFreeLook` from the floating panel/config to the
      active device before AI aim or calibration arms
  - Avoid adding new AI math, target heuristics, model compatibility logic, or
    control constants here. Add those to `ai/` first, then call the module.
  - Avoid adding floating-panel widgets, priority-list UI, probe JSON parsers,
    or reverse-replay command storage here.
- `ui/aicontrolpanel.*`
  - Owns the standalone floating AI settings window, local editor state, model
    picker, PID/filter controls, the `共存自由视角` arbitration checkbox,
    target-priority list, status text, geometry, and drag handling.
  - It emits panel intent; it does not own AI math, target selection,
    calibration pulse sequencing, touch posting, or JSON probe execution.
- `ui/aicontrolproberunner.*`
  - Owns AI-control probe JSON parsing, step scheduling, JSONL probe output,
    keymap activation for probes, snapshot generation, and reverse-replay
    command recording.
  - It may use `VideoForm` as a projection bridge, but new probe step logic
    stays in the runner.
- `ui/dialog.*`
  - Allowed bridge responsibilities:
    - attach/detach `AiVisionObserver`
    - sync persisted AI settings between `UserBootConfig` and each `VideoForm`
  - Avoid adding new AI control defaults, priority parsing, or model probing
    here.
- `util/config.*`
  - Allowed bridge responsibilities:
    - persist AI settings
    - migrate old unsafe defaults to current safe defaults
  - Defaults must come from `AiControlSettings`.
- `QtScrcpyCore/.../controller/inputconvertgame.*`
  - Allowed responsibility:
    - arbitrate AI aim touch ownership against free-look ownership, including
      the `setAiAimCoexistWithManualView()` coexist/exclusive mode switch, and
      forward touch messages.
    - in coexist mode, emit AI free-look `viewDeltaNorm` as a fixed
      `POINTER_ID_AI_AIM` second finger while manual free-look keeps the normal
      script touch slot; in exclusive mode, preserve the old single-slot
      `AiAim` handoff.
  - It must not contain AI target selection, YOLO state, PID/filter math, or
    model-specific rules.

## External Workspace Assets

- `aicontrol/onnx/`
  - Local model assets and experimental ONNX variants.
- `aicontrol/tools/`
  - Offline/passive tools only by default.
  - `analyze_ai_control_log.ps1` may read logs after manual tests.
  - Do not add auto-touch or auto-aim runners unless the user explicitly asks
    for automated real-control tests.
- `aicontrol/*.md`
  - Design notes and tuning/model handoff docs.

## Current Known Debt

- Floating-panel UI and AI probe JSON have been split out of `VideoForm`.
  Keep future panel work in `AiControlPanel` and probe work in
  `AiControlProbeRunner`; see `aicontrol/AI_UI_OWNERSHIP.md`.
- `AiVisionObserver` is intentionally large because it contains several GPU
  preprocessing experiments. Keep alternative recognition paths behind clear
  profile labels and do not mix them with control-model changes.

## Change Rule

When touching AI control, state which layer changed:

- recognition: `AiVisionObserver`
- target/prediction model: `AiControlRuntime`
- multi-target scoring: `AiTargetSelector`
- real aim-touch output/PID state: `AiAimTouchDriver`
- calibration pulse / `B` matrix estimate: `AiCalibrationPulse`
- defaults/priority/trigger: `AiControlSettings`
- floating settings UI: `AiControlPanel`
- AI-control probe JSON/JSONL: `AiControlProbeRunner`
- projection UI bridge: `VideoForm`
- persisted config bridge: `Config` / `Dialog`
- touch ownership bridge: `Controller` / `InputConvertGame`

This keeps future regressions traceable and avoids blaming projection, AI, and
touch ownership for each other's bugs.
