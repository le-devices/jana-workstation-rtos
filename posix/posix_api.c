/**
 * @file posix_api.c
 * @brief Entry points padrão POSIX.1-2017 (freestanding) delegando ao núcleo verificado.
 * @req HLR-POSIX-001, HLR-POSIX-002, HLR-POSIX-003, HLR-POSIX-004, HLR-POSIX-005, HLR-IPC-004, HLR-MC-003, HLR-SAFE-001
 * @llr LLR-POSIX-002, LLR-POSIX-003, LLR-POSIX-004, LLR-MC-004, LLR-PTHREAD-001, LLR-PTHREAD-002, LLR-PTHREAD-003, LLR-IPC-001, LLR-IPC-002, LLR-IPC-003
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <fcntl.h>
#include <mqueue.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define JANA_POSIX_MAX_ACTIVE_MAPS 8U

typedef struct {
    void *addr;
    size_t length;
    uint32_t slot;
    bool active;
} jana_posix_map_rec_t;

int32_t jana_errno_storage = 0;
static uint32_t jana_configured_cores = 2U;

static jana_posix_clock_t jana_sys_clock = {
    .mono_sec = 0LL,
    .mono_nsec = 0LL,
    .tick_period_ns = JANA_DEFAULT_TICK_NS,
    .initialized = false
};

static jana_pthread_table_t jana_part_pthreads;
static pthread_t jana_current_tid = 0U;
static jana_ipc_table_t jana_ipc_tbl;
static uint8_t jana_shm_backing[JANA_POSIX_MAX_SHM][JANA_POSIX_SHM_SIZE];
static uint8_t *jana_shm_ext_ptrs[JANA_POSIX_MAX_SHM];
static jana_posix_map_rec_t jana_active_maps[JANA_POSIX_MAX_ACTIVE_MAPS];

int jana_posix_system_clock_init(int64_t tick_period_ns)
{
    int32_t rc = jana_posix_clock_init(&jana_sys_clock, tick_period_ns);
    if (rc != JANA_POSIX_OK) {
        errno = -rc;
        return -1;
    }
    return 0;
}

int jana_posix_system_clock_tick(void)
{
    int32_t rc = jana_posix_clock_advance_tick(&jana_sys_clock);
    if (rc != JANA_POSIX_OK) {
        errno = -rc;
        return -1;
    }
    return 0;
}

int clock_gettime(clockid_t clk_id, struct timespec *tp)
{
    jana_timespec_t internal_ts = { .tv_sec = 0LL, .tv_nsec = 0LL };
    int32_t rc = 0;

    if (tp == NULL) {
        errno = EINVAL;
        return -1;
    }

    rc = jana_posix_clock_gettime(&jana_sys_clock, (int32_t)clk_id, &internal_ts);
    if (rc != JANA_POSIX_OK) {
        errno = -rc;
        return -1;
    }

    tp->tv_sec = (time_t)internal_ts.tv_sec;
    tp->tv_nsec = internal_ts.tv_nsec;
    return 0;
}

int clock_getres(clockid_t clk_id, struct timespec *res)
{
    jana_timespec_t internal_res = { .tv_sec = 0LL, .tv_nsec = 0LL };
    int32_t rc = 0;

    if (res == NULL) {
        rc = jana_posix_clock_getres(&jana_sys_clock, (int32_t)clk_id, NULL);
        if (rc != JANA_POSIX_OK) {
            errno = -rc;
            return -1;
        }
        return 0;
    }

    rc = jana_posix_clock_getres(&jana_sys_clock, (int32_t)clk_id, &internal_res);
    if (rc != JANA_POSIX_OK) {
        errno = -rc;
        return -1;
    }

    res->tv_sec = (time_t)internal_res.tv_sec;
    res->tv_nsec = internal_res.tv_nsec;
    return 0;
}

int clock_nanosleep(clockid_t clk_id,
                    int flags,
                    const struct timespec *request,
                    struct timespec *remain)
{
    jana_timespec_t req_ts = { .tv_sec = 0LL, .tv_nsec = 0LL };
    jana_timespec_t deadline_ts = { .tv_sec = 0LL, .tv_nsec = 0LL };
    int32_t rc = 0;

    if (request == NULL) {
        return EINVAL;
    }

    req_ts.tv_sec = (int64_t)request->tv_sec;
    req_ts.tv_nsec = request->tv_nsec;

    rc = jana_posix_clock_nanosleep_deadline(&jana_sys_clock,
                                             (int32_t)clk_id,
                                             (int32_t)flags,
                                             &req_ts,
                                             &deadline_ts);
    if (rc != JANA_POSIX_OK) {
        return (int)(-rc);
    }

    if (remain != NULL) {
        remain->tv_sec = (time_t)deadline_ts.tv_sec;
        remain->tv_nsec = deadline_ts.tv_nsec;
    }

    return 0;
}

int sched_get_priority_min(int policy)
{
    int32_t rc = jana_posix_sched_get_priority_min((int32_t)policy);
    if (rc < 0) {
        errno = -rc;
        return -1;
    }
    return (int)rc;
}

int sched_get_priority_max(int policy)
{
    int32_t rc = jana_posix_sched_get_priority_max((int32_t)policy);
    if (rc < 0) {
        errno = -rc;
        return -1;
    }
    return (int)rc;
}

ssize_t write(int fd, const void *buf, size_t count)
{
    int64_t rc = jana_posix_write((int32_t)fd, buf, count);
    if (rc < 0LL) {
        errno = (int32_t)(-rc);
        return -1;
    }
    return (ssize_t)rc;
}

int jana_posix_set_core_count(uint32_t configured_cores)
{
    if ((configured_cores == 0U) || (configured_cores > JANA_MAX_CORES)) {
        errno = EINVAL;
        return -1;
    }
    jana_configured_cores = configured_cores;
    return 0;
}

int64_t sysconf(int name)
{
    int64_t rc = jana_posix_sysconf((int32_t)name, jana_configured_cores);
    if (rc < 0LL) {
        errno = (int32_t)(-rc);
        return -1LL;
    }
    return rc;
}

int jana_posix_pthread_reset(uint32_t partition_id)
{
    int32_t rc = jana_pthread_table_init(&jana_part_pthreads, partition_id);
    if (rc != JANA_POSIX_OK) {
        return (int)(-rc);
    }
    jana_current_tid = 0U;
    return 0;
}

int jana_posix_pthread_set_current(pthread_t tid)
{
    if (!jana_part_pthreads.initialized || (tid >= jana_part_pthreads.thread_count)) {
        return EINVAL;
    }
    jana_current_tid = tid;
    return 0;
}

int jana_posix_pthread_select_next(pthread_t *out_thread)
{
    int32_t rc = jana_pthread_select_next(&jana_part_pthreads, out_thread);
    if (rc != JANA_POSIX_OK) {
        return (int)(-rc);
    }
    return 0;
}

int jana_posix_pthread_get_effective_prio(pthread_t tid, uint32_t *out_prio)
{
    if ((out_prio == NULL) ||
        !jana_part_pthreads.initialized ||
        (tid >= jana_part_pthreads.thread_count)) {
        return EINVAL;
    }
    *out_prio = jana_part_pthreads.threads[tid].effective_priority;
    return 0;
}

int pthread_attr_init(pthread_attr_t *attr)
{
    if (attr == NULL) {
        return EINVAL;
    }
    attr->param.sched_priority = JANA_SCHED_PRIO_MIN;
    return 0;
}

int pthread_attr_setschedparam(pthread_attr_t *attr, const struct sched_param *param)
{
    if ((attr == NULL) ||
        (param == NULL) ||
        (param->sched_priority < JANA_SCHED_PRIO_MIN) ||
        (param->sched_priority > JANA_SCHED_PRIO_MAX)) {
        return EINVAL;
    }
    attr->param.sched_priority = param->sched_priority;
    return 0;
}

int pthread_create(pthread_t *thread,
                   const pthread_attr_t *attr,
                   void *(*start_routine)(void *),
                   void *arg)
{
    uint32_t prio = (uint32_t)JANA_SCHED_PRIO_MIN;
    uint32_t entry_id = 0U;
    int32_t rc = 0;

    (void)start_routine;
    (void)arg;

    if (thread == NULL) {
        return EINVAL;
    }

    if (attr != NULL) {
        if ((attr->param.sched_priority < JANA_SCHED_PRIO_MIN) ||
            (attr->param.sched_priority > JANA_SCHED_PRIO_MAX)) {
            return EINVAL;
        }
        prio = (uint32_t)attr->param.sched_priority;
    }

    entry_id = jana_part_pthreads.thread_count + 1U;
    rc = jana_pthread_create(&jana_part_pthreads, prio, entry_id, thread);
    if (rc != JANA_POSIX_OK) {
        return (int)(-rc);
    }
    return 0;
}

int pthread_mutexattr_init(pthread_mutexattr_t *attr)
{
    if (attr == NULL) {
        return EINVAL;
    }
    attr->protocol = PTHREAD_PRIO_NONE;
    attr->prioceiling = (uint32_t)JANA_SCHED_PRIO_MIN;
    return 0;
}

int pthread_mutexattr_setprotocol(pthread_mutexattr_t *attr, int protocol)
{
    if ((attr == NULL) ||
        ((protocol != (int)PTHREAD_PRIO_NONE) && (protocol != (int)PTHREAD_PRIO_PROTECT))) {
        return EINVAL;
    }
    attr->protocol = (uint32_t)protocol;
    return 0;
}

int pthread_mutexattr_setprioceiling(pthread_mutexattr_t *attr, int prioceiling)
{
    if ((attr == NULL) ||
        (prioceiling < JANA_SCHED_PRIO_MIN) ||
        (prioceiling > JANA_SCHED_PRIO_MAX)) {
        return EINVAL;
    }
    attr->prioceiling = (uint32_t)prioceiling;
    return 0;
}

int pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attr)
{
    uint32_t protocol = PTHREAD_PRIO_NONE;
    uint32_t ceiling = (uint32_t)JANA_SCHED_PRIO_MIN;
    int32_t rc = 0;

    if (mutex == NULL) {
        return EINVAL;
    }

    if (attr != NULL) {
        protocol = attr->protocol;
        ceiling = attr->prioceiling;
    }

    rc = jana_pthread_mutex_init(&jana_part_pthreads, protocol, ceiling, mutex);
    if (rc != JANA_POSIX_OK) {
        return (int)(-rc);
    }
    return 0;
}

int pthread_mutex_lock(pthread_mutex_t *mutex)
{
    int32_t rc = 0;
    if (mutex == NULL) {
        return EINVAL;
    }
    rc = jana_pthread_mutex_lock(&jana_part_pthreads, jana_current_tid, *mutex);
    if (rc != JANA_POSIX_OK) {
        return (int)(-rc);
    }
    return 0;
}

int pthread_mutex_unlock(pthread_mutex_t *mutex)
{
    int32_t rc = 0;
    if (mutex == NULL) {
        return EINVAL;
    }
    rc = jana_pthread_mutex_unlock(&jana_part_pthreads, jana_current_tid, *mutex);
    if (rc != JANA_POSIX_OK) {
        return (int)(-rc);
    }
    return 0;
}

int sem_init(sem_t *sem, int pshared, unsigned int value)
{
    int32_t rc = 0;

    if ((sem == NULL) || (pshared != 0)) {
        errno = EINVAL;
        return -1;
    }

    rc = jana_sem_init(&jana_part_pthreads, (uint32_t)value, sem);
    if (rc != JANA_POSIX_OK) {
        errno = (int32_t)(-rc);
        return -1;
    }
    return 0;
}

int sem_trywait(sem_t *sem)
{
    int32_t rc = 0;

    if (sem == NULL) {
        errno = EINVAL;
        return -1;
    }

    rc = jana_sem_trywait(&jana_part_pthreads, *sem);
    if (rc != JANA_POSIX_OK) {
        errno = (int32_t)(-rc);
        return -1;
    }
    return 0;
}

int sem_post(sem_t *sem)
{
    int32_t rc = 0;

    if (sem == NULL) {
        errno = EINVAL;
        return -1;
    }

    rc = jana_sem_post(&jana_part_pthreads, *sem);
    if (rc != JANA_POSIX_OK) {
        errno = (int32_t)(-rc);
        return -1;
    }
    return 0;
}

int jana_posix_ipc_reset(void)
{
    uint32_t i = 0U;
    int32_t rc = jana_ipc_table_init(&jana_ipc_tbl);
    if (rc != JANA_POSIX_OK) {
        errno = -rc;
        return -1;
    }
    for (i = 0U; i < JANA_POSIX_MAX_SHM; i++) {
        jana_shm_ext_ptrs[i] = NULL;
    }
    for (i = 0U; i < JANA_POSIX_MAX_ACTIVE_MAPS; i++) {
        jana_active_maps[i].addr = NULL;
        jana_active_maps[i].length = 0U;
        jana_active_maps[i].slot = 0U;
        jana_active_maps[i].active = false;
    }
    return 0;
}

int jana_posix_shm_bind_ivshmem(uint32_t slot, void *bar2_virt, size_t size_bytes)
{
    if ((slot >= JANA_POSIX_MAX_SHM) ||
        (bar2_virt == NULL) ||
        (size_bytes < (size_t)JANA_POSIX_SHM_SIZE)) {
        errno = EINVAL;
        return -1;
    }
    jana_shm_ext_ptrs[slot] = (uint8_t *)bar2_virt;
    return 0;
}

int shm_open(const char *name, int oflag, mode_t mode)
{
    int32_t fd = -1;
    int32_t rc = 0;

    (void)mode;
    if (name == NULL) {
        errno = EINVAL;
        return -1;
    }

    rc = jana_posix_shm_open(&jana_ipc_tbl, name, (uint32_t)oflag, 0ULL, &fd);
    if (rc != JANA_POSIX_OK) {
        errno = -rc;
        return -1;
    }
    return (int)fd;
}

void *mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset)
{
    uint32_t slot = 0U;
    uint32_t off_u32 = 0U;
    uint32_t rec_idx = JANA_POSIX_MAX_ACTIVE_MAPS;
    uint32_t i = 0U;
    int32_t rc = 0;
    uint8_t *base = NULL;
    void *mapped = MAP_FAILED;

    if ((addr != NULL) || (offset < 0LL) || (offset >= (off_t)JANA_POSIX_SHM_SIZE)) {
        errno = EINVAL;
        return MAP_FAILED;
    }

    for (i = 0U; i < JANA_POSIX_MAX_ACTIVE_MAPS; i++) {
        if (!jana_active_maps[i].active) {
            rec_idx = i;
            break;
        }
    }
    if (rec_idx >= JANA_POSIX_MAX_ACTIVE_MAPS) {
        errno = ENOMEM;
        return MAP_FAILED;
    }

    rc = jana_posix_shm_mmap(&jana_ipc_tbl, (int32_t)fd, length,
                             (uint32_t)prot, (uint32_t)flags, (uint32_t)offset,
                             &slot, &off_u32);
    if (rc != JANA_POSIX_OK) {
        errno = -rc;
        return MAP_FAILED;
    }

    base = (jana_shm_ext_ptrs[slot] != NULL) ? jana_shm_ext_ptrs[slot] : &jana_shm_backing[slot][0];
    mapped = (void *)(&base[off_u32]);
    jana_active_maps[rec_idx].addr = mapped;
    jana_active_maps[rec_idx].length = length;
    jana_active_maps[rec_idx].slot = slot;
    jana_active_maps[rec_idx].active = true;
    return mapped;
}

int munmap(void *addr, size_t length)
{
    uint32_t i = 0U;
    int32_t rc = 0;

    if ((addr == NULL) || (addr == MAP_FAILED) || (length == 0U)) {
        errno = EINVAL;
        return -1;
    }

    for (i = 0U; i < JANA_POSIX_MAX_ACTIVE_MAPS; i++) {
        if (jana_active_maps[i].active &&
            (jana_active_maps[i].addr == addr) &&
            (jana_active_maps[i].length == length)) {
            rc = jana_posix_shm_munmap(&jana_ipc_tbl, jana_active_maps[i].slot, length);
            if (rc != JANA_POSIX_OK) {
                errno = -rc;
                return -1;
            }
            jana_active_maps[i].addr = NULL;
            jana_active_maps[i].length = 0U;
            jana_active_maps[i].slot = 0U;
            jana_active_maps[i].active = false;
            return 0;
        }
    }

    errno = EINVAL;
    return -1;
}

int close(int fd)
{
    int32_t rc = jana_posix_shm_close(&jana_ipc_tbl, (int32_t)fd);
    if (rc != JANA_POSIX_OK) {
        errno = -rc;
        return -1;
    }
    return 0;
}

mqd_t mq_open(const char *name, int oflag, mode_t mode, const struct mq_attr *attr)
{
    int32_t mqd = -1;
    int32_t rc = 0;
    uint32_t maxmsg = JANA_POSIX_MQ_MAXMSG;
    uint32_t msgsize = JANA_POSIX_MQ_MSGSIZE;

    (void)mode;
    if (name == NULL) {
        errno = EINVAL;
        return (mqd_t)-1;
    }

    if (attr != NULL) {
        if ((attr->mq_maxmsg <= 0LL) || (attr->mq_msgsize <= 0LL) ||
            (attr->mq_maxmsg > (int64_t)JANA_POSIX_MQ_MAXMSG) ||
            (attr->mq_msgsize > (int64_t)JANA_POSIX_MQ_MSGSIZE)) {
            errno = EINVAL;
            return (mqd_t)-1;
        }
        maxmsg = (uint32_t)attr->mq_maxmsg;
        msgsize = (uint32_t)attr->mq_msgsize;
    }

    rc = jana_posix_mq_open(&jana_ipc_tbl, name, (uint32_t)oflag, maxmsg, msgsize, &mqd);
    if (rc != JANA_POSIX_OK) {
        errno = -rc;
        return (mqd_t)-1;
    }
    return (mqd_t)mqd;
}

int mq_send(mqd_t mqdes, const char *msg_ptr, size_t msg_len, unsigned int msg_prio)
{
    int32_t rc = 0;
    if (msg_ptr == NULL) {
        errno = EINVAL;
        return -1;
    }
    rc = jana_posix_mq_send(&jana_ipc_tbl, (int32_t)mqdes, (const uint8_t *)msg_ptr,
                            msg_len, (uint32_t)msg_prio);
    if (rc != JANA_POSIX_OK) {
        errno = -rc;
        return -1;
    }
    return 0;
}

ssize_t mq_receive(mqd_t mqdes, char *msg_ptr, size_t msg_len, unsigned int *msg_prio)
{
    size_t out_len = 0U;
    uint32_t prio = 0U;
    int32_t rc = 0;

    if (msg_ptr == NULL) {
        errno = EINVAL;
        return -1;
    }

    rc = jana_posix_mq_receive(&jana_ipc_tbl, (int32_t)mqdes, (uint8_t *)msg_ptr,
                               msg_len, &out_len, &prio);
    if (rc != JANA_POSIX_OK) {
        errno = -rc;
        return -1;
    }

    if (msg_prio != NULL) {
        *msg_prio = (unsigned int)prio;
    }
    return (ssize_t)out_len;
}

int mq_close(mqd_t mqdes)
{
    int32_t rc = jana_posix_mq_close(&jana_ipc_tbl, (int32_t)mqdes);
    if (rc != JANA_POSIX_OK) {
        errno = -rc;
        return -1;
    }
    return 0;
}
