# 01 当前项目逻辑分层总览

这张图只画当前项目的逻辑域和主闭环。每个节点内部列出该域的真实代码枢纽，用来避免把不存在的“理想模块”画成现状。

```mermaid
flowchart LR
    World["外部真实世界<br/>人类输入 / Android 游戏"]

    AndroidVideo["Android 端视频执行域<br/>scrcpy server video<br/>屏幕采集 / 编码 / 发送"]
    VideoTransport["视频传输与桌面接收域<br/>VideoSocket / Server<br/>Demuxer / Decoder"]
    FrameDomain["桌面帧与投影域<br/>DeviceObserver<br/>VideoForm::onGpuFrame<br/>GpuVideoFrame / VideoFrameLease"]

    AiSemantic["AI 感知与语义域<br/>AiVisionObserver / AiCoordinateBridge<br/>AiRecognitionStateHub / AiTrackTracker<br/>AiTargetSelector / AiControlRuntime"]
    ControlDecision["控制意图与闭环域<br/>ManualControlPlane / RawInputService<br/>AiAimControlLoop / AiAimTouchDriver<br/>ControlSemanticsContext"]
    DesktopControl["桌面控制发送域<br/>Device::post*Delta<br/>Controller / InputConvertGame<br/>TouchRuntime / Server::writeControlSocket"]
    AndroidTouch["Android 端触摸执行域<br/>ControlMessageReader / PositionMapper<br/>Controller / HumanTouchModel / TouchscreenUhid"]

    AppSupport["应用编排与配置域<br/>Dialog / VideoForm / AiControlPanel<br/>AiControlProbeRunner<br/>profile / keymap / model / server 资产"]
    Observe["观测验证域<br/>diagnostics / probe / replay<br/>日志 / 指标 / dump / 证据归档"]

    Coupling1["耦合点 1<br/>VideoForm 同时承载投影、AI 桥接、输入、面板和生命周期"]
    Coupling2["耦合点 2<br/>Device / Server 同时牵住视频、控制 socket、ADB 会话和资源生命周期"]
    Coupling3["耦合点 3<br/>AiVisionObserver 同时包含 GPU ingest、预处理、推理、解码和 probe 输出"]
    Coupling4["耦合点 4<br/>观测验证贴近高频路径，必须避免反向影响实时性"]

    World --> AndroidVideo --> VideoTransport --> FrameDomain --> AiSemantic --> ControlDecision --> DesktopControl --> AndroidTouch --> World
    World -->|"人类输入"| ControlDecision
    FrameDomain -->|"投影显示"| AppSupport

    AppSupport -. 配置快照 / 启停编排 .-> VideoTransport
    AppSupport -. 面板状态 / profile .-> AiSemantic
    AppSupport -. keymap / trigger .-> ControlDecision
    AppSupport -. server / runtime 资产 .-> DesktopControl

    Observe -. 观测 .-> VideoTransport
    Observe -. 观测 .-> FrameDomain
    Observe -. 观测 .-> AiSemantic
    Observe -. 观测 .-> ControlDecision
    Observe -. 观测 .-> DesktopControl

    AppSupport -. 暴露 .-> Coupling1
    VideoTransport -. 暴露 .-> Coupling2
    AiSemantic -. 暴露 .-> Coupling3
    Observe -. 暴露 .-> Coupling4

    classDef world fill:#F8FAFC,stroke:#334155,color:#0F172A
    classDef android fill:#E0F2FE,stroke:#0284C7,color:#0F172A
    classDef transport fill:#DBEAFE,stroke:#2563EB,color:#0F172A
    classDef frame fill:#FFEDD5,stroke:#EA580C,color:#0F172A
    classDef semantic fill:#FEF3C7,stroke:#D97706,color:#0F172A
    classDef control fill:#FCE7F3,stroke:#DB2777,color:#0F172A
    classDef app fill:#EDE9FE,stroke:#7C3AED,color:#0F172A
    classDef obs fill:#DCFCE7,stroke:#16A34A,color:#0F172A
    classDef risk fill:#FEE2E2,stroke:#DC2626,color:#0F172A,stroke-dasharray:4 3

    class World world
    class AndroidVideo,AndroidTouch android
    class VideoTransport transport
    class FrameDomain frame
    class AiSemantic semantic
    class ControlDecision,DesktopControl control
    class AppSupport app
    class Observe obs
    class Coupling1,Coupling2,Coupling3,Coupling4 risk
```
