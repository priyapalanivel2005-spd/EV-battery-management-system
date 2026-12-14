# System Architecture & Operational Workflow Diagrams

> **Printable Google Drive / Offline PDF Package:** [EV_BMS_Architecture_and_Workflow.pdf](EV_BMS_Architecture_and_Workflow.pdf)

---

## 1. End-to-End System Architecture Diagram

![End-to-End System Architecture Diagram](diagrams/01_system_architecture_diagram.png)

- **Wokwi ESP32 Hardware Layer:** Reads 4S ADC1 cell voltages (`VP/36`, `VN/39`, `34`, `35`) and pack load current (`D32`), fault switches (`D25` Wi-Fi outage, `D26` relay jam, `D27` ADC freeze), operator push buttons (`D14` ACK/clear, `D13` LCD page), closed-loop relay feedback (`D18` drive / `D19` NO feedback), `20x4` I2C LCD (`D21`/`D22 @ 0x27`), and status LEDs (`D4`, `D5`, `D2`, `D15`).
- **Modular C99 Engine (`50 ms` Loop):** Runs decoupled modules controlled by a single compile-time cell count (`#define BMS_NUM_CELLS 4..16` in `bms_config.h`) across Task 2 signal filtering (`safety_relay.c`), Task 1 BMS analysis (`bms_engine.c`), Task 4 deterministic FSM (`fault_fsm.c`), Task 3 flicker-free diff LCD (`lcd_engine.c`), and Tasks 5 & 6 telemetry/risk (`telemetry_queue.c`).
- **Cloud & Persistent Visualization:** Streams telemetry over `broker.emqx.io` (`TCP:1883` <-> `WSS:8084`) with retained topics (`/state`, `/history`, `/faults`) to the zero-backend GitHub Pages Enterprise Dashboard while pushing synchronized updates (`V0–V29`) to Blynk Cloud (`TMPL3k8fZdOMx`).

---

## 2. Deterministic Main Loop & Protection Workflow Diagram

![Deterministic Main Loop & Protection Workflow Diagram](diagrams/02_workflow_diagram.png)

1. **Zero-Delay Scheduling:** Between `50 ms` ticks, `loop()` continuously executes non-blocking Wi-Fi, MQTT, and Blynk reconnection state machines (`step_network_fsm()`), Serial CLI parsing, and the automated stress sequencer.
2. **Safety-First Signal Path:** Every `50 ms`, raw ADC1 samples pass through OOR (`<2.15 V` or `>4.45 V`), ADC conversion stall (`adc_conv_seq` freeze), and 8-sample `Median + MAD` filtering to separate genuine coherent load steps (`|ΔI| >= 4.0 A`) from single-cell noise spikes (`> 6 * MAD`).
3. **Closed-Loop Actuation & Telemetry:** Task 1 computes cell extremes, OCV+IR SoC, OLS trend, and adaptive limits; Tasks 2 & 4 run onset/clear debounce, hysteresis, and anti-chatter relay dwell (`1200 ms`); Task 5 publishes live or buffers offline; Task 3 renders changed LCD slices `@ 250 ms` (or overrides immediately on `FAILSAFE` / `SHUTDOWN`).

---

## 3. Task 4 Fault State Machine & Structured Recovery Diagram

![Task 4 Fault State Machine & Structured Recovery Diagram](diagrams/03_fault_state_machine_diagram.png)

- **Deterministic Enum States:** `NORMAL (0)`, `DEGRADED (1)`, `FAILSAFE (2)`, and latched `SHUTDOWN (3)` evaluated via explicit transition lookup table (`kFsmTransitionTable[]`).
- **Fault Source Isolation:** Every active and historical fault identifies its isolated source (`NONE`, `CELL`, `RELAY`, `COMM`, `ADC`) and logs `{seq, timestamp_ms, prev_state, new_state, fault_id, source, detail}`.
- **Structured Verification (`FAILSAFE -> DEGRADED`):** Recovery enforces `REC_COOLDOWN` (`2.5 s`) -> `REC_VERIFY_SENSORS` (`10` clean ticks) -> `REC_VERIFY_RELAY` (`300 ms` physical NO feedback match), followed by `2.0 s` stability hold in `DEGRADED` before returning to `NORMAL`.

---

## 4. Offline Queue & Persistent Dashboard Continuity Flow

![Event-Driven Telemetry, Offline FIFO Queue & Persistent Continuity](diagrams/04_offline_queue_continuity_diagram.png)

- **Event Gate (`LIVE`):** Transmits only on FSM/fault/relay edges, cell changes `>= 25 mV`, current shifts `>= 1.0 A`, imbalance shifts `>= 10 mV`, risk delta `>= 5`, or an `8 s` heartbeat.
- **Chronological FIFO Outage Replay (`QUEUED`):** When `sw_wifi` or real connectivity drops, snapshots are stored in a fixed `32-slot` FIFO circular queue and drained oldest-first `@ 4 pkt/sec` tagged `"mode": "QUEUED"` upon non-blocking reconnect.
- **Zero-Data-Loss Web Continuity:** Retained MQTT snapshots (`/state`, `/history`, `/faults`) combine with browser `localStorage` caching so reopening the GitHub Pages dashboard preserves historical trends and transitions smoothly to **LIVE** once Wokwi streams.
