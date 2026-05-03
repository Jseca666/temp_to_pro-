# Mobile Touch Workspace Notes

Read this file before making changes in this workspace. Keep it as a compact
entry index and runbook; detailed architecture, AI, keymap, probe, and handoff
rules live in the linked source-of-truth documents.

## Workflow Source Of Truth

- Workspace entry and handoff index: this `AGENTS.md`.
- Realtime YOLO/control roles, red lines, required task workflow, and review
  checklist:
  `QtScrcpy/docs/REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md`.
- Optional multi-agent execution overlay for explicit expert review, full audit,
  dump/log triage, or "all places" static cleanup:
  `QtScrcpy/docs/MULTI_AGENT_AUTOMATION_WORKFLOW.md`.
  It does not replace the realtime role source of truth.
- Task-specific evidence and handoff documents:
  `QtScrcpy/docs/P0_REALTIME_YOLO_CONTROL_STALL_HANDOFF.md`,
  `QtScrcpy/docs/CONTROL_RESOLUTION_BINDING_AUDIT.md`, and
  `QtScrcpy/docs/DEFERRED_THREADING_RISKS.md`.
  These record current findings and follow-up targets; they must not redefine
  global agent workflow rules.
- AI ownership and behavior contracts:
  `QtScrcpy/QtScrcpy/ai/README.md` and `aicontrol/*.md`.
- `AGENTS.txt` is only a legacy compatibility pointer. If it conflicts with
  this file, this file wins.

## Maintaining This File

- Treat `AGENTS.md` as a living handoff, not a scratchpad.
- Keep this file short. Add links to detailed docs instead of copying long
  explanations here.
- `AGENTS.md` only accepts stable entry information, source-of-truth links, and
  canonical runbook commands. Do not add dated experiments, device status,
  full task conclusions, or role matrices here.
- After a completed round, update this file only when the best-known build,
  validation, startup, probe, or top-level debugging workflow changed.
- Do not only append pitfalls. Remove stale traps, replace old workarounds, and
  correct commands when the stable path changes.
- If AI control testing, probe execution, or AI log collection changes, update
  `aicontrol/AI_CONTROL_TEST_GUIDE.md` in the same round.
- If AI control chain, state model, unit contract, tracker/filter/control
  ownership, or real-touch output semantics change, update
  `aicontrol/AI_CONTROL_CHAIN_MODEL.md` in the same round.
- If the AI floating panel, AI panel config sync, or AI probe JSON runner
  changes, update `aicontrol/AI_UI_OWNERSHIP.md` in the same round.

## Realtime YOLO Task Governance

- Realtime YOLO / AI-control architecture work must follow
  `QtScrcpy/docs/REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md` before code changes.
- Pick the task tier first (`Small`, `Medium`, `Large`, or `P0`) using
  `REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md`, then select active roles for
  that tier instead of loading every specialist by default.
- Every task has exactly one execution DRI. P0 freeze/stale/crash/dump tasks
  use Root-Cause Commander as execution DRI; Large audits use Program
  Orchestrator unless the source-of-truth document selects a more specific
  DRI.
- In P0 work, freeze repair and behavior changes; do not freeze reversible,
  gated diagnostics that follow the diagnostic policy. Diagnostic experiments
  that change scheduling, queues, drop policy, stream behavior, or resource
  lifetime need explicit execution-DRI approval and rollback notes.
- When the user explicitly asks for multi-agent review, expert review, full
  architecture audit, dump/log root-cause triage, or "all places" static risk
  cleanup, use `QtScrcpy/docs/MULTI_AGENT_AUTOMATION_WORKFLOW.md` as an
  execution overlay. Roles, red lines, and required gates still come from
  `REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md`.
- For symptom-driven tasks, check the `Phenomenon Routing Matrix` in
  `REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md` before selecting roles,
  collecting evidence, or allowing implementation work.
- Before investigating long-run AI aim/free-look drift, projection
  stutter/freeze, stale AI frames, stop/start non-recovery, hidden AI stream,
  or D3D/CUDA/ORT scheduling/resource issues, read
  `QtScrcpy/docs/P0_REALTIME_YOLO_CONTROL_STALL_HANDOFF.md`.
- `ControlSemanticsContext` is the canonical desktop control-semantic carrier.
  New control or AI handoff code should prefer it over ad-hoc
  `(frameSize, showSize)` pairs.
- Each realtime/control task must name active roles using the required workflow
  in `REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md`. Do not redefine role duties in
  task-specific audit or handoff documents.
- Scheduler, GPU, video, UI, transport, lifecycle, and observability work must
  not change free-look sensitivity, `speedRatioX/Y`, `autoSensitivity`, PID
  formulas, keymap schema, touch lifecycle semantics, or script behavior unless
  the user explicitly requests that exact control change.
- Logs are diagnostics only. High-frequency logging must be gated, aggregate,
  sampled, or latest-state; it must not change detection, target selection, PID,
  keymap parsing, touch output, or manual-control behavior.
- Do not add a standalone failsafe/watchdog layer. Recovery work is limited to
  deterministic cleanup for explicit lifecycle events.
- Final live hand-feel acceptance belongs to the user.

## Workspace Map

- `scrcpy/`: Android server-side touch UHID and control runtime.
  Core touch code lives under
  `scrcpy/server/src/main/java/com/genymobile/scrcpy/control/`.
- `QtScrcpy/`: desktop client, keymap runtime, probe harness, embedded server,
  and AI overlay/control integration.
- `QtScrcpy/QtScrcpy/ai/README.md`: AI module owner map and source-level
  module boundaries.
- `aicontrol/AI_SYSTEM_BOUNDARIES.md`: short AI owner map.
- `aicontrol/AI_CONTROL_CHAIN_MODEL.md`: AI control chain, state, units, and
  invariants.
- `aicontrol/AI_UI_OWNERSHIP.md`: AI floating panel, explicit `Save`
  persistence, panel sync, and probe UI ownership.
- `aicontrol/AI_CONTROL_TEST_GUIDE.md`: AI probe, JSON/JSONL, live-log, replay,
  calibration, and validation guide.
- `aicontrol/AI_CONTROL_PARAM_MODEL.md`: AI parameter reasoning and tuning
  history.
- `aicontrol/AI_RECOGNITION_PROFILES.md`: stable and backup AI recognition
  profiles.
- `LOCAL_RUNTIME_ASSETS.md`: what local DLLs, model payloads, logs, caches, and
  generated artifacts must stay out of Git.
- `figures/DIAGRAM_STYLE_GUIDE.md`: default format for future architecture
  diagrams; use the zoomable booklet style with Chinese module labels, Mermaid
  sources, SVG renders, and PNG previews.
- `QtScrcpy/docs/KeyMapDes.md` and `QtScrcpy/docs/KeyMapDes_zh.md`: keymap
  schema and behavior notes.

## Current Architecture Index

- UI/control stream remains the control semantic baseline. Mouse, keymap/script
  touches, control socket, projection display, and existing control/PID units
  use the UI/control frame size.
- AI vision stream is a hidden video-only device in dual-stream mode. It feeds
  `AiVisionObserver` and must not become a second control socket.
- `AiCoordinateBridge` is the legal handoff from AI-stream space to
  control-space geometry before state hub, target selection, PID, or touch
  output.
- GPU frame lifetime depends on `qsc::VideoFrameLease`. Do not remove that
  lease or pass bare recycled decoder buffers to async consumers.
- Stable AI startup/profile details live in
  `aicontrol/AI_RECOGNITION_PROFILES.md`; normal gameplay keymap compatibility
  lives in the keymap docs and `QtScrcpy/keymap/sanjiaozhou.json`.
- Resolution/control-space risks are tracked in
  `QtScrcpy/docs/CONTROL_RESOLUTION_BINDING_AUDIT.md`.
- Deferred high-frequency queue/threading risks are tracked in
  `QtScrcpy/docs/DEFERRED_THREADING_RISKS.md`.

## Files To Re-open First

For touch, keymap, or control work:

- `scrcpy/server/src/main/java/com/genymobile/scrcpy/control/Controller.java`
- `scrcpy/server/src/main/java/com/genymobile/scrcpy/control/TouchscreenUhid.java`
- `scrcpy/server/src/main/java/com/genymobile/scrcpy/control/HumanTouchModel.java`
- `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/inputconvertgame.cpp`
- `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/keymap/keymap.cpp`
- `QtScrcpy/QtScrcpy/QtScrcpyCore/src/device/controller/inputconvert/touchruntime.cpp`
- `QtScrcpy/QtScrcpy/ui/dialog.cpp`
- `QtScrcpy/QtScrcpy/ui/videoform.cpp`
- `QtScrcpy/docs/KeyMapDes.md`
- `scrcpy/doc/human-touch-model.md`

For AI/control architecture work, start from:

- `QtScrcpy/docs/REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md`
- `QtScrcpy/docs/P0_REALTIME_YOLO_CONTROL_STALL_HANDOFF.md`
- `QtScrcpy/QtScrcpy/ai/README.md`
- `aicontrol/AI_CONTROL_CHAIN_MODEL.md`
- `aicontrol/AI_UI_OWNERSHIP.md`
- `aicontrol/AI_CONTROL_TEST_GUIDE.md`

## Tooling And Build Commands

### QtScrcpy Build

Close the running workspace `QtScrcpy.exe` before rebuilding so the linker can
overwrite the executable.

Preferred local build when CMake is available:

```powershell
& 'C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe' `
  --build C:\Users\dzw\Desktop\shushu\mobile-touch\QtScrcpy\build `
  --target QtScrcpy `
  --config RelWithDebInfo `
  -j 6
```

MSBuild fallback:

```powershell
& 'C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\MSBuild\Current\Bin\MSBuild.exe' `
  .\QtScrcpy\build\QtScrcpy\QtScrcpy.sln `
  /m /p:Configuration=RelWithDebInfo /p:Platform=x64
```

Runtime executable:

- `QtScrcpy/output/x64/RelWithDebInfo/QtScrcpy.exe`

Keymap compatibility guard after control-plane work:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\QtScrcpy\ci\win\verify_keymap_compat.ps1
```

### scrcpy Server Build/Test

Run from the workspace root:

```powershell
cd C:\Users\dzw\Desktop\shushu\mobile-touch\scrcpy
.\gradlew.bat :server:testDebugUnitTest --tests com.genymobile.scrcpy.control.HumanTouchModelTest --tests com.genymobile.scrcpy.control.TouchscreenUhidTest --tests com.genymobile.scrcpy.control.ControlMessageReaderTest --tests com.genymobile.scrcpy.control.ControllerTest
.\gradlew.bat :server:assembleRelease
```

Server artifact paths:

- source: `scrcpy/server/build/outputs/apk/release/server-release-unsigned.apk`
- embedded target:
  `QtScrcpy/QtScrcpy/QtScrcpyCore/src/third_party/scrcpy-server`
- runtime target: `QtScrcpy/output/x64/RelWithDebInfo/scrcpy-server`

## Startup And Validation Runbook

Use the stable cleanup/startup wrapper for normal AI sessions:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\start_qtscrcpy_d3d11_zero_copy.ps1
```

Use the keymap-aware wrapper for normal gameplay/manual validation:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\start_qtscrcpy_with_script.ps1 -Script sanjiaozhou.json
```

Pass `-Serial <adb-serial>` only when more than one device is online or the
auto-selected device is wrong. Relative keymap names resolve under
`QtScrcpy/keymap`.

Use the profile runner only for explicit recognition A/B tests:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\start_qtscrcpy_ai_profile.ps1 -ListProfiles
powershell -NoProfile -ExecutionPolicy Bypass -File .\start_qtscrcpy_ai_profile.ps1 -Profile test-direct-nv12-plane -Script sanjiaozhou.json -Serial <adb-serial> -AutoStart
```

Use `start_qtscrcpy_plain.ps1` when you need the canonical executable without
forcing a one-shot boot script.

Direct script-start interface:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\start_qtscrcpy_with_script.ps1 `
  -Script <script-or-keymap>.json `
  -Serial <adb-serial>
```

AI control probe details live in `aicontrol/AI_CONTROL_TEST_GUIDE.md`. Legacy
script probe variables still exist for targeted keymap probes:

```powershell
$env:QTSCRCPY_SCRIPT_PROBE='rich_probe.json'
$env:QTSCRCPY_SCRIPT_PROBE_STEP='click_z'
```

Quick device checks:

```powershell
adb start-server
adb devices -l
adb -s <adb-serial> shell getevent -pl
adb -s <adb-serial> shell getevent -lt
```

Do not treat current device model, event node numbers, or one run's validation
results as global rules. Discover input devices dynamically when possible.

## Script And Keymap Notes

- Canonical normal gameplay keymap: `QtScrcpy/keymap/sanjiaozhou.json`.
- Keep `QtScrcpy/keymap` and runtime selectable keymaps pruned to intentional
  gameplay scripts unless the user asks to add another script.
- The current parser must stay backward-compatible with legacy
  `speedRatioX/Y`; `0.25` means effective sensitivity `4.0`, not
  `sensitivity: 0.25`.
- `mouseMoveMap.autoSensitivity` is manual free-look only. It should resolve
  against native device axes when available and must not be applied to AI PID
  output.
- Keymap editor changes must preserve the source sensitivity schema. A map
  loaded with `speedRatioX/Y` must save back with `speedRatioX/Y`.
- Detailed keymap semantics belong in `QtScrcpy/docs/KeyMapDes.md` and
  `QtScrcpy/docs/KeyMapDes_zh.md`.

## High-Signal Pitfalls

- Verify the running `QtScrcpy.exe`, embedded server artifact, keymap source,
  model/profile, and `userdata.ini` before claiming runtime behavior.
- Prefer the stable startup wrappers over force-killing only the desktop
  process. Force-kill can bypass Qt cleanup and leave adb/server/tunnel residue.
- If service start fails, check serial/device refresh, stale adb
  forward/reverse entries, and stale Android `com.genymobile.scrcpy.Server`
  before touching AI or control code.
- Do not restore high-rate synchronous file logging, one event per tick logs,
  or hot-path `Qt::BlockingQueuedConnection`.
- Do not hardcode `/dev/input/event*`; discover the virtual touchscreen.
- If server-side gesture-kind inference or sender presets change, include
  `ControllerTest` in the server test set.
- Keep projection/window geometry fixes out of control semantics unless the
  user explicitly asks for a control behavior change.

## Practical Validation Commands

Quick fallback log check:

```powershell
adb -s <adb-serial> logcat -d | findstr /i "Falling back to SDK touch injection after touchscreen UHID failure"
```

Batch probe helper:

```powershell
powershell -ExecutionPolicy Bypass -Command "& 'C:\Users\dzw\Desktop\shushu\mobile-touch\run_touch_probe_batch.ps1' `
  -Serial '<adb-serial>' `
  -Steps @('click_z','click_multi','mouse_move','omni_wheel') `
  -OutputDir 'C:\Users\dzw\Desktop\shushu\mobile-touch\validation_batch_smoke'"
```

## Pre-Task Checklist

1. Re-read this file and the relevant source-of-truth document.
2. Identify whether the task is Qt sender/runtime, Android server, AI/control,
   probe/validation, docs, or startup/runtime environment work.
3. Name active realtime roles when the task touches video, AI, control,
   scheduling, lifecycle, logging, or touch semantics.
4. Check the current dirty tree and do not revert unrelated user changes.
5. Confirm the expected runtime exe, server artifact, startup profile, model,
   keymap, and config source before manual validation.
6. For control/keymap work, run `verify_keymap_compat.ps1`.
7. For server changes, run the server unit tests and refresh embedded/runtime
   server artifacts.

## Post-Task Checklist

1. Run `git diff --check` on changed tracked docs/code.
2. Run targeted tests or explain why they were not run.
3. Report changed files, validation commands, remaining risks, and whether
   control behavior was intentionally changed.
4. Update the relevant source-of-truth docs when behavior, ownership, startup,
   logging, probe, or validation workflow changed.
5. Keep this file compact: prune obsolete pitfalls instead of appending another
   dated story.
