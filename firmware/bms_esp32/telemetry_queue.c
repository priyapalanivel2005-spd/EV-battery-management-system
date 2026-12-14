#include "telemetry_queue.h"
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

void telemetry_init(TelemetryEngine *te) {
    if (!te) return;
    memset(te, 0, sizeof(*te));
}

void telemetry_compute_risk_and_advice(const BmsCellAnalysis *bms,
                                       const FaultFsm *fsm,
                                       const SafetyRelaySystem *relay,
                                       bool wifi_ok,
                                       uint8_t *out_risk_score,
                                       uint8_t *out_health_pct,
                                       char *out_advice,
                                       size_t advice_len) {
    int imb_pts = 0;
    int soc_pts = 0;
    int fsm_pts = 0;
    int sys_pts = 0;
    int total;
    FaultId active_fid;

    if (!bms || !fsm || !relay) return;

    /* 1. Imbalance + Trend component (0..35 pts) */
    if (bms->adaptive_crit_mv > 1.0f) {
        float ratio = bms->imbalance_mv / bms->adaptive_crit_mv;
        imb_pts = clamp_int((int)(ratio * 25.0f), 0, 25);
    }
    if (bms->trend == BMS_TREND_INCREASING) {
        imb_pts += 10;
    } else if (bms->trend == BMS_TREND_STABLE && bms->imbalance_warn) {
        imb_pts += 4;
    }
    imb_pts = clamp_int(imb_pts, 0, 35);

    /* 2. SoC Extremity component (0..20 pts) */
    if (bms->pack_soc_pct < 20.0f) {
        soc_pts = clamp_int((int)(20.0f - bms->pack_soc_pct), 0, 20);
    } else if (bms->pack_soc_pct > 90.0f) {
        soc_pts = clamp_int((int)((bms->pack_soc_pct - 90.0f) * 2.0f), 0, 20);
    }

    /* 3. State Machine & Fault Frequency component (0..30 pts) */
    switch (fsm->state) {
        case FSM_DEGRADED: fsm_pts = 12; break;
        case FSM_FAILSAFE: fsm_pts = 24; break;
        case FSM_SHUTDOWN: fsm_pts = 30; break;
        default:           fsm_pts = 0;  break;
    }
    fsm_pts = clamp_int(fsm_pts + (int)(fsm->total_fault_count > 4U ? 6U : fsm->total_fault_count), 0, 30);

    /* 4. Sensor, Relay & Comm Health component (0..15 pts) */
    if (relay->fault_adc_frozen || relay->fault_oor || relay->fault_sensor_spike) sys_pts += 6;
    if (relay->fault_relay_mismatch) sys_pts += 6;
    if (!wifi_ok) sys_pts += 3;
    sys_pts = clamp_int(sys_pts, 0, 15);

    total = clamp_int(imb_pts + soc_pts + fsm_pts + sys_pts, 0, 100);
    if (out_risk_score) *out_risk_score = (uint8_t)total;
    if (out_health_pct) *out_health_pct = (uint8_t)(100 - total);

    if (!out_advice || advice_len == 0U) return;

    active_fid = (fsm->active_fault_id != FAULT_NONE) ? fsm->active_fault_id : fsm->latched_fault_id;
    if (fsm->state == FSM_SHUTDOWN) {
        snprintf(out_advice, advice_len,
                 "SHUTDOWN LATCHED (%s): Isolate pack, inspect %s, clear fault & press ACK.",
                 fault_id_to_str(active_fid), fault_source_to_str(fsm->latched_fault_src));
    } else if (relay->fault_relay_mismatch) {
        snprintf(out_advice, advice_len,
                 "RELAY MISMATCH: Check contactor coil & NO feedback wiring before re-closing.");
    } else if (relay->fault_adc_frozen) {
        snprintf(out_advice, advice_len,
                 "ADC FROZEN: Verify cell tap harness & ADC DMA clock; readings stalled.");
    } else if (relay->fault_oor) {
        snprintf(out_advice, advice_len,
                 "SENSOR OUT-OF-RANGE: Check open/shorted cell sense wire (C%u/C%u).",
                 (unsigned)(bms->weakest_cell_idx + 1U), (unsigned)(bms->strongest_cell_idx + 1U));
    } else if (relay->fault_ov) {
        snprintf(out_advice, advice_len,
                 "CELL OVERVOLTAGE C%u (%.2fV): Stop charging immediately; verify top balance.",
                 (unsigned)(bms->strongest_cell_idx + 1U), (double)bms->strongest_cell_v);
    } else if (relay->fault_uv) {
        snprintf(out_advice, advice_len,
                 "CELL UNDERVOLTAGE C%u (%.2fV): Reduce load & recharge weak cell promptly.",
                 (unsigned)(bms->weakest_cell_idx + 1U), (double)bms->weakest_cell_v);
    } else if (relay->fault_oc) {
        snprintf(out_advice, advice_len,
                 "OVERCURRENT (%.1fA / %.1fC): Shed heavy pack load to protect cells.",
                 (double)bms->load_current_a, (double)bms->discharge_c_rate);
    } else if (bms->imbalance_crit || bms->imbalance_warn) {
        snprintf(out_advice, advice_len,
                 "Cell C%u lagging %.0fmV vs C%u (%s): Schedule cell balancing check.",
                 (unsigned)(bms->weakest_cell_idx + 1U), (double)bms->imbalance_mv,
                 (unsigned)(bms->strongest_cell_idx + 1U), bms_trend_to_str(bms->trend));
    } else if (!wifi_ok) {
        snprintf(out_advice, advice_len,
                 "WiFi OFFLINE: Local protection active; telemetry buffered in FIFO queue.");
    } else if (bms->pack_soc_pct < 20.0f) {
        snprintf(out_advice, advice_len,
                 "Low Pack SoC (%.0f%%): Plan recharge cycle; adaptive limits widened.",
                 (double)bms->pack_soc_pct);
    } else {
        snprintf(out_advice, advice_len,
                 "Pack nominal (dV %.0fmV, SoC %.0f%%): Continue routine telemetry monitoring.",
                 (double)bms->imbalance_mv, (double)bms->pack_soc_pct);
    }
}

void telemetry_capture_snapshot(TelemetryEngine *te,
                                const BmsEngine *bms_eng,
                                const FaultFsm *fsm,
                                const SafetyRelaySystem *relay,
                                int32_t rssi_dbm,
                                bool wifi_ok,
                                bool cloud_ok,
                                uint8_t lcd_save_pct,
                                uint32_t now_ms,
                                TelemetrySnapshot *out_snap) {
    const BmsCellAnalysis *a = bms_engine_get_analysis(bms_eng);
    uint8_t i;
    if (!te || !a || !fsm || !relay || !out_snap) return;

    memset(out_snap, 0, sizeof(*out_snap));
    out_snap->seq = te->next_seq + 1U;
    out_snap->timestamp_ms = now_ms;
    out_snap->uptime_s = now_ms / 1000U;

    for (i = 0U; i < BMS_NUM_CELLS; ++i) {
        out_snap->cells_v[i] = bms_engine_get_cell_voltage(bms_eng, i);
        out_snap->cells_soc[i] = bms_engine_get_cell_soc(bms_eng, i);
    }

    out_snap->weak_idx = a->weakest_cell_idx;
    out_snap->strong_idx = a->strongest_cell_idx;
    out_snap->weak_v = a->weakest_cell_v;
    out_snap->strong_v = a->strongest_cell_v;
    out_snap->pack_v = a->pack_voltage_v;
    out_snap->avg_v = a->avg_cell_v;
    out_snap->pack_soc = a->pack_soc_pct;
    out_snap->current_a = a->load_current_a;
    out_snap->c_rate = a->discharge_c_rate;
    out_snap->imbalance_mv = a->imbalance_mv;
    out_snap->slope_mv_s = a->imbalance_slope_mv_s;
    out_snap->trend = a->trend;
    out_snap->adapt_warn_mv = a->adaptive_warn_mv;
    out_snap->adapt_crit_mv = a->adaptive_crit_mv;

    out_snap->fsm_state = fsm->state;
    out_snap->fault_id = (fsm->active_fault_id != FAULT_NONE) ? fsm->active_fault_id : fsm->latched_fault_id;
    out_snap->fault_src = (fsm->active_fault_src != FAULT_SRC_NONE) ? fsm->active_fault_src : fsm->latched_fault_src;
    out_snap->fault_count = fsm->total_fault_count;
    out_snap->rec_stage = fsm->rec_stage;

    out_snap->relay_cmd = relay->relay_command_closed;
    out_snap->relay_fb = relay->relay_feedback_closed;
    out_snap->relay_state = relay->relay_state;

    out_snap->rssi_dbm = rssi_dbm;
    out_snap->wifi_ok = wifi_ok;
    out_snap->cloud_ok = cloud_ok;
    out_snap->noise_spikes = relay->noise_spike_count;
    out_snap->load_steps = relay->genuine_load_step_count;
    out_snap->lcd_save_pct = lcd_save_pct;
    out_snap->is_critical_event = (fsm->state == FSM_FAILSAFE || fsm->state == FSM_SHUTDOWN);

    telemetry_compute_risk_and_advice(a, fsm, relay, wifi_ok,
                                      &out_snap->risk_score,
                                      &out_snap->health_pct,
                                      out_snap->advice,
                                      sizeof(out_snap->advice));
}

bool telemetry_should_emit(const TelemetryEngine *te,
                           const TelemetrySnapshot *cur,
                           bool fsm_transitioned,
                           uint32_t now_ms) {
    uint8_t i;
    const TelemetrySnapshot *prev;
    if (!te || !cur) return false;
    if (!te->has_emitted) return true;

    /* Immediate priority triggers bypass minimum rate limit */
    prev = &te->last_emitted;
    if (fsm_transitioned ||
        cur->fsm_state != prev->fsm_state ||
        cur->fault_id != prev->fault_id ||
        cur->relay_cmd != prev->relay_cmd ||
        cur->relay_fb != prev->relay_fb ||
        cur->rec_stage != prev->rec_stage ||
        cur->wifi_ok != prev->wifi_ok) {
        return true;
    }

    if ((uint32_t)(now_ms - te->last_emit_ms) >= TELEMETRY_HEARTBEAT_MS) {
        return true;
    }

    if ((uint32_t)(now_ms - te->last_emit_ms) < TELEMETRY_MIN_EVENT_MS) {
        return false;
    }

    if (fabsf(cur->current_a - prev->current_a) >= CURRENT_DELTA_EVENT_A ||
        fabsf(cur->imbalance_mv - prev->imbalance_mv) >= IMBALANCE_DELTA_EVENT_MV ||
        abs((int)cur->risk_score - (int)prev->risk_score) >= RISK_DELTA_EVENT_PTS ||
        cur->trend != prev->trend) {
        return true;
    }

    for (i = 0U; i < BMS_NUM_CELLS; ++i) {
        if (fabsf(cur->cells_v[i] - prev->cells_v[i]) * 1000.0f >= CELL_DELTA_EVENT_MV) {
            return true;
        }
    }

    return false;
}

void telemetry_record_emission(TelemetryEngine *te, const TelemetrySnapshot *snap, uint32_t now_ms) {
    if (!te || !snap) return;
    te->next_seq = snap->seq;
    te->last_emitted = *snap;
    te->has_emitted = true;
    te->last_emit_ms = now_ms;

    if ((te->hist_count == 0U) ||
        ((uint32_t)(now_ms - te->last_hist_ms) >= 2000U) ||
        snap->is_critical_event) {
        HistorySample *h = &te->history[te->hist_head];
        h->timestamp_ms = snap->timestamp_ms;
        h->pack_v = snap->pack_v;
        h->soc = snap->pack_soc;
        h->imb_mv = snap->imbalance_mv;
        h->warn_mv = snap->adapt_warn_mv;
        h->crit_mv = snap->adapt_crit_mv;
        h->current_a = snap->current_a;
        h->risk_score = snap->risk_score;
        h->fsm_state = (uint8_t)snap->fsm_state;

        te->hist_head = (uint8_t)((te->hist_head + 1U) % HISTORY_RING_CAPACITY);
        if (te->hist_count < HISTORY_RING_CAPACITY) {
            te->hist_count++;
        }
        te->last_hist_ms = now_ms;
    }
}

bool telemetry_enqueue_offline(TelemetryEngine *te, const TelemetrySnapshot *snap) {
    if (!te || !snap) return false;

    if (te->count == OFFLINE_QUEUE_CAPACITY) {
        /* Prefer evicting oldest non-critical packet to preserve fault transitions */
        uint8_t evict_offset = 0U;
        uint8_t i;
        for (i = 0U; i < te->count; ++i) {
            uint8_t idx = (uint8_t)((te->tail + i) % OFFLINE_QUEUE_CAPACITY);
            if (!te->queue[idx].is_critical_event) {
                evict_offset = i;
                break;
            }
        }
        /* Shift preceding entries forward if evicting an interior non-critical item */
        for (i = evict_offset; i > 0U; --i) {
            uint8_t dst = (uint8_t)((te->tail + i) % OFFLINE_QUEUE_CAPACITY);
            uint8_t src = (uint8_t)((te->tail + i - 1U) % OFFLINE_QUEUE_CAPACITY);
            te->queue[dst] = te->queue[src];
        }
        te->tail = (uint8_t)((te->tail + 1U) % OFFLINE_QUEUE_CAPACITY);
        te->count--;
        te->total_dropped++;
    }

    te->queue[te->head] = *snap;
    te->head = (uint8_t)((te->head + 1U) % OFFLINE_QUEUE_CAPACITY);
    te->count++;
    return true;
}

bool telemetry_peek_offline(const TelemetryEngine *te, TelemetrySnapshot *out_snap) {
    if (!te || !out_snap || te->count == 0U) return false;
    *out_snap = te->queue[te->tail];
    return true;
}

bool telemetry_pop_offline(TelemetryEngine *te) {
    if (!te || te->count == 0U) return false;
    te->tail = (uint8_t)((te->tail + 1U) % OFFLINE_QUEUE_CAPACITY);
    te->count--;
    te->total_queued_replayed++;
    return true;
}

const char* telemetry_wifi_quality_str(bool wifi_ok, int32_t rssi_dbm) {
    if (!wifi_ok) return "OFFLINE";
    if (rssi_dbm >= -55) return "EXCELLENT";
    if (rssi_dbm >= -70) return "GOOD";
    if (rssi_dbm >= -85) return "FAIR";
    return "POOR";
}

static size_t safe_append(char *buf, size_t buf_size, size_t pos, const char *str) {
    size_t len;
    if (!buf || pos >= buf_size) return pos;
    len = strlen(str);
    if (pos + len >= buf_size) {
        len = buf_size - pos - 1U;
    }
    memcpy(buf + pos, str, len);
    buf[pos + len] = '\0';
    return pos + len;
}

size_t telemetry_format_json(const TelemetryEngine *te,
                             const TelemetrySnapshot *snap,
                             bool is_queued,
                             uint32_t now_ms,
                             char *buf,
                             size_t buf_size) {
    size_t pos = 0U;
    int n;
    uint8_t i;
    uint32_t age_ms = is_queued && (now_ms >= snap->timestamp_ms) ? (now_ms - snap->timestamp_ms) : 0U;

    if (!te || !snap || !buf || buf_size < 64U) return 0U;

    n = snprintf(buf + pos, buf_size - pos,
                 "{\"dev\":\"%s\",\"seq\":%lu,\"ts_ms\":%lu,\"uptime_s\":%lu,"
                 "\"mode\":\"%s\",\"is_queued\":%s,\"q_age_ms\":%lu,"
                 "\"num_cells\":%u,\"cells\":[",
                 BMS_DEVICE_ID,
                 (unsigned long)snap->seq,
                 (unsigned long)snap->timestamp_ms,
                 (unsigned long)snap->uptime_s,
                 is_queued ? "QUEUED" : "LIVE",
                 is_queued ? "true" : "false",
                 (unsigned long)age_ms,
                 (unsigned)BMS_NUM_CELLS);
    if (n > 0) pos += (size_t)n;

    for (i = 0U; i < BMS_NUM_CELLS; ++i) {
        n = snprintf(buf + pos, buf_size - pos, "%s%.3f", (i > 0U) ? "," : "", (double)snap->cells_v[i]);
        if (n > 0 && pos + (size_t)n < buf_size) pos += (size_t)n;
    }

    pos = safe_append(buf, buf_size, pos, "],\"cell_soc\":[");
    for (i = 0U; i < BMS_NUM_CELLS; ++i) {
        n = snprintf(buf + pos, buf_size - pos, "%s%.1f", (i > 0U) ? "," : "", (double)snap->cells_soc[i]);
        if (n > 0 && pos + (size_t)n < buf_size) pos += (size_t)n;
    }

    n = snprintf(buf + pos, buf_size - pos,
                 "],\"weak_idx\":%u,\"weak_v\":%.3f,\"strong_idx\":%u,\"strong_v\":%.3f,"
                 "\"pack_v\":%.2f,\"avg_v\":%.3f,\"soc\":%.1f,\"current_a\":%.2f,\"c_rate\":%.2f,"
                 "\"imbalance_mv\":%.1f,\"slope_mv_s\":%.2f,\"trend\":\"%s\","
                 "\"adapt_warn_mv\":%.1f,\"adapt_crit_mv\":%.1f,"
                 "\"fsm_state\":%u,\"fsm_str\":\"%s\",\"fault_id\":%u,\"fault_str\":\"%s\","
                 "\"fault_src\":\"%s\",\"fault_count\":%lu,\"rec_stage\":\"%s\","
                 "\"relay_cmd\":%s,\"relay_fb\":%s,\"relay_str\":\"%s\","
                 "\"rssi\":%ld,\"wifi_ok\":%s,\"wifi_quality\":\"%s\",\"cloud_ok\":%s,"
                 "\"queue_depth\":%u,\"queue_cap\":%u,\"sent_total\":%lu,\"replayed_total\":%lu,\"dropped_total\":%lu,"
                 "\"risk_score\":%u,\"health_pct\":%u,\"noise_spikes\":%lu,\"load_steps\":%lu,"
                 "\"lcd_save_pct\":%u,\"ram_bms_bytes\":%lu,\"advice\":\"%s\"}",
                 (unsigned)snap->weak_idx, (double)snap->weak_v,
                 (unsigned)snap->strong_idx, (double)snap->strong_v,
                 (double)snap->pack_v, (double)snap->avg_v, (double)snap->pack_soc,
                 (double)snap->current_a, (double)snap->c_rate,
                 (double)snap->imbalance_mv, (double)snap->slope_mv_s,
                 bms_trend_to_str(snap->trend),
                 (double)snap->adapt_warn_mv, (double)snap->adapt_crit_mv,
                 (unsigned)snap->fsm_state, fsm_state_to_str(snap->fsm_state),
                 (unsigned)snap->fault_id, fault_id_to_str(snap->fault_id),
                 fault_source_to_str(snap->fault_src),
                 (unsigned long)snap->fault_count,
                 recovery_stage_to_str(snap->rec_stage),
                 snap->relay_cmd ? "true" : "false",
                 snap->relay_fb ? "true" : "false",
                 safety_relay_state_str(snap->relay_state),
                 (long)snap->rssi_dbm,
                 snap->wifi_ok ? "true" : "false",
                 telemetry_wifi_quality_str(snap->wifi_ok, snap->rssi_dbm),
                 snap->cloud_ok ? "true" : "false",
                 (unsigned)te->count, (unsigned)OFFLINE_QUEUE_CAPACITY,
                 (unsigned long)te->total_sent,
                 (unsigned long)te->total_queued_replayed,
                 (unsigned long)te->total_dropped,
                 (unsigned)snap->risk_score, (unsigned)snap->health_pct,
                 (unsigned long)snap->noise_spikes, (unsigned long)snap->load_steps,
                 (unsigned)snap->lcd_save_pct,
                 (unsigned long)sizeof(BmsEngine),
                 snap->advice);
    if (n > 0 && pos + (size_t)n < buf_size) {
        pos += (size_t)n;
    } else if (buf_size > 0U) {
        buf[buf_size - 1U] = '\0';
        pos = strlen(buf);
    }
    return pos;
}

size_t telemetry_format_faults_json(const FaultFsm *fsm, char *buf, size_t buf_size) {
    uint8_t total;
    uint8_t start;
    uint8_t i;
    size_t pos = 0U;
    int n;
    bool first = true;

    if (!fsm || !buf || buf_size < 32U) return 0U;

    total = fault_fsm_get_log_count(fsm);
    /* Send latest 10 entries to guarantee comfortable fit in 2KB MQTT buffer */
    start = (total > 10U) ? (uint8_t)(total - 10U) : 0U;

    pos = safe_append(buf, buf_size, pos, "{\"items\":[");
    for (i = start; i < total; ++i) {
        const FsmTransitionLogEntry *e = fault_fsm_get_log_entry(fsm, i);
        if (!e) continue;
        if (pos + 160U >= buf_size) break;

        n = snprintf(buf + pos, buf_size - pos,
                     "%s{\"seq\":%lu,\"ts\":%lu,\"prev\":\"%s\",\"next\":\"%s\","
                     "\"fid\":\"%s\",\"src\":\"%s\",\"msg\":\"%s\"}",
                     first ? "" : ",",
                     (unsigned long)e->seq,
                     (unsigned long)e->timestamp_ms,
                     fsm_state_to_str(e->prev_state),
                     fsm_state_to_str(e->new_state),
                     fault_id_to_str(e->fault_id),
                     fault_source_to_str(e->fault_source),
                     e->detail);
        if (n > 0 && pos + (size_t)n < buf_size) {
            pos += (size_t)n;
            first = false;
        }
    }
    pos = safe_append(buf, buf_size, pos, "]}");
    return pos;
}

size_t telemetry_format_history_json(const TelemetryEngine *te, char *buf, size_t buf_size) {
    uint8_t count;
    uint8_t start;
    uint8_t i;
    uint8_t oldest;
    size_t pos = 0U;
    int n;
    bool first = true;

    if (!te || !buf || buf_size < 32U) return 0U;

    count = te->hist_count;
    start = (count > 18U) ? (uint8_t)(count - 18U) : 0U;
    oldest = (uint8_t)((te->hist_head + HISTORY_RING_CAPACITY - count) % HISTORY_RING_CAPACITY);

    pos = safe_append(buf, buf_size, pos, "{\"points\":[");
    for (i = start; i < count; ++i) {
        const HistorySample *h = &te->history[(oldest + i) % HISTORY_RING_CAPACITY];
        if (pos + 96U >= buf_size) break;

        n = snprintf(buf + pos, buf_size - pos,
                     "%s[%lu,%.2f,%.1f,%.1f,%.1f,%.1f,%.1f,%u,%u]",
                     first ? "" : ",",
                     (unsigned long)h->timestamp_ms,
                     (double)h->pack_v,
                     (double)h->soc,
                     (double)h->imb_mv,
                     (double)h->warn_mv,
                     (double)h->crit_mv,
                     (double)h->current_a,
                     (unsigned)h->risk_score,
                     (unsigned)h->fsm_state);
        if (n > 0 && pos + (size_t)n < buf_size) {
            pos += (size_t)n;
            first = false;
        }
    }
    pos = safe_append(buf, buf_size, pos, "]}");
    return pos;
}
