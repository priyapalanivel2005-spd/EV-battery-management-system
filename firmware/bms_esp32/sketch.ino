/* ============================================================================
 * Enterprise Modular BMS — ESP32 Wokwi Firmware
 * Integrates Tasks 1-6 in one non-blocking real-time architecture.
 *
 * BLYNK SETUP (Optional for Custom Web Dashboard; Required for Blynk App):
 * Replace BLYNK_TEMPLATE_ID, BLYNK_TEMPLATE_NAME, and BLYNK_AUTH_TOKEN below
 * with your credentials from https://blynk.cloud before deploying to Blynk.
 * Leave as-is to run immediately with Wokwi + Custom GitHub Pages Dashboard!
 * ============================================================================ */
#define BLYNK_TEMPLATE_ID   "TMPL3k8fZdOMx"
#define BLYNK_TEMPLATE_NAME "New Template"
#define BLYNK_AUTH_TOKEN    "PfzYZZBE9GArQSeEARHghnIl3lFHXC2D"
#define BLYNK_MAX_SENDBYTES 512
#define BLYNK_PRINT         Serial

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <BlynkSimpleEsp32.h>
#include <PubSubClient.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <string.h>
#include <stdio.h>

#include "bms_config.h"
#include "bms_engine.h"
#include "fault_fsm.h"
#include "safety_relay.h"
#include "lcd_engine.h"
#include "telemetry_queue.h"

/* ============================================================================
 * WOKWI WI-FI & MQTT TOPICS
 * ============================================================================ */
static const char* kWifiSsid = "Wokwi-GUEST";
static const char* kWifiPass = "";

static char gTopicTelemetry[96];
static char gTopicState[96];
static char gTopicHistory[96];
static char gTopicFaults[96];
static char gTopicStatus[96];
static char gTopicCmd[96];

/* ============================================================================
 * HARDWARE DRIVERS & SUBSYSTEM INSTANCES
 * ============================================================================ */
LiquidCrystal_I2C gLcdHw(LCD_I2C_ADDR, LCD_COLS, LCD_ROWS);
WiFiClient        gWifiClient;
PubSubClient      gMqttClient(gWifiClient);

static BmsEngine         gBmsEngine;
static FaultFsm          gFaultFsm;
static SafetyRelaySystem gSafetyRelay;
static LcdEngine         gLcdEngine;
static TelemetryEngine   gTelemetry;

/* ============================================================================
 * NETWORK RECONNECTION STATE MACHINE (Task 5 - Non-blocking)
 * ============================================================================ */
typedef enum {
    NET_OFFLINE_FORCED = 0,
    NET_WIFI_CONNECTING,
    NET_CLOUD_CONNECTING,
    NET_ONLINE
} NetConnState;

static NetConnState gNetState = NET_WIFI_CONNECTING;
static uint32_t     gNetLastAttemptMs = 0U;
static uint32_t     gLastQueueDrainMs = 0U;
static uint32_t     gLastRetainedSyncMs = 0U;
static uint32_t     gLastSampleMs = 0U;
static bool         gBlynkConfigDone = false;
static uint32_t     gLastBlynkAttemptMs = 0U;
static uint8_t      gLatestRiskScore = 0U;

/* Flood-safe paced Blynk synchronization state (keeps < 10 writes/sec) */
static TelemetrySnapshot gBlynkPendingSnap;
static bool              gBlynkPendingQueued = false;
static bool              gBlynkHasPending = false;
static uint8_t           gBlynkSliceIdx = 0U;
static uint32_t          gLastBlynkSliceMs = 0U;
static uint32_t          gBlynkLastLogSeq = 0U;

/* ============================================================================
 * SIMULATION / FAULT INJECTION & BUTTON DEBOUNCE STATE
 * ============================================================================ */
typedef enum {
    INJ_NONE = 0,
    INJ_OV,
    INJ_UV,
    INJ_OOR,
    INJ_ADC_FREEZE,
    INJ_SENSOR_SPIKE,
    INJ_RELAY_JAM,
    INJ_LOAD_STEP
} SoftwareInjectMode;

static SoftwareInjectMode gInjectMode = INJ_NONE;
static bool     gForceWifiOutage = false;
static bool     gStressActive = false;
static uint8_t  gStressStep = 0U;
static uint32_t gStressStepSinceMs = 0U;
static bool     gRemoteAckPulse = false;
static uint32_t gRemoteAckWindowUntilMs = 0U;

static float    gFrozenCells[BMS_NUM_CELLS];
static float    gFrozenLoadA = 0.0f;
static bool     gFrozenCaptured = false;
static uint32_t gAdcConvSeq = 1U;

/* Debounced push buttons */
static bool     gBtnAckLastRaw = true;
static uint32_t gBtnAckEdgeMs = 0U;
static bool     gBtnAckLatched = true;

static bool     gBtnPageLastRaw = true;
static uint32_t gBtnPageEdgeMs = 0U;
static bool     gBtnPageLatched = true;

/* Reusable static JSON serialization buffer (avoids heap fragmentation) */
static char gJsonBuf[BMS_MQTT_PACKET_BUF_SIZE];

/* ============================================================================
 * LCD HAL CALLBACKS FOR PURE C DIFF ENGINE
 * ============================================================================ */
static void lcd_hal_set_cursor(uint8_t col, uint8_t row) {
    gLcdHw.setCursor(col, row);
}

static void lcd_hal_print_str(const char *str) {
    gLcdHw.print(str);
}

static bool is_blynk_configured(void) {
    return (strcmp(BLYNK_AUTH_TOKEN, "YOUR_BLYNK_AUTH_TOKEN") != 0) &&
           (strlen(BLYNK_AUTH_TOKEN) > 8U);
}

/* ============================================================================
 * BLYNK VIRTUAL PIN REMOTE CONTROL HANDLERS
 * ============================================================================ */
BLYNK_WRITE(V20) {
    if (param.asInt() == 1) {
        gRemoteAckPulse = true;
    }
}

BLYNK_WRITE(V21) {
    if (param.asInt() == 1) {
        lcd_engine_next_page(&gLcdEngine, millis());
    }
}

static void queue_blynk_telemetry(const TelemetrySnapshot *snap, bool is_queued, bool priority_edge) {
    if (!is_blynk_configured() || !snap) {
        return;
    }
    gBlynkPendingSnap = *snap;
    gBlynkPendingQueued = is_queued;
    gBlynkHasPending = true;
    if (priority_edge) {
        gBlynkSliceIdx = 0U;
        gLastBlynkSliceMs = 0U;
    }
}

static void step_blynk_paced_sync(uint32_t now_ms) {
    const TelemetrySnapshot *snap = &gBlynkPendingSnap;
    if (!is_blynk_configured() || !Blynk.connected() || !gBlynkHasPending) {
        return;
    }
    /* Send at most 6-7 virtual pins per 700ms (<10 writes/sec) to avoid Blynk flood disconnect */
    if (gLastBlynkSliceMs != 0U && (uint32_t)(now_ms - gLastBlynkSliceMs) < 700U) {
        return;
    }
    gLastBlynkSliceMs = now_ms;

    switch (gBlynkSliceIdx) {
        case 0U:
            Blynk.virtualWrite(V10, (int)snap->fsm_state);
            Blynk.virtualWrite(V11, fsm_state_to_str(snap->fsm_state));
            Blynk.virtualWrite(V12, fault_id_to_str(snap->fault_id));
            Blynk.virtualWrite(V13, fault_source_to_str(snap->fault_src));
            Blynk.virtualWrite(V14, snap->relay_cmd ? 1 : 0);
            Blynk.virtualWrite(V17, gBlynkPendingQueued ? "QUEUED" : "LIVE");
            Blynk.virtualWrite(V18, (int)snap->risk_score);
            break;
        case 1U:
            {
                char up_buf[16];
                uint32_t hrs = snap->uptime_s / 3600U;
                uint32_t mins = (snap->uptime_s % 3600U) / 60U;
                uint32_t secs = snap->uptime_s % 60U;
                snprintf(up_buf, sizeof(up_buf), "%02lu:%02lu:%02lu",
                         (unsigned long)hrs, (unsigned long)mins, (unsigned long)secs);
                Blynk.virtualWrite(V0, snap->pack_v);
                Blynk.virtualWrite(V1, snap->pack_soc);
                Blynk.virtualWrite(V2, snap->current_a);
                Blynk.virtualWrite(V19, (int)snap->health_pct);
                Blynk.virtualWrite(V22, snap->advice);
                Blynk.virtualWrite(V23, (int)snap->fault_count);
                Blynk.virtualWrite(V28, up_buf);
            }
            break;
        case 2U:
            Blynk.virtualWrite(V3, snap->imbalance_mv);
            Blynk.virtualWrite(V4, snap->adapt_warn_mv);
            Blynk.virtualWrite(V5, snap->adapt_crit_mv);
            Blynk.virtualWrite(V6, (int)(snap->weak_idx + 1U));
            Blynk.virtualWrite(V7, snap->weak_v);
            Blynk.virtualWrite(V8, (int)(snap->strong_idx + 1U));
            Blynk.virtualWrite(V9, snap->strong_v);
            break;
        default:
            Blynk.virtualWrite(V15, (int)snap->rssi_dbm);
            Blynk.virtualWrite(V16, (int)gTelemetry.count);
#if BMS_NUM_CELLS >= 4
            Blynk.virtualWrite(V24, snap->cells_v[0]);
            Blynk.virtualWrite(V25, snap->cells_v[1]);
            Blynk.virtualWrite(V26, snap->cells_v[2]);
            Blynk.virtualWrite(V27, snap->cells_v[3]);
#endif
            /* Stream every structured FSM transition sequentially to Blynk V29 without dropping */
            {
                uint8_t nlog = fault_fsm_get_log_count(&gFaultFsm);
                uint8_t k;
                for (k = 0U; k < nlog; ++k) {
                    const FsmTransitionLogEntry *e = fault_fsm_get_log_entry(&gFaultFsm, k);
                    if (e && e->seq > gBlynkLastLogSeq) {
                        char log_line[96];
                        snprintf(log_line, sizeof(log_line), "#%lu %.1fs %s->%s [%s/%s]",
                                 (unsigned long)e->seq,
                                 (double)e->timestamp_ms / 1000.0,
                                 fsm_state_to_str(e->prev_state),
                                 fsm_state_to_str(e->new_state),
                                 fault_id_to_str(e->fault_id),
                                 fault_source_to_str(e->fault_source));
                        Blynk.virtualWrite(V29, log_line);
                        gBlynkLastLogSeq = e->seq;
                        break;
                    }
                }
            }
            break;
    }

    gBlynkSliceIdx = (uint8_t)((gBlynkSliceIdx + 1U) % 4U);
    if (gBlynkSliceIdx == 0U) {
        /* Keep running if unsent FSM transitions remain in the ring */
        uint8_t nlog = fault_fsm_get_log_count(&gFaultFsm);
        const FsmTransitionLogEntry *latest = (nlog > 0U) ? fault_fsm_get_log_entry(&gFaultFsm, (uint8_t)(nlog - 1U)) : NULL;
        gBlynkHasPending = (latest != NULL) && (latest->seq > gBlynkLastLogSeq);
    }
}

/* ============================================================================
 * MQTT CALLBACK (COMMAND & REMOTE FAULT INJECTION HANDLER)
 * ============================================================================ */
static void handle_command_str(const char *cmd) {
    if (!cmd) return;

    if (strstr(cmd, "\"ack\"") || strcmp(cmd, "ack") == 0 || strstr(cmd, "fault clear")) {
        gRemoteAckPulse = true;
        gRemoteAckWindowUntilMs = millis() + 1200U;
        gInjectMode = INJ_NONE;
        Serial.println(F("[CMD] Operator ACK & Fault Clear received"));
    } else if (strstr(cmd, "\"page\"") || strcmp(cmd, "page") == 0) {
        lcd_engine_next_page(&gLcdEngine, millis());
        Serial.println(F("[CMD] LCD page advanced"));
    } else if (strstr(cmd, "\"stress_on\"") || strcmp(cmd, "stress on") == 0) {
        gStressActive = true;
        gStressStep = 0U;
        gStressStepSinceMs = millis();
        Serial.println(F("[CMD] Continuous fault stress-test ENABLED"));
    } else if (strstr(cmd, "\"stress_off\"") || strcmp(cmd, "stress off") == 0) {
        gStressActive = false;
        gInjectMode = INJ_NONE;
        gForceWifiOutage = false;
        Serial.println(F("[CMD] Continuous fault stress-test DISABLED"));
    } else if (strstr(cmd, "wifi_off") || strcmp(cmd, "wifi off") == 0) {
        gForceWifiOutage = true;
        Serial.println(F("[CMD] Simulated Wi-Fi outage ENABLED"));
    } else if (strstr(cmd, "wifi_on") || strcmp(cmd, "wifi on") == 0) {
        gForceWifiOutage = false;
        Serial.println(F("[CMD] Simulated Wi-Fi outage CLEARED"));
    } else if (strstr(cmd, "\"ov\"") || strcmp(cmd, "fault ov") == 0) {
        gInjectMode = INJ_OV;
        Serial.println(F("[CMD] Injected Cell Overvoltage (4.34V)"));
    } else if (strstr(cmd, "\"uv\"") || strcmp(cmd, "fault uv") == 0) {
        gInjectMode = INJ_UV;
        Serial.println(F("[CMD] Injected Cell Undervoltage (2.62V)"));
    } else if (strstr(cmd, "\"oor\"") || strcmp(cmd, "fault oor") == 0) {
        gInjectMode = INJ_OOR;
        Serial.println(F("[CMD] Injected Sensor Out-of-Range (1.92V)"));
    } else if (strstr(cmd, "\"freeze\"") || strcmp(cmd, "fault freeze") == 0) {
        gInjectMode = INJ_ADC_FREEZE;
        gFrozenCaptured = false;
        Serial.println(F("[CMD] Injected Frozen ADC Fault"));
    } else if (strstr(cmd, "\"spike\"") || strcmp(cmd, "fault jump") == 0 || strcmp(cmd, "fault spike") == 0) {
        gInjectMode = INJ_SENSOR_SPIKE;
        Serial.println(F("[CMD] Injected Sensor Noise Spike"));
    } else if (strstr(cmd, "\"load\"") || strcmp(cmd, "fault load") == 0) {
        gInjectMode = INJ_LOAD_STEP;
        Serial.println(F("[CMD] Injected Genuine Rapid Load Step (+20A + coherent sag)"));
    } else if (strstr(cmd, "\"relay\"") || strcmp(cmd, "fault relay") == 0) {
        gInjectMode = INJ_RELAY_JAM;
        Serial.println(F("[CMD] Injected Relay Contact Mismatch"));
    } else if (strstr(cmd, "\"clear\"") || strcmp(cmd, "clear") == 0) {
        gInjectMode = INJ_NONE;
        gForceWifiOutage = false;
        gStressActive = false;
        gRemoteAckPulse = true;
        Serial.println(F("[CMD] Cleared all software injections + sent ACK"));
    }
}

static void mqtt_callback(char *topic, byte *payload, unsigned int length) {
    char cmd_buf[192];
    size_t copy_len = (length < sizeof(cmd_buf) - 1U) ? length : (sizeof(cmd_buf) - 1U);
    (void)topic;
    memcpy(cmd_buf, payload, copy_len);
    cmd_buf[copy_len] = '\0';
    handle_command_str(cmd_buf);
}

/* ============================================================================
 * NON-BLOCKING STRESS TEST SEQUENCER (Task 2 & 5 Verification)
 * ============================================================================ */
static void step_stress_sequencer(uint32_t now_ms) {
    uint32_t elapsed;
    if (!gStressActive) return;

    elapsed = (uint32_t)(now_ms - gStressStepSinceMs);
    if (elapsed < 4500U) return;

    gStressStepSinceMs = now_ms;
    gStressStep = (uint8_t)((gStressStep + 1U) % 8U);

    switch (gStressStep) {
        case 0U: gInjectMode = INJ_NONE;         gRemoteAckPulse = true; break;
        case 1U: gInjectMode = INJ_LOAD_STEP;    break; /* Genuine rapid load step */
        case 2U: gInjectMode = INJ_SENSOR_SPIKE; break; /* Noise spike filter test */
        case 3U: gInjectMode = INJ_OV;           break; /* Cell overvoltage trip */
        case 4U: gInjectMode = INJ_NONE;         break; /* Cooldown + verify recovery */
        case 5U: gForceWifiOutage = true;        gInjectMode = INJ_UV; break; /* Outage + offline queue */
        case 6U: gForceWifiOutage = false;       gInjectMode = INJ_NONE; break; /* Reconnect + FIFO drain */
        case 7U: gInjectMode = INJ_NONE;         gRemoteAckPulse = true; break;
    }
}

/* ============================================================================
 * HARDWARE SAMPLING & SCALABILITY MAPPING (4..16 CELLS)
 * ============================================================================ */
static float adc_raw_to_cell_v(int raw_adc) {
    float frac = (float)raw_adc / 4095.0f;
    return CELL_ADC_MIN_VOLT + frac * (CELL_ADC_MAX_VOLT - CELL_ADC_MIN_VOLT);
}

static void sample_hardware_inputs(float out_cells[BMS_NUM_CELLS],
                                   float *out_load_a,
                                   bool *out_hw_adc_freeze,
                                   bool *out_hw_relay_jam,
                                   bool *out_hw_wifi_out,
                                   bool *out_relay_fb_closed,
                                   bool *out_ack_pulse,
                                   bool *out_page_pulse,
                                   uint32_t now_ms) {
    static const uint8_t kCellPins[BMS_DIRECT_ADC_CELLS] = {
        PIN_ADC_CELL_0, PIN_ADC_CELL_1, PIN_ADC_CELL_2, PIN_ADC_CELL_3
    };
    float hw_bank[BMS_DIRECT_ADC_CELLS];
    float load_a;
    bool sw_wifi_out = (digitalRead(PIN_SW_WIFI_OUT) == LOW);
    bool sw_relay_jam = (digitalRead(PIN_SW_RELAY_JAM) == LOW);
    bool sw_adc_freeze = (digitalRead(PIN_SW_ADC_FAULT) == LOW);
    bool relay_fb_closed = (digitalRead(PIN_RELAY_FB) == LOW);
    bool ack_pulse = gRemoteAckPulse ||
                     (gRemoteAckWindowUntilMs != 0U && (int32_t)(gRemoteAckWindowUntilMs - now_ms) > 0 &&
                      (gFaultFsm.state == FSM_SHUTDOWN || gFaultFsm.state == FSM_FAILSAFE));
    bool page_pulse = false;
    uint8_t i;

    gRemoteAckPulse = false;
    if (gRemoteAckWindowUntilMs != 0U &&
        ((int32_t)(gRemoteAckWindowUntilMs - now_ms) <= 0 ||
         (gFaultFsm.state == FSM_FAILSAFE && gFaultFsm.rec_stage != REC_NONE))) {
        gRemoteAckWindowUntilMs = 0U;
    }

    /* Debounce operator push buttons (active LOW) */
    {
        bool ack_raw = (digitalRead(PIN_BTN_ACK_CLR) == HIGH);
        if (ack_raw != gBtnAckLastRaw) {
            gBtnAckEdgeMs = now_ms;
            gBtnAckLastRaw = ack_raw;
        } else if ((uint32_t)(now_ms - gBtnAckEdgeMs) >= 50U && ack_raw != gBtnAckLatched) {
            gBtnAckLatched = ack_raw;
            if (!ack_raw) ack_pulse = true;
        }

        bool pg_raw = (digitalRead(PIN_BTN_LCD_PG) == HIGH);
        if (pg_raw != gBtnPageLastRaw) {
            gBtnPageEdgeMs = now_ms;
            gBtnPageLastRaw = pg_raw;
        } else if ((uint32_t)(now_ms - gBtnPageEdgeMs) >= 50U && pg_raw != gBtnPageLatched) {
            gBtnPageLatched = pg_raw;
            if (!pg_raw) page_pulse = true;
        }
    }

    for (i = 0U; i < BMS_DIRECT_ADC_CELLS; ++i) {
        hw_bank[i] = adc_raw_to_cell_v(analogRead(kCellPins[i]));
    }
    load_a = ((float)analogRead(PIN_ADC_LOAD_I) / 4095.0f) * LOAD_MAX_CURRENT_A;

    /* Map 4 physical ADC banks across BMS_NUM_CELLS (4..16) seamlessly */
    for (i = 0U; i < BMS_NUM_CELLS; ++i) {
        uint8_t bank = (uint8_t)(i % BMS_DIRECT_ADC_CELLS);
        uint8_t group = (uint8_t)(i / BMS_DIRECT_ADC_CELLS);
        float offset = (group == 0U) ? 0.0f : (((float)group - 1.5f) * 0.006f);
        out_cells[i] = hw_bank[bank] + offset;
    }

    /* Apply optional fault injections cleanly for testing & demonstration */
    if (sw_adc_freeze || gInjectMode == INJ_ADC_FREEZE) {
        if (!gFrozenCaptured) {
            memcpy(gFrozenCells, out_cells, sizeof(gFrozenCells));
            gFrozenLoadA = load_a;
            gFrozenCaptured = true;
        } else {
            memcpy(out_cells, gFrozenCells, sizeof(gFrozenCells));
            load_a = gFrozenLoadA;
        }
    } else {
        gFrozenCaptured = false;
        gAdcConvSeq++;
    }

    if (gInjectMode == INJ_OV) {
        out_cells[0] = 4.34f;
    } else if (gInjectMode == INJ_UV) {
        out_cells[BMS_NUM_CELLS - 1U] = 2.62f;
    } else if (gInjectMode == INJ_OOR) {
        out_cells[1] = 1.92f;
    } else if (gInjectMode == INJ_SENSOR_SPIKE) {
        /* Alternate realistic noise spike on cell 2 */
        if (((now_ms / BMS_SAMPLE_INTERVAL_MS) % 2U) == 0U) {
            out_cells[1] += 0.55f;
        }
    } else if (gInjectMode == INJ_LOAD_STEP) {
        /* Coherent genuine rapid load step (+20A) with uniform IR sag across all cells */
        load_a = 26.5f;
        for (i = 0U; i < BMS_NUM_CELLS; ++i) {
            out_cells[i] -= 0.14f;
        }
    }

    *out_load_a = load_a;
    *out_hw_adc_freeze = sw_adc_freeze || (gInjectMode == INJ_ADC_FREEZE);
    *out_hw_relay_jam = sw_relay_jam || (gInjectMode == INJ_RELAY_JAM);
    *out_hw_wifi_out = sw_wifi_out || gForceWifiOutage;
    *out_relay_fb_closed = relay_fb_closed;
    *out_ack_pulse = ack_pulse;
    *out_page_pulse = page_pulse;
}

/* ============================================================================
 * NON-BLOCKING WI-FI + MQTT + BLYNK CONNECTION STATE MACHINE
 * ============================================================================ */
static void step_network_fsm(bool sim_wifi_outage, uint32_t now_ms) {
    if (sim_wifi_outage) {
        if (gNetState != NET_OFFLINE_FORCED) {
            if (gMqttClient.connected()) {
                gMqttClient.disconnect();
            }
            if (Blynk.connected()) {
                Blynk.disconnect();
            }
            WiFi.disconnect(false);
            gNetState = NET_OFFLINE_FORCED;
            Serial.println(F("[NET] Wi-Fi outage active -> Offline FIFO queueing enabled"));
        }
        return;
    }

    if (gNetState == NET_OFFLINE_FORCED) {
        gNetState = NET_WIFI_CONNECTING;
        gNetLastAttemptMs = 0U;
    }

    if (WiFi.status() != WL_CONNECTED) {
        gNetState = NET_WIFI_CONNECTING;
        if (gNetLastAttemptMs == 0U ||
            (uint32_t)(now_ms - gNetLastAttemptMs) >= WIFI_RECONNECT_INTERVAL_MS) {
            gNetLastAttemptMs = now_ms;
            WiFi.mode(WIFI_STA);
            WiFi.begin(kWifiSsid, kWifiPass, 6);
            Serial.println(F("[NET] Connecting Wi-Fi (non-blocking)..."));
        }
        return;
    }

    if (is_blynk_configured()) {
        if (!gBlynkConfigDone) {
            /* Port 80 non-SSL works reliably through Wokwi's virtual Wi-Fi gateway */
            Blynk.config(BLYNK_AUTH_TOKEN, "blynk.cloud", 80);
            gBlynkConfigDone = true;
            Serial.println(F("[NET] Blynk configured (blynk.cloud:80)"));
        }
        if (Blynk.connected()) {
            Blynk.run();
            step_blynk_paced_sync(now_ms);
        } else if (gLastBlynkAttemptMs == 0U ||
                   (uint32_t)(now_ms - gLastBlynkAttemptMs) >= BLYNK_RECONNECT_INTERVAL_MS) {
            gLastBlynkAttemptMs = now_ms;
            Serial.println(F("[NET] Connecting to Blynk Cloud..."));
            if (Blynk.connect(3000)) {
                Serial.println(F("[NET] Blynk Cloud Connected!"));
            } else {
                Serial.println(F("[NET] Blynk connect timed out; will retry non-blockingly."));
            }
        }
    }

    if (!gMqttClient.connected()) {
        gNetState = NET_CLOUD_CONNECTING;
        if (gNetLastAttemptMs == 0U ||
            (uint32_t)(now_ms - gNetLastAttemptMs) >= CLOUD_RECONNECT_INTERVAL_MS) {
            char cid[48];
            gNetLastAttemptMs = now_ms;
            snprintf(cid, sizeof(cid), "bms-%s-%04lx", BMS_DEVICE_ID, (unsigned long)(now_ms & 0xFFFFU));
            Serial.print(F("[NET] Connecting MQTT broker "));
            Serial.print(BMS_MQTT_BROKER);
            Serial.println(F("..."));
            if (gMqttClient.connect(cid, gTopicStatus, 0, true, "{\"online\":false}")) {
                gMqttClient.publish(gTopicStatus, "{\"online\":true}", true);
                gMqttClient.subscribe(gTopicCmd);
                gNetState = NET_ONLINE;
                Serial.println(F("[NET] MQTT Connected! Subscribed to remote commands."));
            } else {
                Serial.print(F("[NET] MQTT failed rc="));
                Serial.println(gMqttClient.state());
            }
        }
        return;
    }

    gNetState = NET_ONLINE;
    gMqttClient.loop();
}

/* ============================================================================
 * PUBLISH TELEMETRY, RETAINED STATE/HISTORY/FAULTS, & DRAIN OFFLINE FIFO
 * ============================================================================ */
static void publish_retained_metadata(uint32_t now_ms) {
    if (gNetState != NET_ONLINE || !gMqttClient.connected()) return;

    telemetry_format_faults_json(&gFaultFsm, gJsonBuf, sizeof(gJsonBuf));
    gMqttClient.publish(gTopicFaults, gJsonBuf, true);

    telemetry_format_history_json(&gTelemetry, gJsonBuf, sizeof(gJsonBuf));
    gMqttClient.publish(gTopicHistory, gJsonBuf, true);

    gLastRetainedSyncMs = now_ms;
}

static void handle_telemetry_pipeline(bool fsm_transitioned,
                                      bool wifi_ok,
                                      int32_t rssi_dbm,
                                      uint32_t now_ms) {
    bool cloud_ok = (gNetState == NET_ONLINE) && gMqttClient.connected();
    TelemetrySnapshot snap;

    /* 1. Drain offline queue in FIFO order whenever online */
    if (cloud_ok && gTelemetry.count > 0U &&
        (uint32_t)(now_ms - gLastQueueDrainMs) >= 250U) {
        TelemetrySnapshot qsnap;
        if (telemetry_peek_offline(&gTelemetry, &qsnap)) {
            size_t len = telemetry_format_json(&gTelemetry, &qsnap, true, now_ms,
                                               gJsonBuf, sizeof(gJsonBuf));
            if (len > 0U && gMqttClient.publish(gTopicTelemetry, gJsonBuf)) {
                telemetry_pop_offline(&gTelemetry);
                gTelemetry.total_sent++;
                queue_blynk_telemetry(&qsnap, true, false);
                gLastQueueDrainMs = now_ms;
            }
        }
    }

    /* 2. Capture snapshot and evaluate event-driven emission rule */
    telemetry_capture_snapshot(&gTelemetry,
                               &gBmsEngine,
                               &gFaultFsm,
                               &gSafetyRelay,
                               rssi_dbm,
                               wifi_ok,
                               cloud_ok,
                               gLcdEngine.efficiency_pct,
                               now_ms,
                               &snap);
    gLatestRiskScore = snap.risk_score;

    if (telemetry_should_emit(&gTelemetry, &snap, fsm_transitioned, now_ms)) {
        telemetry_record_emission(&gTelemetry, &snap, now_ms);

        if (cloud_ok) {
            size_t len = telemetry_format_json(&gTelemetry, &snap, false, now_ms,
                                               gJsonBuf, sizeof(gJsonBuf));
            if (len > 0U && gMqttClient.publish(gTopicTelemetry, gJsonBuf)) {
                gMqttClient.publish(gTopicState, gJsonBuf, true);
                gTelemetry.total_sent++;
                queue_blynk_telemetry(&snap, false, fsm_transitioned);
            } else {
                telemetry_enqueue_offline(&gTelemetry, &snap);
            }
        } else {
            telemetry_enqueue_offline(&gTelemetry, &snap);
        }
    }

    /* 3. Sync retained fault log & historical arrays on transitions or periodically */
    if (cloud_ok && (gFaultFsm.transition_dirty ||
                     (uint32_t)(now_ms - gLastRetainedSyncMs) >= RETAINED_SYNC_INTERVAL_MS)) {
        publish_retained_metadata(now_ms);
        fault_fsm_clear_dirty(&gFaultFsm);
    }
}

/* ============================================================================
 * OUTPUT ACTUATORS & SERIAL DIAGNOSTICS
 * ============================================================================ */
static void drive_hardware_outputs(bool relay_cmd_closed,
                                   FsmState fsm_state,
                                   bool cloud_ok,
                                   uint32_t now_ms) {
    /* Active-HIGH NPN Wokwi relay module: HIGH = closed, LOW = tripped/open */
    digitalWrite(PIN_RELAY_DRIVE, relay_cmd_closed ? HIGH : LOW);

    digitalWrite(PIN_LED_NORMAL, (fsm_state == FSM_NORMAL) ? HIGH : LOW);
    digitalWrite(PIN_LED_DEGRADED, (fsm_state == FSM_DEGRADED) ? HIGH : LOW);

    if (fsm_state == FSM_FAILSAFE) {
        digitalWrite(PIN_LED_FAULT, HIGH);
    } else if (fsm_state == FSM_SHUTDOWN) {
        digitalWrite(PIN_LED_FAULT, ((now_ms / 150U) % 2U) == 0U ? HIGH : LOW);
    } else {
        digitalWrite(PIN_LED_FAULT, LOW);
    }

    if (cloud_ok) {
        digitalWrite(PIN_LED_WIFI, HIGH);
    } else if (gNetState == NET_WIFI_CONNECTING || gNetState == NET_CLOUD_CONNECTING) {
        digitalWrite(PIN_LED_WIFI, ((now_ms / 400U) % 2U) == 0U ? HIGH : LOW);
    } else {
        digitalWrite(PIN_LED_WIFI, LOW);
    }
}

static void print_scalability_report(void) {
    BmsScalabilityInfo info;
    bms_engine_get_scalability(&gBmsEngine, &info);
    Serial.println(F("========== 4-to-16 CELL SCALABILITY METRICS =========="));
    Serial.printf("Compiled BMS_NUM_CELLS    : %u\n", info.compiled_cells);
    Serial.printf("sizeof(BmsEngine)         : %lu bytes\n", (unsigned long)info.bms_engine_bytes);
    Serial.printf("Per-cell marginal RAM     : %lu bytes\n", (unsigned long)info.per_cell_marginal_bytes);
    Serial.printf("Projected 16-cell RAM     : %lu bytes\n", (unsigned long)info.projected_16cell_bytes);
    Serial.printf("sizeof(FaultFsm)          : %lu bytes\n", (unsigned long)sizeof(FaultFsm));
    Serial.printf("sizeof(SafetyRelaySystem) : %lu bytes\n", (unsigned long)sizeof(SafetyRelaySystem));
    Serial.printf("sizeof(TelemetryEngine)   : %lu bytes\n", (unsigned long)sizeof(TelemetryEngine));
    Serial.printf("Last BMS loop exec time   : %lu us\n", (unsigned long)info.last_exec_us);
    Serial.println(F("======================================================"));
}

static void poll_serial_cli(void) {
    static char line[96];
    static size_t pos = 0U;

    while (Serial.available() > 0) {
        char ch = (char)Serial.read();
        if (ch == '\r') continue;
        if (ch == '\n') {
            line[pos] = '\0';
            if (strcmp(line, "help") == 0) {
                Serial.println(F("Commands: status | scale | page | clear | wifi off|on | stress on|off"));
                Serial.println(F("Faults  : fault ov|uv|oor|freeze|spike|load|relay|clear"));
            } else if (strcmp(line, "scale") == 0) {
                print_scalability_report();
            } else if (strcmp(line, "status") == 0) {
                const BmsCellAnalysis *a = bms_engine_get_analysis(&gBmsEngine);
                Serial.printf("FSM=%s Src=%s Fault=%s Relay=%s Vpk=%.2fV dV=%.1fmV (W:%.1f C:%.1f) SoC=%.1f%% Q=%u/%u LCDsave=%u%%\n",
                              fsm_state_to_str(gFaultFsm.state),
                              fault_source_to_str(gFaultFsm.active_fault_src),
                              fault_id_to_str(gFaultFsm.active_fault_id),
                              safety_relay_state_str(gSafetyRelay.relay_state),
                              a->pack_voltage_v, a->imbalance_mv, a->adaptive_warn_mv, a->adaptive_crit_mv,
                              a->pack_soc_pct, gTelemetry.count, OFFLINE_QUEUE_CAPACITY,
                              gLcdEngine.efficiency_pct);
            } else if (pos > 0U) {
                handle_command_str(line);
            }
            pos = 0U;
        } else if (pos < sizeof(line) - 1U) {
            line[pos++] = ch;
        }
    }
}

/* ============================================================================
 * ARDUINO SETUP & NON-BLOCKING MAIN LOOP
 * ============================================================================ */
void setup(void) {
    uint32_t now_ms = millis();
    Serial.begin(115200);

    snprintf(gTopicTelemetry, sizeof(gTopicTelemetry), "bms/%s/telemetry", BMS_MQTT_CHANNEL);
    snprintf(gTopicState,     sizeof(gTopicState),     "bms/%s/state",     BMS_MQTT_CHANNEL);
    snprintf(gTopicHistory,   sizeof(gTopicHistory),   "bms/%s/history",   BMS_MQTT_CHANNEL);
    snprintf(gTopicFaults,    sizeof(gTopicFaults),    "bms/%s/faults",    BMS_MQTT_CHANNEL);
    snprintf(gTopicStatus,    sizeof(gTopicStatus),    "bms/%s/status",    BMS_MQTT_CHANNEL);
    snprintf(gTopicCmd,       sizeof(gTopicCmd),       "bms/%s/cmd",       BMS_MQTT_CHANNEL);

    /* Configure ESP32 ADC and GPIO */
    analogReadResolution(12);

    pinMode(PIN_RELAY_DRIVE, OUTPUT);
    digitalWrite(PIN_RELAY_DRIVE, HIGH);
    pinMode(PIN_RELAY_FB, INPUT_PULLUP);

    pinMode(PIN_SW_WIFI_OUT, INPUT_PULLUP);
    pinMode(PIN_SW_RELAY_JAM, INPUT_PULLUP);
    pinMode(PIN_SW_ADC_FAULT, INPUT_PULLUP);
    pinMode(PIN_BTN_ACK_CLR, INPUT_PULLUP);
    pinMode(PIN_BTN_LCD_PG, INPUT_PULLUP);

    pinMode(PIN_LED_NORMAL, OUTPUT);
    pinMode(PIN_LED_DEGRADED, OUTPUT);
    pinMode(PIN_LED_FAULT, OUTPUT);
    pinMode(PIN_LED_WIFI, OUTPUT);

    /* Initialize I2C 20x4 LCD */
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
    gLcdHw.init();
    gLcdHw.backlight();

    LcdHalCallbacks lcd_hal = { lcd_hal_set_cursor, lcd_hal_print_str };
    bms_engine_init(&gBmsEngine);
    fault_fsm_init(&gFaultFsm, now_ms);
    safety_relay_init(&gSafetyRelay, now_ms);
    lcd_engine_init(&gLcdEngine, lcd_hal, now_ms);
    telemetry_init(&gTelemetry);

    /* Configure MQTT with large packet buffer (critical: PubSubClient default is 256B) */
    gMqttClient.setServer(BMS_MQTT_BROKER, BMS_MQTT_PORT);
    gMqttClient.setBufferSize(BMS_MQTT_PACKET_BUF_SIZE);
    gMqttClient.setCallback(mqtt_callback);

    /* Start non-blocking Wi-Fi */
    WiFi.mode(WIFI_STA);
    WiFi.begin(kWifiSsid, kWifiPass, 6);

    Serial.println(F("\n================================================="));
    Serial.println(F("  ENTERPRISE MODULAR BMS ENGINE INITIALIZED"));
    Serial.printf("  Cells: %uS | MQTT Broker: %s\n", BMS_NUM_CELLS, BMS_MQTT_BROKER);
    Serial.printf("  Dashboard Channel: %s\n", BMS_MQTT_CHANNEL);
    Serial.println(F("  Type 'help' for interactive CLI & fault tests."));
    Serial.println(F("================================================="));
}

void loop(void) {
    uint32_t now_ms = millis();
    static bool last_sim_wifi_out = false;

    poll_serial_cli();
    step_stress_sequencer(now_ms);

    /* Step network connection state machine continuously (non-blocking) */
    step_network_fsm(last_sim_wifi_out, now_ms);

    /* Deterministic 50 ms (20 Hz) control & safety tick */
    if ((uint32_t)(now_ms - gLastSampleMs) >= BMS_SAMPLE_INTERVAL_MS) {
        float raw_cells[BMS_NUM_CELLS];
        float sanitized_cells[BMS_NUM_CELLS];
        float raw_load_a = 0.0f;
        float sanitized_load_a = 0.0f;
        bool hw_adc_freeze = false;
        bool hw_relay_jam = false;
        bool hw_wifi_out = false;
        bool relay_fb_closed = true;
        bool ack_pulse = false;
        bool page_pulse = false;
        bool wifi_ok;
        bool cloud_ok;
        int32_t rssi_dbm;
        uint32_t t_start_us;
        uint32_t t_exec_us;
        FsmState prev_state;
        bool fsm_transitioned;

        gLastSampleMs = now_ms;

        sample_hardware_inputs(raw_cells,
                               &raw_load_a,
                               &hw_adc_freeze,
                               &hw_relay_jam,
                               &hw_wifi_out,
                               &relay_fb_closed,
                               &ack_pulse,
                               &page_pulse,
                               now_ms);
        last_sim_wifi_out = hw_wifi_out;

        if (page_pulse) {
            lcd_engine_next_page(&gLcdEngine, now_ms);
        }

        t_start_us = micros();
        safety_filter_sensors(&gSafetyRelay,
                              raw_cells,
                              raw_load_a,
                              gAdcConvSeq,
                              hw_adc_freeze,
                              now_ms,
                              sanitized_cells,
                              &sanitized_load_a);

        t_exec_us = (uint32_t)(micros() - t_start_us);
        bms_engine_update(&gBmsEngine,
                          sanitized_cells,
                          sanitized_load_a,
                          now_ms,
                          t_exec_us);

        wifi_ok = !hw_wifi_out && (WiFi.status() == WL_CONNECTED);
        cloud_ok = wifi_ok && (gNetState == NET_ONLINE) && gMqttClient.connected();
        rssi_dbm = wifi_ok ? WiFi.RSSI() : -120;

        prev_state = gFaultFsm.state;
        safety_relay_evaluate(&gSafetyRelay,
                              bms_engine_get_analysis(&gBmsEngine),
                              &gFaultFsm,
                              relay_fb_closed,
                              hw_relay_jam,
                              !wifi_ok,
                              ack_pulse,
                              now_ms);
        fsm_transitioned = (gFaultFsm.state != prev_state) || gFaultFsm.transition_dirty;

        if (gFaultFsm.state != prev_state) {
            Serial.printf("[FSM] %s -> %s | Src:%s | Fault:%s | Rec:%s\n",
                          fsm_state_to_str(prev_state),
                          fsm_state_to_str(gFaultFsm.state),
                          fault_source_to_str(gFaultFsm.active_fault_src),
                          fault_id_to_str(gFaultFsm.active_fault_id),
                          recovery_stage_to_str(gFaultFsm.rec_stage));
        }

        drive_hardware_outputs(safety_relay_get_command(&gSafetyRelay),
                               gFaultFsm.state,
                               cloud_ok,
                               now_ms);

        handle_telemetry_pipeline(fsm_transitioned, wifi_ok, rssi_dbm, now_ms);

        /* Non-blocking flicker-free LCD update (handles 250ms diff & instant fault override) */
        {
            LcdNetSummary net_sum = {
                rssi_dbm,
                wifi_ok,
                cloud_ok,
                is_blynk_configured() && Blynk.connected(),
                gTelemetry.count,
                gTelemetry.total_sent,
                gLatestRiskScore,
                now_ms / 1000U
            };
            lcd_engine_update(&gLcdEngine,
                              &gBmsEngine,
                              &gFaultFsm,
                              &gSafetyRelay,
                              &net_sum,
                              now_ms);
        }
    }
}
