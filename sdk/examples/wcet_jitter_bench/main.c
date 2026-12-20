/**
 * @file main.c
 * @brief Exemplo SDK Ring 3: Benchmark determinístico WCET & Jitter via RDTSC (zero heap, zero FPU/SSE).
 * @req HLR-POSIX-001, HLR-MC-001, HLR-SHELL-005, HLR-IDE-004
 * @llr LLR-SLOT-001, LLR-IDE-007
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana_sdk.h"

/* Heartbeat wire format:
 *   [63:48] = 0x5743 ("WC")
 *   [47:44] = metric kind (1=exec_min, 2=exec_max, 3=exec_avg, 4=preempt_jitter)
 *   [43:0]  = exact cycle count (clamped to 44-bit unsigned max)
 */
#define JANA_WCET_TAG_PREFIX   0x5743000000000000ULL /* "WC" */
#define JANA_WCET_KIND_MIN     1ULL
#define JANA_WCET_KIND_MAX     2ULL
#define JANA_WCET_KIND_AVG     3ULL
#define JANA_WCET_KIND_PJIT    4ULL
#define JANA_WCET_VAL_MASK     0x00000FFFFFFFFFFFULL
#define JANA_WCET_KIND_MASK    0xFULL
#define JANA_WCET_KIND_SHIFT   44U
#define JANA_WCET_FRAME_MASK   3ULL
#define JANA_WCET_FNV_OFFSET   2166136261U
#define JANA_WCET_FNV_PRIME    16777619U
#define JANA_WCET_SETPOINT     1000
#define JANA_WCET_KP_Q16       65536
#define JANA_WCET_KI_Q16       4096
#define JANA_WCET_KD_Q16       2048
#define JANA_WCET_OUT_MIN      (-2000)
#define JANA_WCET_OUT_MAX      2000
#define JANA_WCET_WORK_ITERS   16U
#define JANA_WCET_RING_SIZE    16U

typedef struct {
    uint64_t exec_min;
    uint64_t exec_max;
    uint64_t exec_sum;
    uint64_t exec_avg;
    uint64_t exec_jitter;
    uint64_t exec_samples;
    uint64_t preempt_min;
    uint64_t preempt_max;
    uint64_t preempt_sum;
    uint64_t preempt_avg;
    uint64_t preempt_jitter;
    uint64_t preempt_samples;
    uint64_t last_yield_tsc;
    uint64_t frame_seq;
    uint64_t snap_exec_min;
    uint64_t snap_exec_max;
    uint64_t snap_exec_avg;
    uint64_t snap_preempt_jitter;
    uint64_t ring[JANA_WCET_RING_SIZE];
    uint32_t ring_idx;
    int32_t plant_state;
    volatile uint32_t sink;
    jana_rt_timespec_t last_ts;
} jana_wcet_bench_state_t;

static jana_wcet_bench_state_t g_bench;
static jana_rt_pid_t g_bench_pid;

static uint64_t jana_wcet_pack_word(uint64_t kind, uint64_t value)
{
    uint64_t clamped = (value > JANA_WCET_VAL_MASK) ? JANA_WCET_VAL_MASK : value;
    return JANA_WCET_TAG_PREFIX | ((kind & JANA_WCET_KIND_MASK) << JANA_WCET_KIND_SHIFT) | clamped;
}

static uint32_t jana_wcet_run_deterministic_workload(void)
{
    uint32_t acc = JANA_WCET_FNV_OFFSET;
    uint32_t i = 0U;

    for (i = 0U; i < JANA_WCET_WORK_ITERS; i++) {
        int32_t u = jana_rt_pid_step(&g_bench_pid, JANA_WCET_SETPOINT, g_bench.plant_state);
        g_bench.plant_state += (u / 8);
        acc ^= (uint32_t)u;
        acc *= JANA_WCET_FNV_PRIME;
    }
    return acc;
}

int jana_app_main(void)
{
    g_bench.exec_min = UINT64_MAX;
    g_bench.exec_max = 0ULL;
    g_bench.exec_sum = 0ULL;
    g_bench.exec_avg = 0ULL;
    g_bench.exec_jitter = 0ULL;
    g_bench.exec_samples = 0ULL;
    g_bench.preempt_min = UINT64_MAX;
    g_bench.preempt_max = 0ULL;
    g_bench.preempt_sum = 0ULL;
    g_bench.preempt_avg = 0ULL;
    g_bench.preempt_jitter = 0ULL;
    g_bench.preempt_samples = 0ULL;
    g_bench.last_yield_tsc = 0ULL;
    g_bench.frame_seq = 0ULL;
    g_bench.snap_exec_min = 0ULL;
    g_bench.snap_exec_max = 0ULL;
    g_bench.snap_exec_avg = 0ULL;
    g_bench.snap_preempt_jitter = 0ULL;
    g_bench.ring_idx = 0U;
    g_bench.plant_state = 0;
    g_bench.sink = 1U;

    jana_rt_pid_init(&g_bench_pid, JANA_WCET_KP_Q16, JANA_WCET_KI_Q16, JANA_WCET_KD_Q16,
                     JANA_WCET_OUT_MIN, JANA_WCET_OUT_MAX);

    for (;;) {
        uint64_t t_resume = jana_sys_rdtsc();
        uint64_t t0 = 0ULL;
        uint64_t t1 = 0ULL;
        uint64_t exec_delta = 0ULL;
        uint64_t kind = JANA_WCET_KIND_MIN;
        uint64_t payload = 0ULL;

        /* 1. Measure preemption / yield return jitter across quantum boundary */
        if ((g_bench.last_yield_tsc != 0ULL) && (t_resume >= g_bench.last_yield_tsc)) {
            uint64_t p_delta = t_resume - g_bench.last_yield_tsc;
            if (p_delta < g_bench.preempt_min) {
                g_bench.preempt_min = p_delta;
            }
            if (p_delta > g_bench.preempt_max) {
                g_bench.preempt_max = p_delta;
            }
            if (g_bench.preempt_sum <= (UINT64_MAX - p_delta)) {
                g_bench.preempt_sum += p_delta;
                g_bench.preempt_samples += 1ULL;
            }
            if (g_bench.preempt_samples > 0ULL) {
                g_bench.preempt_avg = g_bench.preempt_sum / g_bench.preempt_samples;
                g_bench.preempt_jitter = g_bench.preempt_max - g_bench.preempt_min;
            }
        }

        /* 2. Measure fixed deterministic workload WCET in CPU cycles */
        (void)jana_rt_clock_gettime(&g_bench.last_ts);
        t0 = jana_sys_rdtsc();
        g_bench.sink = jana_wcet_run_deterministic_workload();
        t1 = jana_sys_rdtsc();

        exec_delta = (t1 >= t0) ? (t1 - t0) : 0ULL;
        if (exec_delta < g_bench.exec_min) {
            g_bench.exec_min = exec_delta;
        }
        if (exec_delta > g_bench.exec_max) {
            g_bench.exec_max = exec_delta;
        }
        if (g_bench.exec_sum <= (UINT64_MAX - exec_delta)) {
            g_bench.exec_sum += exec_delta;
            g_bench.exec_samples += 1ULL;
        }
        if (g_bench.exec_samples > 0ULL) {
            g_bench.exec_avg = g_bench.exec_sum / g_bench.exec_samples;
            g_bench.exec_jitter = g_bench.exec_max - g_bench.exec_min;
        }

        g_bench.ring[g_bench.ring_idx] = exec_delta;
        g_bench.ring_idx = (g_bench.ring_idx + 1U) % JANA_WCET_RING_SIZE;

        /* 3. Latch a coherent 4-word telemetry snapshot at each epoch start (kind=1)
         *    so partial ring cuts always satisfy 0 < min <= avg <= max. */
        kind = (g_bench.frame_seq & JANA_WCET_FRAME_MASK) + 1ULL;
        g_bench.frame_seq += 1ULL;
        if (kind == JANA_WCET_KIND_MIN) {
            g_bench.snap_exec_min = g_bench.exec_min;
            g_bench.snap_exec_max = g_bench.exec_max;
            g_bench.snap_exec_avg = g_bench.exec_avg;
            g_bench.snap_preempt_jitter = g_bench.preempt_jitter;
            payload = g_bench.snap_exec_min;
        } else if (kind == JANA_WCET_KIND_MAX) {
            payload = g_bench.snap_exec_max;
        } else if (kind == JANA_WCET_KIND_AVG) {
            payload = g_bench.snap_exec_avg;
        } else {
            payload = g_bench.snap_preempt_jitter;
        }

        (void)jana_sys_heartbeat(jana_wcet_pack_word(kind, payload));
        g_bench.last_yield_tsc = jana_sys_rdtsc();
        jana_sys_yield();
    }
}
