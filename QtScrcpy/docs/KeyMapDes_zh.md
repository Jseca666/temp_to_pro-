# 自定义按键映射说明

QtScrcpy 会从 `keymap/` 目录加载 JSON 脚本。选择脚本后即可在界面中生效，
也可以随时修改并重新加载，而不需要改动程序代码。

## 内置编辑器

QtScrcpy 主窗口内置了脚本编辑器入口：

1. 连接设备并启动服务。
2. 在脚本下拉框中选择要编辑的脚本。
3. 点击 `config script`。
4. 编辑器会以当前设备画面作为背景加载脚本；如果暂时没有实时画面，
   会回退到内置占位画布。
5. 在画面上右键可以添加控件，包括单击、多击、方向轮、全向轮、
   双击、拖拽和视角锚点。
6. 新增控件后会立即进入按键捕获；也可以用 `R` 重新绑定，用 `Delete`
   删除当前控件。
7. 编辑完成后使用 `Save` 或 `Save + Apply` 保存。

## 文件结构

根对象包含一个必填字段和两个可选字段：

```json
{
  "switchKey": "Key_QuoteLeft",
  "mouseMoveMap": { },
  "keyMapNodes": [ ]
}
```

* `switchKey`：必填，Qt 按键名，用来切换普通模式和自定义映射模式。
* `mouseMoveMap`：可选，配置鼠标视角或拖动类映射。
* `keyMapNodes`：可选，普通映射节点数组。

## 触摸配置扩展

触摸配置是可选的；省略时保持旧行为。推荐写法是在节点内使用 `touch`
对象，并在 `touch.profile` 中放共享的真实触摸参数：

```json
{
  "touch": {
    "profile": {
      "sample_hz": 120,
      "smoothing": 0.25,
      "move_threshold": 0.0015,
      "velocity_gain": 1.1,
      "pressure_scale": 0.95,
      "major_default": 1000,
      "minor_default": 1400,
      "azimuth_default": 9000,
      "orientation_mode": "velocity",
      "motion_profile": "humanized",
      "position_jitter": {
        "x": 0.001,
        "y": 0.0015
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

这套字段以旧版独立 scrcpy 触摸屏 UHID 实现为语义来源：

* `sample_hz` / `sampleHz`：采样频率。
* `smoothing`：旧触摸路径里的平滑参数。
* `move_threshold` / `moveThreshold`：移动阈值。
* `velocity_gain` / `velocityGain`：速度增益。
* `pressure_scale` / `pressureScale`：压力缩放。
* `major_default` / `majorDefault`：接触椭圆长轴默认值。
  `touch_major` / `touchMajor` 也作为别名接受。
* `minor_default` / `minorDefault`：接触椭圆短轴默认值。
  `touch_minor` / `touchMinor` 也作为别名接受。
* `azimuth_default` / `azimuthDefault` / `azimuth`：默认方位值。
* `orientation_mode` / `orientationMode`：旧实现中的方向模式字符串。
* `motion_profile` / `motionProfile`：旧实现中的运动曲线字符串。
* `position_jitter` / `positionJitter`：位置抖动幅度，`x` 和 `y` 都是归一化坐标。
* `size_jitter` / `sizeJitter`：接触尺寸抖动，包含 `major` 和 `minor`。
* `azimuth_jitter` / `azimuthJitter`：方位抖动幅度。

解析器同时接受 snake_case 和 camelCase。为了兼容旧脚本，
也接受把这些字段直接放在节点顶层。`onsetOffsetMs` 和
`onset_offset_ms` 仍然会作为 `onsetMs` / `onset_ms` 的兼容别名。

说明：

* `orientation_mode` 和 `motion_profile` 目前只做存储，不做词表校验。
* `keymap/` 层现在会保存更丰富的触摸配置，但 Qt 侧旧运行路径仍然只消费
  已经接通的压力、时序和拖拽压力子集。

## 坐标

所有位置坐标都是相对坐标，`x` 和 `y` 取值范围通常是 `0.0` 到 `1.0`。

编辑器中左键点击画面时，控制台会打印当前位置，可直接复用：

![debug-keymap-pos](image/debug-keymap-pos.png)

开发者选项中的指针位置显示也有助于校准：

![display-pointer-position](image/显示指针位置.jpg)

## `mouseMoveMap`

`mouseMoveMap` 支持：

* `startPos`：必填，起始触点位置。
* `speedRatio`：兼容字段，同时设置 X/Y 灵敏度。
* `speedRatioX`：X 轴灵敏度。
* `speedRatioY`：Y 轴灵敏度。
* `touch`：可选，共享拖拽风格触摸配置。
* `omniWheel`：可选，全向轮辅助点击节点，旧字段名 `smallEyes` 仍兼容。

`mouseMoveMap.touch.profile` 接受上面的公共触摸参数。
`mouseMoveMap.omniWheel.touch` 可以单独携带点击风格的压力、时序和 profile。

## `keyMapNodes`

支持的 `type`：

* `KMT_CLICK`
* `KMT_CLICK_TWICE`
* `KMT_CLICK_MULTI`
* `KMT_STEER_WHEEL`
* `KMT_DRAG`
* `KMT_ANDROID_KEY`

### `KMT_CLICK`

* `key`：Qt 按键或鼠标按键名。
* `pos`：触摸位置。
* `switchMap`：是否释放鼠标模式。
* `androidKey`：可选，Android keycode。
* `touch`：可选，点击风格触摸配置。
* `touch.profile`：可选，公共真实触摸 profile。
* `touch.timing`：可选，把点击时序字段单独分组。

点击时序和压力字段同时接受 snake_case / camelCase：

* `down_pressure` / `downPressure`
* `up_pressure` / `upPressure`
* `onset_ms` / `onsetMs`
* `rise_ms` / `riseMs`
* `hold_ms` / `holdMs`
* `fall_ms` / `fallMs`
* `peak`
* `jitter_amp` / `jitterAmp`
* `jitter_hz` / `jitterHz`

### `KMT_CLICK_TWICE`

字段与 `KMT_CLICK` 基本一致。当前旧双击路径仍然只使用已经接通的压力子集，
但更丰富的 profile 和时序字段会被解析并保留。

### `KMT_CLICK_MULTI`

* `key`：Qt 按键或鼠标按键名。
* `touch`：可选，作为所有 `clickNodes[]` 的默认点击配置。
* `clickNodes`：点击步骤数组。

每个 `clickNodes` 元素必须包含：

* `delay`：延迟毫秒数。
* `pos`：点击位置。
* `touch`：可选，对当前步骤做局部覆盖。

最多保留 50 个延迟点击步骤。

### `KMT_DRAG`

* `key`：Qt 按键或鼠标按键名。
* `startPos`：拖拽起点。
* `endPos`：拖拽终点。
* `dragSpeed`：可选，`0.0` 到 `1.0`。
* `startDelay`：可选，拖拽前延迟。
* `touch`：可选，拖拽风格触摸配置。
* `touch.profile`：可选，公共真实触摸 profile。

拖拽压力字段接受：

* `down_pressure` / `downPressure`
* `move_pressure` / `movePressure`
* `up_pressure` / `upPressure`

### `KMT_STEER_WHEEL`

* `centerPos`：方向轮中心点。
* `leftKey` / `rightKey` / `upKey` / `downKey`：四个方向按键。
* `leftOffset` / `rightOffset` / `upOffset` / `downOffset`：四个方向的偏移量。
* `touch`：可选，共享拖拽风格触摸配置。

### `KMT_ANDROID_KEY`

* `key`：Qt 按键或鼠标按键名。
* `androidKey`：Android keycode。

## 示例

`keymap/test.json` 已更新，展示了：

* 使用旧独立 scrcpy 参数名的共享 `touch.profile`；
* `KMT_CLICK_MULTI` 的默认配置和单步覆盖；
* `KMT_DRAG` 与 `mouseMoveMap` 的拖拽风格 profile；
* 点击节点里的压力和时序塑形。
