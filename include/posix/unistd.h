/**
 * @file unistd.h
 * @brief Header POSIX padrão (freestanding) para I/O em descritores padrão e sysconf.
 * @req HLR-POSIX-001, HLR-POSIX-003, HLR-MC-003
 * @llr LLR-POSIX-004, LLR-MC-004
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_STD_POSIX_UNISTD_H
#define JANA_STD_POSIX_UNISTD_H

#include <stddef.h>
#include <stdint.h>

#include "jana/posix/jana_unistd.h"

#ifndef JANA_SSIZE_T_DEFINED
#define JANA_SSIZE_T_DEFINED
typedef int64_t ssize_t;
#endif

#define STDOUT_FILENO        JANA_STDOUT_FILENO
#define STDERR_FILENO        JANA_STDERR_FILENO
#define _SC_NPROCESSORS_CONF JANA_SC_NPROCESSORS_CONF
#define _SC_NPROCESSORS_ONLN JANA_SC_NPROCESSORS_ONLN

ssize_t write(int fd, const void *buf, size_t count);
int close(int fd);
int64_t sysconf(int name);
int jana_posix_set_core_count(uint32_t configured_cores);

#endif /* JANA_STD_POSIX_UNISTD_H */
