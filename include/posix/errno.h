/**
 * @file errno.h
 * @brief Header POSIX padrão (freestanding) para códigos de erro.
 * @req HLR-POSIX-001
 * @llr LLR-POSIX-002, LLR-POSIX-003, LLR-POSIX-004
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_STD_POSIX_ERRNO_H
#define JANA_STD_POSIX_ERRNO_H

#include <stdint.h>

#include "jana/posix/jana_errno.h"

extern int32_t jana_errno_storage;

#define errno     jana_errno_storage
#define EPERM     JANA_EPERM
#define ENOENT    JANA_ENOENT
#define ESRCH     JANA_ESRCH
#define EIO       JANA_EIO
#define EBADF     JANA_EBADF
#define EAGAIN    JANA_EAGAIN
#define ENOMEM    JANA_ENOMEM
#define EACCES    JANA_EACCES
#define EBUSY     JANA_EBUSY
#define EEXIST    JANA_EEXIST
#define EINVAL    JANA_EINVAL
#define EDEADLK   JANA_EDEADLK
#define ENOSYS    JANA_ENOSYS
#define EMSGSIZE  JANA_EMSGSIZE
#define ETIMEDOUT JANA_ETIMEDOUT

#endif /* JANA_STD_POSIX_ERRNO_H */
