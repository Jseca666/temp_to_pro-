# Multi-Agent Automation Workflow

This document captures the reusable high-efficiency workflow validated during
the control-resolution audit. Use it when the user explicitly asks for
multi-agent review, expert review, full architecture audit, dump/log root-cause
triage, or "all places" static risk cleanup.

The workflow is optimized for this repository's risk profile: control semantics
are fragile, evidence often spans Qt desktop, Android server, AI runtime, and
probe tooling, and final judgement needs a stronger reviewer than most
read-only search work.

This overlay is for Large and P0 tasks, or for explicit multi-agent requests.
Do not use it for Small tasks, and usually do not use it for Medium tasks
unless the execution DRI decides the evidence spans multiple ownership
boundaries.

## Model Policy

Use this model policy when model selection is available. The role gates,
schemas, endpoint matrix, and PASS/FAIL review rules still apply when the
current environment cannot select these exact models.

- Program Orchestrator model: GPT-5.5 xhigh.
  - Owns task split, search keywords, review template, priority decisions,
    merge policy, and final handoff quality.
  - This role coordinates execution; it does not replace Root-Cause Commander
    for first-bad-node reasoning in bug triage.
- Root-Cause Commander model: GPT-5.5 xhigh when the task is a bug, crash,
  freeze,
  dump/log triage, or first-bad-node investigation.
  - Owns the hypothesis tree and first-bad-node judgement.
  - This role may not delegate final P0/P1 technical judgement.
- Final Reviewer: GPT-5.5 xhigh.
  - Performs an independent reverse check after merge.
  - Must return PASS/FAIL and list missing items.
- Specialist auditors/workers: GPT-5.4 xhigh by default.
  - They work inside assigned boundaries only.
  - They report facts, units, file locations, and candidate risk; they do not
    rewrite the plan or make final priority decisions.
- If model selection is unavailable, keep the role gates anyway and record that
  the current default model was used.

## Relationship To Project Roles

`REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md` remains the source of truth for
project roles, required gates, review checklist, and control red lines. This
document is an execution overlay for larger tasks. It does not replace the base
roles:

- Product Liaison still owns user intent, scope, forbidden changes, and
  acceptance signal.
- Program Orchestrator still owns sequencing and final handoff completeness.
- Root-Cause Commander still owns first-bad-node reasoning for bugs.
- Realtime Control Steward still owns veto power over control-semantics drift.
- Version & Rollback, Build & Runtime, and Log Governance Stewards still own
  their normal gates.

The multi-agent workflow only changes how evidence is collected and reviewed:
GPT-5.5 coordinates and performs final judgement; GPT-5.4 specialists collect
bounded evidence.

## When To Use

If the user reports a symptom but does not prescribe a solution, first consult
the `Phenomenon Routing Matrix` in
`REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md`. Use that matrix to decide whether
this overlay is needed, which roles to assign, which evidence is mandatory, and
whether code must stay frozen.

Use this workflow for:

- Cross-module architecture audits.
- Control semantics, keymap, PID, AI aim, touch protocol, or Android mapping
  risk reviews.
- High-frequency crash/freeze root-cause triage with logs and dumps.
- Static "find every place" tasks where missing one path could change user
  hand feel or hide a production failure.
- Large or P0 tasks selected by the Task Tier Selector in
  `REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md`.

Specialists must not jump from a reported symptom directly to a repair plan.
They first satisfy the matrix evidence gate and report evidence, uncertainty,
and affected ownership boundaries.

Do not use this workflow for:

- Small single-file fixes.
- Mechanical formatting or typo changes.
- Tasks where the user asked for a quick direct answer.
- Work that does not benefit from parallel independent evidence gathering.
- Normal Medium tasks where one execution DRI plus one domain specialist is
  enough.

## Workflow Selection

- Small or quick answer / single-file inspection:
  Use normal roles only. Do not spawn specialists unless the user explicitly
  asks for multi-agent work.
- Medium or narrow implementation:
  Program Orchestrator, Product Liaison, Version & Rollback Steward, Realtime
  Control Steward, and the one relevant specialist role are usually enough.
- Large static audit, "all places" cleanup, or cross-module risk review:
  Use this multi-agent workflow with GPT-5.5 orchestration and final review.
- P0 crash/freeze root-cause with logs or dumps:
  Use Root-Cause Commander plus this workflow if the evidence spans multiple
  subsystems. Specialist outputs must identify first-bad-node candidates, not
  fix plans.
- Crash, freeze, dump, and log tasks:
  Root-Cause Commander must identify the first-bad-node target before any
  specialist proposes implementation work.
- Post-audit implementation:
  Do not carry over audit-only workers automatically. Create a new execution
  plan with separate implementation ownership, rollback path, and tests.

## Pre-Review Endpoint Matrix

Before specialist dispatch on Large/P0 tasks, the execution DRI or Final
Reviewer must define the endpoint matrix. Specialists map their evidence to
this matrix; Final Reviewer checks the same matrix at closeout.

| Endpoint | Must prove | Evidence source | Owner |
| --- | --- | --- | --- |
| `<endpoint>` | `<what must be true or excluded>` | `<file/log/dump/probe/runtime source>` | `<specialist role>` |

Matrix size follows the base task tier rules:

- Small: no endpoint matrix.
- Medium: only the touched module's 3-5 endpoints when the DRI needs one.
- Large/P0: complete endpoint matrix.

For P0 freeze, stale image, crash/dump, or long-run degradation, the matrix
must cover Android capture/encoder, ADB/video socket, desktop receive/demux,
decoder/GPU, AI ingest, AI worker, AI control, manual/control, UI render, and
log/probe pressure.

## Standard Phases

1. Intake and freeze line
   - Product Liaison restates the user goal, forbidden changes, and acceptance
     signal.
   - Realtime Control Steward confirms the complete red-line list from
     `REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md`. Do not copy a shortened red
     line list into this overlay.
   - Version & Rollback, Build & Runtime, Log Governance, and Observability
     gates remain mandatory whenever the base workflow requires them.

2. Orchestrator dispatch
   - Execution DRI or Final Reviewer defines the pre-review endpoint matrix.
   - GPT-5.5 Program Orchestrator defines specialist scopes, shared search
     keywords, output schema, and "do not decide" boundaries for Large audits.
   - For bug/root-cause tasks, GPT-5.5 Root-Cause Commander owns the hypothesis
     tree, first-bad-node target, and next diagnostic experiment.
   - Each specialist receives a narrow ownership area and must work read-only
     unless the task is explicitly implementation work.

3. Specialist evidence collection
   - GPT-5.4 specialists inspect only their assigned modules.
   - Required output uses the Specialist Evidence Schema below.
   - Evidence must map facts to endpoint-matrix rows and state which
     first-bad-node candidates are supported or excluded.

4. GPT-5.5 merge
   - Orchestrator merges duplicate findings, assigns P0/P1/P2 only after
     cross-checking against the data flow, and updates the handoff document.
   - Any "candidate" finding must either become a documented risk item or be
     explicitly excluded with a reason.

5. GPT-5.5 final review gate
   - Final Reviewer performs a reverse check from the same endpoint matrix and
     required unit families.
   - If reviewer returns FAIL, Orchestrator fixes only the documented gaps and
     sends it back for review.
   - The work is not complete until the reviewer returns PASS.

6. Verification and closeout
   - Run static coverage checks and project-specific guards.
   - Final handoff states what changed, what did not change, tests/checks run,
     remaining risk, and whether the final reviewer passed.

## Specialist Templates

Desktop Control Auditor:

- Scope: `VideoForm`, `ManualControlPlane`, `Device`, `Controller`,
  `InputConvertNormal`, `InputConvertGame`, `ControlSemanticsContext`, and
  legacy `fromLegacy()` overloads.
- Must identify units for `controlFrameSize`, `hostInputSize`,
  `gestureBasisSize`, `sensitivityBasisSize`, `frameSize`, and `showSize`.

Keymap / Free-Look Auditor:

- Scope: keymap parser/editor, canonical gameplay keymap, free-look,
  anchored-look, small-eyes, steer, and sensitivity fallback paths.
- Must not mark legacy `speedRatioX/Y = 0.25` or `autoSensitivity` as bugs.

AI Control Auditor:

- Scope: AI coordinate bridge, control runtime, aim touch driver, calibration
  pulse, aim loop, tracker, and detection types.
- Must track `errorPx`, `filteredErrorPx`, `observedErrorPx`,
  `trackVelocityPxS`, `deadzonePx`, `calibB`, and `responseColX/Y`.

Probe / Replay Auditor:

- Scope: AI probe runner, probe JSON/JSONL fields, replay commands, calibration
  probe outputs, and checked-in probe fixtures.
- Must distinguish portable normalized fields from session-local px fields.

Android Mapping Auditor:

- Scope: Android `Position`, `PositionMapper`, `Controller`, capture classes,
  video header, UHID mapping, and touch/scroll injection.
- Must identify `clientVideoSize`, `videoSize`, `inputSize`, `deviceSize`,
  `touchscreenSize`, and transform boundaries.

## Specialist Evidence Schema

Large/P0 specialist reports must use this shape. The point is not longer
reports; it is mergeable evidence that narrows or excludes first-bad-node
candidates.

```yaml
specialist_report:
  task:
  role:
  assigned_scope:
  files_or_logs_checked:
    - path:
      reason:
  question_answered:
  evidence:
    - id:
      source: file/log/dump/runtime/probe
      location:
      thread_or_process:
      symbol_or_event:
      unit_or_contract:
      observed_fact:
      supports_first_bad_node:
      excludes_first_bad_node:
      affected_endpoint:
      user_visible_effect:
      red_line_impact: none / possible / touched
      confidence: high / medium / low
  first_bad_node_vote:
    candidate:
    confidence:
    why_not_other_candidates:
  missing_evidence:
    -
  next_minimal_experiment:
    goal:
    change_type: none / safe diagnostic / diagnostic experiment / behavior-changing
    gated_default_off: true/false
    rollback_path:
    red_line_clean: true/false
  doc_disposition:
    promote:
    link:
    archive_in_place:
    delete:
```

## Final Reviewer Checklist

The reviewer must reverse-check output endpoints, not only keyword hits:

- Desktop `ControlMsg` plain touch, rich touch sample, scroll, and key paths.
- AI `postAiTouchEvent`, `postAiViewControlDelta`, activation/release, and
  calibration pulse paths.
- Probe direct touch, raw-relative, view-control, reverse replay, and snapshot
  output.
- Android `PositionMapper.map()`, `mapPrecise()`, scroll mapping, UHID mapping,
  and video/event transform boundaries.
- Group-control fanout and any compiled-but-unused legacy forwarder paths.

For resolution/control-space audits, the final answer must explicitly say
whether the document can answer the target change for:

- manual click
- free-look
- keymap touch
- AI aim
- calibration
- probe replay
- Android mapping
- group control

## Final Reviewer PASS/FAIL Schema

Final Reviewer should provide a checklist before specialist dispatch when
possible, then use the same endpoint matrix for closeout. FAIL must list
blockers; PASS means the endpoint matrix, red lines, diagnostic safety, and
documentation boundaries are all adequately covered for the task tier.

```yaml
final_review:
  result: PASS / FAIL
  task_tier:
  execution_dri:
  endpoint_matrix_checked:
    - endpoint:
      required_evidence:
      present: true/false
      verdict:
  red_line_check:
    pid_formula_changed:
    free_look_sensitivity_changed:
    keymap_schema_changed:
    target_selection_changed:
    touch_lifecycle_changed:
    coordinate_basis_changed:
    manual_control_semantics_changed:
  first_bad_node:
    declared:
    evidence_sufficient: true/false
    remaining_ambiguity:
  diagnostic_experiments:
    reversible:
    gated:
    default_off:
    hot_path_safe:
  validation:
    commands_or_logs:
    missing:
  documentation:
    source_of_truth_polluted: true/false
    task_evidence_kept_task_specific: true/false
    updates_needed:
  blockers:
    -
  final_notes:
```

## Documentation Rules

- Keep the canonical audit or handoff in `QtScrcpy/docs/`.
- Specialist output is evidence only. It does not become project policy until
  Program Orchestrator classifies it through the `Workflow Evolution Loop` in
  `REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md`.
- GPT-5.5 merge must state which findings are promoted to canonical docs,
  which remain task-specific, and which are deleted as dated or duplicate.
- Final Reviewer must reject workflow pollution: model policy in task evidence,
  temporary device state in `AGENTS.md`, thread-local owners in global docs, or
  shortened red-line lists that weaken the source-of-truth document.
- If the workflow changes how AI control is tested, update
  `aicontrol/AI_CONTROL_TEST_GUIDE.md` in the same round.
- If control chain ownership or touch output semantics change, update
  `aicontrol/AI_CONTROL_CHAIN_MODEL.md` in the same round.
- Update `AGENTS.md` when the best-known workflow changes.
- Logs and probes remain diagnostics only and must not enter hot paths or
  change control behavior.

## Closeout Format

Final response should include:

- Document or files updated.
- Specialist roles used and model policy followed.
- Evolution disposition: promoted, linked, archive-in-place, or deleted.
- First final-review result if it failed, and second result if fixed.
- Validation commands run.
- Explicit note that control behavior was not changed, if the task was an
  audit-only workflow.
