# 06 观测验证横切层

```mermaid
flowchart TB
    subgraph Runtime["杩愯鏃舵ā鍧?]
        Session["浼氳瘽 / 浼犺緭"]
        Video["瑙嗛璺緞"]
        Perception["AI 鎰熺煡"]
        State["AI 鐘舵€佸缓妯?]
        Control["鎺у埗浠茶涓庤Е鎽歌繍琛屾椂"]
        Android["Android 鎵ц"]
        UI["鐣岄潰 / 閰嶇疆"]
    end

    subgraph Observe["瑙傛祴楠岃瘉骞抽潰"]
        Metrics["鎸囨爣涓庤鏁板櫒"]
        Logs["寮傛鏃ュ織"]
        Probes["鎺㈤拡涓庡洖鏀鹃┍鍔?]
        Dumps["Dump 涓庣嚎绋嬪揩鐓?]
        Evidence["璇佹嵁褰掓。"]
    end

    Session -. 杈撳嚭 .-> Metrics
    Video -. 杈撳嚭 .-> Metrics
    Perception -. 杈撳嚭 .-> Metrics
    State -. 杈撳嚭 .-> Metrics
    Control -. 杈撳嚭 .-> Metrics
    Android -. 杈撳嚭 .-> Logs
    UI -. 杈撳嚭 .-> Logs

    Metrics --> Logs --> Evidence
    Dumps --> Evidence
    Probes -. 璇婃柇杈撳叆 .-> UI
    Probes -. 璇婃柇杈撳叆 .-> Control
    Probes -. 璇婃柇杈撳叆 .-> Perception
    Probes --> Evidence

    Rule["骞抽潰瑙勫垯<br/>瑙傚療鐑矾寰勪絾涓嶉樆濉炵儹璺緞"]
    Rule -. 绾︽潫 .-> Metrics
    Rule -. 绾︽潫 .-> Logs
    Rule -. 绾︽潫 .-> Probes

    classDef runtime fill:#DBEAFE,stroke:#2563EB,color:#0F172A
    classDef obs fill:#DCFCE7,stroke:#16A34A,color:#0F172A
    classDef rule fill:#F1F5F9,stroke:#64748B,color:#0F172A,stroke-dasharray:4 3

    class Session,Video,Perception,State,Control,Android,UI runtime
    class Metrics,Logs,Probes,Dumps,Evidence obs
    class Rule rule

```

