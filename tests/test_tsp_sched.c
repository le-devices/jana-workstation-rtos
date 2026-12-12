/**
 * @file test_tsp_sched.c
 * @brief Suite de testes unitários no host para kernel/tsp_sched.c e posix/posix_time.c.
 * @req HLR-TSP-TIME-001, HLR-TSP-TIME-003, HLR-TSP-TIME-005, HLR-TSP-TIME-006, HLR-POSIX-002, HLR-MC-001, HLR-MC-002, HLR-MC-003
 * @llr LLR-SCHED-001, LLR-SCHED-002, LLR-SCHED-003, LLR-SCHED-004, LLR-SCHED-005, LLR-POSIX-001, LLR-POSIX-002, LLR-POSIX-003, LLR-MC-001, LLR-MC-002, LLR-MC-003, LLR-MC-004
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdlib.h>

#include "jana/mc_sched.h"
#include "jana/posix/jana_sched.h"
#include "jana/posix/jana_time.h"
#include "jana/posix/jana_unistd.h"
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

int main(void)
{
    test_sched_null_and_invalid_configs();
    test_sched_multi_frame_execution();
    test_sched_corrupted_state_detection_and_saturation();
    test_posix_time_and_sched();
    test_mc_sched();

    (void)printf("[JANA-TEST] Assertions run: %u, Failed: %u\n", g_tests_run, g_tests_failed);
    return (g_tests_failed == 0U) ? EXIT_SUCCESS : EXIT_FAILURE;
}
