/**
 * @file sibling_invasion.c
 * @brief Sonda negativa Ring 3: invasão de página de dados da partição irmã (Slot 0) via #PF real.
 * @req HLR-TSP-SPACE-001, HLR-TSP-SPACE-002, HLR-SAFE-005
 * @llr LLR-SPACE-001, LLR-HM-001
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdint.h>

#include "jana_sdk.h"

#define JANA_PROBE_SIBLING_HB        0x464C543100000001ULL /* "FLT1" */
#define JANA_SIBLING_SLOT0_DATA_ADDR 0x04004000ULL
#define JANA_PROBE_POISON_WORD       0xDEADBEEFU

static volatile uint32_t g_probe_armed = 1U;

int jana_app_main(void)
{
    volatile uint32_t *victim = (volatile uint32_t *)(uintptr_t)JANA_SIBLING_SLOT0_DATA_ADDR;

    (void)jana_sys_heartbeat(JANA_PROBE_SIBLING_HB);
    jana_sys_yield();

    /* Deve disparar exceção de hardware #PF (Slot 0 não está mapeado no PML4 do Slot 1). */
    if (g_probe_armed != 0U) {
        *victim = JANA_PROBE_POISON_WORD;
    }

    for (;;) {
        jana_sys_yield();
    }
}
