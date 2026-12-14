#ifndef TELEMETRY_QUEUE_H
#define TELEMETRY_QUEUE_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "bms_config.h"
#include "bms_engine.h"
#include "fault_fsm.h"
#include "safety_relay.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t    seq;
    uint32_t    timestamp_ms;
    uint32_t    uptime_s;
    float       cells_v[BMS_NUM_CELLS];
    float       cells_soc[BMS_NUM_CELLS];
    uint8_t     weak_idx;
    uint8_t     strong_idx;
    float       weak_v;
    float       strong_v;
    float       pack_v;
    float       avg_v;
    float       pack_soc;
    float       current_a;
    float       c_rate;
    float       imbalance_mv;
    float       slope_mv_s;
    BmsTrend    trend;
    float       adapt_warn_mv;
    float       adapt_crit_mv;
    FsmState    fsm_state;
    FaultId     fault_id;
    FaultSource fault_src;
    uint32_t    fault_count;
    RecoveryStage rec_stage;
    bool        relay_cmd;
    bool        relay_fb;
    RelayState  relay_state;
    int32_t     rssi_dbm;
    bool        wifi_ok;
    bool        cloud_ok;
    uint8_t     risk_score;
    uint8_t     health_pct;
    uint32_t    noise_spikes;
    uint32_t    load_steps;
    uint8_t     lcd_save_pct;
    bool        is_critical_event;
    char        advice[96];
} TelemetrySnapshot;

typedef struct {
    uint32_t timestamp_ms;
    float    pack_v;
    float    soc;
    float    imb_mv;
    float    warn_mv;
    float    crit_mv;
    float    current_a;
    uint8_t  risk_score;
    uint8_t  fsm_state;
} HistorySample;

typedef struct {
    TelemetrySnapshot queue[OFFLINE_QUEUE_CAPACITY];
    uint8_t           head;
    uint8_t           tail;
    uint8_t           count;

    HistorySample     history[HISTORY_RING_CAPACITY];
    uint8_t           hist_head;
    uint8_t           hist_count;

    TelemetrySnapshot last_emitted;
    bool              has_emitted;
    uint32_t          last_emit_ms;
    uint32_t          last_hist_ms;
    uint32_t          next_seq;
    uint32_t          total_sent;
    uint32_t          total_queued_replayed;
    uint32_t          total_dropped;
} TelemetryEngine;

/** Initialize event-driven telemetry engine, offline FIFO queue, and history ring. */
void telemetry_init(TelemetryEngine *te);

/** Compute composite risk score (0..100), SoH/health index, and human-readable advice. */
void telemetry_compute_risk_and_advice(const BmsCellAnalysis *bms,
                                       const FaultFsm *fsm,
                                       const SafetyRelaySystem *relay,
                                       bool wifi_ok,
                                       uint8_t *out_risk_score,
                                       uint8_t *out_health_pct,
                                       char *out_advice,
                                       size_t advice_len);

/** Build a snapshot from live subsystem states. */
void telemetry_capture_snapshot(TelemetryEngine *te,
                                const BmsEngine *bms_eng,
                                const FaultFsm *fsm,
                                const SafetyRelaySystem *relay,
                                int32_t rssi_dbm,
                                bool wifi_ok,
                                bool cloud_ok,
                                uint8_t lcd_save_pct,
                                uint32_t now_ms,
                                TelemetrySnapshot *out_snap);

/** Check if an event-driven emission should happen now (meaningful delta or heartbeat). */
bool telemetry_should_emit(const TelemetryEngine *te,
                           const TelemetrySnapshot *cur,
                           bool fsm_transitioned,
                           uint32_t now_ms);

/** Mark snapshot as committed/emitted for future delta comparisons and append to history ring. */
void telemetry_record_emission(TelemetryEngine *te, const TelemetrySnapshot *snap, uint32_t now_ms);

/** Enqueue event into fixed-size FIFO offline buffer when cloud link is unavailable. */
bool telemetry_enqueue_offline(TelemetryEngine *te, const TelemetrySnapshot *snap);

/** Peek oldest queued event without removing (returns false if empty). */
bool telemetry_peek_offline(const TelemetryEngine *te, TelemetrySnapshot *out_snap);

/** Pop oldest queued event after successful transmission. */
bool telemetry_pop_offline(TelemetryEngine *te);

/** Map RSSI dBm to human-readable quality string. */
const char* telemetry_wifi_quality_str(bool wifi_ok, int32_t rssi_dbm);

/** Format single telemetry packet JSON (mode = LIVE or QUEUED). Returns bytes written. */
size_t telemetry_format_json(const TelemetryEngine *te,
                             const TelemetrySnapshot *snap,
                             bool is_queued,
                             uint32_t now_ms,
                             char *buf,
                             size_t buf_size);

/** Format structured fault transition log JSON for retained cloud storage. */
size_t telemetry_format_faults_json(const FaultFsm *fsm, char *buf, size_t buf_size);

/** Format retained rolling history JSON for browser reopening continuity. */
size_t telemetry_format_history_json(const TelemetryEngine *te, char *buf, size_t buf_size);

#ifdef __cplusplus
}
#endif

#endif /* TELEMETRY_QUEUE_H */

