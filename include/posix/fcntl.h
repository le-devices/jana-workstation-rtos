/**
 * @file fcntl.h
 * @brief Header POSIX padrão (freestanding) para flags de abertura de objetos IPC.
 * @req HLR-POSIX-001, HLR-POSIX-005, HLR-IPC-004
 * @llr LLR-IPC-001, LLR-IPC-002
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_STD_POSIX_FCNTL_H
#define JANA_STD_POSIX_FCNTL_H

#include <stdint.h>

#include "jana/posix/jana_ipc.h"

#ifndef JANA_MODE_T_DEFINED
#define JANA_MODE_T_DEFINED
typedef uint32_t mode_t;
#endif

#define O_RDONLY   ((int)JANA_O_RDONLY)
#define O_WRONLY   ((int)JANA_O_WRONLY)
#define O_RDWR     ((int)JANA_O_RDWR)
#define O_CREAT    ((int)JANA_O_CREAT)
#define O_EXCL     ((int)JANA_O_EXCL)
#define O_NONBLOCK ((int)JANA_O_NONBLOCK)

#endif /* JANA_STD_POSIX_FCNTL_H */
