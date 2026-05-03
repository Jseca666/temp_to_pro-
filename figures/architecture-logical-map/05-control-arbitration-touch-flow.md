# 05 控制仲裁与触摸执行链路

```mermaid
flowchart LR
    ManualIntent["鎵嬪姩鎺у埗鎰忓浘"]
    AiIntent["AI 鎺у埗鎰忓浘"]
    Session["浼氳瘽涓庝唬闄呴椄闂?]
    Owner["鎵€鏈夎€呬笌浠茶妯″瀷"]
    Coexist["鍏卞瓨 / 鐙崰绛栫暐"]
    TouchState["瑙︽懜杩愯鏃剁姸鎬?]
    Slots["鎸囬拡妲戒綅涓庤韩浠?]
    Lifecycle["DOWN / MOVE / UP / CANCEL 鐢熷懡鍛ㄦ湡"]
    Serialize["鎺у埗娑堟伅搴忓垪鍖?]
    Socket["鎵归噺鎺у埗 socket"]
    AndroidReceive["Android 鎺у埗鎺ユ敹鍣?]
    Mapping["鍧愭爣鏄犲皠"]
    Injection["瑙︽懜娉ㄥ叆"]
    Game["娓告垙鎺ユ敹瑙︽懜"]

    ManualIntent --> Session
    AiIntent --> Session
    Session --> Owner --> Coexist --> TouchState --> Slots --> Lifecycle --> Serialize --> Socket --> AndroidReceive --> Mapping --> Injection --> Game

    Reset["閲嶇疆涓庢竻鐞嗚竟鐣?]
    Reset -. 娓呯悊 .-> Session
    Reset -. 娓呯悊 .-> TouchState
    Reset -. 閲婃斁 .-> Lifecycle

    classDef intent fill:#DBEAFE,stroke:#2563EB,color:#0F172A
    classDef arb fill:#FFEDD5,stroke:#EA580C,color:#0F172A
    classDef transport fill:#DCFCE7,stroke:#16A34A,color:#0F172A
    classDef device fill:#F8FAFC,stroke:#334155,color:#0F172A
    classDef reset fill:#F1F5F9,stroke:#64748B,color:#0F172A,stroke-dasharray:4 3

    class ManualIntent,AiIntent intent
    class Session,Owner,Coexist,TouchState,Slots,Lifecycle,Serialize arb
    class Socket transport
    class AndroidReceive,Mapping,Injection,Game device
    class Reset reset

```

