# System Architecture & Workflow Diagrams

Visual diagrams illustrating the complete modular ESP32 BMS architecture, deterministic non-blocking execution loop, Task 4 fault state machine, and offline telemetry queue continuity:

1. **[01_system_architecture_diagram.png](01_system_architecture_diagram.png)** — Three-layer End-to-End Architecture across Wokwi ESP32 GPIOs/ADC1, 50 ms Modular C99 Firmware (Tasks 1–6), EMQX MQTT (`TCP:1883` / `WSS:8084`), Blynk Cloud (`V0–V29`), and Persistent GitHub Pages Dashboard.
2. **[02_workflow_diagram.png](02_workflow_diagram.png)** — Deterministic `50 ms` (20 Hz) Zero-Delay Main Loop, Non-Blocking Network FSM, Statistical Median/MAD Load-Step vs Noise Filter, Fault FSM Relay Actuation, and Diff LCD Engine.
3. **[03_fault_state_machine_diagram.png](03_fault_state_machine_diagram.png)** — Task 4 Four-State Fault Machine (`NORMAL`, `DEGRADED`, `FAILSAFE`, `SHUTDOWN`), Source Isolation (`CELL`, `RELAY`, `COMM`, `ADC`), and 3-Stage Recovery Verification Pipeline.
4. **[04_offline_queue_continuity_diagram.png](04_offline_queue_continuity_diagram.png)** — Event-Driven Live Emission, 32-Slot Chronological Offline FIFO Buffering, Non-Blocking Reconnect Drain (`mode: "QUEUED"`), and Retained Cloud + `localStorage` Continuity.

> Printable PDF bundle: **[../EV_BMS_Architecture_and_Workflow.pdf](../EV_BMS_Architecture_and_Workflow.pdf)**
