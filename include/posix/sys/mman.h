/**
 * @file sys/mman.h
 * @brief Header POSIX padrão (freestanding) para shm_open, mmap e munmap determinísticos.
 * @req HLR-POSIX-001, HLR-POSIX-005, HLR-IPC-004
 * @llr LLR-IPC-001, LLR-IPC-002
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_STD_POSIX_SYS_MMAN_H
#define JANA_STD_POSIX_SYS_MMAN_H

#include <stddef.h>
#include <stdint.h>

#include "jana/posix/jana_ipc.h"

#ifndef JANA_MODE_T_DEFINED
#define JANA_MODE_T_DEFINED
typedef uint32_t mode_t;
#endif

#ifndef JANA_OFF_T_DEFINED
#define JANA_OFF_T_DEFINED
typedef int64_t off_t;
#endif

#define PROT_NONE   ((int)JANA_PROT_NONE)
#define PROT_READ   ((int)JANA_PROT_READ)
#define PROT_WRITE  ((int)JANA_PROT_WRITE)
#define PROT_EXEC   ((int)JANA_PROT_EXEC)

#define MAP_SHARED  ((int)JANA_MAP_SHARED)
#define MAP_PRIVATE ((int)JANA_MAP_PRIVATE)
#define MAP_FAILED  ((void *)(intptr_t)-1)

int shm_open(const char *name, int oflag, mode_t mode);
void *mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset);
int munmap(void *addr, size_t length);

int jana_posix_ipc_reset(void);
int jana_posix_shm_bind_ivshmem(uint32_t slot, void *bar2_virt, size_t size_bytes);

#endif /* JANA_STD_POSIX_SYS_MMAN_H */
