/**
 * @file main.c
 * @brief Exemplo SDK Ring 3: Telemetria em tempo real via CLOCK_MONOTONIC, slot ID e RDTSC (zero heap).
 * @req HLR-POSIX-001, HLR-SHELL-005, HLR-IDE-004
 * @llr LLR-SLOT-001, LLR-IDE-007
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana_sdk.h"

#define JANA_TEL_TAG_PREFIX 0x54454C0000000000ULL /* "TEL" */
#define JANA_TEL_BYTE_MASK  0xFFULL
#define JANA_TEL_SEQ_MASK   0xFFFFULL
#define JANA_TEL_SLOT_SHIFT 24U

int jana_app_main(void)
{
    static jana_rt_timespec_t g_now;
    static uint64_t g_seq = 0ULL;

    for (;;) {
        uint64_t slot = jana_sys_get_slot_id();
        uint64_t tsc = jana_sys_rdtsc();
        uint64_t word = 0ULL;

        (void)jana_rt_clock_gettime(&g_now);
        g_seq += 1ULL;
        word = JANA_TEL_TAG_PREFIX |
               ((slot & JANA_TEL_BYTE_MASK) << JANA_TEL_SLOT_SHIFT) |
               (((tsc ^ (uint64_t)g_now.tv_nsec) & JANA_TEL_BYTE_MASK) << 16U) |
               (g_seq & JANA_TEL_SEQ_MASK);
        (void)jana_sys_heartbeat(word);
        jana_sys_yield();
    }
}
