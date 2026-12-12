/**
 * @file jana_pthread.h
 * @brief Contratos ACSL para threads POSIX estáticas, mutex PRIO_PROTECT, semáforos e clock_nanosleep.
 * SPDX-License-Identifier: Apache-2.0
 * @req HLR-POSIX-004, HLR-POSIX-001, HLR-SYS-003, HLR-SAFE-002
 * @llr LLR-PTHREAD-001, LLR-PTHREAD-002, LLR-PTHREAD-003
 */
#ifndef JANA_POSIX_PTHREAD_INTERNAL_H
#define JANA_POSIX_PTHREAD_INTERNAL_H

#include "jana/posix/jana_sched.h"
#include "jana/posix/jana_time.h"
#include "jana/tsp_sched.h"

#define JANA_MAX_THREADS           8U
#define JANA_MAX_MUTEXES           8U
#define JANA_MAX_SEMS              8U
#define JANA_SEM_VALUE_MAX         32767U

#define JANA_PTHREAD_PRIO_NONE     0U
#define JANA_PTHREAD_PRIO_PROTECT  2U
#define JANA_TIMER_ABSTIME         1

#define JANA_THREAD_UNUSED         0U
#define JANA_THREAD_READY          1U
#define JANA_THREAD_BLOCKED        2U
#define JANA_THREAD_EXITED         3U

typedef struct {
    uint32_t state;
    uint32_t base_priority;
    uint32_t effective_priority;
    uint32_t entry_id;
    uint32_t held_mutex_count;
} jana_pthread_tcb_t;

typedef struct {
    uint32_t protocol;
    uint32_t prioceiling;
    uint32_t owner_tid;
    bool initialized;
    bool locked;
} jana_pthread_mutex_t;

typedef struct {
    uint32_t value;
    bool initialized;
} jana_posix_sem_t;

typedef struct {
    jana_pthread_tcb_t threads[JANA_MAX_THREADS];
    jana_pthread_mutex_t mutexes[JANA_MAX_MUTEXES];
    jana_posix_sem_t sems[JANA_MAX_SEMS];
    uint32_t partition_id;
    uint32_t thread_count;
    uint32_t mutex_count;
    uint32_t sem_count;
    bool initialized;
} jana_pthread_table_t;

/*@
  predicate jana_pthread_valid_tcb{L}(jana_pthread_tcb_t *t) =
    \valid_read(t) &&
    (t->state == JANA_THREAD_READY) &&
    (JANA_SCHED_PRIO_MIN <= t->base_priority <= JANA_SCHED_PRIO_MAX) &&
    (t->base_priority <= t->effective_priority <= JANA_SCHED_PRIO_MAX);

  predicate jana_pthread_valid_mutex{L}(jana_pthread_mutex_t *m, integer n_threads) =
    \valid_read(m) &&
    (m->initialized == \true) &&
    ((m->protocol == JANA_PTHREAD_PRIO_NONE) || (m->protocol == JANA_PTHREAD_PRIO_PROTECT)) &&
    (JANA_SCHED_PRIO_MIN <= m->prioceiling <= JANA_SCHED_PRIO_MAX) &&
    ((m->locked == \true) ==> (m->owner_tid < n_threads));

  predicate jana_pthread_valid_sem{L}(jana_posix_sem_t *s) =
    \valid_read(s) &&
    (s->initialized == \true) &&
    (s->value <= JANA_SEM_VALUE_MAX);

  predicate jana_pthread_valid_table{L}(jana_pthread_table_t *tbl) =
    \valid_read(tbl) &&
    (tbl->initialized == \true) &&
    (tbl->partition_id < JANA_MAX_PARTITIONS) &&
    (tbl->thread_count <= JANA_MAX_THREADS) &&
    (tbl->mutex_count <= JANA_MAX_MUTEXES) &&
    (tbl->sem_count <= JANA_MAX_SEMS) &&
    (\forall integer i; 0 <= i < tbl->thread_count ==>
      jana_pthread_valid_tcb(&tbl->threads[i])) &&
    (\forall integer m; 0 <= m < tbl->mutex_count ==>
      jana_pthread_valid_mutex(&tbl->mutexes[m], tbl->thread_count)) &&
    (\forall integer s; 0 <= s < tbl->sem_count ==>
      jana_pthread_valid_sem(&tbl->sems[s]));
*/

/*@
  requires (tbl == \null) || \valid(tbl);
  behavior null_ptr:
    assumes tbl == \null;
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes tbl != \null;
    assigns *tbl;
    ensures (\result == JANA_POSIX_OK) || (\result == -JANA_EINVAL);
    ensures (\result == -JANA_EINVAL) ==> (tbl->initialized == \false);
    ensures (\result == JANA_POSIX_OK) ==> jana_pthread_valid_table(tbl);
    ensures (\result == JANA_POSIX_OK) ==> (tbl->partition_id == partition_id);
    ensures (\result == JANA_POSIX_OK) ==> (tbl->thread_count == 0);
    ensures (\result == JANA_POSIX_OK) ==> (tbl->mutex_count == 0);
    ensures (\result == JANA_POSIX_OK) ==> (tbl->sem_count == 0);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_pthread_table_init(jana_pthread_table_t *tbl, uint32_t partition_id);

/*@
  requires (tbl == \null) || \valid(tbl);
  requires (out_tid == \null) || \valid(out_tid);
  requires (tbl != \null) && (out_tid != \null) ==> \separated(tbl, out_tid);
  behavior null_args:
    assumes (tbl == \null) || (out_tid == \null);
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes (tbl != \null) && (out_tid != \null);
    assigns tbl->threads[0 .. JANA_MAX_THREADS - 1], tbl->thread_count, *out_tid;
    ensures (\result == JANA_POSIX_OK) || (\result == -JANA_EINVAL) || (\result == -JANA_EAGAIN);
    ensures (\result == JANA_POSIX_OK) ==> jana_pthread_valid_table(tbl);
    ensures (\result == JANA_POSIX_OK) ==>
      (*out_tid == \old(tbl->thread_count)) &&
      (tbl->thread_count == \old(tbl->thread_count) + 1) &&
      (tbl->threads[*out_tid].base_priority == base_priority) &&
      (tbl->threads[*out_tid].effective_priority == base_priority) &&
      (tbl->threads[*out_tid].entry_id == entry_id);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_pthread_create(jana_pthread_table_t *tbl,
                            uint32_t base_priority,
                            uint32_t entry_id,
                            uint32_t *out_tid);

/*@
  requires (tbl == \null) || \valid_read(tbl);
  requires (out_tid == \null) || \valid(out_tid);
  requires (tbl != \null) && (out_tid != \null) ==> \separated(tbl, out_tid);
  behavior null_args:
    assumes (tbl == \null) || (out_tid == \null);
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes (tbl != \null) && (out_tid != \null);
    assigns *out_tid;
    ensures (\result == JANA_POSIX_OK) || (\result == -JANA_EINVAL) || (\result == -JANA_ESRCH);
    ensures (\result == JANA_POSIX_OK) ==> jana_pthread_valid_table(tbl);
    ensures (\result == JANA_POSIX_OK) ==> (*out_tid < tbl->thread_count);
    ensures (\result == JANA_POSIX_OK) ==>
      (\forall integer i; 0 <= i < tbl->thread_count ==>
        tbl->threads[i].effective_priority <= tbl->threads[*out_tid].effective_priority);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_pthread_select_next(const jana_pthread_table_t *tbl, uint32_t *out_tid);

/*@
  requires (tbl == \null) || \valid(tbl);
  requires (out_mid == \null) || \valid(out_mid);
  requires (tbl != \null) && (out_mid != \null) ==> \separated(tbl, out_mid);
  behavior null_args:
    assumes (tbl == \null) || (out_mid == \null);
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes (tbl != \null) && (out_mid != \null);
    assigns tbl->mutexes[0 .. JANA_MAX_MUTEXES - 1], tbl->mutex_count, *out_mid;
    ensures (\result == JANA_POSIX_OK) || (\result == -JANA_EINVAL) || (\result == -JANA_EAGAIN);
    ensures (\result == JANA_POSIX_OK) ==> jana_pthread_valid_table(tbl);
    ensures (\result == JANA_POSIX_OK) ==>
      (*out_mid == \old(tbl->mutex_count)) &&
      (tbl->mutex_count == \old(tbl->mutex_count) + 1) &&
      (tbl->mutexes[*out_mid].locked == \false);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_pthread_mutex_init(jana_pthread_table_t *tbl,
                                uint32_t protocol,
                                uint32_t prioceiling,
                                uint32_t *out_mid);

/*@
  requires (tbl == \null) || \valid(tbl);
  behavior null_ptr:
    assumes tbl == \null;
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes tbl != \null;
    assigns tbl->mutexes[0 .. JANA_MAX_MUTEXES - 1].locked,
            tbl->mutexes[0 .. JANA_MAX_MUTEXES - 1].owner_tid,
            tbl->threads[0 .. JANA_MAX_THREADS - 1].effective_priority,
            tbl->threads[0 .. JANA_MAX_THREADS - 1].held_mutex_count;
    ensures (\result == JANA_POSIX_OK) ||
            (\result == -JANA_EINVAL) ||
            (\result == -JANA_EDEADLK) ||
            (\result == -JANA_EBUSY);
    ensures (\result == JANA_POSIX_OK) ==> jana_pthread_valid_table(tbl);
    ensures (\result == JANA_POSIX_OK) ==>
      (tid < tbl->thread_count) &&
      (mid < tbl->mutex_count) &&
      (tbl->mutexes[mid].locked == \true) &&
      (tbl->mutexes[mid].owner_tid == tid);
    ensures (\result == JANA_POSIX_OK) &&
            (tbl->mutexes[mid].protocol == JANA_PTHREAD_PRIO_PROTECT) ==>
      (tbl->threads[tid].effective_priority >= tbl->mutexes[mid].prioceiling);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_pthread_mutex_lock(jana_pthread_table_t *tbl, uint32_t tid, uint32_t mid);

/*@
  requires (tbl == \null) || \valid(tbl);
  behavior null_ptr:
    assumes tbl == \null;
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes tbl != \null;
    assigns tbl->mutexes[0 .. JANA_MAX_MUTEXES - 1].locked,
            tbl->mutexes[0 .. JANA_MAX_MUTEXES - 1].owner_tid,
            tbl->threads[0 .. JANA_MAX_THREADS - 1].effective_priority,
            tbl->threads[0 .. JANA_MAX_THREADS - 1].held_mutex_count;
    ensures (\result == JANA_POSIX_OK) ||
            (\result == -JANA_EINVAL) ||
            (\result == -JANA_EPERM);
    ensures (\result == JANA_POSIX_OK) ==> jana_pthread_valid_table(tbl);
    ensures (\result == JANA_POSIX_OK) ==>
      (tid < tbl->thread_count) &&
      (mid < tbl->mutex_count) &&
      (tbl->mutexes[mid].locked == \false);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_pthread_mutex_unlock(jana_pthread_table_t *tbl, uint32_t tid, uint32_t mid);

/*@
  requires (tbl == \null) || \valid(tbl);
  requires (out_sid == \null) || \valid(out_sid);
  requires (tbl != \null) && (out_sid != \null) ==> \separated(tbl, out_sid);
  behavior null_args:
    assumes (tbl == \null) || (out_sid == \null);
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes (tbl != \null) && (out_sid != \null);
    assigns tbl->sems[0 .. JANA_MAX_SEMS - 1], tbl->sem_count, *out_sid;
    ensures (\result == JANA_POSIX_OK) || (\result == -JANA_EINVAL) || (\result == -JANA_EAGAIN);
    ensures (\result == JANA_POSIX_OK) ==> jana_pthread_valid_table(tbl);
    ensures (\result == JANA_POSIX_OK) ==>
      (*out_sid == \old(tbl->sem_count)) &&
      (tbl->sem_count == \old(tbl->sem_count) + 1) &&
      (tbl->sems[*out_sid].value == initial_value);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_sem_init(jana_pthread_table_t *tbl, uint32_t initial_value, uint32_t *out_sid);

/*@
  requires (tbl == \null) || \valid(tbl);
  behavior null_ptr:
    assumes tbl == \null;
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes tbl != \null;
    assigns tbl->sems[0 .. JANA_MAX_SEMS - 1].value;
    ensures (\result == JANA_POSIX_OK) || (\result == -JANA_EINVAL) || (\result == -JANA_EAGAIN);
    ensures (\result == JANA_POSIX_OK) ==> jana_pthread_valid_table(tbl);
    ensures (\result == JANA_POSIX_OK) ==>
      (sid < tbl->sem_count) &&
      (tbl->sems[sid].value == \old(tbl->sems[sid].value) - 1);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_sem_trywait(jana_pthread_table_t *tbl, uint32_t sid);

/*@
  requires (tbl == \null) || \valid(tbl);
  behavior null_ptr:
    assumes tbl == \null;
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes tbl != \null;
    assigns tbl->sems[0 .. JANA_MAX_SEMS - 1].value;
    ensures (\result == JANA_POSIX_OK) || (\result == -JANA_EINVAL) || (\result == -JANA_EAGAIN);
    ensures (\result == JANA_POSIX_OK) ==> jana_pthread_valid_table(tbl);
    ensures (\result == JANA_POSIX_OK) ==>
      (sid < tbl->sem_count) &&
      (tbl->sems[sid].value == \old(tbl->sems[sid].value) + 1);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_sem_post(jana_pthread_table_t *tbl, uint32_t sid);

/*@
  requires (clk == \null) || \valid_read(clk);
  requires (req == \null) || \valid_read(req);
  requires (out_deadline == \null) || \valid(out_deadline);
  requires (clk != \null) && (out_deadline != \null) ==> \separated(clk, out_deadline);
  requires (req != \null) && (out_deadline != \null) ==> \separated(req, out_deadline);
  behavior null_args:
    assumes (clk == \null) || (req == \null) || (out_deadline == \null);
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes (clk != \null) && (req != \null) && (out_deadline != \null);
    assigns *out_deadline;
    ensures (\result == JANA_POSIX_OK) || (\result == -JANA_EINVAL);
    ensures (\result == JANA_POSIX_OK) ==> jana_valid_timespec(*out_deadline);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_posix_clock_nanosleep_deadline(const jana_posix_clock_t *clk,
                                             int32_t clock_id,
                                             int32_t flags,
                                             const jana_timespec_t *req,
                                             jana_timespec_t *out_deadline);

#endif /* JANA_POSIX_PTHREAD_INTERNAL_H */
