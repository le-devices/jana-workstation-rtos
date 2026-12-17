/**
 * @file jana_errno.h
 * @brief Códigos de erro POSIX internos (sem colisão com libc de host/Frama-C).
 * @req HLR-POSIX-001
 * @llr LLR-POSIX-002, LLR-POSIX-003, LLR-POSIX-004
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_POSIX_ERRNO_INTERNAL_H
#define JANA_POSIX_ERRNO_INTERNAL_H

#define JANA_POSIX_OK  0
#define JANA_EPERM     1
#define JANA_ENOENT    2
#define JANA_ESRCH     3
#define JANA_EIO       5
#define JANA_EBADF     9
#define JANA_EAGAIN    11
#define JANA_ENOMEM    12
#define JANA_EACCES    13
#define JANA_EBUSY     16
#define JANA_EEXIST    17
#define JANA_EINVAL    22
#define JANA_EDEADLK   35
#define JANA_ENOSYS    38
#define JANA_EMSGSIZE  90
#define JANA_ETIMEDOUT 110

#endif /* JANA_POSIX_ERRNO_INTERNAL_H */
