/**
 * @file jana_time.h
 * @brief Contratos ACSL para relógio monotônico POSIX (timespec normalizado).
 * @req HLR-POSIX-001, HLR-POSIX-002, HLR-SAFE-002
 * @llr LLR-POSIX-001, LLR-POSIX-002
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_POSIX_TIME_INTERNAL_H
#define JANA_POSIX_TIME_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "jana/posix/jana_errno.h"

#define JANA_CLOCK_REALTIME  0
#define JANA_CLOCK_MONOTONIC 1
#define JANA_NSEC_PER_SEC    1000000000LL
#define JANA_DEFAULT_TICK_NS 1000000LL

typedef struct {
    int64_t tv_sec;
    int64_t tv_nsec;
} jana_timespec_t;

typedef struct {
    int64_t mono_sec;
    int64_t mono_nsec;
    int64_t tick_period_ns;
    bool initialized;
} jana_posix_clock_t;

/*@
  predicate jana_valid_timespec(jana_timespec_t ts) =
    (ts.tv_sec >= 0) && (0 <= ts.tv_nsec < JANA_NSEC_PER_SEC);

  predicate jana_valid_clock{L}(jana_posix_clock_t *clk) =
    \valid_read(clk) &&
    (clk->initialized == \true) &&
    (1 <= clk->tick_period_ns < JANA_NSEC_PER_SEC) &&
    (clk->mono_sec >= 0) &&
    (0 <= clk->mono_nsec < JANA_NSEC_PER_SEC);
*/

/*@
  requires (clk == \null) || \valid(clk);
  behavior null_clk:
    assumes clk == \null;
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior bad_period:
    assumes (clk != \null) && ((tick_period_ns < 1) || (tick_period_ns >= JANA_NSEC_PER_SEC));
    assigns clk->initialized;
    ensures clk->initialized == \false;
    ensures \result == -JANA_EINVAL;
  behavior valid_init:
    assumes (clk != \null) && (1 <= tick_period_ns < JANA_NSEC_PER_SEC);
    assigns *clk;
    ensures \result == JANA_POSIX_OK;
    ensures jana_valid_clock(clk);
    ensures clk->mono_sec == 0;
    ensures clk->mono_nsec == 0;
    ensures clk->tick_period_ns == tick_period_ns;
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_posix_clock_init(jana_posix_clock_t *clk, int64_t tick_period_ns);

/*@
  requires (clk == \null) || \valid(clk);
  behavior null_clk:
    assumes clk == \null;
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior not_init:
    assumes (clk != \null) && !jana_valid_clock(clk);
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior advance_ok:
    assumes (clk != \null) && jana_valid_clock(clk);
    assigns clk->mono_sec, clk->mono_nsec;
    ensures \result == JANA_POSIX_OK;
    ensures jana_valid_clock(clk);
    ensures clk->tick_period_ns == \old(clk->tick_period_ns);
    ensures (\old(clk->mono_nsec) + \old(clk->tick_period_ns) < JANA_NSEC_PER_SEC) ==>
      (clk->mono_sec == \old(clk->mono_sec)) &&
      (clk->mono_nsec == \old(clk->mono_nsec) + \old(clk->tick_period_ns));
    ensures (\old(clk->mono_nsec) + \old(clk->tick_period_ns) >= JANA_NSEC_PER_SEC) &&
            (\old(clk->mono_sec) < INT64_MAX) ==>
      (clk->mono_sec == \old(clk->mono_sec) + 1) &&
      (clk->mono_nsec == \old(clk->mono_nsec) + \old(clk->tick_period_ns) - JANA_NSEC_PER_SEC);
    ensures (\old(clk->mono_nsec) + \old(clk->tick_period_ns) >= JANA_NSEC_PER_SEC) &&
            (\old(clk->mono_sec) == INT64_MAX) ==>
      (clk->mono_sec == INT64_MAX) &&
      (clk->mono_nsec == JANA_NSEC_PER_SEC - 1);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_posix_clock_advance_tick(jana_posix_clock_t *clk);

/*@
  requires (clk == \null) || \valid_read(clk);
  requires (tp == \null) || \valid(tp);
  requires (clk != \null) && (tp != \null) ==> \separated(clk, tp);
  behavior bad_args:
    assumes (clk == \null) || (tp == \null) || (clock_id != JANA_CLOCK_MONOTONIC) || !jana_valid_clock(clk);
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior ok_get:
    assumes (clk != \null) && (tp != \null) && (clock_id == JANA_CLOCK_MONOTONIC) && jana_valid_clock(clk);
    assigns *tp;
    ensures \result == JANA_POSIX_OK;
    ensures jana_valid_timespec(*tp);
    ensures tp->tv_sec == clk->mono_sec;
    ensures tp->tv_nsec == clk->mono_nsec;
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_posix_clock_gettime(const jana_posix_clock_t *clk,
                                  int32_t clock_id,
                                  jana_timespec_t *tp);

/*@
  requires (clk == \null) || \valid_read(clk);
  requires (res == \null) || \valid(res);
  requires (clk != \null) && (res != \null) ==> \separated(clk, res);
  behavior bad_args:
    assumes (clk == \null) || (clock_id != JANA_CLOCK_MONOTONIC) || !jana_valid_clock(clk);
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior ok_null_res:
    assumes (clk != \null) && (clock_id == JANA_CLOCK_MONOTONIC) && jana_valid_clock(clk) && (res == \null);
    assigns \nothing;
    ensures \result == JANA_POSIX_OK;
  behavior ok_with_res:
    assumes (clk != \null) && (clock_id == JANA_CLOCK_MONOTONIC) && jana_valid_clock(clk) && (res != \null);
    assigns *res;
    ensures \result == JANA_POSIX_OK;
    ensures jana_valid_timespec(*res);
    ensures res->tv_sec == 0;
    ensures res->tv_nsec == clk->tick_period_ns;
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_posix_clock_getres(const jana_posix_clock_t *clk,
                                 int32_t clock_id,
                                 jana_timespec_t *res);

#endif /* JANA_POSIX_TIME_INTERNAL_H */
