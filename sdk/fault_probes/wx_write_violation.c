/**
 * @file wx_write_violation.c
 * @brief Sonda negativa Ring 3: tentativa de escrita em página .text RO+X (violação W^X) via #PF real.
 * @req HLR-TSP-SPACE-001, HLR-TSP-SPACE-002, HLR-SAFE-005
 * @llr LLR-SPACE-001, LLR-HM-001
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdint.h>

#include "jana_sdk.h"

#define JANA_PROBE_WX_HB       0x464C545700000001ULL /* "FLTW" */
#define JANA_PROBE_POISON_WORD 0xBAD0C0DEU

static volatile uint32_t g_probe_armed = 1U;

int jana_app_main(void)
{
    volatile uint32_t *own_text = (volatile uint32_t *)(uintptr_t)&jana_app_main;

    (void)jana_sys_heartbeat(JANA_PROBE_WX_HB);
    jana_sys_yield();

    /* Deve disparar exceção de hardware #PF por violação W^X (.text é RO+X sob CR0.WP=1). */
    if (g_probe_armed != 0U) {
        *own_text = JANA_PROBE_POISON_WORD;
    }

    for (;;) {
        jana_sys_yield();
    }
}
