# Assumptions Document

1. **Cell Chemistry & Pack Modeling**
   - Simulated cells represent standard Li-ion NMC 3.7 V nominal cells (`2.80 V` UV trip, `4.25 V` OV trip, `10.0 Ah` nominal capacity, `25 mΩ` typical internal resistance per cell).
   - Potentiometer voltages (`0–3.3 V` ESP32 ADC1) are linearly scaled to `2.00 V – 4.55 V` so a single analog knob can demonstrate normal operation (`2.80–4.25 V`), undervoltage (`2.15–2.80 V`), overvoltage (`4.25–4.45 V`), and out-of-range sensor faults (`<2.15 V` or `>4.45 V`).
   - Load current potentiometer maps linearly to `0.0 A – 40.0 A` (`0.0 C – 4.0 C` discharge rate).

2. **Hardware Scalability from 4 to 16 Cells**
   - The ESP32 DevKit v1 exposes 6 conflict-free ADC1 pins (`VP, VN, D32, D33, D34, D35`). In Wokwi, 4 potentiometers directly represent a 4S battery pack (`BMS_NUM_CELLS = 4`).
   - When `BMS_NUM_CELLS` is changed in `bms_config.h` up to `16`, all C data structures, safety filters, adaptive thresholds, LCD sub-pages, and JSON buffers scale automatically. For physical hardware >4 cells, an external 16-channel analog multiplexer (such as `CD74HC4067`) is assumed; in Wokwi virtual expansion mode, cells `5..16` smoothly mirror the 4 ADC banks with small deterministic offsets so the full 16S firmware can be compiled and tested immediately without rewiring.

3. **Wokwi Simulation Environment**
   - Internet connectivity uses Wokwi's virtual access point (`SSID: "Wokwi-GUEST"`, empty password, channel 6), which supports outbound TCP `1883` (MQTT) and `80/443` (Blynk).
   - Wokwi potentiometers return deterministic zero-noise values when stationary; therefore, ADC freeze detection monitors both the ADC conversion sequence counter (`adc_conv_seq`) and frozen voltage delta to prevent false positives on stationary pots while reliably detecting `sw_adc` / `fault freeze` stalls.

4. **Cloud Telemetry & Long-Term Web Dashboard Continuity**
   - Public MQTT broker `broker.emqx.io` (`TCP 1883` from Wokwi ESP32, `WSS 8084` from GitHub Pages HTTPS) is assumed accessible for academic/prototype demonstration, with `broker.hivemq.com` (`8884`) available as fallback.
   - Because public MQTT brokers do not provide multi-month database archiving, long-term availability when opening the GitHub Pages dashboard later is achieved through **MQTT Retained Topics** (`state`, `history`, `faults`) combined with persistent **browser `localStorage`**, automatically transitioning to **LIVE** mode as soon as the Wokwi simulation is started.
   - Blynk Cloud credentials are intentionally defaulted to safe placeholder strings so Wokwi compiles and streams to the Custom Web Dashboard out of the box; users entering their own Blynk Auth Token automatically activate simultaneous Blynk Cloud telemetry on Virtual Pins `V0–V27`.

