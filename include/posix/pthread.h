/**
 * @file pthread.h
 * @brief Header POSIX padrão (freestanding) para threads estáticas e mutexes PRIO_PROTECT.
 * SPDX-License-Identifier: Apache-2.0
 * @req HLR-POSIX-001, HLR-POSIX-004
 * @llr LLR-PTHREAD-001, LLR-PTHREAD-002
 */
#ifndef JANA_STD_POSIX_PTHREAD_H
#define JANA_STD_POSIX_PTHREAD_H

#include <sched.h>
#include <stdint.h>

#include "jana/posix/jana_pthread.h"

typedef uint32_t pthread_t;
typedef uint32_t pthread_mutex_t;

typedef struct {
    struct sched_param param;
} pthread_attr_t;

typedef struct {
    uint32_t protocol;
    uint32_t prioceiling;
} pthread_mutexattr_t;

#define PTHREAD_PRIO_NONE    JANA_PTHREAD_PRIO_NONE
#define PTHREAD_PRIO_PROTECT JANA_PTHREAD_PRIO_PROTECT

int jana_posix_pthread_reset(uint32_t partition_id);
int jana_posix_pthread_set_current(pthread_t tid);
int jana_posix_pthread_select_next(pthread_t *out_thread);
int jana_posix_pthread_get_effective_prio(pthread_t tid, uint32_t *out_prio);

int pthread_attr_init(pthread_attr_t *attr);
int pthread_attr_setschedparam(pthread_attr_t *attr, const struct sched_param *param);
int pthread_create(pthread_t *thread,
                   const pthread_attr_t *attr,
                   void *(*start_routine)(void *),
                   void *arg);

int pthread_mutexattr_init(pthread_mutexattr_t *attr);
int pthread_mutexattr_setprotocol(pthread_mutexattr_t *attr, int protocol);
int pthread_mutexattr_setprioceiling(pthread_mutexattr_t *attr, int prioceiling);
int pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attr);
int pthread_mutex_lock(pthread_mutex_t *mutex);
int pthread_mutex_unlock(pthread_mutex_t *mutex);

#endif /* JANA_STD_POSIX_PTHREAD_H */
