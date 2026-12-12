/**
 * @file posix_api.c
 * @brief Entry points padrão POSIX.1-2017 (freestanding) delegando ao núcleo verificado.
 * @req HLR-POSIX-001, HLR-POSIX-002, HLR-POSIX-003, HLR-MC-003, HLR-SAFE-001
 * @llr LLR-POSIX-002, LLR-POSIX-003, LLR-POSIX-004, LLR-MC-004
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>

int32_t jana_errno_storage = 0;
static uint32_t jana_configured_cores = 2U;

static jana_posix_clock_t jana_sys_clock = {
    .mono_sec = 0LL,
    .mono_nsec = 0LL,
    .tick_period_ns = JANA_DEFAULT_TICK_NS,
    .initialized = false
};

int jana_posix_system_clock_init(int64_t tick_period_ns)
{
    int32_t rc = jana_posix_clock_init(&jana_sys_clock, tick_period_ns);
    if (rc != JANA_POSIX_OK) {
        errno = -rc;
        return -1;
    }
    return 0;
}

int jana_posix_system_clock_tick(void)
{
    int32_t rc = jana_posix_clock_advance_tick(&jana_sys_clock);
    if (rc != JANA_POSIX_OK) {
        errno = -rc;
        return -1;
    }
    return 0;
}

int clock_gettime(clockid_t clk_id, struct timespec *tp)
{
    jana_timespec_t internal_ts = { .tv_sec = 0LL, .tv_nsec = 0LL };
    int32_t rc = 0;

    if (tp == NULL) {
        errno = EINVAL;
        return -1;
    }

    rc = jana_posix_clock_gettime(&jana_sys_clock, (int32_t)clk_id, &internal_ts);
    if (rc != JANA_POSIX_OK) {
        errno = -rc;
        return -1;
    }

    tp->tv_sec = (time_t)internal_ts.tv_sec;
    tp->tv_nsec = internal_ts.tv_nsec;
    return 0;
}

int clock_getres(clockid_t clk_id, struct timespec *res)
{
    jana_timespec_t internal_res = { .tv_sec = 0LL, .tv_nsec = 0LL };
    int32_t rc = 0;

    if (res == NULL) {
        rc = jana_posix_clock_getres(&jana_sys_clock, (int32_t)clk_id, NULL);
        if (rc != JANA_POSIX_OK) {
            errno = -rc;
            return -1;
        }
        return 0;
    }

    rc = jana_posix_clock_getres(&jana_sys_clock, (int32_t)clk_id, &internal_res);
    if (rc != JANA_POSIX_OK) {
        errno = -rc;
        return -1;
    }

    res->tv_sec = (time_t)internal_res.tv_sec;
    res->tv_nsec = internal_res.tv_nsec;
    return 0;
}

int sched_get_priority_min(int policy)
{
    int32_t rc = jana_posix_sched_get_priority_min((int32_t)policy);
    if (rc < 0) {
        errno = -rc;
        return -1;
    }
    return (int)rc;
}

int sched_get_priority_max(int policy)
{
    int32_t rc = jana_posix_sched_get_priority_max((int32_t)policy);
    if (rc < 0) {
        errno = -rc;
        return -1;
    }
    return (int)rc;
}

ssize_t write(int fd, const void *buf, size_t count)
{
    int64_t rc = jana_posix_write((int32_t)fd, buf, count);
    if (rc < 0LL) {
        errno = (int32_t)(-rc);
        return -1;
    }
    return (ssize_t)rc;
}

int jana_posix_set_core_count(uint32_t configured_cores)
{
    if ((configured_cores == 0U) || (configured_cores > JANA_MAX_CORES)) {
        errno = EINVAL;
        return -1;
    }
    jana_configured_cores = configured_cores;
    return 0;
}

int64_t sysconf(int name)
{
    int64_t rc = jana_posix_sysconf((int32_t)name, jana_configured_cores);
    if (rc < 0LL) {
        errno = (int32_t)(-rc);
        return -1LL;
    }
    return rc;
}
