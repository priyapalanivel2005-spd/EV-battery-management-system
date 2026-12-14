#ifndef FAULT_FSM_H
#define FAULT_FSM_H

#include "bms_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Exact 4 operating states mandated by Task 4 */
typedef enum {
    FSM_NORMAL   = 0,
    FSM_DEGRADED = 1,
    FSM_FAILSAFE = 2,
    FSM_SHUTDOWN = 3
} FsmState;

/* Fault source isolation categories */
typedef enum {
    FAULT_SRC_NONE  = 0,
    FAULT_SRC_CELL  = 1,
    FAULT_SRC_RELAY = 2,
    FAULT_SRC_COMM  = 3,
    FAULT_SRC_ADC   = 4
} FaultSource;

typedef enum {
    FAULT_NONE                = 0,
    FAULT_CELL_IMBALANCE_WARN = 1,
    FAULT_CELL_IMBALANCE_CRIT = 2,
    FAULT_CELL_OVERVOLTAGE    = 3,
    FAULT_CELL_UNDERVOLTAGE   = 4,
    FAULT_OVERCURRENT         = 5,
    FAULT_RELAY_MISMATCH      = 6,
    FAULT_ADC_FROZEN          = 7,
    FAULT_ADC_OUT_OF_RANGE    = 8,
    FAULT_ADC_NOISE_SPIKE     = 9,
    FAULT_COMM_LINK_LOSS      = 10,
    FAULT_CRITICAL_LATCHED    = 11
} FaultId;

typedef enum {
    FSM_EVT_NONE             = 0,
    FSM_EVT_WARN_ACTIVE      = 1,
    FSM_EVT_WARN_CLEARED     = 2,
    FSM_EVT_CRITICAL_FAULT   = 3,
    FSM_EVT_FATAL_OR_REPEAT  = 4,
    FSM_EVT_RECOVERY_PASSED  = 5,
    FSM_EVT_OPERATOR_ACK     = 6
} FsmEvent;

typedef enum {
    REC_NONE           = 0,
    REC_COOLDOWN_WAIT  = 1,
    REC_VERIFY_SENSORS = 2,
    REC_VERIFY_RELAY   = 3,
    REC_STABILITY_HOLD = 4
} RecoveryStage;

/* Explicit deterministic transition table entry */
typedef struct {
    FsmState from_state;
    FsmEvent event;
    FsmState to_state;
    const char *rule_name;
} FsmTransitionEntry;

/* Structured audit log entry */
typedef struct {
    uint32_t    seq;
    uint32_t    timestamp_ms;
    FsmState    prev_state;
    FsmState    new_state;
    FaultId     fault_id;
    FaultSource fault_source;
    char        detail[36];
} FsmTransitionLogEntry;

typedef struct {
    FsmState      state;
    FaultId       active_fault_id;
    FaultSource   active_fault_src;
    FaultId       latched_fault_id;
    FaultSource   latched_fault_src;
    RecoveryStage rec_stage;
    uint32_t      state_entered_ms;
    uint32_t      rec_stage_entered_ms;
    uint16_t      rec_clean_samples;
    uint32_t      total_fault_count;
    uint32_t      failsafe_timestamps[FAILSAFE_ESCALATE_COUNT];
    uint8_t       failsafe_ring_head;
    uint8_t       failsafe_ring_count;
    uint32_t      transition_seq;
    bool          transition_dirty;
    FsmTransitionLogEntry log[FSM_LOG_CAPACITY];
    uint8_t       log_head;
    uint8_t       log_count;
} FaultFsm;

/** Initialize the Fault FSM in FSM_NORMAL and log startup entry. */
void fault_fsm_init(FaultFsm *fsm, uint32_t now_ms);

/** Look up deterministic transition in the static transition table. */
FsmState fault_fsm_lookup_transition(FsmState current, FsmEvent evt, bool *matched);

/**
 * Step the deterministic Fault State Machine & structured recovery verification.
 * Returns true if a state transition occurred during this step.
 */
bool fault_fsm_step(FaultFsm *fsm,
                    bool crit_fault_active,
                    bool fatal_fault_active,
                    bool warn_fault_active,
                    FaultId fault_id,
                    FaultSource fault_src,
                    bool sensors_clean_tick,
                    bool relay_fb_verified,
                    bool operator_ack_pulse,
                    uint32_t now_ms);

/** Helper indicating whether recovery verification expects the relay closed for feedback test. */
bool fault_fsm_requests_relay_closed(const FaultFsm *fsm);

/** Read transition log entries in chronological order (0 = oldest available). */
uint8_t fault_fsm_get_log_count(const FaultFsm *fsm);
const FsmTransitionLogEntry* fault_fsm_get_log_entry(const FaultFsm *fsm, uint8_t chrono_idx);

/** Clear/consume dirty flag after telemetry captures a transition. */
void fault_fsm_clear_dirty(FaultFsm *fsm);

const char* fsm_state_to_str(FsmState s);
const char* fault_source_to_str(FaultSource src);
const char* fault_id_to_str(FaultId id);
const char* recovery_stage_to_str(RecoveryStage stage);

#ifdef __cplusplus
}
#endif

#endif /* FAULT_FSM_H */

