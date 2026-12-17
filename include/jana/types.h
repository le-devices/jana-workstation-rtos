/**
 * @file types.h
 * @brief Tipos básicos e códigos de status do JANA RTOS.
 * @req HLR-SYS-003, HLR-SAFE-001
 * @llr LLR-SCHED-001
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_TYPES_H
#define JANA_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    JANA_OK = 0,
    JANA_ERR_NULL_PTR = 1,
    JANA_ERR_INVALID_ARG = 2,
    JANA_ERR_INVALID_SCHEDULE = 3,
    JANA_ERR_NOT_INITIALIZED = 4,
    JANA_ERR_OVERFLOW = 5,
    JANA_ERR_TIMEOUT = 6,
    JANA_ERR_EMPTY = 7,
    JANA_ERR_DENIED = 8
} jana_status_t;

#endif /* JANA_TYPES_H */
