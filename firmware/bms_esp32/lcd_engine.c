#include "lcd_engine.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void format_row20(char dst[LCD_COLS + 1], const char *fmt, ...) {
    char tmp[64];
    va_list args;
    size_t len;
    uint8_t i;

    va_start(args, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, args);
    va_end(args);

    len = strlen(tmp);
    for (i = 0U; i < LCD_COLS; ++i) {
        dst[i] = (i < len) ? tmp[i] : ' ';
    }
    dst[LCD_COLS] = '\0';
}

static const char* short_fsm_tag(FsmState s) {
    switch (s) {
        case FSM_NORMAL:   return "NORMAL";
        case FSM_DEGRADED: return "DEGRAD";
        case FSM_FAILSAFE: return "FAILSF";
        case FSM_SHUTDOWN: return "SHUTDN";
        default:           return "UNK   ";
    }
}

static const char* short_trend_tag(BmsTrend t) {
    switch (t) {
        case BMS_TREND_INCREASING: return "INC^";
        case BMS_TREND_DECREASING: return "DECv";
        default:                   return "STBL";
    }
}

static const char* short_relay_tag(RelayState st) {
    switch (st) {
        case RELAY_ST_OPEN:             return "OPEN";
        case RELAY_ST_CLOSING_DEBOUNCE: return "CLSN";
        case RELAY_ST_CLOSED:           return "CLSD";
        case RELAY_ST_TRIPPED:          return "TRIP";
        default:                        return "UNK ";
    }
}

static void render_fault_override(LcdEngine *lcd,
                                  const BmsCellAnalysis *a,
                                  const FaultFsm *fsm,
                                  const SafetyRelaySystem *relay) {
    FaultId fid = (fsm->active_fault_id != FAULT_NONE) ? fsm->active_fault_id : fsm->latched_fault_id;
    FaultSource fsrc = (fsm->active_fault_src != FAULT_SRC_NONE) ? fsm->active_fault_src : fsm->latched_fault_src;

    format_row20(lcd->target[0], "! CRITICAL FAULT !  ");
    format_row20(lcd->target[1], "ST:%-6s SRC:%-5s",
                 short_fsm_tag(fsm->state), fault_source_to_str(fsrc));
    format_row20(lcd->target[2], "ID:%-13s #%lu",
                 fault_id_to_str(fid), (unsigned long)fsm->total_fault_count);

    if (fsm->state == FSM_SHUTDOWN) {
        format_row20(lcd->target[3], "REL:%-4s PRESS ACK! ",
                     short_relay_tag(relay->relay_state));
    } else if (fsm->rec_stage != REC_NONE) {
        format_row20(lcd->target[3], "REL:%-4s REC:%-7s",
                     short_relay_tag(relay->relay_state),
                     recovery_stage_to_str(fsm->rec_stage));
    } else {
        format_row20(lcd->target[3], "REL:%-4s dV:%4.0fmV  ",
                     short_relay_tag(relay->relay_state),
                     (double)a->imbalance_mv);
    }
}

static void render_page(LcdEngine *lcd,
                        const BmsEngine *bms_eng,
                        const FaultFsm *fsm,
                        const SafetyRelaySystem *relay,
                        const LcdNetSummary *net) {
    const BmsCellAnalysis *a = bms_engine_get_analysis(bms_eng);

    switch (lcd->current_page) {
        case 0U: {
            /* Page 1: Pack Overview */
            format_row20(lcd->target[0], "BMS%2uS %-6s %3.0f%%",
                         (unsigned)a->num_cells,
                         short_fsm_tag(fsm->state),
                         (double)a->pack_soc_pct);
            format_row20(lcd->target[1], "Vp:%5.2fV I:%5.1fA",
                         (double)a->pack_voltage_v,
                         (double)a->load_current_a);
            format_row20(lcd->target[2], "MnC%u:%4.2f MxC%u:%4.2f",
                         (unsigned)(a->weakest_cell_idx + 1U),
                         (double)a->weakest_cell_v,
                         (unsigned)(a->strongest_cell_idx + 1U),
                         (double)a->strongest_cell_v);
            format_row20(lcd->target[3], "dV:%4.0fmV %-4s P1/4",
                         (double)a->imbalance_mv,
                         short_trend_tag(a->trend));
            break;
        }
        case 1U: {
            /* Page 2: Cell Voltages (4 per subpage) + Adaptive Thresholds */
            uint8_t base = (uint8_t)(lcd->cell_subpage * 4U);
            uint8_t c0 = base;
            uint8_t c1 = (uint8_t)(base + 1U);
            uint8_t c2 = (uint8_t)(base + 2U);
            uint8_t c3 = (uint8_t)(base + 3U);

            if (c1 < a->num_cells) {
                format_row20(lcd->target[0], "C%02u:%4.2fV C%02u:%4.2fV",
                             (unsigned)(c0 + 1U), (double)bms_engine_get_cell_voltage(bms_eng, c0),
                             (unsigned)(c1 + 1U), (double)bms_engine_get_cell_voltage(bms_eng, c1));
            } else {
                format_row20(lcd->target[0], "C%02u:%4.2fV          ",
                             (unsigned)(c0 + 1U), (double)bms_engine_get_cell_voltage(bms_eng, c0));
            }

            if (c3 < a->num_cells) {
                format_row20(lcd->target[1], "C%02u:%4.2fV C%02u:%4.2fV",
                             (unsigned)(c2 + 1U), (double)bms_engine_get_cell_voltage(bms_eng, c2),
                             (unsigned)(c3 + 1U), (double)bms_engine_get_cell_voltage(bms_eng, c3));
            } else if (c2 < a->num_cells) {
                format_row20(lcd->target[1], "C%02u:%4.2fV          ",
                             (unsigned)(c2 + 1U), (double)bms_engine_get_cell_voltage(bms_eng, c2));
            } else {
                format_row20(lcd->target[1], "All Cells Sampled  ");
            }

            format_row20(lcd->target[2], "AdpW:%3.0f AdpC:%3.0fmV",
                         (double)a->adaptive_warn_mv,
                         (double)a->adaptive_crit_mv);
            format_row20(lcd->target[3], "Rt:%4.2fC R:%3u P2/4",
                         (double)a->discharge_c_rate,
                         (unsigned)net->risk_score);
            break;
        }
        case 2U: {
            /* Page 3: System State, Relay & Fault FSM */
            uint32_t hrs = net->uptime_s / 3600U;
            uint32_t mins = (net->uptime_s % 3600U) / 60U;
            uint32_t secs = net->uptime_s % 60U;

            format_row20(lcd->target[0], "FSM:%-6s Rel:%-4s",
                         short_fsm_tag(fsm->state),
                         short_relay_tag(relay->relay_state));
            format_row20(lcd->target[1], "Src:%-5s Flts:%4lu",
                         fault_source_to_str(fsm->active_fault_src),
                         (unsigned long)fsm->total_fault_count);
            format_row20(lcd->target[2], "Fb:%-5s Rec:%-7s",
                         (relay->relay_feedback_closed == relay->relay_command_closed) ? "MATCH" : "MISM!",
                         recovery_stage_to_str(fsm->rec_stage));
            format_row20(lcd->target[3], "Up %02lu:%02lu:%02lu    P3/4",
                         (unsigned long)hrs, (unsigned long)mins, (unsigned long)secs);
            break;
        }
        default: {
            /* Page 4: Telemetry, Wi-Fi & Queue Health */
            format_row20(lcd->target[0], "WiFi:%-3s RSSI:%4lddB",
                         net->wifi_connected ? "OK " : "OFF",
                         (long)(net->wifi_connected ? net->rssi_dbm : -120));
            format_row20(lcd->target[1], "MQTT:%-3s Blynk:%-3s",
                         net->mqtt_connected ? "ON " : "OFF",
                         net->blynk_connected ? "ON " : "OFF");
            format_row20(lcd->target[2], "Q:%2u/%2u  Tx:%6lu",
                         (unsigned)net->queue_depth,
                         (unsigned)OFFLINE_QUEUE_CAPACITY,
                         (unsigned long)net->packets_sent);
            format_row20(lcd->target[3], "LCD Save:%3u%%  P4/4",
                         (unsigned)lcd->efficiency_pct);
            break;
        }
    }
}

static void flush_diff_to_hal(LcdEngine *lcd) {
    uint8_t r;
    char span[LCD_COLS + 1];

    if (!lcd->hal.set_cursor || !lcd->hal.print_str) return;

    for (r = 0U; r < LCD_ROWS; ++r) {
        uint8_t c = 0U;
        while (c < LCD_COLS) {
            if (lcd->target[r][c] == lcd->shadow[r][c]) {
                lcd->chars_skipped++;
                c++;
            } else {
                uint8_t start = c;
                uint8_t len = 0U;
                while (c < LCD_COLS && lcd->target[r][c] != lcd->shadow[r][c]) {
                    span[len++] = lcd->target[r][c];
                    lcd->shadow[r][c] = lcd->target[r][c];
                    lcd->chars_written++;
                    c++;
                }
                span[len] = '\0';
                lcd->hal.set_cursor(start, r);
                lcd->hal.print_str(span);
                lcd->i2c_span_writes++;
            }
        }
    }

    {
        uint32_t total = lcd->chars_written + lcd->chars_skipped;
        if (total > 0U) {
            lcd->efficiency_pct = (uint8_t)((lcd->chars_skipped * 100U) / total);
        }
    }
}

void lcd_engine_init(LcdEngine *lcd, LcdHalCallbacks hal, uint32_t now_ms) {
    uint8_t r, c;
    if (!lcd) return;
    memset(lcd, 0, sizeof(*lcd));
    lcd->hal = hal;
    lcd->last_refresh_ms = now_ms;
    lcd->last_page_rotate_ms = now_ms;
    lcd->last_rendered_fsm = FSM_NORMAL;

    /* Invalid sentinel forces initial full character draw without lcd.clear() */
    for (r = 0U; r < LCD_ROWS; ++r) {
        for (c = 0U; c < LCD_COLS; ++c) {
            lcd->shadow[r][c] = '\x01';
            lcd->target[r][c] = ' ';
        }
        lcd->shadow[r][LCD_COLS] = '\0';
        lcd->target[r][LCD_COLS] = '\0';
    }
}

void lcd_engine_next_page(LcdEngine *lcd, uint32_t now_ms) {
    uint8_t total_subpages;
    if (!lcd) return;
    total_subpages = (uint8_t)((BMS_NUM_CELLS + 3U) / 4U);
    if (lcd->current_page == 1U && (lcd->cell_subpage + 1U) < total_subpages) {
        lcd->cell_subpage++;
    } else {
        lcd->cell_subpage = 0U;
        lcd->current_page = (uint8_t)((lcd->current_page + 1U) % LCD_NUM_PAGES);
    }
    lcd->last_page_rotate_ms = now_ms;
    lcd->last_refresh_ms = 0U; /* Trigger immediate refresh on next tick */
}

void lcd_engine_force_redraw(LcdEngine *lcd) {
    uint8_t r, c;
    if (!lcd) return;
    for (r = 0U; r < LCD_ROWS; ++r) {
        for (c = 0U; c < LCD_COLS; ++c) {
            lcd->shadow[r][c] = '\x01';
        }
    }
    lcd->last_refresh_ms = 0U;
}

void lcd_engine_update(LcdEngine *lcd,
                       const BmsEngine *bms_eng,
                       const FaultFsm *fsm,
                       const SafetyRelaySystem *relay,
                       const LcdNetSummary *net,
                       uint32_t now_ms) {
    bool is_critical;
    bool state_edge;
    bool refresh_due;

    if (!lcd || !bms_eng || !fsm || !relay || !net) return;

    is_critical = (fsm->state == FSM_FAILSAFE || fsm->state == FSM_SHUTDOWN);
    state_edge = (fsm->state != lcd->last_rendered_fsm) || (is_critical != lcd->fault_override_active);

    if (!is_critical && ((uint32_t)(now_ms - lcd->last_page_rotate_ms) >= LCD_PAGE_ROTATE_MS)) {
        lcd_engine_next_page(lcd, now_ms);
    }

    refresh_due = (lcd->last_refresh_ms == 0U) ||
                  ((uint32_t)(now_ms - lcd->last_refresh_ms) >= LCD_REFRESH_INTERVAL_MS);

    /* Critical fault override bypasses refresh throttle for instant operator alert */
    if (!state_edge && !refresh_due) {
        return;
    }

    lcd->last_refresh_ms = now_ms;
    lcd->last_rendered_fsm = fsm->state;
    lcd->fault_override_active = is_critical;

    if (is_critical) {
        render_fault_override(lcd, bms_engine_get_analysis(bms_eng), fsm, relay);
    } else {
        render_page(lcd, bms_eng, fsm, relay, net);
    }

    flush_diff_to_hal(lcd);
}

