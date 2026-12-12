/**
 * @file mc_sched.c
 * @brief Implementação formalmente verificável do coordenador multicore TSP (CAST-32A / ARINC 653 Sup. 5).
 * SPDX-License-Identifier: Apache-2.0
 * @req HLR-MC-001, HLR-MC-002, HLR-SAFE-001, HLR-SAFE-002, HLR-SAFE-003
 * @llr LLR-MC-001, LLR-MC-002, LLR-MC-003
 */
#include "jana/mc_sched.h"

#define JANA_CORE_IDX_3 3U

/*@
  requires \valid_read(ccfg);
  requires \valid_read(owners + (0 .. JANA_MAX_PARTITIONS - 1));
  requires ccfg->num_windows <= JANA_MAX_WINDOWS;
  requires ccfg->num_partitions <= JANA_MAX_PARTITIONS;
  requires \forall integer w; 0 <= w < ccfg->num_windows ==>
    ccfg->windows[w].partition_id < ccfg->num_partitions;
  assigns \nothing;
  ensures \result <==> jana_mc_core_owns_windows(ccfg, owners, core_id);
*/
static bool jana_mc_check_core_ownership(const jana_schedule_config_t *ccfg,
                                         const uint32_t *owners,
                                         uint32_t core_id)
{
    uint32_t w = 0U;
    uint32_t n_win = ccfg->num_windows;

    /*@
      loop invariant 0 <= w <= n_win;
      loop invariant \forall integer k; 0 <= k < w ==>
        owners[ccfg->windows[k].partition_id] == core_id;
      loop assigns w;
      loop variant n_win - w;
    */
    for (w = 0U; w < n_win; w++) {
        uint32_t pid = ccfg->windows[w].partition_id;
        if (owners[pid] != core_id) {
            return false;
        }
    }

    return true;
}

/*@
  requires \valid_read(owners + (0 .. JANA_MAX_PARTITIONS - 1));
  requires 1 <= n_parts <= JANA_MAX_PARTITIONS;
  requires 1 <= n_cores <= JANA_MAX_CORES;
  assigns \nothing;
  ensures \result <==> jana_mc_owners_valid(owners, n_parts, n_cores);
*/
static bool jana_mc_check_owners_in_range(const uint32_t *owners,
                                          uint32_t n_parts,
                                          uint32_t n_cores)
{
    uint32_t p = 0U;

    /*@
      loop invariant 0 <= p <= n_parts;
      loop invariant \forall integer k; 0 <= k < p ==> owners[k] < n_cores;
      loop assigns p;
      loop variant n_parts - p;
    */
    for (p = 0U; p < n_parts; p++) {
        if (owners[p] >= n_cores) {
            return false;
        }
    }

    return true;
}

/*@
  requires \valid_read(cfg);
  assigns \nothing;
  ensures \result ==> jana_mc_cfg_header_valid(cfg);
  ensures \result ==> jana_mc_owners_valid(&cfg->partition_owner_core[0],
                                           cfg->num_global_partitions,
                                           cfg->num_cores);
  ensures !\result ==> (!jana_mc_cfg_header_valid(cfg) ||
                        !jana_mc_owners_valid(&cfg->partition_owner_core[0],
                                              cfg->num_global_partitions,
                                              cfg->num_cores));
*/
static bool jana_mc_check_cfg_header_and_owners(const jana_mc_schedule_config_t *cfg)
{
    uint32_t n_cores = cfg->num_cores;
    uint32_t n_parts = cfg->num_global_partitions;
    uint32_t mf_ticks = cfg->major_frame_ticks;

    if ((n_cores == 0U) || (n_cores > JANA_MAX_CORES)) {
        return false;
    }

    if ((n_parts == 0U) || (n_parts > JANA_MAX_PARTITIONS)) {
        return false;
    }

    if (mf_ticks == 0U) {
        return false;
    }

    return jana_mc_check_owners_in_range(cfg->partition_owner_core, n_parts, n_cores);
}

/*@
  requires \valid_read(cfg);
  requires jana_mc_cfg_header_valid(cfg);
  requires 0 <= c < cfg->num_cores;
  assigns \nothing;
  ensures \result <==> jana_mc_core_cfg_ok(cfg, c);
*/
static bool jana_mc_check_one_core_cfg(const jana_mc_schedule_config_t *cfg,
                                       uint32_t c)
{
    jana_status_t st = jana_sched_validate_config(&cfg->core_configs[c]);
    if (st != JANA_OK) {
        return false;
    }

    if ((cfg->core_configs[c].num_partitions != cfg->num_global_partitions) ||
        (cfg->core_configs[c].major_frame_ticks != cfg->major_frame_ticks)) {
        return false;
    }

    if (!jana_mc_check_core_ownership(&cfg->core_configs[c],
                                      cfg->partition_owner_core,
                                      c)) {
        return false;
    }

    return true;
}

jana_status_t jana_mc_sched_validate_config(const jana_mc_schedule_config_t *cfg)
{
    uint32_t n_cores = 0U;

    if (cfg == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_mc_check_cfg_header_and_owners(cfg)) {
        return JANA_ERR_INVALID_SCHEDULE;
    }

    n_cores = cfg->num_cores;

    if (!jana_mc_check_one_core_cfg(cfg, 0U)) {
        return JANA_ERR_INVALID_SCHEDULE;
    }
    if ((n_cores > 1U) && (!jana_mc_check_one_core_cfg(cfg, 1U))) {
        return JANA_ERR_INVALID_SCHEDULE;
    }
    if ((n_cores > 2U) && (!jana_mc_check_one_core_cfg(cfg, 2U))) {
        return JANA_ERR_INVALID_SCHEDULE;
    }
    if ((n_cores > JANA_CORE_IDX_3) && (!jana_mc_check_one_core_cfg(cfg, JANA_CORE_IDX_3))) {
        return JANA_ERR_INVALID_SCHEDULE;
    }

    return JANA_OK;
}

/*@
  requires \valid(dst + (0 .. JANA_MAX_PARTITIONS - 1));
  requires \valid_read(src + (0 .. JANA_MAX_PARTITIONS - 1));
  requires \separated(dst + (0 .. JANA_MAX_PARTITIONS - 1),
                      src + (0 .. JANA_MAX_PARTITIONS - 1));
  assigns dst[0 .. JANA_MAX_PARTITIONS - 1];
  ensures \forall integer k; 0 <= k < JANA_MAX_PARTITIONS ==> dst[k] == src[k];
*/
static void jana_mc_copy_owners(uint32_t *dst, const uint32_t *src)
{
    uint32_t i = 0U;

    /*@
      loop invariant 0 <= i <= JANA_MAX_PARTITIONS;
      loop invariant \forall integer k; 0 <= k < i ==> dst[k] == src[k];
      loop assigns i, dst[0 .. JANA_MAX_PARTITIONS - 1];
      loop variant JANA_MAX_PARTITIONS - i;
    */
    for (i = 0U; i < JANA_MAX_PARTITIONS; i++) {
        dst[i] = src[i];
    }
}

/*@
  requires \valid(mc);
  requires \valid_read(cfg);
  requires \separated(mc, cfg);
  requires jana_mc_cfg_header_valid(cfg);
  requires mc->num_cores == cfg->num_cores;
  requires mc->num_global_partitions == cfg->num_global_partitions;
  requires mc->major_frame_ticks == cfg->major_frame_ticks;
  requires 0 <= c < cfg->num_cores;
  requires \forall integer p; 0 <= p < cfg->num_global_partitions ==>
    mc->partition_owner_core[p] == cfg->partition_owner_core[p];
  assigns mc->core_states[c];
  ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_SCHEDULE);
  ensures (\result == JANA_OK) ==> jana_mc_core_active_owned(mc, c);
  ensures mc->num_cores == \old(mc->num_cores);
  ensures mc->num_global_partitions == \old(mc->num_global_partitions);
  ensures mc->major_frame_ticks == \old(mc->major_frame_ticks);
  ensures \forall integer p; 0 <= p < JANA_MAX_PARTITIONS ==>
    mc->partition_owner_core[p] == \old(mc->partition_owner_core[p]);
*/
static jana_status_t jana_mc_init_one_core_checked(jana_mc_sched_state_t *mc,
                                                   const jana_mc_schedule_config_t *cfg,
                                                   uint32_t c)
{
    if (!jana_mc_check_one_core_cfg(cfg, c)) {
        return JANA_ERR_INVALID_SCHEDULE;
    }

    (void)jana_sched_init(&mc->core_states[c], &cfg->core_configs[c]);

    /*@ assert mc->num_cores == \at(mc->num_cores, Pre); */
    /*@ assert mc->num_global_partitions == \at(mc->num_global_partitions, Pre); */
    /*@ assert mc->major_frame_ticks == \at(mc->major_frame_ticks, Pre); */
    /*@ assert \forall integer p; 0 <= p < JANA_MAX_PARTITIONS ==>
          mc->partition_owner_core[p] == \at(mc->partition_owner_core[p], Pre); */
    /*@ assert mc->core_states[c].current_window_idx == 0; */
    /*@ assert 1 <= mc->core_states[c].config.num_windows; */
    /*@ assert mc->core_states[c].config.num_partitions == mc->num_global_partitions; */
    /*@ assert mc->core_states[c].config.windows[0].partition_id ==
          \at(cfg->core_configs[c].windows[0].partition_id, Pre); */
    /*@ assert mc->core_states[c].active_partition_id ==
          mc->core_states[c].config.windows[0].partition_id; */
    /*@ assert mc->core_states[c].active_partition_id < mc->num_global_partitions; */
    /*@ assert mc->core_states[c].active_partition_id < JANA_MAX_PARTITIONS; */
    /*@ assert mc->partition_owner_core[mc->core_states[c].active_partition_id] == c; */

    return JANA_OK;
}

jana_status_t jana_mc_sched_init(jana_mc_sched_state_t *mc,
                                 const jana_mc_schedule_config_t *cfg)
{
    uint32_t n_cores = 0U;

    if ((mc == NULL) || (cfg == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_mc_check_cfg_header_and_owners(cfg)) {
        mc->initialized = false;
        return JANA_ERR_INVALID_SCHEDULE;
    }

    n_cores = cfg->num_cores;
    mc->num_cores = n_cores;
    mc->num_global_partitions = cfg->num_global_partitions;
    mc->major_frame_ticks = cfg->major_frame_ticks;
    jana_mc_copy_owners(mc->partition_owner_core, cfg->partition_owner_core);

    if (jana_mc_init_one_core_checked(mc, cfg, 0U) != JANA_OK) {
        mc->initialized = false;
        return JANA_ERR_INVALID_SCHEDULE;
    }
    /*@ assert jana_mc_core_active_owned(mc, 0); */

    if (n_cores > 1U) {
        if (jana_mc_init_one_core_checked(mc, cfg, 1U) != JANA_OK) {
            mc->initialized = false;
            return JANA_ERR_INVALID_SCHEDULE;
        }
        /*@ assert jana_mc_core_active_owned(mc, 0); */
        /*@ assert jana_mc_core_active_owned(mc, 1); */
    } else {
        mc->core_states[1U].initialized = false;
    }

    if (n_cores > 2U) {
        if (jana_mc_init_one_core_checked(mc, cfg, 2U) != JANA_OK) {
            mc->initialized = false;
            return JANA_ERR_INVALID_SCHEDULE;
        }
        /*@ assert jana_mc_core_active_owned(mc, 0); */
        /*@ assert jana_mc_core_active_owned(mc, 1); */
        /*@ assert jana_mc_core_active_owned(mc, 2); */
    } else {
        mc->core_states[2U].initialized = false;
    }

    if (n_cores > JANA_CORE_IDX_3) {
        if (jana_mc_init_one_core_checked(mc, cfg, JANA_CORE_IDX_3) != JANA_OK) {
            mc->initialized = false;
            return JANA_ERR_INVALID_SCHEDULE;
        }
        /*@ assert jana_mc_core_active_owned(mc, 0); */
        /*@ assert jana_mc_core_active_owned(mc, 1); */
        /*@ assert jana_mc_core_active_owned(mc, 2); */
        /*@ assert jana_mc_core_active_owned(mc, 3); */
    } else {
        mc->core_states[JANA_CORE_IDX_3].initialized = false;
    }

    /*@ assert mc->num_cores == n_cores; */
    /*@ assert mc->num_global_partitions == \at(cfg->num_global_partitions, Pre); */
    /*@ assert mc->major_frame_ticks == \at(cfg->major_frame_ticks, Pre); */
    /*@ assert 1 <= mc->num_cores <= JANA_MAX_CORES; */
    /*@ assert 1 <= mc->num_global_partitions <= JANA_MAX_PARTITIONS; */
    /*@ assert 1 <= mc->major_frame_ticks <= UINT32_MAX; */
    /*@ assert jana_mc_core_active_owned(mc, 0); */
    /*@ assert jana_mc_core_active_owned(mc, 1); */
    /*@ assert jana_mc_core_active_owned(mc, 2); */
    /*@ assert jana_mc_core_active_owned(mc, 3); */
    /*@ assert jana_mc_pair_disjoint(mc, 0, 1); */
    /*@ assert jana_mc_pair_disjoint(mc, 0, 2); */
    /*@ assert jana_mc_pair_disjoint(mc, 0, 3); */
    /*@ assert jana_mc_pair_disjoint(mc, 1, 2); */
    /*@ assert jana_mc_pair_disjoint(mc, 1, 3); */
    /*@ assert jana_mc_pair_disjoint(mc, 2, 3); */

    mc->initialized = true;
    return JANA_OK;
}

/*@
  requires \valid_read(mc);
  requires jana_mc_state_header_valid(mc);
  requires 0 <= c < mc->num_cores;
  assigns \nothing;
  ensures \result <==>
    (jana_valid_state(&mc->core_states[c]) &&
     (mc->core_states[c].config.num_partitions == mc->num_global_partitions) &&
     (mc->core_states[c].config.major_frame_ticks == mc->major_frame_ticks));
*/
static bool jana_mc_check_one_core_state_base(const jana_mc_sched_state_t *mc,
                                              uint32_t c)
{
    uint32_t dummy_part = 0U;

    if (jana_sched_get_active_partition(&mc->core_states[c], &dummy_part) != JANA_OK) {
        return false;
    }
    if ((mc->core_states[c].config.num_partitions != mc->num_global_partitions) ||
        (mc->core_states[c].config.major_frame_ticks != mc->major_frame_ticks)) {
        return false;
    }

    return true;
}

/*@
  requires \valid_read(mc);
  requires jana_mc_state_header_valid(mc);
  requires 0 <= c < mc->num_cores;
  assigns \nothing;
  ensures \result <==> jana_mc_core_state_ok(mc, c);
*/
static bool jana_mc_check_one_core_state(const jana_mc_sched_state_t *mc,
                                         uint32_t c)
{
    if (!jana_mc_check_one_core_state_base(mc, c)) {
        return false;
    }
    if (!jana_mc_check_core_ownership(&mc->core_states[c].config,
                                      mc->partition_owner_core,
                                      c)) {
        return false;
    }

    /*@ assert mc->core_states[c].current_window_idx < mc->core_states[c].config.num_windows; */
    /*@ assert mc->core_states[c].active_partition_id == mc->core_states[c].config.windows[mc->core_states[c].current_window_idx].partition_id; */
    /*@ assert mc->partition_owner_core[mc->core_states[c].active_partition_id] == c; */
    return true;
}

/*@
  requires \valid_read(mc);
  assigns \nothing;
  ensures \result ==> jana_mc_state_header_valid(mc);
  ensures \result ==> jana_mc_owners_valid(&mc->partition_owner_core[0],
                                           mc->num_global_partitions,
                                           mc->num_cores);
*/
static bool jana_mc_check_state_header_and_owners(const jana_mc_sched_state_t *mc)
{
    uint32_t n_cores = 0U;
    uint32_t n_parts = 0U;
    uint32_t mf_ticks = 0U;

    if (!mc->initialized) {
        return false;
    }

    n_cores = mc->num_cores;
    if ((n_cores == 0U) || (n_cores > JANA_MAX_CORES)) {
        return false;
    }

    n_parts = mc->num_global_partitions;
    if ((n_parts == 0U) || (n_parts > JANA_MAX_PARTITIONS)) {
        return false;
    }

    mf_ticks = mc->major_frame_ticks;
    if (mf_ticks == 0U) {
        return false;
    }

    return jana_mc_check_owners_in_range(mc->partition_owner_core, n_parts, n_cores);
}

/*@
  requires \valid_read(mc);
  requires jana_mc_state_header_valid(mc);
  requires 0 <= c < mc->num_cores;
  assigns \nothing;
  ensures \result ==> jana_mc_core_active_owned(mc, c);
*/
static bool jana_mc_check_one_core_state_quiet(const jana_mc_sched_state_t *mc,
                                               uint32_t c)
{
    if (!jana_mc_check_one_core_state(mc, c)) {
        return false;
    }

    /*@ assert jana_mc_core_state_ok(mc, c); */
    return true;
}

/*@
  requires \valid_read(mc);
  requires jana_mc_state_header_valid(mc);
  requires n_cores == mc->num_cores;
  assigns \nothing;
  ensures \result ==> jana_mc_core_active_owned(mc, 0);
  ensures \result ==> jana_mc_core_active_owned(mc, 1);
  ensures \result ==> jana_mc_core_active_owned(mc, 2);
  ensures \result ==> jana_mc_core_active_owned(mc, 3);
*/
static bool jana_mc_check_all_cores_quiet(const jana_mc_sched_state_t *mc,
                                          uint32_t n_cores)
{
    if (!jana_mc_check_one_core_state_quiet(mc, 0U)) {
        return false;
    }
    if ((n_cores > 1U) && (!jana_mc_check_one_core_state_quiet(mc, 1U))) {
        return false;
    }
    if ((n_cores > 2U) && (!jana_mc_check_one_core_state_quiet(mc, 2U))) {
        return false;
    }
    if ((n_cores > JANA_CORE_IDX_3) && (!jana_mc_check_one_core_state_quiet(mc, JANA_CORE_IDX_3))) {
        return false;
    }

    return true;
}

/*@
  requires \valid(mc);
  requires \valid_read(owners + (0 .. JANA_MAX_PARTITIONS - 1));
  requires \separated(owners + (0 .. JANA_MAX_PARTITIONS - 1),
                      &mc->core_states[0 .. JANA_MAX_CORES - 1]);
  requires \separated(owners + (0 .. JANA_MAX_PARTITIONS - 1),
                      out_next_partition_id, out_switched);
  requires (owners[0] == mc->partition_owner_core[0]) &&
           (owners[1] == mc->partition_owner_core[1]) &&
           (owners[2] == mc->partition_owner_core[2]) &&
           (owners[3] == mc->partition_owner_core[3]) &&
           (owners[4] == mc->partition_owner_core[4]) &&
           (owners[5] == mc->partition_owner_core[5]) &&
           (owners[6] == mc->partition_owner_core[6]) &&
           (owners[7] == mc->partition_owner_core[7]);
  requires \valid(out_next_partition_id);
  requires \valid(out_switched);
  requires \separated(mc, out_next_partition_id, out_switched);
  requires jana_mc_state_header_valid(mc);
  requires 0 <= c < mc->num_cores;
  assigns mc->core_states[c].current_window_idx,
          mc->core_states[c].active_partition_id,
          mc->core_states[c].ticks_remaining_in_window,
          mc->core_states[c].major_frame_elapsed_ticks,
          mc->core_states[c].major_frame_count,
          *out_next_partition_id,
          *out_switched;
  ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED);
  ensures mc->num_cores == \old(mc->num_cores);
  ensures mc->num_global_partitions == \old(mc->num_global_partitions);
  ensures mc->major_frame_ticks == \old(mc->major_frame_ticks);
  ensures mc->initialized == \old(mc->initialized);
  ensures \forall integer p; 0 <= p < JANA_MAX_PARTITIONS ==>
    owners[p] == \old(owners[p]);
  ensures (\result == JANA_OK) ==> jana_mc_core_active_owned(mc, c);
  ensures (\result == JANA_OK) ==>
    (*out_next_partition_id == mc->core_states[c].active_partition_id);
  ensures (\result == JANA_OK) ==>
    (mc->partition_owner_core[*out_next_partition_id] == c);
*/
static jana_status_t jana_mc_tick_core_step(jana_mc_sched_state_t *mc,
                                            const uint32_t *owners,
                                            uint32_t c,
                                            uint32_t *out_next_partition_id,
                                            bool *out_switched)
{
    jana_status_t st = JANA_OK;
    uint32_t next_part = 0U;
    bool sw = false;

    if (!jana_mc_check_one_core_state_base(mc, c)) {
        return JANA_ERR_NOT_INITIALIZED;
    }
    if (!jana_mc_check_core_ownership(&mc->core_states[c].config, owners, c)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    st = jana_sched_tick(&mc->core_states[c],
                         &next_part,
                         &sw);

    /*@ assert mc->num_cores == \at(mc->num_cores, Pre); */
    /*@ assert mc->num_global_partitions == \at(mc->num_global_partitions, Pre); */
    /*@ assert mc->major_frame_ticks == \at(mc->major_frame_ticks, Pre); */
    /*@ assert mc->initialized == \at(mc->initialized, Pre); */
    /*@ assert \forall integer p; 0 <= p < JANA_MAX_PARTITIONS ==>
          owners[p] == \at(owners[p], Pre); */
    /*@ assert \forall integer p; 0 <= p < JANA_MAX_PARTITIONS ==>
          mc->partition_owner_core[p] == \at(mc->partition_owner_core[p], Pre); */
    /*@ assert st == JANA_OK; */
    /*@ assert mc->core_states[c].current_window_idx < mc->core_states[c].config.num_windows; */
    /*@ assert mc->core_states[c].active_partition_id == mc->core_states[c].config.windows[mc->core_states[c].current_window_idx].partition_id; */
    /*@ assert mc->core_states[c].active_partition_id < mc->core_states[c].config.num_partitions; */
    /*@ assert mc->core_states[c].active_partition_id < JANA_MAX_PARTITIONS; */
    /*@ assert jana_mc_core_owns_windows(&mc->core_states[c].config, owners, c); */
    /*@ assert owners[mc->core_states[c].active_partition_id] == c; */
    /*@ assert \let p = mc->core_states[c].active_partition_id;
          owners[p] == \at(owners[\at(p, Here)], Pre); */
    /*@ assert \let p = mc->core_states[c].active_partition_id;
          mc->partition_owner_core[p] == \at(mc->partition_owner_core[\at(p, Here)], Pre); */
    /*@ assert mc->partition_owner_core[mc->core_states[c].active_partition_id] == c; */

    *out_next_partition_id = next_part;
    *out_switched = sw;

    return st;
}

/*@
  requires \valid(mc);
  requires \valid_read(owners + (0 .. JANA_MAX_PARTITIONS - 1));
  requires \separated(owners + (0 .. JANA_MAX_PARTITIONS - 1),
                      &mc->core_states[0 .. JANA_MAX_CORES - 1]);
  requires \separated(owners + (0 .. JANA_MAX_PARTITIONS - 1),
                      out_next_partition_id, out_switched);
  requires (owners[0] == mc->partition_owner_core[0]) &&
           (owners[1] == mc->partition_owner_core[1]) &&
           (owners[2] == mc->partition_owner_core[2]) &&
           (owners[3] == mc->partition_owner_core[3]) &&
           (owners[4] == mc->partition_owner_core[4]) &&
           (owners[5] == mc->partition_owner_core[5]) &&
           (owners[6] == mc->partition_owner_core[6]) &&
           (owners[7] == mc->partition_owner_core[7]);
  requires \valid(out_next_partition_id);
  requires \valid(out_switched);
  requires \separated(mc, out_next_partition_id, out_switched);
  requires jana_mc_state_header_valid(mc);
  requires jana_mc_owners_valid(owners,
                                mc->num_global_partitions,
                                mc->num_cores);
  requires 0 <= c < mc->num_cores;
  assigns mc->core_states[c].current_window_idx,
          mc->core_states[c].active_partition_id,
          mc->core_states[c].ticks_remaining_in_window,
          mc->core_states[c].major_frame_elapsed_ticks,
          mc->core_states[c].major_frame_count,
          *out_next_partition_id,
          *out_switched;
  ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED);
  ensures mc->num_cores == \old(mc->num_cores);
  ensures mc->num_global_partitions == \old(mc->num_global_partitions);
  ensures mc->major_frame_ticks == \old(mc->major_frame_ticks);
  ensures mc->initialized == \old(mc->initialized);
  ensures jana_mc_owners_valid(owners,
                               mc->num_global_partitions,
                               mc->num_cores);
  ensures (\result == JANA_OK) ==> jana_mc_core_active_owned(mc, c);
  ensures (\result == JANA_OK) ==>
    (*out_next_partition_id == mc->core_states[c].active_partition_id);
  ensures (\result == JANA_OK) ==>
    (mc->partition_owner_core[*out_next_partition_id] == c);
*/
static jana_status_t jana_mc_tick_one_core_checked(jana_mc_sched_state_t *mc,
                                                   const uint32_t *owners,
                                                   uint32_t c,
                                                   uint32_t *out_next_partition_id,
                                                   bool *out_switched)
{
    /*@ assert (mc->num_global_partitions <= 0) || (owners[0] < mc->num_cores); */
    /*@ assert (mc->num_global_partitions <= 1) || (owners[1] < mc->num_cores); */
    /*@ assert (mc->num_global_partitions <= 2) || (owners[2] < mc->num_cores); */
    /*@ assert (mc->num_global_partitions <= 3) || (owners[3] < mc->num_cores); */
    /*@ assert (mc->num_global_partitions <= 4) || (owners[4] < mc->num_cores); */
    /*@ assert (mc->num_global_partitions <= 5) || (owners[5] < mc->num_cores); */
    /*@ assert (mc->num_global_partitions <= 6) || (owners[6] < mc->num_cores); */
    /*@ assert (mc->num_global_partitions <= 7) || (owners[7] < mc->num_cores); */
    jana_status_t st = jana_mc_tick_core_step(mc, owners, c, out_next_partition_id, out_switched);
    /*@ assert (mc->num_global_partitions <= 0) || (owners[0] < mc->num_cores); */
    /*@ assert (mc->num_global_partitions <= 1) || (owners[1] < mc->num_cores); */
    /*@ assert (mc->num_global_partitions <= 2) || (owners[2] < mc->num_cores); */
    /*@ assert (mc->num_global_partitions <= 3) || (owners[3] < mc->num_cores); */
    /*@ assert (mc->num_global_partitions <= 4) || (owners[4] < mc->num_cores); */
    /*@ assert (mc->num_global_partitions <= 5) || (owners[5] < mc->num_cores); */
    /*@ assert (mc->num_global_partitions <= 6) || (owners[6] < mc->num_cores); */
    /*@ assert (mc->num_global_partitions <= 7) || (owners[7] < mc->num_cores); */
    return st;
}

jana_status_t jana_mc_sched_tick_core(jana_mc_sched_state_t *mc,
                                      uint32_t core_id,
                                      uint32_t *out_next_partition_id,
                                      bool *out_switched)
{
    uint32_t n_cores = 0U;

    if ((mc == NULL) || (out_next_partition_id == NULL) || (out_switched == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_mc_check_state_header_and_owners(mc)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    n_cores = mc->num_cores;
    if (core_id >= n_cores) {
        if (!jana_mc_check_all_cores_quiet(mc, n_cores)) {
            return JANA_ERR_NOT_INITIALIZED;
        }
        return JANA_ERR_INVALID_ARG;
    }

    if (core_id == 0U) {
        if ((n_cores > 1U) && (!jana_mc_check_one_core_state_quiet(mc, 1U))) {
            return JANA_ERR_NOT_INITIALIZED;
        }
        if ((n_cores > 2U) && (!jana_mc_check_one_core_state_quiet(mc, 2U))) {
            return JANA_ERR_NOT_INITIALIZED;
        }
        if ((n_cores > JANA_CORE_IDX_3) && (!jana_mc_check_one_core_state_quiet(mc, JANA_CORE_IDX_3))) {
            return JANA_ERR_NOT_INITIALIZED;
        }
        return jana_mc_tick_one_core_checked(mc, mc->partition_owner_core, 0U, out_next_partition_id, out_switched);
    }

    if (!jana_mc_check_one_core_state_quiet(mc, 0U)) {
        return JANA_ERR_NOT_INITIALIZED;
    }
    if (core_id == 1U) {
        if ((n_cores > 2U) && (!jana_mc_check_one_core_state_quiet(mc, 2U))) {
            return JANA_ERR_NOT_INITIALIZED;
        }
        if ((n_cores > JANA_CORE_IDX_3) && (!jana_mc_check_one_core_state_quiet(mc, JANA_CORE_IDX_3))) {
            return JANA_ERR_NOT_INITIALIZED;
        }
        return jana_mc_tick_one_core_checked(mc, mc->partition_owner_core, 1U, out_next_partition_id, out_switched);
    }

    if (!jana_mc_check_one_core_state_quiet(mc, 1U)) {
        return JANA_ERR_NOT_INITIALIZED;
    }
    if (core_id == 2U) {
        if ((n_cores > JANA_CORE_IDX_3) && (!jana_mc_check_one_core_state_quiet(mc, JANA_CORE_IDX_3))) {
            return JANA_ERR_NOT_INITIALIZED;
        }
        return jana_mc_tick_one_core_checked(mc, mc->partition_owner_core, 2U, out_next_partition_id, out_switched);
    }

    if (!jana_mc_check_one_core_state_quiet(mc, 2U)) {
        return JANA_ERR_NOT_INITIALIZED;
    }
    return jana_mc_tick_one_core_checked(mc, mc->partition_owner_core, JANA_CORE_IDX_3, out_next_partition_id, out_switched);
}

jana_status_t jana_mc_sched_get_active_partition(const jana_mc_sched_state_t *mc,
                                                   uint32_t core_id,
                                                   uint32_t *out_partition_id)
{
    uint32_t n_cores = 0U;

    if ((mc == NULL) || (out_partition_id == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_mc_check_state_header_and_owners(mc)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    n_cores = mc->num_cores;
    if (!jana_mc_check_all_cores_quiet(mc, n_cores)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (core_id >= n_cores) {
        return JANA_ERR_INVALID_ARG;
    }

    if (core_id == 0U) {
        *out_partition_id = mc->core_states[0U].active_partition_id;
        return JANA_OK;
    }
    if (core_id == 1U) {
        *out_partition_id = mc->core_states[1U].active_partition_id;
        return JANA_OK;
    }
    if (core_id == 2U) {
        *out_partition_id = mc->core_states[2U].active_partition_id;
        return JANA_OK;
    }
    *out_partition_id = mc->core_states[JANA_CORE_IDX_3].active_partition_id;
    return JANA_OK;
}
