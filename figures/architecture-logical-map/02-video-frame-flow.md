# 02 视频帧链路

```mermaid
flowchart LR
    Device["璁惧灞忓箷鐘舵€?]
    Capture["灞忓箷閲囬泦"]
    Encode["瑙嗛缂栫爜"]
    Socket["瑙嗛 socket / ADB 閫氶亾"]
    Receive["妗岄潰鎺ユ敹"]
    Demux["瑙ｅ鐢?]
    Decode["瑙ｇ爜"]
    Lifetime["甯х敓鍛藉懆鏈?br/>缂撳啿銆佺绾︺€丟PU 鎵€鏈夋潈"]
    Broker["甯у垎鍙戝櫒<br/>鏈€鏂扮姸鎬佹墖鍑?]
    Projection["鎶曞奖娓叉煋<br/>浜虹溂鍙甯?]
    Overlay["鍙犲姞灞傚悎鎴?]
    AiFrame["AI 甯у叆鍙?br/>鏈哄櫒鍙甯?]

    Device --> Capture --> Encode --> Socket --> Receive --> Demux --> Decode --> Lifetime --> Broker
    Broker --> Projection --> Overlay
    Broker --> AiFrame

    Stale["鏂伴矞搴﹂棶棰?br/>甯ч緞銆侀槦鍒楀欢杩熴€佷涪甯?]
    Lifetime -. 娴嬮噺 .-> Stale
    Broker -. 娴嬮噺 .-> Stale
    Projection -. 鍙嶉骞撮緞 .-> Stale
    AiFrame -. 杈撳叆骞撮緞 .-> Stale

    classDef source fill:#F8FAFC,stroke:#334155,color:#0F172A
    classDef pipe fill:#DBEAFE,stroke:#2563EB,color:#0F172A
    classDef fanout fill:#DCFCE7,stroke:#16A34A,color:#0F172A
    classDef diag fill:#F1F5F9,stroke:#64748B,color:#0F172A,stroke-dasharray:4 3

    class Device source
    class Capture,Encode,Socket,Receive,Demux,Decode,Lifetime pipe
    class Broker,Projection,Overlay,AiFrame fanout
    class Stale diag

```

