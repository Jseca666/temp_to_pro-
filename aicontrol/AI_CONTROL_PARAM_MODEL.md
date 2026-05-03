# AI Control Parameter Model

This note freezes the current understanding before the next real touch-control
round. The immediate goal is to avoid another overly aggressive camera fling by
separating units and responsibilities first.

For the current end-to-end control chain, owner map, unit contract, and update
checklist, keep `AI_CONTROL_CHAIN_MODEL.md` current in the same round as any
chain/model change. Use this file for parameter details, tuning background, and
historical reasoning.

## Current Safety State

- Real AI touch output is an alpha-beta-predicted visual PID path:
  `AiControlRuntime` owns target lock / timestamped filter state, and
  `AiAimTouchDriver` owns the PID touch output.
- It is armed only while the configured AI aim trigger is held over the
  projection.
- Real AI `MOVE` output is now driven by an independent high-cadence
  `Qt::PreciseTimer`, not by projection frame / overlay / inference callback
  cadence.
  - target cadence matches free-look: default `336 Hz`
  - live `dt` is clamped to the same `288~480 Hz` band
  - PID output is a desired screen-error closing velocity multiplied by live
    `dt`
  - tiny or same-position `MOVE` packets are still sent; do not add a
    small-move skip threshold on the AI path
- Real AI output is valid only for fresh source-image observations. The control
  loop now gates on both overlay callback freshness and `imageAgeMs` from
  `AiControlRuntime`; a target whose source frame is older than about `120 ms`
  is not advanced by the high-cadence PID loop. This is part of the closed-loop
  data contract: PID must not continue integrating or enqueueing free-look
  deltas from queued/stale video frames.
- When image freshness fails, `AiAimControlLoop` logs `ai stale-image hold`,
  clears `AiAimTouchDriver`'s PID step state, resets control tick timing in
  `AiControlRuntime`, stops the high-rate timer, and resumes only after a fresh
  target sample arrives.
- AI detection, target selection, status text, highlight, dry-run planning, and
  touch diagnostics remain active.
- The old direct pixel-error -> absolute touch-position shortcut is still
  considered unsafe and must not be restored.
- No trajectory/jerk preview or motion generator runs in the real control
  path. The overlay draws target/aim/error state only; touch execution is
  diagnosed through `stepNorm` and `cmdPx`.
- The current real-touch output layer uses free-look view deltas, not a
  separate direct AI pointer stroke.
  - `AiAimTouchDriver` computes PID `viewDeltaNorm`.
  - `AiAimControlLoop` posts it through `IDevice::postAiViewControlDelta()`.
  - `InputConvertGame` enqueues the normalized delta into the existing
    free-look view-control model. With `AiAimCoexistWithFreeLook=true`
    (default), AI deltas drive a fixed `POINTER_ID_AI_AIM` second finger while
    manual free-look/anchored-look keeps the normal slot. With it `false`,
    `AiAim` uses the older exclusive slot handoff.
  - In coexist mode the fixed AI finger is a per-hold physical relay: arm creates
    it, release stops accepting AI deltas, and final `UP` is sent immediately.
    Keeping the physical AI contact down after release makes the next manual
    free-look gesture a two-finger game-side gesture and is treated as a bug.
  - The free-look path owns the actual finger, rectangle boundary, re-grab, and
    contact sampling behavior. Boundary re-grab is allowed only while the AI
    trigger/session is active.
  - Direct target-pixel `postAiTouchEvent()` is legacy diagnostics only and
    must not arm/create the coexist relay. It should not become the normal aim
    path again without updating
    `AI_CONTROL_CHAIN_MODEL.md`. Coexist mode may still use
    `POINTER_ID_AI_AIM` internally as the second finger's transport identity.

## Why The Last Attempt Flinged

The failed mapping was effectively:

```text
target_error_norm -> target_error_px -> target_error_px * mouseMoveMap.sensitivity -> absolute touch offset
```

That is not the same model used by manual free-look.

Manual free-look uses:

```text
raw mouse delta
  -> mouseMoveMap.sensitivity
  -> normalized free-look input delta
  -> timed delta queue
  -> 336 Hz free-look timer
  -> bounded touch geometry
  -> touch sidecar/readout
```

The missing term is the game camera response:

```text
touch movement over time -> in-game camera pixels / degrees
```

So `mouseMoveMap.sensitivity` is only the host-input-to-touch ratio. It is not
an AI closed-loop gain from screen error pixels to touch position. Treating it
as that gain creates a large one-frame absolute jump.
`mouseMoveMap.autoSensitivity` is also manual-input-only: it calibrates desktop
mouse pixels against the tablet/native axes for human free-look, but AI aim
already sends normalized `viewDeltaNorm` through `postAiViewControlDelta()`.
Do not apply the 1200-DPI/native-size auto-sensitivity to AI PID output.

## Existing Free-Look Model

Source owner:

- `InputConvertGame::processMouseMoveDelta()`
- `InputConvertGame::onFreeLookTimer()`
- `mouseMoveMap` in the active keymap

Current key values from `QtScrcpy/keymap/sanjiaozhou.json`:

- `mouseMoveMap.autoSensitivity.enabled = true`
- `mouseMoveMap.autoSensitivity.mouseDpi = 1200`
- `mouseMoveMap.autoSensitivity.desktopDpiX/Y = 1200`
- legacy fallback remains `speedRatioX/Y = 0.25`
- `freeLook.centerPos = 0.7318318285, 0.2650771388`
- `freeLook.width = 0.4934782609`
- `freeLook.height = 0.4580645161`
- `anchoredLook.key = Key_T`
- `anchoredLook.anchorPos = 0.3038920056, 0.9158485273`

Free-look unit notes:

- `distanceRaw` is host raw-relative mouse movement or Qt fallback mouse delta.
- `sensitivity` converts host delta units to normalized touch-space offset.
- The current normal gameplay path resolves sensitivity against the native
  device axes from `QTSCRCPY_DEVICE_NATIVE_WIDTH_PX/HEIGHT_PX` when available
  (falling back to the video frame axes), not the resizable projection widget.
  With the current 1200-DPI auto-sensitivity profile this yields approximately:

```text
x_delta_norm ~= raw_x / native_width
y_delta_norm ~= raw_y / native_height
```

- AI aim is different: its PID step has already been mapped to a normalized
  view-control delta before it reaches `InputConvertGame`, so it bypasses this
  manual mouse DPI conversion. The free-look timer can still use the legacy
  pre-DPI-retune envelope equivalent to `sensitivity: 0.25` as the
  smoothing/snap envelope for the `AiAim` owner, but it must not use
  `speedRatioX/Y = 0.25` parsed as `4.0` or `autoSensitivity` as an AI gain.

- Movement is not sent directly per mouse packet. It is queued as timed slices
  and consumed by a high-cadence free-look timer.
- Current cadence band is `288~480 Hz`, default `336 Hz`.
- The free-look rectangle clamps local motion and re-grabs from center on
  boundary hit.

## Existing Steer PID Model

Source owner:

- `SteerContinuousParams`
- `SteerContinuousState`
- `stepSteerCore()`
- `stepSteerVariableH()`
- `steerpidtuning.h`

Useful structure to copy conceptually:

- It separates `goal`, `state`, `params`, and `readout`.
- It has explicit time step handling instead of one-frame jumps.
- It clamps goals before stepping.
- It has proportional/derivative/integral terms, velocity clipping, and snap
  gates.

Do not copy steer radius/annulus semantics directly for aiming. The useful part
is the control-shape pattern:

```text
target goal -> stateful controller -> bounded per-tick output -> touch readout
```

Important steer geometry defaults:

- `T_goal = 0.10`
- `rho_path = 1.18`
- `Kp_phi = 900`
- `Kd_phi = 48`
- `Kp_t = 220`
- `Kd_t = 34`
- `Kp_n = 140`
- `Kd_n = 22`
- `goal_snap_dist = 0.015`
- `goal_snap_speed = 0.10`
- `v_clip = 12.0`

These are for joystick-local normalized geometry, not for camera aiming pixels.

## AI Detection / Aim Planning Model

Source owner:

- `AiTrackTracker`
- `AiControlRuntime`
- `AiControlDryRunState`
- `AiOverlayState`

Current recognition-to-control handoff:

```text
YOLO raw box + capture timestamp
  -> AiTrackTracker alpha-beta/EMA observation-only Track state
  -> Track prediction box + trackId
  -> AiTargetSelector person grouping / lock association
  -> AiControlRuntime selected-target geometry/error handoff
  -> AiControlRuntime selected-target error filter
  -> AiAimTouchDriver PID touch output
```

Raw YOLO boxes are observations. The normal overlay/control path consumes Track
prediction boxes.

The Track predictor is observation-only. It does not consume AI aim, manual
free-look, or any other own-control displacement.

Current AI target state units:

- `normalizedRect`: normalized frame coordinates.
- `trackId`: stable identity from `AiTrackTracker` when available.
- `aimPoint`: normalized frame coordinates.
- `frameCenter`: currently `0.5, 0.5`.
- `error = aimPoint - frameCenter`: normalized frame error.
- `error_px = error * frameSize`: screen/frame pixel error.
- `observedErrorPx`: selected-target measurement sent into the estimator. It
  follows the selected detection's current `aimPoint` in screen pixels; it must
  not be a second low-pass geometry state.
- `filteredErrorPx`: primary PID input. In raw-observation mode it follows the
  fresh selected-target measurement; in non-raw experiments it carries the
  alpha-beta-corrected/predicted screen error.
- `estimatedErrorVelocityPxS` / `estimatedErrorAccelPxS2`: filter target error
  motion diagnostics.
- Visible target association first uses same Track identity, then same-family
  spatial association around the predicted lock position so moving targets
  remain connected. The selected-target error filter design is isolated in
  `AiControlRuntime`; avoid changing PID output to mask bad filter estimates.
- Target selection is person-first. `AiTargetSelector` groups observed tracker
  boxes into same-enemy candidates, keeps the same-lock candidate authoritative,
  then ranks by selected aim-point distance to the crosshair; UI class priority
  is only a tie-breaker. Same-person head aim may come from post-hold
  `rawDetections`, with current-frame heads preferred over held heads. If the
  locked target is missing for less than
  `AiControlSettings::kAiTargetRetargetMissingGraceMs` (`50ms`), selector
  returns no replacement so the non-raw runtime hold/lost bridge can absorb
  short detector or class jitter before retargeting. In raw-observation
  gameplay, the simpler `AiVisionObserver` raw frame hold runs earlier and
  feeds held raw boxes into tracker/selection directly.
- Track filtering is separate from selected-target error filtering:
  `AiTrackTracker` smooths/predicts box identity and position, while
  `AiControlRuntime` estimates the screen error that PID should close.
- Selected-target geometry is separate from selected-error filtering:
  `targetRect`, `aimPoint`, and lock association follow the selected tracked
  detection immediately. Do not translate the control target rectangle to
  `obs` / `est`; a 2026-04-27 fixed-target replay showed that pre-filtering
  this geometry made the cyan/yellow control box lag behind raw/track boxes
  during fast aim motion. Smoothing belongs only in `filteredErrorPx`.
- Current filter is the low-complexity expert path: predict `[errorPx,
  velocityPxS]` by real image-time delta, update with adaptive alpha/beta from
  residual, speed, confidence, and size, and compensate YOLO output delay before
  PID sees the target.
- Control freshness is measured from the source frame timestamp, not from the
  UI-thread overlay arrival alone. During video backlog bursts, overlay updates
  can still arrive while `imageAgeMs` / `srcAge` show that the observation is
  already stale; those samples may update diagnostics but must not drive real
  PID output.
- The current gameplay control path is `raw obs` first. With
  `rawObservation=true`, observed targets keep the current low-latency behavior:
  PID receives the fresh selected-target error through `filteredErrorPx`
  (`est ~= err/obs`), without alpha-beta correction or lead extrapolation.
- The legacy alpha-beta knobs `obs` / `filterResponseScale` and `lead` /
  `predictionLeadScale` remain loaded for compatibility and for non-raw
  experiments, but they are hidden from the normal floating-panel path and do
  not affect raw-observation control.
- `hold` / persisted `lostPredictionFrames` is visible as the raw
  frame-hold count. With `rawObservation=true`, `AiVisionObserver` repeats last
  raw boxes for up to N recognition frames before tracker/target selection.
  `0` disables the layer. This does not touch PID, sensitivity, or
  `AiControlRuntime` control math.

Persistence rule:

- AI floating-panel persistence is owned by `AI_UI_OWNERSHIP.md`.
- Saved panel snapshots are merged through `UserBootConfig` /
  `QtScrcpy/config/userdata.ini` only from the explicit floating-panel `Save`
  path.
- Startup may use current defaults only for missing keys. It must not migrate
  or reset already saved `AiTouch*`, filter/prediction, trigger, dry-run, or
  priority values, even when they happen to match an older default profile.

Current class aim-point ratios:

- `e_head`, `bachangtou`: box vertical ratio `0.50`
- `enemy`, `bachang`: box vertical ratio `0.30`
- `xiaobing`: box vertical ratio `0.38`
- `daodi`: box vertical ratio `0.45`

Current target priority default:

```text
e_head,bachangtou,enemy,bachang,xiaobing,daodi,teammate
```

Teammate is excluded from selection even if present in priority.

## Required AI Aim Control Layers

The next real-control design should have these layers, in this order.

1. Target layer

- same-person grouping / aim-point proximity
- class priority as a tie-breaker
- target confidence threshold
- lock hysteresis / same-target bonus
- lost-frame hold / brake policy
- aim-point ratio per class
- optional aim center override if the game's real crosshair is not exactly
  frame center

2. Error layer

- `error_norm`
- `error_px`
- deadzone in pixels
- target-size-aware scaling if distant targets jitter too much
- confidence-weighted smoothing

3. Controller layer

- output domain should be raw-mouse-equivalent delta or touch velocity, not
  absolute touch position
- proportional gain: `px_error -> output_rate`
- derivative damping: suppress box jitter / detector oscillation
- optional integral term, disabled by default
- max output speed
- max acceleration / slew rate
- settle radius in pixels

4. Free-look output layer

- free-look center / rectangle are geometry bounds, not control gain
- `mouseMoveMap.sensitivity` should be used only when converting a synthetic
  raw-equivalent delta into free-look normalized delta
- output should ideally enter the same timed free-look path instead of bypassing
  it with direct absolute `MOVE`
- keep `QMouseEvent` out of the path

5. Touch readout layer

- keep normal `CMT_INJECT_TOUCH` for the first stable version
- upgrade to `CMT_INJECT_TOUCH_SAMPLE_PRECISE` after the controller is stable
- pressure/contact sidecar can later reuse the free-look model

## Geometry / Touch Dynamics Coupling Policy

Do not force the first real controller to solve geometry and contact dynamics
at the same time.

V1 geometry control should depend on:

- filtered screen error `e_hat`
- error velocity `e_dot_hat`
- current screen-equivalent velocity `w`
- current acceleration `a`
- segment state `e0 / e_goal / T_eff / t_seg / ell0 / progress`
- confidence / target-size / lock state `c / s / age / lost`
- dynamic step `h`

V1 touch dynamics should be readout or a light envelope only:

- `Lf / Ls`
- pressure / contact area
- contact deformation / orientation
- Current AI aim sidecar source:
  - `InputConvertGame` owns the actual free-look sidecar formulas and state.
  - `AiAimTouchConfig::sidecar` exposes the live free-look
    `Lf/Ls/n/area/rho/chi/psi/xi/vHat/conf/phi` snapshot to AI diagnostics.
  - `AiAimTouchDriver` may log/cache this snapshot, but it must not recompute a
    separate contact model or let slow sidecar states steer PID geometry.
  - AI/manual free-look owner handoff preserves `FreeLookContinuousState`
    latents with `preserveFreeLookContinuousState()` so the next finger starts
    from a continuous contact envelope.

Do not let slow contact states directly steer the main geometry direction in
V1. That can create a hidden feedback loop and make detection jitter or lost
frames produce unexplained oscillation.

The touch-dynamics formulas are reused from existing project code:

- free-look contact/sidecar:
  - `buildFreeLookContinuousParams()`
  - `stepFreeLookContinuousState()`
  - `buildFreeLookTouchSampleRequest()`
- steer-wheel contact/readout:
  - `SteerContinuousParams`
  - `stepSteerCore()`
  - `buildSteerTouchSampleRequest()`

The intended later coupling is:

```text
geometry state -> motion intensity -> Lf/Ls/n/A/xi/rho/chi/psi -> touch readout
```

Only after that is stable should `Lf/Ls` lightly shape envelope limits such as
`v_max / a_max / j_max`. They should not directly change aim direction.

## Parameters That Should Become AI UI Controls

Safe first UI controls:

- `aim center x/y`
- `aim ratio: enemy body`
- `aim ratio: enemy head`
- `lock hold frames`
- `lost release frames`
- `hold radius / noise floor`
- `T_min / T_max`
- `E_ref`
- `residual ratio`
- `zeta`
- `feedback omega scale`
- `v/a/j cap multipliers`
- `retarget gate`
- `dry-run`

Keep hidden or read-only at first:

- free-look rectangle
- free-look sensitivity
- touch sample rate
- pressure/contact readout values
- steer PID internals

## Current Trajectory Preview / V1 Touch Model

The current preview is the first code shape for the expert-recommended layered
model. Real touch output is a conservative incremental V1, not the final
high-rate controller.

Pipeline:

```text
target error
  -> alpha-beta estimate
  -> segment T_eff / e_goal planning
  -> minimum-jerk reference
  -> second-order damping feedback
  -> v/a/j vector-norm clamps
  -> overlay preview
  -> small normalized touch increment
  -> short-lived AI aim finger offset around the free-look anchor
```

Preview state:

- `e_hat`
- `e_dot_hat`
- screen-equivalent velocity `w`
- acceleration `a`
- jerk `j`
- segment state `e0 / e_goal / T_eff / t_seg / ell0 / progress`
- confidence / target-size / dynamic step `c / s / h`

Current constants:

- `T_min = 0.030s`
- `T_max = 0.100s`
- `E_ref = 150px`
- `h_max = 1 / 288s`
- `residualRatio = 0.06`
- `zeta = 1.05`
- `feedbackOmegaScale = 2.0`
- `gammaV = 1.18`
- `gammaA = 1.25`
- `gammaJ = 1.35`

Goal time schedule:

```text
T_sched = clamp(
    0.032 + 0.065*rE + 0.010*farRatio + 0.008*rC,
    0.030,
    0.100)
```

Caps are derived from the minimum-jerk segment length `L` and effective time
`T`:

```text
vCap = max(450,     gammaV * 1.875 * L / T)
aCap = max(24000,   gammaA * 5.77  * L / T^2)
jCap = max(5000000, gammaJ * 60.0  * L / T^3)
```

Important behavior:

- The segment does not aim to hard-zero the error. It leaves a residual target
  at `max(noiseFloor, 6% of start error)`.
- If the measured step is larger than `h_max`, the preview substeps before
  integrating jerk, acceleration, and velocity.
- Inside the hold/noise radius, it does jerk-limited braking instead of chasing
  box jitter.
- Retargeting is gated so small detection jitter does not restart the
  minimum-jerk phase every frame.
- The overlay shows `T`, progress, velocity, acceleration, jerk, clamp, and
  hold state.

Target observation is still refreshed by AI overlay/inference updates, but real
AI touch output is now emitted by a dedicated high-rate timer. The timer uses
the latest target state and sends at the free-look-like cadence instead of
waiting for projection frames.

Current V1 touch constants in `AiAimTouchDriver`:

- the configured AI aim trigger over the projection arms real AI view control.
  Single mouse/key triggers release the AI aim finger on trigger-up.
  `mouse:left+right` is a grouped mouse trigger: the first pressed left/right
  button owns the AI aim hold, the other cannot steal it, and the AI aim finger
  is released only after both left/right buttons are up
- AI control timer: default `336 Hz`, live `dt` clamped to the same `288~480 Hz`
  band used by free-look
- deadzone default: `10px`
- rough response scale: `kNormPerPx = 0.000075`
- calibrated mode uses prediction-aware visual PID on `filteredErrorPx`;
  `Kp`, `Y`, `Ki`, `Kd`, and `dead` are the floating-panel PID knobs
- PID tuning keeps lower bounds only in the real runtime path. The floating
  panel uses `std::numeric_limits<qreal>::max()` only because Qt spin boxes
  require a numeric maximum; do not add PID upper caps back.
- runtime estimator / continuity fields are separate from PID: normal
  raw-observation play exposes `hold` and `raw obs`; legacy `obs` / `lead`
  stay loaded as hidden compatibility controls for non-raw experiments
- `Ki` defaults to `0.0` for the expert-direction first pass. Keep it at zero
  while validating Track/control-input closure; add only a small amount if a
  stable system still has persistent one-sided bias.
- legacy `lead` / `maxScale` config keys are neutral compatibility values and
  do not affect real PID output
- AI floating-panel edits update runtime state first. Persisted tuning changes
  require the explicit floating-panel `Save` path defined in
  `AI_UI_OWNERSHIP.md`; lifecycle paths must not rewrite saved panel history.
- no trajectory velocity feed-forward, warm-up scaling, lateral projection,
  near-target settle damping, or output-side acceleration shaping runs in the
  real touch path
- safe control radius currently spans the full frame diagonal, so any
  on-screen target can start movement
- settled release / reacquire radius is disabled; the trigger hold owns
  stroke lifetime
- tiny or same-position `MOVE` packets are sent; do not reintroduce the old
  `0.6px` skip threshold
- target switch gate no longer releases/restarts the AI aim finger while the
  left mouse button is held. `e_head`/`bachangtou` share one head group, and
  `enemy`/`bachang` share one body group; same-group lock resets should not
  force `UP -> DOWN`.
- calibration pulse remains larger at about `0.018` normalized touch units

Important: this maps screen error to a per-update touch increment, not to an
absolute touch point. A target must keep being detected to keep applying fresh
`MOVE` force, but the AI finger itself stays down until left-button release or
another explicit ownership boundary.

## Current Diagnostics And Calibration

`VideoForm` now writes a UI-thread AI control log to:

```text
QtScrcpy/output/x64/RelWithDebInfo/ai_control_live.log
```

The log is append-only and records:

- target label / class / confidence / lock age
- raw error `err`
- selected-target measurement `obs`. Non-raw experiments may also log
  observation jump `obsJ`, compatibility blend `obsA`, and damp flag `obsD`.
  In the current geometry-separated model `obsA` should normally be `1.0` and
  `obsD` should normally be `0`; if they are not, inspect `AiControlRuntime`
  before tuning PID.
- estimated error `est`
- alpha-beta velocity/acceleration diagnostics `vo` / `ao`
- alpha-beta update diagnostics `abRes`, `abA`, `abB` in non-raw experiments
- raw continuity/tuning diagnostics `fLost`, `fRaw`; with raw frame hold active,
  nearest raw box diagnostics may include `boxRawHold`, and probe raw detections
  include `hold` / `holdAge`
- legacy `fObs` / `fLead` remain in probe JSON and non-raw compatibility logs
- recognition/control timing `tau`, `imgAge`, `measDt`, `tickReqMs`, `tickDtMs`
- PID accumulator diagnostics `pidI` / `pidD`
- estimator mismatch diagnostic `estMismatch`
- raw/tracker/control/display box diagnostics:
  `boxRaw`, `boxTrk`, `boxT`, `boxDraw`, `boxDrawDt`,
  `boxRawDrawDist`, `boxRawDrawIou`
- active AI touch position `touchNorm`
- executed touch step `stepNorm` and reconciled screen displacement `cmdPx`
- touch boundary/execution feedback `applyScale`, `bound`, `suppress`, `bMap`
- explicit calibration events, commanded normalized touch position `cmdNorm`,
  and the latest overlay target/error state

Normal control-preview rows are rate-limited. Calibration events are forced and
reuse the latest overlay state so the pulse timestamps can be correlated with
the target error movement.

The AI floating panel now has a `calib pulse` button. It is intentionally a
manual real-touch action and is only enabled when:

- projection has a valid frame size
- `AI control` is enabled
- `dry-run` is off

The current calibration sequence sends four tiny directional pulses through the
same free-look view-control path as normal AI aim:

```text
x+ -> x- -> y+ -> y-
```

Each direction is:

```text
arm AI free-look ownership at the free-look anchor
post about 0.018 normalized view delta
post the inverse delta back to anchor
release AI free-look ownership
```

This is not the final controller. Its purpose is to measure a safe local
response sample:

```text
known tiny touch pulse -> logged target error change -> estimate B / delay / dead zone
```

If the pulse is still visibly too strong, reduce `m_aiCalibrationPulseNorm`
before collecting serious calibration data.

## Next Safe Implementation Shape

Preferred next implementation:

```text
AiControlRuntime target
  -> AI aim controller state
  -> synthetic raw-equivalent delta per tick
  -> InputConvertGame free-look-style timed queue
  -> existing direct-spatial touch output
```

Avoid:

```text
target_error_px * mouseMoveMap.sensitivity -> absolute touch point
```

That shortcut is the one that caused the fling.
