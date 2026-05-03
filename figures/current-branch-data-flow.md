# Current Branch Data Flow

Data-flow view for branch `codex/p0-d3d-lock-decouple-20260430_221305`, focused on the realtime video, AI vision, manual input, AI aim, and control-socket paths reflected by the current workspace.

```mermaid
flowchart LR
    android["Android scrcpy server<br/>screen capture + UHID touch"]
    adb["ADB tunnel<br/>video sockets + control socket"]

    subgraph desktop["QtScrcpy desktop client"]
        subgraph streams["Video receive and decode"]
            demux_ui["UI video Demuxer<br/>ui-video stream"]
            decoder_ui["Decoder<br/>D3D11VA zero-copy when available"]
            lease_ui["GpuVideoFrame<br/>VideoFrameLease keeps AVFrame alive"]
            demux_ai["Hidden AI video Demuxer<br/>ai-video stream"]
            decoder_ai["AI Decoder<br/>video-only device"]
            lease_ai["GpuVideoFrame<br/>VideoFrameLease keeps AVFrame alive"]
        end

        subgraph ui_thread["Projection / GUI thread"]
            videoform["VideoForm<br/>projection, overlay, lifecycle"]
            overlay["AI overlay widget<br/>display-only feedback"]
            panel["AI floating panel<br/>settings, triggers, probes"]
        end

        subgraph ai_ingest["AI vision worker side"]
            gpu_ingest["AiVisionObserver::onGpuFrame<br/>latest-frame mailbox"]
            preprocess["D3D/CUDA/ORT/TensorRT<br/>preprocess + inference"]
            tracker["AiTrackTracker<br/>tracked detections"]
            bridge["AiCoordinateBridge<br/>AI stream space to control space"]
        end

        subgraph ai_control["AiControlThread"]
            hub["AiRecognitionStateHub<br/>latest-state coalesced fanout"]
            selector["AiTargetSelector<br/>same-person target choice"]
            runtime["AiControlRuntime<br/>lock + alpha-beta screen-error state"]
            loop["AiAimControlLoop<br/>high-rate aim timer"]
            driver["AiAimTouchDriver<br/>PID viewDeltaNorm + session id"]
        end

        subgraph manual_path["Manual / script input path"]
            raw_input["RawInputService<br/>hidden HWND raw mouse"]
            manual_plane["ManualControlPlane<br/>ScriptInputThread + ControlSemanticsContext"]
            snapshots["Mouse/Wheel/Key snapshots<br/>no raw Qt event pointers"]
        end

        subgraph control_plane["Per-device control plane"]
            device["Device<br/>coalesces raw deltas + AI view deltas"]
            controller_thread["qsc-control-serial thread"]
            controller["Controller"]
            input_convert["InputConvertGame<br/>free-look, keymap, AI relay finger"]
            socket_thread["qsc-control-socket-serial thread<br/>batched write drain"]
        end

        logs["Gated diagnostics<br/>video_latency / ai_status / ai_control / transport_probe"]
    end

    android -->|"H264/H265 frames"| adb
    adb -->|"ui-video"| demux_ui
    adb -->|"hidden ai-video"| demux_ai
    demux_ui --> decoder_ui --> lease_ui
    demux_ai --> decoder_ai --> lease_ai

    lease_ui -->|"observer fanout; latest frame for UI observers"| videoform
    lease_ai -->|"decoder-thread observer when accepted"| gpu_ingest
    lease_ui -.->|"optional AI observer in single-stream mode"| gpu_ingest

    gpu_ingest -->|"latest accepted frame"| preprocess --> tracker --> bridge
    bridge -->|"AiControlSemanticPacket<br/>control-space geometry"| hub
    hub -->|"control sink"| selector --> runtime --> loop --> driver
    hub -->|"display sink, latest overlay"| overlay
    overlay --> videoform
    panel -->|"settings / trigger state"| loop
    panel -->|"profile and probe commands"| videoform

    driver -->|"IDevice::postAiViewControlDelta(delta, context, session)"| device
    raw_input -->|"scalar raw delta"| manual_plane
    snapshots --> manual_plane
    videoform -->|"script/keymap events"| manual_plane
    manual_plane -->|"manual raw delta / input snapshots<br/>with ControlSemanticsContext"| device

    device -->|"coalesced queued dispatch"| controller_thread
    controller_thread --> controller --> input_convert
    input_convert -->|"ControlMessage bytes<br/>DOWN/MOVE/UP/CANCEL order preserved"| socket_thread
    socket_thread -->|"batched control socket writes"| adb
    adb -->|"touch/control messages"| android

    decoder_ui -.-> logs
    gpu_ingest -.-> logs
    hub -.-> logs
    loop -.-> logs
    device -.-> logs
    socket_thread -.-> logs

    classDef external fill:#F8FAFC,stroke:#334155,color:#0F172A,stroke-width:1px
    classDef video fill:#DBEAFE,stroke:#2563EB,color:#0F172A,stroke-width:1px
    classDef ai fill:#EDE9FE,stroke:#7C3AED,color:#0F172A,stroke-width:1px
    classDef control fill:#FFEDD5,stroke:#EA580C,color:#0F172A,stroke-width:1px
    classDef manual fill:#DCFCE7,stroke:#16A34A,color:#0F172A,stroke-width:1px
    classDef diag fill:#F1F5F9,stroke:#64748B,color:#0F172A,stroke-width:1px,stroke-dasharray: 4 3

    class android,adb external
    class demux_ui,decoder_ui,lease_ui,demux_ai,decoder_ai,lease_ai,videoform,overlay video
    class gpu_ingest,preprocess,tracker,bridge,hub,selector,runtime,loop,driver,panel ai
    class device,controller_thread,controller,input_convert,socket_thread control
    class raw_input,manual_plane,snapshots manual
    class logs diag
```
