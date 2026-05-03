# Realtime YOLO Scheduling Architecture Roles

This document defines the internal review roles for realtime YOLO recognition
and control work in this repository. The roles are a task-governance system:
they assign ownership, veto boundaries, and proof requirements. They do not
change control behavior by themselves.

## Core Principle

AI/control realtime behavior has priority. UI projection, overlay drawing, and
logging must stay lower priority. Architecture, scheduling, video, GPU, and UI
changes must not change free-look sensitivity, AI PID formulas, keymap schema,
touch lifecycle semantics, or script behavior.

## Role Structure

```text
P0 Command & Safety
  |-- Program Orchestrator
  |-- Product Liaison
  |-- Root-Cause Commander
  |-- Realtime Control Steward
  |-- Version & Rollback Steward
  `-- Build & Runtime Environment Steward

Realtime Architecture
  |-- Flow-Control & Scheduler Architect
  |-- Resource Budget Governor
  |-- Device / ADB / Server Transport Architect
  |-- Video / Frame-Lifetime Architect
  `-- GPU Runtime & TensorRT Architect

Control & AI Domain
  |-- AI Recognition & Tracking Architect
  |-- AI Control Runtime Architect
  `-- Manual Control Plane Architect

Integration & Proof
  |-- UI / Overlay / Config Isolation Architect
  |-- Log Governance Steward
  |-- Lifecycle & Recovery Architect
  `-- Observability & Regression Architect

External Final Acceptance
  `-- User Manual Feel Acceptance
```

## Command And Safety Roles

- Program Orchestrator:
  Owns total task coordination. This role selects the active roles for the
  current task, sequences investigation versus implementation, tracks the
  execution DRI's freeze/resume decision, verifies that backup/runtime/proof
  gates are assigned, and keeps the final handoff complete. It is the
  execution DRI for large audits and source-of-truth workflow cleanup unless a
  more specific DRI is selected by the task tier. It does not directly own
  code, does not override Product Liaison's user boundary, cannot override
  Realtime Control Steward red lines, and does not co-own P0 next-experiment
  decisions with Root-Cause Commander.

- Product Liaison:
  Owns the user-facing problem statement. Converts user symptoms such as
  "sticky free-look", "AI aim feels delayed", "stop/start does not recover",
  and "client restart recovers" into engineering tasks with explicit goals,
  forbidden changes, and acceptance criteria. This is the single intake role
  for user requests and interruptions: it must restate the active boundary
  before technical roles investigate or implement, and it must translate
  technical findings back to the user without hiding scope drift.

- Root-Cause Commander:
  Owns P0 bug reasoning. Builds the fault timeline, maintains the hypothesis
  tree, assigns focused investigations to the specialist roles, and decides
  the current "first bad node". For P0 freeze, stale image, crash, dump, and
  long-run degradation tasks, this role is the execution DRI: it owns
  freeze/resume, the next diagnostic experiment, and first-bad-node sufficiency
  before repair planning opens. This role can freeze repair and behavior
  changes until the evidence is strong enough.

- Realtime Control Steward:
  Owns the control-semantics veto. This role blocks any change that can alter
  free-look gain, `speedRatioX/Y`, `autoSensitivity`, `sensitivity` parsing,
  AI PID formulas, target-selection semantics, keymap JSON semantics,
  `InputConvertGame` behavior, touch DOWN/MOVE/UP/CANCEL ordering, or script
  behavior unless the user explicitly requested that exact control change.

- Version & Rollback Steward:
  Owns backup and rollback readiness. Before implementation work, preserve the
  current HEAD, dirty diff, untracked relevant files, config, keymap, logs, and
  restore notes. Keep runtime DLLs, model payloads, live logs, and temporary
  probe output out of Git unless the user explicitly requests otherwise.

- Build & Runtime Environment Steward:
  Owns "what is actually running". Before manual testing or regression claims,
  confirm the running `QtScrcpy.exe`, embedded server artifact, startup script,
  AI profile, model path, ONNX/TensorRT/CUDA/D3D runtime payloads, keymap, and
  `userdata.ini` source are the intended versions. This role prevents stale
  processes, stale server artifacts, old keymaps, or mismatched runtime DLLs
  from being mistaken for new code behavior.

## Realtime Architecture Roles

- Flow-Control & Scheduler Architect:
  Owns high-frequency scheduling boundaries: thread ownership, Qt queued
  events, mailboxes, bounded queues, stale-generation drops, backpressure, and
  hot-path blocking. This role must prove that slow UI, overlay, logs, or AI
  consumers cannot grow unbounded work or block video/control producers.

- Resource Budget Governor:
  Owns budget limits for memory, frame caches, video surfaces, D3D/CUDA
  resources, queue depth, thread counts, and CPU/GPU work. This role tracks
  resource growth as a first-class failure mode instead of treating it as a
  side effect of "real-time load".

- Device / ADB / Server Transport Architect:
  Owns Android server startup, adb tunnels, video sockets, control sockets,
  dual-stream logical channels, server arguments, and stream role ownership.
  This role does not change control-socket semantics or touch payload meaning.

- Video / Frame-Lifetime Architect:
  Owns demux, decode, D3D frame dispatch, `VideoFrameLease`, observer fanout,
  and frame lifetime. This role prevents recycled decoder buffers, stale frame
  references, or hidden-stream frame retention from surviving stop/start cycles.

- GPU Runtime & TensorRT Architect:
  Owns D3D/CUDA interop, ONNX Runtime provider selection, TensorRT execution,
  prepared full-frame and center-pass resources, GPU synchronization, and
  provider fallback diagnostics. This role may optimize runtime scheduling but
  cannot change PID or control units.

## Control And AI Domain Roles

- AI Recognition & Tracking Architect:
  Owns YOLO preprocessing, full pass, center pass, postprocess, raw
  detections, tracker output, and AI-stream coordinate restoration before the
  control-space handoff. Raw AI-stream coordinates must not enter control
  runtime, target selection, PID, or touch output.

- AI Control Runtime Architect:
  Owns trigger state, target lock, target continuity, AI control runtime state,
  PID state scheduling, AI touch session lifecycle, and handoff to the existing
  touch driver. This role must not change PID formulas, gains, output units, or
  target-selection semantics unless explicitly requested.

- Manual Control Plane Architect:
  Owns raw input, custom mode, free-look input dispatch, keymap/script input,
  cursor capture state, and manual-control lifecycle. This role must not change
  free-look sensitivity, `speedRatioX/Y`, `autoSensitivity`, keymap schema, or
  mouse-delta semantics unless explicitly requested.

## Integration And Proof Roles

- UI / Overlay / Config Isolation Architect:
  Owns projection UI, AI overlay drawing, floating-panel controls, config
  persistence, and log/overlay switches. UI, overlay, and config paths are
  lower-priority consumers and must not feed high-frequency work back into
  AI/control/video hot paths.

- Log Governance Steward:
  Owns log taxonomy, tuning-mode gates, AI-box-log versus system-log
  separation, file destinations, retention expectations, aggregation policy,
  and high-frequency log cost. This role must keep logs as diagnostics only:
  log switches must not alter control behavior, detection behavior, PID state,
  keymap semantics, or overlay visibility except where an explicit overlay/log
  switch is documented to skip drawing work. High-frequency paths must use
  disabled-by-default, aggregate, sampled, or latest-state logging; they must
  not add synchronous file writes or one queued log event per mouse tick,
  AI tick, recognition result, or repaint.

- Lifecycle & Recovery Architect:
  Owns deterministic cleanup for explicit lifecycle events: stop service,
  start service, device disconnect, stream disconnect, custom exit, projection
  window close, and application exit. This role does not add complex hot-path
  protection, automatic tuning, or automatic control-finger destroy/recreate
  behavior. It only resets known ownership boundaries at known lifecycle
  events.

- Observability & Regression Architect:
  Owns low-overhead probes, A/B comparisons, replay checks, first-bad-node
  evidence, and regression acceptance. This role consumes the logging surfaces
  governed by Log Governance Steward, but does not bypass log gates to get
  more evidence.

## Explicit Non-Roles

- Do not add a standalone Failsafe / Watchdog role. The project already has
  risk from overlapping protective logic. Recovery work must stay deterministic
  and lifecycle-event based.
- Do not add an internal Human Control Experience Owner. Final hand-feel
  acceptance belongs to the user.

## Task Tier Selector

Pick the task tier before selecting active roles. The role vocabulary above is
kept as the full risk map, but only the roles required by the tier should be
active for a task.

| Tier | Use when | Minimum active roles and gates |
| --- | --- | --- |
| Small | Single-file docs, typo, runbook, or clearly non-hot-path work. | One execution DRI, red-line self-check, targeted validation or explicit reason not run. Do not use the multi-agent overlay or endpoint matrix. |
| Medium | One module or narrow implementation, possibly touching UI/log/probe/AI/control-adjacent paths with clear scope. | Execution DRI, Product/Scope boundary, Runtime & Rollback check, Realtime Control Steward if control-adjacent, one domain specialist, targeted validation. Endpoint matrix is limited to the touched module's 3-5 endpoints when useful. |
| Large | Cross-module architecture audit, all-places cleanup, control-space/resolution review, probe/schema ownership work, or explicit expert review. | Program Orchestrator is execution DRI. Use pre-review endpoint matrix, structured specialist evidence, merge disposition, and Final Reviewer PASS/FAIL through the multi-agent overlay. |
| P0 | Freeze, stale image, crash/dump, projection stall, manual/AI long-run degradation, stop/start non-recovery, or resource/scheduling degradation. | Root-Cause Commander is execution DRI. Freeze repair and behavior changes, allow diagnostics only under this document's diagnostic policy, require First-Bad-Node Packet, use full endpoint matrix, and require Final Reviewer PASS/FAIL when the multi-agent overlay is active. |

Endpoint matrix scope follows the tier: Small uses none; Medium lists only the
touched module's 3-5 endpoints; Large/P0 uses a complete matrix. For P0
freeze/stale-image work, the matrix must cover Android capture/encoder,
ADB/video socket, desktop receive/demux, decoder/GPU, AI ingest, AI worker, AI
control, manual/control, UI render, and log/probe pressure.

## Execution DRI Rule

Every task has exactly one execution DRI. The execution DRI owns:

- freeze/resume decisions
- the next experiment or implementation target
- P0 first-bad-node sufficiency
- final handoff completeness

Other roles may veto, review, or provide evidence, but they do not co-own
execution progress.

| Task type | Execution DRI | Required veto / review |
| --- | --- | --- |
| P0 freeze, stale image, crash, dump, or long-run degradation | Root-Cause Commander | Realtime Control Steward veto for control semantics; Final Reviewer for Large/P0 overlay closeout |
| Cross-module architecture audit or all-places static cleanup | Program Orchestrator | Realtime Control Steward when control-adjacent; Final Reviewer for overlay closeout |
| Runtime, startup, server artifact, or tunnel failure | Build & Runtime Environment Steward | Product Liaison for user scope; Lifecycle/Transport specialists as needed |
| Narrow AI/control/manual implementation | Assigned domain owner | Realtime Control Steward for semantic drift; Program Orchestrator or reviewer as needed |
| Docs-only source-of-truth cleanup | Program Orchestrator | Relevant document owner; workflow pollution check |

In P0 tasks, Program Orchestrator still organizes roles, tracks gate closure,
and keeps the handoff complete, but Root-Cause Commander alone decides whether
the next diagnostic experiment is allowed and whether first-bad-node evidence is
sufficient to open repair planning.

## Freeze And Diagnostic Policy

When a matrix row says `freeze`, it freezes repair planning and
behavior-changing implementation. It does not freeze diagnostics that satisfy
the rules below. Diagnostics must remain red-line-clean: they must not change
PID, free-look sensitivity, keymap semantics, target selection, touch lifecycle,
or AI/control coordinate semantics.

- `safe diagnostic`: logs, counters, heartbeat/no-byte probes,
  dump-friendly markers, and latest-state diagnostic snapshots. These must be
  gated, default-off or tuning-mode only, reversible, hot-path-safe, and
  approved by the execution DRI or the relevant observability/log owner.
- `diagnostic experiment`: any diagnostic A/B that changes queue behavior,
  scheduling, drop policy, stream behavior, resource lifetime, or other runtime
  execution shape. Even when diagnostic-only, it requires explicit execution DRI
  approval, a rollback path, and Realtime Control Steward review if
  control-adjacent paths are touched.

## Required Workflow For Each Task

1. Select the task tier and name exactly one execution DRI. Record active
   roles, freeze/resume state, backup requirement, and proof requirement.
2. Product Liaison states the current user goal, forbidden changes, allowed
   files or modules, and acceptance signal.
3. Version & Rollback Steward records backup status and rollback path before
   implementation work.
4. Build & Runtime Environment Steward records the expected runtime executable,
   server, profile, model, keymap, and config source before testing claims.
5. For P0 tasks, Root-Cause Commander owns the hypothesis tree,
   first-bad-node target, and next diagnostic experiment. For non-P0 tasks, the
   selected execution DRI assigns the minimum required specialist roles and
   records the current hypothesis or implementation target.
6. Realtime Control Steward reviews the red-line list before edits and reviews
   the final diff for semantic drift.
7. Specialist roles work only inside their ownership boundaries.
8. Log Governance Steward verifies new diagnostics are gated, aggregated, and
   separated by log category before they are used in testing.
9. Observability & Regression Architect verifies the evidence needed for the
   task, preferably with gated probes and replay comparisons.
10. Execution DRI checks that assigned roles closed their gates and that the
    handoff explains what changed, what did not change, and what evidence
    remains. Program Orchestrator still checks workflow closeout for Large/P0
    overlay work.
11. The user performs final manual hand-feel acceptance when the task affects
   live control.

## Phenomenon Routing Matrix

Use this matrix when the user reports a symptom before naming a concrete
solution. It chooses the first coordinator, required specialists, minimum
evidence, and the gate that must be satisfied before implementation work. When
the matrix says `freeze code`, agents may collect evidence, inspect logs/dumps,
add safe diagnostics, or run execution-DRI-approved diagnostic experiments under
the Freeze And Diagnostic Policy, but must not write a repair plan or make
behavior-changing implementation changes until the listed gate is met. Every
closeout still goes through the Workflow Evolution Loop below.

| Phenomenon | Coordinator / Required Roles | Read / Evidence | Freeze / Repair Gate | Acceptance / Evolution |
| --- | --- | --- | --- | --- |
| `projection freeze / stutter / FPS drop` | Root-Cause Commander coordinates first-bad-node triage. Required: Build & Runtime Environment Steward, Flow-Control Architect, Video/Frame-Lifetime Architect, GPU Runtime Steward, Observability Engineer, Log Governance Steward. | Read `P0_REALTIME_YOLO_CONTROL_STALL_HANDOFF.md` and `DEFERRED_THREADING_RISKS.md`. Capture running exe/server/profile/model/keymap, video latency/probe rows, UI/AI recv stats, Android packet/write timing, decoder dequeue timing, AI status/control logs, dump stacks, and adb tunnel state. | Freeze code by default. Repair planning opens only after the first bad node is separated into Android capture/encoder, socket/tunnel transport, desktop receive/demux, decoder/GPU, AI worker, UI render, or log/probe overhead. | A/B single stream, dual stream, and AI-disabled dual stream must no longer freeze or show the same stall signature. Promote only stable evidence/commands; archive incident logs in place. |
| `AI stale image / AI aim delay` | Root-Cause Commander owns latency split. Required: AI Recognition Steward, AI Control Runtime Steward, GPU Runtime Steward, Observability Engineer, Realtime Control Steward. | Read `AI_CONTROL_CHAIN_MODEL.md`, `AI_CONTROL_TEST_GUIDE.md`, and the P0 handoff if long-run or freeze-adjacent. Capture input frame rate, frame age, inference/preprocess time, tracker/filter age, target epoch changes, touch output cadence, UI feedback age, and AI/control probe rows. | Allow read-only analysis and probes. Do not tune PID or touch gains until stale image, recognition lag, tracker/filter delay, touch-output delay, and UI feedback delay are distinguished. | Fresh AI frames must flow through recognition, control preview/output, and overlay with bounded age. Any live aim-feel change still needs user acceptance; task-specific latency evidence stays in the relevant handoff/probe doc. |
| `manual free-look sticky / drift / jumpy` | Product Liaison restates the feel problem; Realtime Control Steward has veto on semantics. Required: Manual Control Plane Steward, Build & Runtime Environment Steward, Observability Engineer, Root-Cause Commander if dumps/logs indicate a runtime stall. | Read keymap/touch docs, `AI_CONTROL_CHAIN_MODEL.md` when AI coexists, and current `ControlSemanticsContext` owners. Prove `speedRatioX/Y`, `autoSensitivity`, native-size basis, cursor capture, free-look touch lifecycle, and control socket semantics are unchanged unless explicitly requested. | Freeze control semantics by default. Repair planning opens only for a demonstrated non-red-line bug such as stale cursor capture state, broken touch lifecycle, wrong basis handoff, or runtime contention. | Automated checks can prove compatibility, but final live hand-feel acceptance belongs to the user. Stable lessons may be promoted; dated feel observations stay task-specific. |
| `stop-service -> start-service non-recovery` | Root-Cause Commander coordinates lifecycle root cause. Required: Lifecycle Steward, Build & Runtime Environment Steward, Device/ADB/Server Transport Steward, Video/Frame-Lifetime Architect, GPU Runtime Steward. | Read P0 handoff and startup runbook notes. Capture process list, active exe path, adb forward/reverse residue, Android server residue, server artifact timestamp, hidden AI device state, observer detach/shutdown order, GPU/ORT resource release, and UI disconnect logs. | Freeze code by default. Repair planning opens only after the leaked resource, missing signal, stale tunnel, server residue, or observer/device lifecycle boundary is identified. | Multiple stop/start cycles must recover tunnels, server process, UI video, hidden AI stream, observers, and GPU/ORT resources. Lifecycle rules may be promoted only if they are general, not incident-only. |
| `resolution/control-space drift` | Program Orchestrator routes the audit; Realtime Control Steward owns semantic gates. Required: Desktop Control Auditor, AI Control Runtime Steward, Android Mapping Auditor, Probe/Replay Auditor. | Read `CONTROL_RESOLUTION_BINDING_AUDIT.md`, `ControlSemanticsContext` call sites, keymap compatibility docs, and Android position mapping. Compare `frameSize`, `showSize`, `controlFrameSize`, native size, AI frame size, probe frame size, and normalized coordinates. | Audit-only by default. Do not change UI/control baseline, keymap schema, PID units, or Android touch mapping until a migration target and compatibility proof are explicit. | For `1280x856 -> 1920x1280`, document whether manual click, free-look, keymap touch, AI aim, calibration, probe replay, Android mapping, and group control are unchanged, scaled, offset, faster/slower, or dropped. Findings stay in the audit unless promoted as stable contract. |
| `keymap compatibility / sensitivity regression` | Realtime Control Steward coordinates; Product Liaison confirms user-facing feel scope. Required: Keymap/Free-look Auditor, Manual Control Plane Steward, Build & Runtime Environment Steward. | Read keymap docs and `QtScrcpy/keymap/sanjiaozhou.json`. Capture parser/editor behavior, `speedRatioX/Y`, `sensitivity`, `autoSensitivity`, native-size fallback, and `verify_keymap_compat.ps1` output. | Freeze semantics by default. Repair planning opens only with backward-compatible parser/editor evidence and proof the legacy schema is not rewritten into a different effective sensitivity. | `verify_keymap_compat.ps1` must pass. If free-look feel is affected, user acceptance is required. Compatibility rules belong in keymap/control docs, not incident handoffs. |
| `startup/server/tunnel failure` | Build & Runtime Environment Steward coordinates first. Required: Device/ADB/Server Transport Steward, Lifecycle Steward, Product Liaison. | Read `AGENTS.md` startup runbook. Capture adb serial selection, device refresh result, active exe path, server artifact path/timestamp, push/tunnel/server logs, adb forward/reverse entries, Android `com.genymobile.scrcpy.Server` residue, and UI log messages. | Freeze AI/control logic by default. Repair planning opens only after the failure is mapped to serial/device selection, stale exe, server artifact, adb tunnel, Android server process, or Qt startup state. | Stable startup wrapper must start the service and repeated stop/start must clean residue. Promote only general startup runbook changes; keep device-specific failures out of global docs. |
| `log/probe overhead regression` | Log Governance Steward coordinates. Required: Observability Engineer, Flow-Control Architect, UI/Overlay Steward, Build & Runtime Environment Steward when profiles differ. | Read `AI_CONTROL_TEST_GUIDE.md` and logging/probe owners. Capture enabled gates, output paths, queue/backpressure state, write frequency, sync file I/O hits, log row size/rate, probe sampling policy, and hot-path lock context. | Freeze hot-path logging changes until diagnostics are proved gated, aggregated/latest-state, bounded, and free of one-event-per-tick sync writes. | Logs off must be behaviorally no-op. Logs on may drop or aggregate diagnostics before slowing control/video paths. Stable logging policy can promote; raw captures stay task-specific. |

## First-Bad-Node Packet

P0 tasks must produce this packet before repair planning opens. If the packet
cannot be completed, the next action must be evidence collection, a safe
diagnostic, or an approved diagnostic experiment.

```text
Symptom:
Execution DRI:
First bad node candidate:
Evidence supporting:
Evidence excluding:
Still possible:
Next smallest diagnostic experiment:
Red lines touched: yes/no
Behavior changed: yes/no
Rollback path:
```

## Workflow Evolution Loop

After each substantial task, Program Orchestrator classifies any new knowledge
before updating documentation:

- `promote`: stable rule or command that belongs in exactly one source-of-truth
  document.
- `link`: useful detail that already has a source-of-truth document; link to it
  instead of copying it into `AGENTS.md`.
- `archive-in-place`: task-specific evidence that should stay inside the
  relevant handoff or audit document.
- `delete`: dated experiment, temporary device state, obsolete workaround, or
  repeated rule that should not be carried forward.

Each round should update at most one global source-of-truth document unless the
change explicitly crosses ownership boundaries. Task-specific handoffs and
audits may record evidence and conclusions, but they must not define global
agent roles, red lines, or workflow policy.

Final Reviewer must check for workflow pollution before closeout:

- duplicate role definitions outside this document
- model policy or specialist templates written into task evidence
- thread-local owner, temporary device state, or dated experiment copied into
  `AGENTS.md`
- shortened red-line lists that weaken this document

## Review Checklist

Every realtime architecture change must answer:

- Which thread produces this data, and which thread consumes it?
- Is the queue bounded, latest-only, or explicitly allowed to grow?
- What happens when the consumer is slower than the producer?
- Is any hot path using `Qt::BlockingQueuedConnection`, synchronous file I/O,
  blocking D3D/CUDA waits, or repeated Qt main-thread events?
- Can stop/start service, stream disconnect, custom exit, or app close leave
  this state alive?
- Does the diff touch control red-line fields or files?
- Which probe or log field proves this is not the first bad node?

## Control Red Lines And Diagnostic Guardrails

### Semantic Red Lines

Do not change these while doing scheduling, video, GPU, UI, config, logging, or
lifecycle work unless the user explicitly asks for that exact behavior change:

- Free-look sensitivity and mouse-delta semantics.
- `speedRatioX/Y`, `autoSensitivity`, `sensitivity` parsing semantics.
- `InputConvertGame` control algorithms.
- AI PID formulas, gains, units, and target-selection semantics.
- Keymap JSON schema and legacy round-trip behavior.
- Script touch behavior, owner identity, pointer id, and DOWN/MOVE/UP/CANCEL
  ordering.
- Coordinate-space handoff from AI stream to control space.

### Diagnostic Guardrails

Diagnostics may observe these systems, but must not become behavior changes.
New diagnostic surfaces should be gated, default-off or tuning-mode only,
bounded/latest-state when high-frequency, hot-path-safe, and reversible:

- logs and counters
- heartbeat and no-byte probes
- queue depth and stale/drop counters
- resource and lifetime snapshots
- dump-friendly markers
- replay/probe evidence fields

## References

- Current P0 long-run AI/free-look/projection stall handoff is tracked in
  `P0_REALTIME_YOLO_CONTROL_STALL_HANDOFF.md`.
- Deferred threading risks are tracked in `DEFERRED_THREADING_RISKS.md`.
- AI UI/config ownership is tracked in `../../aicontrol/AI_UI_OWNERSHIP.md`.
- AI control state and semantic boundaries are tracked in
  `../../aicontrol/AI_CONTROL_CHAIN_MODEL.md` and
  `../../aicontrol/AI_SYSTEM_BOUNDARIES.md`.
