#include "safety_relay.h"
#include <math.h>
#include <stddef.h>
#include <string.h>

static void sort_floats(float *arr, uint8_t n) {
    uint8_t i, j;
    for (i = 1U; i < n; ++i) {
        float key = arr[i];
        j = i;
        while (j > 0U && arr[j - 1U] > key) {
            arr[j] = arr[j - 1U];
            j--;
        }
        arr[j] = key;
    }
}

static void push_window_and_stats(SensorChannelStats *st, float sample) {
    float tmp[SENSOR_WINDOW_SIZE];
    float devs[SENSOR_WINDOW_SIZE];
    uint8_t i;
    uint8_t n;

    st->samples[st->head] = sample;
    st->head = (uint8_t)((st->head + 1U) % SENSOR_WINDOW_SIZE);
    if (st->count < SENSOR_WINDOW_SIZE) {
        st->count++;
    }

    n = st->count;
    for (i = 0U; i < n; ++i) {
        tmp[i] = st->samples[i];
    }
    sort_floats(tmp, n);
    st->median = tmp[n / 2U];

    for (i = 0U; i < n; ++i) {
        devs[i] = fabsf(st->samples[i] - st->median);
    }
    sort_floats(devs, n);
    st->mad = devs[n / 2U];
}

static bool debounce_flag(bool condition,
                          uint32_t *since_ms,
                          uint32_t onset_ms,
                          uint32_t clear_ms,
                          bool current_flag,
                          uint32_t now_ms) {
    if (condition) {
        if (!current_flag) {
            if (*since_ms == 0U) {
                *since_ms = now_ms ? now_ms : 1U;
            }
            if ((uint32_t)(now_ms - *since_ms) >= onset_ms) {
                *since_ms = 0U;
                return true;
            }
        } else {
            *since_ms = 0U;
        }
        return current_flag;
    } else {
        if (current_flag) {
            if (*since_ms == 0U) {
                *since_ms = now_ms ? now_ms : 1U;
            }
            if ((uint32_t)(now_ms - *since_ms) >= clear_ms) {
                *since_ms = 0U;
                return false;
            }
        } else {
            *since_ms = 0U;
        }
        return current_flag;
    }
}

void safety_relay_init(SafetyRelaySystem *sys, uint32_t now_ms) {
    uint8_t i;
    if (!sys) return;
    memset(sys, 0, sizeof(*sys));
    for (i = 0U; i < BMS_NUM_CELLS; ++i) {
        sys->sanitized_cells[i] = 3.75f;
        sys->cell_stats[i].prev_raw = 3.75f;
        sys->cell_stats[i].median = 3.75f;
    }
    sys->relay_state = RELAY_ST_CLOSED;
    sys->relay_command_closed = true;
    sys->relay_feedback_closed = true;
    sys->relay_last_edge_ms = now_ms;
}

void safety_filter_sensors(SafetyRelaySystem *sys,
                           const float raw_cells[BMS_NUM_CELLS],
                           float raw_load_a,
                           uint32_t adc_conv_seq,
                           bool hw_adc_freeze_fault,
                           uint32_t now_ms,
                           float out_sanitized_cells[BMS_NUM_CELLS],
                           float *out_sanitized_load_a) {
    uint8_t i;
    bool any_oor = false;
    bool any_jump = false;
    uint8_t positive_step_cells = 0U;
    uint8_t negative_step_cells = 0U;
    float pack_sum = 0.0f;
    float di;
    bool seq_stalled;

    if (!sys || !raw_cells) return;

    /* Update load current window first to correlate load steps against cell steps */
    if (sys->load_stats.count == 0U) {
        sys->load_stats.prev_raw = raw_load_a;
    }
    di = raw_load_a - sys->load_stats.prev_raw;
    push_window_and_stats(&sys->load_stats, raw_load_a);
    sys->load_stats.prev_raw = raw_load_a;
    sys->sanitized_load_a = sys->load_stats.median;

    /* Count coherent step movements across cells */
    for (i = 0U; i < BMS_NUM_CELLS; ++i) {
        float r = raw_cells[i];
        float dv;
        if (sys->cell_stats[i].count == 0U) {
            sys->cell_stats[i].prev_raw = r;
        }
        dv = r - sys->cell_stats[i].prev_raw;
        if (dv > 0.04f) positive_step_cells++;
        if (dv < -0.04f) negative_step_cells++;
        pack_sum += r;
        if (r < CELL_V_OOR_LOW || r > CELL_V_OOR_HIGH) {
            any_oor = true;
        }
    }

    /* Check ADC frozen condition: sequence counter stopped or explicit freeze flag */
    seq_stalled = hw_adc_freeze_fault ||
                  ((adc_conv_seq == sys->last_adc_conv_seq) &&
                   (fabsf(pack_sum - sys->prev_pack_sum) < 0.001f));
    sys->last_adc_conv_seq = adc_conv_seq;
    sys->prev_pack_sum = pack_sum;

    sys->fault_adc_frozen = debounce_flag(seq_stalled,
                                          &sys->adc_freeze_since_ms,
                                          ADC_FREEZE_TIMEOUT_MS,
                                          300U,
                                          sys->fault_adc_frozen,
                                          now_ms);

    sys->fault_oor = debounce_flag(any_oor,
                                   &sys->oor_since_ms,
                                   RELAY_HARD_DEBOUNCE_MS,
                                   RELAY_CLEAR_DEBOUNCE_MS,
                                   sys->fault_oor,
                                   now_ms);

    /* Genuine rapid load step vs isolated sensor noise/jump discrimination */
    {
        bool genuine_load_change = (fabsf(di) >= LOAD_STEP_MIN_DELTA_A) &&
                                   ((positive_step_cells >= (BMS_NUM_CELLS / 2U)) ||
                                    (negative_step_cells >= (BMS_NUM_CELLS / 2U)));
        if (genuine_load_change) {
            sys->genuine_load_step_count++;
        }

        for (i = 0U; i < BMS_NUM_CELLS; ++i) {
            float raw = raw_cells[i];
            float step = fabsf(raw - sys->cell_stats[i].prev_raw);
            float dev_from_med = fabsf(raw - sys->cell_stats[i].median);
            float noise_gate = (sys->cell_stats[i].mad > 0.01f)
                                   ? (sys->cell_stats[i].mad * 6.0f)
                                   : SENSOR_SPIKE_DELTA_V;
            if (noise_gate < SENSOR_SPIKE_DELTA_V) {
                noise_gate = SENSOR_SPIKE_DELTA_V;
            }

            bool is_out_of_range = (raw < CELL_V_OOR_LOW || raw > CELL_V_OOR_HIGH);
            bool is_rapid_step = (step > SENSOR_SPIKE_DELTA_V);
            bool is_outlier_moving = (dev_from_med > noise_gate) && (step > 0.04f);

            if (sys->cell_stats[i].count >= 3U &&
                !genuine_load_change &&
                !is_out_of_range &&
                (is_rapid_step || is_outlier_moving)) {
                /* Sudden isolated spike: hold median for up to 2 ticks to verify persistence */
                sys->cell_stats[i].spike_streak++;
                sys->cell_stats[i].sustained_ticks = 0U;
                sys->noise_spike_count++;
                sys->last_noise_spike_ms = now_ms;
                sys->sanitized_cells[i] = sys->cell_stats[i].median;
                if (sys->cell_stats[i].spike_streak >= 3U) {
                    any_jump = true;
                }
            } else if (sys->cell_stats[i].count >= 3U &&
                       !genuine_load_change &&
                       !is_out_of_range &&
                       (dev_from_med > noise_gate)) {
                /* Signal settled at a new plateau (step <= 0.04V): verify 2 steady ticks, then accept */
                sys->cell_stats[i].sustained_ticks++;
                if (sys->cell_stats[i].sustained_ticks < 2U) {
                    sys->sanitized_cells[i] = sys->cell_stats[i].median;
                } else {
                    sys->cell_stats[i].spike_streak = 0U;
                    push_window_and_stats(&sys->cell_stats[i], raw);
                    sys->sanitized_cells[i] = raw;
                }
            } else {
                sys->cell_stats[i].spike_streak = 0U;
                sys->cell_stats[i].sustained_ticks = 0U;
                push_window_and_stats(&sys->cell_stats[i], raw);
                sys->sanitized_cells[i] = raw;
            }
            sys->cell_stats[i].prev_raw = raw;
            if (out_sanitized_cells) {
                out_sanitized_cells[i] = sys->sanitized_cells[i];
            }
        }
    }

    sys->fault_sensor_spike = debounce_flag(any_jump,
                                            &sys->spike_fault_since_ms,
                                            100U,
                                            1200U,
                                            sys->fault_sensor_spike,
                                            now_ms);

    if (out_sanitized_load_a) {
        *out_sanitized_load_a = sys->sanitized_load_a;
    }
}

void safety_relay_evaluate(SafetyRelaySystem *sys,
                           const BmsCellAnalysis *bms,
                           FaultFsm *fsm,
                           bool raw_relay_fb_closed,
                           bool hw_relay_jam_fault,
                           bool comm_offline,
                           bool operator_ack_pulse,
                           uint32_t now_ms) {
    bool ov_cond;
    bool uv_cond;
    bool oc_cond;
    bool imb_crit_cond;
    bool imb_warn_cond;
    bool mismatch_cond = false;
    bool crit_active;
    bool fatal_active;
    bool warn_active;
    bool sensors_clean;
    bool relay_fb_verified;
    bool want_closed;
    FaultId primary_fault = FAULT_NONE;
    FaultSource primary_src = FAULT_SRC_NONE;

    if (!sys || !bms || !fsm) return;

    sys->relay_feedback_closed = raw_relay_fb_closed;

    /* Hysteresis conditions for electrical cell limits */
    ov_cond = sys->fault_ov ? (bms->strongest_cell_v >= CELL_V_OV_CLEAR)
                            : (bms->strongest_cell_v >= CELL_V_OV_TRIP);
    uv_cond = sys->fault_uv ? (bms->weakest_cell_v <= CELL_V_UV_CLEAR)
                            : (bms->weakest_cell_v <= CELL_V_UV_TRIP);
    oc_cond = sys->fault_oc ? (bms->load_current_a >= PACK_OVERCURRENT_CLEAR_A)
                            : (bms->load_current_a >= PACK_OVERCURRENT_TRIP_A);

    imb_crit_cond = bms->imbalance_crit;
    imb_warn_cond = bms->imbalance_warn;

    sys->fault_ov = debounce_flag(ov_cond, &sys->ov_since_ms,
                                  RELAY_HARD_DEBOUNCE_MS, RELAY_CLEAR_DEBOUNCE_MS,
                                  sys->fault_ov, now_ms);
    sys->fault_uv = debounce_flag(uv_cond, &sys->uv_since_ms,
                                  RELAY_HARD_DEBOUNCE_MS, RELAY_CLEAR_DEBOUNCE_MS,
                                  sys->fault_uv, now_ms);
    sys->fault_oc = debounce_flag(oc_cond, &sys->oc_since_ms,
                                  RELAY_HARD_DEBOUNCE_MS, RELAY_CLEAR_DEBOUNCE_MS,
                                  sys->fault_oc, now_ms);
    sys->fault_imb_crit = debounce_flag(imb_crit_cond, &sys->imb_crit_since_ms,
                                        RELAY_FAULT_DEBOUNCE_MS, RELAY_CLEAR_DEBOUNCE_MS,
                                        sys->fault_imb_crit, now_ms);
    sys->fault_imb_warn = debounce_flag(imb_warn_cond, &sys->imb_warn_since_ms,
                                        RELAY_FAULT_DEBOUNCE_MS, RELAY_CLEAR_DEBOUNCE_MS,
                                        sys->fault_imb_warn, now_ms);

    /* Closed-loop relay feedback check after mechanical settle window */
    if ((uint32_t)(now_ms - sys->relay_last_edge_ms) >= RELAY_VERIFY_SETTLE_MS) {
        mismatch_cond = hw_relay_jam_fault || (raw_relay_fb_closed != sys->relay_command_closed);
    }
    sys->fault_relay_mismatch = debounce_flag(mismatch_cond,
                                              &sys->relay_mismatch_since_ms,
                                              RELAY_HARD_DEBOUNCE_MS,
                                              RELAY_CLEAR_DEBOUNCE_MS,
                                              sys->fault_relay_mismatch,
                                              now_ms);

    /* Welded contactor: commanded OPEN but feedback still reads CLOSED */
    sys->fault_relay_welded = sys->fault_relay_mismatch && !sys->relay_command_closed &&
                              (raw_relay_fb_closed || hw_relay_jam_fault);

    /* Fault isolation priority order */
    if (sys->fault_relay_mismatch) {
        primary_fault = FAULT_RELAY_MISMATCH;
        primary_src = FAULT_SRC_RELAY;
    } else if (sys->fault_adc_frozen) {
        primary_fault = FAULT_ADC_FROZEN;
        primary_src = FAULT_SRC_ADC;
    } else if (sys->fault_oor) {
        primary_fault = FAULT_ADC_OUT_OF_RANGE;
        primary_src = FAULT_SRC_ADC;
    } else if (sys->fault_sensor_spike) {
        primary_fault = FAULT_ADC_NOISE_SPIKE;
        primary_src = FAULT_SRC_ADC;
    } else if (sys->fault_ov) {
        primary_fault = FAULT_CELL_OVERVOLTAGE;
        primary_src = FAULT_SRC_CELL;
    } else if (sys->fault_uv) {
        primary_fault = FAULT_CELL_UNDERVOLTAGE;
        primary_src = FAULT_SRC_CELL;
    } else if (sys->fault_oc) {
        primary_fault = FAULT_OVERCURRENT;
        primary_src = FAULT_SRC_CELL;
    } else if (sys->fault_imb_crit) {
        primary_fault = FAULT_CELL_IMBALANCE_CRIT;
        primary_src = FAULT_SRC_CELL;
    } else if (sys->fault_imb_warn) {
        primary_fault = FAULT_CELL_IMBALANCE_WARN;
        primary_src = FAULT_SRC_CELL;
    } else if ((uint32_t)(now_ms - sys->last_noise_spike_ms) < 1500U && sys->last_noise_spike_ms != 0U) {
        primary_fault = FAULT_ADC_NOISE_SPIKE;
        primary_src = FAULT_SRC_ADC;
    } else if (comm_offline) {
        primary_fault = FAULT_COMM_LINK_LOSS;
        primary_src = FAULT_SRC_COMM;
    }

    fatal_active = sys->fault_relay_welded;
    crit_active = sys->fault_relay_mismatch || sys->fault_adc_frozen || sys->fault_oor ||
                  sys->fault_sensor_spike || sys->fault_ov || sys->fault_uv ||
                  sys->fault_oc || sys->fault_imb_crit;
    warn_active = sys->fault_imb_warn || comm_offline ||
                  ((uint32_t)(now_ms - sys->last_noise_spike_ms) < 1500U && sys->last_noise_spike_ms != 0U);

    sensors_clean = !sys->fault_adc_frozen && !sys->fault_oor && !sys->fault_sensor_spike &&
                    !sys->fault_ov && !sys->fault_uv && !sys->fault_oc && !sys->fault_imb_crit;

    relay_fb_verified = sys->relay_command_closed && raw_relay_fb_closed && !hw_relay_jam_fault;

    fault_fsm_step(fsm,
                   crit_active,
                   fatal_active,
                   warn_active,
                   primary_fault,
                   primary_src,
                   sensors_clean,
                   relay_fb_verified,
                   operator_ack_pulse,
                   now_ms);

    /* Anti-chatter relay actuation: instant OPEN on trip, dwell-protected CLOSE */
    want_closed = fault_fsm_requests_relay_closed(fsm);

    if (!want_closed) {
        sys->relay_close_pending = false;
        if (sys->relay_command_closed) {
            sys->relay_command_closed = false;
            sys->relay_last_edge_ms = now_ms;
            sys->relay_state = RELAY_ST_TRIPPED;
        } else {
            sys->relay_state = (fsm->state == FSM_SHUTDOWN) ? RELAY_ST_OPEN : RELAY_ST_TRIPPED;
        }
    } else {
        if (!sys->relay_command_closed) {
            /* Enforce minimum dwell off-time before closing relay (unless in verification step) */
            bool dwell_ok = ((uint32_t)(now_ms - sys->relay_last_edge_ms) >= RELAY_MIN_DWELL_MS) ||
                            (fsm->rec_stage == REC_VERIFY_RELAY);
            if (dwell_ok) {
                if (fsm->rec_stage == REC_VERIFY_RELAY) {
                    sys->relay_close_pending = false;
                    sys->relay_command_closed = true;
                    sys->relay_last_edge_ms = now_ms;
                    sys->relay_state = RELAY_ST_CLOSED;
                } else if (!sys->relay_close_pending) {
                    sys->relay_close_pending = true;
                    sys->relay_close_req_since_ms = now_ms;
                    sys->relay_state = RELAY_ST_CLOSING_DEBOUNCE;
                } else if ((uint32_t)(now_ms - sys->relay_close_req_since_ms) >= 100U) {
                    sys->relay_close_pending = false;
                    sys->relay_command_closed = true;
                    sys->relay_last_edge_ms = now_ms;
                    sys->relay_state = RELAY_ST_CLOSED;
                }
            } else {
                sys->relay_state = RELAY_ST_CLOSING_DEBOUNCE;
            }
        } else {
            sys->relay_state = RELAY_ST_CLOSED;
        }
    }
}

bool safety_relay_get_command(const SafetyRelaySystem *sys) {
    return sys ? sys->relay_command_closed : false;
}

const char* safety_relay_state_str(RelayState st) {
    switch (st) {
        case RELAY_ST_OPEN:             return "OPEN";
        case RELAY_ST_CLOSING_DEBOUNCE: return "CLOSING";
        case RELAY_ST_CLOSED:           return "CLOSED";
        case RELAY_ST_TRIPPED:          return "TRIPPED";
        default:                        return "UNK";
    }
}
