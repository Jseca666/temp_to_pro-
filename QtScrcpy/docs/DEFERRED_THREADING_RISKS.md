# Deferred Threading Risks

Task evidence banner: this file records task-specific evidence, risk, and
handoff context. It does not define global workflow policy. Promote workflow
changes only through the Workflow Evolution Loop in
`REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md`.

This file records high-frequency queue/cache/threading risks that are intentionally
not part of the first dual-video-stream implementation. Do not fix these as
side effects of unrelated control or sensitivity work.

## Deferred Items

- Control queue backpressure:
  Manual raw input, script input, and AI view-delta dispatch should continue
  exposing queue depth, stale-generation drops, and socket bytes-to-write
  metrics. A future pass should add bounded/coalesced queues only with replay
  proof that touch semantics and small mouse deltas are unchanged.

- Control socket write pressure:
  Current control writes are batched at the socket boundary. A future pass
  should add explicit high-water metrics and stale input discard policy without
  changing pointer ownership, DOWN/MOVE/UP/CANCEL order, or free-look gain.

- Blocking queued connections:
  Audit high-rate paths for `Qt::BlockingQueuedConnection`, especially stop,
  clear, probe, and recognition/control handoff paths. Blocking may be valid
  for teardown but must not sit on the video, AI, or input hot path.

- Center-pass budget:
  The high-resolution AI stream makes center pass more valuable but also more
  expensive. A future pass should add a strict per-second budget and mailbox
  drops for center pass if AI image age grows, without changing target
  selection units.

- Dual-stream teardown hardening:
  The first implementation treats the hidden AI vision device as video-only
  and local to `VideoForm`. A future pass should add richer role-tagged logs,
  explicit stream state in the panel, and deeper failure recovery for partial
  Android server exits.

- GPU resource contention:
  AI D3D/CUDA preprocessing and UI D3D present now run on separated streams,
  but they still share device/driver resources. Future profiling should track
  GPU queue wait, map/copy stalls, and provider fallback separately for
  `ui-video` and `ai-video`.

## Boundaries

- Do not change free-look sensitivity, `speedRatioX/Y`, `autoSensitivity`,
  PID gains, keymap JSON schema, or script touch semantics while addressing
  these risks.
- All new persistent diagnostics must go through the tuning-mode log gates
  governed by `REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md`.
- Any queue coalescing that touches control input needs raw replay comparison
  proving equal owner, lifecycle, pointer id, and output coordinates.
