# Mobile Touch 高频信息流架构升级评审包

这是给网页版 Pro 使用的公开临时评审包。它不是完整项目镜像，而是从当前工作树按白名单导出的架构升级上下文。

- 源分支: codex/ideal-architecture-upgrade-target
- 源 HEAD: 53283e2
- 临时评审分支: architecture-upgrade-review-20260503
- 评审 URL: https://github.com/Jseca666/temp_to_pro-/tree/architecture-upgrade-review-20260503

## 评审目标

本次评审目标不是抽象意义上的“解耦”。解耦只是手段。真正目标是让项目真实支撑高频信息流业务：

- UI 投屏视频默认 120fps，可配置到每路 240fps。
- AI 视频流默认 120fps，可配置到每路 240fps。
- AI 控制伺服约 336Hz，范围 288-480Hz。
- UI/overlay 约 60-125Hz。
- 人工输入和脚本输入可能数百 Hz，并且有突发。
- 日志/probe/metrics/dump 必须长期可诊断，但不能反压热路径。
- Android touch/UHID 注入必须保持 pointer lifecycle 安全。

请不要把它当成普通 视频 -> AI -> 控制 -> 日志 的线性应用。它是多时钟域、高频状态流转、低延迟控制闭环系统。

## 最高约束

升级过程中不得改变 PID、灵敏度、AI 控制、target selection、touch lifecycle。请把这些视为当前业务合约，不要建议通过调参、改 PID、改灵敏度、改目标选择或改 touch lifecycle 来解决架构问题。

尤其不要建议顺手改：

- AiControlRuntime 的 target / prediction / filter 语义。
- AiAimTouchDriver 的 PID、B^-1、free-look boundary / re-grab 行为。
- keymap speedRatioX/Y、sensitivity、utoSensitivity 语义。
- InputConvertGame / TouchRuntime 的 DOWN / MOVE / UP / CANCEL、pointer slot、AI/manual handoff 行为。

## 建议阅读顺序

1. ASK_PRO_ARCHITECTURE_UPGRADE_PROMPT.md
2. igures/architecture-logical-map/07-ideal-logical-layering.md
3. QtScrcpy/docs/REALTIME_YOLO_SCHEDULING_ARCHITECTURE.md
4. icontrol/AI_SYSTEM_BOUNDARIES.md
5. icontrol/AI_CONTROL_CHAIN_MODEL.md
6. QtScrcpy/QtScrcpy/ai/README.md
7. INCLUDED_PATHS.md

## 包含内容

- 当前高频业务目标图和 Mermaid/SVG 图源。
- AI/control、workflow、P0 handoff、resolution/threading risk 文档。
- QtScrcpy 桌面端 AI、视频、UI bridge、input conversion、touch runtime 相关源码。
- Android scrcpy server 端 Java 源码。

## 明确排除内容

为了避免干扰评审，本包不包含：

- build/output/cache 目录。
- ONNXRuntime / DirectML / TensorRT / FFmpeg / ADB 等 third-party runtime 二进制。
- 模型文件、DLL、本地 runtime payload。
- probe/log/dump/jsonl/getevent/logcat 输出。
- validation/tmp 截图和运行目录。

## 当前项目真实控制入口提醒

当前项目真实触摸语义中心不是一个通用全局仲裁器，而是 InputConvertGame + TouchRuntime。AI aim 通过：

`	ext
AiAimControlLoop
  -> postAiViewControlDelta / setAiAimControlActive
  -> InputConvertGame
  -> free-look / AI touch path
  -> TouchRuntime / ControlMsg
`

进入触摸链路。请围绕这个真实结构给出升级方案。