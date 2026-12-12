/**
 * @file kmain.c
 * @brief Ponto de entrada C do kernel JANA RTOS Workstation POSIX Multicore (Milestone 2).
 * @req HLR-SYS-001, HLR-SYS-006, HLR-TSP-SPACE-003, HLR-TSP-SPACE-004, HLR-TSP-SPACE-006, HLR-POSIX-001, HLR-POSIX-002, HLR-POSIX-003, HLR-POSIX-004, HLR-TSP-TIME-006, HLR-MC-002, HLR-MC-003, HLR-MC-004, HLR-MC-005, HLR-SHELL-001, HLR-SHELL-004
 * @llr LLR-SCHED-006
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <time.h>
#include <unistd.h>

#include "cpu.h"
#include "io.h"
#include "jana/mc_sched.h"
#include "jana/shell.h"
#include "jana/space_part.h"
#include "jana/spsc_ring.h"
#include "jana/vuart.h"
#include "smp.h"

#define JANA_SELFTEST_CORES   2U
#define JANA_SELFTEST_TICKS   12U
#define JANA_EXPECTED_FRAMES  2ULL
#define JANA_EXPECTED_MONO_NS 12000000LL
#define JANA_SHELL_CMD_COUNT  5U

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

static const jana_space_config_t g_space_cfg = {
    .num_partitions = 3U,
    .num_caps = 2U,
    .partitions = {
        {
            .code_region = { .base_addr = 0x01000000ULL, .size_bytes = 0x00010000ULL },
            .data_region = { .base_addr = 0x01010000ULL, .size_bytes = 0x00010000ULL },
            .stack_region = { .base_addr = 0x01020000ULL, .size_bytes = 0x00010000ULL },
            .pml4_phys_addr = 0x01030000ULL,
            .partition_id = 0U,
            .ring = JANA_RING3_USER
        },
        {
            .code_region = { .base_addr = 0x02000000ULL, .size_bytes = 0x00010000ULL },
            .data_region = { .base_addr = 0x02010000ULL, .size_bytes = 0x00010000ULL },
            .stack_region = { .base_addr = 0x02020000ULL, .size_bytes = 0x00010000ULL },
            .pml4_phys_addr = 0x02030000ULL,
            .partition_id = 1U,
            .ring = JANA_RING3_USER
        },
        {
            .code_region = { .base_addr = 0x03000000ULL, .size_bytes = 0x00010000ULL },
            .data_region = { .base_addr = 0x03010000ULL, .size_bytes = 0x00010000ULL },
            .stack_region = { .base_addr = 0x03020000ULL, .size_bytes = 0x00010000ULL },
            .pml4_phys_addr = 0x03030000ULL,
            .partition_id = 2U,
            .ring = JANA_RING3_USER
        }
    },
    .caps = {
        {
            .channel_id = 0U,
            .sender_partition_id = 0U,
            .receiver_partition_id = 1U,
            .rights = JANA_CAP_READ | JANA_CAP_WRITE
        },
        {
            .channel_id = 1U,
            .sender_partition_id = 2U,
            .receiver_partition_id = 0U,
            .rights = JANA_CAP_TELEMETRY_RO
        }
    }
};

static jana_mc_sched_state_t g_mc_sched;
static jana_space_state_t g_space_state;
static jana_spsc_ring_t g_spsc_ring;
static jana_cpu_protections_t g_protections;
static jana_shell_parsed_t g_shell_parsed;
static jana_shell_telemetry_t g_shell_telem;
static char g_shell_out[JANA_SHELL_OUT_MAX];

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

static size_t jana_kstrlen(const char *str)
{
    size_t len = 0U;

    if (str == NULL) {
        return 0U;
    }

    while ((str[len] != '\0') && (len < (size_t)JANA_SHELL_LINE_MAX)) {
        len += 1U;
    }

    return len;
}

static bool jana_test_hw_and_smp(void)
{
    uint64_t bsp_cr3 = 0ULL;
    uint32_t icr_hi = 0U;
    uint32_t icr_lo = 0U;

    jana_arch_enable_protections(&g_protections);
    if (!g_protections.wp_enabled ||
        !g_protections.nxe_enabled ||
        !g_protections.smep_enabled ||
        !g_protections.smap_enabled) {
        return false;
    }

    bsp_cr3 = jana_cpu_read_cr3();
    if (jana_smp_init_cores(JANA_SELFTEST_CORES, bsp_cr3) != JANA_OK) {
        return false;
    }
    if (!jana_smp_verify_alignment(JANA_SELFTEST_CORES)) {
        return false;
    }
    if ((jana_lapic_build_init_icr(1U, &icr_hi, &icr_lo) != JANA_OK) ||
        (jana_lapic_build_sipi_icr(1U, 0x08U, &icr_hi, &icr_lo) != JANA_OK) ||
        (jana_lapic_build_ipi_icr(1U, 0x30U, &icr_hi, &icr_lo) != JANA_OK)) {
        return false;
    }
    if (jana_smp_get_core_hw(0U) == NULL) {
        return false;
    }

    jana_kprint("[JANA] HW WP=1 NXE=1 SMEP=1 SMAP=1 SMP=64B_ALIGNED\n");
    return true;
}

static bool jana_test_space_and_spsc(void)
{
    uint64_t pte_rx = 0ULL;
    uint64_t pte_rw_nx = 0ULL;
    uint64_t pte_bad = 0ULL;
    uint64_t next_cr3 = 0ULL;
    bool scrub = false;
    bool cap_allowed = false;
    jana_ipc_msg_t tx_msg = {
        .src_core = 0U,
        .dst_core = 1U,
        .src_partition = 0U,
        .dst_partition = 1U,
        .tag = 0xAAU,
        .payload = 0x1234U
    };
    jana_ipc_msg_t rx_msg = { 0 };
    uint32_t ring_count = 0U;

    if (jana_space_make_pte(0x01000000ULL, false, true, true, &pte_rx) != JANA_OK) {
        return false;
    }
    if (jana_space_make_pte(0x01010000ULL, true, false, true, &pte_rw_nx) != JANA_OK) {
        return false;
    }
    if (jana_space_make_pte(0x01020000ULL, true, true, true, &pte_bad) != JANA_ERR_INVALID_ARG) {
        return false;
    }
    if (((pte_rx & JANA_PTE_NX) != 0ULL) || ((pte_rw_nx & JANA_PTE_NX) == 0ULL)) {
        return false;
    }

    if (jana_space_init(&g_space_state, &g_space_cfg) != JANA_OK) {
        return false;
    }
    if (jana_space_switch_partition(&g_space_state, 1U, &next_cr3, &scrub) != JANA_OK) {
        return false;
    }
    if (!scrub || (next_cr3 != g_space_cfg.partitions[1].pml4_phys_addr)) {
        return false;
    }
    jana_arch_scrub_and_flush_tlb(jana_cpu_read_cr3(), scrub);

    if (jana_space_check_ipc_cap(&g_space_state, 0U, 1U, JANA_CAP_WRITE, &cap_allowed) != JANA_OK) {
        return false;
    }
    if (!cap_allowed) {
        return false;
    }
    if (jana_space_check_ipc_cap(&g_space_state, 1U, 0U, JANA_CAP_WRITE, &cap_allowed) != JANA_OK) {
        return false;
    }
    if (cap_allowed) {
        return false;
    }

    if (jana_spsc_init(&g_spsc_ring, 0U, 1U) != JANA_OK) {
        return false;
    }
    if (jana_spsc_enqueue(&g_spsc_ring, &tx_msg) != JANA_OK) {
        return false;
    }
    if ((jana_spsc_count(&g_spsc_ring, &ring_count) != JANA_OK) || (ring_count != 1U)) {
        return false;
    }
    if (jana_spsc_dequeue(&g_spsc_ring, &rx_msg) != JANA_OK) {
        return false;
    }
    if ((rx_msg.tag != tx_msg.tag) || (rx_msg.payload != tx_msg.payload)) {
        return false;
    }
    if (jana_spsc_dequeue(&g_spsc_ring, &rx_msg) != JANA_ERR_EMPTY) {
        return false;
    }

    return true;
}

static bool jana_test_posix_threads_and_sync(void)
{
    pthread_attr_t attr_lo;
    pthread_attr_t attr_hi;
    struct sched_param sp = { .sched_priority = 0 };
    pthread_t tid_lo = 0U;
    pthread_t tid_hi = 0U;
    pthread_t tid_next = 0U;
    pthread_mutexattr_t mattr;
    pthread_mutex_t mtx = 0U;
    sem_t sem = 0U;
    uint32_t eff_prio = 0U;
    struct timespec sleep_req = { .tv_sec = 0, .tv_nsec = 500000LL };
    struct timespec sleep_rem = { .tv_sec = 0, .tv_nsec = 0 };

    if (jana_posix_pthread_reset(0U) != 0) {
        return false;
    }

    if ((pthread_attr_init(&attr_lo) != 0) || (pthread_attr_init(&attr_hi) != 0)) {
        return false;
    }
    sp.sched_priority = 4;
    if (pthread_attr_setschedparam(&attr_lo, &sp) != 0) {
        return false;
    }
    sp.sched_priority = 12;
    if (pthread_attr_setschedparam(&attr_hi, &sp) != 0) {
        return false;
    }

    if ((pthread_create(&tid_lo, &attr_lo, NULL, NULL) != 0) ||
        (pthread_create(&tid_hi, &attr_hi, NULL, NULL) != 0)) {
        return false;
    }

    if ((jana_posix_pthread_select_next(&tid_next) != 0) || (tid_next != tid_hi)) {
        return false;
    }

    if ((pthread_mutexattr_init(&mattr) != 0) ||
        (pthread_mutexattr_setprotocol(&mattr, (int)PTHREAD_PRIO_PROTECT) != 0) ||
        (pthread_mutexattr_setprioceiling(&mattr, 24) != 0) ||
        (pthread_mutex_init(&mtx, &mattr) != 0)) {
        return false;
    }

    if ((jana_posix_pthread_set_current(tid_lo) != 0) || (pthread_mutex_lock(&mtx) != 0)) {
        return false;
    }
    if ((jana_posix_pthread_get_effective_prio(tid_lo, &eff_prio) != 0) || (eff_prio != 24U)) {
        return false;
    }
    if ((jana_posix_pthread_select_next(&tid_next) != 0) || (tid_next != tid_lo)) {
        return false;
    }
    if (pthread_mutex_unlock(&mtx) != 0) {
        return false;
    }
    if ((jana_posix_pthread_get_effective_prio(tid_lo, &eff_prio) != 0) || (eff_prio != 4U)) {
        return false;
    }

    if ((sem_init(&sem, 0, 1U) != 0) ||
        (sem_post(&sem) != 0) ||
        (sem_trywait(&sem) != 0) ||
        (sem_trywait(&sem) != 0)) {
        return false;
    }

    if (clock_nanosleep(CLOCK_MONOTONIC, 0, &sleep_req, &sleep_rem) != 0) {
        return false;
    }
    if (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &sleep_rem, NULL) != 0) {
        return false;
    }

    return true;
}

static bool jana_test_ring3_shell(const struct timespec *now)
{
    static const char *const cmds[JANA_SHELL_CMD_COUNT] = {
        "help",
        "status",
        "cores",
        "clock",
        "sched"
    };
    uint32_t i = 0U;

    g_shell_telem.num_cores = g_mc_sched.num_cores;
    g_shell_telem.num_partitions = g_mc_sched.num_global_partitions;
    g_shell_telem.major_frame_ticks = g_mc_sched.major_frame_ticks;
    g_shell_telem.core_active_partition[0] = g_mc_sched.core_states[0].active_partition_id;
    g_shell_telem.core_active_partition[1] = g_mc_sched.core_states[1].active_partition_id;
    g_shell_telem.core_major_frames[0] = g_mc_sched.core_states[0].major_frame_count;
    g_shell_telem.core_major_frames[1] = g_mc_sched.core_states[1].major_frame_count;
    g_shell_telem.mono_sec = (int64_t)now->tv_sec;
    g_shell_telem.mono_nsec = now->tv_nsec;
    g_shell_telem.space_isolation_active = g_space_state.initialized;
    g_shell_telem.nxe_enabled = g_protections.nxe_enabled;
    g_shell_telem.smep_enabled = g_protections.smep_enabled;
    g_shell_telem.smap_enabled = g_protections.smap_enabled;

    for (i = 0U; i < JANA_SHELL_CMD_COUNT; i++) {
        size_t cmd_len = jana_kstrlen(cmds[i]);
        size_t out_len = 0U;
        if (jana_shell_parse_line(cmds[i], cmd_len, &g_shell_parsed) != JANA_OK) {
            return false;
        }
        if (jana_shell_execute(&g_shell_parsed, &g_shell_telem,
                               g_shell_out, JANA_SHELL_OUT_MAX, &out_len) != JANA_OK) {
            return false;
        }
        if (out_len == 0U) {
            return false;
        }
        jana_kprint("[SHELL] ");
        jana_kprint(g_shell_out);
    }

    return true;
}

static bool jana_run_selftest(void)
{
    struct timespec res = { .tv_sec = 0, .tv_nsec = 0 };
    struct timespec now = { .tv_sec = 0, .tv_nsec = 0 };
    int prio_min = 0;
    int prio_max = 0;
    int64_t online_cores = 0LL;
    uint32_t tick = 0U;

    if (!jana_test_hw_and_smp()) {
        return false;
    }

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

    if (!jana_test_space_and_spsc()) {
        return false;
    }
    if (!jana_test_posix_threads_and_sync()) {
        return false;
    }
    if (!jana_test_ring3_shell(&now)) {
        return false;
    }

    return true;
}

void jana_kmain(void)
{
    bool ok = false;

    (void)jana_vuart_init();
    jana_kprint("\n=== JANA RTOS Workstation (x86_64 Long Mode / CAST-32A M2) ===\n");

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
