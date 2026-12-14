#ifndef LCD_ENGINE_H
#define LCD_ENGINE_H

#include "bms_config.h"
#include "bms_engine.h"
#include "fault_fsm.h"
#include "safety_relay.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void (*set_cursor)(uint8_t col, uint8_t row);
    void (*print_str)(const char *str);
} LcdHalCallbacks;

typedef struct {
    int32_t  rssi_dbm;
    bool     wifi_connected;
    bool     mqtt_connected;
    bool     blynk_connected;
    uint8_t  queue_depth;
    uint32_t packets_sent;
    uint8_t  risk_score;
    uint32_t uptime_s;
} LcdNetSummary;

typedef struct {
    char            target[LCD_ROWS][LCD_COLS + 1];
    char            shadow[LCD_ROWS][LCD_COLS + 1];
    LcdHalCallbacks hal;
    uint8_t         current_page;
    uint8_t         cell_subpage;
    uint32_t        last_refresh_ms;
    uint32_t        last_page_rotate_ms;
    FsmState        last_rendered_fsm;
    bool            fault_override_active;
    uint32_t        chars_written;
    uint32_t        chars_skipped;
    uint32_t        i2c_span_writes;
    uint8_t         efficiency_pct;
} LcdEngine;

/** Initialize flicker-free LCD engine and seed shadow buffer for full initial draw. */
void lcd_engine_init(LcdEngine *lcd, LcdHalCallbacks hal, uint32_t now_ms);

/** Advance page manually (from operator button or remote command). */
void lcd_engine_next_page(LcdEngine *lcd, uint32_t now_ms);

/** Reset shadow buffer without calling lcd.clear() to force diff redraw. */
void lcd_engine_force_redraw(LcdEngine *lcd);

/**
 * Non-blocking LCD update tick:
 * - Immediately overrides normal pages on FAILSAFE/SHUTDOWN transitions.
 * - Rotates pages every LCD_PAGE_ROTATE_MS.
 * - Refreshes display at LCD_REFRESH_INTERVAL_MS writing ONLY changed characters.
 */
void lcd_engine_update(LcdEngine *lcd,
                       const BmsEngine *bms_eng,
                       const FaultFsm *fsm,
                       const SafetyRelaySystem *relay,
                       const LcdNetSummary *net,
                       uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* LCD_ENGINE_H */

