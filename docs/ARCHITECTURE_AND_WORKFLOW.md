# System Architecture & Operational Workflow Diagrams

## 1. End-to-End System Architecture Diagram

```mermaid
flowchart LR
    subgraph WOKWI["Wokwi ESP32 Hardware Layer"]
        POTS["Cell 1..4 Pots (ADC1: VP,VN,34,35)\n+ Load Current Pot (D32)"]
        SW["Fault/Outage Switches\n(D25 WiFi, D26 Relay, D27 ADC)"]
        BTN["Operator Buttons\n(D14 Ack/Clear, D13 Page)"]
        REL["Protection Relay (D18 Drive)\n& Closed-Loop Feedback (D19)"]
        LCD["20x4 I2C LCD (D21/D22 @ 0x27)"]
        LEDS["Status LEDs (D4,D5,D2,D15)"]
    end

    subgraph FIRMWARE["Modular C99 Engine (50 ms Deterministic Loop)"]
        FILT["Task 2: Safety Filter\n(Median/MAD, OOR, Freeze, Load-Step vs Noise)"]
        BMS["Task 1: BMS Engine (4..16S)\n(Min/Max, SoC, C-Rate, OLS Trend, Adaptive Limits)"]
        FSM["Task 4: Fault State Machine\n(NORMAL/DEGRADED/FAILSAFE/SHUTDOWN\n+ Isolation + Structured Recovery)"]
        LCDENG["Task 3: Flicker-Free LCD Engine\n(Shadow-Buffer Diff + Fault Override)"]
        TEL["Task 5/6: Event Telemetry & Analytics\n(32-Slot FIFO Queue, Risk Score, Advice)"]
    end

    subgraph CLOUD["Cloud & Persistent Visualization"]
        MQTT["EMQX MQTT Broker\nTCP:1883 <-> WSS:8084\n(Live + Retained State/History/Faults)"]
        BLYNK["Blynk Cloud\n(Virtual Pins V0-V27)"]
        PAGES["GitHub Pages Custom Dashboard\n(Chart.js + LocalStorage + Remote Cmds)"]
    end

    POTS --> FILT
    SW --> FILT
    BTN --> FSM
    BTN --> LCDENG
    FILT -->|"Sanitized Cells & Current"| BMS
    FILT -->|"Anomaly Flags"| FSM
    BMS -->|"Imbalance, SoC, Adaptive Limits"| FSM
    FSM -->|"Relay Command + Dwell/Debounce"| REL
    REL -->|"Physical NO Feedback"| FILT
    FSM --> LEDS
    BMS --> LCDENG
    FSM --> LCDENG
    TEL --> LCDENG
    LCDENG -->|"Changed Slices Only"| LCD
    BMS --> TEL
    FSM --> TEL
    FILT --> TEL
    TEL -->|"Event-Driven / FIFO Drain"| MQTT
    TEL -->|"Non-Blocking Blynk.run()"| BLYNK
    MQTT <-->|"WSS Telemetry, Retained Sync & Cmds"| PAGES
```

---

## 2. Deterministic Main Loop & Protection Workflow Diagram

```mermaid
flowchart TD
    START([Boot Setup: ADC1, I2C LCD, FSM=NORMAL, Non-Blocking WiFi]) --> LOOP{50 ms Tick Due?}
    LOOP -- No --> NET["Step Non-Blocking Network FSM\n& Poll Serial CLI / Stress Sequencer"] --> LOOP
    LOOP -- Yes --> SAMPLE["Sample ADC1 Cells, Load Current,\nSwitches, Buttons & Relay NO Feedback"]
    SAMPLE --> FILTER["Task 2: Statistical Window Filter\n- Check OOR (<2.15V or >4.45V)\n- Check ADC Freeze / Sequence Stall\n- Compare Cell Step vs Current Step\n  * Coherent -> Genuine Load Step\n  * Isolated -> Noise Spike (Median Clamp)"]
    FILTER --> BMSUPD["Task 1: BMS Engine Update\n- Weakest/Strongest Cell & dV\n- OCV+IR SoC & C-Rate\n- Adaptive Warn/Crit Thresholds\n- OLS Imbalance Slope Trend"]
    BMSUPD --> SAFETY["Task 2 & 4: Debounce, Hysteresis & FSM Step\n- Evaluate OV/UV/OC/Imb/OOR/Freeze/RelayFB\n- Lookup Deterministic Transition Table\n- Run Structured Recovery if FAILSAFE\n- Apply Anti-Chatter Relay Dwell Lock"]
    SAFETY --> ACT["Drive Physical Relay (D18) & LEDs"]
    ACT --> TELEM{"Task 5: Meaningful Change\nor Heartbeat Due?"}
    TELEM -- Yes --> ONLINE{"Wi-Fi & Cloud\nOnline?"}
    ONLINE -- Yes --> PUB["Publish LIVE JSON + Retained State/History/Faults\n& Drain Offline FIFO Queue (QUEUED Mode)"]
    ONLINE -- No --> ENQ["Push Snapshot to 32-Slot\nOffline FIFO Ring Buffer"]
    TELEM -- No --> DRAIN{"Online & Queue\nNon-Empty?"}
    DRAIN -- Yes --> PUB
    DRAIN -- No --> LCDSTEP
    PUB --> LCDSTEP
    ENQ --> LCDSTEP
    LCDSTEP["Task 3: Flicker-Free LCD Engine\n- Critical Fault? -> Immediate Fault Screen\n- Else Rotate Pages @ 3.5s, Diff @ 250ms"] --> LOOP
```

---

## 3. Task 4 Fault State Machine & Structured Recovery Diagram

```mermaid
stateDiagram-v2
    [*] --> NORMAL: Boot Init

    NORMAL --> DEGRADED: Imbalance Warn / Transient Noise / Comm Loss
    NORMAL --> FAILSAFE: Cell OV/UV/OC, Crit Imbalance, ADC Freeze/OOR, Relay Mismatch
    NORMAL --> SHUTDOWN: Welded Relay (Fatal)

    DEGRADED --> NORMAL: Fault Cleared + 2.0s Stability Hold
    DEGRADED --> FAILSAFE: Critical Fault Detected
    DEGRADED --> SHUTDOWN: Welded Relay / Repeated Escalation

    FAILSAFE --> SHUTDOWN: >=3 Failsafes in 60s OR Welded Relay
    FAILSAFE --> DEGRADED: Structured Verification Passed\n(1. 2.5s Cooldown -> 2. 10 Clean Sensor Ticks -> 3. Relay Feedback Match)

    SHUTDOWN --> FAILSAFE: Fault Physically Cleared + Operator ACK\n(Enters Verification Recovery)
```

---

## 4. Offline Queue & Persistent Dashboard Continuity Flow

```text
[Wokwi Online] --(Event Delta)--> Publish "mode":"LIVE" ----> bms/<ch>/telemetry
                                   Update Retained Snapships -> bms/<ch>/state, history, faults
                                                                        |
                                                                        v
[Wi-Fi Outage] --(No Cloud)-----> Push to 32-Slot FIFO Ring             | (Opened Days Later)
                                   (Chronological Order Preserved)      v
                                                               [GitHub Pages Dashboard]
[Wi-Fi Restored] ----------------> Drain FIFO @ 4 pkt/sec              |
   (Non-Blocking FSM)              Publish "mode":"QUEUED" ------------>+--> Merges Retained + LocalStorage
                                   Update Live Stream & Charts          +--> Switches to LIVE automatically
```

