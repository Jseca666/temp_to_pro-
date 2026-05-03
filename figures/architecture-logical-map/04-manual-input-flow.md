# 04 手动输入链路

```mermaid
flowchart LR
    Human["浜虹被杈撳叆璁惧"]
    Raw["鍘熷榧犳爣璺緞"]
    QtEvents["Qt 榧犳爣 / 鎸夐敭 / 婊氳疆璺緞"]
    Script["鑴氭湰涓庢寜閿槧灏勮矾寰?]
    Capture["杈撳叆閲囬泦"]
    Normalize["杈撳叆褰掍竴鍖?br/>蹇収銆佸閲忋€佷笂涓嬫枃"]
    Intent["鎵嬪姩鎺у埗鎰忓浘"]
    Dispatch["娲惧彂涓庡悎骞?]
    Arbiter["鎺у埗浠茶鍣?]

    Human --> Raw --> Capture
    Human --> QtEvents --> Capture
    Script --> Capture
    Capture --> Normalize --> Intent --> Dispatch --> Arbiter

    Cursor["鍏夋爣 / 鑷畾涔夋ā寮忕姸鎬?]
    Context["鎺у埗涓婁笅鏂?br/>甯у熀鍑嗐€佷唬闄呫€佽緭鍏ョ邯鍏?]
    Cursor -. 鐘舵€?.-> Normalize
    Context -. 闄勭潃鍒?.-> Normalize

    classDef input fill:#DCFCE7,stroke:#16A34A,color:#0F172A
    classDef intent fill:#DBEAFE,stroke:#2563EB,color:#0F172A
    classDef state fill:#F1F5F9,stroke:#64748B,color:#0F172A,stroke-dasharray:4 3
    classDef control fill:#FFEDD5,stroke:#EA580C,color:#0F172A

    class Human,Raw,QtEvents,Script,Capture input
    class Normalize,Intent,Dispatch intent
    class Cursor,Context state
    class Arbiter control

```

