/**
 * @file tsp_sched.c
 * @brief Implementação formalmente verificável do escalonador temporal TSP (ARINC 653).
 * SPDX-License-Identifier: Apache-2.0
 * @req HLR-SYS-003, HLR-TSP-TIME-001, HLR-TSP-TIME-002, HLR-TSP-TIME-003, HLR-TSP-TIME-004, HLR-TSP-TIME-005, HLR-TSP-TIME-006, HLR-SAFE-001, HLR-SAFE-002, HLR-SAFE-003
 * @llr LLR-SCHED-001, LLR-SCHED-002, LLR-SCHED-003, LLR-SCHED-004, LLR-SCHED-005
 */
#include "jana/tsp_sched.h"

jana_status_t jana_sched_validate_config(const jana_schedule_config_t *cfg)
{
    uint64_t total_ticks = 0ULL;
    uint32_t i = 0U;

    if (cfg == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if ((cfg->num_partitions == 0U) || (cfg->num_partitions > JANA_MAX_PARTITIONS)) {
        return JANA_ERR_INVALID_SCHEDULE;
    }

    if ((cfg->num_windows == 0U) || (cfg->num_windows > JANA_MAX_WINDOWS)) {
        return JANA_ERR_INVALID_SCHEDULE;
    }

    if (cfg->major_frame_ticks == 0U) {
        return JANA_ERR_INVALID_SCHEDULE;
    }

    /*@
      loop invariant 0 <= i <= cfg->num_windows;
      loop invariant \forall integer k; 0 <= k < i ==>
        jana_valid_window(cfg->windows[k].partition_id,
                           cfg->windows[k].duration_ticks,
                           cfg->num_partitions);
      loop invariant total_ticks == jana_sum_durations(&cfg->windows[0], i);
      loop invariant total_ticks <= i * UINT32_MAX;
      loop assigns i, total_ticks;
      loop variant cfg->num_windows - i;
    */
    for (i = 0U; i < cfg->num_windows; i++) {
        uint32_t part_id = cfg->windows[i].partition_id;
        uint32_t dur = cfg->windows[i].duration_ticks;

        if (part_id >= cfg->num_partitions) {
            return JANA_ERR_INVALID_SCHEDULE;
        }

        if (dur == 0U) {
            return JANA_ERR_INVALID_SCHEDULE;
        }

        total_ticks += (uint64_t)dur;
    }

    if (total_ticks != (uint64_t)cfg->major_frame_ticks) {
        return JANA_ERR_INVALID_SCHEDULE;
    }

    return JANA_OK;
}

/*@
  requires 1 <= count <= JANA_MAX_WINDOWS;
  requires \valid(dst + (0 .. JANA_MAX_WINDOWS - 1));
  requires \valid_read(src + (0 .. JANA_MAX_WINDOWS - 1));
  requires \separated(dst + (0 .. JANA_MAX_WINDOWS - 1),
                      src + (0 .. JANA_MAX_WINDOWS - 1));
  requires \forall integer k; 0 <= k < count ==> src[k] <= UINT32_MAX;
  assigns dst[0 .. JANA_MAX_WINDOWS - 1];
  ensures \forall integer k; 0 <= k < count ==> dst[k] == \old(src[k]);
*/
static void jana_store_starts(uint32_t *dst, const uint64_t *src, uint32_t count)
{
    uint32_t i = 0U;

    /*@
      loop invariant count <= i <= JANA_MAX_WINDOWS;
      loop assigns i, dst[count .. JANA_MAX_WINDOWS - 1];
      loop variant JANA_MAX_WINDOWS - i;
    */
    for (i = count; i < JANA_MAX_WINDOWS; i++) {
        dst[i] = 0U;
    }

    /*@
      loop invariant 0 <= i <= count;
      loop invariant \forall integer k; 0 <= k < i ==> dst[k] == \at(src[k], Pre);
      loop assigns i, dst[0 .. count - 1];
      loop variant count - i;
    */
    for (i = 0U; i < count; i++) {
        dst[i] = (uint32_t)src[i];
    }
}

/*@
  requires jana_valid_config(cfg);
  requires \valid(dst_starts + (0 .. JANA_MAX_WINDOWS - 1));
  requires \separated(cfg, dst_starts + (0 .. JANA_MAX_WINDOWS - 1));
  assigns dst_starts[0 .. JANA_MAX_WINDOWS - 1];
  ensures jana_valid_window_starts(cfg, dst_starts);
*/
static void jana_compute_window_starts(const jana_schedule_config_t *cfg,
                                       uint32_t *dst_starts)
{
    uint64_t tmp_starts[JANA_MAX_WINDOWS];
    uint64_t acc = 0ULL;
    uint32_t i = 0U;
    uint32_t num_wins = cfg->num_windows;

    /*@
      loop invariant 0 <= i <= JANA_MAX_WINDOWS;
      loop invariant \forall integer k; 0 <= k < i ==> tmp_starts[k] == 0;
      loop assigns i, tmp_starts[0 .. JANA_MAX_WINDOWS - 1];
      loop variant JANA_MAX_WINDOWS - i;
    */
    for (i = 0U; i < JANA_MAX_WINDOWS; i++) {
        tmp_starts[i] = 0ULL;
    }

    /*@
      loop invariant 0 <= i <= num_wins;
      loop invariant acc == jana_sum_durations(&cfg->windows[0], i);
      loop invariant acc <= i * UINT32_MAX;
      loop invariant (i > 0) ==> (tmp_starts[0] == 0);
      loop invariant \forall integer k; 0 <= k < i - 1 ==>
        tmp_starts[k + 1] == tmp_starts[k] + cfg->windows[k].duration_ticks;
      loop invariant (i > 0) ==>
        (tmp_starts[i - 1] + cfg->windows[i - 1].duration_ticks == acc);
      loop assigns i, acc, tmp_starts[0 .. JANA_MAX_WINDOWS - 1];
      loop variant num_wins - i;
    */
    for (i = 0U; i < num_wins; i++) {
        tmp_starts[i] = acc;
        acc += (uint64_t)cfg->windows[i].duration_ticks;
    }

    /*@ ghost
      uint32_t j = num_wins - 1U;
      /@
        loop invariant 0 <= j <= num_wins - 1;
        loop invariant \forall integer k; j <= k < num_wins ==>
          (tmp_starts[k] + cfg->windows[k].duration_ticks <= cfg->major_frame_ticks) &&
          (tmp_starts[k] < cfg->major_frame_ticks);
        loop assigns j;
        loop variant j;
      @/
      for (; j > 0U; j--) {
      }
    */

    jana_store_starts(dst_starts, tmp_starts, num_wins);

    /*@ assert \forall integer k; 0 <= k < num_wins ==>
          cfg->windows[k].duration_ticks == \at(cfg->windows[k].duration_ticks, Pre); */
    /*@ assert cfg->num_windows == \at(cfg->num_windows, Pre); */
    /*@ assert cfg->major_frame_ticks == \at(cfg->major_frame_ticks, Pre); */
}

/*@
  requires 1 <= count <= JANA_MAX_WINDOWS;
  requires \valid(dst + (0 .. JANA_MAX_WINDOWS - 1));
  requires \valid_read(src + (0 .. JANA_MAX_WINDOWS - 1));
  requires \separated(dst + (0 .. JANA_MAX_WINDOWS - 1),
                      src + (0 .. JANA_MAX_WINDOWS - 1));
  assigns dst[0 .. JANA_MAX_WINDOWS - 1].partition_id;
  ensures \forall integer k; 0 <= k < count ==>
    dst[k].partition_id == \old(src[k].partition_id);
*/
static void jana_copy_window_partitions(jana_time_window_t *dst,
                                        const jana_time_window_t *src,
                                        uint32_t count)
{
    uint32_t i = 0U;

    /*@
      loop invariant count <= i <= JANA_MAX_WINDOWS;
      loop assigns i, dst[count .. JANA_MAX_WINDOWS - 1].partition_id;
      loop variant JANA_MAX_WINDOWS - i;
    */
    for (i = count; i < JANA_MAX_WINDOWS; i++) {
        dst[i].partition_id = 0U;
    }

    /*@
      loop invariant 0 <= i <= count;
      loop invariant \forall integer k; 0 <= k < i ==>
        dst[k].partition_id == \at(src[k].partition_id, Pre);
      loop assigns i, dst[0 .. count - 1].partition_id;
      loop variant count - i;
    */
    for (i = 0U; i < count; i++) {
        dst[i].partition_id = src[i].partition_id;
    }
}

/*@
  requires 1 <= count <= JANA_MAX_WINDOWS;
  requires \valid(dst + (0 .. JANA_MAX_WINDOWS - 1));
  requires \valid_read(src + (0 .. JANA_MAX_WINDOWS - 1));
  requires \separated(dst + (0 .. JANA_MAX_WINDOWS - 1),
                      src + (0 .. JANA_MAX_WINDOWS - 1));
  assigns dst[0 .. JANA_MAX_WINDOWS - 1].duration_ticks;
  ensures \forall integer k; 0 <= k < count ==>
    dst[k].duration_ticks == \old(src[k].duration_ticks);
*/
static void jana_copy_window_durations(jana_time_window_t *dst,
                                       const jana_time_window_t *src,
                                       uint32_t count)
{
    uint32_t i = 0U;

    /*@
      loop invariant count <= i <= JANA_MAX_WINDOWS;
      loop assigns i, dst[count .. JANA_MAX_WINDOWS - 1].duration_ticks;
      loop variant JANA_MAX_WINDOWS - i;
    */
    for (i = count; i < JANA_MAX_WINDOWS; i++) {
        dst[i].duration_ticks = 0U;
    }

    /*@
      loop invariant 0 <= i <= count;
      loop invariant \forall integer k; 0 <= k < i ==>
        dst[k].duration_ticks == \at(src[k].duration_ticks, Pre);
      loop assigns i, dst[0 .. count - 1].duration_ticks;
      loop variant count - i;
    */
    for (i = 0U; i < count; i++) {
        dst[i].duration_ticks = src[i].duration_ticks;
    }
}

/*@
  requires \valid(state);
  requires jana_valid_config(cfg);
  requires \separated(state, cfg);
  assigns state->config;
  ensures state->config.num_partitions == \old(cfg->num_partitions);
  ensures state->config.num_windows == \old(cfg->num_windows);
  ensures state->config.major_frame_ticks == \old(cfg->major_frame_ticks);
  ensures \forall integer k; 0 <= k < \old(cfg->num_windows) ==>
    state->config.windows[k].partition_id == \old(cfg->windows[k].partition_id);
  ensures \forall integer k; 0 <= k < \old(cfg->num_windows) ==>
    state->config.windows[k].duration_ticks == \old(cfg->windows[k].duration_ticks);
  ensures jana_valid_config(&state->config);
*/
static void jana_copy_config_to_state(jana_sched_state_t *state,
                                      const jana_schedule_config_t *cfg)
{
    uint32_t n_parts = cfg->num_partitions;
    uint32_t n_wins = cfg->num_windows;
    uint32_t mf_ticks = cfg->major_frame_ticks;

    state->config.num_partitions = n_parts;
    state->config.num_windows = n_wins;
    state->config.major_frame_ticks = mf_ticks;

    jana_copy_window_partitions(&state->config.windows[0], &cfg->windows[0], n_wins);
    jana_copy_window_durations(&state->config.windows[0], &cfg->windows[0], n_wins);

    /*@ assert state->config.num_partitions == n_parts; */
    /*@ assert state->config.num_windows == n_wins; */
    /*@ assert state->config.major_frame_ticks == mf_ticks; */
    /*@ assert \forall integer k; 0 <= k < n_wins ==>
          state->config.windows[k].partition_id == \at(cfg->windows[k].partition_id, Pre); */
    /*@ assert \forall integer k; 0 <= k < n_wins ==>
          state->config.windows[k].duration_ticks == \at(cfg->windows[k].duration_ticks, Pre); */

    /*@ ghost
      uint32_t g = 0U;
      /@
        loop invariant 0 <= g <= n_wins;
        loop invariant jana_sum_durations{Here}(&state->config.windows[0], g) ==
                       jana_sum_durations{Pre}(&cfg->windows[0], g);
        loop assigns g;
        loop variant n_wins - g;
      @/
      for (; g < n_wins; g++) {
      }
    */
}

/*@
  requires \valid(state);
  requires jana_valid_config_bounds(&state->config);
  requires jana_valid_window_starts(&state->config, &state->window_start_ticks[0]);
  assigns state->current_window_idx,
          state->active_partition_id,
          state->ticks_remaining_in_window,
          state->major_frame_elapsed_ticks,
          state->major_frame_count,
          state->initialized;
  ensures jana_valid_state(state);
  ensures state->current_window_idx == 0;
  ensures state->major_frame_elapsed_ticks == 0;
  ensures state->major_frame_count == 0;
*/
static void jana_reset_runtime_fields(jana_sched_state_t *state)
{
    state->current_window_idx = 0U;
    state->active_partition_id = state->config.windows[0].partition_id;
    state->ticks_remaining_in_window = state->config.windows[0].duration_ticks;
    state->major_frame_elapsed_ticks = 0U;
    state->major_frame_count = 0ULL;
    state->initialized = true;
}

jana_status_t jana_sched_init(jana_sched_state_t *state,
                              const jana_schedule_config_t *cfg)
{
    jana_status_t status = JANA_OK;

    if ((state == NULL) || (cfg == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    status = jana_sched_validate_config(cfg);
    if (status != JANA_OK) {
        state->initialized = false;
        return status;
    }

    jana_copy_config_to_state(state, cfg);
    jana_compute_window_starts(&state->config, state->window_start_ticks);
    /*@ assert \forall integer k; 0 <= k < state->config.num_windows ==>
          state->config.windows[k].partition_id == \at(cfg->windows[k].partition_id, Pre); */
    /*@ assert \forall integer k; 0 <= k < state->config.num_windows ==>
          state->config.windows[k].duration_ticks == \at(cfg->windows[k].duration_ticks, Pre); */
    jana_reset_runtime_fields(state);

    return JANA_OK;
}

/*@
  requires \valid_read(state);
  assigns \nothing;
  ensures \result <==> jana_valid_state(state);
*/
static bool jana_sched_is_state_valid(const jana_sched_state_t *state)
{
    uint32_t win_idx = 0U;
    uint32_t win_dur = 0U;
    uint32_t num_win = 0U;
    uint64_t expected_elapsed = 0ULL;
    uint32_t i = 0U;

    if (!state->initialized) {
        return false;
    }

    if ((state->config.num_partitions == 0U) ||
        (state->config.num_partitions > JANA_MAX_PARTITIONS)) {
        return false;
    }

    num_win = state->config.num_windows;
    if ((num_win == 0U) || (num_win > JANA_MAX_WINDOWS)) {
        return false;
    }

    if (state->config.major_frame_ticks == 0U) {
        return false;
    }

    /*@
      loop invariant 0 <= i <= num_win;
      loop invariant \forall integer k; 0 <= k < i ==>
        jana_valid_window(state->config.windows[k].partition_id,
                           state->config.windows[k].duration_ticks,
                           state->config.num_partitions);
      loop assigns i;
      loop variant num_win - i;
    */
    for (i = 0U; i < num_win; i++) {
        if ((state->config.windows[i].partition_id >= state->config.num_partitions) ||
            (state->config.windows[i].duration_ticks == 0U)) {
            return false;
        }
    }

    if (state->window_start_ticks[0] != 0U) {
        return false;
    }

    /*@
      loop invariant 0 <= i <= num_win - 1;
      loop invariant \forall integer k; 0 <= k < i ==>
        state->window_start_ticks[k + 1] ==
          state->window_start_ticks[k] + state->config.windows[k].duration_ticks;
      loop assigns i;
      loop variant (num_win - 1) - i;
    */
    for (i = 0U; i < (num_win - 1U); i++) {
        uint64_t next_start = (uint64_t)state->window_start_ticks[i] +
                              (uint64_t)state->config.windows[i].duration_ticks;
        if (next_start != (uint64_t)state->window_start_ticks[i + 1U]) {
            return false;
        }
    }

    if (((uint64_t)state->window_start_ticks[num_win - 1U] +
         (uint64_t)state->config.windows[num_win - 1U].duration_ticks) !=
        (uint64_t)state->config.major_frame_ticks) {
        return false;
    }

    /*@
      loop invariant 0 <= i <= num_win;
      loop invariant \forall integer k; 0 <= k < i ==>
        state->window_start_ticks[k] + state->config.windows[k].duration_ticks <=
          state->config.major_frame_ticks;
      loop assigns i;
      loop variant num_win - i;
    */
    for (i = 0U; i < num_win; i++) {
        uint64_t end_tick = (uint64_t)state->window_start_ticks[i] +
                            (uint64_t)state->config.windows[i].duration_ticks;
        if (end_tick > (uint64_t)state->config.major_frame_ticks) {
            return false;
        }
    }

    win_idx = state->current_window_idx;
    if (win_idx >= num_win) {
        return false;
    }

    if (state->active_partition_id != state->config.windows[win_idx].partition_id) {
        return false;
    }
    /*@ assert state->active_partition_id < state->config.num_partitions; */

    win_dur = state->config.windows[win_idx].duration_ticks;
    if ((state->ticks_remaining_in_window == 0U) ||
        (state->ticks_remaining_in_window > win_dur)) {
        return false;
    }

    expected_elapsed = (uint64_t)state->window_start_ticks[win_idx] +
                       (uint64_t)(win_dur - state->ticks_remaining_in_window);
    if ((uint64_t)state->major_frame_elapsed_ticks != expected_elapsed) {
        return false;
    }
    /*@ assert state->major_frame_elapsed_ticks < state->config.major_frame_ticks; */

    return true;
}

jana_status_t jana_sched_tick(jana_sched_state_t *state,
                                uint32_t *out_next_partition_id,
                                bool *out_switched)
{
    uint32_t next_win = 0U;

    if ((state == NULL) || (out_next_partition_id == NULL) || (out_switched == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_sched_is_state_valid(state)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (state->ticks_remaining_in_window > 1U) {
        state->ticks_remaining_in_window -= 1U;
        state->major_frame_elapsed_ticks += 1U;
        *out_next_partition_id = state->active_partition_id;
        *out_switched = false;
        return JANA_OK;
    }

    next_win = state->current_window_idx + 1U;
    if (next_win >= state->config.num_windows) {
        next_win = 0U;
        state->major_frame_elapsed_ticks = 0U;
        if (state->major_frame_count < UINT64_MAX) {
            state->major_frame_count += 1ULL;
        }
        /*@ assert state->major_frame_elapsed_ticks == state->window_start_ticks[0]; */
    } else {
        /*@ assert state->window_start_ticks[next_win] ==
                   state->window_start_ticks[state->current_window_idx] +
                   state->config.windows[state->current_window_idx].duration_ticks; */
        /*@ assert state->major_frame_elapsed_ticks + 1 ==
                   state->window_start_ticks[next_win]; */
        /*@ assert state->window_start_ticks[next_win] +
                   state->config.windows[next_win].duration_ticks <=
                   state->config.major_frame_ticks; */
        state->major_frame_elapsed_ticks += 1U;
    }

    state->current_window_idx = next_win;
    state->active_partition_id = state->config.windows[next_win].partition_id;
    state->ticks_remaining_in_window = state->config.windows[next_win].duration_ticks;
    *out_next_partition_id = state->active_partition_id;
    *out_switched = true;

    return JANA_OK;
}

jana_status_t jana_sched_get_active_partition(const jana_sched_state_t *state,
                                                uint32_t *out_partition_id)
{
    if ((state == NULL) || (out_partition_id == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_sched_is_state_valid(state)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    *out_partition_id = state->active_partition_id;
    return JANA_OK;
}
