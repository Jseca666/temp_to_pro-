# 08 业务逻辑分层总览

这张图只按业务能力切分，不按代码类名、线程、文件目录或保护规则切分。它表达的是：如果从项目要完成的事情出发，边界清晰的业务模块应该如何组织。

```mermaid
flowchart LR
    User["用户 / 操作者"]
    Game["Android 游戏"]

    ScreenBusiness["画面获取业务<br/>采集 / 传输 / 解码<br/>产出：当前画面"]
    DisplayBusiness["投屏展示业务<br/>窗口显示 / 叠加层<br/>产出：用户可见画面"]
    SceneFact["画面事实业务<br/>帧新鲜度 / 坐标基准 / 场景状态<br/>产出：可信画面事实"]
    AiRecognition["AI 识别业务<br/>检测 / 跟踪 / 目标候选<br/>产出：画面对象"]
    TargetSituation["目标态势业务<br/>选择 / 锁定 / 丢失 / 预测<br/>产出：当前目标态势"]

    ManualIntent["人工控制业务<br/>鼠标 / 键盘 / 手柄 / keymap<br/>产出：人工控制意图"]
    ScriptIntent["脚本控制业务<br/>组合键 / 连点 / 宏动作<br/>产出：脚本控制意图"]
    AiControlIntent["AI 控制业务<br/>误差估计 / PID / 灵敏度<br/>产出：AI 控制意图"]
    IntentArbitration["意图仲裁业务<br/>人工 / 脚本 / AI 优先级<br/>产出：唯一生效意图"]
    TouchExecution["触摸执行业务<br/>触摸会话 / 指针生命周期<br/>产出：设备触摸事件"]

    DeviceSession["设备会话业务<br/>设备发现 / 启停 / ADB 通道<br/>保障：画面入口和触摸出口可用"]
    StrategySnapshot["策略快照业务<br/>profile / keymap / model / userdata<br/>版本化、可回滚、只读下发"]
    StableContract["稳定体验合约<br/>PID / 灵敏度 / AI 控制参数<br/>target selection / touch lifecycle<br/>bug 修复默认不可改"]
    EvidenceSidecar["诊断验证旁路<br/>日志 / 指标 / probe / replay / dump<br/>默认只读；回放必须 gated"]

    Game --> ScreenBusiness --> SceneFact --> AiRecognition --> TargetSituation --> AiControlIntent
    ScreenBusiness --> DisplayBusiness --> User
    User --> ManualIntent
    User --> ScriptIntent
    ManualIntent --> IntentArbitration
    ScriptIntent --> IntentArbitration
    AiControlIntent --> IntentArbitration
    IntentArbitration --> TouchExecution --> Game

    DeviceSession -. 连接保障 .-> ScreenBusiness
    DeviceSession -. 连接保障 .-> TouchExecution

    StrategySnapshot -. 只读快照 .-> ManualIntent
    StrategySnapshot -. 只读快照 .-> ScriptIntent
    StrategySnapshot -. 只读快照 .-> AiRecognition
    StrategySnapshot -. 只读快照 .-> AiControlIntent

    StableContract -. 约束 .-> TargetSituation
    StableContract -. 约束 .-> AiControlIntent
    StableContract -. 约束 .-> IntentArbitration
    StableContract -. 约束 .-> TouchExecution

    EvidenceSidecar -. 只读观测 .-> SceneFact
    EvidenceSidecar -. 只读观测 .-> IntentArbitration
    EvidenceSidecar -. 只读观测 .-> TouchExecution
    EvidenceSidecar -. gated 回放 .-> ManualIntent
    EvidenceSidecar -. gated 回放 .-> AiControlIntent

    classDef actor fill:#F8FAFC,stroke:#334155,color:#0F172A
    classDef vision fill:#DBEAFE,stroke:#2563EB,color:#0F172A
    classDef perception fill:#FEF3C7,stroke:#D97706,color:#0F172A
    classDef control fill:#FCE7F3,stroke:#DB2777,color:#0F172A
    classDef support fill:#EDE9FE,stroke:#7C3AED,color:#0F172A
    classDef evidence fill:#DCFCE7,stroke:#16A34A,color:#0F172A
    classDef contract fill:#FEE2E2,stroke:#DC2626,color:#0F172A,stroke-dasharray:4 3

    class User,Game actor
    class ScreenBusiness,DisplayBusiness,SceneFact vision
    class AiRecognition,TargetSituation perception
    class ManualIntent,ScriptIntent,AiControlIntent,IntentArbitration,TouchExecution control
    class DeviceSession,StrategySnapshot support
    class EvidenceSidecar evidence
    class StableContract contract
```
