# Enterprise Modular Battery Management System (BMS) — ESP32 Wokwi + Live Cloud Dashboard

**Author:** Priyadharshini  
**GitHub Repository:** https://github.com/priyapalanivel2005-spd/EV-battery-management-system  
**Live Web Dashboard (GitHub Pages):** https://priyapalanivel2005-spd.github.io/EV-battery-management-system/  
**Wokwi Simulation Project:** https://wokwi.com/projects/483317032867557377  

An integrated, non-blocking, production-structured **Embedded Systems & IoT Battery Management System** built in modular C99/Arduino for **ESP32 (Wokwi Simulator)**, paired with **Blynk IoT** and a zero-backend **GitHub Pages Enterprise Analytics Dashboard** connected over secure MQTT WebSockets (`WSS`) with retained cloud state & browser persistence.

---

## Key Capabilities Across All 6 Internship Tasks

1. **Modular Battery Management Engine (`bms_engine.c` / `bms_engine.h`)**
   - Single compile-time constant `#define BMS_NUM_CELLS 4` in `bms_config.h` scales all arrays, analysis structs, LCD paging, safety loops, and JSON telemetry seamlessly from **4 cells to 16 cells**.
   - Continuously tracks weakest/strongest cell index & voltage, pack voltage, OCV+IR-compensated SoC, discharge C-rate, voltage imbalance ($\Delta V$), and OLS linear regression imbalance slope (`INCREASING`, `DECREASING`, `STABLE`).
   - Computes **adaptive warning and critical imbalance thresholds** dynamically from State of Charge (SoC) and discharge C-rate.

2. **Non-Blocking Protection Relay & Statistical Anomaly System (`safety_relay.c` / `safety_relay.h`)**
   - 100% `millis()`-driven non-blocking execution (zero `delay()` calls).
   - Anti-chatter protection relay control with distinct hysteresis trip/clear levels, fault onset/clear debounce timers, and minimum contactor dwell time (`RELAY_MIN_DWELL_MS`).
   - Detects frozen ADC readings, out-of-range taps (`<2.15V` or `>4.45V`), unrealistic step jumps, and closed-loop relay feedback mismatches.
   - Uses a sliding-window **Median + MAD (Median Absolute Deviation)** filter combined with multi-cell current-correlated step analysis to **distinguish genuine rapid load changes from sensor noise spikes**.

3. **Flicker-Free 20x4 I2C LCD Engine (`lcd_engine.c` / `lcd_engine.h`)**
   - Shadow-buffer character-slice diff engine updates **only changed characters** over I2C (zero `lcd.clear()` during runtime, >85% I2C traffic savings).
   - Auto-rotates cleanly across **4 non-blocking pages** (Pack Overview, Cell Voltages & Adaptive Limits, Safety/FSM/Relay, Wi-Fi/MQTT/Queue Health).
   - Immediately overrides normal rotation with a dedicated **Critical Fault Screen** whenever FSM enters `FAILSAFE` or `SHUTDOWN`, locking until fault clearance.

4. **Deterministic Fault State Machine & Structured Recovery (`fault_fsm.c` / `fault_fsm.h`)**
   - Explicit enum & lookup transition table over `NORMAL`, `DEGRADED`, `FAILSAFE`, and `SHUTDOWN`.
   - Isolates fault sources (`NONE`, `CELL`, `RELAY`, `COMM`, `ADC`) and logs every transition in a structured ring buffer (`seq`, `timestamp_ms`, `prev_state`, `new_state`, `fault_id`, `fault_source`, `detail`).
   - Enforces structured multi-stage `FAILSAFE` verification recovery (`COOLDOWN_WAIT` $\rightarrow$ `VERIFY_SENSORS` $\rightarrow$ `VERIFY_RELAY` $\rightarrow$ `DEGRADED_HOLD` $\rightarrow$ `NORMAL`) and escalates repeated/welded faults to latched `SHUTDOWN`.

5. **Event-Driven Telemetry, Offline FIFO Queue & Live Dashboard (`telemetry_queue.c` / `sketch.ino`)**
   - Emits packets only on meaningful parameter deltas, state edges, or low-rate keepalive heartbeats.
   - Buffers missed packets into a fixed 32-slot chronological FIFO queue during Wi-Fi/cloud outages and replays them in order (`mode: "QUEUED"`) upon non-blocking reconnect.
   - Monitors Wi-Fi RSSI quality and supports both **Blynk Cloud** (`V0–V29`) and the **Custom GitHub Pages Dashboard**.

6. **Enterprise Analytics, Risk Scoring & Persistent GitHub Pages Dashboard (`index.html`, `assets/`)**
   - Computes composite Risk Score (`0–100`), Overall Battery Health (`%`), human-readable operator recommendations, time-series charts, and structured fault audit tables.
   - Uses **MQTT Retained Messages** (`state`, `history`, `faults`) + `localStorage` so opening the GitHub Pages site even after long periods immediately renders historical context and resumes **LIVE** streaming automatically as soon as Wokwi runs.

---

## Repository Folder Structure

```text
EV-battery-management-system/
├── .gitignore
├── index.html                        # Custom Live & Persistent Enterprise Web Dashboard (GitHub Pages Root)
├── assets/
│   ├── styles.css                    # Responsive Dark Industrial UI Theme
│   └── app.js                        # WSS MQTT Client, Retained + LocalStorage Hydration, Chart.js Analytics
├── firmware/
│   └── bms_esp32/
│       ├── bms_config.h              # Compile-time BMS_NUM_CELLS (4..16), pins, thresholds, timings
│       ├── bms_engine.h / .c         # Task 1: Modular cell analysis, SoC, OLS trend, adaptive thresholds
│       ├── fault_fsm.h / .c          # Task 4: 4-state FSM, transition table, isolation, structured recovery
│       ├── safety_relay.h / .c       # Task 2: Non-blocking safety, hysteresis, debounce, MAD noise filter
│       ├── lcd_engine.h / .c         # Task 3: Shadow-buffered diff LCD engine + fault screen override
│       ├── telemetry_queue.h / .c    # Task 5 & 6: Event detector, 32-slot FIFO queue, risk/advice, JSON
│       ├── sketch.ino                # ESP32 HAL, ADC1 sampling, non-blocking Wi-Fi/MQTT/Blynk, CLI
│       ├── diagram.json              # Complete Wokwi ESP32 + 20x4 I2C LCD + Relay + Pots + Switches
│       ├── libraries.txt             # LiquidCrystal_I2C, PubSubClient, Blynk
│       └── wokwi.toml                # Wokwi CLI / project config
├── docs/
│   ├── EV_BMS_Complete_Project_Report.pdf        # Printable PDF report with diagrams & screenshots
│   ├── EV_BMS_Architecture_and_Workflow.pdf      # Printable 4-page Architecture, Workflow & FSM PDF
│   ├── PROJECT_REPORT.md             # Full technical report & 4-to-16 cell scalability analysis
│   ├── ARCHITECTURE_AND_WORKFLOW.md  # System architecture & operational workflow diagrams (Visual PNGs)
│   ├── WOKWI_CIRCUIT_AND_SETUP.md    # Exact pin-by-pin text wiring diagram, Wokwi, Blynk & Pages guide
│   ├── BUG_LOG.md                    # Mandatory Bug Log
│   ├── ASSUMPTIONS.md                # Mandatory Assumptions Document
│   ├── SELF_ATTESTATION.md           # Mandatory Self-Attestation Checklist
│   ├── VERIFICATION_EVIDENCE.md      # Test Scenarios, Stress Results & Evidence
│   ├── diagrams/                     # High-resolution Architecture, Workflow, FSM & Continuity PNGs
│   │   ├── README.md
│   │   ├── 01_system_architecture_diagram.png
│   │   ├── 02_workflow_diagram.png
│   │   ├── 03_fault_state_machine_diagram.png
│   │   └── 04_offline_queue_continuity_diagram.png
│   └── screenshots/                  # Verified Wokwi, GitHub Pages & Blynk screenshots
│       ├── README.md                 # Screenshot gallery & verification captions
│       ├── 01_wokwi_normal_operation.png
│       ├── 02_wokwi_failsafe_lcd_override.png
│       ├── 03_web_dashboard_live_overview.png
│       ├── 04_web_dashboard_analytics_audit.png
│       └── 05_blynk_enterprise_dashboard_live.png
├── tests/
│   ├── validate_firmware.py          # Static C/pinout/scalability/contract validator (4S & 16S)
│   ├── test_algorithms.py            # C99 unit & stress verification suite (Tasks 1–6 & 16S scaling)
│   └── test_dashboard.js             # Automated Node.js unit/integration tests for dashboard state & replay
└── README.md
```

---

## Quick Start

1. **Run Wokwi ESP32 Simulation**: Open the live [Wokwi Simulation Project](https://wokwi.com/projects/483317032867557377), or import `firmware/bms_esp32/` using [docs/WOKWI_CIRCUIT_AND_SETUP.md](docs/WOKWI_CIRCUIT_AND_SETUP.md).
2. **Host / Open Custom Dashboard on GitHub Pages**:
   - Deployed from the `main` branch (`/(root)`) via **Settings -> Pages**.
   - Open [https://priyapalanivel2005-spd.github.io/EV-battery-management-system/](https://priyapalanivel2005-spd.github.io/EV-battery-management-system/) — it connects immediately to your running Wokwi simulation over `wss://broker.emqx.io:8084/mqtt` on channel `elevance-bms-sim-2026`.
3. **(Optional) Connect Blynk Mobile/Web App**:
   - Paste your `BLYNK_TEMPLATE_ID`, `BLYNK_TEMPLATE_NAME`, and `BLYNK_AUTH_TOKEN` at the top of `firmware/bms_esp32/sketch.ino` and configure Virtual Pins `V0–V29` per [docs/WOKWI_CIRCUIT_AND_SETUP.md](docs/WOKWI_CIRCUIT_AND_SETUP.md).

---

## Documentation Index

- [Complete Project Report (Markdown)](docs/PROJECT_REPORT.md) | [Printable PDF](docs/EV_BMS_Complete_Project_Report.pdf)
- [System Architecture & Workflow Diagrams (Markdown)](docs/ARCHITECTURE_AND_WORKFLOW.md) | [Printable PDF](docs/EV_BMS_Architecture_and_Workflow.pdf)
  - [End-to-End System Architecture Diagram](docs/diagrams/01_system_architecture_diagram.png)
  - [Deterministic Main Loop & Protection Workflow Diagram](docs/diagrams/02_workflow_diagram.png)
  - [Task 4 Fault State Machine & Recovery Diagram](docs/diagrams/03_fault_state_machine_diagram.png)
  - [Offline FIFO Queue & Cloud Continuity Diagram](docs/diagrams/04_offline_queue_continuity_diagram.png)
- [Wokwi Manual Circuit Diagram & Deployment Guide](docs/WOKWI_CIRCUIT_AND_SETUP.md)
- [Bug Log](docs/BUG_LOG.md)
- [Assumptions Document](docs/ASSUMPTIONS.md)
- [Self-Attestation Checklist](docs/SELF_ATTESTATION.md)
- [Verification & Test Evidence](docs/VERIFICATION_EVIDENCE.md)
- [Live Dashboard & Simulation Screenshots](docs/screenshots/README.md)
  - [Wokwi Normal State & LCD](docs/screenshots/01_wokwi_normal_operation.png)
  - [Wokwi Critical Fault Override](docs/screenshots/02_wokwi_failsafe_lcd_override.png)
  - [GitHub Pages Live Overview](docs/screenshots/03_web_dashboard_live_overview.png)
  - [GitHub Pages Analytics & Audit Log](docs/screenshots/04_web_dashboard_analytics_audit.png)
  - [Blynk Enterprise Dashboard Online](docs/screenshots/05_blynk_enterprise_dashboard_live.png)

