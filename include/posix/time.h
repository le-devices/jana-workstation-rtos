/**
 * @file time.h
 * @brief Header POSIX padrão (freestanding) para relógios monotônicos.
 * @req HLR-POSIX-001, HLR-POSIX-002
 * @llr LLR-POSIX-001, LLR-POSIX-002
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_STD_POSIX_TIME_H
#define JANA_STD_POSIX_TIME_H

#include <stdint.h>

#include "jana/posix/jana_time.h"

typedef int32_t clockid_t;
typedef int64_t time_t;

struct timespec {
    time_t tv_sec;
    int64_t tv_nsec;
};

#define CLOCK_REALTIME  JANA_CLOCK_REALTIME
#define CLOCK_MONOTONIC JANA_CLOCK_MONOTONIC
#define TIMER_ABSTIME   1

int clock_gettime(clockid_t clk_id, struct timespec *tp);
int clock_getres(clockid_t clk_id, struct timespec *res);
int clock_nanosleep(clockid_t clk_id,
                    int flags,
                    const struct timespec *request,
                    struct timespec *remain);

int jana_posix_system_clock_init(int64_t tick_period_ns);
int jana_posix_system_clock_tick(void);

#endif /* JANA_STD_POSIX_TIME_H */
