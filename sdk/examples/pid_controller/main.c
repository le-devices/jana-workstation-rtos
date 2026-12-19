/**
 * @file main.c
 * @brief Exemplo SDK Ring 3: Controlador PID determinístico em ponto fixo Q16.16 (zero heap, zero FPU).
 * @req HLR-POSIX-001, HLR-SHELL-005, HLR-IDE-004
 * @llr LLR-SLOT-001, LLR-IDE-007
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana_sdk.h"

#define JANA_PID_TAG_PREFIX 0x5049440000000000ULL /* "PID" */

static jana_rt_pid_t g_pid;
static int32_t g_plant_state = 0;

int jana_app_main(void)
{
    int32_t setpoint = 1000;

    jana_rt_pid_init(&g_pid, 65536, 4096, 2048, -2000, 2000);
    for (;;) {
        int32_t u = jana_rt_pid_step(&g_pid, setpoint, g_plant_state);
        uint64_t word = JANA_PID_TAG_PREFIX | ((uint64_t)(uint32_t)u & 0xFFFFFFFFULL);

        g_plant_state += (u / 4);
        (void)jana_sys_heartbeat(word);
        jana_sys_yield();
    }
}
