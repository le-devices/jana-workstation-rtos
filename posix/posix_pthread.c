/**
 * @file posix_pthread.c
 * @brief Implementação verificada de threads POSIX estáticas PSE51, mutex PRIO_PROTECT, semáforos e clock_nanosleep.
 * SPDX-License-Identifier: Apache-2.0
 * @req HLR-POSIX-004, HLR-POSIX-001, HLR-SYS-003, HLR-SAFE-002
 * @llr LLR-PTHREAD-001, LLR-PTHREAD-002, LLR-PTHREAD-003
 */
#include "jana/posix/jana_pthread.h"

/*@
  requires \valid_read(tbl);
  assigns \nothing;
  ensures (\result == \true) <==> jana_pthread_valid_table(tbl);
*/
static bool jana_pthread_table_is_valid(const jana_pthread_table_t *tbl)
{
    uint32_t i = 0U;
    uint32_t m = 0U;
    uint32_t s = 0U;

    if (!tbl->initialized ||
        (tbl->partition_id >= JANA_MAX_PARTITIONS) ||
        (tbl->thread_count > JANA_MAX_THREADS) ||
        (tbl->mutex_count > JANA_MAX_MUTEXES) ||
        (tbl->sem_count > JANA_MAX_SEMS)) {
        return false;
    }

    /*@
      loop invariant 0 <= i <= tbl->thread_count;
      loop invariant \forall integer a; 0 <= a < i ==>
        jana_pthread_valid_tcb(&tbl->threads[a]);
      loop assigns i;
      loop variant tbl->thread_count - i;
    */
    for (i = 0U; i < tbl->thread_count; i++) {
        const jana_pthread_tcb_t *t = &tbl->threads[i];
        if ((t->state != JANA_THREAD_READY) ||
            (t->base_priority < (uint32_t)JANA_SCHED_PRIO_MIN) ||
            (t->base_priority > (uint32_t)JANA_SCHED_PRIO_MAX) ||
            (t->effective_priority < t->base_priority) ||
            (t->effective_priority > (uint32_t)JANA_SCHED_PRIO_MAX)) {
            return false;
        }
    }

    /*@
      loop invariant 0 <= m <= tbl->mutex_count;
      loop invariant \forall integer b; 0 <= b < m ==>
        jana_pthread_valid_mutex(&tbl->mutexes[b], tbl->thread_count);
      loop assigns m;
      loop variant tbl->mutex_count - m;
    */
    for (m = 0U; m < tbl->mutex_count; m++) {
        const jana_pthread_mutex_t *mtx = &tbl->mutexes[m];
        if (!mtx->initialized ||
            ((mtx->protocol != JANA_PTHREAD_PRIO_NONE) &&
             (mtx->protocol != JANA_PTHREAD_PRIO_PROTECT)) ||
            (mtx->prioceiling < (uint32_t)JANA_SCHED_PRIO_MIN) ||
            (mtx->prioceiling > (uint32_t)JANA_SCHED_PRIO_MAX) ||
            (mtx->locked && (mtx->owner_tid >= tbl->thread_count))) {
            return false;
        }
    }

    /*@
      loop invariant 0 <= s <= tbl->sem_count;
      loop invariant \forall integer c; 0 <= c < s ==>
        jana_pthread_valid_sem(&tbl->sems[c]);
      loop assigns s;
      loop variant tbl->sem_count - s;
    */
    for (s = 0U; s < tbl->sem_count; s++) {
        const jana_posix_sem_t *sem = &tbl->sems[s];
        if (!sem->initialized || (sem->value > JANA_SEM_VALUE_MAX)) {
            return false;
        }
    }

    return true;
}

int32_t jana_pthread_table_init(jana_pthread_table_t *tbl, uint32_t partition_id)
{
    uint32_t i = 0U;

    if (tbl == NULL) {
        return -JANA_EINVAL;
    }

    if (partition_id >= JANA_MAX_PARTITIONS) {
        tbl->initialized = false;
        return -JANA_EINVAL;
    }

    /*@
      loop invariant 0 <= i <= JANA_MAX_THREADS;
      loop assigns i, tbl->threads[0 .. JANA_MAX_THREADS - 1];
      loop variant JANA_MAX_THREADS - i;
    */
    for (i = 0U; i < JANA_MAX_THREADS; i++) {
        tbl->threads[i].state = JANA_THREAD_UNUSED;
        tbl->threads[i].base_priority = (uint32_t)JANA_SCHED_PRIO_MIN;
        tbl->threads[i].effective_priority = (uint32_t)JANA_SCHED_PRIO_MIN;
        tbl->threads[i].entry_id = 0U;
        tbl->threads[i].held_mutex_count = 0U;
    }

    /*@
      loop invariant 0 <= i <= JANA_MAX_MUTEXES;
      loop assigns i, tbl->mutexes[0 .. JANA_MAX_MUTEXES - 1];
      loop variant JANA_MAX_MUTEXES - i;
    */
    for (i = 0U; i < JANA_MAX_MUTEXES; i++) {
        tbl->mutexes[i].protocol = JANA_PTHREAD_PRIO_NONE;
        tbl->mutexes[i].prioceiling = (uint32_t)JANA_SCHED_PRIO_MIN;
        tbl->mutexes[i].owner_tid = 0U;
        tbl->mutexes[i].initialized = false;
        tbl->mutexes[i].locked = false;
    }

    /*@
      loop invariant 0 <= i <= JANA_MAX_SEMS;
      loop assigns i, tbl->sems[0 .. JANA_MAX_SEMS - 1];
      loop variant JANA_MAX_SEMS - i;
    */
    for (i = 0U; i < JANA_MAX_SEMS; i++) {
        tbl->sems[i].value = 0U;
        tbl->sems[i].initialized = false;
    }

    tbl->partition_id = partition_id;
    tbl->thread_count = 0U;
    tbl->mutex_count = 0U;
    tbl->sem_count = 0U;
    tbl->initialized = true;
    return JANA_POSIX_OK;
}

int32_t jana_pthread_create(jana_pthread_table_t *tbl,
                            uint32_t base_priority,
                            uint32_t entry_id,
                            uint32_t *out_tid)
{
    uint32_t tid = 0U;

    if ((tbl == NULL) || (out_tid == NULL)) {
        return -JANA_EINVAL;
    }

    if (!jana_pthread_table_is_valid(tbl) ||
        (base_priority < (uint32_t)JANA_SCHED_PRIO_MIN) ||
        (base_priority > (uint32_t)JANA_SCHED_PRIO_MAX)) {
        return -JANA_EINVAL;
    }

    if (tbl->thread_count >= JANA_MAX_THREADS) {
        return -JANA_EAGAIN;
    }

    tid = tbl->thread_count;
    tbl->threads[tid].state = JANA_THREAD_READY;
    tbl->threads[tid].base_priority = base_priority;
    tbl->threads[tid].effective_priority = base_priority;
    tbl->threads[tid].entry_id = entry_id;
    tbl->threads[tid].held_mutex_count = 0U;
    tbl->thread_count = tid + 1U;
    *out_tid = tid;

    return JANA_POSIX_OK;
}

int32_t jana_pthread_select_next(const jana_pthread_table_t *tbl, uint32_t *out_tid)
{
    uint32_t best_tid = 0U;
    uint32_t best_prio = 0U;
    uint32_t i = 0U;

    if ((tbl == NULL) || (out_tid == NULL)) {
        return -JANA_EINVAL;
    }

    if (!jana_pthread_table_is_valid(tbl)) {
        return -JANA_EINVAL;
    }

    if (tbl->thread_count == 0U) {
        return -JANA_ESRCH;
    }

    best_tid = 0U;
    best_prio = tbl->threads[0].effective_priority;

    /*@
      loop invariant 1 <= i <= tbl->thread_count;
      loop invariant best_tid < i;
      loop invariant best_prio == tbl->threads[best_tid].effective_priority;
      loop invariant \forall integer a; 0 <= a < i ==>
        tbl->threads[a].effective_priority <= best_prio;
      loop assigns i, best_tid, best_prio;
      loop variant tbl->thread_count - i;
    */
    for (i = 1U; i < tbl->thread_count; i++) {
        if (tbl->threads[i].effective_priority > best_prio) {
            best_tid = i;
            best_prio = tbl->threads[i].effective_priority;
        }
    }

    *out_tid = best_tid;
    return JANA_POSIX_OK;
}

int32_t jana_pthread_mutex_init(jana_pthread_table_t *tbl,
                                uint32_t protocol,
                                uint32_t prioceiling,
                                uint32_t *out_mid)
{
    uint32_t mid = 0U;

    if ((tbl == NULL) || (out_mid == NULL)) {
        return -JANA_EINVAL;
    }

    if (!jana_pthread_table_is_valid(tbl) ||
        ((protocol != JANA_PTHREAD_PRIO_NONE) && (protocol != JANA_PTHREAD_PRIO_PROTECT)) ||
        (prioceiling < (uint32_t)JANA_SCHED_PRIO_MIN) ||
        (prioceiling > (uint32_t)JANA_SCHED_PRIO_MAX)) {
        return -JANA_EINVAL;
    }

    if (tbl->mutex_count >= JANA_MAX_MUTEXES) {
        return -JANA_EAGAIN;
    }

    mid = tbl->mutex_count;
    tbl->mutexes[mid].protocol = protocol;
    tbl->mutexes[mid].prioceiling = prioceiling;
    tbl->mutexes[mid].owner_tid = 0U;
    tbl->mutexes[mid].initialized = true;
    tbl->mutexes[mid].locked = false;
    tbl->mutex_count = mid + 1U;
    *out_mid = mid;

    return JANA_POSIX_OK;
}

int32_t jana_pthread_mutex_lock(jana_pthread_table_t *tbl, uint32_t tid, uint32_t mid)
{
    jana_pthread_mutex_t *mtx = NULL;
    jana_pthread_tcb_t *t = NULL;

    if (tbl == NULL) {
        return -JANA_EINVAL;
    }

    if (!jana_pthread_table_is_valid(tbl) ||
        (tid >= tbl->thread_count) ||
        (mid >= tbl->mutex_count)) {
        return -JANA_EINVAL;
    }

    mtx = &tbl->mutexes[mid];
    t = &tbl->threads[tid];

    if ((mtx->protocol == JANA_PTHREAD_PRIO_PROTECT) &&
        (t->base_priority > mtx->prioceiling)) {
        return -JANA_EINVAL;
    }

    if (mtx->locked) {
        if (mtx->owner_tid == tid) {
            return -JANA_EDEADLK;
        }
        return -JANA_EBUSY;
    }

    mtx->locked = true;
    mtx->owner_tid = tid;
    if ((mtx->protocol == JANA_PTHREAD_PRIO_PROTECT) &&
        (mtx->prioceiling > t->effective_priority)) {
        t->effective_priority = mtx->prioceiling;
    }
    if (t->held_mutex_count < UINT32_MAX) {
        t->held_mutex_count += 1U;
    }

    return JANA_POSIX_OK;
}

int32_t jana_pthread_mutex_unlock(jana_pthread_table_t *tbl, uint32_t tid, uint32_t mid)
{
    jana_pthread_mutex_t *mtx = NULL;
    jana_pthread_tcb_t *t = NULL;
    uint32_t new_prio = 0U;
    uint32_t k = 0U;

    if (tbl == NULL) {
        return -JANA_EINVAL;
    }

    if (!jana_pthread_table_is_valid(tbl) ||
        (tid >= tbl->thread_count) ||
        (mid >= tbl->mutex_count)) {
        return -JANA_EINVAL;
    }

    mtx = &tbl->mutexes[mid];
    t = &tbl->threads[tid];

    if (!mtx->locked || (mtx->owner_tid != tid)) {
        return -JANA_EPERM;
    }

    mtx->locked = false;
    mtx->owner_tid = 0U;
    if (t->held_mutex_count > 0U) {
        t->held_mutex_count -= 1U;
    }

    new_prio = t->base_priority;

    /*@
      loop invariant 0 <= k <= tbl->mutex_count;
      loop invariant t->base_priority <= new_prio <= JANA_SCHED_PRIO_MAX;
      loop assigns k, new_prio;
      loop variant tbl->mutex_count - k;
    */
    for (k = 0U; k < tbl->mutex_count; k++) {
        const jana_pthread_mutex_t *other = &tbl->mutexes[k];
        if (other->locked &&
            (other->owner_tid == tid) &&
            (other->protocol == JANA_PTHREAD_PRIO_PROTECT) &&
            (other->prioceiling > new_prio)) {
            new_prio = other->prioceiling;
        }
    }

    t->effective_priority = new_prio;
    return JANA_POSIX_OK;
}

int32_t jana_sem_init(jana_pthread_table_t *tbl, uint32_t initial_value, uint32_t *out_sid)
{
    uint32_t sid = 0U;

    if ((tbl == NULL) || (out_sid == NULL)) {
        return -JANA_EINVAL;
    }

    if (!jana_pthread_table_is_valid(tbl) || (initial_value > JANA_SEM_VALUE_MAX)) {
        return -JANA_EINVAL;
    }

    if (tbl->sem_count >= JANA_MAX_SEMS) {
        return -JANA_EAGAIN;
    }

    sid = tbl->sem_count;
    tbl->sems[sid].value = initial_value;
    tbl->sems[sid].initialized = true;
    tbl->sem_count = sid + 1U;
    *out_sid = sid;

    return JANA_POSIX_OK;
}

int32_t jana_sem_trywait(jana_pthread_table_t *tbl, uint32_t sid)
{
    if (tbl == NULL) {
        return -JANA_EINVAL;
    }

    if (!jana_pthread_table_is_valid(tbl) || (sid >= tbl->sem_count)) {
        return -JANA_EINVAL;
    }

    if (tbl->sems[sid].value == 0U) {
        return -JANA_EAGAIN;
    }

    tbl->sems[sid].value -= 1U;
    return JANA_POSIX_OK;
}

int32_t jana_sem_post(jana_pthread_table_t *tbl, uint32_t sid)
{
    if (tbl == NULL) {
        return -JANA_EINVAL;
    }

    if (!jana_pthread_table_is_valid(tbl) || (sid >= tbl->sem_count)) {
        return -JANA_EINVAL;
    }

    if (tbl->sems[sid].value >= JANA_SEM_VALUE_MAX) {
        return -JANA_EAGAIN;
    }

    tbl->sems[sid].value += 1U;
    return JANA_POSIX_OK;
}

int32_t jana_posix_clock_nanosleep_deadline(const jana_posix_clock_t *clk,
                                             int32_t clock_id,
                                             int32_t flags,
                                             const jana_timespec_t *req,
                                             jana_timespec_t *out_deadline)
{
    int64_t total_nsec = 0LL;
    int64_t carry = 0LL;

    if ((clk == NULL) || (req == NULL) || (out_deadline == NULL)) {
        return -JANA_EINVAL;
    }

    if (!clk->initialized ||
        (clk->tick_period_ns < 1LL) ||
        (clk->tick_period_ns >= JANA_NSEC_PER_SEC) ||
        (clk->mono_sec < 0LL) ||
        (clk->mono_nsec < 0LL) ||
        (clk->mono_nsec >= JANA_NSEC_PER_SEC)) {
        return -JANA_EINVAL;
    }

    if ((clock_id != JANA_CLOCK_MONOTONIC) ||
        ((flags != 0) && (flags != JANA_TIMER_ABSTIME)) ||
        (req->tv_sec < 0LL) ||
        (req->tv_nsec < 0LL) ||
        (req->tv_nsec >= JANA_NSEC_PER_SEC)) {
        return -JANA_EINVAL;
    }

    if (flags == JANA_TIMER_ABSTIME) {
        out_deadline->tv_sec = req->tv_sec;
        out_deadline->tv_nsec = req->tv_nsec;
        return JANA_POSIX_OK;
    }

    total_nsec = clk->mono_nsec + req->tv_nsec;
    if (total_nsec >= JANA_NSEC_PER_SEC) {
        total_nsec -= JANA_NSEC_PER_SEC;
        carry = 1LL;
    }

    if (clk->mono_sec > ((INT64_MAX - carry) - req->tv_sec)) {
        out_deadline->tv_sec = INT64_MAX;
        out_deadline->tv_nsec = JANA_NSEC_PER_SEC - 1LL;
    } else {
        out_deadline->tv_sec = clk->mono_sec + req->tv_sec + carry;
        out_deadline->tv_nsec = total_nsec;
    }

    return JANA_POSIX_OK;
}
