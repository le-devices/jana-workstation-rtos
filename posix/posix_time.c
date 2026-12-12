/**
 * @file posix_time.c
 * @brief Implementação formalmente verificável de relógio monotônico e prioridades POSIX.
 * @req HLR-POSIX-001, HLR-POSIX-002, HLR-MC-003, HLR-SAFE-001, HLR-SAFE-002, HLR-SAFE-003
 * @llr LLR-POSIX-001, LLR-POSIX-002, LLR-POSIX-003, LLR-MC-004
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana/posix/jana_sched.h"
#include "jana/posix/jana_time.h"
#include "jana/posix/jana_unistd.h"

/*@
  requires \valid_read(clk);
  assigns \nothing;
  ensures \result <==> jana_valid_clock(clk);
*/
static bool jana_posix_is_clock_valid(const jana_posix_clock_t *clk)
{
    if (!clk->initialized) {
        return false;
    }

    if ((clk->tick_period_ns < 1LL) || (clk->tick_period_ns >= JANA_NSEC_PER_SEC)) {
        return false;
    }

    if (clk->mono_sec < 0LL) {
        return false;
    }

    if ((clk->mono_nsec < 0LL) || (clk->mono_nsec >= JANA_NSEC_PER_SEC)) {
        return false;
    }

    return true;
}

int32_t jana_posix_clock_init(jana_posix_clock_t *clk, int64_t tick_period_ns)
{
    if (clk == NULL) {
        return -JANA_EINVAL;
    }

    if ((tick_period_ns < 1LL) || (tick_period_ns >= JANA_NSEC_PER_SEC)) {
        clk->initialized = false;
        return -JANA_EINVAL;
    }

    clk->mono_sec = 0LL;
    clk->mono_nsec = 0LL;
    clk->tick_period_ns = tick_period_ns;
    clk->initialized = true;

    return JANA_POSIX_OK;
}

int32_t jana_posix_clock_advance_tick(jana_posix_clock_t *clk)
{
    int64_t next_nsec = 0LL;

    if (clk == NULL) {
        return -JANA_EINVAL;
    }

    if (!jana_posix_is_clock_valid(clk)) {
        return -JANA_EINVAL;
    }

    next_nsec = clk->mono_nsec + clk->tick_period_ns;
    if (next_nsec >= JANA_NSEC_PER_SEC) {
        if (clk->mono_sec < INT64_MAX) {
            clk->mono_sec += 1LL;
            clk->mono_nsec = next_nsec - JANA_NSEC_PER_SEC;
        } else {
            clk->mono_nsec = JANA_NSEC_PER_SEC - 1LL;
        }
    } else {
        clk->mono_nsec = next_nsec;
    }

    return JANA_POSIX_OK;
}

int32_t jana_posix_clock_gettime(const jana_posix_clock_t *clk,
                                  int32_t clock_id,
                                  jana_timespec_t *tp)
{
    if ((clk == NULL) || (tp == NULL)) {
        return -JANA_EINVAL;
    }

    if (clock_id != JANA_CLOCK_MONOTONIC) {
        return -JANA_EINVAL;
    }

    if (!jana_posix_is_clock_valid(clk)) {
        return -JANA_EINVAL;
    }

    tp->tv_sec = clk->mono_sec;
    tp->tv_nsec = clk->mono_nsec;

    return JANA_POSIX_OK;
}

int32_t jana_posix_clock_getres(const jana_posix_clock_t *clk,
                                 int32_t clock_id,
                                 jana_timespec_t *res)
{
    if (clk == NULL) {
        return -JANA_EINVAL;
    }

    if (clock_id != JANA_CLOCK_MONOTONIC) {
        return -JANA_EINVAL;
    }

    if (!jana_posix_is_clock_valid(clk)) {
        return -JANA_EINVAL;
    }

    if (res != NULL) {
        res->tv_sec = 0LL;
        res->tv_nsec = clk->tick_period_ns;
    }

    return JANA_POSIX_OK;
}

int32_t jana_posix_sched_get_priority_min(int32_t policy)
{
    if ((policy != JANA_SCHED_FIFO) && (policy != JANA_SCHED_RR)) {
        return -JANA_EINVAL;
    }

    return JANA_SCHED_PRIO_MIN;
}

int32_t jana_posix_sched_get_priority_max(int32_t policy)
{
    if ((policy != JANA_SCHED_FIFO) && (policy != JANA_SCHED_RR)) {
        return -JANA_EINVAL;
    }

    return JANA_SCHED_PRIO_MAX;
}

int64_t jana_posix_sysconf(int32_t name, uint32_t configured_cores)
{
    if ((name != JANA_SC_NPROCESSORS_CONF) && (name != JANA_SC_NPROCESSORS_ONLN)) {
        return -(int64_t)JANA_EINVAL;
    }

    if ((configured_cores == 0U) || (configured_cores > JANA_MAX_CORES)) {
        return -(int64_t)JANA_EINVAL;
    }

    return (int64_t)configured_cores;
}
