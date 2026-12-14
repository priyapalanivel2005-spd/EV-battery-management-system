# Wokwi Manual Circuit Diagram & End-to-End Setup Guide

This guide provides the **exact, error-free text circuit diagram** so you can build the circuit manually in Wokwi (or load `firmware/bms_esp32/diagram.json`), configure all required firmware tabs and libraries, optionally connect Blynk 2.0, and host the live Custom Web Dashboard on GitHub Pages.

---

## 1. Bill of Materials (Wokwi Components)

| Qty | Wokwi Component Type | Component ID | Purpose |
| --- | --- | --- | --- |
| 1 | ESP32 DevKit v1 (`wokwi-esp32-devkit-v1`) | `esp` | Main MCU (`Wokwi-GUEST` Wi-Fi + ADC1 + I2C + GPIO) |
| 1 | LCD 20x4 I2C (`wokwi-lcd2004`, `pins: "i2c"`, `0x27`) | `lcd1` | Flicker-free 4-page telemetry & critical fault override display |
| 4 | Potentiometer (`wokwi-potentiometer`) | `pot1`–`pot4` | Cell 1 to Cell 4 voltage simulation (`2.00V – 4.55V`) |
| 1 | Potentiometer (`wokwi-potentiometer`) | `pot_load` | Discharge load current simulation (`0.0A – 40.0A`, `0–4C`) |
| 1 | Relay Module (`wokwi-relay-module`, default `npn`) | `relay1` | Main pack protection contactor with physical closed-loop NO feedback |
| 3 | Slide Switch (`wokwi-slide-switch`) | `sw_wifi`, `sw_relay`, `sw_adc` | Hardware fault & outage injection switches |
| 2 | Push Button (`wokwi-pushbutton`) | `btn_clear`, `btn_page` | Operator Fault Ack/Clear & Manual LCD Page Cycle |
| 4 | LEDs (`green`, `yellow`, `red`, `blue`) | `led_norm`, `led_deg`, `led_flt`, `led_wifi` | Visual FSM & Wi-Fi link indicators |
| 4 | 220 Ω Resistors (`wokwi-resistor`) | `r_norm`, `r_deg`, `r_flt`, `r_wifi` | Current limiting for LEDs |

> **Important Hardware Design Note:** All 5 potentiometers use **ESP32 ADC1 pins ONLY (`VP`, `VN`, `D34`, `D35`, `D32`)**. ESP32 ADC2 pins conflict with the Wi-Fi driver when Wi-Fi is active; keeping all analog sensors on ADC1 guarantees zero ADC/Wi-Fi conflicts.

---

## 2. Complete Pin-by-Pin Text Wiring Table

### A. 20x4 I2C LCD (`lcd1` — Address `0x27`, `"pins": "i2c"`)
| LCD Pin | ESP32 Pin | Wire Color | Function |
| --- | --- | --- | --- |
| `lcd1:VCC` | `esp:VIN` | Red | 5V USB power rail |
| `lcd1:GND` | `esp:GND.1` | Black | Ground |
| `lcd1:SDA` | `esp:D21` | Green | Hardware I2C Data (GPIO 21) |
| `lcd1:SCL` | `esp:D22` | Blue | Hardware I2C Clock (GPIO 22) |

### B. Battery Cell & Load Current Potentiometers (`ADC1` Channels)
> Set initial knob positions around ~70% (`value: "705"`..`"718"` in `diagram.json`) for cells (~3.76V–3.79V) and ~13% (`"130"`) for load (~5.0A) to start in `NORMAL` state.

| Component | Pin | ESP32 Pin | Function / Mapping |
| --- | --- | --- | --- |
| `pot1` (Cell 1) | `VCC` / `GND` / `SIG` | `esp:3V3` / `esp:GND.2` / `esp:VP` | GPIO 36 (`ADC1_CH0`), `2.00V–4.55V` |
| `pot2` (Cell 2) | `VCC` / `GND` / `SIG` | `esp:3V3` / `esp:GND.2` / `esp:VN` | GPIO 39 (`ADC1_CH3`), `2.00V–4.55V` |
| `pot3` (Cell 3) | `VCC` / `GND` / `SIG` | `esp:3V3` / `esp:GND.2` / `esp:D34` | GPIO 34 (`ADC1_CH6`), `2.00V–4.55V` |
| `pot4` (Cell 4) | `VCC` / `GND` / `SIG` | `esp:3V3` / `esp:GND.2` / `esp:D35` | GPIO 35 (`ADC1_CH7`), `2.00V–4.55V` |
| `pot_load` (Current) | `VCC` / `GND` / `SIG` | `esp:3V3` / `esp:GND.2` / `esp:D32` | GPIO 32 (`ADC1_CH4`), `0.0A–40.0A` |

**Potentiometer Voltage Zones (`pot1`–`pot4`):**
- `< 2.15V` (turned near minimum): **ADC Out-of-Range Fault** (`FAULT_ADC_OUT_OF_RANGE`, Source: `ADC`)
- `2.15V – 2.80V`: **Cell Undervoltage Trip** (`FAULT_CELL_UNDERVOLTAGE`, Source: `CELL`)
- `2.80V – 4.25V`: **Normal Li-ion Operating Band** (adaptive imbalance limits checked live)
- `4.25V – 4.45V`: **Cell Overvoltage Trip** (`FAULT_CELL_OVERVOLTAGE`, Source: `CELL`)
- `> 4.45V` (turned near maximum): **ADC Out-of-Range Fault** (`FAULT_ADC_OUT_OF_RANGE`, Source: `ADC`)

### C. Protection Relay Module (`relay1`, `"transistor": "npn"` Active-HIGH)
| Relay Pin | ESP32 Pin | Function |
| --- | --- | --- |
| `relay1:VCC` | `esp:VIN` | 5V coil power |
| `relay1:GND` | `esp:GND.1` | Ground |
| `relay1:IN` | `esp:D18` | Relay drive output (`HIGH` = Closed/Energized, `LOW` = Tripped/Open) |
| `relay1:COM` | `esp:GND.1` | Feedback reference ground |
| `relay1:NO` | `esp:D19` | Closed-loop contact feedback (`INPUT_PULLUP`: `LOW` when closed, `HIGH` when open) |

### D. Fault Injection Slide Switches (`INPUT_PULLUP`, Left = Normal, Right = Fault Active)
| Switch | Middle Pin (`2`) | Ground Pin (`3`) | Simulated Condition (When slid RIGHT) |
| --- | --- | --- | --- |
| `sw_wifi` | `esp:D25` | `esp:GND.2` | Simulates Wi-Fi outage (disconnects Wi-Fi/MQTT; fills 32-slot FIFO queue) |
| `sw_relay` | `esp:D26` | `esp:GND.2` | Simulates Relay Jam / Contact Mismatch (`FAULT_RELAY_MISMATCH`) |
| `sw_adc` | `esp:D27` | `esp:GND.2` | Freezes ADC sequence & values (`FAULT_ADC_FROZEN`) |

*(Pin `1` of each slide switch remains unconnected.)*

### E. Operator Push Buttons (`INPUT_PULLUP`, Active-LOW)
| Button | Pin `1.l` | Pin `2.l` | Action |
| --- | --- | --- | --- |
| `btn_clear` | `esp:D14` | `esp:GND.2` | Operator Ack & Fault Clear (advances `SHUTDOWN`/`FAILSAFE` recovery) |
| `btn_page` | `esp:D13` | `esp:GND.2` | Immediately advances LCD display to next page (`1/4`–`4/4`) |

### F. Status Indicator LEDs (GPIO -> 220Ω Resistor -> LED Anode `A` -> LED Cathode `C` -> `GND.1`)
| LED | Color | ESP32 GPIO | Resistor | Indicator Meaning |
| --- | --- | --- | --- | --- |
| `led_norm` | Green | `esp:D4` | `r_norm` (220Ω) | Solid ON in `NORMAL` |
| `led_deg` | Yellow | `esp:D5` | `r_deg` (220Ω) | Solid ON in `DEGRADED` |
| `led_flt` | Red | `esp:D2` | `r_flt` (220Ω) | Solid ON in `FAILSAFE`; fast blink in `SHUTDOWN` |
| `led_wifi` | Blue | `esp:D15` | `r_wifi` (220Ω) | Solid ON when Cloud Online; slow blink connecting; OFF in outage |

---

## 3. ASCII Circuit Schematic Reference

```text
                       +-----------------------------------+
                       |        ESP32 DevKit v1 (esp)      |
   +---------------+   |                                   |   +-------------------+
   | LCD 20x4 I2C  |<=>| D21 (SDA), D22 (SCL), VIN, GND.1  |   | Relay Module      |
   | (Addr 0x27)   |   |                                   |   | VCC<-VIN, GND.1   |
   +---------------+   | D18 (OUT) ----------------------->|-->| IN  (Active HIGH) |
                       | D19 (IN_PULLUP) <-----------------|<--| NO  (COM->GND.1)  |
   Potentiometers      |                                   |   +-------------------+
   (3V3 & GND.2 rails) |                                   |
   pot1 (Cell 1) ----->| VP  (GPIO 36, ADC1_CH0)           |   LEDs (via 220R->GND.1)
   pot2 (Cell 2) ----->| VN  (GPIO 39, ADC1_CH3)           |   D4  -> Green  (NORMAL)
   pot3 (Cell 3) ----->| D34 (GPIO 34, ADC1_CH6)           |   D5  -> Yellow (DEGRADED)
   pot4 (Cell 4) ----->| D35 (GPIO 35, ADC1_CH7)           |   D2  -> Red    (FAIL/SD)
   pot_load (Amps) --->| D32 (GPIO 32, ADC1_CH4)           |   D15 -> Blue   (WIFI/NET)
                       |                                   |
   Slide Switches      |                                   |   Push Buttons
   (Pin 3 -> GND.2)    |                                   |   (2.l -> GND.2)
   sw_wifi  (Pin 2) -->| D25 (Wi-Fi Outage)                |   D14 <- btn_clear (1.l)
   sw_relay (Pin 2) -->| D26 (Relay Jam)                   |   D13 <- btn_page  (1.l)
   sw_adc   (Pin 2) -->| D27 (ADC Freeze)                  |
                       +-----------------------------------+
```

---

## 4. How to Create & Run This Project Manually in Wokwi

1. Open [Wokwi](https://wokwi.com/) and choose **New Project -> ESP32**.
2. **Add Libraries (`libraries.txt` tab):**
   Click the Library Manager tab (or add `libraries.txt`) and add:
   ```text
   LiquidCrystal_I2C
   PubSubClient
   Blynk
   ```
3. **Add Firmware Tabs:**
   Use the **`+` / New File** menu in Wokwi's code editor to create these exact files from `firmware/bms_esp32/`:
   - `bms_config.h`
   - `bms_engine.h` and `bms_engine.c`
   - `fault_fsm.h` and `fault_fsm.c`
   - `safety_relay.h` and `safety_relay.c`
   - `lcd_engine.h` and `lcd_engine.c`
   - `telemetry_queue.h` and `telemetry_queue.c`
   - `sketch.ino` (replace default `sketch.ino` contents)
4. **Build the Circuit:**
   Either place and wire the parts in the visual editor using the table in Section 2, **or** open the `diagram.json` tab in Wokwi and paste `firmware/bms_esp32/diagram.json`.
   *(Tip: If placing `wokwi-lcd2004` manually in Wokwi GUI, click the LCD in `diagram.json` and ensure `"attrs": { "pins": "i2c", "i2cAddress": "0x27" }` is set so it exposes `VCC/GND/SDA/SCL` instead of 16 parallel pins!)*
5. **Click Start Simulation (Play):**
   - Check the Serial Monitor (`115200` baud) for `MQTT Connected!` and type `help` for interactive test commands.
   - Open your hosted GitHub Pages dashboard (or local `index.html`) — live telemetry streams automatically!

---

## 5. GitHub Pages Setup (Custom Persistent Live Dashboard)

1. Push this repository to GitHub (public repository required for submission & free Pages).
2. Open **Repository -> Settings -> Pages**.
3. Under **Build and deployment**, select **Deploy from a branch**, choose **`main`** and folder **`/ (root)`**, then click **Save**.
4. Open `https://<your-github-username>.github.io/<repo-name>/`.
5. Wait ~10 seconds:
   - When your Wokwi simulation is running, the top status pill pulses **LIVE — WOKWI ESP32 STREAMING**.
   - Even if you close and reopen the website much later while Wokwi is paused, MQTT **retained messages** (`state`, `history`, `faults`) plus `localStorage` hydrate the charts, cell states, and fault history automatically.
   - *(Tip: To avoid topic collisions if multiple classmates test at once, change `#define BMS_MQTT_CHANNEL` in `bms_config.h` to your own unique ID and enter that same ID in the dashboard `Channel` field or `?ch=<your-id>` URL parameter.)*

---

## 6. Blynk 2.0 Mobile & Web Console Setup (How to See Live Output in Blynk)

Your Blynk Template (`TMPL3k8fZdOMx` / `New Template`) is already configured in `sketch.ino`. **To see the outputs inside Blynk Cloud, you must create the Virtual Pin Datastreams and Dashboard Widgets inside Blynk (Blynk only displays pins you add to your template):**

1. Log in to [blynk.cloud](https://blynk.cloud/) $\rightarrow$ **Developer Zone** $\rightarrow$ **My Templates** $\rightarrow$ open **New Template (`TMPL3k8fZdOMx`)** $\rightarrow$ click **Edit**.
2. Open the **Datastreams** tab $\rightarrow$ click **+ New Datastream $\rightarrow$ Virtual Pin** and create the pins below (matching exact Pin + Data Type!):

| Virtual Pin | Name | Data Type | Units / Range | Purpose (Task 5 & 6) |
| --- | --- | --- | --- | --- |
| `V0` | Pack Voltage | `Double` | `0` – `80` (`V`) | Live pack terminal voltage |
| `V1` | Pack SoC | `Double` | `0` – `100` (`%`) | Overall pack State of Charge |
| `V2` | Load Current | `Double` | `0` – `50` (`A`) | Discharge load current |
| `V3` | Voltage Imbalance | `Double` | `0` – `500` (`mV`) | Cell spread ($\Delta V = V_{\max} - V_{\min}$) |
| `V4` | Adaptive Warn Limit | `Double` | `0` – `300` (`mV`) | Dynamic warning limit |
| `V5` | Adaptive Crit Limit | `Double` | `0` – `300` (`mV`) | Dynamic critical trip limit |
| `V6` | Weakest Cell # | `Integer` | `1` – `16` | Index of weakest cell |
| `V7` | Weakest Cell V | `Double` | `0` – `5` (`V`) | Lowest cell voltage |
| `V8` | Strongest Cell # | `Integer` | `1` – `16` | Index of strongest cell |
| `V9` | Strongest Cell V | `Double` | `0` – `5` (`V`) | Highest cell voltage |
| `V10` | FSM State Code | `Integer` | `0` – `3` | `0=NORMAL, 1=DEGRADED, 2=FAILSAFE, 3=SHUTDOWN` |
| `V11` | FSM State Label | `String` | — | Live operating state text |
| `V12` | Active Fault ID | `String` | — | Fault code (`NONE`, `CELL_OV`, `ADC_FROZEN`, etc.) |
| `V13` | Isolated Fault Source | `String` | — | `NONE`, `CELL`, `RELAY`, `COMM`, or `ADC` |
| `V14` | Relay Status | `Integer` | `0` – `1` | `1 = CLOSED`, `0 = OPEN/TRIPPED` |
| `V15` | Wi-Fi RSSI | `Integer` | `-120` – `0` (`dBm`) | Wi-Fi signal quality |
| `V16` | Offline Queue Depth | `Integer` | `0` – `32` | Buffered offline events waiting |
| `V17` | Stream Mode | `String` | — | `LIVE` vs `QUEUED` indicator |
| `V18` | Composite Risk Score | `Integer` | `0` – `100` | Enterprise Risk Score |
| `V19` | Battery Health | `Integer` | `0` – `100` (`%`) | Overall Battery Health Index |
| `V20` | Clear / ACK Fault | `Integer` | `0` – `1` | Button widget (Push) to acknowledge fault |
| `V21` | Next LCD Page | `Integer` | `0` – `1` | Button widget (Push) to cycle LCD page |
| `V22` | Maintenance Advice | `String` | — | Human-readable operator recommendation |
| `V23` | Total Fault Count | `Integer` | `0` – `9999` | Cumulative fault counter |
| `V24`–`V27` | Cell 1–4 Voltage | `Double` | `0` – `5` (`V`) | Individual cell gauges / charts |
| `V28` | System Uptime | `String` | — | Live `HH:MM:SS` executive uptime |
| `V29` | Structured Fault Log | `String` | — | Sequential FSM transition audit stream (Label / Terminal) |

3. Open the **Web Dashboard** tab in your Blynk Template $\rightarrow$ drag widgets onto the canvas and bind each widget's Datastream:
   - **Labels / Value Displays:** `V11` (State), `V12` (Fault), `V13` (Source), `V17` (LIVE/QUEUED), `V22` (Advice), `V6/V7` (Weakest), `V8/V9` (Strongest), `V16` (Queue Depth), `V23` (Fault Count).
   - **Gauges / Radial:** `V1` (SoC %), `V18` (Risk Score 0–100 with color ranges Green/Amber/Red), `V19` (Health %), `V0` (Pack V), `V24–V27` (Cell 1–4 V).
   - **LED:** `V14` (Relay Closed/Tripped).
   - **Charts (SuperChart):** Plot `V3` (Imbalance mV), `V4` (Adaptive Warn), `V5` (Adaptive Crit), `V18` (Risk Score), and `V24–V27` (Cell Voltages) for historical trends!
   - **Buttons (Push):** `V20` (Clear / ACK), `V21` (Next LCD Page).
4. Click **Save And Apply** in the top-right corner of the Blynk Template.
5. Go to **Devices** $\rightarrow$ click your device $\rightarrow$ while Wokwi is running, status flips to **Online** and all widgets display live & queued outputs! *(Note: You can also build the matching mobile dashboard in the **Blynk IoT** phone app using the same Virtual Pins).*

