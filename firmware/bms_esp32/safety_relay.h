#ifndef SAFETY_RELAY_H
#define SAFETY_RELAY_H

#include "bms_config.h"
#include "bms_engine.h"
#include "fault_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RELAY_ST_OPEN = 0,
    RELAY_ST_CLOSING_DEBOUNCE = 1,
    RELAY_ST_CLOSED = 2,
    RELAY_ST_TRIPPED = 3
} RelayState;

typedef struct {
    float   samples[SENSOR_WINDOW_SIZE];
    uint8_t head;
    uint8_t count;
    float   prev_raw;
    float   median;
    float   mad;
    uint8_t spike_streak;
    uint8_t sustained_ticks;
} SensorChannelStats;

typedef struct {
    /* Sliding window stats per cell + 1 load current channel */
    SensorChannelStats cell_stats[BMS_NUM_CELLS];
    SensorChannelStats load_stats;
    float              sanitized_cells[BMS_NUM_CELLS];
    float              sanitized_load_a;

    /* Debounce timers (ms) */
    uint32_t ov_since_ms;
    uint32_t uv_since_ms;
    uint32_t oc_since_ms;
    uint32_t imb_crit_since_ms;
    uint32_t imb_warn_since_ms;
    uint32_t oor_since_ms;
    uint32_t relay_mismatch_since_ms;
    uint32_t adc_freeze_since_ms;
    uint32_t spike_fault_since_ms;

    /* Latched debounced fault states (hysteresis) */
    bool fault_ov;
    bool fault_uv;
    bool fault_oc;
    bool fault_imb_crit;
    bool fault_imb_warn;
    bool fault_oor;
    bool fault_adc_frozen;
    bool fault_relay_mismatch;
    bool fault_relay_welded;
    bool fault_sensor_spike;

    /* Freeze detection */
    uint32_t last_adc_conv_seq;
    float    prev_pack_sum;

    /* Statistical metrics */
    uint32_t noise_spike_count;
    uint32_t genuine_load_step_count;
    uint32_t last_noise_spike_ms;

    /* Relay actuator & anti-chatter state */
    RelayState relay_state;
    bool       relay_command_closed;
    bool       relay_feedback_closed;
    uint32_t   relay_last_edge_ms;
    uint32_t   relay_close_req_since_ms;
    bool       relay_close_pending;
} SafetyRelaySystem;

/** Initialize safety & anti-chatter relay subsystem. */
void safety_relay_init(SafetyRelaySystem *sys, uint32_t now_ms);

/**
 * Stage 1: Analyze raw ADC samples using sliding-window median/MAD to separate
 * sensor spikes/OOR/frozen readings from genuine rapid load transitions.
 * Produces sanitized voltages for BMS engine consumption.
 */
void safety_filter_sensors(SafetyRelaySystem *sys,
                           const float raw_cells[BMS_NUM_CELLS],
                           float raw_load_a,
                           uint32_t adc_conv_seq,
                           bool hw_adc_freeze_fault,
                           uint32_t now_ms,
                           float out_sanitized_cells[BMS_NUM_CELLS],
                           float *out_sanitized_load_a);

/**
 * Stage 2: Evaluate all electrical/sensor/relay/comm protections with
 * hysteresis & debounce, drive the Fault FSM, and enforce anti-chatter relay control.
 */
void safety_relay_evaluate(SafetyRelaySystem *sys,
                           const BmsCellAnalysis *bms,
                           FaultFsm *fsm,
                           bool raw_relay_fb_closed,
                           bool hw_relay_jam_fault,
                           bool comm_offline,
                           bool operator_ack_pulse,
                           uint32_t now_ms);

bool safety_relay_get_command(const SafetyRelaySystem *sys);
const char* safety_relay_state_str(RelayState st);

#ifdef __cplusplus
}
#endif

#endif /* SAFETY_RELAY_H */
