/**
 * @file jana_rt_crt0.c
 * @brief Startup freestanding Ring 3 (_start -> jana_app_main -> jana_sys_exit) para slots estáticos.
 * @req HLR-POSIX-001, HLR-SHELL-005, HLR-IDE-004
 * @llr LLR-SLOT-001, LLR-IDE-007
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana_sdk.h"

/* NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp) */
void _start(void);

/* NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp) */
void _start(void)
{
    int rc = jana_app_main();
    jana_sys_exit((uint32_t)rc);
    for (;;) {
        /* cppcheck-suppress misra-c2012-17.3 */ /* DEV-001: inline asm pause */
        __asm__ volatile("pause" : : : "memory");
    }
}
