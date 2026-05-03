# P0 Realtime YOLO Control Stall Handoff

Task evidence banner: this file records task-specific evidence, risk, and
handoff context. It does not define global workflow policy. Promote workflow
changes only through the Workflow Evolution Loop in
`REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md`.

This handoff captures the current top-priority architecture bug: after running
high-frequency YOLO recognition, AI aim, and custom free-look together for a
while, AI aim feel and manual free-look feel degrade, projection can stutter or
freeze, and stop/start service may not restore the original feel. Do not treat
this as a sensitivity, PID, keymap, or touch-algorithm task.

## User-Visible Failure

- Long-running `L+R` AI aim plus custom coexisting free-look can gradually make
  AI aim and free-look feel sticky, delayed, or jumpy.
- Projection FPS can fall from about 120fps to about 60/50fps, and in worse
  cases the projection freezes.
- Direct physical tablet touch remains normal, so the Android touch stack and
  game itself are not the first suspect.
- Stop service -> start service inside the same PC client process may not
  restore the original feel.
- Restarting the full PC client process can restore behavior, which points at
  long-lived PC client state or resources.

## Current First-Bad-Node Hypothesis

The current strongest hypothesis is:

```text
AI vision output pipeline stalls or enters a bad scheduling/resource state.
AI control continues ticking, but it consumes stale overlay/image state.
UI projection feedback and manual/AI control feel then degrade together.
```

The first suspect is not the touch-control algorithm. The suspect boundary is
the production/consumption chain:

```text
Decoder GPU frame
  -> Device::enqueueGpuFrameForObservers()
  -> AiVisionObserver::onGpuFrame()
  -> AiVisionObserver::gpuIngestLoop()
  -> D3D/CUDA/ORT/TensorRT preprocess and inference
  -> AiRecognitionStateHub / AiControlRuntime
  -> UI overlay / projection feedback
```

## Evidence Snapshot

Use the live logs from `QtScrcpy/output/x64/RelWithDebInfo/` around
`2026-04-30 16:55:58`:

- `video_latency_live.log`:
  - At `16:55:58.382`, `ai-video` decode still reports about 121 frames,
    `skippedOffers=0`, queue metrics healthy.
  - At `16:55:58.401`, `ui-video` decode still reports about 121 frames,
    `skippedOffers=0`, queue metrics healthy.
  - This argues against "decoder simply cannot keep up" as the first bad node.
- `ai_status_live.log`:
  - Last normal AI status is around `16:55:58.554`, `seq=6465`,
    `1920x1280`, `parse raw+center`.
  - No fresh AI status follows until session close at about `16:56:08`.
- `ai_control_live.log`:
  - After the AI status stream stops, AI control emits repeated
    `event ai stale-image hold` on the same `seq=6465`.
  - This proves the AI control loop is alive but consuming stale AI vision
    state.
- `transport_probe_live.log`:
  - Free-look timer remains near 3ms during the bad window.
  - Control socket writes show no short writes and no socket error in the
    sampled lines.
  - D3D overlay upload/raster work exists when AI box logging/drawing is on,
    but this is currently a secondary suspect unless it precedes the AI vision
    stall in a fresh trace.
- Current process sample after prior tests showed high private memory
  (roughly 1.6GB to 1.8GB range), so resource retention remains a serious
  architecture suspect.

### 2026-05-02 UI Projection Freeze Snapshot

Incident evidence was archived under:

- `QtScrcpy/output/x64/RelWithDebInfo/freeze_log_capture_20260502_174343`
- `QtScrcpy/output/x64/RelWithDebInfo/bug_analysis_ui_freeze_20260502_174641`
- `C:/Users/dzw/AppData/Local/CrashDumps/QtScrcpy.ui_freeze.72164.20260502_175704.dmp`
- `C:/Users/dzw/AppData/Local/CrashDumps/QtScrcpy.ui_freeze.72164.20260502_175704.threads.txt`

High-signal facts from the frozen process:

- `QtScrcpy.exe` PID `72164` stayed alive and Windows still reported the
  process as responding.
- The UI/control stream and hidden AI stream adb shell child processes stayed
  alive with the expected dual-stream arguments:
  `ui-video` at `20Mbps max_size=1280 max_fps=120` on port `27183`, and
  `ai-video` at `45Mbps max_size=1920 max_fps=120 control=false` on port
  `28183`.
- TCP connections for both `27183` and `28183` remained `ESTABLISHED`.
- The last `video recv` / `client decode` rows stopped at about
  `2026-05-02T17:42:54`; after that the runtime log only showed periodic
  `adb devices` polling.
- The dump showed both Demuxer threads waiting in
  `QAbstractSocket::waitForReadyRead -> VideoSocket::subThreadRecvData ->
  Demuxer::recvPacket -> Demuxer::run`.
- `AiVisionObserver::gpuIngestLoop` was waiting for new work, consistent with
  no fresh decoded GPU frames reaching AI.
- The main Qt thread was in the Qt event loop, not blocked in a business lock.
- Diagnostic `adb shell ps`, `dumpsys media.codec`, and `logcat -d` commands
  timed out or returned no output, while `adb devices` continued returning.

This incident pushes the first-bad-node candidate upstream of desktop decoder,
AI worker, and UI painting. The strongest current branch is:

```text
Android server / MediaCodec / adb shell forwarding path stops delivering video
bytes to both desktop video sockets while adb device polling still works.
```

The next probe should distinguish Android encoder/capture stall from adb tunnel
write/forward stall by adding low-rate Android-side packet/write heartbeat logs
and desktop-side no-byte role logs that are archived for both streams.

## Task Boundary

This is a task-specific evidence handoff. It records the P0 symptom, current
first-bad-node hypothesis, evidence snapshot, non-goals, and next investigation
target. It does not define global agent roles or workflow policy.

Use `REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md` for the active role definitions,
required gates, review checklist, and control red lines. If the user requests
multi-agent investigation, use `MULTI_AGENT_AUTOMATION_WORKFLOW.md` only as the
execution overlay.

The P0-specific root-cause branch remains AI vision pipeline stall /
scheduling-resource boundary. Any future hypothesis should still explain stale
AI frames, projection degradation, stop/start non-recovery, and full-client
restart recovery without turning the task into PID, sensitivity, keymap, or
script tuning.

## Explicit Non-Goals

- Do not tune free-look sensitivity or mouse mapping.
- Do not tune AI PID, gains, target-selection semantics, or touch output.
- Do not rewrite keymap JSON or legacy compatibility behavior.
- Do not add overlapping no-target/stale-image release logic.
- Do not treat adb physical transport as first suspect unless fresh evidence
  shows video recv dropping before PC-side AI/UI indicators.

## Next Investigation Target

The next implementation or probe pass should answer one question:

```text
At the first stale-image moment, did AI stop receiving GPU frames, stop
preprocessing them, stop handing pending frames to the worker, or block inside
ORT/TensorRT/center-pass work?
```

Until that is answered, changes should stay diagnostic or scheduling-boundary
only, and they must pass the control red lines in
`REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md`.
