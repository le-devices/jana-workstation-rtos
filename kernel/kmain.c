/**
 * @file kmain.c
 * @brief Ponto de entrada C do kernel JANA RTOS POSIX Multicore (Milestone 1).
 * @req HLR-SYS-001, HLR-POSIX-001, HLR-POSIX-002, HLR-POSIX-003, HLR-TSP-TIME-006, HLR-MC-002, HLR-MC-003
 * @llr LLR-SCHED-006
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>

#include "jana/mc_sched.h"
#include "jana/vuart.h"
#include "io.h"

#define JANA_SELFTEST_CORES    2U
#define JANA_SELFTEST_TICKS    12U
#define JANA_EXPECTED_FRAMES   2ULL
#define JANA_EXPECTED_MONO_NS  12000000LL

void jana_kmain(void);

static const jana_mc_schedule_config_t g_mc_cfg = {
    .num_cores = JANA_SELFTEST_CORES,
    .num_global_partitions = 3U,
    .major_frame_ticks = 6U,
    .partition_owner_core = { 0U, 1U, 0U },
    .core_configs = {
        {
            .num_partitions = 3U,
            .num_windows = 2U,
            .major_frame_ticks = 6U,
            .windows = {
                { .partition_id = 0U, .duration_ticks = 4U },
                { .partition_id = 2U, .duration_ticks = 2U }
            }
        },
        {
            .num_partitions = 3U,
            .num_windows = 1U,
            .major_frame_ticks = 6U,
            .windows = {
                { .partition_id = 1U, .duration_ticks = 6U }
            }
        }
    }
};

static jana_mc_sched_state_t g_mc_sched;

static void jana_kprint(const char *msg)
{
    size_t len = 0U;

    if (msg == NULL) {
        return;
    }

    while ((msg[len] != '\0') && (len < (size_t)JANA_POSIX_WRITE_MAX)) {
        len += 1U;
    }

    (void)write(STDOUT_FILENO, msg, len);
}

static bool jana_run_selftest(void)
{
    struct timespec res = { .tv_sec = 0, .tv_nsec = 0 };
    struct timespec now = { .tv_sec = 0, .tv_nsec = 0 };
    int prio_min = 0;
    int prio_max = 0;
    int64_t online_cores = 0LL;
    uint32_t tick = 0U;

    if (jana_posix_set_core_count(JANA_SELFTEST_CORES) != 0) {
        return false;
    }

    online_cores = sysconf(_SC_NPROCESSORS_ONLN);
    if (online_cores != (int64_t)JANA_SELFTEST_CORES) {
        return false;
    }

    if (jana_posix_system_clock_init(JANA_DEFAULT_TICK_NS) != 0) {
        return false;
    }

    if (clock_getres(CLOCK_MONOTONIC, &res) != 0) {
        return false;
    }

    prio_min = sched_get_priority_min(SCHED_FIFO);
    prio_max = sched_get_priority_max(SCHED_FIFO);
    if ((prio_min != JANA_SCHED_PRIO_MIN) || (prio_max != JANA_SCHED_PRIO_MAX)) {
        return false;
    }

    jana_kprint("[JANA] POSIX cores=");
    (void)jana_vuart_put_u32((uint32_t)online_cores);
    jana_kprint(" SCHED_FIFO prio=");
    (void)jana_vuart_put_u32((uint32_t)prio_min);
    jana_kprint("..");
    (void)jana_vuart_put_u32((uint32_t)prio_max);
    jana_kprint(" tick_res_ns=");
    (void)jana_vuart_put_u32((uint32_t)res.tv_nsec);
    jana_kprint("\n");

    if (jana_mc_sched_init(&g_mc_sched, &g_mc_cfg) != JANA_OK) {
        return false;
    }

    for (tick = 0U; tick < JANA_SELFTEST_TICKS; tick++) {
        uint32_t part_c0 = 0U;
        uint32_t part_c1 = 0U;
        bool sw_c0 = false;
        bool sw_c1 = false;

        if (jana_mc_sched_tick_core(&g_mc_sched, 0U, &part_c0, &sw_c0) != JANA_OK) {
            return false;
        }
        if (jana_mc_sched_tick_core(&g_mc_sched, 1U, &part_c1, &sw_c1) != JANA_OK) {
            return false;
        }
        if (part_c0 == part_c1) {
            return false;
        }
        if (jana_posix_system_clock_tick() != 0) {
            return false;
        }

        jana_kprint("[JANA] tick=");
        (void)jana_vuart_put_u32(tick + 1U);
        jana_kprint(" c0_part=");
        (void)jana_vuart_put_u32(part_c0);
        jana_kprint(" c1_part=");
        (void)jana_vuart_put_u32(part_c1);
        jana_kprint("\n");
    }

    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return false;
    }

    if ((g_mc_sched.core_states[0].major_frame_count != JANA_EXPECTED_FRAMES) ||
        (g_mc_sched.core_states[1].major_frame_count != JANA_EXPECTED_FRAMES) ||
        (now.tv_sec != 0) ||
        (now.tv_nsec != JANA_EXPECTED_MONO_NS)) {
        return false;
    }

    return true;
}

void jana_kmain(void)
{
    bool ok = false;

    (void)jana_vuart_init();
    jana_kprint("\n=== JANA RTOS POSIX Multicore (x86_64 Long Mode / CAST-32A M1) ===\n");

    ok = jana_run_selftest();
    if (ok) {
        jana_kprint("[JANA] SELFTEST PASS\n");
    } else {
        jana_kprint("[JANA] SELFTEST FAIL\n");
    }

#ifdef JANA_QEMU_TEST_EXIT
    jana_outb(0x00F4U, (uint8_t)(ok ? 0x00U : 0x01U));
#endif
}
