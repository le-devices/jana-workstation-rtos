/**
 * @file hm.c
 * @brief Implementação verificada do ARINC 653 Health Monitor, Trace Ring e Heartbeat Linux (M4).
 * @req HLR-SAFE-005, HLR-IO-003, HLR-SYS-003, HLR-SYS-006, HLR-SAFE-002
 * @llr LLR-HM-001, LLR-HM-002, LLR-HM-003, LLR-HM-004
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana/hm.h"

/*@
  requires \valid_read(pol);
  assigns \nothing;
  ensures (\result == \true) <==> jana_hm_valid_policy_entry(pol);
*/
static bool jana_hm_policy_ok(const jana_hm_part_policy_t *pol)
{
    uint32_t f = 0U;

    /*@
      loop invariant 0 <= f <= JANA_HM_MAX_FAULT_CLASSES;
      loop invariant \forall integer k; 0 <= k < f ==> jana_hm_valid_action(pol->actions[k]);
      loop assigns f;
      loop variant JANA_HM_MAX_FAULT_CLASSES - f;
    */
    for (f = 0U; f < JANA_HM_MAX_FAULT_CLASSES; f++) {
        if (pol->actions[f] >= JANA_HM_MAX_ACTIONS) {
            return false;
        }
    }

    return true;
}

/*@
  requires \valid_read(tr);
  assigns \nothing;
  ensures (\result == \true) <==> jana_hm_valid_trace(tr);
*/
static bool jana_hm_trace_ok(const jana_hm_trace_ring_t *tr)
{
    if ((tr->write_idx >= JANA_TRACE_SLOTS) || (tr->count > JANA_TRACE_SLOTS)) {
        return false;
    }
    if ((tr->count < JANA_TRACE_SLOTS) && (tr->write_idx != tr->count)) {
        return false;
    }
    return true;
}

/*@
  requires \valid_read(hm);
  assigns \nothing;
  ensures (\result == \true) <==> jana_hm_valid_state(hm);
*/
static bool jana_hm_state_ok(const jana_hm_state_t *hm)
{
    uint32_t p = 0U;

    if ((!hm->initialized) ||
        (hm->num_partitions == 0U) ||
        (hm->num_partitions > JANA_MAX_PARTITIONS)) {
        return false;
    }

    if (!jana_hm_trace_ok(&hm->trace)) {
        return false;
    }

    /*@
      loop invariant 0 <= p <= JANA_MAX_PARTITIONS;
      loop invariant \forall integer q; 0 <= q < p ==> jana_hm_valid_part_state(hm->parts[q].state);
      loop assigns p;
      loop variant JANA_MAX_PARTITIONS - p;
    */
    for (p = 0U; p < JANA_MAX_PARTITIONS; p++) {
        if (hm->parts[p].state >= JANA_HM_MAX_STATES) {
            return false;
        }
    }

    /*@
      loop invariant 0 <= p <= hm->num_partitions;
      loop invariant \forall integer q; 0 <= q < p ==> jana_hm_valid_policy_entry(&hm->policies[q]);
      loop assigns p;
      loop variant hm->num_partitions - p;
    */
    for (p = 0U; p < hm->num_partitions; p++) {
        if (!jana_hm_policy_ok(&hm->policies[p])) {
            return false;
        }
    }

    return true;
}

/*@
  requires \valid(dst);
  requires \valid_read(src);
  requires jana_hm_valid_policy_entry(src);
  requires \separated(dst, src);
  assigns *dst;
  ensures jana_hm_valid_policy_entry(dst);
*/
static void jana_hm_copy_one_policy(jana_hm_part_policy_t *dst,
                                     const jana_hm_part_policy_t *src)
{
    uint32_t f = 0U;

    /*@
      loop invariant 0 <= f <= JANA_HM_MAX_FAULT_CLASSES;
      loop invariant \forall integer k; 0 <= k < f ==> jana_hm_valid_action(dst->actions[k]);
      loop assigns f, dst->actions[0 .. JANA_HM_MAX_FAULT_CLASSES - 1];
      loop variant JANA_HM_MAX_FAULT_CLASSES - f;
    */
    for (f = 0U; f < JANA_HM_MAX_FAULT_CLASSES; f++) {
        dst->actions[f] = src->actions[f];
    }
    dst->reserved0 = 0U;
}

/*@
  requires \valid(dst);
  assigns *dst;
  ensures jana_hm_valid_policy_entry(dst);
*/
static void jana_hm_zero_one_policy(jana_hm_part_policy_t *dst)
{
    uint32_t f = 0U;

    /*@
      loop invariant 0 <= f <= JANA_HM_MAX_FAULT_CLASSES;
      loop invariant \forall integer k; 0 <= k < f ==> dst->actions[k] == JANA_HM_ACT_IGNORE;
      loop assigns f, dst->actions[0 .. JANA_HM_MAX_FAULT_CLASSES - 1];
      loop variant JANA_HM_MAX_FAULT_CLASSES - f;
    */
    for (f = 0U; f < JANA_HM_MAX_FAULT_CLASSES; f++) {
        dst->actions[f] = JANA_HM_ACT_IGNORE;
    }
    dst->reserved0 = 0U;
}

/*@
  requires \valid(hm);
  requires \valid_read(cfg);
  requires jana_hm_valid_config(cfg);
  requires \separated(hm, cfg);
  assigns hm->policies[0 .. JANA_MAX_PARTITIONS - 1];
  ensures \forall integer p; 0 <= p < cfg->num_partitions ==>
    jana_hm_valid_policy_entry(&hm->policies[p]);
*/
static void jana_hm_copy_all_policies(jana_hm_state_t *hm, const jana_hm_config_t *cfg)
{
    uint32_t p = 0U;

    /*@
      loop invariant 0 <= p <= JANA_MAX_PARTITIONS;
      loop invariant \forall integer q; 0 <= q < p && q < cfg->num_partitions ==>
        jana_hm_valid_policy_entry(&hm->policies[q]);
      loop assigns p, hm->policies[0 .. JANA_MAX_PARTITIONS - 1];
      loop variant JANA_MAX_PARTITIONS - p;
    */
    for (p = 0U; p < JANA_MAX_PARTITIONS; p++) {
        if (p < cfg->num_partitions) {
            jana_hm_copy_one_policy(&hm->policies[p], &cfg->policies[p]);
        } else {
            jana_hm_zero_one_policy(&hm->policies[p]);
        }
    }
}

/*@
  requires \valid(hm);
  assigns hm->parts[0 .. JANA_MAX_PARTITIONS - 1], hm->trace;
  ensures \forall integer p; 0 <= p < JANA_MAX_PARTITIONS ==>
    hm->parts[p].state == JANA_HM_STATE_HEALTHY;
  ensures jana_hm_valid_trace(&hm->trace);
*/
static void jana_hm_reset_runtime(jana_hm_state_t *hm)
{
    uint32_t p = 0U;
    uint32_t t = 0U;

    /*@
      loop invariant 0 <= p <= JANA_MAX_PARTITIONS;
      loop invariant \forall integer q; 0 <= q < p ==>
        hm->parts[q].state == JANA_HM_STATE_HEALTHY;
      loop assigns p, hm->parts[0 .. JANA_MAX_PARTITIONS - 1];
      loop variant JANA_MAX_PARTITIONS - p;
    */
    for (p = 0U; p < JANA_MAX_PARTITIONS; p++) {
        hm->parts[p].last_rip = 0ULL;
        hm->parts[p].last_err_code = 0ULL;
        hm->parts[p].last_fault_tick = 0ULL;
        hm->parts[p].state = JANA_HM_STATE_HEALTHY;
        hm->parts[p].fault_count = 0U;
        hm->parts[p].restart_count = 0U;
        hm->parts[p].last_fault_class = 0U;
    }

    /*@
      loop invariant 0 <= t <= JANA_TRACE_SLOTS;
      loop assigns t, hm->trace.entries[0 .. JANA_TRACE_SLOTS - 1];
      loop variant JANA_TRACE_SLOTS - t;
    */
    for (t = 0U; t < JANA_TRACE_SLOTS; t++) {
        hm->trace.entries[t].tick = 0ULL;
        hm->trace.entries[t].rip = 0ULL;
        hm->trace.entries[t].err_code = 0ULL;
        hm->trace.entries[t].partition_id = 0U;
        hm->trace.entries[t].fault_class = 0U;
        hm->trace.entries[t].action = 0U;
        hm->trace.entries[t].seq = 0U;
    }
    hm->trace.write_idx = 0U;
    hm->trace.count = 0U;
    hm->trace.total_events = 0U;
    hm->trace.reserved0 = 0U;
}

/*@
  requires \valid_read(hb);
  assigns \nothing;
  ensures (\result == \true) <==> jana_hm_valid_hb(hb);
*/
static bool jana_hm_hb_ok(const jana_hm_hb_t *hb)
{
    if ((!hb->initialized) ||
        (hb->state >= JANA_HB_MAX_STATES) ||
        (hb->timeout_ticks == 0U) ||
        (hb->timeout_ticks > JANA_HM_HB_MAX_TIMEOUT) ||
        (hb->grace_ticks == 0U) ||
        (hb->grace_ticks > JANA_HM_HB_MAX_TIMEOUT) ||
        (hb->missed_ticks >= JANA_HM_HB_MAX_TIMEOUT)) {
        return false;
    }
    return true;
}

jana_status_t jana_hm_validate_config(const jana_hm_config_t *cfg)
{
    uint32_t p = 0U;

    if (cfg == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if ((cfg->num_partitions == 0U) || (cfg->num_partitions > JANA_MAX_PARTITIONS)) {
        return JANA_ERR_INVALID_ARG;
    }

    /*@
      loop invariant 0 <= p <= cfg->num_partitions;
      loop invariant \forall integer q; 0 <= q < p ==>
        jana_hm_valid_policy_entry(&cfg->policies[q]);
      loop assigns p;
      loop variant cfg->num_partitions - p;
    */
    for (p = 0U; p < cfg->num_partitions; p++) {
        if (!jana_hm_policy_ok(&cfg->policies[p])) {
            return JANA_ERR_INVALID_ARG;
        }
    }

    return JANA_OK;
}

jana_status_t jana_hm_init(jana_hm_state_t *hm, const jana_hm_config_t *cfg)
{
    if ((hm == NULL) || (cfg == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (jana_hm_validate_config(cfg) != JANA_OK) {
        hm->initialized = false;
        return JANA_ERR_INVALID_ARG;
    }

    jana_hm_copy_all_policies(hm, cfg);
    jana_hm_reset_runtime(hm);
    hm->num_partitions = cfg->num_partitions;
    hm->safe_mode = false;
    hm->reserved0 = 0U;
    hm->reserved1 = 0U;
    hm->initialized = true;
    return JANA_OK;
}

/*@
  requires \valid(trace);
  requires jana_hm_valid_trace(trace);
  requires part_id < JANA_MAX_PARTITIONS;
  requires jana_hm_valid_fault(fault_class);
  requires jana_hm_valid_action(action);
  assigns trace->entries[trace->write_idx].tick,
          trace->entries[trace->write_idx].rip,
          trace->entries[trace->write_idx].err_code,
          trace->entries[trace->write_idx].partition_id,
          trace->entries[trace->write_idx].fault_class,
          trace->entries[trace->write_idx].action,
          trace->entries[trace->write_idx].seq,
          trace->write_idx,
          trace->count,
          trace->total_events;
  ensures jana_hm_valid_trace(trace);
*/
static void jana_hm_trace_push_checked(jana_hm_trace_ring_t *trace,
                                       uint32_t part_id,
                                       uint32_t fault_class,
                                       uint32_t action,
                                       uint64_t rip,
                                       uint64_t err_code,
                                       uint64_t tick)
{
    uint32_t idx = trace->write_idx;
    uint32_t next_seq = 0U;

    if (trace->total_events < UINT32_MAX) {
        next_seq = trace->total_events + 1U;
    } else {
        next_seq = UINT32_MAX;
    }

    trace->entries[idx].tick = tick;
    trace->entries[idx].rip = rip;
    trace->entries[idx].err_code = err_code;
    trace->entries[idx].partition_id = part_id;
    trace->entries[idx].fault_class = fault_class;
    trace->entries[idx].action = action;
    trace->entries[idx].seq = next_seq;

    trace->write_idx = (idx + 1U) % JANA_TRACE_SLOTS;
    if (trace->count < JANA_TRACE_SLOTS) {
        trace->count += 1U;
    }
    trace->total_events = next_seq;
}

jana_status_t jana_hm_trace_push(jana_hm_trace_ring_t *trace,
                                 uint32_t part_id,
                                 uint32_t fault_class,
                                 uint32_t action,
                                 uint64_t rip,
                                 uint64_t err_code,
                                 uint64_t tick)
{
    if (trace == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_hm_trace_ok(trace)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if ((part_id >= JANA_MAX_PARTITIONS) ||
        (fault_class >= JANA_HM_MAX_FAULT_CLASSES) ||
        (action >= JANA_HM_MAX_ACTIONS)) {
        return JANA_ERR_INVALID_ARG;
    }

    jana_hm_trace_push_checked(trace, part_id, fault_class, action, rip, err_code, tick);
    return JANA_OK;
}

jana_status_t jana_hm_trace_read(const jana_hm_trace_ring_t *trace,
                                 uint32_t rel_idx,
                                 jana_hm_trace_entry_t *out_entry)
{
    uint32_t phys_idx = 0U;

    if ((trace == NULL) || (out_entry == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_hm_trace_ok(trace)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (rel_idx >= trace->count) {
        return JANA_ERR_INVALID_ARG;
    }

    if (trace->count < JANA_TRACE_SLOTS) {
        phys_idx = rel_idx;
    } else {
        phys_idx = (trace->write_idx + rel_idx) % JANA_TRACE_SLOTS;
    }

    *out_entry = trace->entries[phys_idx];
    return JANA_OK;
}

/*@
  requires \valid(part);
  requires \valid(safe_mode);
  requires \separated(part, safe_mode);
  requires jana_hm_valid_fault(fault_class);
  requires jana_hm_valid_action(action);
  requires jana_hm_valid_part_state(part->state);
  assigns part->last_rip,
          part->last_err_code,
          part->last_fault_tick,
          part->last_fault_class,
          part->fault_count,
          part->state,
          *safe_mode;
  ensures jana_hm_valid_part_state(part->state);
*/
static void jana_hm_apply_part_fault(jana_hm_part_status_t *part,
                                     bool *safe_mode,
                                     uint32_t fault_class,
                                     uint32_t action,
                                     uint64_t rip,
                                     uint64_t err_code,
                                     uint64_t tick)
{
    part->last_rip = rip;
    part->last_err_code = err_code;
    part->last_fault_tick = tick;
    part->last_fault_class = fault_class;
    if (part->fault_count < UINT32_MAX) {
        part->fault_count += 1U;
    }

    if (action == JANA_HM_ACT_RESTART_PART) {
        part->state = JANA_HM_STATE_RESTARTING;
    } else if (action == JANA_HM_ACT_STOP_PART) {
        part->state = JANA_HM_STATE_STOPPED;
    } else if (action == JANA_HM_ACT_SAFE_MODE) {
        part->state = JANA_HM_STATE_ISOLATED;
        *safe_mode = true;
    } else {
        /* JANA_HM_ACT_IGNORE: preserve partition health state */
    }
}

jana_status_t jana_hm_report_fault(jana_hm_state_t *hm,
                                   uint32_t part_id,
                                   uint32_t fault_class,
                                   uint64_t rip,
                                   uint64_t err_code,
                                   uint64_t tick,
                                   uint32_t *out_action)
{
    uint32_t action = JANA_HM_ACT_IGNORE;

    if ((hm == NULL) || (out_action == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_hm_state_ok(hm)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if ((part_id >= hm->num_partitions) || (fault_class >= JANA_HM_MAX_FAULT_CLASSES)) {
        return JANA_ERR_INVALID_ARG;
    }

    action = hm->policies[part_id].actions[fault_class];
    *out_action = action;

    jana_hm_trace_push_checked(&hm->trace, part_id, fault_class, action, rip, err_code, tick);
    jana_hm_apply_part_fault(&hm->parts[part_id], &hm->safe_mode,
                             fault_class, action, rip, err_code, tick);

    return JANA_OK;
}

jana_status_t jana_hm_recover_partition(jana_hm_state_t *hm, uint32_t part_id)
{
    uint32_t st = JANA_HM_STATE_HEALTHY;

    if (hm == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_hm_state_ok(hm)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (part_id >= hm->num_partitions) {
        return JANA_ERR_INVALID_ARG;
    }

    st = hm->parts[part_id].state;
    if ((st == JANA_HM_STATE_ISOLATED) || hm->safe_mode) {
        return JANA_ERR_DENIED;
    }

    if (st == JANA_HM_STATE_HEALTHY) {
        return JANA_ERR_INVALID_ARG;
    }

    hm->parts[part_id].state = JANA_HM_STATE_HEALTHY;
    if (hm->parts[part_id].restart_count < UINT32_MAX) {
        hm->parts[part_id].restart_count += 1U;
    }
    return JANA_OK;
}

jana_status_t jana_hm_hb_init(jana_hm_hb_t *hb, uint32_t timeout_ticks, uint32_t grace_ticks)
{
    if (hb == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if ((timeout_ticks == 0U) ||
        (timeout_ticks > JANA_HM_HB_MAX_TIMEOUT) ||
        (grace_ticks == 0U) ||
        (grace_ticks > JANA_HM_HB_MAX_TIMEOUT)) {
        hb->initialized = false;
        return JANA_ERR_INVALID_ARG;
    }

    hb->last_seq = 0ULL;
    hb->state = JANA_HB_ONLINE;
    hb->timeout_ticks = timeout_ticks;
    hb->grace_ticks = grace_ticks;
    hb->missed_ticks = 0U;
    hb->feed_count = 0U;
    hb->lost_events = 0U;
    hb->degraded_events = 0U;
    hb->reserved0 = 0U;
    hb->reserved1 = 0U;
    hb->reserved2 = 0U;
    hb->initialized = true;
    return JANA_OK;
}

jana_status_t jana_hm_hb_feed(jana_hm_hb_t *hb, uint64_t linux_seq)
{
    if (hb == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_hm_hb_ok(hb)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (linux_seq <= hb->last_seq) {
        return JANA_ERR_INVALID_ARG;
    }

    hb->last_seq = linux_seq;
    hb->missed_ticks = 0U;
    if (hb->feed_count < UINT32_MAX) {
        hb->feed_count += 1U;
    }

    if (hb->state == JANA_HB_LOST) {
        hb->state = JANA_HB_ONLINE;
    }

    return JANA_OK;
}

jana_status_t jana_hm_hb_tick(jana_hm_hb_t *hb,
                              jana_hm_state_t *hm,
                              uint32_t linux_part_id,
                              uint64_t tick,
                              uint32_t *out_hb_state)
{
    uint32_t act = JANA_HM_ACT_IGNORE;

    if ((hb == NULL) || (hm == NULL) || (out_hb_state == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if ((!jana_hm_hb_ok(hb)) || (!jana_hm_state_ok(hm))) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (linux_part_id >= hm->num_partitions) {
        return JANA_ERR_INVALID_ARG;
    }

    if (hb->state == JANA_HB_ONLINE) {
        hb->missed_ticks += 1U;
        if (hb->missed_ticks >= hb->timeout_ticks) {
            jana_status_t st = JANA_OK;
            hb->state = JANA_HB_LOST;
            hb->missed_ticks = 0U;
            if (hb->lost_events < UINT32_MAX) {
                hb->lost_events += 1U;
            }
            *out_hb_state = hb->state;
            st = jana_hm_report_fault(hm, linux_part_id, JANA_HM_FAULT_LINUX_HB_LOSS,
                                      0ULL, 0ULL, tick, &act);
            /*@ assert st == JANA_OK; */
            (void)st;
        } else {
            *out_hb_state = hb->state;
        }
    } else if (hb->state == JANA_HB_LOST) {
        hb->missed_ticks += 1U;
        if (hb->missed_ticks >= hb->grace_ticks) {
            jana_status_t st = JANA_OK;
            hb->state = JANA_HB_SAFE_DEGRADED;
            hb->missed_ticks = 0U;
            if (hb->degraded_events < UINT32_MAX) {
                hb->degraded_events += 1U;
            }
            *out_hb_state = hb->state;
            st = jana_hm_report_fault(hm, linux_part_id, JANA_HM_FAULT_LINUX_HB_LOSS,
                                      0ULL, 1ULL, tick, &act);
            /*@ assert st == JANA_OK; */
            (void)st;
        } else {
            *out_hb_state = hb->state;
        }
    } else {
        /* JANA_HB_SAFE_DEGRADED: remain non-blocking in safe degraded mode */
        *out_hb_state = hb->state;
    }

    return JANA_OK;
}
