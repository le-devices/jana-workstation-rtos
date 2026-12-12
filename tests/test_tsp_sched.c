/**
 * @file test_tsp_sched.c
 * @brief Suite de testes unitários no host para todos os 7 módulos C verificados (M1+M2).
 * @req HLR-TSP-TIME-001, HLR-TSP-TIME-003, HLR-TSP-TIME-005, HLR-TSP-TIME-006, HLR-TSP-SPACE-003, HLR-TSP-SPACE-004, HLR-TSP-SPACE-006, HLR-POSIX-002, HLR-POSIX-004, HLR-MC-001, HLR-MC-002, HLR-MC-003, HLR-MC-005, HLR-SHELL-001, HLR-SHELL-002, HLR-SHELL-004
 * @llr LLR-SCHED-001, LLR-SCHED-002, LLR-SCHED-003, LLR-SCHED-004, LLR-SCHED-005, LLR-POSIX-001, LLR-POSIX-002, LLR-POSIX-003, LLR-MC-001, LLR-MC-002, LLR-MC-003, LLR-MC-004, LLR-SPACE-001, LLR-SPACE-002, LLR-SPACE-003, LLR-SPACE-004, LLR-SPSC-001, LLR-SPSC-002, LLR-PTHREAD-001, LLR-PTHREAD-002, LLR-PTHREAD-003, LLR-SHELL-001, LLR-SHELL-002, LLR-SHELL-003
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdlib.h>

#include "jana/mc_sched.h"
#include "jana/posix/jana_pthread.h"
#include "jana/posix/jana_sched.h"
#include "jana/posix/jana_time.h"
#include "jana/posix/jana_unistd.h"
#include "jana/shell.h"
#include "jana/space_part.h"
#include "jana/spsc_ring.h"
#include "jana/tsp_sched.h"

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

    (void)printf("[JANA-TEST] Assertions run: %u, Failed: %u\n", g_tests_run, g_tests_failed);
    return (g_tests_failed == 0U) ? EXIT_SUCCESS : EXIT_FAILURE;
}
