# Verification & Test Scenarios

This document tracks static validation, automated logic tests, and interactive Wokwi end-to-end verification scenarios across all 6 internship tasks.

---

## 1. Automated Firmware & Dashboard Validation Suite

Run locally via:
- `python tests/validate_firmware.py` — Validates C headers/sources, `extern "C"` linkage guards, `BMS_NUM_CELLS` 4S-to-16S scalability readiness, zero `delay()` inside `loop()`, `PubSubClient::setBufferSize()`, `BLYNK_TEMPLATE_ID` placement before includes, and 100% pin-mapping parity between `bms_config.h` and `diagram.json`.
- `node tests/test_dashboard.js` — Executes unit and integration tests for live telemetry ingestion, `QUEUED` replay ordering, retained history chronological merging, fault audit deduplication, risk tiers, and 16-cell rendering logic.

*(Exact observed execution outputs from the automated suite run:)*

```text
ALL STATIC FIRMWARE, WOKWI CIRCUIT, AND DASHBOARD CONTRACT CHECKS PASSED!
 - Verified 18 ESP32 ADC1/GPIO macros against diagram.json (48 wires)
 - Verified 59 DOM bindings in index.html <-> assets/app.js
 - Verified channel parity: 'elevance-bms-sim-2026'
test_adaptive_thresholds_scale_with_soc_and_crate (__main__.TestBmsAlgorithms.test_adaptive_thresholds_scale_with_soc_and_crate) ... ok
test_lcd_diff_savings_exceeds_85_percent (__main__.TestBmsAlgorithms.test_lcd_diff_savings_exceeds_85_percent) ... ok
test_ols_imbalance_trend (__main__.TestBmsAlgorithms.test_ols_imbalance_trend) ... ok

----------------------------------------------------------------------
Ran 3 tests in 0.001s

OK
ALL DASHBOARD UNIT & INTEGRATION TESTS PASSED (3/3 suites)!
```

---

## 2. End-to-End Wokwi Simulation Test Scenarios

| Scenario ID | Task(s) | Trigger Method (Hardware or CLI/Web) | Expected System & Dashboard Behavior |
| --- | --- | --- | --- |
| **TC-01** | Task 1, 3, 5, 6 | Start Wokwi with default `diagram.json` pot values | Boot in `NORMAL`; relay `CLOSED` (`D18=HIGH`, Green LED ON); LCD rotates 4 pages cleanly without flicker; Custom Dashboard switches to green **LIVE** badge. |
| **TC-02** | Task 1 | Rotate `pot1` slightly down (e.g. `3.78V -> 3.69V`) and increase `pot_load` (`5A -> 30A`) | Weakest cell flips to `C1`; $\Delta V$ increases (`~90 mV`); `adaptive_warn_mv` and `adaptive_crit_mv` increase dynamically with C-rate; OLS trend reads `INCREASING`. |
| **TC-03** | Task 2 | Send `fault load` (or click **Test Genuine Load Step**) | Current jumps `+20A` while all cells sag coherently `-0.14V`; `load_steps` increments by `+1`; **no false sensor spike fault**. |
| **TC-04** | Task 2 | Send `fault spike` (or click **Inject Sensor Spike**) | Single-channel `+0.55V` spikes occur without current step; `noise_spikes` increments; median filter clamps anomaly cleanly without corrupting SoC. |
| **TC-05** | Task 2, 3, 4 | Turn `pot1` to `>4.28V` or click **Inject Cell OV** | After 150 ms debounce, FSM transitions `NORMAL -> FAILSAFE` (`CELL_OV`, `SRC:CELL`); Relay opens (`D18=LOW`); Red LED ON; LCD **immediately overrides** to Fault Screen; Dashboard logs structured transition. |
| **TC-06** | Task 2, 4 | Return `pot1` to `3.76V` (or `ack` / `clear`) | Failsafe enters structured recovery: `COOLDOWN` (2.5s) $\rightarrow$ `VRFY_SNS` (10 clean frames) $\rightarrow$ `VRFY_REL` (300 ms relay feedback match) $\rightarrow$ `DEGRADED` (`STAB_HLD` 2s) $\rightarrow$ `NORMAL`. |
| **TC-07** | Task 2, 4 | Flip `sw_relay` RIGHT (or click **Inject Relay Jam**) | Closed-loop feedback `D19 != D18` triggers `RELAY_MISMATCH` (`SRC:RELAY`); welded open refusal escalates to latched `SHUTDOWN`; requires fault clear + `btn_clear` ACK to enter verification recovery. |
| **TC-08** | Task 2, 4 | Flip `sw_adc` RIGHT (or click **Inject ADC Freeze**) | `adc_conv_seq` stalls with zero delta for `2.5s` $\rightarrow$ trips `FAILSAFE` (`ADC_FROZEN`, `SRC:ADC`). |
| **TC-09** | Task 5, 6 | Flip `sw_wifi` RIGHT for 15s, vary pots/faults, then flip `sw_wifi` LEFT | Wi-Fi disconnects cleanly; Blue LED OFF; events queue into 32-slot FIFO (`Queue: X/32`); on reconnect, buffered events drain in order tagged `QUEUED`, then resume `LIVE`. |
| **TC-10** | Task 2, 4 | Send `stress on` (or click **Start Stress Test**) | Automated continuous fault injection cycles load steps, noise spikes, OV/UV trips, Wi-Fi outages, and recoveries with zero ESP32 watchdog resets or missed FSM transitions. |
| **TC-11** | Task 1 | Change `#define BMS_NUM_CELLS 16` in `bms_config.h` and type `scale` | Firmware compiles and scales all arrays, LCD cell sub-pages (`C01-C16`), JSON payload, and dashboard grid to 16 cells cleanly. |
| **TC-12** | Task 6 | Close browser tab, wait, and reopen GitHub Pages URL | Retained MQTT `state`, `history`, `faults` + `localStorage` hydrate charts & audit table immediately; switches to **LIVE** as soon as Wokwi runs. |

---

## 3. Observed Live Chrome End-to-End QA Results (Wokwi + GitHub Pages + Blynk)

Executed live in Google Chrome across `https://wokwi.com/projects/483317032867557377`, `https://priyapalanivel2005-spd.github.io/EV-battery-management-system/`, and `blynk.cloud` (`Modular BMS ESP32`, `TMPL3k8fZdOMx`):

- **Public Wokwi & Compilation:** Loaded publicly without login, compiled cleanly (`POST /build [200]`), connected to `Wokwi-GUEST`, `blr1.blynk.cloud:80`, and `broker.emqx.io:1883`, and booted to `NORMAL` (`~3.76–3.79 V`, `5.1 A`).
- **UI Layout & Zero Horizontal Overflow (`1440x900`):** Verified `scrollWidth = 1409 == clientWidth = 1409`, all 3 Chart.js `<canvas>` charts rendered inside the full-width `Historical Trends` card (`clipsOutsideParent: false`), Operator Controls aligned in 2 rows of 7, Audit Table contained inside its card, and `0` JS console errors.
- **Task 1 & 3 (`Next LCD Page`):** Remote command advanced Wokwi LCD from `P1/4` to `P2/4`; telemetry reported `Pack Voltage: 15.09 V`, `SoC: 78.8%`, `Health: 92%`, `Risk: 8 LOW`, `Weakest: C1 (3.757 V)`, `Strongest: C3 (3.790 V)`, `dV: 32.4 mV`, `Adaptive Warn: 54.1 mV`, `Adaptive Crit: 109.6 mV`.
- **Task 2 (`Test Genuine Load Step` vs `Inject Sensor Spike`):**
  - `Test Genuine Load Step`: `Genuine Load Steps: 0 -> 1`, `Load: 5.1 A -> 26.5 A (2.65 C)`, `Adaptive Warn` widened `54.1 -> 110.7 mV`, `Adaptive Crit` widened `109.6 -> 198.3 mV`, `Pack V` sagged to `14.53 V`, `Noise Filtered: 0`, FSM stayed `NORMAL`.
  - `Inject Sensor Spike`: `Noise Filtered` incremented `0 -> 6` (`30` total), SoC remained protected (`78.9%`), recovered cleanly via `Ack / Clear & Recover` to `NORMAL`.
- **Tasks 2, 3 & 4 (`Inject Cell OV`, `Inject ADC Freeze`, `Inject Relay Jam` & Structured Recovery):**
  - `Inject Cell OV`: `C1: 4.339 V`, `dV: 574.3 mV`, FSM entered `FAILSAFE (CELL_OV, Src: CELL)`, Relay `TRIPPED`, Wokwi LCD immediately overrode to `! CRITICAL FAULT !`; recovery followed `COOLDOWN -> VRFY_SNS -> VRFY_REL -> DEGRADED (STAB_HLD) -> NORMAL`.
  - `Inject ADC Freeze` & `Inject Relay Jam`: Isolated `ADC` (`ADC_FROZEN`) and `RELAY` (`RELAY_MISMATCH`) sources, escalated cleanly to `SHUTDOWN`, and recovered cleanly through `FAILSAFE -> DEGRADED -> NORMAL`.
- **Task 5 (`Simulate Wi-Fi Outage` + `wifi on` Replay):** Disconnected Wi-Fi (`COMM_OFFLINE`), buffered events offline (`Queue: 9/32`), reconnected non-blockingly on `wifi on`, drained `QUEUED` packets in order (`Queued Replayed: 32 -> 40`), and resumed `LIVE`.
- **Task 6 (Persistence & Live Blynk):** Dashboard reload immediately hydrated all `22` audit rows and `120` chart points (`0` console errors); Blynk Console (`Modular BMS ESP32`) showed **Online** with matching live metrics (`15.09 V`, `78.75%`, `Health 87%`, `Risk 13`, `NORMAL`, `Cells 3.76/3.78/3.79/3.76 V`, `Imbalance 32.38 mV`, `Uptime 00:02:35`) and live chart.
