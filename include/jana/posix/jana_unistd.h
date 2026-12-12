/**
 * @file jana_unistd.h
 * @brief Interface interna POSIX para descritores padrão e sysconf multicore.
 * @req HLR-POSIX-001, HLR-POSIX-003, HLR-MC-003, HLR-SAFE-002
 * @llr LLR-POSIX-004, LLR-MC-004
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_POSIX_UNISTD_INTERNAL_H
#define JANA_POSIX_UNISTD_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

#include "jana/mc_sched.h"
#include "jana/posix/jana_errno.h"

#define JANA_STDOUT_FILENO         1
#define JANA_STDERR_FILENO         2
#define JANA_POSIX_WRITE_MAX       4096U
#define JANA_SC_NPROCESSORS_CONF   83
#define JANA_SC_NPROCESSORS_ONLN   84

int64_t jana_posix_write(int32_t fd, const void *buf, size_t count);

/*@
  assigns \nothing;
  behavior valid_cores:
    assumes ((name == JANA_SC_NPROCESSORS_CONF) || (name == JANA_SC_NPROCESSORS_ONLN)) &&
            (1 <= configured_cores <= JANA_MAX_CORES);
    ensures \result == configured_cores;
  behavior invalid_arg:
    assumes ((name != JANA_SC_NPROCESSORS_CONF) && (name != JANA_SC_NPROCESSORS_ONLN)) ||
            (configured_cores < 1) || (configured_cores > JANA_MAX_CORES);
    ensures \result == -JANA_EINVAL;
  complete behaviors;
  disjoint behaviors;
*/
int64_t jana_posix_sysconf(int32_t name, uint32_t configured_cores);

#endif /* JANA_POSIX_UNISTD_INTERNAL_H */
