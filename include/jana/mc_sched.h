/**
 * @file mc_sched.h
 * @brief Coordenador multicore TSP (CAST-32A / AMC 20-193 + ARINC 653 Sup. 5) com contratos ACSL.
 * SPDX-License-Identifier: Apache-2.0
 * @req HLR-MC-001, HLR-MC-002, HLR-SAFE-002
 * @llr LLR-MC-001, LLR-MC-002, LLR-MC-003
 */
#ifndef JANA_MC_SCHED_H
#define JANA_MC_SCHED_H

#include "jana/tsp_sched.h"

#define JANA_MAX_CORES 4U

#if !defined(__FRAMAC__) && !defined(CBMC) && !defined(__CPPCHECK__)
#define JANA_CACHELINE_ALIGN _Alignas(64)
#else
#define JANA_CACHELINE_ALIGN
#endif

typedef struct {
    uint32_t num_cores;
    uint32_t num_global_partitions;
    uint32_t major_frame_ticks;
    uint32_t partition_owner_core[JANA_MAX_PARTITIONS];
    jana_schedule_config_t core_configs[JANA_MAX_CORES];
} jana_mc_schedule_config_t;

typedef struct {
    JANA_CACHELINE_ALIGN jana_sched_state_t core_states[JANA_MAX_CORES];
    uint32_t num_cores;
    uint32_t num_global_partitions;
    uint32_t major_frame_ticks;
    uint32_t partition_owner_core[JANA_MAX_PARTITIONS];
    bool initialized;
} jana_mc_sched_state_t;

/*@
  predicate jana_mc_core_owns_windows{L}(jana_schedule_config_t *ccfg,
                                         uint32_t *owners,
                                         integer core_id) =
    \forall integer w; 0 <= w < ccfg->num_windows ==>
      owners[ccfg->windows[w].partition_id] == core_id;

  predicate jana_mc_owners_valid{L}(uint32_t *owners, integer n_parts, integer n_cores) =
    \forall integer p; 0 <= p < n_parts ==> owners[p] < n_cores;

  predicate jana_mc_cfg_header_valid{L}(jana_mc_schedule_config_t *cfg) =
    \valid_read(cfg) &&
    (1 <= cfg->num_cores <= JANA_MAX_CORES) &&
    (1 <= cfg->num_global_partitions <= JANA_MAX_PARTITIONS) &&
    (1 <= cfg->major_frame_ticks <= UINT32_MAX);

  predicate jana_mc_core_cfg_ok{L}(jana_mc_schedule_config_t *cfg, integer c) =
    (c >= cfg->num_cores) ||
    (jana_valid_config(&cfg->core_configs[c]) &&
     (cfg->core_configs[c].num_partitions == cfg->num_global_partitions) &&
     (cfg->core_configs[c].major_frame_ticks == cfg->major_frame_ticks) &&
     jana_mc_core_owns_windows(&cfg->core_configs[c],
                               &cfg->partition_owner_core[0],
                               c));

  predicate jana_mc_valid_config{L}(jana_mc_schedule_config_t *cfg) =
    jana_mc_cfg_header_valid(cfg) &&
    jana_mc_owners_valid(&cfg->partition_owner_core[0],
                         cfg->num_global_partitions,
                         cfg->num_cores) &&
    jana_mc_core_cfg_ok(cfg, 0) &&
    jana_mc_core_cfg_ok(cfg, 1) &&
    jana_mc_core_cfg_ok(cfg, 2) &&
    jana_mc_core_cfg_ok(cfg, 3);

  predicate jana_mc_state_header_valid{L}(jana_mc_sched_state_t *mc) =
    \valid_read(mc) &&
    (mc->initialized == \true) &&
    (1 <= mc->num_cores <= JANA_MAX_CORES) &&
    (1 <= mc->num_global_partitions <= JANA_MAX_PARTITIONS) &&
    (1 <= mc->major_frame_ticks <= UINT32_MAX);

  predicate jana_mc_core_active_owned{L}(jana_mc_sched_state_t *mc, integer c) =
    (c >= mc->num_cores) ||
    ((mc->core_states[c].active_partition_id < mc->num_global_partitions) &&
     (mc->core_states[c].active_partition_id < JANA_MAX_PARTITIONS) &&
     (mc->partition_owner_core[mc->core_states[c].active_partition_id] == c));

  predicate jana_mc_core_state_ok{L}(jana_mc_sched_state_t *mc, integer c) =
    (c >= mc->num_cores) ||
    (jana_valid_state(&mc->core_states[c]) &&
     (mc->core_states[c].config.num_partitions == mc->num_global_partitions) &&
     (mc->core_states[c].config.major_frame_ticks == mc->major_frame_ticks) &&
     jana_mc_core_owns_windows(&mc->core_states[c].config,
                               &mc->partition_owner_core[0],
                               c) &&
     (mc->partition_owner_core[mc->core_states[c].active_partition_id] == c));

  predicate jana_mc_valid_state{L}(jana_mc_sched_state_t *mc) =
    jana_mc_state_header_valid(mc) &&
    jana_mc_owners_valid(&mc->partition_owner_core[0],
                         mc->num_global_partitions,
                         mc->num_cores) &&
    jana_mc_core_state_ok(mc, 0) &&
    jana_mc_core_state_ok(mc, 1) &&
    jana_mc_core_state_ok(mc, 2) &&
    jana_mc_core_state_ok(mc, 3);

  predicate jana_mc_pair_disjoint{L}(jana_mc_sched_state_t *mc, integer c1, integer c2) =
    (c1 >= mc->num_cores) || (c2 >= mc->num_cores) ||
    (mc->core_states[c1].active_partition_id != mc->core_states[c2].active_partition_id);

  predicate jana_mc_cross_core_disjoint{L}(jana_mc_sched_state_t *mc) =
    jana_mc_pair_disjoint(mc, 0, 1) &&
    jana_mc_pair_disjoint(mc, 0, 2) &&
    jana_mc_pair_disjoint(mc, 0, 3) &&
    jana_mc_pair_disjoint(mc, 1, 2) &&
    jana_mc_pair_disjoint(mc, 1, 3) &&
    jana_mc_pair_disjoint(mc, 2, 3);
*/

/*@
  requires (cfg == \null) || \valid_read(cfg);
  assigns \nothing;
  behavior null_cfg:
    assumes cfg == \null;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior valid_or_invalid:
    assumes (cfg != \null) && \valid_read(cfg);
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_SCHEDULE);
    ensures (\result == JANA_OK) ==> jana_mc_cfg_header_valid(cfg);
    ensures (\result == JANA_OK) ==> jana_mc_owners_valid(&cfg->partition_owner_core[0],
                                                          cfg->num_global_partitions,
                                                          cfg->num_cores);
    ensures (\result == JANA_OK) ==> jana_mc_core_cfg_ok(cfg, 0);
    ensures (\result == JANA_OK) ==> jana_mc_core_cfg_ok(cfg, 1);
    ensures (\result == JANA_OK) ==> jana_mc_core_cfg_ok(cfg, 2);
    ensures (\result == JANA_OK) ==> jana_mc_core_cfg_ok(cfg, 3);
    ensures (!jana_mc_cfg_header_valid(cfg)) ==> (\result == JANA_ERR_INVALID_SCHEDULE);
    ensures (jana_mc_cfg_header_valid(cfg) &&
             !jana_mc_owners_valid(&cfg->partition_owner_core[0],
                                   cfg->num_global_partitions,
                                   cfg->num_cores)) ==> (\result == JANA_ERR_INVALID_SCHEDULE);
    ensures (jana_mc_cfg_header_valid(cfg) && !jana_mc_core_cfg_ok(cfg, 0)) ==>
      (\result == JANA_ERR_INVALID_SCHEDULE);
    ensures (jana_mc_cfg_header_valid(cfg) && !jana_mc_core_cfg_ok(cfg, 1)) ==>
      (\result == JANA_ERR_INVALID_SCHEDULE);
    ensures (jana_mc_cfg_header_valid(cfg) && !jana_mc_core_cfg_ok(cfg, 2)) ==>
      (\result == JANA_ERR_INVALID_SCHEDULE);
    ensures (jana_mc_cfg_header_valid(cfg) && !jana_mc_core_cfg_ok(cfg, 3)) ==>
      (\result == JANA_ERR_INVALID_SCHEDULE);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_mc_sched_validate_config(const jana_mc_schedule_config_t *cfg);

/*@
  requires (mc == \null) || \valid(mc);
  requires (cfg == \null) || \valid_read(cfg);
  requires (mc != \null) && (cfg != \null) ==> \separated(mc, cfg);
  behavior null_args:
    assumes (mc == \null) || (cfg == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (mc != \null) && (cfg != \null);
    assigns *mc;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_SCHEDULE);
    ensures (\result == JANA_ERR_INVALID_SCHEDULE) ==> (mc->initialized == \false);
    ensures (\result == JANA_OK) ==> jana_mc_state_header_valid(mc);
    ensures (\result == JANA_OK) ==> jana_mc_owners_valid(&mc->partition_owner_core[0],
                                                          mc->num_global_partitions,
                                                          mc->num_cores);
    ensures (\result == JANA_OK) ==> jana_mc_core_active_owned(mc, 0);
    ensures (\result == JANA_OK) ==> jana_mc_core_active_owned(mc, 1);
    ensures (\result == JANA_OK) ==> jana_mc_core_active_owned(mc, 2);
    ensures (\result == JANA_OK) ==> jana_mc_core_active_owned(mc, 3);
    ensures (\result == JANA_OK) ==> jana_mc_cross_core_disjoint(mc);
    ensures (\result == JANA_OK) ==> (mc->num_cores == \old(cfg->num_cores));
    ensures (\result == JANA_OK) ==> (mc->num_global_partitions == \old(cfg->num_global_partitions));
    ensures (\result == JANA_OK) ==> (mc->major_frame_ticks == \old(cfg->major_frame_ticks));
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_mc_sched_init(jana_mc_sched_state_t *mc,
                                 const jana_mc_schedule_config_t *cfg);

/*@
  requires (mc == \null) || \valid(mc);
  requires (out_next_partition_id == \null) || \valid(out_next_partition_id);
  requires (out_switched == \null) || \valid(out_switched);
  requires (mc != \null) && (out_next_partition_id != \null) ==>
    \separated(mc, out_next_partition_id);
  requires (mc != \null) && (out_switched != \null) ==>
    \separated(mc, out_switched);
  requires (out_next_partition_id != \null) && (out_switched != \null) ==>
    \separated(out_next_partition_id, out_switched);
  behavior null_args:
    assumes (mc == \null) || (out_next_partition_id == \null) || (out_switched == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (mc != \null) && (out_next_partition_id != \null) && (out_switched != \null);
    assigns mc->core_states[0 .. JANA_MAX_CORES - 1].current_window_idx,
            mc->core_states[0 .. JANA_MAX_CORES - 1].active_partition_id,
            mc->core_states[0 .. JANA_MAX_CORES - 1].ticks_remaining_in_window,
            mc->core_states[0 .. JANA_MAX_CORES - 1].major_frame_elapsed_ticks,
            mc->core_states[0 .. JANA_MAX_CORES - 1].major_frame_count,
            *out_next_partition_id,
            *out_switched;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> (core_id < mc->num_cores);
    ensures (\result == JANA_OK) ==> jana_mc_state_header_valid(mc);
    ensures (\result == JANA_OK) ==> jana_mc_owners_valid(&mc->partition_owner_core[0],
                                                          mc->num_global_partitions,
                                                          mc->num_cores);
    ensures (\result == JANA_OK) ==> jana_mc_core_active_owned(mc, 0);
    ensures (\result == JANA_OK) ==> jana_mc_core_active_owned(mc, 1);
    ensures (\result == JANA_OK) ==> jana_mc_core_active_owned(mc, 2);
    ensures (\result == JANA_OK) ==> jana_mc_core_active_owned(mc, 3);
    ensures (\result == JANA_OK) ==> jana_mc_cross_core_disjoint(mc);
    ensures (\result == JANA_OK) ==>
      (*out_next_partition_id == mc->core_states[core_id].active_partition_id);
    ensures (\result == JANA_OK) ==>
      (mc->partition_owner_core[*out_next_partition_id] == core_id);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_mc_sched_tick_core(jana_mc_sched_state_t *mc,
                                      uint32_t core_id,
                                      uint32_t *out_next_partition_id,
                                      bool *out_switched);

/*@
  requires (mc == \null) || \valid_read(mc);
  requires (out_partition_id == \null) || \valid(out_partition_id);
  requires (mc != \null) && (out_partition_id != \null) ==>
    \separated(mc, out_partition_id);
  behavior null_args:
    assumes (mc == \null) || (out_partition_id == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (mc != \null) && (out_partition_id != \null);
    assigns *out_partition_id;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> (core_id < mc->num_cores);
    ensures (\result == JANA_OK) ==>
      (*out_partition_id == mc->core_states[core_id].active_partition_id);
    ensures (\result == JANA_OK) ==>
      (mc->partition_owner_core[*out_partition_id] == core_id);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_mc_sched_get_active_partition(const jana_mc_sched_state_t *mc,
                                                   uint32_t core_id,
                                                   uint32_t *out_partition_id);

#endif /* JANA_MC_SCHED_H */
