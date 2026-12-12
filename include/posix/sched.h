/**
 * @file sched.h
 * @brief Header POSIX padrão (freestanding) para políticas e prioridades de escalonamento.
 * @req HLR-POSIX-001, HLR-POSIX-002
 * @llr LLR-POSIX-003
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_STD_POSIX_SCHED_H
#define JANA_STD_POSIX_SCHED_H

#include "jana/posix/jana_sched.h"

#define SCHED_FIFO JANA_SCHED_FIFO
#define SCHED_RR   JANA_SCHED_RR

struct sched_param {
    int sched_priority;
};

int sched_get_priority_min(int policy);
int sched_get_priority_max(int policy);

#endif /* JANA_STD_POSIX_SCHED_H */
