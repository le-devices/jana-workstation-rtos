/**
 * @file posix_io.c
 * @brief Implementação POSIX de escrita em descritores padrão sobre vUART.
 * @req HLR-POSIX-001, HLR-POSIX-003, HLR-IPC-001, HLR-SAFE-001
 * @llr LLR-POSIX-004
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana/posix/jana_errno.h"
#include "jana/posix/jana_unistd.h"
#include "jana/vuart.h"

int64_t jana_posix_write(int32_t fd, const void *buf, size_t count)
{
    const char *bytes = NULL;
    size_t i = 0U;

    if ((fd != JANA_STDOUT_FILENO) && (fd != JANA_STDERR_FILENO)) {
        return -(int64_t)JANA_EBADF;
    }

    if (buf == NULL) {
        return -(int64_t)JANA_EINVAL;
    }

    if (count > (size_t)JANA_POSIX_WRITE_MAX) {
        return -(int64_t)JANA_EINVAL;
    }

    bytes = (const char *)buf;

    for (i = 0U; i < count; i++) {
        char ch = bytes[i];
        jana_status_t st = JANA_OK;

        if (ch == '\n') {
            st = jana_vuart_putc('\r');
            if (st != JANA_OK) {
                return -(int64_t)JANA_EIO;
            }
        }

        st = jana_vuart_putc(ch);
        if (st != JANA_OK) {
            return -(int64_t)JANA_EIO;
        }
    }

    return (int64_t)count;
}
