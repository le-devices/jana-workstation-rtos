/**
 * @file test_tsp_sched.c
 * @brief Suite de testes unitários no host para todos os 15 módulos C verificados (M1..M5) + MC/DC.
 * @req HLR-TSP-TIME-001, HLR-TSP-TIME-003, HLR-TSP-TIME-005, HLR-TSP-TIME-006, HLR-TSP-SPACE-003, HLR-TSP-SPACE-004, HLR-TSP-SPACE-006, HLR-POSIX-002, HLR-POSIX-004, HLR-POSIX-005, HLR-MC-001, HLR-MC-002, HLR-MC-003, HLR-MC-005, HLR-IPC-003, HLR-IPC-004, HLR-SHELL-001, HLR-SHELL-002, HLR-SHELL-003, HLR-SHELL-004, HLR-SHELL-005, HLR-IO-001, HLR-IO-002, HLR-IO-003, HLR-SYS-007, HLR-SAFE-005, HLR-PWR-001, HLR-PWR-002, HLR-PWR-003
 * @llr LLR-SCHED-001, LLR-SCHED-002, LLR-SCHED-003, LLR-SCHED-004, LLR-SCHED-005, LLR-POSIX-001, LLR-POSIX-002, LLR-POSIX-003, LLR-MC-001, LLR-MC-002, LLR-MC-003, LLR-MC-004, LLR-SPACE-001, LLR-SPACE-002, LLR-SPACE-003, LLR-SPACE-004, LLR-SPSC-001, LLR-SPSC-002, LLR-PTHREAD-001, LLR-PTHREAD-002, LLR-PTHREAD-003, LLR-SHELL-001, LLR-SHELL-002, LLR-SHELL-003, LLR-SHELL-004, LLR-SHELL-005, LLR-IVSHMEM-003, LLR-IVSHMEM-004, LLR-IPC-001, LLR-IPC-002, LLR-IPC-003, LLR-SLOT-001, LLR-SLOT-002, LLR-SLOT-003, LLR-SLOT-004, LLR-HM-001, LLR-HM-002, LLR-HM-003, LLR-HM-004, LLR-PWR-001, LLR-PWR-002, LLR-PWR-003, LLR-ETH-001, LLR-ETH-002, LLR-ETH-003, LLR-VTDIO-001, LLR-VTDIO-002, LLR-NVME-001, LLR-NVME-002, LLR-NVME-003
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "jana/hm.h"
#include "jana/ivshmem_ipc.h"
#include "jana/mc_sched.h"
#include "jana/net_eth.h"
#include "jana/nvme_raw.h"
#include "jana/posix/jana_ipc.h"
#include "jana/posix/jana_pthread.h"
#include "jana/posix/jana_sched.h"
#include "jana/posix/jana_time.h"
#include "jana/posix/jana_unistd.h"
#include "jana/power_mgr.h"
#include "jana/shell.h"
#include "jana/slot_loader.h"
#include "jana/space_part.h"
#include "jana/spsc_ring.h"
#include "jana/tsp_sched.h"
#include "jana/vtd_io.h"

static uint32_t g_tests_run = 0U;
static uint32_t g_tests_failed = 0U;

#define ASSERT_TRUE(expr)                                                          \
    do {                                                                           \
        g_tests_run += 1U;                                                         \
        if (!(expr)) {                                                             \
            g_tests_failed += 1U;                                                  \
            (void)fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #expr);\
        }                                                                          \
    } while (0)

static jana_schedule_config_t make_valid_cfg(void)
{
    jana_schedule_config_t cfg = {
        .num_partitions = 2U,
        .num_windows = 3U,
        .major_frame_ticks = 6U,
        .windows = {
            { .partition_id = 0U, .duration_ticks = 2U },
            { .partition_id = 1U, .duration_ticks = 3U },
            { .partition_id = 0U, .duration_ticks = 1U }
        }
    };
    return cfg;
}

static void test_sched_null_and_invalid_configs(void)
{
    jana_schedule_config_t cfg = make_valid_cfg();
    jana_sched_state_t state = { 0 };
    uint32_t part = 99U;
    bool switched = false;

    ASSERT_TRUE(jana_sched_validate_config(NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_sched_init(NULL, &cfg) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_sched_init(&state, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_sched_tick(NULL, &part, &switched) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_sched_tick(&state, NULL, &switched) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_sched_tick(&state, &part, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_sched_get_active_partition(NULL, &part) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_sched_get_active_partition(&state, NULL) == JANA_ERR_NULL_PTR);

    /* Estado não inicializado */
    ASSERT_TRUE(jana_sched_tick(&state, &part, &switched) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_sched_get_active_partition(&state, &part) == JANA_ERR_NOT_INITIALIZED);

    /* num_partitions inválido */
    cfg = make_valid_cfg();
    cfg.num_partitions = 0U;
    ASSERT_TRUE(jana_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);
    cfg.num_partitions = JANA_MAX_PARTITIONS + 1U;
    ASSERT_TRUE(jana_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);

    /* num_windows inválido */
    cfg = make_valid_cfg();
    cfg.num_windows = 0U;
    ASSERT_TRUE(jana_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);
    cfg.num_windows = JANA_MAX_WINDOWS + 1U;
    ASSERT_TRUE(jana_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);

    /* major_frame_ticks == 0 */
    cfg = make_valid_cfg();
    cfg.major_frame_ticks = 0U;
    ASSERT_TRUE(jana_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);

    /* partition_id fora do limite */
    cfg = make_valid_cfg();
    cfg.windows[1].partition_id = 2U;
    ASSERT_TRUE(jana_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);

    /* duration_ticks == 0 */
    cfg = make_valid_cfg();
    cfg.windows[0].duration_ticks = 0U;
    ASSERT_TRUE(jana_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);

    /* Soma com overflow de uint32_t */
    cfg = make_valid_cfg();
    cfg.num_windows = 2U;
    cfg.windows[0].duration_ticks = UINT32_MAX - 1U;
    cfg.windows[1].duration_ticks = 5U;
    cfg.major_frame_ticks = 3U;
    ASSERT_TRUE(jana_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);

    /* Soma não bate com major_frame_ticks */
    cfg = make_valid_cfg();
    cfg.major_frame_ticks = 7U;
    ASSERT_TRUE(jana_sched_init(&state, &cfg) == JANA_ERR_INVALID_SCHEDULE);
    ASSERT_TRUE(state.initialized == false);
}

static void test_sched_multi_frame_execution(void)
{
    jana_schedule_config_t cfg = make_valid_cfg();
    jana_sched_state_t state = { 0 };
    uint32_t active_part = 99U;
    bool switched = false;

    /* Sequência esperada em 6 ticks de 1 Major Frame:
       Antes do tick 1: win 0 (part 0, rem 2, elapsed 0)
       Tick 1 -> win 0 (part 0, rem 1, elapsed 1, switched=false)
       Tick 2 -> win 1 (part 1, rem 3, elapsed 2, switched=true)
       Tick 3 -> win 1 (part 1, rem 2, elapsed 3, switched=false)
       Tick 4 -> win 1 (part 1, rem 1, elapsed 4, switched=false)
       Tick 5 -> win 2 (part 0, rem 1, elapsed 5, switched=true)
       Tick 6 -> win 0 (part 0, rem 2, elapsed 0, switched=true, frame_count++)
    */
    const uint32_t expected_parts[6] = { 0U, 1U, 1U, 1U, 0U, 0U };
    const bool expected_switch[6] = { false, true, false, false, true, true };
    uint32_t frame = 0U;
    uint32_t t = 0U;

    ASSERT_TRUE(jana_sched_validate_config(&cfg) == JANA_OK);
    ASSERT_TRUE(jana_sched_init(&state, &cfg) == JANA_OK);
    ASSERT_TRUE(jana_sched_get_active_partition(&state, &active_part) == JANA_OK);
    ASSERT_TRUE(active_part == 0U);
    ASSERT_TRUE(state.major_frame_count == 0ULL);

    for (frame = 0U; frame < 3U; frame++) {
        for (t = 0U; t < 6U; t++) {
            ASSERT_TRUE(jana_sched_tick(&state, &active_part, &switched) == JANA_OK);
            ASSERT_TRUE(active_part == expected_parts[t]);
            ASSERT_TRUE(switched == expected_switch[t]);
        }
        ASSERT_TRUE(state.major_frame_count == (uint64_t)(frame + 1U));
    }
}

static void test_sched_corrupted_state_detection_and_saturation(void)
{
    jana_schedule_config_t cfg = make_valid_cfg();
    jana_sched_state_t state = { 0 };
    uint32_t part = 0U;
    bool switched = false;

    ASSERT_TRUE(jana_sched_init(&state, &cfg) == JANA_OK);

    /* Saturação de major_frame_count em UINT64_MAX */
    state.major_frame_count = UINT64_MAX;
    for (uint32_t i = 0U; i < 6U; i++) {
        ASSERT_TRUE(jana_sched_tick(&state, &part, &switched) == JANA_OK);
    }
    ASSERT_TRUE(state.major_frame_count == UINT64_MAX);

    /* Estados corrompidos devem falhar com JANA_ERR_NOT_INITIALIZED */
    state.major_frame_elapsed_ticks = state.config.major_frame_ticks;
    ASSERT_TRUE(jana_sched_tick(&state, &part, &switched) == JANA_ERR_NOT_INITIALIZED);

    ASSERT_TRUE(jana_sched_init(&state, &cfg) == JANA_OK);
    state.ticks_remaining_in_window = 0U;
    ASSERT_TRUE(jana_sched_tick(&state, &part, &switched) == JANA_ERR_NOT_INITIALIZED);

    ASSERT_TRUE(jana_sched_init(&state, &cfg) == JANA_OK);
    state.ticks_remaining_in_window = state.config.windows[0].duration_ticks + 1U;
    ASSERT_TRUE(jana_sched_tick(&state, &part, &switched) == JANA_ERR_NOT_INITIALIZED);

    ASSERT_TRUE(jana_sched_init(&state, &cfg) == JANA_OK);
    state.active_partition_id = 1U;
    ASSERT_TRUE(jana_sched_tick(&state, &part, &switched) == JANA_ERR_NOT_INITIALIZED);

    ASSERT_TRUE(jana_sched_init(&state, &cfg) == JANA_OK);
    state.current_window_idx = state.config.num_windows;
    ASSERT_TRUE(jana_sched_tick(&state, &part, &switched) == JANA_ERR_NOT_INITIALIZED);

    ASSERT_TRUE(jana_sched_init(&state, &cfg) == JANA_OK);
    state.config.num_windows = 0U;
    ASSERT_TRUE(jana_sched_tick(&state, &part, &switched) == JANA_ERR_NOT_INITIALIZED);

    ASSERT_TRUE(jana_sched_init(&state, &cfg) == JANA_OK);
    state.config.num_partitions = 0U;
    ASSERT_TRUE(jana_sched_tick(&state, &part, &switched) == JANA_ERR_NOT_INITIALIZED);

    ASSERT_TRUE(jana_sched_init(&state, &cfg) == JANA_OK);
    state.config.major_frame_ticks = 0U;
    ASSERT_TRUE(jana_sched_tick(&state, &part, &switched) == JANA_ERR_NOT_INITIALIZED);

    ASSERT_TRUE(jana_sched_init(&state, &cfg) == JANA_OK);
    state.config.windows[1].partition_id = state.config.num_partitions;
    ASSERT_TRUE(jana_sched_tick(&state, &part, &switched) == JANA_ERR_NOT_INITIALIZED);

    ASSERT_TRUE(jana_sched_init(&state, &cfg) == JANA_OK);
    state.config.windows[1].duration_ticks = 0U;
    ASSERT_TRUE(jana_sched_tick(&state, &part, &switched) == JANA_ERR_NOT_INITIALIZED);

    ASSERT_TRUE(jana_sched_init(&state, &cfg) == JANA_OK);
    state.window_start_ticks[0] = 1U;
    ASSERT_TRUE(jana_sched_tick(&state, &part, &switched) == JANA_ERR_NOT_INITIALIZED);

    ASSERT_TRUE(jana_sched_init(&state, &cfg) == JANA_OK);
    state.window_start_ticks[1] = 99U;
    ASSERT_TRUE(jana_sched_tick(&state, &part, &switched) == JANA_ERR_NOT_INITIALIZED);

    ASSERT_TRUE(jana_sched_init(&state, &cfg) == JANA_OK);
    state.config.major_frame_ticks = 99U;
    ASSERT_TRUE(jana_sched_tick(&state, &part, &switched) == JANA_ERR_NOT_INITIALIZED);

    /* Cobertura de JANA_MAX_WINDOWS (16 janelas) */
    {
        jana_schedule_config_t max_cfg = { 0 };
        max_cfg.num_partitions = JANA_MAX_PARTITIONS;
        max_cfg.num_windows = JANA_MAX_WINDOWS;
        max_cfg.major_frame_ticks = JANA_MAX_WINDOWS;
        for (uint32_t i = 0U; i < JANA_MAX_WINDOWS; i++) {
            max_cfg.windows[i].partition_id = i % JANA_MAX_PARTITIONS;
            max_cfg.windows[i].duration_ticks = 1U;
        }
        ASSERT_TRUE(jana_sched_init(&state, &max_cfg) == JANA_OK);
        for (uint32_t i = 0U; i < JANA_MAX_WINDOWS; i++) {
            ASSERT_TRUE(jana_sched_tick(&state, &part, &switched) == JANA_OK);
            ASSERT_TRUE(switched == true);
        }
        ASSERT_TRUE(state.major_frame_count == 1ULL);
    }
}

static void test_posix_time_and_sched(void)
{
    jana_posix_clock_t clk = { 0 };
    jana_timespec_t ts = { 0 };
    jana_timespec_t res = { 0 };

    /* Erros de entrada e não inicializado */
    ASSERT_TRUE(jana_posix_clock_init(NULL, JANA_DEFAULT_TICK_NS) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_init(&clk, 0LL) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_init(&clk, JANA_NSEC_PER_SEC) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_advance_tick(NULL) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_advance_tick(&clk) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_gettime(&clk, JANA_CLOCK_MONOTONIC, &ts) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_getres(&clk, JANA_CLOCK_MONOTONIC, &res) == -JANA_EINVAL);

    /* Inicialização válida com período de 400 ms (400000000 ns) para testar carry */
    ASSERT_TRUE(jana_posix_clock_init(&clk, 400000000LL) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_clock_getres(&clk, JANA_CLOCK_MONOTONIC, NULL) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_clock_getres(&clk, JANA_CLOCK_MONOTONIC, &res) == JANA_POSIX_OK);
    ASSERT_TRUE((res.tv_sec == 0LL) && (res.tv_nsec == 400000000LL));

    /* 3 ticks = 1.2s => tv_sec=1, tv_nsec=200000000 */
    ASSERT_TRUE(jana_posix_clock_advance_tick(&clk) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_clock_advance_tick(&clk) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_clock_advance_tick(&clk) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_clock_gettime(&clk, JANA_CLOCK_MONOTONIC, &ts) == JANA_POSIX_OK);
    ASSERT_TRUE((ts.tv_sec == 1LL) && (ts.tv_nsec == 200000000LL));

    /* clock_id inválido ou NULL */
    ASSERT_TRUE(jana_posix_clock_gettime(NULL, JANA_CLOCK_MONOTONIC, &ts) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_gettime(&clk, JANA_CLOCK_REALTIME, &ts) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_gettime(&clk, JANA_CLOCK_MONOTONIC, NULL) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_getres(NULL, JANA_CLOCK_MONOTONIC, &res) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_getres(&clk, JANA_CLOCK_REALTIME, &res) == -JANA_EINVAL);

    /* Saturação segura em INT64_MAX */
    clk.mono_sec = INT64_MAX;
    clk.mono_nsec = 800000000LL;
    ASSERT_TRUE(jana_posix_clock_advance_tick(&clk) == JANA_POSIX_OK);
    ASSERT_TRUE(clk.mono_sec == INT64_MAX);
    ASSERT_TRUE(clk.mono_nsec == (JANA_NSEC_PER_SEC - 1LL));

    /* Estados corrompidos de relógio devem ser rejeitados */
    ASSERT_TRUE(jana_posix_clock_init(&clk, 400000000LL) == JANA_POSIX_OK);
    clk.tick_period_ns = 0LL;
    ASSERT_TRUE(jana_posix_clock_advance_tick(&clk) == -JANA_EINVAL);

    ASSERT_TRUE(jana_posix_clock_init(&clk, 400000000LL) == JANA_POSIX_OK);
    clk.mono_sec = -1LL;
    ASSERT_TRUE(jana_posix_clock_advance_tick(&clk) == -JANA_EINVAL);

    ASSERT_TRUE(jana_posix_clock_init(&clk, 400000000LL) == JANA_POSIX_OK);
    clk.mono_nsec = -1LL;
    ASSERT_TRUE(jana_posix_clock_advance_tick(&clk) == -JANA_EINVAL);

    ASSERT_TRUE(jana_posix_clock_init(&clk, 400000000LL) == JANA_POSIX_OK);
    clk.mono_nsec = JANA_NSEC_PER_SEC;
    ASSERT_TRUE(jana_posix_clock_advance_tick(&clk) == -JANA_EINVAL);

    /* Políticas de escalonamento POSIX */
    ASSERT_TRUE(jana_posix_sched_get_priority_min(JANA_SCHED_FIFO) == JANA_SCHED_PRIO_MIN);
    ASSERT_TRUE(jana_posix_sched_get_priority_max(JANA_SCHED_FIFO) == JANA_SCHED_PRIO_MAX);
    ASSERT_TRUE(jana_posix_sched_get_priority_min(JANA_SCHED_RR) == JANA_SCHED_PRIO_MIN);
    ASSERT_TRUE(jana_posix_sched_get_priority_max(JANA_SCHED_RR) == JANA_SCHED_PRIO_MAX);
    ASSERT_TRUE(jana_posix_sched_get_priority_min(99) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_sched_get_priority_max(99) == -JANA_EINVAL);

    /* POSIX sysconf para contagem de núcleos */
    ASSERT_TRUE(jana_posix_sysconf(JANA_SC_NPROCESSORS_CONF, 2U) == 2LL);
    ASSERT_TRUE(jana_posix_sysconf(JANA_SC_NPROCESSORS_ONLN, JANA_MAX_CORES) == (int64_t)JANA_MAX_CORES);
    ASSERT_TRUE(jana_posix_sysconf(999, 2U) == -(int64_t)JANA_EINVAL);
    ASSERT_TRUE(jana_posix_sysconf(JANA_SC_NPROCESSORS_CONF, 0U) == -(int64_t)JANA_EINVAL);
    ASSERT_TRUE(jana_posix_sysconf(JANA_SC_NPROCESSORS_ONLN, JANA_MAX_CORES + 1U) == -(int64_t)JANA_EINVAL);
}

static jana_mc_schedule_config_t make_valid_mc_cfg(void)
{
    jana_mc_schedule_config_t cfg = {
        .num_cores = 2U,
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
    return cfg;
}

static void test_mc_sched(void)
{
    static jana_mc_schedule_config_t cfg;
    static jana_mc_sched_state_t mc;
    uint32_t part = 0U;
    bool switched = false;

    cfg = make_valid_mc_cfg();

    /* Ponteiros nulos e estado não inicializado */
    ASSERT_TRUE(jana_mc_sched_validate_config(NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_mc_sched_init(NULL, &cfg) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_mc_sched_init(&mc, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_mc_sched_tick_core(NULL, 0U, &part, &switched) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_mc_sched_tick_core(&mc, 0U, NULL, &switched) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_mc_sched_tick_core(&mc, 0U, &part, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_mc_sched_get_active_partition(NULL, 0U, &part) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_mc_sched_get_active_partition(&mc, 0U, NULL) == JANA_ERR_NULL_PTR);

    mc.initialized = false;
    ASSERT_TRUE(jana_mc_sched_tick_core(&mc, 0U, &part, &switched) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_mc_sched_get_active_partition(&mc, 0U, &part) == JANA_ERR_NOT_INITIALIZED);

    /* Configs inválidas */
    cfg = make_valid_mc_cfg();
    cfg.num_cores = 0U;
    ASSERT_TRUE(jana_mc_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);
    ASSERT_TRUE(jana_mc_sched_init(&mc, &cfg) == JANA_ERR_INVALID_SCHEDULE);
    cfg.num_cores = JANA_MAX_CORES + 1U;
    ASSERT_TRUE(jana_mc_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);

    cfg = make_valid_mc_cfg();
    cfg.num_global_partitions = 0U;
    ASSERT_TRUE(jana_mc_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);
    cfg.num_global_partitions = JANA_MAX_PARTITIONS + 1U;
    ASSERT_TRUE(jana_mc_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);

    cfg = make_valid_mc_cfg();
    cfg.major_frame_ticks = 0U;
    ASSERT_TRUE(jana_mc_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);

    cfg = make_valid_mc_cfg();
    cfg.partition_owner_core[1] = 2U;
    ASSERT_TRUE(jana_mc_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);

    cfg = make_valid_mc_cfg();
    cfg.core_configs[1].num_windows = 0U;
    ASSERT_TRUE(jana_mc_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);

    cfg = make_valid_mc_cfg();
    cfg.core_configs[1].num_partitions = 2U;
    ASSERT_TRUE(jana_mc_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);

    cfg = make_valid_mc_cfg();
    cfg.core_configs[1].major_frame_ticks = 5U;
    cfg.core_configs[1].windows[0].duration_ticks = 5U;
    ASSERT_TRUE(jana_mc_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);

    /* Violação de afinidade (Core 1 tentando rodar Partição 0 que pertence ao Core 0) */
    cfg = make_valid_mc_cfg();
    cfg.core_configs[1].windows[0].partition_id = 0U;
    ASSERT_TRUE(jana_mc_sched_init(&mc, &cfg) == JANA_ERR_INVALID_SCHEDULE);
    ASSERT_TRUE(mc.initialized == false);

    /* Execução multicore sincronizada em 2 Major Frames (12 ticks) */
    cfg = make_valid_mc_cfg();
    ASSERT_TRUE(jana_mc_sched_init(&mc, &cfg) == JANA_OK);
    ASSERT_TRUE(jana_mc_sched_tick_core(&mc, 2U, &part, &switched) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_mc_sched_get_active_partition(&mc, 2U, &part) == JANA_ERR_INVALID_ARG);

    for (uint32_t t = 0U; t < 12U; t++) {
        uint32_t p0 = 0U;
        uint32_t p1 = 0U;
        uint32_t chk0 = 0U;
        uint32_t chk1 = 0U;
        ASSERT_TRUE(jana_mc_sched_tick_core(&mc, 0U, &p0, &switched) == JANA_OK);
        ASSERT_TRUE(jana_mc_sched_tick_core(&mc, 1U, &p1, &switched) == JANA_OK);
        ASSERT_TRUE(p0 != p1);
        ASSERT_TRUE(jana_mc_sched_get_active_partition(&mc, 0U, &chk0) == JANA_OK);
        ASSERT_TRUE(jana_mc_sched_get_active_partition(&mc, 1U, &chk1) == JANA_OK);
        ASSERT_TRUE((chk0 == p0) && (chk1 == p1));
    }
    ASSERT_TRUE(mc.core_states[0].major_frame_count == 2ULL);
    ASSERT_TRUE(mc.core_states[1].major_frame_count == 2ULL);

    /* Detecção de estado multicore corrompido */
    mc.num_cores = 0U;
    ASSERT_TRUE(jana_mc_sched_tick_core(&mc, 0U, &part, &switched) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_mc_sched_init(&mc, &cfg) == JANA_OK);
    mc.num_global_partitions = 0U;
    ASSERT_TRUE(jana_mc_sched_tick_core(&mc, 0U, &part, &switched) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_mc_sched_init(&mc, &cfg) == JANA_OK);
    mc.major_frame_ticks = 0U;
    ASSERT_TRUE(jana_mc_sched_tick_core(&mc, 0U, &part, &switched) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_mc_sched_init(&mc, &cfg) == JANA_OK);
    mc.partition_owner_core[0] = 3U;
    ASSERT_TRUE(jana_mc_sched_tick_core(&mc, 0U, &part, &switched) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_mc_sched_init(&mc, &cfg) == JANA_OK);
    mc.core_states[0].initialized = false;
    ASSERT_TRUE(jana_mc_sched_tick_core(&mc, 0U, &part, &switched) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_mc_sched_init(&mc, &cfg) == JANA_OK);
    mc.core_states[0].config.num_partitions = 2U;
    ASSERT_TRUE(jana_mc_sched_tick_core(&mc, 0U, &part, &switched) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_mc_sched_init(&mc, &cfg) == JANA_OK);
    mc.major_frame_ticks = 99U;
    ASSERT_TRUE(jana_mc_sched_tick_core(&mc, 0U, &part, &switched) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_mc_sched_init(&mc, &cfg) == JANA_OK);
    mc.partition_owner_core[0] = 1U;
    ASSERT_TRUE(jana_mc_sched_tick_core(&mc, 0U, &part, &switched) == JANA_ERR_NOT_INITIALIZED);

    /* Config inválida no core 0 e inicialização com 1 núcleo */
    cfg = make_valid_mc_cfg();
    cfg.num_cores = 1U;
    cfg.num_global_partitions = 1U;
    cfg.partition_owner_core[0] = 0U;
    cfg.core_configs[0].num_partitions = 1U;
    cfg.core_configs[0].num_windows = 1U;
    cfg.core_configs[0].windows[0].partition_id = 0U;
    cfg.core_configs[0].windows[0].duration_ticks = 6U;
    ASSERT_TRUE(jana_mc_sched_init(&mc, &cfg) == JANA_OK);
    ASSERT_TRUE(mc.core_states[1].initialized == false);
    ASSERT_TRUE(mc.core_states[2].initialized == false);
    ASSERT_TRUE(mc.core_states[3].initialized == false);
    cfg.core_configs[0].num_windows = 0U;
    ASSERT_TRUE(jana_mc_sched_validate_config(&cfg) == JANA_ERR_INVALID_SCHEDULE);
    ASSERT_TRUE(jana_mc_sched_init(&mc, &cfg) == JANA_ERR_INVALID_SCHEDULE);
    ASSERT_TRUE(mc.initialized == false);

    /* Execução completa com 4 núcleos (JANA_MAX_CORES = 4) */
    {
        static jana_mc_schedule_config_t cfg4;
        uint32_t c = 0U;
        uint32_t act[4] = { 0U, 0U, 0U, 0U };

        cfg4.num_cores = 4U;
        cfg4.num_global_partitions = 4U;
        cfg4.major_frame_ticks = 4U;
        for (c = 0U; c < 4U; c++) {
            cfg4.partition_owner_core[c] = c;
            cfg4.core_configs[c].num_partitions = 4U;
            cfg4.core_configs[c].num_windows = 1U;
            cfg4.core_configs[c].major_frame_ticks = 4U;
            cfg4.core_configs[c].windows[0].partition_id = c;
            cfg4.core_configs[c].windows[0].duration_ticks = 4U;
        }
        ASSERT_TRUE(jana_mc_sched_init(&mc, &cfg4) == JANA_OK);
        for (c = 0U; c < 4U; c++) {
            uint32_t chk = 0U;
            ASSERT_TRUE(jana_mc_sched_tick_core(&mc, c, &act[c], &switched) == JANA_OK);
            ASSERT_TRUE(jana_mc_sched_get_active_partition(&mc, c, &chk) == JANA_OK);
            ASSERT_TRUE((chk == act[c]) && (act[c] == c));
        }

        /* Rejeição de config inválida nos cores 2..3 (validate + init) */
        cfg4.core_configs[2].num_windows = 0U;
        ASSERT_TRUE(jana_mc_sched_validate_config(&cfg4) == JANA_ERR_INVALID_SCHEDULE);
        ASSERT_TRUE(jana_mc_sched_init(&mc, &cfg4) == JANA_ERR_INVALID_SCHEDULE);
        cfg4.core_configs[2].num_windows = 1U;
        cfg4.core_configs[3].num_windows = 0U;
        ASSERT_TRUE(jana_mc_sched_validate_config(&cfg4) == JANA_ERR_INVALID_SCHEDULE);
        ASSERT_TRUE(jana_mc_sched_init(&mc, &cfg4) == JANA_ERR_INVALID_SCHEDULE);
        cfg4.core_configs[3].num_windows = 1U;

        /* Detecção de estado corrompido em cada par (core_id alvo, core corrompido) */
        for (uint32_t target = 0U; target < 4U; target++) {
            for (uint32_t bad = 0U; bad < 4U; bad++) {
                ASSERT_TRUE(jana_mc_sched_init(&mc, &cfg4) == JANA_OK);
                mc.core_states[bad].initialized = false;
                ASSERT_TRUE(jana_mc_sched_tick_core(&mc, target, &part, &switched) ==
                            JANA_ERR_NOT_INITIALIZED);
            }
        }
        ASSERT_TRUE(jana_mc_sched_tick_core(&mc, 4U, &part, &switched) ==
                    JANA_ERR_NOT_INITIALIZED);
        ASSERT_TRUE(jana_mc_sched_get_active_partition(&mc, 0U, &part) ==
                    JANA_ERR_NOT_INITIALIZED);
        mc.num_cores = 0U;
        ASSERT_TRUE(jana_mc_sched_get_active_partition(&mc, 0U, &part) ==
                    JANA_ERR_NOT_INITIALIZED);
    }
}

static jana_space_config_t make_valid_space_cfg(void)
{
    jana_space_config_t cfg = {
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
    return cfg;
}

static void test_space_part(void)
{
    static jana_space_config_t cfg;
    static jana_space_state_t st;
    uint64_t pte = 0ULL;
    uint64_t next_cr3 = 0ULL;
    bool scrub = false;
    bool allowed = false;

    ASSERT_TRUE(!jana_space_regions_disjoint(0x01000000ULL, 0ULL, 0x02000000ULL, 4096ULL));
    ASSERT_TRUE(!jana_space_regions_disjoint(UINT64_MAX - 10ULL, 20ULL, 0x02000000ULL, 4096ULL));
    ASSERT_TRUE(!jana_space_regions_disjoint(0x01000000ULL, 8192ULL, 0x01001000ULL, 4096ULL));
    ASSERT_TRUE(jana_space_regions_disjoint(0x01000000ULL, 4096ULL, 0x01001000ULL, 4096ULL));

    ASSERT_TRUE(jana_space_make_pte(0x01000000ULL, false, true, true, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_space_make_pte(0x01000000ULL, true, true, true, &pte) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_space_make_pte(0x01000001ULL, true, false, true, &pte) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_space_make_pte(JANA_SPACE_MAX_PHYS_ADDR, true, false, false, &pte) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_space_make_pte(0x01000000ULL, false, true, false, &pte) == JANA_OK);
    ASSERT_TRUE(((pte & JANA_PTE_PRESENT) != 0ULL) && ((pte & JANA_PTE_NX) == 0ULL) &&
                ((pte & JANA_PTE_WRITABLE) == 0ULL) && ((pte & JANA_PTE_USER) == 0ULL));
    ASSERT_TRUE(jana_space_make_pte(0x01010000ULL, true, false, true, &pte) == JANA_OK);
    ASSERT_TRUE(((pte & JANA_PTE_NX) != 0ULL) && ((pte & JANA_PTE_WRITABLE) != 0ULL) &&
                ((pte & JANA_PTE_USER) != 0ULL));

    cfg = make_valid_space_cfg();
    ASSERT_TRUE(jana_space_validate_config(NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_space_init(NULL, &cfg) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_space_init(&st, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_space_switch_partition(NULL, 0U, &next_cr3, &scrub) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_space_switch_partition(&st, 0U, NULL, &scrub) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_space_switch_partition(&st, 0U, &next_cr3, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_space_check_ipc_cap(NULL, 0U, 1U, JANA_CAP_READ, &allowed) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_space_check_ipc_cap(&st, 0U, 1U, JANA_CAP_READ, NULL) == JANA_ERR_NULL_PTR);

    st.initialized = false;
    ASSERT_TRUE(jana_space_switch_partition(&st, 0U, &next_cr3, &scrub) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_space_check_ipc_cap(&st, 0U, 1U, JANA_CAP_READ, &allowed) == JANA_ERR_NOT_INITIALIZED);

    /* Configs inválidas */
    cfg = make_valid_space_cfg();
    cfg.num_partitions = 0U;
    ASSERT_TRUE(jana_space_init(&st, &cfg) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(st.initialized == false);

    cfg = make_valid_space_cfg();
    cfg.num_caps = JANA_MAX_IPC_CHANNELS + 1U;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_space_cfg();
    cfg.partitions[0].ring = JANA_RING0_KERNEL;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_space_init(&st, &cfg) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(st.initialized == false);

    cfg = make_valid_space_cfg();
    cfg.partitions[0].pml4_phys_addr = 0x1000ULL;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_space_cfg();
    cfg.partitions[0].code_region.base_addr = 0x1000ULL;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_space_cfg();
    cfg.partitions[0].code_region.base_addr = JANA_SPACE_MAX_PHYS_ADDR;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_space_cfg();
    cfg.partitions[0].code_region.base_addr = 0x01000010ULL;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_space_cfg();
    cfg.partitions[0].data_region.base_addr = cfg.partitions[0].code_region.base_addr;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    /* Sobreposição inter-partições em cada combinação (code/data/stack) + PML4 duplicado */
    cfg = make_valid_space_cfg();
    cfg.partitions[1].pml4_phys_addr = cfg.partitions[0].pml4_phys_addr;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_space_cfg();
    cfg.partitions[1].code_region = cfg.partitions[0].code_region;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_space_cfg();
    cfg.partitions[1].code_region = cfg.partitions[0].data_region;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_space_cfg();
    cfg.partitions[1].code_region = cfg.partitions[0].stack_region;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_space_cfg();
    cfg.partitions[1].data_region = cfg.partitions[0].code_region;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_space_cfg();
    cfg.partitions[1].stack_region = cfg.partitions[0].code_region;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_space_cfg();
    cfg.caps[0].sender_partition_id = 3U;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_space_cfg();
    cfg.caps[0].receiver_partition_id = 0U;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_space_cfg();
    cfg.caps[0].rights = 0U;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_space_cfg();
    cfg.caps[0].rights = 0x10U;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    /* Fluxo válido completo */
    cfg = make_valid_space_cfg();
    ASSERT_TRUE(jana_space_init(&st, &cfg) == JANA_OK);
    ASSERT_TRUE(jana_space_switch_partition(&st, 3U, &next_cr3, &scrub) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_space_switch_partition(&st, 0U, &next_cr3, &scrub) == JANA_OK);
    ASSERT_TRUE(scrub == false);
    ASSERT_TRUE(jana_space_switch_partition(&st, 1U, &next_cr3, &scrub) == JANA_OK);
    ASSERT_TRUE(scrub && (next_cr3 == cfg.partitions[1].pml4_phys_addr));
    ASSERT_TRUE((st.context_switch_count == 1U) && (st.tlb_flush_count == 1U) && (st.reg_scrub_count == 1U));

    /* Capacidades IPC */
    ASSERT_TRUE(jana_space_check_ipc_cap(&st, 3U, 1U, JANA_CAP_READ, &allowed) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_space_check_ipc_cap(&st, 0U, 1U, 0U, &allowed) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_space_check_ipc_cap(&st, 0U, 0U, JANA_CAP_READ, &allowed) == JANA_OK);
    ASSERT_TRUE(allowed == false);
    ASSERT_TRUE(jana_space_check_ipc_cap(&st, 0U, 1U, JANA_CAP_WRITE, &allowed) == JANA_OK);
    ASSERT_TRUE(allowed == true);
    ASSERT_TRUE(jana_space_check_ipc_cap(&st, 1U, 0U, JANA_CAP_WRITE, &allowed) == JANA_OK);
    ASSERT_TRUE(allowed == false);

    /* Estado corrompido detectado */
    st.active_cr3 = 0ULL;
    ASSERT_TRUE(jana_space_switch_partition(&st, 0U, &next_cr3, &scrub) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_space_check_ipc_cap(&st, 0U, 1U, JANA_CAP_READ, &allowed) == JANA_ERR_NOT_INITIALIZED);

    ASSERT_TRUE(jana_space_init(&st, &cfg) == JANA_OK);
    st.config.partitions[1].ring = JANA_RING0_KERNEL;
    ASSERT_TRUE(jana_space_switch_partition(&st, 1U, &next_cr3, &scrub) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_space_check_ipc_cap(&st, 0U, 1U, JANA_CAP_READ, &allowed) == JANA_ERR_NOT_INITIALIZED);
}

static void test_spsc_ring(void)
{
    static jana_spsc_ring_t ring;
    jana_ipc_msg_t msg = { .src_core = 0U, .dst_core = 1U, .src_partition = 0U, .dst_partition = 1U, .tag = 1U, .payload = 100U };
    jana_ipc_msg_t out = { 0 };
    uint32_t cnt = 0U;
    uint32_t i = 0U;

    ASSERT_TRUE(jana_spsc_init(NULL, 0U, 1U) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_spsc_init(&ring, 0U, 0U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_spsc_init(&ring, JANA_MAX_CORES, 1U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_spsc_init(&ring, 0U, JANA_MAX_CORES) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(ring.initialized == false);

    ASSERT_TRUE(jana_spsc_count(NULL, &cnt) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_spsc_count(&ring, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_spsc_count(&ring, &cnt) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_spsc_enqueue(NULL, &msg) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_spsc_enqueue(&ring, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_spsc_enqueue(&ring, &msg) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_spsc_dequeue(NULL, &out) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_spsc_dequeue(&ring, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_spsc_dequeue(&ring, &out) == JANA_ERR_NOT_INITIALIZED);

    ASSERT_TRUE(jana_spsc_init(&ring, 0U, 1U) == JANA_OK);
    ASSERT_TRUE(jana_spsc_dequeue(&ring, &out) == JANA_ERR_EMPTY);

    for (i = 0U; i < JANA_SPSC_CAPACITY; i++) {
        msg.payload = i + 10U;
        ASSERT_TRUE(jana_spsc_enqueue(&ring, &msg) == JANA_OK);
    }
    ASSERT_TRUE(jana_spsc_count(&ring, &cnt) == JANA_OK && cnt == JANA_SPSC_CAPACITY);
    ASSERT_TRUE(jana_spsc_enqueue(&ring, &msg) == JANA_ERR_OVERFLOW);

    for (i = 0U; i < 8U; i++) {
        ASSERT_TRUE(jana_spsc_dequeue(&ring, &out) == JANA_OK);
        ASSERT_TRUE(out.payload == i + 10U);
    }
    /* Wrap-around (head < tail) */
    for (i = 0U; i < 5U; i++) {
        msg.payload = 200U + i;
        ASSERT_TRUE(jana_spsc_enqueue(&ring, &msg) == JANA_OK);
    }
    ASSERT_TRUE(jana_spsc_count(&ring, &cnt) == JANA_OK && cnt == 13U);

    ring.producer_core = JANA_MAX_CORES;
    ASSERT_TRUE(jana_spsc_count(&ring, &cnt) == JANA_ERR_NOT_INITIALIZED);
    ring.producer_core = 0U;
    ring.head = JANA_SPSC_SLOTS;
    ASSERT_TRUE(jana_spsc_count(&ring, &cnt) == JANA_ERR_NOT_INITIALIZED);
}

static void test_posix_pthread_and_sync(void)
{
    static jana_pthread_table_t tbl;
    uint32_t tid0 = 0U;
    uint32_t tid1 = 0U;
    uint32_t best = 0U;
    uint32_t mid0 = 0U;
    uint32_t mid1 = 0U;
    uint32_t sid = 0U;
    uint32_t i = 0U;
    jana_posix_clock_t clk = { 0 };
    jana_timespec_t req = { .tv_sec = 0LL, .tv_nsec = 600000000LL };
    jana_timespec_t dl = { 0 };

    ASSERT_TRUE(jana_pthread_table_init(NULL, 0U) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_table_init(&tbl, JANA_MAX_PARTITIONS) == -JANA_EINVAL);
    ASSERT_TRUE(tbl.initialized == false);

    ASSERT_TRUE(jana_pthread_create(NULL, 4U, 1U, &tid0) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_create(&tbl, 4U, 1U, &tid0) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_select_next(NULL, &best) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_mutex_init(NULL, JANA_PTHREAD_PRIO_NONE, 4U, &mid0) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_mutex_init(&tbl, JANA_PTHREAD_PRIO_NONE, 4U, &mid0) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_mutex_lock(NULL, 0U, 0U) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_mutex_lock(&tbl, 0U, 0U) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_mutex_unlock(NULL, 0U, 0U) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_mutex_unlock(&tbl, 0U, 0U) == -JANA_EINVAL);
    ASSERT_TRUE(jana_sem_init(NULL, 0U, &sid) == -JANA_EINVAL);
    ASSERT_TRUE(jana_sem_init(&tbl, 0U, &sid) == -JANA_EINVAL);
    ASSERT_TRUE(jana_sem_trywait(NULL, 0U) == -JANA_EINVAL);
    ASSERT_TRUE(jana_sem_trywait(&tbl, 0U) == -JANA_EINVAL);
    ASSERT_TRUE(jana_sem_post(NULL, 0U) == -JANA_EINVAL);
    ASSERT_TRUE(jana_sem_post(&tbl, 0U) == -JANA_EINVAL);

    ASSERT_TRUE(jana_pthread_table_init(&tbl, 0U) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == -JANA_ESRCH);
    ASSERT_TRUE(jana_pthread_create(&tbl, 0U, 1U, &tid0) == -JANA_EINVAL);

    ASSERT_TRUE(jana_pthread_create(&tbl, 4U, 1U, &tid0) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_pthread_create(&tbl, 12U, 2U, &tid1) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == JANA_POSIX_OK && best == tid1);

    ASSERT_TRUE(jana_pthread_mutex_init(&tbl, 99U, 20U, &mid0) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_mutex_init(&tbl, JANA_PTHREAD_PRIO_PROTECT, 20U, &mid0) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_pthread_mutex_init(&tbl, JANA_PTHREAD_PRIO_PROTECT, 28U, &mid1) == JANA_POSIX_OK);

    ASSERT_TRUE(jana_pthread_mutex_lock(&tbl, tid0, mid0) == JANA_POSIX_OK);
    ASSERT_TRUE(tbl.threads[tid0].effective_priority == 20U);
    ASSERT_TRUE(jana_pthread_mutex_lock(&tbl, tid0, mid0) == -JANA_EDEADLK);
    ASSERT_TRUE(jana_pthread_mutex_lock(&tbl, tid1, mid0) == -JANA_EBUSY);
    ASSERT_TRUE(jana_pthread_mutex_lock(&tbl, tid0, mid1) == JANA_POSIX_OK);
    ASSERT_TRUE(tbl.threads[tid0].effective_priority == 28U);
    ASSERT_TRUE(jana_pthread_mutex_unlock(&tbl, tid1, mid1) == -JANA_EPERM);
    ASSERT_TRUE(jana_pthread_mutex_unlock(&tbl, tid0, mid1) == JANA_POSIX_OK);
    ASSERT_TRUE(tbl.threads[tid0].effective_priority == 20U);
    ASSERT_TRUE(jana_pthread_mutex_unlock(&tbl, tid0, mid0) == JANA_POSIX_OK);
    ASSERT_TRUE(tbl.threads[tid0].effective_priority == 4U);

    ASSERT_TRUE(jana_pthread_create(&tbl, 30U, 3U, &best) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_pthread_mutex_lock(&tbl, best, mid0) == -JANA_EINVAL);

    for (i = 3U; i < JANA_MAX_THREADS; i++) {
        ASSERT_TRUE(jana_pthread_create(&tbl, 5U, i, &best) == JANA_POSIX_OK);
    }
    ASSERT_TRUE(jana_pthread_create(&tbl, 5U, 99U, &best) == -JANA_EAGAIN);

    for (i = 2U; i < JANA_MAX_MUTEXES; i++) {
        ASSERT_TRUE(jana_pthread_mutex_init(&tbl, JANA_PTHREAD_PRIO_NONE, 5U, &best) == JANA_POSIX_OK);
    }
    ASSERT_TRUE(jana_pthread_mutex_init(&tbl, JANA_PTHREAD_PRIO_NONE, 5U, &best) == -JANA_EAGAIN);

    ASSERT_TRUE(jana_sem_init(&tbl, JANA_SEM_VALUE_MAX + 1U, &sid) == -JANA_EINVAL);
    ASSERT_TRUE(jana_sem_init(&tbl, JANA_SEM_VALUE_MAX, &sid) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_sem_post(&tbl, sid) == -JANA_EAGAIN);
    ASSERT_TRUE(jana_sem_trywait(&tbl, sid) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_sem_post(&tbl, sid) == JANA_POSIX_OK);

    ASSERT_TRUE(jana_sem_init(&tbl, 0U, &sid) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_sem_trywait(&tbl, sid) == -JANA_EAGAIN);
    for (i = 2U; i < JANA_MAX_SEMS; i++) {
        ASSERT_TRUE(jana_sem_init(&tbl, 0U, &best) == JANA_POSIX_OK);
    }
    ASSERT_TRUE(jana_sem_init(&tbl, 0U, &best) == -JANA_EAGAIN);

    /* Corromper tabela para cobrir validação interna */
    tbl.threads[0].state = JANA_THREAD_BLOCKED;
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_table_init(&tbl, 0U) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_pthread_mutex_init(&tbl, JANA_PTHREAD_PRIO_NONE, 5U, &mid0) == JANA_POSIX_OK);
    tbl.mutexes[0].initialized = false;
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_table_init(&tbl, 0U) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_sem_init(&tbl, 1U, &sid) == JANA_POSIX_OK);
    tbl.sems[0].value = JANA_SEM_VALUE_MAX + 1U;
    ASSERT_TRUE(jana_sem_trywait(&tbl, sid) == -JANA_EINVAL);

    /* clock_nanosleep_deadline */
    ASSERT_TRUE(jana_posix_clock_nanosleep_deadline(NULL, JANA_CLOCK_MONOTONIC, 0, &req, &dl) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_nanosleep_deadline(&clk, JANA_CLOCK_MONOTONIC, 0, &req, &dl) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_init(&clk, 500000000LL) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_clock_advance_tick(&clk) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_clock_nanosleep_deadline(&clk, JANA_CLOCK_REALTIME, 0, &req, &dl) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_nanosleep_deadline(&clk, JANA_CLOCK_MONOTONIC, 0, &req, &dl) == JANA_POSIX_OK);
    ASSERT_TRUE((dl.tv_sec == 1LL) && (dl.tv_nsec == 100000000LL));
    ASSERT_TRUE(jana_posix_clock_nanosleep_deadline(&clk, JANA_CLOCK_MONOTONIC, JANA_TIMER_ABSTIME, &req, &dl) == JANA_POSIX_OK);
    ASSERT_TRUE((dl.tv_sec == 0LL) && (dl.tv_nsec == 600000000LL));
    clk.mono_sec = INT64_MAX;
    ASSERT_TRUE(jana_posix_clock_nanosleep_deadline(&clk, JANA_CLOCK_MONOTONIC, 0, &req, &dl) == JANA_POSIX_OK);
    ASSERT_TRUE((dl.tv_sec == INT64_MAX) && (dl.tv_nsec == JANA_NSEC_PER_SEC - 1LL));
}

static void test_shell(void)
{
    static jana_shell_parsed_t parsed;
    static jana_shell_telemetry_t telem = {
        .core_major_frames = { 5ULL, 5ULL, 0ULL, 0ULL },
        .mono_sec = 0LL,
        .mono_nsec = 123456LL,
        .core_active_partition = { 0U, 1U, 0U, 0U },
        .num_cores = 2U,
        .num_partitions = 3U,
        .major_frame_ticks = 6U,
        .space_isolation_active = true,
        .nxe_enabled = true,
        .smep_enabled = true,
        .smap_enabled = true
    };
    static char out[JANA_SHELL_OUT_MAX];
    size_t out_len = 0U;

    ASSERT_TRUE(jana_shell_parse_line(NULL, 4U, &parsed) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_shell_parse_line("help", 4U, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_shell_parse_line("help", JANA_SHELL_LINE_MAX + 1U, &parsed) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_shell_parse_line("   \t  \n", 7U, &parsed) == JANA_OK &&
                parsed.cmd_id == JANA_SHELL_CMD_EMPTY && parsed.argc == 0U);
    ASSERT_TRUE(jana_shell_parse_line("a b c d e f g h i", 17U, &parsed) == JANA_ERR_INVALID_ARG);

    ASSERT_TRUE(jana_shell_execute(NULL, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_MIN_OUT_CAP - 1U, &out_len) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX + 1U, &out_len) == JANA_ERR_INVALID_ARG);
    telem.num_cores = 0U;
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_INVALID_ARG);
    telem.num_cores = 2U;

    {
        static const char *const cmds[8] = {
            "  help\r\n", "status", "ps", "cores", "clock", "sched", "unknown_cmd", ""
        };
        static const size_t lens[8] = { 8U, 6U, 2U, 5U, 5U, 5U, 11U, 0U };
        static const jana_shell_cmd_id_t expected_ids[8] = {
            JANA_SHELL_CMD_HELP,
            JANA_SHELL_CMD_STATUS,
            JANA_SHELL_CMD_PS,
            JANA_SHELL_CMD_CORES,
            JANA_SHELL_CMD_CLOCK,
            JANA_SHELL_CMD_SCHED,
            JANA_SHELL_CMD_UNKNOWN,
            JANA_SHELL_CMD_EMPTY
        };
        for (uint32_t i = 0U; i < 8U; i++) {
            ASSERT_TRUE(jana_shell_parse_line(cmds[i], lens[i], &parsed) == JANA_OK);
            ASSERT_TRUE(parsed.cmd_id == expected_ids[i]);
            ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
            ASSERT_TRUE((out_len < JANA_SHELL_OUT_MAX) && (out[out_len] == '\0'));
            ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_MIN_OUT_CAP, &out_len) == JANA_OK);
            ASSERT_TRUE((out_len < JANA_SHELL_MIN_OUT_CAP) && (out[out_len] == '\0'));
        }
        telem.mono_sec = 0LL;
        telem.mono_nsec = 0LL;
        ASSERT_TRUE(jana_shell_parse_line("clock", 5U, &parsed) == JANA_OK);
        ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
    }

    /* M3 mode & app commands + dispatch */
    {
        static jana_slot_table_t slots;
        static jana_elf64_image_t img;
        static uint8_t raw[192] = { 0 };
        static const char *const m3_exec_cmds[14] = {
            "mode", "mode op", "mode operational", "mode maint", "mode maintenance",
            "mode bad", "mode op extra", "app", "app list", "app status 0",
            "app status 9", "app status x", "app unknown 0", "app install 0"
        };
        static const size_t m3_exec_lens[14] = {
            4U, 7U, 16U, 10U, 16U,
            8U, 13U, 3U, 8U, 12U,
            12U, 12U, 13U, 13U
        };

        ASSERT_TRUE(jana_slot_table_init(&slots, 4U, JANA_MODE_OPERATIONAL) == JANA_OK);
        raw[0] = 0x7FU; raw[1] = 'E'; raw[2] = 'L'; raw[3] = 'F';
        raw[4] = (uint8_t)JANA_ELF_CLASS64;
        raw[5] = (uint8_t)JANA_ELF_DATA2LSB;
        raw[16] = (uint8_t)JANA_ELF_ET_EXEC;
        raw[18] = (uint8_t)JANA_ELF_EM_X86_64;
        raw[24] = 0x00U; raw[25] = 0x01U; raw[27] = 0x04U; /* 0x04000100 */
        raw[32] = (uint8_t)JANA_ELF_EHDR_SIZE;
        raw[52] = (uint8_t)JANA_ELF_EHDR_SIZE;
        raw[54] = (uint8_t)JANA_ELF_PHDR_SIZE;
        raw[56] = 1U;
        raw[64] = 1U; /* PT_LOAD */
        raw[68] = (uint8_t)(JANA_ELF_PF_R | JANA_ELF_PF_X);
        raw[80 + 3] = 0x04U; /* vaddr = 0x04000000 */
        raw[96 + 1] = 0x10U; /* filesz = 0x1000 */
        raw[104 + 1] = 0x10U; /* memsz = 0x1000 */
        ASSERT_TRUE(jana_slot_parse_elf64(raw, 120U, 1ULL, &img) == JANA_OK);
        img.integrity_tag = jana_slot_compute_integrity(&img);

        for (uint32_t i = 0U; i < 14U; i++) {
            ASSERT_TRUE(jana_shell_parse_line(m3_exec_cmds[i], m3_exec_lens[i], &parsed) == JANA_OK);
            ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
        }
        telem.op_mode = JANA_MODE_MAINTENANCE;
        ASSERT_TRUE(jana_shell_parse_line("mode", 4U, &parsed) == JANA_OK);
        ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
        ASSERT_TRUE(jana_shell_parse_line("app install 0", 13U, &parsed) == JANA_OK);
        ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
        telem.op_mode = 99U;
        ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_INVALID_ARG);
        telem.op_mode = JANA_MODE_OPERATIONAL;

        ASSERT_TRUE(jana_shell_dispatch(NULL, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_NULL_PTR);
        ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_MIN_OUT_CAP - 1U, &out_len) == JANA_ERR_INVALID_ARG);
        slots.initialized = false;
        ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_NOT_INITIALIZED);
        ASSERT_TRUE(jana_slot_table_init(&slots, 4U, JANA_MODE_OPERATIONAL) == JANA_OK);

        ASSERT_TRUE(jana_shell_parse_line("mode op", 7U, &parsed) == JANA_OK);
        slots.num_slots = 0U;
        ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_NOT_INITIALIZED);
        slots.num_slots = 4U;
        ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);

        ASSERT_TRUE(jana_shell_parse_line("app install 0", 13U, &parsed) == JANA_OK);
        ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
        ASSERT_TRUE((strcmp(out, "err: denied in OPERATIONAL\n") == 0) &&
                    (slots.slots[0].state == JANA_SLOT_EMPTY));
        slots.num_slots = 0U;
        ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_NOT_INITIALIZED);
        slots.num_slots = 4U;

        ASSERT_TRUE(jana_shell_parse_line("mode maint", 10U, &parsed) == JANA_OK);
        ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
        ASSERT_TRUE((strcmp(out, "mode=MAINTENANCE\n") == 0) &&
                    (slots.op_mode == JANA_MODE_MAINTENANCE));

        ASSERT_TRUE(jana_shell_parse_line("app install 0", 13U, &parsed) == JANA_OK);
        ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, NULL, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
        ASSERT_TRUE((strcmp(out, "err: app op failed\n") == 0) &&
                    (slots.slots[0].state == JANA_SLOT_EMPTY));
        parsed.has_slot_arg = false;
        ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
        parsed.has_slot_arg = true;
        ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
        ASSERT_TRUE((strcmp(out, "ok: app op done\n") == 0) &&
                    (slots.slots[0].state == JANA_SLOT_INSTALLED));

        ASSERT_TRUE(jana_shell_parse_line("app start 0", 11U, &parsed) == JANA_OK);
        ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
        ASSERT_TRUE((strcmp(out, "ok: app op done\n") == 0) &&
                    (slots.slots[0].state == JANA_SLOT_RUNNING));
        ASSERT_TRUE(jana_shell_parse_line("app stop 0", 10U, &parsed) == JANA_OK);
        ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
        ASSERT_TRUE((strcmp(out, "ok: app op done\n") == 0) &&
                    (slots.slots[0].state == JANA_SLOT_INSTALLED));
        ASSERT_TRUE(jana_shell_parse_line("app uninstall 0", 15U, &parsed) == JANA_OK);
        ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
        ASSERT_TRUE((strcmp(out, "ok: app op done\n") == 0) &&
                    (slots.slots[0].state == JANA_SLOT_EMPTY));
        ASSERT_TRUE(jana_shell_parse_line("app list", 8U, &parsed) == JANA_OK);
        ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
    }

    /* M4 fine-grained read-only debug commands: memmap, trace, hm, ipc, power */
    {
        static const char *const m4_cmds[5] = {
            "memmap", "trace", "hm", "ipc", "power"
        };
        static const size_t m4_lens[5] = { 6U, 5U, 2U, 3U, 5U };
        static const jana_shell_cmd_id_t m4_ids[5] = {
            JANA_SHELL_CMD_MEMMAP,
            JANA_SHELL_CMD_TRACE,
            JANA_SHELL_CMD_HM,
            JANA_SHELL_CMD_IPC,
            JANA_SHELL_CMD_POWER
        };
        telem.part_pml4_phys[0] = 0ULL;
        telem.part_pml4_phys[1] = 0x02030000ULL;
        telem.part_code_base[0] = 0x01000000ULL;
        telem.part_data_base[0] = 0x01010000ULL;
        telem.trace_total = 3U;
        telem.trace_count = 3U;
        telem.trace_last_part = 1U;
        telem.trace_last_fault = JANA_HM_FAULT_UD;
        telem.trace_last_action = JANA_HM_ACT_RESTART_PART;
        telem.hm_hb_state = JANA_HB_ONLINE;
        telem.hm_safe_mode = false;
        telem.ipc_cap_count = 2U;
        telem.ipc_rtos_to_linux_cnt = 1U;
        telem.ipc_linux_to_rtos_cnt = 0U;
        telem.ivshmem_ipc_ready = true;
        telem.pwr_max_cstate = JANA_PWR_C1E;
        telem.pwr_cat_active = true;
        telem.pwr_pstate_locked = true;
        telem.pwr_core_cstate[0] = JANA_PWR_C1;
        telem.pwr_core_cstate[1] = JANA_PWR_C0;

        for (uint32_t i = 0U; i < 5U; i++) {
            ASSERT_TRUE(jana_shell_parse_line(m4_cmds[i], m4_lens[i], &parsed) == JANA_OK);
            ASSERT_TRUE(parsed.cmd_id == m4_ids[i]);
            ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
            ASSERT_TRUE((out_len < JANA_SHELL_OUT_MAX) && (out[out_len] == '\0'));
            ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_MIN_OUT_CAP, &out_len) == JANA_OK);
            ASSERT_TRUE((out_len < JANA_SHELL_MIN_OUT_CAP) && (out[out_len] == '\0'));
        }

        telem.trace_count = JANA_TRACE_SLOTS + 1U;
        ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_INVALID_ARG);
        telem.trace_count = 3U;
        telem.hm_hb_state = JANA_HB_MAX_STATES;
        ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_INVALID_ARG);
        telem.hm_hb_state = JANA_HB_ONLINE;
        telem.pwr_max_cstate = JANA_PWR_MAX_STATES;
        ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_INVALID_ARG);
        telem.pwr_max_cstate = JANA_PWR_C1E;
    }
}

static void test_ivshmem_ipc(void)
{
    static jana_ivshmem_wire_t wire;
    jana_ivshmem_msg_t msg = { .seq = 1ULL, .words = { 10ULL, 20ULL, 30ULL, 40ULL }, .msg_type = 1U, .payload_bytes = 32U };
    jana_ivshmem_msg_t rx = { 0 };
    uint32_t cnt = 0U;

    ASSERT_TRUE(jana_ivshmem_wire_init(NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_ivshmem_wire_init(&wire) == JANA_OK);
    ASSERT_TRUE(jana_ivshmem_wire_validate(NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_ivshmem_wire_validate(&wire) == JANA_OK);

    wire.magic = 0U;
    ASSERT_TRUE(jana_ivshmem_wire_validate(&wire) == JANA_ERR_NOT_INITIALIZED);
    wire.magic = JANA_IVSHMEM_IPC_MAGIC;
    wire.version = 99U;
    ASSERT_TRUE(jana_ivshmem_wire_validate(&wire) == JANA_ERR_NOT_INITIALIZED);
    wire.version = JANA_IVSHMEM_IPC_VERSION;
    wire.ring_slots = 1U;
    ASSERT_TRUE(jana_ivshmem_wire_validate(&wire) == JANA_ERR_NOT_INITIALIZED);
    wire.ring_slots = JANA_IVSHMEM_IPC_SLOTS;
    wire.msg_words = 1U;
    ASSERT_TRUE(jana_ivshmem_wire_validate(&wire) == JANA_ERR_NOT_INITIALIZED);
    wire.msg_words = JANA_IVSHMEM_IPC_WORDS;
    wire.rtos_ready = 0U;
    ASSERT_TRUE(jana_ivshmem_wire_validate(&wire) == JANA_ERR_NOT_INITIALIZED);
    wire.rtos_ready = 1U;
    wire.rtos_to_linux.head = JANA_IVSHMEM_IPC_SLOTS;
    ASSERT_TRUE(jana_ivshmem_wire_validate(&wire) == JANA_ERR_NOT_INITIALIZED);
    wire.rtos_to_linux.head = 0U;
    wire.linux_to_rtos.tail = JANA_IVSHMEM_IPC_SLOTS;
    ASSERT_TRUE(jana_ivshmem_wire_validate(&wire) == JANA_ERR_NOT_INITIALIZED);
    wire.linux_to_rtos.tail = 0U;

    ASSERT_TRUE(jana_ivshmem_ring_count(NULL, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &cnt) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_ivshmem_ring_count(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_ivshmem_ring_count(&wire, (jana_ivshmem_dir_t)99, &cnt) == JANA_ERR_INVALID_ARG);
    wire.magic = 0U;
    ASSERT_TRUE(jana_ivshmem_ring_count(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &cnt) == JANA_ERR_NOT_INITIALIZED);
    wire.magic = JANA_IVSHMEM_IPC_MAGIC;
    ASSERT_TRUE(jana_ivshmem_ring_count(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &cnt) == JANA_OK && cnt == 0U);
    ASSERT_TRUE(jana_ivshmem_ring_count(&wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS, &cnt) == JANA_OK && cnt == 0U);

    ASSERT_TRUE(jana_ivshmem_send(NULL, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &msg) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_ivshmem_send(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_ivshmem_send(&wire, (jana_ivshmem_dir_t)99, &msg) == JANA_ERR_INVALID_ARG);
    wire.magic = 0U;
    ASSERT_TRUE(jana_ivshmem_send(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &msg) == JANA_ERR_NOT_INITIALIZED);
    wire.magic = JANA_IVSHMEM_IPC_MAGIC;
    msg.payload_bytes = JANA_IVSHMEM_IPC_MAX_BYTES + 1U;
    ASSERT_TRUE(jana_ivshmem_send(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &msg) == JANA_ERR_INVALID_ARG);
    msg.payload_bytes = JANA_IVSHMEM_IPC_MAX_BYTES;

    ASSERT_TRUE(jana_ivshmem_recv(NULL, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &rx) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_ivshmem_recv(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_ivshmem_recv(&wire, (jana_ivshmem_dir_t)99, &rx) == JANA_ERR_INVALID_ARG);
    wire.magic = 0U;
    ASSERT_TRUE(jana_ivshmem_recv(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &rx) == JANA_ERR_NOT_INITIALIZED);
    wire.magic = JANA_IVSHMEM_IPC_MAGIC;
    ASSERT_TRUE(jana_ivshmem_recv(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &rx) == JANA_ERR_EMPTY);

    for (uint32_t i = 0U; i < JANA_IVSHMEM_IPC_CAPACITY; i++) {
        msg.seq = (uint64_t)i + 1ULL;
        ASSERT_TRUE(jana_ivshmem_send(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &msg) == JANA_OK);
    }
    ASSERT_TRUE(jana_ivshmem_send(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &msg) == JANA_ERR_OVERFLOW);
    ASSERT_TRUE(jana_ivshmem_ring_count(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &cnt) == JANA_OK && cnt == JANA_IVSHMEM_IPC_CAPACITY);
    for (uint32_t i = 0U; i < JANA_IVSHMEM_IPC_CAPACITY; i++) {
        ASSERT_TRUE(jana_ivshmem_recv(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &rx) == JANA_OK);
    }
    /* Force head < tail wraparound */
    for (uint32_t i = 0U; i < 4U; i++) {
        ASSERT_TRUE(jana_ivshmem_send(&wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS, &msg) == JANA_OK);
    }
    for (uint32_t i = 0U; i < 2U; i++) {
        ASSERT_TRUE(jana_ivshmem_recv(&wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS, &rx) == JANA_OK);
    }
    for (uint32_t i = 0U; i < 14U; i++) {
        ASSERT_TRUE(jana_ivshmem_send(&wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS, &msg) == JANA_OK);
    }
    ASSERT_TRUE(jana_ivshmem_ring_count(&wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS, &cnt) == JANA_OK && cnt == JANA_IVSHMEM_IPC_CAPACITY);
    for (uint32_t i = 0U; i < JANA_IVSHMEM_IPC_CAPACITY; i++) {
        ASSERT_TRUE(jana_ivshmem_recv(&wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS, &rx) == JANA_OK);
    }

    ASSERT_TRUE(jana_ivshmem_pulse_heartbeat(NULL) == JANA_ERR_NULL_PTR);
    wire.magic = 0U;
    ASSERT_TRUE(jana_ivshmem_pulse_heartbeat(&wire) == JANA_ERR_NOT_INITIALIZED);
    wire.magic = JANA_IVSHMEM_IPC_MAGIC;
    ASSERT_TRUE(jana_ivshmem_pulse_heartbeat(&wire) == JANA_OK && wire.rtos_heartbeat == 1ULL);
    wire.rtos_heartbeat = UINT64_MAX;
    ASSERT_TRUE(jana_ivshmem_pulse_heartbeat(&wire) == JANA_OK && wire.rtos_heartbeat == UINT64_MAX);
}

static void test_posix_ipc(void)
{
    static jana_ipc_table_t tbl;
    int32_t fd = -1;
    uint32_t slot = 0U;
    uint32_t off = 0U;
    int32_t mqd = -1;
    uint8_t msg[8] = { 1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U };
    uint8_t rx[16] = { 0 };
    size_t rx_len = 0U;
    uint32_t rx_prio = 0U;

    ASSERT_TRUE(jana_ipc_table_init(NULL) == -JANA_EINVAL);
    ASSERT_TRUE(jana_ipc_table_init(&tbl) == JANA_POSIX_OK);

    ASSERT_TRUE(jana_posix_shm_open(NULL, "/s0", JANA_O_CREAT | JANA_O_RDWR, 0ULL, &fd) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_open(&tbl, NULL, JANA_O_CREAT | JANA_O_RDWR, 0ULL, &fd) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_open(&tbl, "/s0", JANA_O_CREAT | JANA_O_RDWR, 0ULL, NULL) == -JANA_EINVAL);
    tbl.initialized = false;
    ASSERT_TRUE(jana_posix_shm_open(&tbl, "/s0", JANA_O_CREAT | JANA_O_RDWR, 0ULL, &fd) == -JANA_EINVAL);
    tbl.initialized = true;
    ASSERT_TRUE(jana_posix_shm_open(&tbl, "/s0", JANA_O_WRONLY, 0ULL, &fd) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_open(&tbl, "no_slash", JANA_O_CREAT | JANA_O_RDWR, 0ULL, &fd) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_open(&tbl, "/too_long_name_for_ipc_slot", JANA_O_CREAT | JANA_O_RDWR, 0ULL, &fd) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_open(&tbl, "/missing", JANA_O_RDONLY, 0ULL, &fd) == -JANA_ENOENT);

    ASSERT_TRUE(jana_posix_shm_open(&tbl, "/s0", JANA_O_CREAT | JANA_O_RDWR, 0ULL, &fd) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_shm_open(&tbl, "/s0", JANA_O_CREAT | JANA_O_EXCL | JANA_O_RDWR, 0ULL, &fd) == -JANA_EEXIST);
    ASSERT_TRUE(jana_posix_shm_open(&tbl, "/s0", JANA_O_CREAT | JANA_O_RDWR, 0ULL, &fd) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_shm_open(&tbl, "/s0", JANA_O_RDWR, 0ULL, &fd) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_shm_open(&tbl, "/s1", JANA_O_CREAT | JANA_O_RDONLY, 0x100000ULL, &fd) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_shm_open(&tbl, "/s2", JANA_O_CREAT | JANA_O_RDWR, 0ULL, &fd) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_shm_open(&tbl, "/s3", JANA_O_CREAT | JANA_O_RDWR, 0ULL, &fd) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_shm_open(&tbl, "/s4", JANA_O_CREAT | JANA_O_RDWR, 0ULL, &fd) == -JANA_ENOMEM);

    ASSERT_TRUE(jana_posix_shm_mmap(NULL, fd, 64U, JANA_PROT_READ, JANA_MAP_SHARED, 0U, &slot, &off) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, fd, 64U, JANA_PROT_READ, JANA_MAP_SHARED, 0U, NULL, &off) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, fd, 64U, JANA_PROT_READ, JANA_MAP_SHARED, 0U, &slot, NULL) == -JANA_EINVAL);
    tbl.initialized = false;
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, fd, 64U, JANA_PROT_READ, JANA_MAP_SHARED, 0U, &slot, &off) == -JANA_EINVAL);
    tbl.initialized = true;
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, 0, 64U, JANA_PROT_READ, JANA_MAP_SHARED, 0U, &slot, &off) == -JANA_EBADF);
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, JANA_POSIX_SHM_FD_BASE, 64U, JANA_PROT_WRITE | JANA_PROT_EXEC, JANA_MAP_SHARED, 0U, &slot, &off) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, JANA_POSIX_SHM_FD_BASE, 64U, 0x99U, JANA_MAP_SHARED, 0U, &slot, &off) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, JANA_POSIX_SHM_FD_BASE, 64U, JANA_PROT_READ, 99U, 0U, &slot, &off) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, JANA_POSIX_SHM_FD_BASE, 0U, JANA_PROT_READ, JANA_MAP_SHARED, 0U, &slot, &off) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, JANA_POSIX_SHM_FD_BASE, JANA_POSIX_SHM_SIZE + 1U, JANA_PROT_READ, JANA_MAP_SHARED, 0U, &slot, &off) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, JANA_POSIX_SHM_FD_BASE, JANA_POSIX_SHM_SIZE, JANA_PROT_READ, JANA_MAP_SHARED, 64U, &slot, &off) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, JANA_POSIX_SHM_FD_BASE + 1, 64U, JANA_PROT_WRITE, JANA_MAP_SHARED, 0U, &slot, &off) == -JANA_EACCES);
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, JANA_POSIX_SHM_FD_BASE, 64U, JANA_PROT_READ | JANA_PROT_WRITE, JANA_MAP_SHARED, 0U, &slot, &off) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, JANA_POSIX_SHM_FD_BASE, 64U, JANA_PROT_READ, JANA_MAP_PRIVATE, 0U, &slot, &off) == JANA_POSIX_OK);
    tbl.shm[0].map_count = UINT32_MAX;
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, JANA_POSIX_SHM_FD_BASE, 64U, JANA_PROT_READ, JANA_MAP_SHARED, 0U, &slot, &off) == JANA_POSIX_OK);
    tbl.shm[0].map_count = 1U;

    ASSERT_TRUE(jana_posix_shm_munmap(NULL, 0U, 64U) == -JANA_EINVAL);
    tbl.initialized = false;
    ASSERT_TRUE(jana_posix_shm_munmap(&tbl, 0U, 64U) == -JANA_EINVAL);
    tbl.initialized = true;
    ASSERT_TRUE(jana_posix_shm_munmap(&tbl, JANA_POSIX_MAX_SHM, 64U) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_munmap(&tbl, 0U, 0U) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_munmap(&tbl, 0U, JANA_POSIX_SHM_SIZE + 1U) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_munmap(&tbl, 1U, 64U) == -JANA_EINVAL);
    /* Munmap while still open leaves slot in_use */
    ASSERT_TRUE(jana_posix_shm_munmap(&tbl, 0U, 64U) == JANA_POSIX_OK);
    ASSERT_TRUE(tbl.shm[0].in_use && (tbl.shm[0].map_count == 0U));
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, JANA_POSIX_SHM_FD_BASE, 64U, JANA_PROT_READ, JANA_MAP_SHARED, 0U, &slot, &off) == JANA_POSIX_OK);

    ASSERT_TRUE(jana_posix_shm_close(NULL, JANA_POSIX_SHM_FD_BASE) == -JANA_EINVAL);
    tbl.initialized = false;
    ASSERT_TRUE(jana_posix_shm_close(&tbl, JANA_POSIX_SHM_FD_BASE) == -JANA_EINVAL);
    tbl.initialized = true;
    ASSERT_TRUE(jana_posix_shm_close(&tbl, 0) == -JANA_EBADF);
    ASSERT_TRUE(jana_posix_shm_close(&tbl, JANA_POSIX_SHM_FD_BASE) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_shm_close(&tbl, JANA_POSIX_SHM_FD_BASE) == -JANA_EBADF);
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, JANA_POSIX_SHM_FD_BASE, 64U, JANA_PROT_READ, JANA_MAP_SHARED, 0U, &slot, &off) == -JANA_EBADF);
    ASSERT_TRUE(jana_posix_shm_munmap(&tbl, 0U, 64U) == JANA_POSIX_OK);
    ASSERT_TRUE(!tbl.shm[0].in_use);
    ASSERT_TRUE(jana_posix_shm_munmap(&tbl, 0U, 64U) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_shm_mmap(&tbl, JANA_POSIX_SHM_FD_BASE, 64U, JANA_PROT_READ, JANA_MAP_SHARED, 0U, &slot, &off) == -JANA_EBADF);
    ASSERT_TRUE(jana_posix_shm_close(&tbl, JANA_POSIX_SHM_FD_BASE) == -JANA_EBADF);
    ASSERT_TRUE(jana_posix_shm_close(&tbl, JANA_POSIX_SHM_FD_BASE + 1) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_shm_close(&tbl, JANA_POSIX_SHM_FD_BASE + 2) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_shm_close(&tbl, JANA_POSIX_SHM_FD_BASE + 3) == JANA_POSIX_OK);

    /* Corrupted SHM descriptor invariants */
    ASSERT_TRUE(jana_posix_shm_open(&tbl, "/s0", JANA_O_CREAT | JANA_O_RDWR, 0ULL, &fd) == JANA_POSIX_OK);
    tbl.shm[0].size_bytes = 0U;
    ASSERT_TRUE(jana_posix_shm_close(&tbl, JANA_POSIX_SHM_FD_BASE) == -JANA_EINVAL);
    tbl.shm[0].size_bytes = JANA_POSIX_SHM_SIZE + 1U;
    ASSERT_TRUE(jana_posix_shm_close(&tbl, JANA_POSIX_SHM_FD_BASE) == -JANA_EINVAL);
    tbl.shm[0].size_bytes = JANA_POSIX_SHM_SIZE;
    tbl.shm[0].name_len = 0U;
    ASSERT_TRUE(jana_posix_shm_close(&tbl, JANA_POSIX_SHM_FD_BASE) == -JANA_EINVAL);
    tbl.shm[0].name_len = JANA_POSIX_IPC_NAME_MAX;
    ASSERT_TRUE(jana_posix_shm_close(&tbl, JANA_POSIX_SHM_FD_BASE) == -JANA_EINVAL);
    tbl.shm[0].name_len = 3U;
    ASSERT_TRUE(jana_posix_shm_close(&tbl, JANA_POSIX_SHM_FD_BASE) == JANA_POSIX_OK);

    /* Message queues */
    ASSERT_TRUE(jana_posix_mq_open(NULL, "/q0", JANA_O_CREAT | JANA_O_RDWR, 2U, 8U, &mqd) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_mq_open(&tbl, NULL, JANA_O_CREAT | JANA_O_RDWR, 2U, 8U, &mqd) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_mq_open(&tbl, "/q0", JANA_O_CREAT | JANA_O_RDWR, 2U, 8U, NULL) == -JANA_EINVAL);
    tbl.initialized = false;
    ASSERT_TRUE(jana_posix_mq_open(&tbl, "/q0", JANA_O_CREAT | JANA_O_RDWR, 2U, 8U, &mqd) == -JANA_EINVAL);
    tbl.initialized = true;
    ASSERT_TRUE(jana_posix_mq_open(&tbl, "/q0", 0U, 2U, 8U, &mqd) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_mq_open(&tbl, "bad", JANA_O_CREAT | JANA_O_RDWR, 2U, 8U, &mqd) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_mq_open(&tbl, "/q0", JANA_O_RDONLY, 2U, 8U, &mqd) == -JANA_ENOENT);
    ASSERT_TRUE(jana_posix_mq_open(&tbl, "/q0", JANA_O_CREAT | JANA_O_RDWR, 0U, 8U, &mqd) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_mq_open(&tbl, "/q0", JANA_O_CREAT | JANA_O_RDWR, JANA_POSIX_MQ_MAXMSG + 1U, 8U, &mqd) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_mq_open(&tbl, "/q0", JANA_O_CREAT | JANA_O_RDWR, 2U, 0U, &mqd) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_mq_open(&tbl, "/q0", JANA_O_CREAT | JANA_O_RDWR, 2U, JANA_POSIX_MQ_MSGSIZE + 1U, &mqd) == -JANA_EINVAL);

    ASSERT_TRUE(jana_posix_mq_open(&tbl, "/q0", JANA_O_CREAT | JANA_O_RDWR, 2U, 8U, &mqd) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_mq_open(&tbl, "/q0", JANA_O_CREAT | JANA_O_EXCL | JANA_O_RDWR, 2U, 8U, &mqd) == -JANA_EEXIST);
    ASSERT_TRUE(jana_posix_mq_open(&tbl, "/q0", JANA_O_CREAT | JANA_O_RDWR, 2U, 8U, &mqd) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_mq_open(&tbl, "/q0", JANA_O_RDWR, 2U, 8U, &mqd) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_mq_open(&tbl, "/q1", JANA_O_CREAT | JANA_O_RDONLY, 2U, 8U, &mqd) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_mq_open(&tbl, "/q2", JANA_O_CREAT | JANA_O_WRONLY, 2U, 8U, &mqd) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_mq_open(&tbl, "/q3", JANA_O_CREAT | JANA_O_RDWR, 8U, 16U, &mqd) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_mq_open(&tbl, "/q4", JANA_O_CREAT | JANA_O_RDWR, 2U, 8U, &mqd) == -JANA_ENOMEM);

    ASSERT_TRUE(jana_posix_mq_send(NULL, JANA_POSIX_MQD_BASE, msg, 8U, 1U) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_mq_send(&tbl, JANA_POSIX_MQD_BASE, NULL, 8U, 1U) == -JANA_EINVAL);
    tbl.initialized = false;
    ASSERT_TRUE(jana_posix_mq_send(&tbl, JANA_POSIX_MQD_BASE, msg, 8U, 1U) == -JANA_EINVAL);
    tbl.initialized = true;
    ASSERT_TRUE(jana_posix_mq_send(&tbl, 0, msg, 8U, 1U) == -JANA_EBADF);
    ASSERT_TRUE(jana_posix_mq_send(&tbl, JANA_POSIX_MQD_BASE + 1, msg, 8U, 1U) == -JANA_EACCES);
    ASSERT_TRUE(jana_posix_mq_send(&tbl, JANA_POSIX_MQD_BASE, msg, 9U, 1U) == -JANA_EMSGSIZE);
    ASSERT_TRUE(jana_posix_mq_send(&tbl, JANA_POSIX_MQD_BASE, msg, 8U, 1U) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_mq_send(&tbl, JANA_POSIX_MQD_BASE, msg, 8U, 2U) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_mq_send(&tbl, JANA_POSIX_MQD_BASE, msg, 8U, 3U) == -JANA_EAGAIN);

    ASSERT_TRUE(jana_posix_mq_receive(NULL, JANA_POSIX_MQD_BASE, rx, 16U, &rx_len, &rx_prio) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_mq_receive(&tbl, JANA_POSIX_MQD_BASE, NULL, 16U, &rx_len, &rx_prio) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_mq_receive(&tbl, JANA_POSIX_MQD_BASE, rx, 16U, NULL, &rx_prio) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_mq_receive(&tbl, JANA_POSIX_MQD_BASE, rx, 16U, &rx_len, NULL) == -JANA_EINVAL);
    tbl.initialized = false;
    ASSERT_TRUE(jana_posix_mq_receive(&tbl, JANA_POSIX_MQD_BASE, rx, 16U, &rx_len, &rx_prio) == -JANA_EINVAL);
    tbl.initialized = true;
    ASSERT_TRUE(jana_posix_mq_receive(&tbl, 0, rx, 16U, &rx_len, &rx_prio) == -JANA_EBADF);
    ASSERT_TRUE(jana_posix_mq_receive(&tbl, JANA_POSIX_MQD_BASE + 2, rx, 16U, &rx_len, &rx_prio) == -JANA_EACCES);
    ASSERT_TRUE(jana_posix_mq_receive(&tbl, JANA_POSIX_MQD_BASE, rx, 4U, &rx_len, &rx_prio) == -JANA_EMSGSIZE);
    ASSERT_TRUE(jana_posix_mq_receive(&tbl, JANA_POSIX_MQD_BASE, rx, 16U, &rx_len, &rx_prio) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_mq_receive(&tbl, JANA_POSIX_MQD_BASE, rx, 16U, &rx_len, &rx_prio) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_mq_receive(&tbl, JANA_POSIX_MQD_BASE, rx, 16U, &rx_len, &rx_prio) == -JANA_EAGAIN);

    /* Exercise circular wrap-around (head < tail) inside jana_posix_mq_send */
    for (uint32_t i = 0U; i < 6U; i++) {
        msg[0] = (uint8_t)i;
        ASSERT_TRUE(jana_posix_mq_send(&tbl, JANA_POSIX_MQD_BASE + 3, msg, 4U, i) == JANA_POSIX_OK);
    }
    for (uint32_t i = 0U; i < 4U; i++) {
        ASSERT_TRUE(jana_posix_mq_receive(&tbl, JANA_POSIX_MQD_BASE + 3, rx, 16U, &rx_len, &rx_prio) == JANA_POSIX_OK);
        ASSERT_TRUE((rx[0] == (uint8_t)i) && (rx_prio == i));
    }
    /* Now tail=4, head=6; sending 6 more wraps head through 0..3 (< tail) */
    for (uint32_t i = 6U; i < 12U; i++) {
        msg[0] = (uint8_t)i;
        ASSERT_TRUE(jana_posix_mq_send(&tbl, JANA_POSIX_MQD_BASE + 3, msg, 4U, i) == JANA_POSIX_OK);
    }
    ASSERT_TRUE(jana_posix_mq_send(&tbl, JANA_POSIX_MQD_BASE + 3, msg, 4U, 99U) == -JANA_EAGAIN);
    for (uint32_t i = 4U; i < 12U; i++) {
        ASSERT_TRUE(jana_posix_mq_receive(&tbl, JANA_POSIX_MQD_BASE + 3, rx, 16U, &rx_len, &rx_prio) == JANA_POSIX_OK);
        ASSERT_TRUE((rx[0] == (uint8_t)i) && (rx_prio == i));
    }
    msg[0] = 1U;
    {
        static uint8_t big_rx[512];
        ASSERT_TRUE(jana_posix_mq_send(&tbl, JANA_POSIX_MQD_BASE + 3, msg, 4U, 7U) == JANA_POSIX_OK);
        ASSERT_TRUE(jana_posix_mq_receive(&tbl, JANA_POSIX_MQD_BASE + 3, big_rx, sizeof(big_rx), &rx_len, &rx_prio) == JANA_POSIX_OK);
        ASSERT_TRUE((rx_len == 4U) && (rx_prio == 7U) && (big_rx[0] == 1U) && (big_rx[3] == 4U));
    }
    ASSERT_TRUE(jana_posix_mq_send(&tbl, JANA_POSIX_MQD_BASE + 3, msg, 4U, 9U) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_mq_send(&tbl, JANA_POSIX_MQD_BASE + 3, msg, 4U, 9U) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_mq_receive(&tbl, JANA_POSIX_MQD_BASE + 3, rx, 16U, &rx_len, &rx_prio) == JANA_POSIX_OK);
    tbl.mq_slots[3].slots[tbl.mq[3].tail].len = 99U;
    ASSERT_TRUE(jana_posix_mq_receive(&tbl, JANA_POSIX_MQD_BASE + 3, rx, 16U, &rx_len, &rx_prio) == -JANA_EINVAL);
    tbl.mq_slots[3].slots[tbl.mq[3].tail].len = 4U;

    /* Corrupted MQ descriptor invariants */
    tbl.mq[0].head = JANA_POSIX_MQ_SLOTS;
    ASSERT_TRUE(jana_posix_mq_close(&tbl, JANA_POSIX_MQD_BASE) == -JANA_EINVAL);
    tbl.mq[0].head = 0U;
    tbl.mq[0].tail = JANA_POSIX_MQ_SLOTS;
    ASSERT_TRUE(jana_posix_mq_close(&tbl, JANA_POSIX_MQD_BASE) == -JANA_EINVAL);
    tbl.mq[0].tail = 0U;
    tbl.mq[0].maxmsg = 0U;
    ASSERT_TRUE(jana_posix_mq_close(&tbl, JANA_POSIX_MQD_BASE) == -JANA_EINVAL);
    tbl.mq[0].maxmsg = JANA_POSIX_MQ_MAXMSG + 1U;
    ASSERT_TRUE(jana_posix_mq_close(&tbl, JANA_POSIX_MQD_BASE) == -JANA_EINVAL);
    tbl.mq[0].maxmsg = 2U;
    tbl.mq[0].msgsize = 0U;
    ASSERT_TRUE(jana_posix_mq_close(&tbl, JANA_POSIX_MQD_BASE) == -JANA_EINVAL);
    tbl.mq[0].msgsize = JANA_POSIX_MQ_MSGSIZE + 1U;
    ASSERT_TRUE(jana_posix_mq_close(&tbl, JANA_POSIX_MQD_BASE) == -JANA_EINVAL);
    tbl.mq[0].msgsize = 8U;
    tbl.mq[0].name_len = 0U;
    ASSERT_TRUE(jana_posix_mq_close(&tbl, JANA_POSIX_MQD_BASE) == -JANA_EINVAL);
    tbl.mq[0].name_len = JANA_POSIX_IPC_NAME_MAX;
    ASSERT_TRUE(jana_posix_mq_close(&tbl, JANA_POSIX_MQD_BASE) == -JANA_EINVAL);
    tbl.mq[0].name_len = 3U;

    /* Open == false while in_use == true (artificial corrupted close/send/recv) */
    tbl.mq[0].open = false;
    ASSERT_TRUE(jana_posix_mq_send(&tbl, JANA_POSIX_MQD_BASE, msg, 8U, 1U) == -JANA_EBADF);
    ASSERT_TRUE(jana_posix_mq_receive(&tbl, JANA_POSIX_MQD_BASE, rx, 16U, &rx_len, &rx_prio) == -JANA_EBADF);
    ASSERT_TRUE(jana_posix_mq_close(&tbl, JANA_POSIX_MQD_BASE) == -JANA_EBADF);
    tbl.mq[0].open = true;

    ASSERT_TRUE(jana_posix_mq_close(NULL, JANA_POSIX_MQD_BASE) == -JANA_EINVAL);
    tbl.initialized = false;
    ASSERT_TRUE(jana_posix_mq_close(&tbl, JANA_POSIX_MQD_BASE) == -JANA_EINVAL);
    tbl.initialized = true;
    ASSERT_TRUE(jana_posix_mq_close(&tbl, 0) == -JANA_EBADF);
    ASSERT_TRUE(jana_posix_mq_close(&tbl, JANA_POSIX_MQD_BASE) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_mq_close(&tbl, JANA_POSIX_MQD_BASE) == -JANA_EBADF);
    ASSERT_TRUE(jana_posix_mq_send(&tbl, JANA_POSIX_MQD_BASE, msg, 8U, 1U) == -JANA_EBADF);
    ASSERT_TRUE(jana_posix_mq_receive(&tbl, JANA_POSIX_MQD_BASE, rx, 16U, &rx_len, &rx_prio) == -JANA_EBADF);
    ASSERT_TRUE(jana_posix_mq_close(&tbl, JANA_POSIX_MQD_BASE + 1) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_mq_close(&tbl, JANA_POSIX_MQD_BASE + 2) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_mq_close(&tbl, JANA_POSIX_MQD_BASE + 3) == JANA_POSIX_OK);
}

static void test_slot_loader(void)
{
    static jana_slot_table_t tbl;
    static jana_elf64_image_t img;
    static uint8_t raw[288] = { 0 };
    size_t rlen = (size_t)JANA_ELF_EHDR_SIZE + (2U * (size_t)JANA_ELF_PHDR_SIZE);

    ASSERT_TRUE(jana_slot_table_init(NULL, 4U, JANA_MODE_OPERATIONAL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_slot_table_init(&tbl, 0U, JANA_MODE_OPERATIONAL) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_slot_table_init(&tbl, JANA_MAX_PARTITIONS + 1U, JANA_MODE_OPERATIONAL) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_slot_table_init(&tbl, 4U, 99U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_slot_table_init(&tbl, 4U, JANA_MODE_OPERATIONAL) == JANA_OK);

    ASSERT_TRUE(jana_slot_set_mode(NULL, JANA_MODE_MAINTENANCE) == JANA_ERR_NULL_PTR);
    tbl.initialized = false;
    ASSERT_TRUE(jana_slot_set_mode(&tbl, JANA_MODE_MAINTENANCE) == JANA_ERR_NOT_INITIALIZED);
    tbl.initialized = true;
    ASSERT_TRUE(jana_slot_set_mode(&tbl, 99U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_slot_compute_integrity(NULL) == 0ULL);

    ASSERT_TRUE(jana_slot_parse_elf64(NULL, rlen, 1ULL, &img) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_slot_parse_elf64(raw, 16U, 1ULL, &img) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_slot_parse_elf64(raw, rlen, 1ULL, &img) == JANA_ERR_INVALID_ARG);

    raw[0] = 0x7FU; raw[1] = 'E'; raw[2] = 'L'; raw[3] = 'F';
    raw[4] = (uint8_t)JANA_ELF_CLASS64;
    raw[5] = (uint8_t)JANA_ELF_DATA2LSB;
    raw[16] = (uint8_t)JANA_ELF_ET_EXEC;
    raw[18] = (uint8_t)JANA_ELF_EM_X86_64;
    raw[24] = 0x00U; raw[25] = 0x01U; raw[27] = 0x04U;
    raw[32] = (uint8_t)JANA_ELF_EHDR_SIZE;
    raw[52] = (uint8_t)JANA_ELF_EHDR_SIZE;
    raw[54] = (uint8_t)JANA_ELF_PHDR_SIZE;
    raw[56] = 2U;
    raw[64] = 1U; raw[68] = (uint8_t)(JANA_ELF_PF_R | JANA_ELF_PF_X);
    raw[80 + 3] = 0x04U; raw[96 + 1] = 0x10U; raw[104 + 1] = 0x10U;
    raw[120] = 1U; raw[124] = (uint8_t)(JANA_ELF_PF_R | JANA_ELF_PF_W);
    raw[136 + 2] = 0x01U; raw[136 + 3] = 0x04U;
    raw[152 + 1] = 0x10U; raw[160 + 1] = 0x20U;
    ASSERT_TRUE(jana_slot_parse_elf64(raw, rlen, 1ULL, &img) == JANA_OK);
    img.integrity_tag = jana_slot_compute_integrity(&img);

    /* Corrupted table slot detection */
    tbl.slots[0].slot_id = 99U;
    ASSERT_TRUE(jana_slot_set_mode(&tbl, JANA_MODE_MAINTENANCE) == JANA_ERR_NOT_INITIALIZED);
    tbl.slots[0].slot_id = 0U;
    tbl.slots[0].state = 99U;
    ASSERT_TRUE(jana_slot_set_mode(&tbl, JANA_MODE_MAINTENANCE) == JANA_ERR_NOT_INITIALIZED);
    tbl.slots[0].state = JANA_SLOT_EMPTY;
    tbl.slots[0].ipc_cap_mask = 1U;
    ASSERT_TRUE(jana_slot_set_mode(&tbl, JANA_MODE_MAINTENANCE) == JANA_ERR_NOT_INITIALIZED);
    tbl.slots[0].ipc_cap_mask = 0U;

    /* ELF64 header rejection branches (parse_elf64) */
    raw[4] = 1U;
    ASSERT_TRUE(jana_slot_parse_elf64(raw, rlen, 1ULL, &img) == JANA_ERR_INVALID_ARG);
    raw[4] = (uint8_t)JANA_ELF_CLASS64;
    raw[5] = 2U;
    ASSERT_TRUE(jana_slot_parse_elf64(raw, rlen, 1ULL, &img) == JANA_ERR_INVALID_ARG);
    raw[5] = (uint8_t)JANA_ELF_DATA2LSB;
    raw[52] = 32U;
    ASSERT_TRUE(jana_slot_parse_elf64(raw, rlen, 1ULL, &img) == JANA_ERR_INVALID_ARG);
    raw[52] = (uint8_t)JANA_ELF_EHDR_SIZE;
    raw[56] = 0U;
    ASSERT_TRUE(jana_slot_parse_elf64(raw, rlen, 1ULL, &img) == JANA_ERR_INVALID_ARG);
    raw[56] = 5U;
    ASSERT_TRUE(jana_slot_parse_elf64(raw, rlen, 1ULL, &img) == JANA_ERR_INVALID_ARG);
    raw[56] = 2U;
    raw[32] = 0U;
    ASSERT_TRUE(jana_slot_parse_elf64(raw, rlen, 1ULL, &img) == JANA_ERR_INVALID_ARG);
    raw[32] = (uint8_t)JANA_ELF_EHDR_SIZE;
    ASSERT_TRUE(jana_slot_parse_elf64(raw, 80U, 1ULL, &img) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_slot_parse_elf64(raw, rlen, 1ULL, &img) == JANA_OK);
    img.integrity_tag = jana_slot_compute_integrity(&img);

    /* Image fit & compute_integrity edge branches */
    img.elf_type = 1U;
    ASSERT_TRUE(jana_slot_validate_image_fit(&tbl.slots[0], &img) == JANA_ERR_INVALID_ARG);
    img.elf_type = (uint16_t)JANA_ELF_ET_EXEC;
    img.machine = 3U;
    ASSERT_TRUE(jana_slot_validate_image_fit(&tbl.slots[0], &img) == JANA_ERR_INVALID_ARG);
    img.machine = (uint16_t)JANA_ELF_EM_X86_64;

    /* Image fit & compute_integrity edge branches */
    img.phnum = 99U;
    ASSERT_TRUE(jana_slot_compute_integrity(&img) != 0ULL);
    ASSERT_TRUE(jana_slot_validate_image_fit(&tbl.slots[0], &img) == JANA_ERR_INVALID_ARG);
    img.phnum = 2U;
    tbl.slots[0].phys_size = 0ULL;
    ASSERT_TRUE(jana_slot_validate_image_fit(&tbl.slots[0], &img) == JANA_ERR_INVALID_ARG);
    tbl.slots[0].phys_size = JANA_SLOT_PHYS_WINDOW;
    img.integrity_tag = 0ULL;
    ASSERT_TRUE(jana_slot_validate_image_fit(&tbl.slots[0], &img) == JANA_ERR_INVALID_ARG);
    img.integrity_tag = jana_slot_compute_integrity(&img);
    img.phdrs[0].p_type = 0U;
    img.integrity_tag = jana_slot_compute_integrity(&img);
    ASSERT_TRUE(jana_slot_validate_image_fit(&tbl.slots[0], &img) == JANA_ERR_INVALID_ARG);
    img.phdrs[0].p_type = JANA_ELF_PT_LOAD;
    img.phdrs[0].flags = 0U;
    img.integrity_tag = jana_slot_compute_integrity(&img);
    ASSERT_TRUE(jana_slot_validate_image_fit(&tbl.slots[0], &img) == JANA_ERR_INVALID_ARG);
    img.phdrs[0].flags = (uint32_t)(JANA_ELF_PF_R | JANA_ELF_PF_X);
    img.phdrs[0].memsz = 0ULL;
    img.integrity_tag = jana_slot_compute_integrity(&img);
    ASSERT_TRUE(jana_slot_validate_image_fit(&tbl.slots[0], &img) == JANA_ERR_INVALID_ARG);
    img.phdrs[0].memsz = 0x1000ULL;
    img.phdrs[0].vaddr = 0x01000000ULL;
    img.integrity_tag = jana_slot_compute_integrity(&img);
    ASSERT_TRUE(jana_slot_validate_image_fit(&tbl.slots[0], &img) == JANA_ERR_INVALID_ARG);
    img.phdrs[0].vaddr = JANA_SLOT_PHYS_START;
    img.entry_vaddr = JANA_SLOT_PHYS_START + 0x5000ULL;
    img.integrity_tag = jana_slot_compute_integrity(&img);
    ASSERT_TRUE(jana_slot_validate_image_fit(&tbl.slots[0], &img) == JANA_ERR_INVALID_ARG);
    img.entry_vaddr = JANA_SLOT_PHYS_START + 0x100ULL;
    img.integrity_tag = jana_slot_compute_integrity(&img);

    ASSERT_TRUE(jana_slot_validate_image_fit(NULL, &img) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_slot_validate_image_fit(&tbl.slots[0], &img) == JANA_OK);

    /* Overlapping byte range & same-page W^X conflict rejection */
    {
        uint64_t saved_vaddr = img.phdrs[1].vaddr;
        uint32_t saved_flags = img.phdrs[1].flags;
        uint64_t saved_filesz0 = img.phdrs[0].filesz;
        uint64_t saved_memsz0 = img.phdrs[0].memsz;
        uint64_t saved_filesz1 = img.phdrs[1].filesz;
        uint64_t saved_memsz1 = img.phdrs[1].memsz;

        img.phdrs[0].filesz = 0x2000ULL;
        img.phdrs[0].memsz = 0x2000ULL;
        img.phdrs[1].vaddr = JANA_SLOT_PHYS_START + 0x1000ULL;
        img.integrity_tag = jana_slot_compute_integrity(&img);
        ASSERT_TRUE(jana_slot_validate_image_fit(&tbl.slots[0], &img) == JANA_ERR_INVALID_ARG);

        /* Byte-disjoint RX + RW on the same 4 KiB page violates page-level W^X */
        img.phdrs[0].filesz = 0x800ULL;
        img.phdrs[0].memsz = 0x800ULL;
        img.phdrs[1].vaddr = JANA_SLOT_PHYS_START + 0x800ULL;
        img.phdrs[1].filesz = 0x800ULL;
        img.phdrs[1].memsz = 0x800ULL;
        img.integrity_tag = jana_slot_compute_integrity(&img);
        ASSERT_TRUE(jana_slot_validate_image_fit(&tbl.slots[0], &img) == JANA_ERR_INVALID_ARG);

        /* Byte-disjoint RX + R-only on the same 4 KiB page is W^X-safe */
        img.phdrs[1].flags = JANA_ELF_PF_R;
        img.integrity_tag = jana_slot_compute_integrity(&img);
        ASSERT_TRUE(jana_slot_validate_image_fit(&tbl.slots[0], &img) == JANA_OK);

        img.phdrs[0].filesz = saved_filesz0;
        img.phdrs[0].memsz = saved_memsz0;
        img.phdrs[1].vaddr = saved_vaddr;
        img.phdrs[1].flags = saved_flags;
        img.phdrs[1].filesz = saved_filesz1;
        img.phdrs[1].memsz = saved_memsz1;
        img.integrity_tag = jana_slot_compute_integrity(&img);
    }

    img.phdrs[0].flags = (uint32_t)(JANA_ELF_PF_R | JANA_ELF_PF_W | JANA_ELF_PF_X);
    img.integrity_tag = jana_slot_compute_integrity(&img);
    ASSERT_TRUE(jana_slot_validate_image_fit(&tbl.slots[0], &img) == JANA_ERR_INVALID_ARG);
    img.phdrs[0].flags = (uint32_t)(JANA_ELF_PF_R | JANA_ELF_PF_X);
    img.integrity_tag = jana_slot_compute_integrity(&img);

    ASSERT_TRUE(jana_slot_install(NULL, 0U, &img, JANA_CAP_READ) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_slot_start(NULL, 0U) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_slot_stop(NULL, 0U) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_slot_uninstall(NULL, 0U) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_slot_install(&tbl, 0U, &img, JANA_CAP_READ) == JANA_ERR_DENIED);
    ASSERT_TRUE(jana_slot_start(&tbl, 0U) == JANA_ERR_DENIED);
    ASSERT_TRUE(jana_slot_stop(&tbl, 0U) == JANA_ERR_DENIED);
    ASSERT_TRUE(jana_slot_uninstall(&tbl, 0U) == JANA_ERR_DENIED);

    ASSERT_TRUE(jana_slot_set_mode(&tbl, JANA_MODE_MAINTENANCE) == JANA_OK);
    ASSERT_TRUE(jana_slot_install(&tbl, 9U, &img, JANA_CAP_READ) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_slot_start(&tbl, 9U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_slot_stop(&tbl, 9U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_slot_uninstall(&tbl, 9U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_slot_uninstall(&tbl, 0U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_slot_start(&tbl, 0U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_slot_install(&tbl, 0U, &img, JANA_CAP_READ | JANA_CAP_WRITE) == JANA_OK);
    ASSERT_TRUE(jana_slot_install(&tbl, 0U, &img, JANA_CAP_READ) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_slot_stop(&tbl, 0U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_slot_start(&tbl, 0U) == JANA_OK);
    ASSERT_TRUE(jana_slot_start(&tbl, 0U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_slot_stop(&tbl, 0U) == JANA_OK);
    ASSERT_TRUE(jana_slot_uninstall(&tbl, 0U) == JANA_OK);
    ASSERT_TRUE((tbl.slots[0].state == JANA_SLOT_EMPTY) &&
                tbl.slots[0].quiesced &&
                (tbl.slots[0].ipc_cap_mask == 0U) &&
                (tbl.slots[0].scrub_count == 1U) &&
                (tbl.backing[0].ram_words[0] == 0ULL) &&
                (tbl.backing[0].pml4_entries[0] == 0ULL) &&
                (tbl.backing[0].saved_regs[0] == 0ULL));
    tbl.initialized = false;
    ASSERT_TRUE(jana_slot_install(&tbl, 0U, &img, JANA_CAP_READ) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_slot_start(&tbl, 0U) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_slot_stop(&tbl, 0U) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_slot_uninstall(&tbl, 0U) == JANA_ERR_NOT_INITIALIZED);
}

static jana_hm_config_t make_valid_hm_cfg(void)
{
    jana_hm_config_t cfg = { 0 };
    cfg.num_partitions = 3U;
    for (uint32_t p = 0U; p < 3U; p++) {
        for (uint32_t f = 0U; f < JANA_HM_MAX_FAULT_CLASSES; f++) {
            cfg.policies[p].actions[f] = JANA_HM_ACT_RESTART_PART;
        }
    }
    cfg.policies[0].actions[JANA_HM_FAULT_DE] = JANA_HM_ACT_IGNORE;
    cfg.policies[1].actions[JANA_HM_FAULT_GP] = JANA_HM_ACT_STOP_PART;
    cfg.policies[2].actions[JANA_HM_FAULT_DF] = JANA_HM_ACT_SAFE_MODE;
    cfg.policies[2].actions[JANA_HM_FAULT_LINUX_HB_LOSS] = JANA_HM_ACT_STOP_PART;
    return cfg;
}

static void test_health_monitor(void)
{
    static jana_hm_config_t cfg;
    static jana_hm_state_t hm;
    static jana_hm_hb_t hb;
    jana_hm_trace_entry_t tr_entry = { 0 };
    uint32_t action = 0U;
    uint32_t hb_state = 0U;

    cfg = make_valid_hm_cfg();

    ASSERT_TRUE(jana_hm_validate_config(NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_hm_init(NULL, &cfg) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_hm_init(&hm, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_hm_trace_push(NULL, 0U, 0U, 0U, 0ULL, 0ULL, 1ULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_hm_trace_read(NULL, 0U, &tr_entry) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_hm_trace_read(&hm.trace, 0U, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_hm_report_fault(NULL, 0U, 0U, 0ULL, 0ULL, 1ULL, &action) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_hm_report_fault(&hm, 0U, 0U, 0ULL, 0ULL, 1ULL, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_hm_recover_partition(NULL, 0U) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_hm_hb_init(NULL, 2U, 2U) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_hm_hb_feed(NULL, 1ULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_hm_hb_tick(NULL, &hm, 2U, 1ULL, &hb_state) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_hm_hb_tick(&hb, NULL, 2U, 1ULL, &hb_state) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_hm_hb_tick(&hb, &hm, 2U, 1ULL, NULL) == JANA_ERR_NULL_PTR);

    ASSERT_TRUE(jana_hm_report_fault(&hm, 0U, 0U, 0ULL, 0ULL, 1ULL, &action) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_hm_recover_partition(&hm, 0U) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_hm_hb_feed(&hb, 1ULL) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_hm_hb_tick(&hb, &hm, 2U, 1ULL, &hb_state) == JANA_ERR_NOT_INITIALIZED);

    cfg.num_partitions = 0U;
    ASSERT_TRUE(jana_hm_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.num_partitions = JANA_MAX_PARTITIONS + 1U;
    ASSERT_TRUE(jana_hm_init(&hm, &cfg) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(hm.initialized == false);
    cfg = make_valid_hm_cfg();
    cfg.policies[1].actions[0] = JANA_HM_MAX_ACTIONS;
    ASSERT_TRUE(jana_hm_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_hm_cfg();

    ASSERT_TRUE(jana_hm_init(&hm, &cfg) == JANA_OK);
    ASSERT_TRUE(jana_hm_report_fault(&hm, 3U, JANA_HM_FAULT_DE, 0ULL, 0ULL, 1ULL, &action) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_hm_report_fault(&hm, 0U, JANA_HM_MAX_FAULT_CLASSES, 0ULL, 0ULL, 1ULL, &action) == JANA_ERR_INVALID_ARG);

    /* IGNORE policy keeps HEALTHY and leaves sibling partitions untouched */
    ASSERT_TRUE(jana_hm_report_fault(&hm, 0U, JANA_HM_FAULT_DE, 0x100ULL, 0ULL, 10ULL, &action) == JANA_OK);
    ASSERT_TRUE((action == JANA_HM_ACT_IGNORE) && (hm.parts[0].state == JANA_HM_STATE_HEALTHY));
    ASSERT_TRUE((hm.parts[1].fault_count == 0U) && (hm.parts[2].fault_count == 0U));

    /* RESTART_PART -> RESTARTING -> recover -> HEALTHY */
    ASSERT_TRUE(jana_hm_recover_partition(&hm, 0U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_hm_recover_partition(&hm, 3U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_hm_report_fault(&hm, 0U, JANA_HM_FAULT_UD, 0x200ULL, 0ULL, 20ULL, &action) == JANA_OK);
    ASSERT_TRUE((action == JANA_HM_ACT_RESTART_PART) && (hm.parts[0].state == JANA_HM_STATE_RESTARTING));
    ASSERT_TRUE((hm.parts[1].state == JANA_HM_STATE_HEALTHY) && (hm.parts[1].fault_count == 0U));
    ASSERT_TRUE(jana_hm_recover_partition(&hm, 0U) == JANA_OK);
    ASSERT_TRUE((hm.parts[0].state == JANA_HM_STATE_HEALTHY) && (hm.parts[0].restart_count == 1U));

    /* STOP_PART -> STOPPED -> recover -> HEALTHY */
    ASSERT_TRUE(jana_hm_report_fault(&hm, 1U, JANA_HM_FAULT_GP, 0x300ULL, 0x10ULL, 30ULL, &action) == JANA_OK);
    ASSERT_TRUE((action == JANA_HM_ACT_STOP_PART) && (hm.parts[1].state == JANA_HM_STATE_STOPPED));
    ASSERT_TRUE(jana_hm_recover_partition(&hm, 1U) == JANA_OK);
    ASSERT_TRUE(hm.parts[1].state == JANA_HM_STATE_HEALTHY);

    /* Saturation of fault_count and restart_count */
    hm.parts[0].fault_count = UINT32_MAX;
    hm.parts[0].restart_count = UINT32_MAX;
    ASSERT_TRUE(jana_hm_report_fault(&hm, 0U, JANA_HM_FAULT_UD, 0x200ULL, 0ULL, 31ULL, &action) == JANA_OK);
    ASSERT_TRUE(hm.parts[0].fault_count == UINT32_MAX);
    ASSERT_TRUE(jana_hm_recover_partition(&hm, 0U) == JANA_OK);
    ASSERT_TRUE(hm.parts[0].restart_count == UINT32_MAX);

    /* Trace ring fill + wraparound + saturation */
    for (uint32_t i = 0U; i < JANA_TRACE_SLOTS; i++) {
        ASSERT_TRUE(jana_hm_trace_push(&hm.trace, 0U, JANA_HM_FAULT_PF, JANA_HM_ACT_IGNORE,
                                       0x400ULL + (uint64_t)i, 0ULL, 40ULL + (uint64_t)i) == JANA_OK);
    }
    ASSERT_TRUE(hm.trace.count == JANA_TRACE_SLOTS);
    ASSERT_TRUE(jana_hm_trace_read(&hm.trace, 0U, &tr_entry) == JANA_OK);
    ASSERT_TRUE(jana_hm_trace_read(&hm.trace, JANA_TRACE_SLOTS, &tr_entry) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_hm_trace_push(&hm.trace, JANA_MAX_PARTITIONS, 0U, 0U, 0ULL, 0ULL, 0ULL) == JANA_ERR_INVALID_ARG);
    hm.trace.total_events = UINT32_MAX;
    ASSERT_TRUE(jana_hm_trace_push(&hm.trace, 0U, 0U, 0U, 0ULL, 0ULL, 60ULL) == JANA_OK);
    ASSERT_TRUE(hm.trace.total_events == UINT32_MAX);

    /* Trace read before full + corrupted trace detection */
    ASSERT_TRUE(jana_hm_init(&hm, &cfg) == JANA_OK);
    ASSERT_TRUE(jana_hm_trace_push(&hm.trace, 0U, 0U, 0U, 1ULL, 0ULL, 1ULL) == JANA_OK);
    ASSERT_TRUE(jana_hm_trace_read(&hm.trace, 0U, &tr_entry) == JANA_OK && tr_entry.rip == 1ULL);
    hm.trace.write_idx = JANA_TRACE_SLOTS;
    ASSERT_TRUE(jana_hm_trace_push(&hm.trace, 0U, 0U, 0U, 0ULL, 0ULL, 0ULL) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_hm_trace_read(&hm.trace, 0U, &tr_entry) == JANA_ERR_NOT_INITIALIZED);
    hm.trace.write_idx = 2U;
    ASSERT_TRUE(jana_hm_trace_push(&hm.trace, 0U, 0U, 0U, 0ULL, 0ULL, 0ULL) == JANA_ERR_NOT_INITIALIZED);

    /* Corrupted hm state checks */
    ASSERT_TRUE(jana_hm_init(&hm, &cfg) == JANA_OK);
    hm.parts[0].state = JANA_HM_MAX_STATES;
    ASSERT_TRUE(jana_hm_report_fault(&hm, 0U, 0U, 0ULL, 0ULL, 0ULL, &action) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_hm_init(&hm, &cfg) == JANA_OK);
    hm.policies[0].actions[0] = JANA_HM_MAX_ACTIONS;
    ASSERT_TRUE(jana_hm_report_fault(&hm, 0U, 0U, 0ULL, 0ULL, 0ULL, &action) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_hm_init(&hm, &cfg) == JANA_OK);

    /* Heartbeat monitor: ONLINE -> LOST -> feed -> ONLINE -> LOST -> SAFE_DEGRADED */
    ASSERT_TRUE(jana_hm_hb_init(&hb, 0U, 2U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_hm_hb_init(&hb, 2U, JANA_HM_HB_MAX_TIMEOUT + 1U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_hm_hb_init(&hb, 2U, 2U) == JANA_OK);
    ASSERT_TRUE(jana_hm_hb_feed(&hb, 0ULL) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_hm_hb_feed(&hb, 1ULL) == JANA_OK);
    ASSERT_TRUE(jana_hm_hb_tick(&hb, &hm, 3U, 1ULL, &hb_state) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_hm_hb_tick(&hb, &hm, 2U, 1ULL, &hb_state) == JANA_OK && hb_state == JANA_HB_ONLINE);
    ASSERT_TRUE(jana_hm_hb_tick(&hb, &hm, 2U, 2ULL, &hb_state) == JANA_OK && hb_state == JANA_HB_LOST);
    ASSERT_TRUE(jana_hm_hb_feed(&hb, 2ULL) == JANA_OK && hb.state == JANA_HB_ONLINE);

    hb.feed_count = UINT32_MAX;
    ASSERT_TRUE(jana_hm_hb_feed(&hb, 3ULL) == JANA_OK && hb.feed_count == UINT32_MAX);

    hb.lost_events = UINT32_MAX;
    ASSERT_TRUE(jana_hm_hb_tick(&hb, &hm, 2U, 3ULL, &hb_state) == JANA_OK && hb_state == JANA_HB_ONLINE);
    ASSERT_TRUE(jana_hm_hb_tick(&hb, &hm, 2U, 4ULL, &hb_state) == JANA_OK && hb_state == JANA_HB_LOST);
    ASSERT_TRUE(hb.lost_events == UINT32_MAX);

    hb.degraded_events = 0U;
    ASSERT_TRUE(jana_hm_hb_tick(&hb, &hm, 2U, 5ULL, &hb_state) == JANA_OK && hb_state == JANA_HB_LOST);
    ASSERT_TRUE(jana_hm_hb_tick(&hb, &hm, 2U, 6ULL, &hb_state) == JANA_OK && hb_state == JANA_HB_SAFE_DEGRADED);
    ASSERT_TRUE(hb.degraded_events == 1U);
    ASSERT_TRUE(jana_hm_hb_tick(&hb, &hm, 2U, 7ULL, &hb_state) == JANA_OK && hb_state == JANA_HB_SAFE_DEGRADED);
    ASSERT_TRUE(jana_hm_hb_feed(&hb, 4ULL) == JANA_OK && hb.state == JANA_HB_SAFE_DEGRADED);

    /* Now test degraded_events saturation at UINT32_MAX */
    ASSERT_TRUE(jana_hm_hb_init(&hb, 1U, 1U) == JANA_OK);
    hb.degraded_events = UINT32_MAX;
    ASSERT_TRUE(jana_hm_hb_tick(&hb, &hm, 2U, 8ULL, &hb_state) == JANA_OK && hb_state == JANA_HB_LOST);
    ASSERT_TRUE(jana_hm_hb_tick(&hb, &hm, 2U, 9ULL, &hb_state) == JANA_OK && hb_state == JANA_HB_SAFE_DEGRADED);
    ASSERT_TRUE(hb.degraded_events == UINT32_MAX);

    /* Corrupted hb state */
    hb.state = JANA_HB_MAX_STATES;
    ASSERT_TRUE(jana_hm_hb_feed(&hb, 5ULL) == JANA_ERR_NOT_INITIALIZED);

    /* SAFE_MODE policy isolates partition and blocks recovery (even on non-isolated partitions) */
    ASSERT_TRUE(jana_hm_init(&hm, &cfg) == JANA_OK);
    ASSERT_TRUE(jana_hm_report_fault(&hm, 0U, JANA_HM_FAULT_UD, 0x400ULL, 0ULL, 69ULL, &action) == JANA_OK);
    ASSERT_TRUE(jana_hm_report_fault(&hm, 2U, JANA_HM_FAULT_DF, 0x500ULL, 0ULL, 70ULL, &action) == JANA_OK);
    ASSERT_TRUE((action == JANA_HM_ACT_SAFE_MODE) && (hm.parts[2].state == JANA_HM_STATE_ISOLATED) && hm.safe_mode);
    ASSERT_TRUE(jana_hm_recover_partition(&hm, 2U) == JANA_ERR_DENIED);
    ASSERT_TRUE(jana_hm_recover_partition(&hm, 0U) == JANA_ERR_DENIED);
}

static jana_pwr_config_t make_valid_pwr_cfg(void)
{
    jana_pwr_config_t cfg = {
        .states = {
            { .entry_latency_ns = 0ULL, .exit_latency_ns = 0ULL, .state_id = JANA_PWR_C0,
              .supported = true, .preserves_cache = true, .allowed_in_operational = true },
            { .entry_latency_ns = 100ULL, .exit_latency_ns = 200ULL, .state_id = JANA_PWR_C1,
              .supported = true, .preserves_cache = true, .allowed_in_operational = true },
            { .entry_latency_ns = 500ULL, .exit_latency_ns = 500ULL, .state_id = JANA_PWR_C1E,
              .supported = true, .preserves_cache = true, .allowed_in_operational = true },
            { .entry_latency_ns = 5000ULL, .exit_latency_ns = 5000ULL, .state_id = JANA_PWR_C2,
              .supported = true, .preserves_cache = false, .allowed_in_operational = false }
        },
        .guard_band_ns = 100ULL,
        .num_cores = 2U,
        .max_allowed_cstate = JANA_PWR_C2,
        .fixed_pstate_ratio = 20U,
        .cat_active = true,
        .fixed_pstate_locked = true
    };
    return cfg;
}

static void test_power_mgr(void)
{
    static jana_pwr_config_t cfg;
    static jana_pwr_state_t pwr;
    jana_pwr_core_state_t core_telem = { 0 };
    uint32_t cstate = 0U;

    cfg = make_valid_pwr_cfg();

    ASSERT_TRUE(jana_pwr_validate_config(NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_pwr_init(NULL, &cfg, JANA_MODE_OPERATIONAL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_pwr_init(&pwr, NULL, JANA_MODE_OPERATIONAL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_pwr_set_mode(NULL, JANA_MODE_MAINTENANCE) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_pwr_set_policy(NULL, JANA_PWR_C1, 100ULL, true) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_pwr_select_cstate(NULL, 0U, 1000ULL, &cstate) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_pwr_select_cstate(&pwr, 0U, 1000ULL, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_pwr_exit_idle(NULL, 0U) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_pwr_get_telemetry(NULL, 0U, &core_telem) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_pwr_get_telemetry(&pwr, 0U, NULL) == JANA_ERR_NULL_PTR);

    ASSERT_TRUE(jana_pwr_set_mode(&pwr, JANA_MODE_MAINTENANCE) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_pwr_set_policy(&pwr, JANA_PWR_C1, 100ULL, true) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_pwr_select_cstate(&pwr, 0U, 1000ULL, &cstate) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_pwr_exit_idle(&pwr, 0U) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_pwr_get_telemetry(&pwr, 0U, &core_telem) == JANA_ERR_NOT_INITIALIZED);

    ASSERT_TRUE(jana_pwr_init(&pwr, &cfg, 99U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(pwr.initialized == false);

    cfg.num_cores = 0U;
    ASSERT_TRUE(jana_pwr_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_pwr_cfg();
    cfg.fixed_pstate_locked = false;
    ASSERT_TRUE(jana_pwr_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_pwr_cfg();
    cfg.states[0].preserves_cache = false;
    ASSERT_TRUE(jana_pwr_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_pwr_cfg();
    cfg.states[1].state_id = 0U;
    ASSERT_TRUE(jana_pwr_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_pwr_cfg();

    ASSERT_TRUE(jana_pwr_validate_config(&cfg) == JANA_OK);
    ASSERT_TRUE(jana_pwr_init(&pwr, &cfg, JANA_MODE_OPERATIONAL) == JANA_OK);
    ASSERT_TRUE(jana_pwr_select_cstate(&pwr, 2U, 1000ULL, &cstate) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_pwr_exit_idle(&pwr, 2U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_pwr_get_telemetry(&pwr, 2U, &core_telem) == JANA_ERR_INVALID_ARG);

    /* Slack < C1 (300 + 100 = 400) -> must stay C0 */
    ASSERT_TRUE(jana_pwr_select_cstate(&pwr, 0U, 399ULL, &cstate) == JANA_OK && cstate == JANA_PWR_C0);
    /* Slack == 400 -> C1 */
    ASSERT_TRUE(jana_pwr_select_cstate(&pwr, 0U, 400ULL, &cstate) == JANA_OK && cstate == JANA_PWR_C1);
    /* Slack == 1100 -> C1E */
    ASSERT_TRUE(jana_pwr_select_cstate(&pwr, 0U, 1100ULL, &cstate) == JANA_OK && cstate == JANA_PWR_C1E);
    /* Sibling core 1 remains untouched in C0 */
    ASSERT_TRUE(jana_pwr_get_telemetry(&pwr, 1U, &core_telem) == JANA_OK && core_telem.current_cstate == JANA_PWR_C0);
    /* Huge slack in OPERATIONAL + CAT active -> capped at C1E (C2 disallowed) */
    ASSERT_TRUE(jana_pwr_select_cstate(&pwr, 0U, 50000ULL, &cstate) == JANA_OK && cstate == JANA_PWR_C1E);

    /* Policy modification blocked in OPERATIONAL */
    ASSERT_TRUE(jana_pwr_set_policy(&pwr, JANA_PWR_C2, 100ULL, false) == JANA_ERR_DENIED);
    ASSERT_TRUE(jana_pwr_set_mode(&pwr, 99U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_pwr_set_mode(&pwr, JANA_MODE_MAINTENANCE) == JANA_OK);

    /* Policy modification blocked while core 0 is still in C1E */
    ASSERT_TRUE(jana_pwr_set_policy(&pwr, JANA_PWR_C2, 100ULL, false) == JANA_ERR_DENIED);
    ASSERT_TRUE(jana_pwr_exit_idle(&pwr, 0U) == JANA_OK && pwr.cores[0].current_cstate == JANA_PWR_C0);
    ASSERT_TRUE(jana_pwr_set_policy(&pwr, JANA_PWR_MAX_STATES, 100ULL, false) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_pwr_set_policy(&pwr, JANA_PWR_C2, 100ULL, false) == JANA_OK);

    /* Now in MAINTENANCE + !cat_active + 50000ns slack -> C2 selected */
    ASSERT_TRUE(jana_pwr_select_cstate(&pwr, 0U, 50000ULL, &cstate) == JANA_OK && cstate == JANA_PWR_C2);

    /* Saturation coverage */
    pwr.cores[0].transition_count[JANA_PWR_C2] = UINT64_MAX;
    pwr.cores[0].residency_ns[JANA_PWR_C2] = UINT64_MAX - 10ULL;
    ASSERT_TRUE(jana_pwr_select_cstate(&pwr, 0U, 50000ULL, &cstate) == JANA_OK);
    ASSERT_TRUE((pwr.cores[0].transition_count[JANA_PWR_C2] == UINT64_MAX) &&
                (pwr.cores[0].residency_ns[JANA_PWR_C2] == UINT64_MAX));
    pwr.cores[0].transition_count[JANA_PWR_C0] = UINT64_MAX;
    ASSERT_TRUE(jana_pwr_exit_idle(&pwr, 0U) == JANA_OK);
    ASSERT_TRUE(jana_pwr_exit_idle(&pwr, 0U) == JANA_OK);

    /* Corrupted state detection */
    pwr.op_mode = 99U;
    ASSERT_TRUE(jana_pwr_set_mode(&pwr, JANA_MODE_OPERATIONAL) == JANA_ERR_NOT_INITIALIZED);
    pwr.op_mode = JANA_MODE_OPERATIONAL;
    pwr.cores[0].current_cstate = JANA_PWR_MAX_STATES;
    ASSERT_TRUE(jana_pwr_select_cstate(&pwr, 0U, 1000ULL, &cstate) == JANA_ERR_NOT_INITIALIZED);
}

static jana_eth_vtd_config_t make_valid_eth_cfg(void)
{
    jana_eth_vtd_config_t cfg = {
        .bar0_mmio_phys = 0xFEBC0000ULL,
        .bar0_mmio_size = 0x00010000ULL,
        .dma_region_base = 0x10000000ULL,
        .dma_region_size = 0x00040000ULL,
        .qbv_cycle_ns = 1000000ULL,
        .qbv_gate_open_ns = 100000ULL,
        .qbv_gate_close_ns = 600000ULL,
        .partition_id = 1U,
        .partition_ring = JANA_RING3_USER,
        .iommu_domain_id = 10U,
        .pci_bdf = 0x0200U,
        .vendor_id = 0x8086U,
        .device_id = 0x15F2U,
        .msix_enabled = true,
        .tsn_ptp_enabled = true
    };
    return cfg;
}

static void test_ring3_eth(void)
{
    static jana_eth_vtd_config_t cfg;
    static jana_eth_state_t eth;
    jana_eth_payload_t pl = { .words = { 10ULL, 20ULL, 30ULL, 40ULL } };
    jana_eth_payload_t rx_pl = { 0 };
    jana_eth_desc_t desc = { 0 };
    uint32_t i = 0U;

    cfg = make_valid_eth_cfg();
    ASSERT_TRUE(jana_eth_validate_config(NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_eth_init(NULL, &cfg) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_eth_init(&eth, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_eth_set_linux_status(NULL, false) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_eth_tx_enqueue(NULL, 100000ULL, 0ULL, 64U, 1U, &pl) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_eth_tx_enqueue(&eth, 100000ULL, 0ULL, 64U, 1U, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_eth_tx_complete(NULL, &desc) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_eth_tx_complete(&eth, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_eth_rx_push(NULL, 100000ULL, 0ULL, 64U, 1U, &pl) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_eth_rx_push(&eth, 100000ULL, 0ULL, 64U, 1U, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_eth_rx_poll(NULL, &desc, &rx_pl) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_eth_rx_poll(&eth, NULL, &rx_pl) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_eth_rx_poll(&eth, &desc, NULL) == JANA_ERR_NULL_PTR);

    ASSERT_TRUE(jana_eth_set_linux_status(&eth, false) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_eth_tx_enqueue(&eth, 100000ULL, 0ULL, 64U, 1U, &pl) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_eth_tx_complete(&eth, &desc) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_eth_rx_push(&eth, 100000ULL, 0ULL, 64U, 1U, &pl) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_eth_rx_poll(&eth, &desc, &rx_pl) == JANA_ERR_NOT_INITIALIZED);

    /* Config validation branches */
    cfg.partition_id = JANA_MAX_PARTITIONS;
    ASSERT_TRUE(jana_eth_init(&eth, &cfg) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(eth.initialized == false);
    cfg = make_valid_eth_cfg();
    cfg.partition_ring = JANA_RING0_KERNEL;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_eth_cfg();
    cfg.iommu_domain_id = 0U;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.iommu_domain_id = JANA_ETH_MAX_IOMMU_DOM + 1U;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_eth_cfg();
    cfg.pci_bdf = 0U;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_eth_cfg();
    cfg.vendor_id = 0U;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.vendor_id = JANA_ETH_PCI_BAD_ID;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_eth_cfg();
    cfg.device_id = 0U;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.device_id = JANA_ETH_PCI_BAD_ID;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_eth_cfg();
    cfg.msix_enabled = false;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_eth_cfg();
    cfg.bar0_mmio_phys = 0ULL;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.bar0_mmio_phys = JANA_ETH_MAX_PHYS;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.bar0_mmio_phys = 0xFEBC0001ULL;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_eth_cfg();
    cfg.bar0_mmio_size = 1024ULL;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.bar0_mmio_size = JANA_ETH_MAX_BAR0_SIZE + 4096ULL;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_eth_cfg();
    cfg.dma_region_base = 0ULL;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.dma_region_base = JANA_ETH_MAX_PHYS;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.dma_region_base = 0x10000001ULL;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_eth_cfg();
    cfg.dma_region_size = 4096ULL;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.dma_region_size = JANA_ETH_MAX_DMA_SIZE + 4096ULL;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_eth_cfg();
    cfg.bar0_mmio_phys = cfg.dma_region_base;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_eth_cfg();
    cfg.bar0_mmio_phys = 0x10000000ULL;
    cfg.dma_region_base = 0x20000000ULL;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_OK);
    cfg = make_valid_eth_cfg();
    cfg.qbv_cycle_ns = 0ULL;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.qbv_cycle_ns = JANA_ETH_MAX_QBV_NS + 1ULL;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_eth_cfg();
    cfg.qbv_gate_open_ns = cfg.qbv_gate_close_ns;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_eth_cfg();
    cfg.qbv_gate_close_ns = cfg.qbv_cycle_ns + 1ULL;
    ASSERT_TRUE(jana_eth_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_eth_cfg();
    ASSERT_TRUE(jana_eth_init(&eth, &cfg) == JANA_OK);
    ASSERT_TRUE(jana_eth_tx_complete(&eth, &desc) == JANA_ERR_EMPTY);
    ASSERT_TRUE(jana_eth_rx_poll(&eth, &desc, &rx_pl) == JANA_ERR_EMPTY);

    /* TX argument and Qbv gate checks */
    ASSERT_TRUE(jana_eth_tx_enqueue(&eth, 200000ULL, 0ULL, 32U, 1U, &pl) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_eth_tx_enqueue(&eth, 200000ULL, 0ULL, 2000U, 1U, &pl) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_eth_tx_enqueue(&eth, 200000ULL, 0ULL, 64U, 8U, &pl) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_eth_tx_enqueue(&eth, 200000ULL, 8ULL, 64U, 1U, &pl) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_eth_tx_enqueue(&eth, 200000ULL, cfg.dma_region_size, 64U, 1U, &pl) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_eth_tx_enqueue(&eth, 50000ULL, 0ULL, 64U, 1U, &pl) == JANA_ERR_DENIED);
    ASSERT_TRUE(jana_eth_tx_enqueue(&eth, 700000ULL, 0ULL, 64U, 1U, &pl) == JANA_ERR_DENIED);

    /* Fail-operational when Linux Service VM is down */
    ASSERT_TRUE(jana_eth_set_linux_status(&eth, false) == JANA_OK);
    for (i = 0U; i < JANA_ETH_RING_SLOTS; i++) {
        ASSERT_TRUE(jana_eth_tx_enqueue(&eth, 200000ULL + ((uint64_t)i * 1000ULL),
                                        (uint64_t)i * 64ULL, 128U, 5U, &pl) == JANA_OK);
    }
    ASSERT_TRUE(jana_eth_tx_enqueue(&eth, 300000ULL, 0ULL, 128U, 5U, &pl) == JANA_ERR_OVERFLOW);
    ASSERT_TRUE(jana_eth_tx_enqueue(&eth, 100000ULL, 0ULL, 128U, 5U, &pl) == JANA_ERR_INVALID_ARG);
    for (i = 0U; i < 4U; i++) {
        ASSERT_TRUE(jana_eth_tx_complete(&eth, &desc) == JANA_OK);
    }
    eth.tx_seq_next = UINT32_MAX;
    ASSERT_TRUE(jana_eth_tx_enqueue(&eth, 350000ULL, 0ULL, 128U, 5U, &pl) == JANA_OK);
    ASSERT_TRUE(eth.tx_seq_next == UINT32_MAX);

    /* RX push & poll + saturation */
    ASSERT_TRUE(jana_eth_rx_push(&eth, 100000ULL, 0ULL, 32U, 1U, &pl) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_eth_rx_push(&eth, 100000ULL, 0ULL, 2000U, 1U, &pl) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_eth_rx_push(&eth, 100000ULL, 0ULL, 64U, 8U, &pl) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_eth_rx_push(&eth, 100000ULL, 8ULL, 64U, 1U, &pl) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_eth_rx_push(&eth, 100000ULL, cfg.dma_region_size, 64U, 1U, &pl) == JANA_ERR_INVALID_ARG);
    for (i = 0U; i < JANA_ETH_RING_SLOTS; i++) {
        ASSERT_TRUE(jana_eth_rx_push(&eth, 200000ULL + ((uint64_t)i * 1000ULL),
                                     4096ULL, 128U, 5U, &pl) == JANA_OK);
    }
    ASSERT_TRUE(jana_eth_rx_push(&eth, 300000ULL, 4096ULL, 128U, 5U, &pl) == JANA_ERR_OVERFLOW);
    ASSERT_TRUE(jana_eth_rx_push(&eth, 100000ULL, 4096ULL, 128U, 5U, &pl) == JANA_ERR_INVALID_ARG);
    for (i = 0U; i < 4U; i++) {
        ASSERT_TRUE(jana_eth_rx_poll(&eth, &desc, &rx_pl) == JANA_OK);
    }
    eth.rx_seq_next = UINT32_MAX;
    ASSERT_TRUE(jana_eth_rx_push(&eth, 350000ULL, 4096ULL, 128U, 5U, &pl) == JANA_OK);

    /* TSN/PTP disabled bypasses Qbv gate + exact DMA upper bound & UINT64_MAX PTP edge */
    cfg.tsn_ptp_enabled = false;
    ASSERT_TRUE(jana_eth_init(&eth, &cfg) == JANA_OK);
    ASSERT_TRUE(jana_eth_tx_enqueue(&eth, 50000ULL, cfg.dma_region_size - 64ULL, 64U, 1U, &pl) == JANA_OK);
    cfg.tsn_ptp_enabled = true;
    ASSERT_TRUE(jana_eth_init(&eth, &cfg) == JANA_OK);
    ASSERT_TRUE(jana_eth_tx_enqueue(&eth, UINT64_MAX, cfg.dma_region_size - 64ULL, 64U, 7U, &pl) == JANA_OK);
    eth.config.partition_id = JANA_MAX_PARTITIONS;
    ASSERT_TRUE(jana_eth_set_linux_status(&eth, true) == JANA_ERR_NOT_INITIALIZED);
    eth.config.partition_id = cfg.partition_id;

    /* Corrupted state detection */
    eth.fail_operational = false;
    ASSERT_TRUE(jana_eth_set_linux_status(&eth, true) == JANA_ERR_NOT_INITIALIZED);
    eth.fail_operational = true;
    eth.tx_head = JANA_ETH_RING_SLOTS;
    ASSERT_TRUE(jana_eth_set_linux_status(&eth, true) == JANA_ERR_NOT_INITIALIZED);
    eth.tx_head = 0U;
    eth.tx_tail = JANA_ETH_RING_SLOTS;
    ASSERT_TRUE(jana_eth_set_linux_status(&eth, true) == JANA_ERR_NOT_INITIALIZED);
    eth.tx_tail = 0U;
    eth.tx_count = JANA_ETH_RING_SLOTS + 1U;
    ASSERT_TRUE(jana_eth_set_linux_status(&eth, true) == JANA_ERR_NOT_INITIALIZED);
    eth.tx_count = 0U;
    eth.rx_head = JANA_ETH_RING_SLOTS;
    ASSERT_TRUE(jana_eth_set_linux_status(&eth, true) == JANA_ERR_NOT_INITIALIZED);
    eth.rx_head = 0U;
    eth.rx_tail = JANA_ETH_RING_SLOTS;
    ASSERT_TRUE(jana_eth_set_linux_status(&eth, true) == JANA_ERR_NOT_INITIALIZED);
    eth.rx_tail = 0U;
    eth.rx_count = JANA_ETH_RING_SLOTS + 1U;
    ASSERT_TRUE(jana_eth_set_linux_status(&eth, true) == JANA_ERR_NOT_INITIALIZED);
}

static jana_vtd_io_config_t make_valid_vtd_cfg(void)
{
    jana_vtd_io_config_t cfg = {
        .allowlist = {
            { .endpoint_mask = 0x0FU, .vendor_id = 0x1234U, .product_id = 0x5678U },
            { .endpoint_mask = 0x03U, .vendor_id = 0x1234U, .product_id = 0x9ABCU }
        },
        .mmio_base_phys = 0xFEBD0000ULL,
        .mmio_size = 0x00010000ULL,
        .dma_base_phys = 0x11000000ULL,
        .dma_size = 0x00020000ULL,
        .partition_id = 2U,
        .partition_ring = JANA_RING3_USER,
        .iommu_domain_id = 11U,
        .num_allowed = 2U,
        .dynamic_hotplug_disabled = true
    };
    return cfg;
}

static void test_ring3_vtd_io(void)
{
    static jana_vtd_io_config_t cfg;
    static jana_vtd_io_state_t st;
    jana_vtd_xfer_req_t req = {
        .dma_offset = 0ULL,
        .length_bytes = 64U,
        .endpoint_mask = 0x03U,
        .vendor_id = 0x1234U,
        .product_id = 0x5678U,
        .direction = JANA_VTD_DIR_IN
    };
    jana_vtd_xfer_req_t out_req = { 0 };
    uint32_t slot_idx = 0U;
    uint32_t i = 0U;

    cfg = make_valid_vtd_cfg();
    ASSERT_TRUE(jana_vtd_io_validate_config(NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_vtd_io_init(NULL, &cfg) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_vtd_io_init(&st, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_vtd_io_authorize_device(NULL, 0x1234U, 0x5678U, 1U, &slot_idx) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_vtd_io_authorize_device(&st, 0x1234U, 0x5678U, 1U, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_vtd_io_submit_xfer(NULL, &req) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_vtd_io_submit_xfer(&st, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_vtd_io_complete_xfer(NULL, &out_req) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_vtd_io_complete_xfer(&st, NULL) == JANA_ERR_NULL_PTR);

    ASSERT_TRUE(jana_vtd_io_authorize_device(&st, 0x1234U, 0x5678U, 1U, &slot_idx) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_vtd_io_submit_xfer(&st, &req) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_vtd_io_complete_xfer(&st, &out_req) == JANA_ERR_NOT_INITIALIZED);

    /* Config validation branches */
    cfg.partition_id = JANA_MAX_PARTITIONS;
    ASSERT_TRUE(jana_vtd_io_init(&st, &cfg) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(st.initialized == false);
    cfg = make_valid_vtd_cfg();
    cfg.partition_ring = JANA_RING0_KERNEL;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_vtd_cfg();
    cfg.iommu_domain_id = 0U;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.iommu_domain_id = JANA_VTD_MAX_IOMMU_DOM + 1U;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_vtd_cfg();
    cfg.num_allowed = 0U;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.num_allowed = JANA_XHCI_MAX_ALLOWED + 1U;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_vtd_cfg();
    cfg.dynamic_hotplug_disabled = false;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_vtd_cfg();
    cfg.mmio_base_phys = 0ULL;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.mmio_base_phys = JANA_VTD_MAX_PHYS;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.mmio_base_phys = 0xFEBD0001ULL;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_vtd_cfg();
    cfg.mmio_size = 1024ULL;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.mmio_size = JANA_VTD_MAX_MMIO_SIZE + 4096ULL;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_vtd_cfg();
    cfg.dma_base_phys = 0ULL;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.dma_base_phys = JANA_VTD_MAX_PHYS;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.dma_base_phys = 0x11000001ULL;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_vtd_cfg();
    cfg.dma_size = 1024ULL;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.dma_size = JANA_VTD_MAX_DMA_SIZE + 4096ULL;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_vtd_cfg();
    cfg.mmio_base_phys = cfg.dma_base_phys;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_vtd_cfg();
    cfg.mmio_base_phys = 0x11000000ULL;
    cfg.dma_base_phys = 0x20000000ULL;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_OK);

    cfg = make_valid_vtd_cfg();
    cfg.allowlist[0].vendor_id = 0U;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.allowlist[0].vendor_id = JANA_VTD_PCI_BAD_ID;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.allowlist[0].vendor_id = 0x1234U;
    cfg.allowlist[0].product_id = 0U;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.allowlist[0].product_id = JANA_VTD_PCI_BAD_ID;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.allowlist[0].product_id = 0x5678U;
    cfg.allowlist[0].endpoint_mask = 0U;
    ASSERT_TRUE(jana_vtd_io_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_vtd_cfg();
    ASSERT_TRUE(jana_vtd_io_init(&st, &cfg) == JANA_OK);
    ASSERT_TRUE(jana_vtd_io_complete_xfer(&st, &out_req) == JANA_ERR_EMPTY);

    /* Authorize checks */
    ASSERT_TRUE(jana_vtd_io_authorize_device(&st, 0U, 0x5678U, 1U, &slot_idx) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_vtd_io_authorize_device(&st, JANA_VTD_PCI_BAD_ID, 0x5678U, 1U, &slot_idx) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_vtd_io_authorize_device(&st, 0x1234U, 0U, 1U, &slot_idx) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_vtd_io_authorize_device(&st, 0x1234U, JANA_VTD_PCI_BAD_ID, 1U, &slot_idx) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_vtd_io_authorize_device(&st, 0x1234U, 0x5678U, 0U, &slot_idx) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_vtd_io_authorize_device(&st, 0xDEADU, 0x5678U, 1U, &slot_idx) == JANA_ERR_DENIED);
    ASSERT_TRUE(jana_vtd_io_authorize_device(&st, 0x1234U, 0x5678U, 0x10U, &slot_idx) == JANA_ERR_DENIED);
    ASSERT_TRUE(jana_vtd_io_authorize_device(&st, 0x1234U, 0x9ABCU, 0x03U, &slot_idx) == JANA_OK && slot_idx == 1U);
    st.rejected_hotplug_count = UINT32_MAX;
    ASSERT_TRUE(jana_vtd_io_authorize_device(&st, 0xDEADU, 0xBEEFU, 1U, &slot_idx) == JANA_ERR_DENIED);
    ASSERT_TRUE(st.rejected_hotplug_count == UINT32_MAX);

    /* Xfer submit/complete + normal rejected_hotplug_count/completed_count + saturation */
    req.length_bytes = 0U;
    ASSERT_TRUE(jana_vtd_io_submit_xfer(&st, &req) == JANA_ERR_INVALID_ARG);
    req.length_bytes = JANA_VTD_MAX_XFER_BYTES + 1U;
    ASSERT_TRUE(jana_vtd_io_submit_xfer(&st, &req) == JANA_ERR_INVALID_ARG);
    req.length_bytes = 64U;
    req.endpoint_mask = 0U;
    ASSERT_TRUE(jana_vtd_io_submit_xfer(&st, &req) == JANA_ERR_INVALID_ARG);
    req.endpoint_mask = 0x03U;
    req.direction = 9U;
    ASSERT_TRUE(jana_vtd_io_submit_xfer(&st, &req) == JANA_ERR_INVALID_ARG);
    req.direction = JANA_VTD_DIR_OUT;
    req.dma_offset = 8ULL;
    ASSERT_TRUE(jana_vtd_io_submit_xfer(&st, &req) == JANA_ERR_INVALID_ARG);
    req.dma_offset = cfg.dma_size;
    ASSERT_TRUE(jana_vtd_io_submit_xfer(&st, &req) == JANA_ERR_INVALID_ARG);
    req.dma_offset = 0ULL;
    req.vendor_id = 0x9999U;
    st.rejected_hotplug_count = 0U;
    ASSERT_TRUE(jana_vtd_io_submit_xfer(&st, &req) == JANA_ERR_DENIED);
    ASSERT_TRUE(st.rejected_hotplug_count == 1U);
    st.rejected_hotplug_count = UINT32_MAX;
    ASSERT_TRUE(jana_vtd_io_submit_xfer(&st, &req) == JANA_ERR_DENIED);
    ASSERT_TRUE(st.rejected_hotplug_count == UINT32_MAX);
    req.vendor_id = 0x1234U;

    for (i = 0U; i < JANA_XHCI_QUEUE_SLOTS; i++) {
        ASSERT_TRUE(jana_vtd_io_submit_xfer(&st, &req) == JANA_OK);
    }
    ASSERT_TRUE(jana_vtd_io_submit_xfer(&st, &req) == JANA_ERR_OVERFLOW);
    ASSERT_TRUE(jana_vtd_io_complete_xfer(&st, &out_req) == JANA_OK);
    ASSERT_TRUE(st.completed_count == 1U);
    st.completed_count = UINT32_MAX;
    ASSERT_TRUE(jana_vtd_io_complete_xfer(&st, &out_req) == JANA_OK);
    ASSERT_TRUE(st.completed_count == UINT32_MAX);

    /* Corrupted state detection */
    st.config.partition_id = JANA_MAX_PARTITIONS;
    ASSERT_TRUE(jana_vtd_io_complete_xfer(&st, &out_req) == JANA_ERR_NOT_INITIALIZED);
    st.config.partition_id = cfg.partition_id;
    st.q_head = JANA_XHCI_QUEUE_SLOTS;
    ASSERT_TRUE(jana_vtd_io_complete_xfer(&st, &out_req) == JANA_ERR_NOT_INITIALIZED);
    st.q_head = 0U;
    st.q_tail = JANA_XHCI_QUEUE_SLOTS;
    ASSERT_TRUE(jana_vtd_io_complete_xfer(&st, &out_req) == JANA_ERR_NOT_INITIALIZED);
    st.q_tail = 0U;
    st.q_count = JANA_XHCI_QUEUE_SLOTS + 1U;
    ASSERT_TRUE(jana_vtd_io_complete_xfer(&st, &out_req) == JANA_ERR_NOT_INITIALIZED);
}

static jana_nvme_vtd_config_t make_valid_nvme_cfg(void)
{
    jana_nvme_vtd_config_t cfg = {
        .bar0_mmio_phys = 0xFEBE0000ULL,
        .bar0_mmio_size = 0x00010000ULL,
        .dma_base_phys = 0x12000000ULL,
        .dma_size = 0x00020000ULL,
        .lba_window_start = 1024ULL,
        .lba_window_count = 4ULL,
        .partition_id = 2U,
        .partition_ring = JANA_RING3_USER,
        .iommu_domain_id = 12U,
        .pci_bdf = 0x0400U,
        .is_secondary_controller = true,
        .dynamic_fs_disabled = true
    };
    return cfg;
}

static void test_ring3_nvme(void)
{
    static jana_nvme_vtd_config_t cfg;
    static jana_nvme_state_t nvme;
    uint64_t lba = 0ULL;
    uint64_t seq = 0ULL;
    jana_nvme_cqe_t cqe = { 0 };
    jana_nvme_log_record_t rec = { 0 };
    uint32_t i = 0U;

    cfg = make_valid_nvme_cfg();
    ASSERT_TRUE(jana_nvme_validate_config(NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_nvme_init(NULL, &cfg) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_nvme_init(&nvme, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_nvme_append_log(NULL, 1ULL, 2ULL, 0ULL, &lba, &seq) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_nvme_append_log(&nvme, 1ULL, 2ULL, 0ULL, NULL, &seq) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_nvme_append_log(&nvme, 1ULL, 2ULL, 0ULL, &lba, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_nvme_complete_io(NULL, &cqe) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_nvme_read_log_by_lba(NULL, 1024ULL, 0ULL, &rec) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_nvme_read_log_by_lba(&nvme, 1024ULL, 0ULL, NULL) == JANA_ERR_NULL_PTR);

    ASSERT_TRUE(jana_nvme_append_log(&nvme, 1ULL, 2ULL, 0ULL, &lba, &seq) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_nvme_read_log_by_lba(&nvme, 1024ULL, 0ULL, &rec) == JANA_ERR_NOT_INITIALIZED);

    /* Config validation branches */
    cfg.partition_id = JANA_MAX_PARTITIONS;
    ASSERT_TRUE(jana_nvme_init(&nvme, &cfg) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(nvme.initialized == false);
    cfg = make_valid_nvme_cfg();
    cfg.partition_ring = JANA_RING0_KERNEL;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_nvme_cfg();
    cfg.iommu_domain_id = 0U;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.iommu_domain_id = JANA_NVME_MAX_IOMMU_DOM + 1U;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_nvme_cfg();
    cfg.pci_bdf = 0U;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_nvme_cfg();
    cfg.is_secondary_controller = false;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_nvme_cfg();
    cfg.dynamic_fs_disabled = false;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_nvme_cfg();
    cfg.bar0_mmio_phys = 0ULL;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.bar0_mmio_phys = JANA_NVME_MAX_PHYS;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.bar0_mmio_phys = 0xFEBE0001ULL;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_nvme_cfg();
    cfg.bar0_mmio_size = 1024ULL;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.bar0_mmio_size = JANA_NVME_MAX_BAR0_SIZE + 4096ULL;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_nvme_cfg();
    cfg.dma_base_phys = 0ULL;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.dma_base_phys = JANA_NVME_MAX_PHYS;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.dma_base_phys = 0x12000001ULL;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_nvme_cfg();
    cfg.dma_size = 4096ULL;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.dma_size = JANA_NVME_MAX_DMA_SIZE + 4096ULL;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_nvme_cfg();
    cfg.bar0_mmio_phys = cfg.dma_base_phys;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_nvme_cfg();
    cfg.bar0_mmio_phys = 0x12000000ULL;
    cfg.dma_base_phys = 0x20000000ULL;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_OK);
    cfg = make_valid_nvme_cfg();
    cfg.lba_window_count = 0ULL;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.lba_window_count = JANA_NVME_MAX_WINDOW_LBAS + 1ULL;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_nvme_cfg();
    cfg.lba_window_start = UINT64_MAX - 1ULL;
    ASSERT_TRUE(jana_nvme_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_nvme_cfg();
    ASSERT_TRUE(jana_nvme_init(&nvme, &cfg) == JANA_OK);
    ASSERT_TRUE(jana_nvme_compute_tag(1024ULL, 1ULL, 10ULL, 20ULL) != 0U);
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_ERR_EMPTY);
    ASSERT_TRUE(jana_nvme_append_log(&nvme, 1ULL, 2ULL, 8ULL, &lba, &seq) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_nvme_append_log(&nvme, 1ULL, 2ULL, cfg.dma_size, &lba, &seq) == JANA_ERR_INVALID_ARG);

    /* Append 6 entries across 4-LBA window (wraps LBA and keeps newest seq_tag), drain SQ */
    for (i = 0U; i < 6U; i++) {
        ASSERT_TRUE(jana_nvme_append_log(&nvme, 100ULL + (uint64_t)i, 200ULL + (uint64_t)i,
                                         0ULL, &lba, &seq) == JANA_OK);
        ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_OK);
    }
    ASSERT_TRUE(jana_nvme_read_log_by_lba(&nvme, 1024ULL, 0ULL, &rec) == JANA_OK);
    ASSERT_TRUE(rec.seq_tag == 5ULL);
    ASSERT_TRUE(jana_nvme_read_log_by_lba(&nvme, 1023ULL, 0ULL, &rec) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_nvme_read_log_by_lba(&nvme, 1028ULL, 0ULL, &rec) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_nvme_read_log_by_lba(&nvme, 1024ULL, 8ULL, &rec) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_nvme_read_log_by_lba(&nvme, 1024ULL, cfg.dma_size, &rec) == JANA_ERR_INVALID_ARG);

    /* Tamper crc_tag on newest log entry (index 4, seq 5) to test integrity failure */
    nvme.log_ring[4].crc_tag ^= 1U;
    ASSERT_TRUE(jana_nvme_read_log_by_lba(&nvme, 1024ULL, 0ULL, &rec) == JANA_ERR_INVALID_ARG);

    /* Fill SQ up to 16 -> overflow, plus next_seq_tag saturation and cq overflow check */
    ASSERT_TRUE(jana_nvme_init(&nvme, &cfg) == JANA_OK);
    ASSERT_TRUE(jana_nvme_read_log_by_lba(&nvme, 1024ULL, 0ULL, &rec) == JANA_ERR_EMPTY);
    for (i = 0U; i < JANA_NVME_QUEUE_SLOTS; i++) {
        ASSERT_TRUE(jana_nvme_append_log(&nvme, 1ULL, 2ULL, 0ULL, &lba, &seq) == JANA_OK);
    }
    ASSERT_TRUE(jana_nvme_append_log(&nvme, 1ULL, 2ULL, 0ULL, &lba, &seq) == JANA_ERR_OVERFLOW);
    nvme.cq_count = JANA_NVME_QUEUE_SLOTS;
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_ERR_OVERFLOW);
    nvme.cq_count = 0U;
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_OK);
    nvme.next_seq_tag = UINT64_MAX;
    ASSERT_TRUE(jana_nvme_append_log(&nvme, 1ULL, 2ULL, 0ULL, &lba, &seq) == JANA_OK);
    ASSERT_TRUE(nvme.next_seq_tag == UINT64_MAX);

    /* Corrupted state checks */
    nvme.linux_main_ssd_default = false;
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_ERR_NOT_INITIALIZED);
    nvme.linux_main_ssd_default = true;
    nvme.next_seq_tag = 0ULL;
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_ERR_NOT_INITIALIZED);
    nvme.next_seq_tag = 1ULL;
    nvme.log_write_offset = cfg.lba_window_count;
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_ERR_NOT_INITIALIZED);
    nvme.log_write_offset = 0ULL;
    nvme.sq_head = JANA_NVME_QUEUE_SLOTS;
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_ERR_NOT_INITIALIZED);
    nvme.sq_head = 0U;
    nvme.sq_tail = JANA_NVME_QUEUE_SLOTS;
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_ERR_NOT_INITIALIZED);
    nvme.sq_tail = 0U;
    nvme.sq_count = JANA_NVME_QUEUE_SLOTS + 1U;
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_ERR_NOT_INITIALIZED);
    nvme.sq_count = 0U;
    nvme.cq_head = JANA_NVME_QUEUE_SLOTS;
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_ERR_NOT_INITIALIZED);
    nvme.cq_head = 0U;
    nvme.cq_tail = JANA_NVME_QUEUE_SLOTS;
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_ERR_NOT_INITIALIZED);
    nvme.cq_tail = 0U;
    nvme.cq_count = JANA_NVME_QUEUE_SLOTS + 1U;
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_ERR_NOT_INITIALIZED);
    nvme.cq_count = 0U;
    nvme.log_write_idx = JANA_NVME_LOG_SLOTS;
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_ERR_NOT_INITIALIZED);
    nvme.log_write_idx = 0U;
    nvme.log_count = JANA_NVME_LOG_SLOTS + 1U;
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_ERR_NOT_INITIALIZED);
}

static void test_mcdc_space(void)
{
    /* Extra MC/DC condition coverage for space_part.c */
    static jana_space_config_t cfg;
    static jana_space_state_t st;
    uint64_t next_cr3 = 0ULL;
    bool scrub = false;
    bool allowed = false;

    ASSERT_TRUE(!jana_space_regions_disjoint(0x01000000ULL, 4096ULL, 0x02000000ULL, 0ULL));
    ASSERT_TRUE(!jana_space_regions_disjoint(0x01000000ULL, 4096ULL, UINT64_MAX - 10ULL, 20ULL));
    ASSERT_TRUE(!jana_space_regions_disjoint(0x02000000ULL, 4096ULL, 0x01000000ULL, 0x02000000ULL));

    cfg = make_valid_space_cfg();
    cfg.num_partitions = 8U;
    for (uint32_t p = 0U; p < 8U; p++) {
        uint64_t base = 0x01000000ULL * (uint64_t)(p + 1U);
        cfg.partitions[p].code_region.base_addr = base;
        cfg.partitions[p].code_region.size_bytes = 0x10000ULL;
        cfg.partitions[p].data_region.base_addr = base + 0x10000ULL;
        cfg.partitions[p].data_region.size_bytes = 0x10000ULL;
        cfg.partitions[p].stack_region.base_addr = base + 0x20000ULL;
        cfg.partitions[p].stack_region.size_bytes = 0x10000ULL;
        cfg.partitions[p].pml4_phys_addr = base + 0x30000ULL;
        cfg.partitions[p].partition_id = p;
        cfg.partitions[p].ring = JANA_RING3_USER;
    }
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_OK);
    cfg.partitions[7].code_region = cfg.partitions[0].code_region;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.partitions[7].code_region.base_addr = 0x08000000ULL;
    cfg.partitions[6].code_region = cfg.partitions[0].code_region;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.partitions[6].code_region.base_addr = 0x07000000ULL;
    cfg.partitions[5].code_region = cfg.partitions[0].code_region;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.partitions[5].code_region.base_addr = 0x06000000ULL;
    cfg.partitions[4].code_region = cfg.partitions[0].code_region;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.partitions[4].code_region.base_addr = 0x05000000ULL;
    cfg.partitions[3].code_region = cfg.partitions[0].code_region;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg.partitions[3].code_region.base_addr = 0x04000000ULL;
    cfg.partitions[2].code_region = cfg.partitions[0].code_region;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_space_cfg();
    cfg.partitions[0].partition_id = 99U;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_space_cfg();
    cfg.partitions[0].pml4_phys_addr = JANA_SPACE_MAX_PHYS_ADDR;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_space_cfg();
    cfg.partitions[0].pml4_phys_addr = 0x01030001ULL;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_space_cfg();
    cfg.partitions[0].code_region.size_bytes = 512ULL;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_space_cfg();
    cfg.partitions[0].code_region.size_bytes = 0x1001ULL;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_space_cfg();
    cfg.partitions[0].data_region.size_bytes = 512ULL;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_space_cfg();
    cfg.partitions[0].stack_region.size_bytes = 512ULL;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_space_cfg();
    cfg.partitions[0].stack_region = cfg.partitions[0].data_region;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_space_cfg();
    cfg.caps[0].receiver_partition_id = 99U;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);
    cfg = make_valid_space_cfg();
    cfg.num_partitions = JANA_MAX_PARTITIONS + 1U;
    ASSERT_TRUE(jana_space_validate_config(&cfg) == JANA_ERR_INVALID_ARG);

    cfg = make_valid_space_cfg();
    ASSERT_TRUE(jana_space_init(&st, &cfg) == JANA_OK);
    ASSERT_TRUE(jana_space_check_ipc_cap(&st, 0U, 99U, JANA_CAP_READ, &allowed) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_space_check_ipc_cap(&st, 0U, 2U, JANA_CAP_READ, &allowed) == JANA_OK && !allowed);
    ASSERT_TRUE(jana_space_check_ipc_cap(&st, 0U, 1U, JANA_CAP_TELEMETRY_RO, &allowed) == JANA_OK && !allowed);

    st.context_switch_count = UINT32_MAX;
    st.tlb_flush_count = UINT32_MAX;
    st.reg_scrub_count = UINT32_MAX;
    ASSERT_TRUE(jana_space_switch_partition(&st, 1U, &next_cr3, &scrub) == JANA_OK);
    st.active_partition_id = 99U;
    ASSERT_TRUE(jana_space_switch_partition(&st, 0U, &next_cr3, &scrub) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_space_check_ipc_cap(&st, 0U, 1U, JANA_CAP_READ, &allowed) == JANA_ERR_NOT_INITIALIZED);
}

static void test_mcdc_pthread(void)
{
    /* Extra MC/DC condition coverage for posix_pthread.c */
    static jana_pthread_table_t tbl;
    uint32_t tid0 = 0U;
    uint32_t tid1 = 0U;
    uint32_t best = 0U;
    uint32_t mid = 0U;
    uint32_t sid = 0U;

    ASSERT_TRUE(jana_pthread_table_init(&tbl, 0U) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_pthread_create(&tbl, 20U, 1U, &tid0) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_pthread_create(&tbl, 10U, 2U, &tid1) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == JANA_POSIX_OK && best == tid0);
    ASSERT_TRUE(jana_pthread_create(&tbl, JANA_SCHED_PRIO_MAX + 1U, 3U, &best) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_mutex_init(&tbl, JANA_PTHREAD_PRIO_PROTECT, 0U, &mid) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_mutex_init(&tbl, JANA_PTHREAD_PRIO_PROTECT, JANA_SCHED_PRIO_MAX + 1U, &mid) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_mutex_init(&tbl, JANA_PTHREAD_PRIO_PROTECT, 24U, &mid) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_pthread_mutex_lock(&tbl, 99U, mid) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_mutex_lock(&tbl, tid0, 99U) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_mutex_unlock(&tbl, 99U, mid) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_mutex_unlock(&tbl, tid0, 99U) == -JANA_EINVAL);
    ASSERT_TRUE(jana_pthread_mutex_unlock(&tbl, tid0, mid) == -JANA_EPERM);
    ASSERT_TRUE(jana_sem_init(&tbl, 1U, &sid) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_sem_trywait(&tbl, 99U) == -JANA_EINVAL);
    ASSERT_TRUE(jana_sem_post(&tbl, 99U) == -JANA_EINVAL);

    tbl.partition_id = JANA_MAX_PARTITIONS;
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == -JANA_EINVAL);
    tbl.partition_id = 0U;
    tbl.thread_count = JANA_MAX_THREADS + 1U;
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == -JANA_EINVAL);
    tbl.thread_count = 2U;
    tbl.mutex_count = JANA_MAX_MUTEXES + 1U;
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == -JANA_EINVAL);
    tbl.mutex_count = 1U;
    tbl.sem_count = JANA_MAX_SEMS + 1U;
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == -JANA_EINVAL);
    tbl.sem_count = 1U;
    tbl.threads[0].base_priority = 0U;
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == -JANA_EINVAL);
    tbl.threads[0].base_priority = 20U;
    tbl.threads[0].effective_priority = 10U;
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == -JANA_EINVAL);
    tbl.threads[0].effective_priority = JANA_SCHED_PRIO_MAX + 1U;
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == -JANA_EINVAL);
    tbl.threads[0].effective_priority = 20U;
    tbl.mutexes[0].protocol = 99U;
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == -JANA_EINVAL);
    tbl.mutexes[0].protocol = JANA_PTHREAD_PRIO_PROTECT;
    tbl.mutexes[0].prioceiling = 0U;
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == -JANA_EINVAL);
    tbl.mutexes[0].prioceiling = JANA_SCHED_PRIO_MAX + 1U;
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == -JANA_EINVAL);
    tbl.mutexes[0].prioceiling = 24U;
    tbl.mutexes[0].locked = true;
    tbl.mutexes[0].owner_tid = 99U;
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == -JANA_EINVAL);
    tbl.mutexes[0].locked = false;
    tbl.sems[0].initialized = false;
    ASSERT_TRUE(jana_pthread_select_next(&tbl, &best) == -JANA_EINVAL);
}

static void test_mcdc_shell(void)
{
    /* Extra MC/DC condition coverage for jana_shell.c */
    static jana_shell_parsed_t parsed;
    static jana_shell_telemetry_t telem = {
        .core_major_frames = { 0ULL, 0ULL, 0ULL, 0ULL },
        .mono_sec = 1LL,
        .mono_nsec = 500LL,
        .core_active_partition = { 0U, 0U, 0U, 0U },
        .num_cores = 1U,
        .num_partitions = 1U,
        .major_frame_ticks = 4U,
        .op_mode = JANA_MODE_OPERATIONAL,
        .hm_hb_state = JANA_HB_LOST,
        .pwr_max_cstate = JANA_PWR_C0,
        .space_isolation_active = false,
        .nxe_enabled = false,
        .smep_enabled = false,
        .smap_enabled = false,
        .hm_safe_mode = true,
        .ivshmem_ipc_ready = false,
        .pwr_cat_active = false,
        .pwr_pstate_locked = false
    };
    static char out[JANA_SHELL_OUT_MAX];
    static jana_slot_table_t slots;
    static jana_elf64_image_t img;
    size_t out_len = 0U;
    static const char *const extra_cmds[9] = {
        "status", "cores", "memmap", "trace", "hm", "ipc", "power", "app start 0", "app uninstall 0"
    };

    ASSERT_TRUE(jana_shell_execute(&parsed, NULL, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, NULL, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, NULL) == JANA_ERR_NULL_PTR);
    telem.num_cores = JANA_MAX_CORES + 1U;
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_INVALID_ARG);
    telem.num_cores = 1U;
    telem.num_partitions = 0U;
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_INVALID_ARG);
    telem.num_partitions = JANA_MAX_PARTITIONS + 1U;
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_INVALID_ARG);
    telem.num_partitions = 1U;
    telem.mono_sec = -1LL;
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_INVALID_ARG);
    telem.mono_sec = 1LL;
    telem.mono_nsec = -1LL;
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_INVALID_ARG);
    telem.mono_nsec = JANA_NSEC_PER_SEC;
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_INVALID_ARG);
    telem.mono_nsec = 500LL;
    telem.major_frame_ticks = 0U;
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_INVALID_ARG);
    telem.major_frame_ticks = 4U;

    {
        static const char *const near_miss_cmds[58] = {
            "helx", "hx", "hexx",
            "statux", "xtatus", "sxatus",
            "px", "xp",
            "corex", "xores",
            "clocx", "xlock",
            "schex", "xched",
            "memmax", "xemmap",
            "tracx", "xrace",
            "hx", "xm",
            "ipx", "xpc",
            "powex", "xower",
            "modx", "xode",
            "mode ox", "mode xp",
            "mode operationax", "mode xperational", "mode oxerational", "mode opxrational",
            "mode opexational", "mode operxtional", "mode operaxional", "mode operatxonal",
            "mode operatixnal", "mode operatioxal", "mode operationxl",
            "mode mainx", "mode xaint",
            "mode maintenancx", "mode xaintenance", "mode mxintenance", "mode maxntenance",
            "mode maixtenance", "mode mainxenance", "mode maintxnance", "mode mainteance",
            "mode maintenxnce", "mode maintenaxce", "mode maintenanxe",
            "apx", "xpp",
            "app lisx", "app xist",
            "help x", "status x"
        };
        for (uint32_t i = 0U; i < 58U; i++) {
            ASSERT_TRUE(jana_shell_parse_line(near_miss_cmds[i], strlen(near_miss_cmds[i]), &parsed) == JANA_OK);
            ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
        }
    }
    {
        static const char *const app_near_miss[25] = {
            "app statux 0", "app xtatus 0",
            "app instalx 0", "app xnstall 0", "app ixstall 0", "app inxtall 0",
            "app insxall 0", "app instxll 0", "app instaxl 0",
            "app starx 0", "app xtart 0",
            "app stox 0", "app xtop 0",
            "app uninstalx 0", "app xninstall 0", "app uxinstall 0", "app unxnstall 0",
            "app unixstall 0", "app uninxtall 0", "app uninsxall 0", "app uninstxll 0",
            "app uninstaxl 0",
            "app status 9", "app status", "app x"
        };
        for (uint32_t i = 0U; i < 25U; i++) {
            ASSERT_TRUE(jana_shell_parse_line(app_near_miss[i], strlen(app_near_miss[i]), &parsed) == JANA_OK);
            ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
        }
    }
    parsed.cmd_id = JANA_SHELL_CMD_APP;
    parsed.subcmd = JANA_SHELL_SUB_APP_STATUS;
    parsed.argc = 3U;
    parsed.has_slot_arg = false;
    parsed.target_slot = 0U;
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
    ASSERT_TRUE(jana_shell_parse_line("   ", 3U, &parsed) == JANA_OK);
    ASSERT_TRUE(jana_shell_parse_line("help", 4U, &parsed) == JANA_OK);
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_MIN_OUT_CAP, &out_len) == JANA_OK);

    for (uint32_t i = 0U; i < 9U; i++) {
        ASSERT_TRUE(jana_shell_parse_line(extra_cmds[i], strlen(extra_cmds[i]), &parsed) == JANA_OK);
        ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
        ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_MIN_OUT_CAP, &out_len) == JANA_OK);
    }
    ASSERT_TRUE(jana_shell_parse_line("app stop 0", 10U, &parsed) == JANA_OK);
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
    ASSERT_TRUE(jana_shell_parse_line("app status 0 extra", 18U, &parsed) == JANA_OK);
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
    ASSERT_TRUE(jana_shell_parse_line("app list extra", 14U, &parsed) == JANA_OK);
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);

    ASSERT_TRUE(jana_slot_table_init(&slots, 4U, JANA_MODE_OPERATIONAL) == JANA_OK);
    ASSERT_TRUE(jana_shell_dispatch(&parsed, NULL, &img, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, NULL, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, NULL, JANA_SHELL_OUT_MAX, &out_len) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX, NULL) == JANA_ERR_NULL_PTR);
    ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX + 1U, &out_len) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_shell_parse_line("mode op extra", 13U, &parsed) == JANA_OK);
    ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
    ASSERT_TRUE(jana_shell_parse_line("help", 4U, &parsed) == JANA_OK);
    ASSERT_TRUE(jana_shell_dispatch(&parsed, &slots, &img, &telem, out, JANA_SHELL_OUT_MAX, &out_len) == JANA_OK);
}

static void test_mcdc_hm_pwr(void)
{
    /* Extra MC/DC condition coverage for hm.c, power_mgr.c */
    static jana_hm_config_t hcfg;
    static jana_hm_state_t hm;
    static jana_hm_hb_t hb;
    static jana_pwr_config_t pcfg;
    static jana_pwr_state_t pwr;
    uint32_t hb_st = 0U;

    hcfg = make_valid_hm_cfg();
    ASSERT_TRUE(jana_hm_init(&hm, &hcfg) == JANA_OK);
    ASSERT_TRUE(jana_hm_hb_init(&hb, 2U, 2U) == JANA_OK);
    hb.grace_ticks = 0U;
    ASSERT_TRUE(jana_hm_hb_feed(&hb, 1ULL) == JANA_ERR_NOT_INITIALIZED);
    hb.grace_ticks = 2U;
    hb.missed_ticks = JANA_HM_HB_MAX_TIMEOUT;
    ASSERT_TRUE(jana_hm_hb_tick(&hb, &hm, 2U, 1ULL, &hb_st) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_hm_hb_init(&hb, 2U, JANA_HM_HB_MAX_TIMEOUT + 1U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_hm_hb_init(&hb, 2U, 0U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_hm_hb_init(&hb, JANA_HM_HB_MAX_TIMEOUT + 1U, 2U) == JANA_ERR_INVALID_ARG);

    pcfg = make_valid_pwr_cfg();
    pcfg.guard_band_ns = JANA_PWR_MAX_GUARD_NS + 1ULL;
    ASSERT_TRUE(jana_pwr_validate_config(&pcfg) == JANA_ERR_INVALID_ARG);
    pcfg = make_valid_pwr_cfg();
    pcfg.max_allowed_cstate = JANA_PWR_MAX_STATES;
    ASSERT_TRUE(jana_pwr_validate_config(&pcfg) == JANA_ERR_INVALID_ARG);
    pcfg = make_valid_pwr_cfg();
    pcfg.fixed_pstate_ratio = 0U;
    ASSERT_TRUE(jana_pwr_validate_config(&pcfg) == JANA_ERR_INVALID_ARG);
    pcfg = make_valid_pwr_cfg();
    pcfg.states[1].entry_latency_ns = JANA_PWR_MAX_LATENCY_NS + 1ULL;
    ASSERT_TRUE(jana_pwr_validate_config(&pcfg) == JANA_ERR_INVALID_ARG);
    pcfg = make_valid_pwr_cfg();
    pcfg.states[1].exit_latency_ns = JANA_PWR_MAX_LATENCY_NS + 1ULL;
    ASSERT_TRUE(jana_pwr_validate_config(&pcfg) == JANA_ERR_INVALID_ARG);
    pcfg = make_valid_pwr_cfg();
    ASSERT_TRUE(jana_pwr_init(&pwr, &pcfg, JANA_MODE_MAINTENANCE) == JANA_OK);
    ASSERT_TRUE(jana_pwr_set_policy(&pwr, 0U, JANA_PWR_MAX_GUARD_NS + 1ULL, true) == JANA_ERR_INVALID_ARG);
}

static void test_mcdc_m7_core(void) __attribute__((noinline));
static void test_mcdc_m7_core(void)
{
    /* Milestone 7 targeted MC/DC hardening - core/POSIX/IPC (zero kernel changes). */
    static jana_hm_config_t hcfg;
    static jana_hm_state_t hm;
    static jana_hm_hb_t hb;
    static jana_pwr_config_t pcfg;
    static jana_pwr_state_t pwr;
    static jana_pthread_table_t ptbl;
    static jana_ipc_table_t itbl;
    static jana_spsc_ring_t spsc;
    static jana_ivshmem_wire_t wire;
    static jana_posix_clock_t clk;
    static jana_timespec_t req;
    static jana_timespec_t dl;
    static jana_ivshmem_msg_t msg;
    static jana_ipc_msg_t smsg;
    static jana_hm_trace_entry_t tr_ent;
    static const char shm_s1[JANA_POSIX_IPC_NAME_MAX] = "/s1";
    static const char shm_s2[JANA_POSIX_IPC_NAME_MAX] = "/s1_longer";
    static const char mq_m1[JANA_POSIX_IPC_NAME_MAX] = "/m1";
    static const char mq_m2[JANA_POSIX_IPC_NAME_MAX] = "/m1_long";
    uint32_t out_u32 = 0U;
    uint32_t out_u32_b = 0U;
    uint32_t act = 0U;
    int32_t fd = -1;
    int32_t fd2 = -1;
    int32_t mqd1 = -1;
    int32_t mqd2 = -1;

    (void)memset(&clk, 0, sizeof(clk));
    (void)memset(&req, 0, sizeof(req));
    req.tv_nsec = 500000000LL;
    (void)memset(&dl, 0, sizeof(dl));
    (void)memset(&msg, 0, sizeof(msg));
    msg.seq = 1ULL;
    msg.msg_type = 1U;
    msg.payload_bytes = 4U;
    (void)memset(&smsg, 0, sizeof(smsg));
    smsg.src_core = 0U;
    smsg.dst_core = 1U;
    smsg.src_partition = 0U;
    smsg.dst_partition = 1U;
    smsg.tag = 1U;
    smsg.payload = 1U;
    (void)memset(&tr_ent, 0, sizeof(tr_ent));

    /* 1. hm.c: corrupted trace & heartbeat & fault_class combinations */
    hcfg = make_valid_hm_cfg();
    ASSERT_TRUE(jana_hm_init(&hm, &hcfg) == JANA_OK);
    hm.trace.count = JANA_TRACE_SLOTS + 1U;
    ASSERT_TRUE(jana_hm_trace_read(&hm.trace, 0U, &tr_ent) == JANA_ERR_NOT_INITIALIZED);
    hm.trace.count = 1U;
    hm.trace.write_idx = 0U;
    ASSERT_TRUE(jana_hm_trace_read(&hm.trace, 0U, &tr_ent) == JANA_ERR_NOT_INITIALIZED);
    hm.trace.count = 0U;
    hm.trace.write_idx = JANA_TRACE_SLOTS;
    ASSERT_TRUE(jana_hm_trace_read(&hm.trace, 0U, &tr_ent) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_hm_init(&hm, &hcfg) == JANA_OK);
    ASSERT_TRUE(jana_hm_report_fault(&hm, 0U, JANA_HM_MAX_FAULT_CLASSES, 1ULL, 0ULL, 0ULL, &act) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_hm_hb_init(&hb, 2U, 2U) == JANA_OK);
    hb.initialized = false;
    ASSERT_TRUE(jana_hm_hb_feed(&hb, 1ULL) == JANA_ERR_NOT_INITIALIZED);
    hb.initialized = true;
    hm.initialized = false;
    ASSERT_TRUE(jana_hm_hb_tick(&hb, &hm, 1U, 1ULL, &out_u32) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_hm_init(&hm, &hcfg) == JANA_OK);
    hm.initialized = true;
    hm.safe_mode = false;
    hm.num_partitions = 0U;
    ASSERT_TRUE(jana_hm_report_fault(&hm, 0U, JANA_HM_FAULT_UD, 1ULL, 0ULL, 0ULL, &act) == JANA_ERR_NOT_INITIALIZED);

    /* 2. power_mgr.c: unsupported state, corrupted config, invalid mode, max_cstate filter */
    pcfg = make_valid_pwr_cfg();
    pcfg.states[1].supported = false;
    ASSERT_TRUE(jana_pwr_init(&pwr, &pcfg, JANA_MODE_OPERATIONAL) == JANA_OK);
    ASSERT_TRUE(jana_pwr_select_cstate(&pwr, 0U, 100000000ULL, &out_u32) == JANA_OK);
    pcfg = make_valid_pwr_cfg();
    ASSERT_TRUE(jana_pwr_init(&pwr, &pcfg, 99U) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_pwr_init(&pwr, &pcfg, JANA_MODE_OPERATIONAL) == JANA_OK);
    pwr.config.fixed_pstate_ratio = 0U;
    ASSERT_TRUE(jana_pwr_select_cstate(&pwr, 0U, 1000ULL, &out_u32) == JANA_ERR_NOT_INITIALIZED);

    /* 3. posix_pthread.c: mutex unlock, nanosleep NULL/flags/uninit/carry */
    ASSERT_TRUE(jana_pthread_table_init(&ptbl, 0U) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_pthread_create(&ptbl, 5U, 1U, &out_u32) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_pthread_mutex_init(&ptbl, JANA_PTHREAD_PRIO_NONE, 20U, &out_u32_b) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_pthread_mutex_lock(&ptbl, out_u32_b, out_u32) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_pthread_mutex_unlock(&ptbl, out_u32_b, out_u32) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_clock_nanosleep_deadline(NULL, JANA_CLOCK_MONOTONIC, 0, &req, &dl) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_nanosleep_deadline(&clk, JANA_CLOCK_MONOTONIC, 0, NULL, &dl) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_nanosleep_deadline(&clk, JANA_CLOCK_MONOTONIC, 0, &req, NULL) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_nanosleep_deadline(&clk, JANA_CLOCK_MONOTONIC, 0, &req, &dl) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_init(&clk, 1000000LL) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_clock_nanosleep_deadline(&clk, JANA_CLOCK_MONOTONIC, 99, &req, &dl) == -JANA_EINVAL);
    ASSERT_TRUE(jana_posix_clock_nanosleep_deadline(&clk, JANA_CLOCK_MONOTONIC, JANA_TIMER_ABSTIME, &req, &dl) == JANA_POSIX_OK);
    clk.mono_nsec = 600000000LL;
    ASSERT_TRUE(jana_posix_clock_nanosleep_deadline(&clk, JANA_CLOCK_MONOTONIC, 0, &req, &dl) == JANA_POSIX_OK);
    ASSERT_TRUE(dl.tv_sec == 1LL && dl.tv_nsec == 100000000LL);

    /* 4. posix_ipc.c: munmap after close frees in_use, different shm/mq name len */
    ASSERT_TRUE(jana_ipc_table_init(&itbl) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_shm_open(&itbl, shm_s1, JANA_O_CREAT | JANA_O_RDWR, 0x05000000ULL, &fd) == JANA_POSIX_OK);
    ASSERT_TRUE(fd >= JANA_POSIX_SHM_FD_BASE);
    ASSERT_TRUE(jana_posix_shm_open(&itbl, shm_s2, JANA_O_CREAT | JANA_O_RDWR, 0x05001000ULL, &fd2) == JANA_POSIX_OK);
    ASSERT_TRUE(fd2 >= JANA_POSIX_SHM_FD_BASE);
    ASSERT_TRUE(jana_posix_shm_mmap(&itbl, fd, 4096U, JANA_PROT_READ | JANA_PROT_WRITE, JANA_MAP_SHARED, 0U, &out_u32, &out_u32_b) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_shm_close(&itbl, fd) == JANA_POSIX_OK);
    ASSERT_TRUE(jana_posix_shm_munmap(&itbl, out_u32, 4096U) == JANA_POSIX_OK);
    ASSERT_TRUE(!itbl.shm[0].in_use);
    ASSERT_TRUE(jana_posix_mq_open(&itbl, mq_m1, JANA_O_CREAT | JANA_O_RDWR, 4U, 8U, &mqd1) == JANA_POSIX_OK);
    ASSERT_TRUE(mqd1 >= JANA_POSIX_MQD_BASE);
    ASSERT_TRUE(jana_posix_mq_open(&itbl, mq_m2, JANA_O_CREAT | JANA_O_RDWR, 4U, 8U, &mqd2) == JANA_POSIX_OK);
    ASSERT_TRUE(mqd2 >= JANA_POSIX_MQD_BASE);

    /* 5. spsc_ring.c & ivshmem_ipc.c: corrupted tail/payload bounds */
    ASSERT_TRUE(jana_spsc_init(&spsc, 0U, 1U) == JANA_OK);
    spsc.tail = JANA_SPSC_SLOTS;
    ASSERT_TRUE(jana_spsc_count(&spsc, &out_u32) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_spsc_enqueue(&spsc, &smsg) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_spsc_dequeue(&spsc, &smsg) == JANA_ERR_NOT_INITIALIZED);

    ASSERT_TRUE(jana_ivshmem_wire_init(&wire) == JANA_OK);
    ASSERT_TRUE(jana_ivshmem_send(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &msg) == JANA_OK);
    wire.rtos_to_linux.slots[0].payload_bytes = JANA_IVSHMEM_IPC_MAX_BYTES + 1U;
    ASSERT_TRUE(jana_ivshmem_recv(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &msg) == JANA_ERR_NOT_INITIALIZED);
    wire.rtos_to_linux.tail = JANA_IVSHMEM_IPC_SLOTS;
    ASSERT_TRUE(jana_ivshmem_ring_count(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &out_u32) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_ivshmem_send(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &msg) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_ivshmem_recv(&wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &msg) == JANA_ERR_NOT_INITIALIZED);
}

static void test_mcdc_m7_space_and_slots(void) __attribute__((noinline));
static void test_mcdc_m7_space_and_slots(void)
{
    static jana_slot_table_t slots;
    static jana_elf64_image_t img;
    static jana_space_config_t scfg;
    static jana_space_state_t sp;
    uint64_t next_cr3 = 0ULL;
    bool scrub = false;
    bool sw = false;

    /* 6. slot_loader.c: corrupted slot metadata, image fit rejections, scrub saturation */
    ASSERT_TRUE(jana_slot_table_init(&slots, 4U, JANA_MODE_MAINTENANCE) == JANA_OK);
    slots.slots[0].slot_id = 3U;
    ASSERT_TRUE(jana_slot_set_mode(&slots, JANA_MODE_OPERATIONAL) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_slot_table_init(&slots, 4U, JANA_MODE_MAINTENANCE) == JANA_OK);
    slots.slots[0].entry_vaddr = 1ULL;
    ASSERT_TRUE(jana_slot_set_mode(&slots, JANA_MODE_OPERATIONAL) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_slot_table_init(&slots, 4U, JANA_MODE_MAINTENANCE) == JANA_OK);
    slots.op_mode = 9U;
    ASSERT_TRUE(jana_slot_set_mode(&slots, JANA_MODE_OPERATIONAL) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_slot_table_init(&slots, 4U, JANA_MODE_MAINTENANCE) == JANA_OK);
    slots.slots[0].phys_size = 0ULL;
    ASSERT_TRUE(jana_slot_validate_image_fit(&slots.slots[0], &img) == JANA_ERR_INVALID_ARG);
    ASSERT_TRUE(jana_slot_table_init(&slots, 4U, JANA_MODE_MAINTENANCE) == JANA_OK);
    (void)memset(&img, 0, sizeof(img));
    img.magic = JANA_ELF_MAGIC;
    img.elf_class = JANA_ELF_CLASS64;
    img.elf_data = JANA_ELF_DATA2LSB;
    img.elf_type = JANA_ELF_ET_EXEC;
    img.machine = JANA_ELF_EM_X86_64;
    img.phnum = 1U;
    img.entry_vaddr = slots.slots[0].phys_base + 0x1000ULL;
    img.phdrs[0].p_type = JANA_ELF_PT_LOAD;
    img.phdrs[0].flags = JANA_ELF_PF_R | JANA_ELF_PF_X;
    img.phdrs[0].vaddr = slots.slots[0].phys_base + 0x1000ULL;
    img.phdrs[0].filesz = 0x1000ULL;
    img.phdrs[0].memsz = 0x1000ULL;
    img.integrity_tag = 0ULL;
    ASSERT_TRUE(jana_slot_validate_image_fit(&slots.slots[0], &img) == JANA_ERR_INVALID_ARG);
    img.integrity_tag = jana_slot_compute_integrity(&img);
    img.phdrs[0].memsz = 0ULL;
    ASSERT_TRUE(jana_slot_validate_image_fit(&slots.slots[0], &img) == JANA_ERR_INVALID_ARG);
    img.phdrs[0].memsz = 0x1000ULL;
    img.phdrs[0].filesz = 0x2000ULL;
    ASSERT_TRUE(jana_slot_validate_image_fit(&slots.slots[0], &img) == JANA_ERR_INVALID_ARG);
    img.phdrs[0].filesz = 0x1000ULL;
    img.phdrs[0].vaddr = slots.slots[0].phys_base - 0x1000ULL;
    ASSERT_TRUE(jana_slot_validate_image_fit(&slots.slots[0], &img) == JANA_ERR_INVALID_ARG);
    img.phdrs[0].vaddr = slots.slots[0].phys_base + 0x1000ULL;
    img.integrity_tag = jana_slot_compute_integrity(&img);
    ASSERT_TRUE(jana_slot_install(&slots, 0U, &img, 1U) == JANA_OK);
    slots.slots[0].scrub_count = UINT32_MAX;
    ASSERT_TRUE(jana_slot_uninstall(&slots, 0U) == JANA_OK);
    ASSERT_TRUE(slots.slots[0].scrub_count == UINT32_MAX);

    /* 7. space_part.c: size < PAGE_SIZE, uninitialized switch/cap checks */
    scfg = make_valid_space_cfg();
    scfg.partitions[0].code_region.size_bytes = 512ULL;
    ASSERT_TRUE(jana_space_validate_config(&scfg) == JANA_ERR_INVALID_ARG);
    scfg = make_valid_space_cfg();
    ASSERT_TRUE(jana_space_init(&sp, &scfg) == JANA_OK);
    sp.config.num_partitions = 0U;
    ASSERT_TRUE(jana_space_switch_partition(&sp, 0U, &next_cr3, &scrub) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_space_check_ipc_cap(&sp, 0U, 1U, JANA_CAP_READ, &sw) == JANA_ERR_NOT_INITIALIZED);
}

static void test_mcdc_m7_mc_nvme_shell(void) __attribute__((noinline));
static void test_mcdc_m7_mc_nvme_shell(void)
{
    static jana_mc_schedule_config_t mccfg;
    static jana_mc_sched_state_t mc;
    static jana_nvme_vtd_config_t ncfg;
    static jana_nvme_state_t nvme;
    static jana_shell_parsed_t parsed;
    static jana_shell_telemetry_t telem;
    static char out[JANA_SHELL_OUT_MAX];
    static jana_nvme_cqe_t cqe;
    static jana_nvme_log_record_t rec;
    uint32_t out_u32 = 0U;
    bool sw = false;
    size_t out_len = 0U;
    uint64_t lba = 0ULL;
    uint64_t seq = 0ULL;

    (void)memset(&cqe, 0, sizeof(cqe));
    (void)memset(&rec, 0, sizeof(rec));

    /* 8. mc_sched.c: cross-core config & state corruption checks on cores 1..3 */
    mccfg = make_valid_mc_cfg();
    ASSERT_TRUE(jana_mc_sched_init(&mc, &mccfg) == JANA_OK);
    mc.core_states[1].config.num_partitions = 1U;
    ASSERT_TRUE(jana_mc_sched_tick_core(&mc, 0U, &out_u32, &sw) == JANA_ERR_NOT_INITIALIZED);
    ASSERT_TRUE(jana_mc_sched_init(&mc, &mccfg) == JANA_OK);
    ASSERT_TRUE(jana_mc_sched_get_active_partition(&mc, 3U, &out_u32) == JANA_ERR_INVALID_ARG);

    /* 9. ring3_nvme.c: overwrite LBA with newer seq_tag so seq_tag > best.seq_tag flips */
    ncfg = make_valid_nvme_cfg();
    ncfg.lba_window_count = 1U;
    ASSERT_TRUE(jana_nvme_init(&nvme, &ncfg) == JANA_OK);
    ASSERT_TRUE(jana_nvme_append_log(&nvme, 11ULL, 22ULL, 0ULL, &lba, &seq) == JANA_OK);
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_OK);
    ASSERT_TRUE(jana_nvme_append_log(&nvme, 33ULL, 44ULL, 0ULL, &lba, &seq) == JANA_OK);
    ASSERT_TRUE(jana_nvme_complete_io(&nvme, &cqe) == JANA_OK);
    ASSERT_TRUE(jana_nvme_read_log_by_lba(&nvme, ncfg.lba_window_start, 0ULL, &rec) == JANA_OK);
    ASSERT_TRUE(rec.w0 == 33ULL && rec.w1 == 44ULL && rec.seq_tag == 2ULL);
    nvme.initialized = false;
    ASSERT_TRUE(jana_nvme_read_log_by_lba(&nvme, ncfg.lba_window_start, 0ULL, &rec) == JANA_ERR_NOT_INITIALIZED);

    /* 10. jana_shell.c: mode/app parse variants & out_cap boundary */
    (void)memset(&telem, 0, sizeof(telem));
    telem.num_cores = 2U;
    telem.num_partitions = 2U;
    telem.major_frame_ticks = 4U;
    telem.op_mode = JANA_MODE_MAINTENANCE;
    ASSERT_TRUE(jana_shell_parse_line("mode operational", 16U, &parsed) == JANA_OK);
    ASSERT_TRUE(parsed.subcmd == JANA_SHELL_SUB_MODE_OP);
    ASSERT_TRUE(jana_shell_parse_line("mode maintenance", 16U, &parsed) == JANA_OK);
    ASSERT_TRUE(parsed.subcmd == JANA_SHELL_SUB_MODE_MAINT);
    ASSERT_TRUE(jana_shell_parse_line("app install 0", 13U, &parsed) == JANA_OK);
    ASSERT_TRUE(parsed.subcmd == JANA_SHELL_SUB_APP_INSTALL);
    ASSERT_TRUE(jana_shell_parse_line("app status 0", 12U, &parsed) == JANA_OK);
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_MIN_OUT_CAP, &out_len) == JANA_OK);
    ASSERT_TRUE(jana_shell_parse_line("help", 4U, &parsed) == JANA_OK);
    ASSERT_TRUE(jana_shell_execute(&parsed, &telem, out, JANA_SHELL_MIN_OUT_CAP, &out_len) == JANA_OK);
}

static void test_mcdc_m7_hardening(void) __attribute__((noinline));
static void test_mcdc_m7_hardening(void)
{
    test_mcdc_m7_core();
    test_mcdc_m7_space_and_slots();
    test_mcdc_m7_mc_nvme_shell();
}

int main(void)
{
    test_sched_null_and_invalid_configs();
    test_sched_multi_frame_execution();
    test_sched_corrupted_state_detection_and_saturation();
    test_posix_time_and_sched();
    test_mc_sched();
    test_space_part();
    test_spsc_ring();
    test_posix_pthread_and_sync();
    test_shell();
    test_ivshmem_ipc();
    test_posix_ipc();
    test_slot_loader();
    test_health_monitor();
    test_power_mgr();
    test_ring3_eth();
    test_ring3_vtd_io();
    test_ring3_nvme();
    test_mcdc_space();
    test_mcdc_pthread();
    test_mcdc_shell();
    test_mcdc_hm_pwr();
    test_mcdc_m7_hardening();

    (void)printf("[JANA-TEST] Assertions run: %u, Failed: %u\n", g_tests_run, g_tests_failed);
    return (g_tests_failed == 0U) ? EXIT_SUCCESS : EXIT_FAILURE;
}
