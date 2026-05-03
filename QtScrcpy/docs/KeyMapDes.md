# Custom Key Mapping Guide

QtScrcpy loads JSON files from the `keymap/` directory. A mapping file is read
when it is selected in the UI and can be edited or reloaded without changing
the application code.

## Built-in Editor

QtScrcpy now ships with a built-in keymap editor entry in the main window:

1. Connect a device and start the service.
2. Select the script you want to edit from the script combo box.
3. Click `config script`.
4. The editor opens with the current device frame as the background and loads
   the currently selected JSON file. The canvas now uses the same aspect ratio
   basis as the live frame, so placement is no longer offset by the old black
   corner gap. The editor now prefers a full-size adb screenshot from the
   selected, boot-selected, listed, or otherwise visible projection serial. This
   avoids using a shrunken projection-window capture as the JSON placement
   reference and avoids desktop-window occlusion artifacts. The editor canvas
   uses the image's real pixel size with device pixel ratio reset to `1.0`.
   Live frame capture is only a fallback when adb screenshot fails, and only
   when both are unavailable does it use the built-in placeholder canvas.
5. Right-click directly on the frame to add controls. The unified canvas menu
   includes `Add Single Click`, `Add Multi Click`, `Add Steering Wheel`,
   `Add Free Look`, and `Add Anchored Look`. The `More` submenu keeps secondary
   actions such as `Add Double Click`, `Add Drag`, and the legacy
   `Set Free-Look Center Here` alias.
6. After adding a control, the editor immediately enters key capture so you can
   press the binding without opening another panel. Use `R` to rebind the
   selected control later, drag anchors to move them, and press `Delete` to
   remove the selected control.
7. Use `Save` or `Save + Apply` when you are happy with the layout.

The canvas now gives the most important control families dedicated visuals:

* `Free look` shows the actual free-look rectangle, its center handle, and the
  width/height handles that map directly to runtime geometry.
* `Anchored look` shows its anchor and dashed range hint on the same corrected
  video-content coordinate basis as the wheel runtime.
* `Steering wheel` shows its center, four direction keys, and the editable
  `r` range as two concentric rings (`radiusMin` / `radiusMax`).

The first-phase editor directly supports these editable parts:

* `switchKey`
* `mouseMoveMap`
* `KMT_CLICK`
* `KMT_CLICK_TWICE` (legacy; prefer `KMT_CLICK_MULTI`)
* `KMT_CLICK_MULTI`
* `KMT_WHEEL_CLICK_SEQUENCE`
* `KMT_STEER_WHEEL`
* `KMT_DRAG`
* `KMT_ANDROID_KEY`

Unsupported node types are preserved as raw JSON on save, so existing scripts
can still be opened without dropping those nodes.

## File Shape

The parser expects one required root key and two optional sections:

```json
{
  "switchKey": "Key_QuoteLeft",
  "mouseMoveMap": { },
  "keyMapNodes": [ ]
}
```

`switchKey` is required and must resolve to a Qt key name. It toggles between
the normal mapping and the custom mapping mode.

`mouseMoveMap` is optional. When present, it configures drag-like mouse
mapping.

`keyMapNodes` is optional. When present, it is an array of mapping nodes.

Touch tuning is optional. Omit it to keep the previous behavior. The preferred
shape is a nested `touch` object with an optional reusable `profile` object:

```json
{
  "touch": {
    "profile": {
      "sample_hz": 120,
      "sync_window_ms": 6,
      "release_hold_ms": 4,
      "smoothing": 0.25,
      "move_threshold": 1.5,
      "velocity_gain": 1.1,
      "pressure_scale": 0.95,
      "major_default": 1000,
      "minor_default": 1400,
      "azimuth_default": 9000,
      "orientation_mode": "follow_motion",
      "motion_profile": "natural",
      "position_jitter": {
    "x": 0.00038,
    "y": 0.00038
      },
      "size_jitter": {
        "major": 40,
        "minor": 55
      },
      "azimuth_jitter": 320
    }
  }
}
```

There is now also a future-facing `touch.human` layer for authoring
human-like touch intent without waiting for the full server-side phase engine
to be wired into the runtime. Today it compiles into the already-supported tap
and drag fields, so existing protocol compatibility is preserved:

```json
{
  "touch": {
    "human": {
      "preset": "thumb_tap",
      "pressure": {
        "down": 0.16,
        "peak": 0.94,
        "up": 0.02,
        "onset_ms": 16,
        "rise_ms": 20,
        "hold_ms": 34,
        "fall_ms": 24,
        "tremor_amp": 0.015,
        "tremor_hz": 26
      },
      "contact": {
        "major": 980,
        "minor": 720,
        "azimuth": 9000
      },
      "noise": {
        "position": {
          "x": 0.0004,
          "y": 0.0006
        },
        "major": 18,
        "minor": 14,
        "azimuth": 80
      }
    }
  }
}
```

The schema now treats the old standalone scrcpy touchscreen parameters as the
semantic source of truth. The snake_case legacy names above are accepted
directly, and matching camelCase aliases are also accepted so current
QtScrcpy-style JSON can migrate gradually. Phase-specific tap or drag fields
may live directly under `touch`, and tap timing fields may also live under
`touch.timing`.

The parser also accepts the same touch fields at the node top level while you
migrate. `onsetOffsetMs` and `onset_offset_ms` are still accepted as
compatibility aliases for `onsetMs` and `onset_ms`.

These fields now define schema-level touch intent for the newer server/runtime
design. The current legacy Qt-side consumers still only use the already-wired
pressure and timing subsets, but the parser keeps the richer profile attached
to the keymap so newer downstream paths can consume it without changing the
JSON shape again. The embedded scrcpy server is launched with `touch_mode=uhid`
by default, so high-level touch events are still converted on Android into
server-owned touchscreen UHID reports when the device supports `/dev/uhid`.
The newer server path now also honors the old standalone `sync_window_ms` and
`release_hold_ms` runtime behavior, so richer scripts can shape both cadence
and release/finalize timing instead of only carrying those fields as metadata.
`touch.human` is resolved before the older flat touch fields, and node-type
inferred presets are also applied when a script does not declare a human preset
explicitly. The precedence is:

1. explicit legacy or current `touch` fields such as `downPressure`,
   `movePressure`, `sample_hz`, and `motion_profile`
2. explicit `touch.human` / `humanTouch`
3. inferred defaults from script type when no human preset is declared
4. preset defaults derived from `touch.human.preset`
5. downstream runtime/server defaults

## Coordinates

All positions are normalized to the screen size. `x` and `y` are expected to be
fractions in the range `0.0` to `1.0`.

If you press the left mouse button in the editor, the console prints the
current position. You can reuse that value directly.

![debug-keymap-pos](image/debug-keymap-pos.png)

The developer options below are also useful when tuning touch positions:

![display-pointer-position](image/显示指针位置.jpg)

## Value Types

Qt key and button values are resolved from Qt enum names, such as `Key_Space`,
`Key_Up`, or `LeftButton`. See the Qt documentation for the full list of
names.

`orientation_mode` accepts the old standalone tokens `fixed`,
`follow_motion`, and `half_range` (the compatibility alias `velocity` is also
accepted). `motion_profile` accepts `stable`, `natural`, `responsive`, and
`custom`.

## `mouseMoveMap`

`mouseMoveMap` is now a sender-owned domain object with these fields:

* `sensitivity.x`: required X-axis sensitivity.
* `sensitivity.y`: required Y-axis sensitivity.
* `autoSensitivity`: optional sender-side automatic sensitivity resolver.
  - `enabled`: optional bool, defaults to `true` when the object exists.
  - `mouseDpi`: required positive mouse DPI when enabled.
  - `desktopDpiX`: optional override for host desktop logical DPI X.
  - `desktopDpiY`: optional override for host desktop logical DPI Y.
* `freeLook.centerPos`: required rectangle center and the entry touch point for
  free look.
* `freeLook.width`: required rectangle width in normalized video-content space.
* `freeLook.height`: required rectangle height in normalized video-content
  space.
* `freeLook.touch`: optional drag-style touch config for the free-look owner.
* `anchoredLook.key`: optional keyboard trigger for anchored look.
* `anchoredLook.anchorPos`: optional anchor position in normalized
  video-content space.
* `anchoredLook.switchMap`: optional anchored-look map-switch flag.
* `anchoredLook.touch`: optional drag-style touch config for anchored look.

`mouseMoveMap` no longer accepts the old free-look fields `startPos`,
`speedRatio`, `speedRatioX`, `speedRatioY`, or the legacy `omniWheel` /
`smallEyes` shape.

Runtime notes for the rebuilt sender-owned paths:

* `sensitivity.x/y` are sender-side normalized-distance-per-mouse-pixel scales.
  Larger values make the same mouse movement sweep farther inside the owner.
  For `freeLook`, sender also compensates Y movement by the current viewport
  aspect ratio so equal X/Y sensitivity values feel closer to isotropic on a
  wide game view.
  Values below `0.001` are valid; on high-DPI mice a practical free-look
  baseline can live around `0.0003 ~ 0.0006`.
  Runtime still auto-normalizes legacy larger values (roughly `> 0.02`) by
  the current viewport width/height so older scripts such as `0.25` or `3.25`
  style sensitivities keep working, but new JSON should prefer the normalized
  small-value form directly.
* `autoSensitivity.enabled=true` switches free-look / anchored-look to a
  continuous 1:1 desktop-pixel target derived at runtime from:
  - current device frame resolution
  - current viewport aspect ratio
  - `mouseDpi`
  - current cursor-screen logical DPI, unless `desktopDpiX/Y` overrides are set
  The resulting runtime scale is:
  - `sx = desktopDpiX / (mouseDpi * frameWidth)`
  - `sy = desktopDpiY / (mouseDpi * aspect * frameHeight)`
  This mode is intended for "desktop 1px ~= device 1px" handoff. Mouse polling
  rate does not change the spatial scale, so it is not part of this formula.
  When auto sensitivity is enabled, runtime fully owns the effective scale and
  does not fall back to manual `sensitivity.x/y`.
* Entering custom mode now arms `freeLook` with a live touch at
  `freeLook.centerPos`.
* `freeLook` keeps that touch alive while custom mode stays active and mouse
  movement is accumulated inside the configured rectangle.
* `anchoredLook` now acts as a key-held free-look takeover.
  - Pressing its key ends the current free-look touch and re-arms the same
    continuous geometry model from `anchoredLook.anchorPos`.
  - Releasing the key ends that anchored touch and returns control to
    `freeLook.centerPos`.
  - `freeLook` and `anchoredLook` therefore share one active mouse-move owner
    at a time instead of running side-by-side.
* When free-look movement reaches any rectangle edge, sender releases at the
  boundary and immediately starts a fresh touch from `freeLook.centerPos`
  before continuing later accumulation.
* `freeLook` now uses a more expressive sender-side contact readout than the
  generic drag baseline: pressure ramps sooner on micro-moves, and raw
  `major/minor` vary more with motion instead of staying near a constant size.

`freeLook.touch.profile` and `anchoredLook.touch.profile` accept the common
profile fields documented below.

## `keyMapNodes`

Each entry must contain a `type` field. Supported types are:

* `KMT_CLICK`
* `KMT_CLICK_TWICE`
* `KMT_CLICK_MULTI`
* `KMT_WHEEL_CLICK_SEQUENCE`
* `KMT_STEER_WHEEL`
* `KMT_DRAG`
* `KMT_ANDROID_KEY`

### Common `touch.profile`

`touch.profile` is the reusable schema object for realistic touch shaping. It
is accepted on `KMT_CLICK`, `KMT_CLICK_TWICE`, `KMT_CLICK_MULTI`,
`KMT_WHEEL_CLICK_SEQUENCE`, each
`clickNodes[]` item, `KMT_DRAG`, `mouseMoveMap.freeLook`,
`mouseMoveMap.anchoredLook`, and `KMT_STEER_WHEEL`.

`touch.human` is accepted anywhere `touch.profile` is accepted. Current
recognized presets are:

* `thumb_tap`
* `thumb_drag`
* `thumb_joystick`
* `look_drag`
* `thumb_look_pad`

The current compiler keeps these presets backward-compatible by mapping them to
existing tap and drag fields. This means you can start authoring with
`touch.human` now, and later server-side work can consume the same semantic
shape directly.

When a node omits `touch.human.preset`, QtScrcpy now infers a better baseline
from the script type:

* `KMT_CLICK`, `KMT_CLICK_TWICE`, `KMT_CLICK_MULTI`,
  `KMT_WHEEL_CLICK_SEQUENCE` -> `thumb_tap`
* `KMT_DRAG` -> `thumb_drag`
* `KMT_STEER_WHEEL` -> `thumb_joystick`
* `mouseMoveMap.freeLook` -> `look_drag`
* `mouseMoveMap.anchoredLook` -> `thumb_look_pad`

These inferred presets now shape more than static defaults: they also bias the
tap sampler, continuous pressure envelope, contact-size breathing, orientation
lag, and release behavior toward the expected gesture style.

The drag-like presets are intentionally differentiated now:

* `thumb_joystick`: heavier, steadier, and more anchored for sustained steering.
* `look_drag`: lighter, faster, and more motion-led for free-look camera drags.
* `thumb_look_pad`: still anchored, but looser and more agile than steering for
  pad-style camera control.

For camera/look control there are two separate touch paths to keep in scope:

* `mouseMoveMap.freeLook`: the rectangle-bounded free-look drag path.
* `mouseMoveMap.anchoredLook`: the anchored look-control pad path.

Common fields:

* `sample_hz` or `sampleHz`: desired synthesized sample cadence. `0` keeps the
  downstream default.
* `sync_window_ms` or `syncWindowMs`: old standalone batching window. `0`
  keeps the downstream default.
* `release_hold_ms` or `releaseHoldMs`: old standalone release/finalize hold.
  `0` keeps the downstream default.
* `smoothing`: runtime-defined smoothing factor from the old standalone
  touchscreen path.
* `move_threshold` or `moveThreshold`: runtime-defined movement threshold
  before a sample is emitted.
* `velocity_gain` or `velocityGain`: runtime-defined motion gain multiplier.
* `pressure_scale` or `pressureScale`: runtime-defined pressure multiplier.
* `major_default` or `majorDefault`: default major-axis contact size.
  `touch_major` and `touchMajor` are accepted aliases.
* `minor_default` or `minorDefault`: default minor-axis contact size.
  `touch_minor` and `touchMinor` are accepted aliases.
* `azimuth_default`, `azimuthDefault`, or `azimuth`: default raw
  azimuth-orientation value.
* `orientation_mode` or `orientationMode`: one of `fixed`,
  `follow_motion`, or `half_range`. The compatibility alias `velocity` is
  also accepted and maps to `follow_motion`.
* `motion_profile` or `motionProfile`: one of `stable`, `natural`,
  `responsive`, or `custom`.
* `position_jitter` or `positionJitter`: object with normalized `x` and `y`
  jitter amplitudes.
* `position_jitter_x` or `positionJitterX` and `position_jitter_y` or
  `positionJitterY`: flat aliases for positional jitter.
* `size_jitter` or `sizeJitter`: object with `major` and `minor` jitter
  amplitudes.
* `major_jitter` or `majorJitter` and `minor_jitter` or `minorJitter`: flat
  aliases for size jitter.
* `azimuth_jitter` or `azimuthJitter`: azimuth jitter amplitude.

### `KMT_CLICK`

Fields:

* `key`: Qt key or mouse button name.
* `pos`: touch position.
* `switchMap`: boolean. Set it explicitly to `false` when unused; the current
  parser still treats the field as required for `KMT_CLICK`.
* `androidKey`: optional Android keycode value.
* `touch`: optional tap tuning object.
* `touch.profile`: optional shared realistic-touch profile from the old
  standalone scrcpy touchscreen path.
* `touch.timing`: optional home for tap timing fields if you prefer to group
  them.

Tap fields accept both snake_case and camelCase forms:

* `down_pressure` or `downPressure`
* `up_pressure` or `upPressure`
* `onset_ms` or `onsetMs`
* `rise_ms` or `riseMs`
* `hold_ms` or `holdMs`
* `fall_ms` or `fallMs`
* `peak`
* `jitter_amp` or `jitterAmp`
* `jitter_hz` or `jitterHz`

Runtime behavior:

* `KMT_CLICK` can be bound to either a keyboard key or a mouse button.
* It is now a true three-phase single-point touch on the sender side:
  `Down -> Hold -> Release`.
* Press starts a real finger at `pos` and drives the down-state pressure/offset
  ramp.
* Holding keeps the same finger alive and evolves a small settled contact state
  instead of auto-converting the node into a short fixed tap.
* Releasing starts the release state from the current hold state, then sends
  the final `UP`.
* `KMT_CLICK_TWICE` and `KMT_CLICK_MULTI` still use the synthetic auto-tap path
  and are not part of this single-point hold runtime.

### `KMT_CLICK_TWICE`

Fields:

* `key`: Qt key or mouse button name.
* `pos`: touch position.
* `switchMap`: optional boolean, kept for compatibility.
* `androidKey`: optional Android keycode value.
* `touch`: optional tap tuning object with the same accepted fields as
  `KMT_CLICK`.

`KMT_CLICK_TWICE` is now treated as a legacy compatibility node. Prefer
`KMT_CLICK_MULTI` for new scripts. Current richer-touch tuning work is centered
on `KMT_CLICK`, `KMT_CLICK_MULTI`, drag, steering, and the two view-control
paths above.

### `KMT_CLICK_MULTI`

Fields:

* `key`: Qt key or mouse button name.
* `touch`: optional default tap tuning object shared by every `clickNodes[]`
  entry. Each step can override any subset.
* `clickNodes`: array of objects.

Each `clickNodes` item must contain:

* `delay`: absolute start time in milliseconds relative to the trigger key or
  mouse press.
* `pos`: touch position.
* `touch`: optional tap tuning object with the same fields as `KMT_CLICK`.

Runtime behavior:

* `KMT_CLICK_MULTI` can be bound to either a keyboard key or a mouse button.
* Pressing the trigger schedules every step from the same node against that
  one press.
* Each step is now treated as a transient special single-point tap:
  it has down/release shaping but no sustained hold phase.
* Step start times come directly from `clickNodes[].delay`; they are no longer
  accumulated on top of previous step durations.
* Steps may overlap in time if you assign the same or very close `delay`
  values.

The loader keeps up to 50 delayed clicks per node. `KMT_CLICK_MULTI` reuses the
same richer tap runtime as `KMT_CLICK_TWICE`, including per-step tap timing,
pressure shaping, and server-owned final release behavior.

### `KMT_WHEEL_CLICK_SEQUENCE`

Fields:

* `startIndex`: optional assumed active slot before the first wheel step.
  Defaults to `0`.
* `wrap`: optional boolean. When `true`, stepping past either end wraps around.
  Defaults to `true`.
* `wheelUp`: optional action for a positive mouse-wheel step. Accepted values
  are `next`, `prev`, `previous`, and `none`. Defaults to `prev`.
* `wheelDown`: optional action for a negative mouse-wheel step. Accepted values
  are `next`, `prev`, `previous`, and `none`. Defaults to `next`.
* `touch`: optional default tap tuning object shared by every
  `sequenceNodes[]` entry.
* `sequenceNodes`: array of ordered tap targets.

Each `sequenceNodes` item must contain:

* `pos`: touch position.
* `touch`: optional per-step tap tuning object with the same accepted fields as
  `KMT_CLICK`.

Runtime behavior:

* `KMT_WHEEL_CLICK_SEQUENCE` is sender-owned and runs only on the Qt side.
  Android server semantics do not change for this path.
* Each full wheel notch advances the local sequence state according to
  `wheelUp` or `wheelDown`, then sends one transient tap at the new slot's
  position.
* The runtime accumulates partial wheel deltas until they add up to a full
  step, so high-resolution wheels and touchpads do not lose sub-notch input.
* `startIndex` is the assumed current slot before the first wheel action in the
  current custom-mode session. The first wheel notch therefore taps the next
  resolved slot, not `startIndex` itself.
* Current MVP editor support is raw-JSON only for this node type. The editor
  preserves it on save, but does not yet provide dedicated handles.

### `KMT_DRAG`

Fields:

* `key`: Qt key or mouse button name.
* `startPos`: drag start position.
* `endPos`: drag end position.
* `dragSpeed`: optional float in the `0.0` to `1.0` range.
* `startDelay`: optional delay in milliseconds before the drag begins.
* `touch`: optional drag tuning object.
* `touch.profile`: optional shared realistic-touch profile from the old
  standalone scrcpy touchscreen path.

Drag pressure fields accept both snake_case and camelCase forms:

* `down_pressure` or `downPressure`
* `move_pressure` or `movePressure`
* `up_pressure` or `upPressure`

### `KMT_STEER_WHEEL`

Fields:

* `centerPos`: wheel center point.
* `leftKey`, `rightKey`, `upKey`, `downKey`: Qt key or mouse button names.
* `leftOffset`, `rightOffset`, `upOffset`, `downOffset`: per-direction
  offsets.
* `radiusMin`, `radiusMax`: optional steering target-radius bounds, expressed
  as fractions of the video short edge.
* `touch`: optional shared drag-style touch profile for the wheel helper.

### `KMT_ANDROID_KEY`

Fields:

* `key`: Qt key or mouse button name.
* `androidKey`: Android keycode value.

## Known Limits

* `switchKey` is mandatory.
* `mouseMoveMap` can appear at most once.
* `KMT_STEER_WHEEL` can appear at most once.
* `KMT_WHEEL_CLICK_SEQUENCE` can appear at most once.
* `KMT_CLICK_MULTI` keeps a maximum of 50 delayed click nodes.
* `KMT_WHEEL_CLICK_SEQUENCE` keeps a maximum of 50 ordered sequence nodes.
* `mouseMoveMap` requires `sensitivity.x`, `sensitivity.y`, and
  `freeLook.centerPos/width/height`.
* `pos`, `centerPos`, `anchorPos`, and other coordinates are parsed as objects
  with `x` and `y` doubles.
* The parser stores richer touch-profile values and the current Qt runtime now
  consumes them across click, click-twice, click-multi, drag, steering-wheel,
  `mouseMoveMap.freeLook`, and `mouseMoveMap.anchoredLook`. The remaining work
  is mainly to keep moving more of the phase engine itself into the Android
  server path.

## Example

`keymap/test.json` now shows:

* shared `touch.profile` defaults using the old standalone scrcpy parameter
  names;
* per-step overrides on `KMT_CLICK_MULTI`;
* drag-style tuning on `KMT_DRAG`, `mouseMoveMap.freeLook`, and
  `mouseMoveMap.anchoredLook`;
* tap-style timing and pressure shaping on click nodes.
