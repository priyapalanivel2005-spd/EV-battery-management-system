#ifndef BMS_CONFIG_H
#define BMS_CONFIG_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * TASK 1: SINGLE COMPILE-TIME SCALABILITY CONSTANT (4 to 16 cells)
 * Change ONLY this constant to scale all data structures, analysis, LCD paging,
 * safety checks, and telemetry across 4..16 battery cells.
 * ============================================================================ */
#ifndef BMS_NUM_CELLS
#define BMS_NUM_CELLS 4
#endif

#if (BMS_NUM_CELLS < 4) || (BMS_NUM_CELLS > 16)
#error "BMS_NUM_CELLS must be between 4 and 16."
#endif

/* Direct ADC1 pins available on ESP32 DevKit V1 for cell measurements */
#define BMS_DIRECT_ADC_CELLS 4

/* ============================================================================
 * CLOUD / MQTT / BLYNK CONFIGURATION
 * Match BMS_MQTT_CHANNEL in the Custom Web Dashboard (?ch=... or UI input).
 * ============================================================================ */
#define BMS_DEVICE_ID            "elevance-bms-4s-01"
#define BMS_MQTT_BROKER          "broker.emqx.io"
#define BMS_MQTT_PORT            1883
#define BMS_MQTT_CHANNEL         "elevance-bms-sim-2026"
#define BMS_MQTT_PACKET_BUF_SIZE 2048

/* ============================================================================
 * BATTERY CHEMISTRY & ADAPTIVE THRESHOLD PARAMETERS (Li-ion NMC 3.7V)
 * ============================================================================ */
#define CELL_NOMINAL_CAPACITY_AH   10.0f
#define CELL_INTERNAL_RES_OHM      0.025f

/* ADC Voltage mapping: Potentiometer 0..4095 -> 2.00V..4.55V */
#define CELL_ADC_MIN_VOLT          2.00f
#define CELL_ADC_MAX_VOLT          4.55f

/* Out-of-Range sensor anomaly bounds (wire break / short / rail fault) */
#define CELL_V_OOR_LOW             2.15f
#define CELL_V_OOR_HIGH            4.45f

/* Protection trip & hysteresis clear thresholds */
#define CELL_V_UV_TRIP             2.80f
#define CELL_V_UV_CLEAR            2.95f
#define CELL_V_OV_TRIP             4.25f
#define CELL_V_OV_CLEAR            4.18f

#define LOAD_MAX_CURRENT_A         40.0f
#define PACK_OVERCURRENT_TRIP_A    32.0f
#define PACK_OVERCURRENT_CLEAR_A   26.0f

/* Adaptive imbalance base limits (mV) */
#define IMBALANCE_BASE_WARN_MV     45.0f
#define IMBALANCE_BASE_CRIT_MV     95.0f
#define IMBALANCE_HYST_MV          12.0f
#define IMBALANCE_MIN_WARN_MV      35.0f
#define IMBALANCE_MAX_WARN_MV      140.0f
#define IMBALANCE_MIN_CRIT_MV      80.0f
#define IMBALANCE_MAX_CRIT_MV      240.0f

/* Trend window for OLS imbalance slope calculation */
#define BMS_TREND_WINDOW           16
#define BMS_SLOPE_DEADBAND_MV_S    1.5f

/* ============================================================================
 * NON-BLOCKING TIMING & ANTI-CHATTER CONSTANTS (milliseconds)
 * ============================================================================ */
#define BMS_SAMPLE_INTERVAL_MS     50U    /* 20 Hz control loop */
#define RELAY_FAULT_DEBOUNCE_MS    350U   /* Soft fault debounce */
#define RELAY_HARD_DEBOUNCE_MS     150U   /* Hard OV/UV/OOR/Relay mismatch debounce */
#define RELAY_CLEAR_DEBOUNCE_MS    600U   /* Fault removal persistence */
#define RELAY_MIN_DWELL_MS         1200U  /* Minimum relay hold time (anti-chatter) */
#define RELAY_RECOVERY_HOLD_MS     2500U  /* Failsafe cooldown before sensor verification */
#define RELAY_VERIFY_SETTLE_MS     300U   /* Relay feedback verification settle */
#define DEGRADED_RECOVERY_HOLD_MS  2000U  /* Stability hold in DEGRADED before NORMAL */

#define ADC_FREEZE_TIMEOUT_MS      2500U  /* Frozen ADC detection window */
#define SENSOR_WINDOW_SIZE         8      /* Rolling window for MAD / spike detection */
#define SENSOR_SPIKE_DELTA_V       0.30f  /* Single-sample step jump threshold */
#define LOAD_STEP_MIN_DELTA_A      4.0f   /* Minimum current step for genuine load event */
#define RECOVERY_CLEAN_SAMPLES     10U    /* Consecutive clean frames during FAILSAFE verify */
#define FAILSAFE_ESCALATE_WINDOW_MS 60000U
#define FAILSAFE_ESCALATE_COUNT    3U     /* >= 3 failsafes in 60s -> SHUTDOWN */

/* ============================================================================
 * TASK 3: FLICKER-FREE 20x4 I2C LCD ENGINE CONFIGURATION
 * ============================================================================ */
#define LCD_COLS                   20
#define LCD_ROWS                   4
#define LCD_I2C_ADDR               0x27
#define LCD_REFRESH_INTERVAL_MS    250U   /* 4 Hz refresh: matches HD44780 optical response */
#define LCD_PAGE_ROTATE_MS         3500U
#define LCD_NUM_PAGES              4

/* ============================================================================
 * TASK 4 & 5: STRUCTURED LOG, OFFLINE QUEUE & NETWORK FSM
 * ============================================================================ */
#define FSM_LOG_CAPACITY           32
#define OFFLINE_QUEUE_CAPACITY     32
#define HISTORY_RING_CAPACITY      24

#define TELEMETRY_HEARTBEAT_MS     8000U
#define TELEMETRY_MIN_EVENT_MS     1000U
#define CELL_DELTA_EVENT_MV        25.0f
#define CURRENT_DELTA_EVENT_A      1.0f
#define IMBALANCE_DELTA_EVENT_MV   10.0f
#define RISK_DELTA_EVENT_PTS       5

#define WIFI_RECONNECT_INTERVAL_MS   4000U
#define CLOUD_RECONNECT_INTERVAL_MS  4500U
#define BLYNK_RECONNECT_INTERVAL_MS 10000U
#define RETAINED_SYNC_INTERVAL_MS   10000U

/* ============================================================================
 * ESP32 DEVKIT V1 HARDWARE PINOUT (ADC1 ONLY for WiFi Compatibility)
 * ============================================================================ */
#define PIN_ADC_CELL_0             36 /* VP  (ADC1_CH0) */
#define PIN_ADC_CELL_1             39 /* VN  (ADC1_CH3) */
#define PIN_ADC_CELL_2             34 /* D34 (ADC1_CH6) */
#define PIN_ADC_CELL_3             35 /* D35 (ADC1_CH7) */
#define PIN_ADC_LOAD_I             32 /* D32 (ADC1_CH4) */

#define PIN_I2C_SDA                21 /* D21 */
#define PIN_I2C_SCL                22 /* D22 */

#define PIN_RELAY_DRIVE            18 /* D18 -> Relay IN (active HIGH on NPN module) */
#define PIN_RELAY_FB               19 /* D19 <- Relay NO (INPUT_PULLUP; LOW = closed) */

#define PIN_SW_WIFI_OUT            25 /* D25 -> Wi-Fi Outage Simulation Switch */
#define PIN_SW_RELAY_JAM           26 /* D26 -> Relay Mismatch Simulation Switch */
#define PIN_SW_ADC_FAULT           27 /* D27 -> ADC Freeze/Noise Simulation Switch */

#define PIN_BTN_ACK_CLR            14 /* D14 -> Operator Fault Clear / Ack Button */
#define PIN_BTN_LCD_PG             13 /* D13 -> Manual LCD Page Advance Button */

#define PIN_LED_NORMAL             4  /* D4  -> Green LED */
#define PIN_LED_DEGRADED           5  /* D5  -> Yellow LED */
#define PIN_LED_FAULT              2  /* D2  -> Red LED */
#define PIN_LED_WIFI               15 /* D15 -> Blue LED */

#ifdef __cplusplus
}
#endif

#endif /* BMS_CONFIG_H */

