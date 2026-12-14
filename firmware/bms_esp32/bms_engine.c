#include "bms_engine.h"
#include <math.h>
#include <stddef.h>
#include <string.h>

typedef struct {
    float voltage;
    float soc;
} OcvPoint;

/* Piecewise Li-ion NMC open-circuit voltage lookup table */
static const OcvPoint kOcvTable[] = {
    { 3.00f,   0.0f },
    { 3.30f,   5.0f },
    { 3.48f,  15.0f },
    { 3.60f,  25.0f },
    { 3.68f,  40.0f },
    { 3.74f,  55.0f },
    { 3.82f,  70.0f },
    { 3.94f,  85.0f },
    { 4.08f,  95.0f },
    { 4.20f, 100.0f }
};

#define OCV_TABLE_LEN (sizeof(kOcvTable) / sizeof(kOcvTable[0]))

static float clamp_f(float val, float lo, float hi) {
    if (val < lo) return lo;
    if (val > hi) return hi;
    return val;
}

static float estimate_cell_soc(float terminal_v, float load_current_a) {
    /* Compensate terminal voltage sag using IR drop: V_ocv = V_term + I * R_int */
    float ocv = terminal_v + (load_current_a * CELL_INTERNAL_RES_OHM);
    size_t i;

    if (ocv <= kOcvTable[0].voltage) {
        return 0.0f;
    }
    if (ocv >= kOcvTable[OCV_TABLE_LEN - 1U].voltage) {
        return 100.0f;
    }

    for (i = 0U; i < OCV_TABLE_LEN - 1U; ++i) {
        if (ocv >= kOcvTable[i].voltage && ocv <= kOcvTable[i + 1U].voltage) {
            float dv = kOcvTable[i + 1U].voltage - kOcvTable[i].voltage;
            float frac = (dv > 0.0001f) ? ((ocv - kOcvTable[i].voltage) / dv) : 0.0f;
            return kOcvTable[i].soc + frac * (kOcvTable[i + 1U].soc - kOcvTable[i].soc);
        }
    }
    return 50.0f;
}

static float compute_imbalance_slope_mv_s(const BmsEngine *eng) {
    uint8_t n = eng->trend_count;
    uint8_t oldest_idx;
    uint32_t t0;
    double sum_x = 0.0;
    double sum_y = 0.0;
    double sum_xx = 0.0;
    double sum_xy = 0.0;
    double denom;
    uint8_t k;

    if (n < 3U) {
        return 0.0f;
    }

    oldest_idx = (uint8_t)((eng->trend_head + BMS_TREND_WINDOW - n) % BMS_TREND_WINDOW);
    t0 = eng->trend_ring[oldest_idx].timestamp_ms;

    for (k = 0U; k < n; ++k) {
        uint8_t idx = (uint8_t)((oldest_idx + k) % BMS_TREND_WINDOW);
        double x = (double)(eng->trend_ring[idx].timestamp_ms - t0) * 0.001; /* seconds */
        double y = (double)eng->trend_ring[idx].imbalance_mv;
        sum_x += x;
        sum_y += y;
        sum_xx += x * x;
        sum_xy += x * y;
    }

    denom = ((double)n * sum_xx) - (sum_x * sum_x);
    if (fabs(denom) < 1e-6) {
        return 0.0f;
    }
    return (float)((((double)n * sum_xy) - (sum_x * sum_y)) / denom);
}

static void compute_adaptive_thresholds(float soc_pct,
                                        float c_rate,
                                        float *out_warn_mv,
                                        float *out_crit_mv) {
    float soc_allowance = 0.0f;
    float c_allowance;

    if (soc_pct < 25.0f) {
        soc_allowance = (25.0f - soc_pct) * 1.4f;
    } else if (soc_pct > 85.0f) {
        soc_allowance = (soc_pct - 85.0f) * 1.2f;
    }

    c_allowance = clamp_f(c_rate, 0.0f, 5.0f) * 18.0f;

    *out_warn_mv = clamp_f(IMBALANCE_BASE_WARN_MV + soc_allowance + c_allowance,
                           IMBALANCE_MIN_WARN_MV, IMBALANCE_MAX_WARN_MV);
    *out_crit_mv = clamp_f(IMBALANCE_BASE_CRIT_MV + (1.5f * soc_allowance) + (1.6f * c_allowance),
                           IMBALANCE_MIN_CRIT_MV, IMBALANCE_MAX_CRIT_MV);
}

void bms_engine_init(BmsEngine *eng) {
    uint8_t i;
    if (!eng) return;

    memset(eng, 0, sizeof(*eng));
    for (i = 0U; i < BMS_NUM_CELLS; ++i) {
        eng->cell_v[i] = 3.75f;
        eng->cell_raw_v[i] = 3.75f;
        eng->cell_soc[i] = 60.0f;
    }
    eng->analysis.num_cells = BMS_NUM_CELLS;
    eng->analysis.weakest_cell_v = 3.75f;
    eng->analysis.strongest_cell_v = 3.75f;
    eng->analysis.pack_voltage_v = 3.75f * (float)BMS_NUM_CELLS;
    eng->analysis.avg_cell_v = 3.75f;
    eng->analysis.pack_soc_pct = 60.0f;
    eng->analysis.adaptive_warn_mv = IMBALANCE_BASE_WARN_MV;
    eng->analysis.adaptive_crit_mv = IMBALANCE_BASE_CRIT_MV;
    eng->analysis.trend = BMS_TREND_STABLE;
}

void bms_engine_update(BmsEngine *eng,
                       const float raw_voltages[BMS_NUM_CELLS],
                       float load_current_a,
                       uint32_t now_ms,
                       uint32_t exec_us) {
    uint8_t i;
    uint8_t weak_idx = 0U;
    uint8_t strong_idx = 0U;
    float min_v;
    float max_v;
    float pack_v = 0.0f;
    float soc_sum = 0.0f;
    float clamped_i = clamp_f(load_current_a, 0.0f, LOAD_MAX_CURRENT_A * 1.5f);
    float warn_mv = IMBALANCE_BASE_WARN_MV;
    float crit_mv = IMBALANCE_BASE_CRIT_MV;
    float slope;

    if (!eng || !raw_voltages) return;

    for (i = 0U; i < BMS_NUM_CELLS; ++i) {
        float raw = raw_voltages[i];
        eng->cell_raw_v[i] = raw;

        if (!eng->initialized) {
            eng->cell_v[i] = raw;
        } else {
            /* EMA smoothing reduces measurement jitter while preserving step tracking */
            eng->cell_v[i] = (0.35f * raw) + (0.65f * eng->cell_v[i]);
        }

        eng->cell_soc[i] = estimate_cell_soc(eng->cell_v[i], clamped_i);
        pack_v += eng->cell_v[i];
        soc_sum += eng->cell_soc[i];
    }
    eng->initialized = true;

    min_v = eng->cell_v[0];
    max_v = eng->cell_v[0];
    for (i = 1U; i < BMS_NUM_CELLS; ++i) {
        if (eng->cell_v[i] < min_v) {
            min_v = eng->cell_v[i];
            weak_idx = i;
        }
        if (eng->cell_v[i] > max_v) {
            max_v = eng->cell_v[i];
            strong_idx = i;
        }
    }

    eng->analysis.num_cells = BMS_NUM_CELLS;
    eng->analysis.weakest_cell_idx = weak_idx;
    eng->analysis.strongest_cell_idx = strong_idx;
    eng->analysis.weakest_cell_v = min_v;
    eng->analysis.strongest_cell_v = max_v;
    eng->analysis.pack_voltage_v = pack_v;
    eng->analysis.avg_cell_v = pack_v / (float)BMS_NUM_CELLS;
    eng->analysis.imbalance_mv = (max_v - min_v) * 1000.0f;

    /* Pack SoC anchored by weakest cell dominance at low SoC */
    {
        float avg_soc = soc_sum / (float)BMS_NUM_CELLS;
        float min_soc = eng->cell_soc[weak_idx];
        eng->analysis.pack_soc_pct = (0.60f * min_soc) + (0.40f * avg_soc);
    }

    eng->analysis.load_current_a = clamped_i;
    eng->analysis.discharge_c_rate = clamped_i / CELL_NOMINAL_CAPACITY_AH;

    compute_adaptive_thresholds(eng->analysis.pack_soc_pct,
                                eng->analysis.discharge_c_rate,
                                &warn_mv,
                                &crit_mv);
    eng->analysis.adaptive_warn_mv = warn_mv;
    eng->analysis.adaptive_crit_mv = crit_mv;

    /* Record trend window at most every 250ms so 16 samples span ~4.0 seconds */
    if ((eng->trend_count == 0U) ||
        ((uint32_t)(now_ms - eng->trend_ring[(eng->trend_head + BMS_TREND_WINDOW - 1U) % BMS_TREND_WINDOW].timestamp_ms) >= 250U)) {
        eng->trend_ring[eng->trend_head].timestamp_ms = now_ms;
        eng->trend_ring[eng->trend_head].imbalance_mv = eng->analysis.imbalance_mv;
        eng->trend_head = (uint8_t)((eng->trend_head + 1U) % BMS_TREND_WINDOW);
        if (eng->trend_count < BMS_TREND_WINDOW) {
            eng->trend_count++;
        }
    }

    slope = compute_imbalance_slope_mv_s(eng);
    eng->analysis.imbalance_slope_mv_s = slope;
    if (slope > BMS_SLOPE_DEADBAND_MV_S) {
        eng->analysis.trend = BMS_TREND_INCREASING;
    } else if (slope < -BMS_SLOPE_DEADBAND_MV_S) {
        eng->analysis.trend = BMS_TREND_DECREASING;
    } else {
        eng->analysis.trend = BMS_TREND_STABLE;
    }

    /* Hysteresis for imbalance warning & critical states */
    if (eng->analysis.imbalance_warn) {
        if (eng->analysis.imbalance_mv < (warn_mv - IMBALANCE_HYST_MV)) {
            eng->analysis.imbalance_warn = false;
        }
    } else if (eng->analysis.imbalance_mv >= warn_mv) {
        eng->analysis.imbalance_warn = true;
    }

    if (eng->analysis.imbalance_crit) {
        if (eng->analysis.imbalance_mv < (crit_mv - IMBALANCE_HYST_MV)) {
            eng->analysis.imbalance_crit = false;
        }
    } else if (eng->analysis.imbalance_mv >= crit_mv) {
        eng->analysis.imbalance_crit = true;
    }

    eng->analysis.last_update_ms = now_ms;
    eng->analysis.last_exec_us = exec_us;
}

const BmsCellAnalysis* bms_engine_get_analysis(const BmsEngine *eng) {
    return eng ? &eng->analysis : NULL;
}

float bms_engine_get_cell_voltage(const BmsEngine *eng, uint8_t idx) {
    if (!eng || idx >= BMS_NUM_CELLS) return 0.0f;
    return eng->cell_v[idx];
}

float bms_engine_get_cell_raw_voltage(const BmsEngine *eng, uint8_t idx) {
    if (!eng || idx >= BMS_NUM_CELLS) return 0.0f;
    return eng->cell_raw_v[idx];
}

float bms_engine_get_cell_soc(const BmsEngine *eng, uint8_t idx) {
    if (!eng || idx >= BMS_NUM_CELLS) return 0.0f;
    return eng->cell_soc[idx];
}

const char* bms_trend_to_str(BmsTrend trend) {
    switch (trend) {
        case BMS_TREND_INCREASING: return "INCREASING";
        case BMS_TREND_DECREASING: return "DECREASING";
        default:                   return "STABLE";
    }
}

void bms_engine_get_scalability(const BmsEngine *eng, BmsScalabilityInfo *out) {
    uint32_t per_cell = (uint32_t)(sizeof(float) * 3U); /* cell_v + cell_raw_v + cell_soc */
    uint32_t base_bytes = (uint32_t)sizeof(BmsEngine) - (per_cell * BMS_NUM_CELLS);
    if (!out) return;

    out->compiled_cells = BMS_NUM_CELLS;
    out->bms_engine_bytes = (uint32_t)sizeof(BmsEngine);
    out->per_cell_marginal_bytes = per_cell;
    out->projected_16cell_bytes = base_bytes + (per_cell * 16U);
    out->last_exec_us = eng ? eng->analysis.last_exec_us : 0U;
}
