# AI Recognition Runtime Profiles

This file separates the current stable recognition path from experimental
backup paths. Use it as the handoff map before changing AI inference
performance code.

## Mainline

Use this for normal manual testing and control work:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\start_qtscrcpy_d3d11_zero_copy.ps1
```

Mainline profile:

- `stable-prepared-rgba`
- Default model: `best.onnx`
- Expected log signature: `full/par2/prep/gp/io` and `center/par2/prep/gp/io`
- Meaning: TensorRT FP16, D3D11 prepared RGBA, parallel full+center pass,
  CUDA/TensorRT GPU preprocessing, ORT IO Binding, prepared batch2 disabled.
- Reason: this was the best stable handoff path after the 2026-04-25 PA2573 /
  RTX 3060 comparisons.

Default selection is centralized in code:

- `AiRecognitionProfile` owns the stable profile name, default model file name,
  and process environment defaults for the stable path.
- `AiModelCatalog` owns model directory resolution and default model path
  resolution. UI code should ask it for `best.onnx` instead of hardcoding the
  file name.
- `QtScrcpy.exe` applies the stable profile environment during startup when
  `QTSCRCPY_AI_PROFILE` is empty or `stable-prepared-rgba`.

The stable script intentionally clears the experimental direct-source,
CUDA-array, NV12-plane, and dynamic-batch2 flags before launch. It also clears
stale provider overrides from older comparisons and explicitly sets the stable
provider mode to TensorRT FP16.

`QtScrcpy.exe` now applies the same `stable-prepared-rgba` profile during
process startup when `QTSCRCPY_AI_PROFILE` is empty or already set to
`stable-prepared-rgba`. This makes the fastest stable path the in-program
default even for plain exe launches. Backup profile scripts set
`QTSCRCPY_AI_PROFILE=test-*` before launch so the app does not rewrite their
explicit comparison switches.

## Backup Test Interface

Use the profile runner only when explicitly comparing an old or experimental
path:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\start_qtscrcpy_ai_profile.ps1 -ListProfiles
powershell -NoProfile -ExecutionPolicy Bypass -File .\start_qtscrcpy_ai_profile.ps1 -Profile test-direct-source
powershell -NoProfile -ExecutionPolicy Bypass -File .\start_qtscrcpy_ai_profile.ps1 -Profile test-direct-nv12-plane -Script sanjiaozhou.json -Serial <adb-serial> -AutoStart
```

Use the `-Script/-Serial/-AutoStart` form when comparing recognition latency
against the normal gameplay launch, so the keymap/server boot path stays the
same and only the AI profile changes.

Available backup profiles:

- `test-direct-source`: decoder SRV + AI direct-source prepared sampling.
  Previously slower/more volatile than mainline. Expected signature:
  `prep/ds/gp/io`.
- `test-cuda-array`: CUDA-array texture-object prepared RGBA preprocessing.
  Copy time looked low, but total AI latency was worse. Expected signature:
  `prep/arr/gp/io`.
- `test-direct-cuda-array`: direct-source plus CUDA-array preprocessing.
  Expected signature: `prep/ds/arr/gp/io`.
- `test-nv12-plane`: model-sized NV12 Y/UV prepared textures plus CUDA
  texture preprocessing. Mapping/sync spikes erased the theoretical benefit.
  Expected signature: `prep/nv12/gp/io`.
- `test-direct-nv12-plane`: direct-source plus NV12-plane prepared textures.
  Expected signature: `prep/ds/nv12/gp/io`.
- `test-dynamic-batch2-strict`: dynamic/batch2 probe. Use only with a dynamic
  batch model; strict mode surfaces batch2 failure instead of hiding it behind
  parallel batch-1 fallback.
- `test-cpu`: CPU provider comparison only.
- `test-cuda-no-trt`: CUDA provider comparison with TensorRT disabled.
- `test-disable-gpu-preprocess`: IO Binding remains on, CUDA GPU preprocessing
  disabled.
- `test-disable-io-binding`: older tensor input/output path comparison.

## Handoff Rule

Do not mix the backup profile switches into the mainline startup script. If a
backup path becomes better after a measured retest, update this file,
`AGENTS.md`, the startup scripts, `AiRecognitionProfile`, and `AiModelCatalog`
as needed, then promote it intentionally. Startup should continue to go
through the recognition-profile and model-catalog owners rather than generic
process entrypoints.

When comparing paths, use `ai_total` plus full/center pass timings from
`ai_status_live.log`. Do not choose a path from the `copy` field alone; several
backup paths reduced visible copy time but increased map/sync or kernel time.
