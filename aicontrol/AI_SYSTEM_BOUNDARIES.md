# AI Aim System Boundaries

This note is the short handoff for AI aim-control ownership. Keep it small and
current. Keep detailed chain/state ownership in `AI_CONTROL_CHAIN_MODEL.md` and
put long tuning history in `AI_CONTROL_PARAM_MODEL.md`.

## Data Flow

```text
decoded frame
  -> AiVisionObserver
  -> AiTrackTracker
  -> AiOverlayState
  -> AiCoordinateBridge
  -> AiRecognitionStateHub
  -> AiTargetSelector
  -> AiControlRuntime
  -> AiAimControlLoop
  -> AiAimTouchDriver
  -> IDevice::postAiViewControlDelta()
  -> InputConvertGame free-look continuous touch path
```

## Owners

- `AiVisionObserver`
  - Owns frame timestamps, preprocessing, ONNX inference, YOLO decode, NMS, and
    raw detections before tracker handoff.
  - Uses a single pending-frame slot with latest-frame overwrite. If inference
    is busy, newer frames replace the unconsumed pending frame instead of
    building a YOLO queue.
  - Must not own target lock, PID state, or touch output.

- `AiCoordinateBridge`
  - Owns AI-stream-to-control-space geometry conversion for the dual-stream
    path after `AiVisionObserver` / `AiTrackTracker` have produced
    `AiOverlayState`.
  - Everything downstream of this boundary uses UI/control frame units. Do not
    let raw AI-stream `frameSize`, pixel velocity, or raw box geometry reach
    `AiRecognitionStateHub`, `AiTargetSelector`, `AiControlRuntime`, PID, or
    touch output.
  - Must not own target priority, tracking identity, PID state, sensitivity, or
    touch lifecycle.

- `AiTrackTracker`
  - Owns target identity/lifecycle between YOLO observations and downstream
    selection/rendering.
  - Maintains `[cx, cy, w, h, vx, vy]`, greedy class/IoU/distance association,
    YOLO-delay compensation, adaptive alpha-beta correction, EMA size smoothing,
    and up to `6` missed YOLO updates of short prediction.
  - Observation-only: it does not consume AI aim, manual free-look, or any
    other own-control displacement.
  - Output prioritizes observed tracks. Lost/predicted tracks are emitted only
    when there are no current observed tracks, so old predictions do not mix
    with fresh detections.
  - Emits stable Track prediction boxes with `trackId`; overlay and
    `AiTargetSelector` should consume these boxes rather than raw YOLO boxes.
  - Must not own class priority, PID state, calibration, or touch output.

- `AiVisionObserver` raw frame hold
  - Owns the raw-observation frame-hold layer before `AiTrackTracker`.
  - Active only when `rawObservation=true` passes a positive panel `hold`
    count; `0` disables it.
  - Holds last raw boxes for N recognition frames without smoothing, velocity
    prediction, Kalman state, PID changes, or touch-output changes.
  - Marks diagnostics as `frameHeld` / `frameHoldFrames`; selector should still
    receive them as ordinary candidates, not `predictedTrack`.

- `AiTargetSelector`
  - Owns observed Track person grouping, same-target association, head-aim
    selection, and retarget gating.
  - Tracker-predicted/lost boxes are overlay diagnostics only for selection.
    In raw-observation gameplay, short YOLO loss is handled before selection by
    `AiVisionObserver` raw frame hold; the old `AiControlRuntime` bridge stays
    a non-raw compatibility path.
  - Chooses new candidates at the person level. Tracker boxes that look like
    the same enemy are grouped first; selection then prefers lock continuity and
    aim/crosshair proximity. UI target priority, confidence, area, and score are
    only tie breakers and must not let a far head steal a nearer person.
  - May use post-hold `rawDetections` only to choose a compatible same-person
    head aim point. Current-frame heads outrank held heads; without a compatible
    head, aim falls back to the selected tracker/body aim ratio.
  - Same-lock candidates remain authoritative. If the lock is not observed for
    less than `kAiTargetRetargetMissingGraceMs` (`50ms`), it returns an empty
    candidate so `AiControlRuntime` can hold/predict instead of retargeting to
    the next candidate.
  - May receive the current/predicted lock anchor from `AiControlRuntime`.
  - Same `trackId` from `AiTrackTracker` is the strongest lock-continuity
    signal; spatial same-family association is still the fallback when Track
    identity is unavailable.
  - Must not own filter state, control history, PID, or output clamps.

- `AiControlRuntime`
  - Owns target lock state, target-state filtering/prediction, asynchronous
    timestamps, and predicted lost-target bridge.
  - Owns target continuity events. It increments `targetEpoch` and marks
    `targetChanged` / `targetReacquired` when target identity is reselected or
    reacquired after no-target, so PID state refresh is driven by target state
    without touching the downstream touch session.
  - Owns the selected-target observation stabilizer between `AiTargetSelector`
    and alpha-beta: raw `errorPx` remains diagnostic, stabilized
    `observedErrorPx` is the estimator measurement, and near-field jitter is
    diagnosed as `obsJ` / `obsA` / `obsD`.
  - Current filter is the expert-direction lightweight alpha-beta estimator:
    predict by measured `frameAcceptedNs` delta, update `[errorPx, velocityPxS]`
    with adaptive `alpha/beta`, and compensate YOLO output delay before handing
    `filteredErrorPx` to PID.
  - Owns the persisted filter/prediction values: `filterResponseScale`
    (`obs`), `predictionLeadScale` (`lead`), `lostPredictionFrames` (`lost`),
    and `rawObservation` (`raw obs`). Normal gameplay is raw-observation-first:
    `obs` / `lead` stay hidden compatibility controls for non-raw experiments,
    while visible `hold` uses the persisted `lostPredictionFrames` value for
    the raw frame-hold layer. These values must not move into `VideoForm` math
    or `AiAimTouchDriver`.
  - Must not post touch events or add touch-output protection layers.

- `AiRecognitionStateHub`
  - Owns recognition-result fanout on `AiControlThread`.
  - Raw recognition state enters here from `AiVisionObserver`; the hub runs the
    control sink first, then queues display-ready state to `VideoForm`.
  - Must not alter tracker, target selection, alpha-beta, PID, or touch-output
    math.

- `Config` / `UserBootConfig`
  - Owns persisted AI floating-panel tuning in `userdata.ini`.
  - Startup may fill missing keys with current defaults, but must not migrate
    or reset already saved `AiTouch*`, filter/prediction, trigger, dry-run, or
    priority values.
  - Persists `AiAimCoexistWithFreeLook` (default `true`), which controls
    whether AI aim gets a fixed `POINTER_ID_AI_AIM` second finger or must use
    the old exclusive handoff on the normal free-look slot.

- `AiAimControlLoop`
  - Owns the per-projection control session: trigger hold, high-rate timer,
    stale overlay gating, runtime-to-driver orchestration, and command
    reconciliation.
  - Stale overlay/image or no-target while the trigger is still held is an
    output pause only: reset control motion and sleep the high-rate timer until
    fresh state returns. Do not release the downstream coexist relay finger from
    this layer.
  - Runs on `AiControlThread`. UI code must update snapshots for device, frame
    size, show size, tuning, and calibration rather than reading panel/widgets
    on each high-rate tick.
  - Must not contain estimator math or PID equations.

- `AiAimTouchDriver`
  - Owns PID touch output, variable-`dt` integration for PID output, calibrated
    `B^-1` mapping, free-look rectangle boundary/re-grab, and applied-command
    reporting.
  - Refreshes PID state only when the runtime target epoch changes. It does not
    infer target switching from labels/classes on its own and does not release
    the AI session for no-target or stale state.
  - Sanitizes PID tuning with lower bounds only; do not add output-side upper
    caps for `Kp`, `Y`, `Ki`, `Kd`, or `dead` to hide tuning/model issues.
  - Caches `AiAimTouchConfig::sidecar` for diagnostics only. The actual
    `Lf/Ls/n/area/rho/chi/psi/xi` sidecar state is owned by
    `InputConvertGame`'s free-look continuous path.
  - Must not change target selection, filter estimates, or predicted target
    validity.
  - Do not add sign guards, confidence bins, attraction floors, warm-up ramps,
    lateral projection, or extra damping here to hide estimator bugs.

- `AiCalibrationPulse`
  - Owns calibration pulse sequencing, raw pre/post error sampling, sample
    rejection, and `calibB` matrix quality text.
  - Uses raw YOLO error deltas for `B`; filtered estimates are diagnostics only.

- `InputConvertGame`
  - Owns the actual free-look touch slot, continuous timer, contact sidecar
    formulas, touch sample readout, and AI/manual owner handoff preservation.
  - AI aim enters here only as free-look `viewDeltaNorm` deltas.
  - Owns `setAiAimCoexistWithManualView()`: coexist mode lets AI deltas and
    manual free-look/anchored-look run as separate Android fingers. The AI
    finger uses fixed `POINTER_ID_AI_AIM`; exclusive mode restores manual mouse
    suppression and AiAim ownership of the normal free-look slot until release.
  - In coexist mode, `setAiAimTouchActive(true, sessionId)` creates the fixed AI
    relay finger immediately. `setAiAimTouchActive(false, sessionId)` stops
    accepting AI deltas and sends final AI `UP` immediately. Do not leave the
    physical AI contact down after trigger release; manual free-look must return
    to a single-finger game-side gesture.
  - Coexist boundary re-grab may internally send AI `UP -> DOWN`, matching the
    free-look rectangle behavior while the trigger/session is active.
  - Owns AI view-delta session gating. `postAiViewControlDelta(..., sessionId)`
    consumes deltas only after `setAiAimTouchActive(true, sessionId)` has armed
    the same session; it must drop queued deltas after release or a newer
    session instead of implicitly pressing or moving a released AI cycle.
    Stale/no-target while the trigger is held is not a release edge. A false
    `setAiAimTouchActive()` call with `sessionId == 0` is a teardown cleanup and
    must release any lingering AI contact regardless of the prior session id.
  - Owns reliable independent-AI release bookkeeping. If an AI UP/CANCEL cannot
    be queued, it keeps local touch state so cleanup can retry rather than
    forgetting a pointer that Android UHID may still hold.
  - Owns full reset cleanup through `releaseAllTouchesForReset()`. Call this
    before `Controller::updateScript()` replaces the converter and before
    `Controller` destruction; do not delete an active converter while manual
    free-look, coexist AI touch, timers, cursor grab, or sidecar handoff state
    may still be live.
  - Exports `AiAimTouchConfig::sidecar.handoffPending` only while the latent
    free-look handoff is still inside its expiry window. Expired handoff state
    must read as false to AI diagnostics and touch-driver snapshots.

- `VideoForm`
  - Owns projection bridge work: panel value handoff, trigger forwarding,
    overlay rendering, diagnostic log formatting, and calibration command
    posting.
  - Owns mouse trigger-group latch semantics. In `mouse:left+right` mode it
    records which left/right button pressed first, prevents the second button
    from stealing AI aim ownership, and releases AI aim only when the whole
    group is up.
  - Creates `AiControlThread`, owns UI-side snapshots for the AI control loop,
    and receives display-ready overlay state only.
  - When projection/UI release clears the AI trigger or device latch, it must
    call `AiAimControlLoop::disarm()` so `aimHeld` and the downstream session
    id are cleared together.
  - On direct projection-window close, commits and emits the AI panel config
    before hiding the panel or disconnecting the device.
  - Delegates floating-panel widgets/state to `AiControlPanel`.
  - Delegates AI-control probe JSON execution and reverse-replay records to
    `AiControlProbeRunner`.
  - Script input event handlers only build value snapshots, handle UI-only
    projection/AI-trigger decisions, and queue gameplay input to
    `DeviceInputForwarder`; they must not run keymap/free-look/touch control
    logic on the UI thread.
  - Must not accumulate AI math, target heuristics, filter code, PID state,
    panel widget members, priority-list UI, probe JSON parsing, or replay
    command storage.

- `DeviceInputForwarder`
  - Runs on `ScriptInputThread` and owns PC script input dispatch from
    `VideoForm` to `Device`.
  - Forwards raw-relative mouse deltas one packet at a time. It must not change
    units, sensitivity, keymap semantics, free-look formulas, PID, or Android
    touch ownership.

- `AiControlPanel`
  - Owns the standalone floating AI settings window, local editor state, model
    picker, PID/filter controls, priority-list UI, status text, geometry, and
    drag handling.
  - Owns the `共存自由视角` checkbox state and emits it as config only.
  - Emits config/calibration/trigger intent only; it must not own AI math,
    calibration sequencing, touch posting, or probe JSON execution.

- `AiControlProbeRunner`
  - Owns AI-control probe JSON parsing, step scheduling, JSONL output, snapshot
    writing, keymap activation for probes, and reverse-replay command storage.
  - May use `VideoForm` as a projection bridge, but new probe step semantics
    should stay here.

- `AiControlSettings`
  - Owns defaults and constants shared by UI/runtime/config.
  - UI and config should read these values instead of duplicating literals.

## Filter Slot

Filter changes enter through `AiControlRuntime` and surface observability fields
through `AiControlDryRunState` plus `ai_control_live.log`.

Expected inputs:

- raw selected-target measurement: `errorPx`
- detection metadata: class, confidence, size, lock age, predicted/lost state
- timing: `frameAcceptedNs`, `inferenceDoneNs`, measured control tick `dt`

Expected outputs:

- `observedErrorPx`
- `filteredErrorPx`
- `estimatedErrorVelocityPxS`
- `estimatedErrorAccelPxS2`
- selected-target observation diagnostics: `obsJ`, `obsA`, `obsD`
- alpha-beta diagnostics: `abRes`, `abA`, `abB`
- tuning diagnostics: `fObs`, `fLead`, `fLost`, `fRaw`
- raw-observation live logs suppress inactive alpha-beta/lead fields; probe JSON
  keeps them for compatibility.
- raw detection diagnostics include `hold` / `holdAge` for held raw boxes.
- explicit diagnostics needed to tune or reject bad measurements

Do not compensate a weak filter by changing `AiTargetSelector` retarget policy
or `AiAimTouchDriver` output behavior first.
