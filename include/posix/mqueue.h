/**
 * @file mqueue.h
 * @brief Header POSIX padrão (freestanding) para filas de mensagens determinísticas mq_*.
 * @req HLR-POSIX-001, HLR-POSIX-005, HLR-IPC-004
 * @llr LLR-IPC-003
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_STD_POSIX_MQUEUE_H
#define JANA_STD_POSIX_MQUEUE_H

#include <stddef.h>
#include <stdint.h>

#include "jana/posix/jana_ipc.h"

#ifndef JANA_MODE_T_DEFINED
#define JANA_MODE_T_DEFINED
typedef uint32_t mode_t;
#endif

#ifndef JANA_SSIZE_T_DEFINED
#define JANA_SSIZE_T_DEFINED
typedef int64_t ssize_t;
#endif

typedef int32_t mqd_t;

struct mq_attr {
    int64_t mq_flags;
    int64_t mq_maxmsg;
    int64_t mq_msgsize;
    int64_t mq_curmsgs;
};

mqd_t mq_open(const char *name, int oflag, mode_t mode, const struct mq_attr *attr);
int mq_send(mqd_t mqdes, const char *msg_ptr, size_t msg_len, unsigned int msg_prio);
ssize_t mq_receive(mqd_t mqdes, char *msg_ptr, size_t msg_len, unsigned int *msg_prio);
int mq_close(mqd_t mqdes);

#endif /* JANA_STD_POSIX_MQUEUE_H */
