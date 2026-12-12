/**
 * @file tsp_sched.h
 * @brief Escalonador temporal estático ARINC 653 / TSP com contratos formais ACSL.
 * SPDX-License-Identifier: Apache-2.0
 * @req HLR-TSP-TIME-001, HLR-TSP-TIME-002, HLR-TSP-TIME-003, HLR-TSP-TIME-004, HLR-TSP-TIME-005, HLR-TSP-TIME-006, HLR-SAFE-002
 * @llr LLR-SCHED-001, LLR-SCHED-002, LLR-SCHED-003, LLR-SCHED-004, LLR-SCHED-005
 */
#ifndef JANA_TSP_SCHED_H
#define JANA_TSP_SCHED_H

#include "jana/types.h"

#define JANA_MAX_PARTITIONS 8U
#define JANA_MAX_WINDOWS    16U

typedef struct {
    uint32_t partition_id;
    uint32_t duration_ticks;
} jana_time_window_t;

typedef struct {
    uint32_t num_partitions;
    uint32_t num_windows;
    uint32_t major_frame_ticks;
    jana_time_window_t windows[JANA_MAX_WINDOWS];
} jana_schedule_config_t;

typedef struct {
    jana_schedule_config_t config;
    uint32_t window_start_ticks[JANA_MAX_WINDOWS];
    uint32_t current_window_idx;
    uint32_t active_partition_id;
    uint32_t ticks_remaining_in_window;
    uint32_t major_frame_elapsed_ticks;
    uint64_t major_frame_count;
    bool initialized;
} jana_sched_state_t;

/*@
  axiomatic JanaSumDurations {
    logic integer jana_sum_durations{L}(jana_time_window_t *w, integer n)
      reads w[0 .. n - 1].duration_ticks;

    axiom jana_sum_durations_zero{L}:
      \forall jana_time_window_t *w, integer n;
        n <= 0 ==> jana_sum_durations(w, n) == 0;

    axiom jana_sum_durations_step{L}:
      \forall jana_time_window_t *w, integer n;
        n > 0 ==>
        jana_sum_durations(w, n) ==
          jana_sum_durations(w, n - 1) + w[n - 1].duration_ticks;
  }

  predicate jana_valid_window(integer part_id, integer dur, integer num_parts) =
    (part_id < num_parts) && (dur >= 1);

  predicate jana_valid_config_bounds{L}(jana_schedule_config_t *cfg) =
    \valid_read(cfg) &&
    (1 <= cfg->num_partitions <= JANA_MAX_PARTITIONS) &&
    (1 <= cfg->num_windows <= JANA_MAX_WINDOWS) &&
    (\forall integer i; 0 <= i < cfg->num_windows ==>
      jana_valid_window(cfg->windows[i].partition_id,
                         cfg->windows[i].duration_ticks,
                         cfg->num_partitions)) &&
    (1 <= cfg->major_frame_ticks <= UINT32_MAX);

  predicate jana_valid_config{L}(jana_schedule_config_t *cfg) =
    jana_valid_config_bounds(cfg) &&
    (jana_sum_durations(&cfg->windows[0], cfg->num_windows) == cfg->major_frame_ticks);

  predicate jana_valid_window_starts{L}(jana_schedule_config_t *cfg, uint32_t *starts) =
    \valid_read(cfg) &&
    \valid_read(starts + (0 .. JANA_MAX_WINDOWS - 1)) &&
    (1 <= cfg->num_windows <= JANA_MAX_WINDOWS) &&
    (starts[0] == 0) &&
    (\forall integer i; 0 <= i < cfg->num_windows - 1 ==>
      starts[i + 1] == starts[i] + cfg->windows[i].duration_ticks) &&
    (starts[cfg->num_windows - 1] + cfg->windows[cfg->num_windows - 1].duration_ticks ==
      cfg->major_frame_ticks) &&
    (\forall integer i; 0 <= i < cfg->num_windows ==>
      starts[i] + cfg->windows[i].duration_ticks <= cfg->major_frame_ticks);

  predicate jana_valid_state{L}(jana_sched_state_t *st) =
    \valid_read(st) &&
    (st->initialized == \true) &&
    jana_valid_config_bounds(&st->config) &&
    jana_valid_window_starts(&st->config, &st->window_start_ticks[0]) &&
    (st->current_window_idx < st->config.num_windows) &&
    (st->active_partition_id == st->config.windows[st->current_window_idx].partition_id) &&
    (st->active_partition_id < st->config.num_partitions) &&
    (1 <= st->ticks_remaining_in_window <= st->config.windows[st->current_window_idx].duration_ticks) &&
    (st->major_frame_elapsed_ticks ==
      st->window_start_ticks[st->current_window_idx] +
      (st->config.windows[st->current_window_idx].duration_ticks - st->ticks_remaining_in_window)) &&
    (st->major_frame_elapsed_ticks < st->config.major_frame_ticks);
*/

/*@
  requires (cfg == \null) || \valid_read(cfg);
  assigns \nothing;
  behavior null_cfg:
    assumes cfg == \null;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior valid_or_invalid:
    assumes (cfg != \null) && \valid_read(cfg);
    ensures (\result == JANA_OK) <==> jana_valid_config(cfg);
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_SCHEDULE);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_sched_validate_config(const jana_schedule_config_t *cfg);

/*@
  requires (state == \null) || \valid(state);
  requires (cfg == \null) || \valid_read(cfg);
  requires (state != \null) && (cfg != \null) ==> \separated(state, cfg);
  assigns *state;
  behavior null_args:
    assumes (state == \null) || (cfg == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior bad_cfg:
    assumes (state != \null) && (cfg != \null) && !jana_valid_config(cfg);
    assigns state->initialized;
    ensures state->initialized == \false;
    ensures \result == JANA_ERR_INVALID_SCHEDULE;
  behavior ok_cfg:
    assumes (state != \null) && (cfg != \null) && jana_valid_config(cfg);
    assigns *state;
    ensures \result == JANA_OK;
    ensures jana_valid_state(state);
    ensures state->current_window_idx == 0;
    ensures state->major_frame_elapsed_ticks == 0;
    ensures state->major_frame_count == 0;
    ensures state->config.num_partitions == \old(cfg->num_partitions);
    ensures state->config.num_windows == \old(cfg->num_windows);
    ensures state->config.major_frame_ticks == \old(cfg->major_frame_ticks);
    ensures \forall integer k; 0 <= k < \old(cfg->num_windows) ==>
      state->config.windows[k].partition_id == \old(cfg->windows[k].partition_id);
    ensures \forall integer k; 0 <= k < \old(cfg->num_windows) ==>
      state->config.windows[k].duration_ticks == \old(cfg->windows[k].duration_ticks);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_sched_init(jana_sched_state_t *state,
                                const jana_schedule_config_t *cfg);

/*@
  requires (state == \null) || \valid(state);
  requires (out_next_partition_id == \null) || \valid(out_next_partition_id);
  requires (out_switched == \null) || \valid(out_switched);
  requires (state != \null) && (out_next_partition_id != \null) ==>
    \separated(state, out_next_partition_id);
  requires (state != \null) && (out_switched != \null) ==>
    \separated(state, out_switched);
  requires (out_next_partition_id != \null) && (out_switched != \null) ==>
    \separated(out_next_partition_id, out_switched);
  behavior null_args:
    assumes (state == \null) || (out_next_partition_id == \null) || (out_switched == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior not_init:
    assumes (state != \null) && (out_next_partition_id != \null) && (out_switched != \null);
    assumes !jana_valid_state(state);
    assigns \nothing;
    ensures \result == JANA_ERR_NOT_INITIALIZED;
  behavior stay_in_window:
    assumes (state != \null) && (out_next_partition_id != \null) && (out_switched != \null);
    assumes jana_valid_state(state);
    assumes state->ticks_remaining_in_window > 1;
    assigns state->ticks_remaining_in_window,
            state->major_frame_elapsed_ticks,
            *out_next_partition_id,
            *out_switched;
    ensures \result == JANA_OK;
    ensures jana_valid_state(state);
    ensures state->current_window_idx == \old(state->current_window_idx);
    ensures state->ticks_remaining_in_window == \old(state->ticks_remaining_in_window) - 1;
    ensures *out_switched == \false;
    ensures *out_next_partition_id == state->active_partition_id;
  behavior switch_window:
    assumes (state != \null) && (out_next_partition_id != \null) && (out_switched != \null);
    assumes jana_valid_state(state);
    assumes state->ticks_remaining_in_window == 1;
    assigns state->current_window_idx,
            state->active_partition_id,
            state->ticks_remaining_in_window,
            state->major_frame_elapsed_ticks,
            state->major_frame_count,
            *out_next_partition_id,
            *out_switched;
    ensures \result == JANA_OK;
    ensures jana_valid_state(state);
    ensures state->current_window_idx ==
      (\old(state->current_window_idx) + 1) % \old(state->config.num_windows);
    ensures (\old(state->current_window_idx) + 1 < \old(state->config.num_windows)) ==>
      (state->major_frame_elapsed_ticks == \old(state->major_frame_elapsed_ticks) + 1) &&
      (state->major_frame_count == \old(state->major_frame_count));
    ensures (\old(state->current_window_idx) + 1 == \old(state->config.num_windows)) ==>
      (state->major_frame_elapsed_ticks == 0) &&
      ((\old(state->major_frame_count) < UINT64_MAX) ==>
        (state->major_frame_count == \old(state->major_frame_count) + 1)) &&
      ((\old(state->major_frame_count) == UINT64_MAX) ==>
        (state->major_frame_count == UINT64_MAX));
    ensures *out_switched == \true;
    ensures *out_next_partition_id == state->active_partition_id;
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_sched_tick(jana_sched_state_t *state,
                                uint32_t *out_next_partition_id,
                                bool *out_switched);

/*@
  requires (state == \null) || \valid_read(state);
  requires (out_partition_id == \null) || \valid(out_partition_id);
  requires (state != \null) && (out_partition_id != \null) ==>
    \separated(state, out_partition_id);
  behavior null_args:
    assumes (state == \null) || (out_partition_id == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior not_init:
    assumes (state != \null) && (out_partition_id != \null);
    assumes !jana_valid_state(state);
    assigns \nothing;
    ensures \result == JANA_ERR_NOT_INITIALIZED;
  behavior valid:
    assumes (state != \null) && (out_partition_id != \null);
    assumes jana_valid_state(state);
    assigns *out_partition_id;
    ensures \result == JANA_OK;
    ensures *out_partition_id == state->active_partition_id;
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_sched_get_active_partition(const jana_sched_state_t *state,
                                                uint32_t *out_partition_id);

#endif /* JANA_TSP_SCHED_H */
