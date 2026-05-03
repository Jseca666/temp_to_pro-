# 03 AI 感知、状态建模与控制意图

```mermaid
flowchart LR
    Frame["AI 甯у叆鍙?]
    Timestamp["鏃堕棿鎴充笌鏂伴矞搴?]
    Preprocess["棰勫鐞?]
    Backend["鎺ㄧ悊鍚庣"]
    DecodeNms["YOLO 瑙ｇ爜 / NMS"]
    Raw["鍘熷妫€娴嬬粨鏋?]
    Bridge["鍧愭爣妗ユ帴"]
    Tracker["璺熻釜鍣ㄤ笌鍘熷淇濇寔"]
    Grouping["鐩爣鍒嗙粍"]
    Selection["鐩爣閫夋嫨"]
    Lock["閿佸畾 / 閲嶅畾鍚戠姸鎬?]
    Error["鐩爣璇樊娴嬮噺"]
    Filter["婊ゆ尝涓庨娴?]
    ControlLaw["鎺у埗寰?/ PID 鍛戒护"]
    AiCommand["AI 鎺у埗鎰忓浘"]
    Arbiter["鎺у埗浠茶鍣?]

    Frame --> Timestamp --> Preprocess --> Backend --> DecodeNms --> Raw
    Raw --> Bridge --> Tracker --> Grouping --> Selection --> Lock --> Error --> Filter --> ControlLaw --> AiCommand --> Arbiter

    Profile["妯″瀷銆佹墽琛屽悗绔€佽瘑鍒。妗?br/>浣庨閰嶇疆"]
    Profile -. 蹇収 .-> Backend
    Profile -. 蹇収 .-> ControlLaw

    classDef perception fill:#EDE9FE,stroke:#7C3AED,color:#0F172A
    classDef state fill:#DBEAFE,stroke:#2563EB,color:#0F172A
    classDef control fill:#FFEDD5,stroke:#EA580C,color:#0F172A
    classDef config fill:#F1F5F9,stroke:#64748B,color:#0F172A,stroke-dasharray:4 3

    class Frame,Timestamp,Preprocess,Backend,DecodeNms,Raw perception
    class Bridge,Tracker,Grouping,Selection,Lock state
    class Error,Filter,ControlLaw,AiCommand,Arbiter control
    class Profile config

```

