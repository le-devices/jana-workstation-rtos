/**
 * @file main.c
 * @brief Exemplo SDK Ring 3: Controlador PID determinístico em ponto fixo Q16.16 (zero heap, zero FPU).
 * @req HLR-POSIX-001, HLR-SHELL-005, HLR-IDE-004
 * @llr LLR-SLOT-001, LLR-IDE-007
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana_sdk.h"

#define JANA_PID_TAG_PREFIX   0x5049440000000000ULL /* "PID" */
#define JANA_PID_SETPOINT     1000
#define JANA_PID_KP_Q16       65536
#define JANA_PID_KI_Q16       4096
#define JANA_PID_KD_Q16       2048
#define JANA_PID_OUT_MIN      (-2000)
#define JANA_PID_OUT_MAX      2000
#define JANA_PID_PLANT_DIV    4
#define JANA_PID_PAYLOAD_MASK 0xFFFFFFFFULL

int jana_app_main(void)
{
    static jana_rt_pid_t g_pid;
    static int32_t g_plant_state = 0;
    int32_t setpoint = JANA_PID_SETPOINT;

    jana_rt_pid_init(&g_pid, JANA_PID_KP_Q16, JANA_PID_KI_Q16, JANA_PID_KD_Q16,
                     JANA_PID_OUT_MIN, JANA_PID_OUT_MAX);
    for (;;) {
        int32_t u = jana_rt_pid_step(&g_pid, setpoint, g_plant_state);
        uint64_t word = JANA_PID_TAG_PREFIX | ((uint64_t)(uint32_t)u & JANA_PID_PAYLOAD_MASK);

        g_plant_state += (u / JANA_PID_PLANT_DIV);
        (void)jana_sys_heartbeat(word);
        jana_sys_yield();
    }
}
