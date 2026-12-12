/**
 * @file jana_sched.h
 * @brief Contratos ACSL para políticas e prioridades POSIX de tempo real.
 * @req HLR-POSIX-001, HLR-POSIX-002, HLR-SAFE-002
 * @llr LLR-POSIX-003
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_POSIX_SCHED_INTERNAL_H
#define JANA_POSIX_SCHED_INTERNAL_H

#include <stdint.h>

#include "jana/posix/jana_errno.h"

#define JANA_SCHED_FIFO     1
#define JANA_SCHED_RR       2
#define JANA_SCHED_PRIO_MIN 1
#define JANA_SCHED_PRIO_MAX 32

/*@
  assigns \nothing;
  behavior supported:
    assumes (policy == JANA_SCHED_FIFO) || (policy == JANA_SCHED_RR);
    ensures \result == JANA_SCHED_PRIO_MIN;
  behavior unsupported:
    assumes (policy != JANA_SCHED_FIFO) && (policy != JANA_SCHED_RR);
    ensures \result == -JANA_EINVAL;
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_posix_sched_get_priority_min(int32_t policy);

/*@
  assigns \nothing;
  behavior supported:
    assumes (policy == JANA_SCHED_FIFO) || (policy == JANA_SCHED_RR);
    ensures \result == JANA_SCHED_PRIO_MAX;
  behavior unsupported:
    assumes (policy != JANA_SCHED_FIFO) && (policy != JANA_SCHED_RR);
    ensures \result == -JANA_EINVAL;
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_posix_sched_get_priority_max(int32_t policy);

#endif /* JANA_POSIX_SCHED_INTERNAL_H */
