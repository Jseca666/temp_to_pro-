# 理想目标业务架构图

这张图表示 Mobile Touch 作为高频实时控制闭环系统时，理想上应该具备的业务边界。它不是当前代码真实拓扑，而是目标架构：多时钟域、单一控制权、latest-state mailbox、bounded queue、immutable snapshot 和 sidecar 观测。

```mermaid
flowchart LR
    AndroidGame["Android 游戏与设备<br/>画面源 / 触摸目标 / 设备状态"]

    subgraph ControlPlane["控制平面：低频门控与稳定输入"]
        Assets["运行资产与启动编排<br/>AssetManifest / RuntimeManifest<br/>server / DLL / model"]
        DeviceSession["设备会话与通道健康<br/>DeviceSessionSnapshot / ChannelHealth<br/>latest mailbox"]
        PolicySnapshot["策略快照与 epoch<br/>keymap / model / PID / calibration<br/>immutable snapshot"]
        ResourceGovernor["资源治理<br/>AI in-flight / frame buffer / log-dump 预算<br/>过载降级策略"]
    end

    subgraph VideoPlane["视频平面：双流接入与帧事实权威"]
        UiVideo["UI 视频接入<br/>默认 120fps，可到每路 240fps<br/>latest frame mailbox"]
        AiVideo["AI 视频接入<br/>默认 120fps，可到每路 240fps<br/>latest frame mailbox"]
        FrameFacts["时基与坐标事实层<br/>FrameFacts / CoordinateBasis<br/>frame id / timestamp / freshness"]
    end

    subgraph PerceptionPlane["感知平面：从候选事实到目标态势"]
        AiRecognition["AI 识别<br/>RecognitionSnapshot<br/>bounded inference slot"]
        TargetSituation["跟踪与目标态势<br/>TargetSituationSnapshot<br/>association / lock / lost / retarget / prediction"]
    end

    subgraph RealtimeControlPlane["实时控制平面：多源意图到唯一控制权"]
        HumanInput["人工输入源<br/>鼠标 / 键盘 / 手柄 / keymap<br/>连续量 coalesced，离散事件 bounded queue"]
        ScriptInput["脚本输入源<br/>宏 / 连点 / 自动流程<br/>bounded schedule + latest active state"]
        AiController["AI 控制伺服<br/>约 336Hz，范围 288-480Hz<br/>读取 latest TargetSituation"]
        AiIntent["AIIntentSnapshot<br/>latest mailbox<br/>旧意图不补执行"]
        Arbiter["意图仲裁与控制权<br/>ControlLease / preempt / handoff / stale gating<br/>输出唯一 EffectiveIntent / TouchPlan"]
        TouchSession["触摸会话语义<br/>DOWN / MOVE / UP / CANCEL<br/>MOVE coalesced，生命周期事件保序"]
    end

    subgraph ActuationPlane["执行平面：协议适配，不拥有业务状态"]
        AndroidInjection["Android 注入适配<br/>UHID / SDK / control socket<br/>bounded command queue"]
    end

    subgraph PresentationPlane["表现平面：并行核心体验，只消费状态"]
        ScreenRender["投屏渲染<br/>60Hz 级 UI repaint<br/>只画 UI latest frame"]
        OverlayRender["Overlay 渲染<br/>约 60-125Hz<br/>读取目标态势 / 控制状态 / probe 摘要"]
    end

    subgraph ObservabilityPlane["观测验证平面：sidecar，不反压热路径"]
        Metrics["Metrics 聚合<br/>1Hz-20Hz 为主<br/>counter / histogram snapshot"]
        Probe["Probe Trace<br/>fixed-size event / bounded ring<br/>满了丢观测"]
        LogDump["Log / Replay / Dump<br/>后台写盘 / gated replay<br/>drop-on-overflow"]
    end

    Legend["数据契约图例<br/>latest mailbox：旧状态不补处理<br/>bounded queue：只给离散生命周期事件<br/>immutable snapshot：策略与事实不可原地改<br/>sidecar：观测可丢，控制不能等"]

    AndroidGame -->|"双路视频输入"| UiVideo
    AndroidGame -->|"双路视频输入"| AiVideo
    UiVideo -->|"UI latest frame"| ScreenRender
    AiVideo -->|"AI latest frame"| FrameFacts
    FrameFacts -->|"AIFrameInput"| AiRecognition
    AiRecognition -->|"RecognitionSnapshot"| TargetSituation
    TargetSituation -->|"latest target state"| AiController
    AiController -->|"AIIntent latest"| AiIntent
    AiIntent -->|"IntentProposal"| Arbiter
    HumanInput -->|"HumanIntentProposal"| Arbiter
    ScriptInput -->|"ScriptIntentProposal"| Arbiter
    Arbiter -->|"TouchPlan / ControlLease"| TouchSession
    TouchSession -->|"TouchSessionCommand"| AndroidInjection
    AndroidInjection -->|"触摸执行"| AndroidGame

    TargetSituation -. "latest overlay state" .-> OverlayRender
    AiIntent -. "latest control state" .-> OverlayRender
    ScreenRender -. "显示消费者，不反压" .-> Legend
    OverlayRender -. "显示消费者，不反压" .-> Legend

    Assets -. "启动与版本校验" .-> DeviceSession
    DeviceSession -. "通道健康门控" .-> UiVideo
    DeviceSession -. "通道健康门控" .-> AiVideo
    DeviceSession -. "fail-safe 门控" .-> Arbiter
    DeviceSession -. "注入通道健康" .-> AndroidInjection
    PolicySnapshot -. "只读策略快照" .-> FrameFacts
    PolicySnapshot -. "只读模型快照" .-> AiRecognition
    PolicySnapshot -. "只读控制合约" .-> TargetSituation
    PolicySnapshot -. "只读控制参数" .-> AiController
    PolicySnapshot -. "只读仲裁规则" .-> Arbiter
    ResourceGovernor -. "预算与降级" .-> UiVideo
    ResourceGovernor -. "预算与降级" .-> AiVideo
    ResourceGovernor -. "in-flight 上限" .-> AiRecognition
    ResourceGovernor -. "日志 dump 预算" .-> ObservabilityPlane

    FrameFacts -. "trace id / frame age" .-> Probe
    AiRecognition -. "latency / stale result" .-> Metrics
    TargetSituation -. "lock / missing / retarget" .-> Metrics
    AiController -. "tick interval / intent age" .-> Probe
    Arbiter -. "owner switch / preempt" .-> Probe
    TouchSession -. "touch lifecycle trace" .-> LogDump
    AndroidInjection -. "ack / failure" .-> Metrics

    classDef source fill:#F8FAFC,stroke:#334155,color:#0F172A
    classDef control fill:#EDE9FE,stroke:#7C3AED,color:#0F172A
    classDef video fill:#DBEAFE,stroke:#2563EB,color:#0F172A
    classDef perception fill:#DCFCE7,stroke:#16A34A,color:#0F172A
    classDef realtime fill:#FEF3C7,stroke:#D97706,color:#0F172A
    classDef actuation fill:#FEE2E2,stroke:#DC2626,color:#0F172A
    classDef presentation fill:#E0F2FE,stroke:#0284C7,color:#0F172A
    classDef observe fill:#F1F5F9,stroke:#64748B,color:#0F172A
    classDef legend fill:#FFF7ED,stroke:#EA580C,color:#0F172A,stroke-dasharray:4 3

    class AndroidGame source
    class Assets,DeviceSession,PolicySnapshot,ResourceGovernor control
    class UiVideo,AiVideo,FrameFacts video
    class AiRecognition,TargetSituation perception
    class HumanInput,ScriptInput,AiController,AiIntent,Arbiter,TouchSession realtime
    class AndroidInjection actuation
    class ScreenRender,OverlayRender presentation
    class Metrics,Probe,LogDump observe
    class Legend legend
```
