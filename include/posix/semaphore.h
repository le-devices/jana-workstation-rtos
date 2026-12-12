/**
 * @file semaphore.h
 * @brief Header POSIX padrão (freestanding) para semáforos estáticos intra-partição.
 * SPDX-License-Identifier: Apache-2.0
 * @req HLR-POSIX-001, HLR-POSIX-004
 * @llr LLR-PTHREAD-003
 */
#ifndef JANA_STD_POSIX_SEMAPHORE_H
#define JANA_STD_POSIX_SEMAPHORE_H

#include <stdint.h>

#include "jana/posix/jana_pthread.h"

typedef uint32_t sem_t;

#define SEM_VALUE_MAX JANA_SEM_VALUE_MAX

int sem_init(sem_t *sem, int pshared, unsigned int value);
int sem_trywait(sem_t *sem);
int sem_post(sem_t *sem);

#endif /* JANA_STD_POSIX_SEMAPHORE_H */
