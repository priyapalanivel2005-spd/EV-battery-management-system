#ifndef BMS_ENGINE_H
#define BMS_ENGINE_H

#include "bms_config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BMS_TREND_STABLE = 0,
    BMS_TREND_INCREASING = 1,
    BMS_TREND_DECREASING = 2
} BmsTrend;

typedef struct {
    uint32_t timestamp_ms;
    float imbalance_mv;
} BmsTrendSample;

typedef struct {
    uint8_t  num_cells;
    uint8_t  weakest_cell_idx;
    uint8_t  strongest_cell_idx;
    float    weakest_cell_v;
    float    strongest_cell_v;
    float    pack_voltage_v;
    float    avg_cell_v;
    float    imbalance_mv;
    float    imbalance_slope_mv_s;
    BmsTrend trend;
    float    pack_soc_pct;
    float    load_current_a;
    float    discharge_c_rate;
    float    adaptive_warn_mv;
    float    adaptive_crit_mv;
    bool     imbalance_warn;
    bool     imbalance_crit;
    uint32_t last_update_ms;
    uint32_t last_exec_us;
} BmsCellAnalysis;

typedef struct {
    float           cell_v[BMS_NUM_CELLS];
    float           cell_raw_v[BMS_NUM_CELLS];
    float           cell_soc[BMS_NUM_CELLS];
    BmsTrendSample  trend_ring[BMS_TREND_WINDOW];
    uint8_t         trend_head;
    uint8_t         trend_count;
    bool            initialized;
    BmsCellAnalysis analysis;
} BmsEngine;

typedef struct {
    uint8_t  compiled_cells;
    uint32_t bms_engine_bytes;
    uint32_t per_cell_marginal_bytes;
    uint32_t projected_16cell_bytes;
    uint32_t last_exec_us;
} BmsScalabilityInfo;

/** Initialize the modular BMS engine and zero all cell & trend buffers. */
void bms_engine_init(BmsEngine *eng);

/**
 * Update cell measurements, weakest/strongest stats, adaptive thresholds,
 * OCV+IR SoC estimation, and OLS imbalance slope trend.
 */
void bms_engine_update(BmsEngine *eng,
                       const float raw_voltages[BMS_NUM_CELLS],
                       float load_current_a,
                       uint32_t now_ms,
                       uint32_t exec_us);

/** Read-only clean interface exposing all pack & imbalance analysis metrics. */
const BmsCellAnalysis* bms_engine_get_analysis(const BmsEngine *eng);

/** Get filtered voltage for a specific cell (0 .. BMS_NUM_CELLS - 1). */
float bms_engine_get_cell_voltage(const BmsEngine *eng, uint8_t idx);

/** Get raw unfiltered voltage for a specific cell. */
float bms_engine_get_cell_raw_voltage(const BmsEngine *eng, uint8_t idx);

/** Get estimated SoC percentage (0..100%) for a specific cell. */
float bms_engine_get_cell_soc(const BmsEngine *eng, uint8_t idx);

/** Convert BmsTrend enum to short printable string. */
const char* bms_trend_to_str(BmsTrend trend);

/** Populate compile-time and runtime scalability sizing metrics (4..16 cells). */
void bms_engine_get_scalability(const BmsEngine *eng, BmsScalabilityInfo *out);

#ifdef __cplusplus
}
#endif

#endif /* BMS_ENGINE_H */

