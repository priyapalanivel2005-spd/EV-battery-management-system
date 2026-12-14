#include "fault_fsm.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* Explicit Deterministic Transition Table (Task 4) */
static const FsmTransitionEntry kFsmTransitionTable[] = {
    /* From NORMAL */
    { FSM_NORMAL,   FSM_EVT_WARN_ACTIVE,     FSM_DEGRADED, "NORMAL->DEGRADED (Warn)" },
    { FSM_NORMAL,   FSM_EVT_CRITICAL_FAULT,  FSM_FAILSAFE, "NORMAL->FAILSAFE (Crit)" },
    { FSM_NORMAL,   FSM_EVT_FATAL_OR_REPEAT, FSM_SHUTDOWN, "NORMAL->SHUTDOWN (Fatal)" },

    /* From DEGRADED */
    { FSM_DEGRADED, FSM_EVT_WARN_CLEARED,    FSM_NORMAL,   "DEGRADED->NORMAL (Stable)" },
    { FSM_DEGRADED, FSM_EVT_CRITICAL_FAULT,  FSM_FAILSAFE, "DEGRADED->FAILSAFE (Crit)" },
    { FSM_DEGRADED, FSM_EVT_FATAL_OR_REPEAT, FSM_SHUTDOWN, "DEGRADED->SHUTDOWN (Fatal)" },

    /* From FAILSAFE (Never jumps directly to NORMAL; must verify -> DEGRADED first) */
    { FSM_FAILSAFE, FSM_EVT_FATAL_OR_REPEAT, FSM_SHUTDOWN, "FAILSAFE->SHUTDOWN (Escalate)" },
    { FSM_FAILSAFE, FSM_EVT_RECOVERY_PASSED, FSM_DEGRADED, "FAILSAFE->DEGRADED (Verified)" },

    /* From SHUTDOWN (Latched until explicit operator ACK + safe state -> FAILSAFE verify) */
    { FSM_SHUTDOWN, FSM_EVT_OPERATOR_ACK,    FSM_FAILSAFE, "SHUTDOWN->FAILSAFE (AckVerify)" }
};

#define TRANSITION_TABLE_LEN (sizeof(kFsmTransitionTable) / sizeof(kFsmTransitionTable[0]))

static void append_log(FaultFsm *fsm,
                       FsmState prev_s,
                       FsmState new_s,
                       FaultId fid,
                       FaultSource fsrc,
                       const char *detail,
                       uint32_t now_ms) {
    FsmTransitionLogEntry *entry = &fsm->log[fsm->log_head];
    fsm->transition_seq++;
    entry->seq = fsm->transition_seq;
    entry->timestamp_ms = now_ms;
    entry->prev_state = prev_s;
    entry->new_state = new_s;
    entry->fault_id = fid;
    entry->fault_source = fsrc;
    if (detail) {
        snprintf(entry->detail, sizeof(entry->detail), "%s", detail);
    } else {
        entry->detail[0] = '\0';
    }

    fsm->log_head = (uint8_t)((fsm->log_head + 1U) % FSM_LOG_CAPACITY);
    if (fsm->log_count < FSM_LOG_CAPACITY) {
        fsm->log_count++;
    }
    fsm->transition_dirty = true;
}

static bool record_failsafe_and_check_escalation(FaultFsm *fsm, uint32_t now_ms) {
    uint8_t recent = 0U;
    uint8_t i;

    fsm->failsafe_timestamps[fsm->failsafe_ring_head] = now_ms;
    fsm->failsafe_ring_head = (uint8_t)((fsm->failsafe_ring_head + 1U) % FAILSAFE_ESCALATE_COUNT);
    if (fsm->failsafe_ring_count < FAILSAFE_ESCALATE_COUNT) {
        fsm->failsafe_ring_count++;
    }

    for (i = 0U; i < fsm->failsafe_ring_count; ++i) {
        if ((uint32_t)(now_ms - fsm->failsafe_timestamps[i]) <= FAILSAFE_ESCALATE_WINDOW_MS) {
            recent++;
        }
    }
    return (recent >= FAILSAFE_ESCALATE_COUNT);
}

static bool apply_transition(FaultFsm *fsm,
                             FsmEvent evt,
                             FaultId fid,
                             FaultSource fsrc,
                             const char *override_detail,
                             uint32_t now_ms) {
    bool matched = false;
    FsmState next_state = fault_fsm_lookup_transition(fsm->state, evt, &matched);
    const char *rule_desc = NULL;
    size_t i;

    if (!matched || next_state == fsm->state) {
        return false;
    }

    for (i = 0U; i < TRANSITION_TABLE_LEN; ++i) {
        if (kFsmTransitionTable[i].from_state == fsm->state &&
            kFsmTransitionTable[i].event == evt) {
            rule_desc = kFsmTransitionTable[i].rule_name;
            break;
        }
    }

    append_log(fsm,
               fsm->state,
               next_state,
               fid,
               fsrc,
               override_detail ? override_detail : rule_desc,
               now_ms);

    fsm->state = next_state;
    fsm->state_entered_ms = now_ms;
    return true;
}

void fault_fsm_init(FaultFsm *fsm, uint32_t now_ms) {
    if (!fsm) return;
    memset(fsm, 0, sizeof(*fsm));
    fsm->state = FSM_NORMAL;
    fsm->state_entered_ms = now_ms;
    fsm->rec_stage = REC_NONE;
    append_log(fsm, FSM_NORMAL, FSM_NORMAL, FAULT_NONE, FAULT_SRC_NONE, "SYSTEM_BOOT_INIT", now_ms);
}

FsmState fault_fsm_lookup_transition(FsmState current, FsmEvent evt, bool *matched) {
    size_t i;
    for (i = 0U; i < TRANSITION_TABLE_LEN; ++i) {
        if (kFsmTransitionTable[i].from_state == current &&
            kFsmTransitionTable[i].event == evt) {
            if (matched) *matched = true;
            return kFsmTransitionTable[i].to_state;
        }
    }
    if (matched) *matched = false;
    return current;
}

bool fault_fsm_step(FaultFsm *fsm,
                    bool crit_fault_active,
                    bool fatal_fault_active,
                    bool warn_fault_active,
                    FaultId fault_id,
                    FaultSource fault_src,
                    bool sensors_clean_tick,
                    bool relay_fb_verified,
                    bool operator_ack_pulse,
                    uint32_t now_ms) {
    bool transitioned = false;

    if (!fsm) return false;

    fsm->active_fault_id = fault_id;
    fsm->active_fault_src = fault_src;

    if (fault_id != FAULT_NONE) {
        fsm->latched_fault_id = fault_id;
        fsm->latched_fault_src = fault_src;
    }

    switch (fsm->state) {
        case FSM_NORMAL:
            fsm->rec_stage = REC_NONE;
            if (fatal_fault_active) {
                fsm->total_fault_count++;
                transitioned = apply_transition(fsm, FSM_EVT_FATAL_OR_REPEAT, fault_id, fault_src,
                                                "FATAL_PROTECTION_TRIP", now_ms);
            } else if (crit_fault_active) {
                fsm->total_fault_count++;
                if (record_failsafe_and_check_escalation(fsm, now_ms)) {
                    transitioned = apply_transition(fsm, FSM_EVT_FATAL_OR_REPEAT,
                                                    FAULT_CRITICAL_LATCHED, fault_src,
                                                    "REPEATED_FAULT_SHUTDOWN", now_ms);
                } else {
                    transitioned = apply_transition(fsm, FSM_EVT_CRITICAL_FAULT, fault_id, fault_src,
                                                    NULL, now_ms);
                    fsm->rec_stage = REC_NONE;
                }
            } else if (warn_fault_active) {
                fsm->total_fault_count++;
                transitioned = apply_transition(fsm, FSM_EVT_WARN_ACTIVE, fault_id, fault_src,
                                                NULL, now_ms);
            }
            break;

        case FSM_DEGRADED:
            if (fatal_fault_active) {
                fsm->total_fault_count++;
                fsm->rec_stage = REC_NONE;
                transitioned = apply_transition(fsm, FSM_EVT_FATAL_OR_REPEAT, fault_id, fault_src,
                                                "FATAL_ESCALATION", now_ms);
            } else if (crit_fault_active) {
                fsm->total_fault_count++;
                fsm->rec_stage = REC_NONE;
                if (record_failsafe_and_check_escalation(fsm, now_ms)) {
                    transitioned = apply_transition(fsm, FSM_EVT_FATAL_OR_REPEAT,
                                                    FAULT_CRITICAL_LATCHED, fault_src,
                                                    "REPEATED_FAULT_SHUTDOWN", now_ms);
                } else {
                    transitioned = apply_transition(fsm, FSM_EVT_CRITICAL_FAULT, fault_id, fault_src,
                                                    NULL, now_ms);
                }
            } else if (warn_fault_active) {
                /* Hold in DEGRADED while warning persists; update active fault code */
                fsm->rec_stage = REC_NONE;
                fsm->state_entered_ms = now_ms;
            } else {
                /* Stability hold before transitioning DEGRADED -> NORMAL */
                fsm->rec_stage = REC_STABILITY_HOLD;
                if ((uint32_t)(now_ms - fsm->state_entered_ms) >= DEGRADED_RECOVERY_HOLD_MS) {
                    fsm->rec_stage = REC_NONE;
                    fsm->latched_fault_id = FAULT_NONE;
                    fsm->latched_fault_src = FAULT_SRC_NONE;
                    transitioned = apply_transition(fsm, FSM_EVT_WARN_CLEARED,
                                                    FAULT_NONE, FAULT_SRC_NONE,
                                                    "STABILITY_HOLD_PASSED", now_ms);
                }
            }
            break;

        case FSM_FAILSAFE:
            if (fatal_fault_active) {
                fsm->rec_stage = REC_NONE;
                transitioned = apply_transition(fsm, FSM_EVT_FATAL_OR_REPEAT, fault_id, fault_src,
                                                "FAILSAFE_TO_SHUTDOWN", now_ms);
                break;
            }
            /* Any active critical fault resets the structured recovery pipeline */
            if (crit_fault_active) {
                fsm->rec_stage = REC_NONE;
                fsm->rec_clean_samples = 0U;
                fsm->rec_stage_entered_ms = now_ms;
                break;
            }

            /* Structured multi-stage verification recovery sequence (Task 4) */
            switch (fsm->rec_stage) {
                case REC_NONE:
                    /* Fault cleared physically: begin timed cooldown wait */
                    fsm->rec_stage = REC_COOLDOWN_WAIT;
                    fsm->rec_stage_entered_ms = now_ms;
                    fsm->rec_clean_samples = 0U;
                    break;

                case REC_COOLDOWN_WAIT:
                    if (operator_ack_pulse ||
                        ((uint32_t)(now_ms - fsm->rec_stage_entered_ms) >= RELAY_RECOVERY_HOLD_MS)) {
                        fsm->rec_stage = REC_VERIFY_SENSORS;
                        fsm->rec_stage_entered_ms = now_ms;
                        fsm->rec_clean_samples = 0U;
                    }
                    break;

                case REC_VERIFY_SENSORS:
                    if (!sensors_clean_tick) {
                        fsm->rec_stage = REC_COOLDOWN_WAIT;
                        fsm->rec_stage_entered_ms = now_ms;
                        fsm->rec_clean_samples = 0U;
                    } else {
                        fsm->rec_clean_samples++;
                        if (fsm->rec_clean_samples >= RECOVERY_CLEAN_SAMPLES) {
                            fsm->rec_stage = REC_VERIFY_RELAY;
                            fsm->rec_stage_entered_ms = now_ms;
                        }
                    }
                    break;

                case REC_VERIFY_RELAY:
                    /* Command relay closed and verify feedback matches before leaving FAILSAFE */
                    if ((uint32_t)(now_ms - fsm->rec_stage_entered_ms) >= RELAY_VERIFY_SETTLE_MS) {
                        if (relay_fb_verified) {
                            fsm->rec_stage = REC_STABILITY_HOLD;
                            fsm->rec_stage_entered_ms = now_ms;
                            transitioned = apply_transition(fsm, FSM_EVT_RECOVERY_PASSED,
                                                            fsm->latched_fault_id,
                                                            fsm->latched_fault_src,
                                                            "VERIFY_OK->DEGRADED_HOLD", now_ms);
                        } else {
                            /* Relay failed closed-loop verification -> escalate to SHUTDOWN */
                            fsm->rec_stage = REC_NONE;
                            transitioned = apply_transition(fsm, FSM_EVT_FATAL_OR_REPEAT,
                                                            FAULT_RELAY_MISMATCH, FAULT_SRC_RELAY,
                                                            "RELAY_VERIFY_FAILED", now_ms);
                        }
                    }
                    break;

                default:
                    fsm->rec_stage = REC_COOLDOWN_WAIT;
                    fsm->rec_stage_entered_ms = now_ms;
                    break;
            }
            break;

        case FSM_SHUTDOWN:
            fsm->rec_stage = REC_NONE;
            /* SHUTDOWN is latched until physical fault is gone AND operator sends ACK */
            if (operator_ack_pulse && !crit_fault_active && !fatal_fault_active) {
                /* Clear repeated-failsafe ring so operator recovery isn't re-tripped immediately */
                fsm->failsafe_ring_count = 0U;
                fsm->failsafe_ring_head = 0U;
                transitioned = apply_transition(fsm, FSM_EVT_OPERATOR_ACK,
                                                FAULT_NONE, FAULT_SRC_NONE,
                                                "ACK_ENTER_VERIFY", now_ms);
                fsm->rec_stage = REC_COOLDOWN_WAIT;
                fsm->rec_stage_entered_ms = now_ms;
            }
            break;
    }

    return transitioned;
}

bool fault_fsm_requests_relay_closed(const FaultFsm *fsm) {
    if (!fsm) return false;
    if (fsm->state == FSM_NORMAL || fsm->state == FSM_DEGRADED) {
        return true;
    }
    if (fsm->state == FSM_FAILSAFE && fsm->rec_stage == REC_VERIFY_RELAY) {
        return true;
    }
    return false;
}

uint8_t fault_fsm_get_log_count(const FaultFsm *fsm) {
    return fsm ? fsm->log_count : 0U;
}

const FsmTransitionLogEntry* fault_fsm_get_log_entry(const FaultFsm *fsm, uint8_t chrono_idx) {
    uint8_t oldest;
    uint8_t actual;
    if (!fsm || chrono_idx >= fsm->log_count) return NULL;
    oldest = (uint8_t)((fsm->log_head + FSM_LOG_CAPACITY - fsm->log_count) % FSM_LOG_CAPACITY);
    actual = (uint8_t)((oldest + chrono_idx) % FSM_LOG_CAPACITY);
    return &fsm->log[actual];
}

void fault_fsm_clear_dirty(FaultFsm *fsm) {
    if (fsm) fsm->transition_dirty = false;
}

const char* fsm_state_to_str(FsmState s) {
    switch (s) {
        case FSM_NORMAL:   return "NORMAL";
        case FSM_DEGRADED: return "DEGRADED";
        case FSM_FAILSAFE: return "FAILSAFE";
        case FSM_SHUTDOWN: return "SHUTDOWN";
        default:           return "UNKNOWN";
    }
}

const char* fault_source_to_str(FaultSource src) {
    switch (src) {
        case FAULT_SRC_NONE:  return "NONE";
        case FAULT_SRC_CELL:  return "CELL";
        case FAULT_SRC_RELAY: return "RELAY";
        case FAULT_SRC_COMM:  return "COMM";
        case FAULT_SRC_ADC:   return "ADC";
        default:              return "UNK";
    }
}

const char* fault_id_to_str(FaultId id) {
    switch (id) {
        case FAULT_NONE:                return "NONE";
        case FAULT_CELL_IMBALANCE_WARN: return "CELL_IMB_WARN";
        case FAULT_CELL_IMBALANCE_CRIT: return "CELL_IMB_CRIT";
        case FAULT_CELL_OVERVOLTAGE:    return "CELL_OV";
        case FAULT_CELL_UNDERVOLTAGE:   return "CELL_UV";
        case FAULT_OVERCURRENT:         return "OVERCURRENT";
        case FAULT_RELAY_MISMATCH:      return "RELAY_MISMATCH";
        case FAULT_ADC_FROZEN:          return "ADC_FROZEN";
        case FAULT_ADC_OUT_OF_RANGE:    return "ADC_OOR";
        case FAULT_ADC_NOISE_SPIKE:     return "SENSOR_SPIKE";
        case FAULT_COMM_LINK_LOSS:      return "COMM_OFFLINE";
        case FAULT_CRITICAL_LATCHED:    return "CRITICAL_LATCH";
        default:                        return "UNKNOWN_FAULT";
    }
}

const char* recovery_stage_to_str(RecoveryStage stage) {
    switch (stage) {
        case REC_NONE:           return "IDLE";
        case REC_COOLDOWN_WAIT:  return "COOLDOWN";
        case REC_VERIFY_SENSORS: return "VRFY_SNS";
        case REC_VERIFY_RELAY:   return "VRFY_REL";
        case REC_STABILITY_HOLD: return "STAB_HLD";
        default:                 return "UNK";
    }
}

