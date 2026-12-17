/**
 * @file hm.h
 * @brief ARINC 653 Health Monitor, Diagnostic Trace Ring & Linux Service VM Heartbeat (M4).
 * @req HLR-SAFE-005, HLR-IO-003, HLR-SYS-003, HLR-SYS-006, HLR-SAFE-002
 * @llr LLR-HM-001, LLR-HM-002, LLR-HM-003, LLR-HM-004
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_HM_H
#define JANA_HM_H

#include "jana/tsp_sched.h"

#define JANA_HM_ACT_IGNORE         0U
#define JANA_HM_ACT_RESTART_PART   1U
#define JANA_HM_ACT_STOP_PART      2U
#define JANA_HM_ACT_SAFE_MODE      3U
#define JANA_HM_MAX_ACTIONS        4U

#define JANA_HM_STATE_HEALTHY      0U
#define JANA_HM_STATE_RESTARTING   1U
#define JANA_HM_STATE_STOPPED      2U
#define JANA_HM_STATE_ISOLATED     3U
#define JANA_HM_MAX_STATES         4U

#define JANA_HM_FAULT_DE           0U
#define JANA_HM_FAULT_UD           1U
#define JANA_HM_FAULT_DF           2U
#define JANA_HM_FAULT_GP           3U
#define JANA_HM_FAULT_PF           4U
#define JANA_HM_FAULT_TSP_OVERRUN  5U
#define JANA_HM_FAULT_LINUX_HB_LOSS 6U
#define JANA_HM_MAX_FAULT_CLASSES  7U

#define JANA_TRACE_SLOTS           16U

#define JANA_HB_ONLINE             0U
#define JANA_HB_LOST               1U
#define JANA_HB_SAFE_DEGRADED      2U
#define JANA_HB_MAX_STATES         3U
#define JANA_HM_HB_MAX_TIMEOUT     1000000U

typedef struct {
    uint32_t actions[JANA_HM_MAX_FAULT_CLASSES];
    uint32_t reserved0;
} jana_hm_part_policy_t;

typedef struct {
    jana_hm_part_policy_t policies[JANA_MAX_PARTITIONS];
    uint32_t num_partitions;
    uint32_t reserved0;
} jana_hm_config_t;

typedef struct {
    uint64_t last_rip;
    uint64_t last_err_code;
    uint64_t last_fault_tick;
    uint32_t state;
    uint32_t fault_count;
    uint32_t restart_count;
    uint32_t last_fault_class;
} jana_hm_part_status_t;

typedef struct {
    uint64_t tick;
    uint64_t rip;
    uint64_t err_code;
    uint32_t partition_id;
    uint32_t fault_class;
    uint32_t action;
    uint32_t seq;
} jana_hm_trace_entry_t;

typedef struct {
    jana_hm_trace_entry_t entries[JANA_TRACE_SLOTS];
    uint32_t write_idx;
    uint32_t count;
    uint32_t total_events;
    uint32_t reserved0;
} jana_hm_trace_ring_t;

typedef struct {
    jana_hm_part_policy_t policies[JANA_MAX_PARTITIONS];
    jana_hm_part_status_t parts[JANA_MAX_PARTITIONS];
    jana_hm_trace_ring_t trace;
    uint32_t num_partitions;
    bool safe_mode;
    bool initialized;
    uint8_t reserved0;
    uint8_t reserved1;
} jana_hm_state_t;

typedef struct {
    uint64_t last_seq;
    uint32_t state;
    uint32_t timeout_ticks;
    uint32_t grace_ticks;
    uint32_t missed_ticks;
    uint32_t feed_count;
    uint32_t lost_events;
    uint32_t degraded_events;
    bool initialized;
    uint8_t reserved0;
    uint8_t reserved1;
    uint8_t reserved2;
} jana_hm_hb_t;

/*@
  predicate jana_hm_valid_action(integer a) =
    (0 <= a < JANA_HM_MAX_ACTIONS);

  predicate jana_hm_valid_part_state(integer s) =
    (0 <= s < JANA_HM_MAX_STATES);

  predicate jana_hm_valid_fault(integer f) =
    (0 <= f < JANA_HM_MAX_FAULT_CLASSES);

  predicate jana_hm_valid_hb_state(integer s) =
    (0 <= s < JANA_HB_MAX_STATES);

  predicate jana_hm_valid_policy_entry{L}(jana_hm_part_policy_t *pol) =
    \valid_read(pol) &&
    jana_hm_valid_action(pol->actions[0]) &&
    jana_hm_valid_action(pol->actions[1]) &&
    jana_hm_valid_action(pol->actions[2]) &&
    jana_hm_valid_action(pol->actions[3]) &&
    jana_hm_valid_action(pol->actions[4]) &&
    jana_hm_valid_action(pol->actions[5]) &&
    jana_hm_valid_action(pol->actions[6]);

  predicate jana_hm_valid_config{L}(jana_hm_config_t *cfg) =
    \valid_read(cfg) &&
    (1 <= cfg->num_partitions <= JANA_MAX_PARTITIONS) &&
    (\forall integer p; 0 <= p < cfg->num_partitions ==>
      jana_hm_valid_policy_entry(&cfg->policies[p]));

  predicate jana_hm_valid_trace{L}(jana_hm_trace_ring_t *tr) =
    \valid_read(tr) &&
    (tr->write_idx < JANA_TRACE_SLOTS) &&
    (tr->count <= JANA_TRACE_SLOTS) &&
    ((tr->count < JANA_TRACE_SLOTS) ==> (tr->write_idx == tr->count));

  predicate jana_hm_valid_state{L}(jana_hm_state_t *hm) =
    \valid_read(hm) &&
    (hm->initialized == \true) &&
    (1 <= hm->num_partitions <= JANA_MAX_PARTITIONS) &&
    (\forall integer p; 0 <= p < JANA_MAX_PARTITIONS ==>
      jana_hm_valid_part_state(hm->parts[p].state)) &&
    (\forall integer p; 0 <= p < hm->num_partitions ==>
      jana_hm_valid_policy_entry(&hm->policies[p])) &&
    jana_hm_valid_trace(&hm->trace);

  predicate jana_hm_valid_hb{L}(jana_hm_hb_t *hb) =
    \valid_read(hb) &&
    (hb->initialized == \true) &&
    jana_hm_valid_hb_state(hb->state) &&
    (1 <= hb->timeout_ticks <= JANA_HM_HB_MAX_TIMEOUT) &&
    (1 <= hb->grace_ticks <= JANA_HM_HB_MAX_TIMEOUT) &&
    (hb->missed_ticks < JANA_HM_HB_MAX_TIMEOUT);
*/

/*@
  requires (cfg == \null) || \valid_read(cfg);
  assigns \nothing;
  behavior null_ptr:
    assumes cfg == \null;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes cfg != \null;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) <==> jana_hm_valid_config(cfg);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_hm_validate_config(const jana_hm_config_t *cfg);

/*@
  requires (hm == \null) || \valid(hm);
  requires (cfg == \null) || \valid_read(cfg);
  requires (hm != \null) && (cfg != \null) ==> \separated(hm, cfg);
  behavior null_args:
    assumes (hm == \null) || (cfg == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (hm != \null) && (cfg != \null);
    assigns *hm;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_ERR_INVALID_ARG) ==> (hm->initialized == \false);
    ensures (\result == JANA_OK) ==> jana_hm_valid_state(hm);
    ensures (\result == JANA_OK) ==> (hm->num_partitions == cfg->num_partitions);
    ensures (\result == JANA_OK) ==> (hm->safe_mode == \false);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_hm_init(jana_hm_state_t *hm, const jana_hm_config_t *cfg);

/*@
  requires (trace == \null) || \valid(trace);
  behavior null_ptr:
    assumes trace == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes trace != \null;
    assigns trace->entries[0 .. JANA_TRACE_SLOTS - 1],
            trace->write_idx,
            trace->count,
            trace->total_events;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED) || (\result == JANA_ERR_INVALID_ARG);
    ensures (jana_hm_valid_trace{Pre}(trace) &&
             (part_id < JANA_MAX_PARTITIONS) &&
             jana_hm_valid_fault(fault_class) &&
             jana_hm_valid_action(action)) ==> (\result == JANA_OK);
    ensures (\result == JANA_OK) ==> jana_hm_valid_trace(trace);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_hm_trace_push(jana_hm_trace_ring_t *trace,
                                 uint32_t part_id,
                                 uint32_t fault_class,
                                 uint32_t action,
                                 uint64_t rip,
                                 uint64_t err_code,
                                 uint64_t tick);

/*@
  requires (trace == \null) || \valid_read(trace);
  requires (out_entry == \null) || \valid(out_entry);
  requires (trace != \null) && (out_entry != \null) ==> \separated(trace, out_entry);
  behavior null_args:
    assumes (trace == \null) || (out_entry == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (trace != \null) && (out_entry != \null);
    assigns *out_entry;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED) || (\result == JANA_ERR_INVALID_ARG);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_hm_trace_read(const jana_hm_trace_ring_t *trace,
                                 uint32_t rel_idx,
                                 jana_hm_trace_entry_t *out_entry);

/*@
  requires (hm == \null) || \valid(hm);
  requires (out_action == \null) || \valid(out_action);
  requires (hm != \null) && (out_action != \null) ==> \separated(hm, out_action);
  behavior null_args:
    assumes (hm == \null) || (out_action == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (hm != \null) && (out_action != \null);
    assigns hm->parts[0 .. JANA_MAX_PARTITIONS - 1],
            hm->trace.entries[0 .. JANA_TRACE_SLOTS - 1],
            hm->trace.write_idx,
            hm->trace.count,
            hm->trace.total_events,
            hm->safe_mode,
            *out_action;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED) || (\result == JANA_ERR_INVALID_ARG);
    ensures (jana_hm_valid_state{Pre}(hm) &&
             (part_id < \old(hm->num_partitions)) &&
             jana_hm_valid_fault(fault_class)) ==> (\result == JANA_OK);
    ensures (\result == JANA_OK) ==> jana_hm_valid_state(hm);
    ensures (\result == JANA_OK) ==> jana_hm_valid_action(*out_action);
    ensures (\result == JANA_OK) ==> (part_id < hm->num_partitions);
    ensures (\result == JANA_OK) ==>
      (\forall integer q; 0 <= q < JANA_MAX_PARTITIONS && q != part_id ==>
        (hm->parts[q].state == \old(hm->parts[q].state)) &&
        (hm->parts[q].fault_count == \old(hm->parts[q].fault_count)) &&
        (hm->parts[q].restart_count == \old(hm->parts[q].restart_count)) &&
        (hm->parts[q].last_fault_class == \old(hm->parts[q].last_fault_class)) &&
        (hm->parts[q].last_rip == \old(hm->parts[q].last_rip)) &&
        (hm->parts[q].last_err_code == \old(hm->parts[q].last_err_code)) &&
        (hm->parts[q].last_fault_tick == \old(hm->parts[q].last_fault_tick)));
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_hm_report_fault(jana_hm_state_t *hm,
                                   uint32_t part_id,
                                   uint32_t fault_class,
                                   uint64_t rip,
                                   uint64_t err_code,
                                   uint64_t tick,
                                   uint32_t *out_action);

/*@
  requires (hm == \null) || \valid(hm);
  behavior null_ptr:
    assumes hm == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes hm != \null;
    assigns hm->parts[0 .. JANA_MAX_PARTITIONS - 1].state,
            hm->parts[0 .. JANA_MAX_PARTITIONS - 1].restart_count;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_INVALID_ARG) ||
            (\result == JANA_ERR_DENIED);
    ensures (\result == JANA_OK) ==> jana_hm_valid_state(hm);
    ensures (\result == JANA_OK) ==>
      (part_id < hm->num_partitions) &&
      (hm->parts[part_id].state == JANA_HM_STATE_HEALTHY);
    ensures (\result == JANA_OK) ==>
      (\forall integer q; 0 <= q < JANA_MAX_PARTITIONS && q != part_id ==>
        (hm->parts[q].state == \old(hm->parts[q].state)) &&
        (hm->parts[q].restart_count == \old(hm->parts[q].restart_count)));
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_hm_recover_partition(jana_hm_state_t *hm, uint32_t part_id);

/*@
  requires (hb == \null) || \valid(hb);
  behavior null_ptr:
    assumes hb == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes hb != \null;
    assigns *hb;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_ERR_INVALID_ARG) ==> (hb->initialized == \false);
    ensures (\result == JANA_OK) ==> jana_hm_valid_hb(hb);
    ensures (\result == JANA_OK) ==> (hb->state == JANA_HB_ONLINE);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_hm_hb_init(jana_hm_hb_t *hb, uint32_t timeout_ticks, uint32_t grace_ticks);

/*@
  requires (hb == \null) || \valid(hb);
  behavior null_ptr:
    assumes hb == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes hb != \null;
    assigns hb->last_seq, hb->missed_ticks, hb->feed_count, hb->state;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> jana_hm_valid_hb(hb);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_hm_hb_feed(jana_hm_hb_t *hb, uint64_t linux_seq);

/*@
  requires (hb == \null) || \valid(hb);
  requires (hm == \null) || \valid(hm);
  requires (out_hb_state == \null) || \valid(out_hb_state);
  requires (hb != \null) && (hm != \null) ==> \separated(hb, hm);
  requires (hb != \null) && (out_hb_state != \null) ==> \separated(hb, out_hb_state);
  requires (hm != \null) && (out_hb_state != \null) ==> \separated(hm, out_hb_state);
  behavior null_args:
    assumes (hb == \null) || (hm == \null) || (out_hb_state == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (hb != \null) && (hm != \null) && (out_hb_state != \null);
    assigns hb->state, hb->missed_ticks, hb->lost_events, hb->degraded_events,
            hm->parts[0 .. JANA_MAX_PARTITIONS - 1],
            hm->trace.entries[0 .. JANA_TRACE_SLOTS - 1],
            hm->trace.write_idx,
            hm->trace.count,
            hm->trace.total_events,
            hm->safe_mode,
            *out_hb_state;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> jana_hm_valid_hb(hb);
    ensures (\result == JANA_OK) ==> jana_hm_valid_state(hm);
    ensures (\result == JANA_OK) ==> (*out_hb_state == hb->state);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_hm_hb_tick(jana_hm_hb_t *hb,
                              jana_hm_state_t *hm,
                              uint32_t linux_part_id,
                              uint64_t tick,
                              uint32_t *out_hb_state);

#endif /* JANA_HM_H */
