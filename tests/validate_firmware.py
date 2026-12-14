#!/usr/bin/env python3
"""Static contract, pinout parity, C hygiene, and DOM binding validator."""

import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
FW_DIR = ROOT / "firmware" / "bms_esp32"

VALID_ESP32_PINS = {
    "3V3", "EN", "VP", "VN", "D34", "D35", "D32", "D33", "D25", "D26", "D27",
    "D14", "D12", "D13", "GND.2", "VIN", "GND.1", "D15", "D2", "D4", "RX2",
    "TX2", "D5", "D18", "D19", "D21", "RX0", "TX0", "D22", "D23"
}

ADC1_GPIOS = {32, 33, 34, 35, 36, 39}

GPIO_TO_WOKWI_PIN = {
    36: "VP", 39: "VN", 34: "D34", 35: "D35", 32: "D32", 33: "D33",
    25: "D25", 26: "D26", 27: "D27", 14: "D14", 13: "D13", 18: "D18",
    19: "D19", 21: "D21", 22: "D22", 4: "D4", 5: "D5", 2: "D2", 15: "D15"
}


def check(cond, msg, errors):
    if not cond:
        errors.append(msg)


def strip_c_comments(txt):
    txt = re.sub(r"/\*.*?\*/", "", txt, flags=re.S)
    txt = re.sub(r"//.*?$", "", txt, flags=re.M)
    return txt


def main():
    errors = []

    # 1. Check required files exist
    required_fw = [
        "bms_config.h", "bms_engine.h", "bms_engine.c",
        "fault_fsm.h", "fault_fsm.c", "safety_relay.h", "safety_relay.c",
        "lcd_engine.h", "lcd_engine.c", "telemetry_queue.h", "telemetry_queue.c",
        "sketch.ino", "diagram.json", "libraries.txt", "wokwi.toml"
    ]
    for f in required_fw:
        check((FW_DIR / f).is_file(), f"Missing firmware file: {f}", errors)

    required_docs = [
        "README.md", "index.html", "assets/styles.css", "assets/app.js",
        "docs/PROJECT_REPORT.md", "docs/ARCHITECTURE_AND_WORKFLOW.md",
        "docs/WOKWI_CIRCUIT_AND_SETUP.md", "docs/BUG_LOG.md",
        "docs/ASSUMPTIONS.md", "docs/SELF_ATTESTATION.md", "docs/VERIFICATION_EVIDENCE.md"
    ]
    for f in required_docs:
        check((ROOT / f).is_file(), f"Missing deliverable file: {f}", errors)

    if errors:
        for e in errors:
            print("FAIL:", e)
        sys.exit(1)

    # 2. Validate diagram.json & pinout parity
    diag = json.loads((FW_DIR / "diagram.json").read_text(encoding="utf-8"))
    part_ids = {p["id"]: p for p in diag.get("parts", [])}
    check("esp" in part_ids, "diagram.json missing 'esp'", errors)
    check("lcd1" in part_ids and part_ids["lcd1"]["attrs"].get("pins") == "i2c",
          "lcd1 must have pins='i2c'", errors)

    esp_connected_pins = set()
    for conn in diag.get("connections", []):
        a, b = conn[0], conn[1]
        for ep in (a, b):
            if ep.startswith("$"):
                continue
            pid, pin = ep.split(":", 1)
            check(pid in part_ids, f"Unknown part id in connection: {ep}", errors)
            if pid == "esp":
                check(pin in VALID_ESP32_PINS, f"Invalid ESP32 DevKit V1 pin: {pin}", errors)
                esp_connected_pins.add(pin)

    cfg_text = (FW_DIR / "bms_config.h").read_text(encoding="utf-8")
    pin_macros = dict(re.findall(r"#define\s+(PIN_[A-Z0-9_]+)\s+(\d+)", cfg_text))
    check(len(pin_macros) >= 16, f"Expected >=16 PIN_* macros, found {len(pin_macros)}", errors)

    for macro, gpio_str in pin_macros.items():
        gpio = int(gpio_str)
        if macro.startswith("PIN_ADC_"):
            check(gpio in ADC1_GPIOS, f"Analog pin {macro}={gpio} is NOT ADC1 (WiFi conflict!)", errors)
        wpin = GPIO_TO_WOKWI_PIN.get(gpio)
        check(wpin is not None and wpin in esp_connected_pins,
              f"Config pin {macro} (GPIO {gpio} -> {wpin}) missing from diagram.json connections", errors)

    # 3. Validate C headers have extern "C" and include guards
    for hfile in sorted(FW_DIR.glob("*.h")):
        txt = hfile.read_text(encoding="utf-8")
        check('extern "C"' in txt, f"{hfile.name} missing extern \"C\" guard for sketch.ino linkage", errors)
        check("#ifndef" in txt and "#endif" in txt, f"{hfile.name} missing header guard", errors)
        if re.search(r"\bsize_t\b", txt):
            check("#include <stddef.h>" in txt, f"{hfile.name} uses size_t without #include <stddef.h>", errors)

    # 4. Validate non-blocking & flicker-free invariants
    for src in list(FW_DIR.glob("*.c")) + [FW_DIR / "sketch.ino"]:
        txt = strip_c_comments(src.read_text(encoding="utf-8"))
        check(re.search(r"\bdelay\s*\(", txt) is None, f"Blocking delay() found in {src.name}", errors)
        check(re.search(r"\bdelayMicroseconds\s*\(", txt) is None, f"Blocking delayMicroseconds() found in {src.name}", errors)
        check(re.search(r"\blcd\.clear\s*\(", txt) is None and re.search(r"gLcdHw\.clear\s*\(", txt) is None,
              f"Flicker-causing lcd.clear() found in {src.name}", errors)

    # 5. Validate sketch.ino Blynk & PubSubClient invariants
    ino_txt = (FW_DIR / "sketch.ino").read_text(encoding="utf-8")
    idx_tmpl = ino_txt.find("#define BLYNK_TEMPLATE_ID")
    idx_name = ino_txt.find("#define BLYNK_TEMPLATE_NAME")
    idx_inc = ino_txt.find("#include <BlynkSimpleEsp32.h>")
    check(0 <= idx_tmpl < idx_inc and 0 <= idx_name < idx_inc,
          "BLYNK_TEMPLATE_ID & BLYNK_TEMPLATE_NAME must precede #include <BlynkSimpleEsp32.h>", errors)
    check("setBufferSize(BMS_MQTT_PACKET_BUF_SIZE)" in ino_txt,
          "sketch.ino must raise PubSubClient buffer size above 256 bytes", errors)
    check("Blynk.begin(" not in ino_txt, "Blocking Blynk.begin() must not be used", errors)
    check("snap->num_cells" not in ino_txt, "Invalid TelemetrySnapshot member snap->num_cells referenced", errors)
    check("#define BLYNK_MAX_SENDBYTES" in ino_txt and ino_txt.find("#define BLYNK_MAX_SENDBYTES") < idx_inc,
          "BLYNK_MAX_SENDBYTES must precede #include <BlynkSimpleEsp32.h>", errors)

    # 6. Validate libraries.txt
    libs = [line.strip() for line in (FW_DIR / "libraries.txt").read_text(encoding="utf-8").splitlines() if line.strip()]
    for lib in ("LiquidCrystal_I2C", "PubSubClient", "Blynk"):
        check(lib in libs, f"libraries.txt missing {lib}", errors)

    # 7. Validate channel parity across C config, index.html, and app.js
    ch_match = re.search(r'#define\s+BMS_MQTT_CHANNEL\s+"([^"]+)"', cfg_text)
    check(ch_match is not None, "BMS_MQTT_CHANNEL macro missing", errors)
    fw_channel = ch_match.group(1) if ch_match else ""
    html_txt = (ROOT / "index.html").read_text(encoding="utf-8")
    js_txt = (ROOT / "assets" / "app.js").read_text(encoding="utf-8")
    check(fw_channel in html_txt, f"index.html default channel does not match {fw_channel}", errors)
    check(fw_channel in js_txt, f"assets/app.js DEFAULT_CHANNEL does not match {fw_channel}", errors)

    # 8. Validate every document.getElementById in app.js exists in index.html
    html_ids = set(re.findall(r'id="([^"]+)"', html_txt))
    js_ids = set(re.findall(r"document\.getElementById\('([^']+)'\)", js_txt))
    for jid in sorted(js_ids):
        check(jid in html_ids, f"JS getElementById('{jid}') not found in index.html", errors)

    # 9. Balanced braces check across all C/INO files
    for src in list(FW_DIR.glob("*.c")) + list(FW_DIR.glob("*.h")) + [FW_DIR / "sketch.ino"]:
        txt = src.read_text(encoding="utf-8")
        check(txt.count("{") == txt.count("}"), f"Unbalanced braces in {src.name}", errors)
        check(txt.count("(") == txt.count(")"), f"Unbalanced parentheses in {src.name}", errors)

    if errors:
        print(f"VALIDATION FAILED ({len(errors)} errors):")
        for e in errors:
            print(" -", e)
        sys.exit(1)

    print("ALL STATIC FIRMWARE, WOKWI CIRCUIT, AND DASHBOARD CONTRACT CHECKS PASSED!")
    print(f" - Verified {len(pin_macros)} ESP32 ADC1/GPIO macros against diagram.json ({len(diag['connections'])} wires)")
    print(f" - Verified {len(js_ids)} DOM bindings in index.html <-> assets/app.js")
    print(f" - Verified channel parity: '{fw_channel}'")


if __name__ == "__main__":
    main()
