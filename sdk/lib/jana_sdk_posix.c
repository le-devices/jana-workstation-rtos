/**
 * @file jana_sdk_posix.c
 * @brief Implementação freestanding de libjana-posix (syscalls Ring 3, relógio, mq estática e PID Q16.16).
 * @req HLR-POSIX-001, HLR-SHELL-005, HLR-IDE-004
 * @llr LLR-SLOT-001, LLR-IDE-007
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana_sdk.h"

static uint64_t jana_sdk_syscall0(uint64_t num)
{
    uint64_t ret = num;
    __asm__ volatile("int $0x80" : "+a"(ret) : : "memory");
    return ret;
}

static uint64_t jana_sdk_syscall1(uint64_t num, uint64_t arg0)
{
    uint64_t ret = num;
    __asm__ volatile("int $0x80" : "+a"(ret) : "D"(arg0) : "memory");
    return ret;
}

uint64_t jana_sys_heartbeat(uint64_t word)
{
    return jana_sdk_syscall1(JANA_SYS_HEARTBEAT, word);
}

void jana_sys_yield(void)
{
    (void)jana_sdk_syscall0(JANA_SYS_YIELD);
}

void jana_sys_exit(uint32_t code)
{
    (void)jana_sdk_syscall1(JANA_SYS_EXIT, (uint64_t)code);
}

uint64_t jana_sys_clock_gettime_ns(void)
{
    return jana_sdk_syscall0(JANA_SYS_CLOCK_NS);
}

uint64_t jana_sys_get_slot_id(void)
{
    return jana_sdk_syscall0(JANA_SYS_SLOT_ID);
}

uint64_t jana_sys_rdtsc(void)
{
    return jana_sdk_syscall0(JANA_SYS_RDTSC_SNAP);
}

int32_t jana_rt_clock_gettime(jana_rt_timespec_t *ts)
{
    uint64_t ns = 0ULL;

    if (ts == NULL) {
        return JANA_RT_EINVAL;
    }
    ns = jana_sys_clock_gettime_ns();
    ts->tv_sec = (int64_t)(ns / JANA_RT_NSEC_PER_SEC);
    ts->tv_nsec = (int64_t)(ns % JANA_RT_NSEC_PER_SEC);
    return JANA_RT_OK;
}

int32_t jana_rt_mq_init(jana_rt_mq_t *mq)
{
    uint32_t i = 0U;
    uint32_t b = 0U;

    if (mq == NULL) {
        return JANA_RT_EINVAL;
    }
    for (i = 0U; i < JANA_RT_MQ_SLOTS; i++) {
        mq->slots[i].len = 0U;
        mq->slots[i].prio = 0U;
        for (b = 0U; b < JANA_RT_MQ_MSG_BYTES; b++) {
            mq->slots[i].bytes[b] = 0U;
        }
    }
    mq->head = 0U;
    mq->tail = 0U;
    mq->count = 0U;
    mq->initialized = true;
    mq->reserved0 = 0U;
    mq->reserved1 = 0U;
    mq->reserved2 = 0U;
    return JANA_RT_OK;
}

int32_t jana_rt_mq_send(jana_rt_mq_t *mq, const uint8_t *msg, uint32_t len, uint32_t prio)
{
    uint32_t b = 0U;
    jana_rt_mq_msg_t *slot = NULL;

    if ((mq == NULL) || (msg == NULL) || !mq->initialized || (len > JANA_RT_MQ_MSG_BYTES)) {
        return JANA_RT_EINVAL;
    }
    if (mq->count >= JANA_RT_MQ_SLOTS) {
        return JANA_RT_EAGAIN;
    }
    slot = &mq->slots[mq->head];
    slot->len = len;
    slot->prio = prio;
    for (b = 0U; b < len; b++) {
        slot->bytes[b] = msg[b];
    }
    mq->head += 1U;
    if (mq->head >= JANA_RT_MQ_SLOTS) {
        mq->head = 0U;
    }
    mq->count += 1U;
    return JANA_RT_OK;
}

int32_t jana_rt_mq_receive(jana_rt_mq_t *mq, uint8_t *out, uint32_t cap, uint32_t *out_len, uint32_t *out_prio)
{
    uint32_t b = 0U;
    const jana_rt_mq_msg_t *slot = NULL;

    if ((mq == NULL) || (out == NULL) || (out_len == NULL) || (out_prio == NULL) || !mq->initialized) {
        return JANA_RT_EINVAL;
    }
    if (mq->count == 0U) {
        return JANA_RT_EAGAIN;
    }
    slot = &mq->slots[mq->tail];
    if (slot->len > cap) {
        return JANA_RT_EINVAL;
    }
    for (b = 0U; b < slot->len; b++) {
        out[b] = slot->bytes[b];
    }
    *out_len = slot->len;
    *out_prio = slot->prio;
    mq->tail += 1U;
    if (mq->tail >= JANA_RT_MQ_SLOTS) {
        mq->tail = 0U;
    }
    mq->count -= 1U;
    return JANA_RT_OK;
}

void jana_rt_pid_init(jana_rt_pid_t *pid, int32_t kp_q16, int32_t ki_q16, int32_t kd_q16, int32_t out_min, int32_t out_max)
{
    if (pid == NULL) {
        return;
    }
    pid->integral_q16 = 0LL;
    pid->kp_q16 = kp_q16;
    pid->ki_q16 = ki_q16;
    pid->kd_q16 = kd_q16;
    pid->prev_err = 0;
    pid->out_min = out_min;
    pid->out_max = out_max;
}

int32_t jana_rt_pid_step(jana_rt_pid_t *pid, int32_t setpoint, int32_t measured)
{
    int64_t err = 0LL;
    int64_t deriv = 0LL;
    int64_t p_term = 0LL;
    int64_t d_term = 0LL;
    int64_t total_q16 = 0LL;
    int64_t out_val = 0LL;
    int64_t max_int = 1000000000LL;

    if (pid == NULL) {
        return 0;
    }
    err = (int64_t)setpoint - (int64_t)measured;
    deriv = err - (int64_t)pid->prev_err;
    pid->prev_err = (int32_t)err;

    pid->integral_q16 += err * (int64_t)pid->ki_q16;
    if (pid->integral_q16 > max_int) {
        pid->integral_q16 = max_int;
    } else if (pid->integral_q16 < -max_int) {
        pid->integral_q16 = -max_int;
    }

    p_term = err * (int64_t)pid->kp_q16;
    d_term = deriv * (int64_t)pid->kd_q16;
    total_q16 = p_term + pid->integral_q16 + d_term;
    out_val = total_q16 / (int64_t)(1U << JANA_RT_Q16_SHIFT);

    if (out_val > (int64_t)pid->out_max) {
        out_val = (int64_t)pid->out_max;
    } else if (out_val < (int64_t)pid->out_min) {
        out_val = (int64_t)pid->out_min;
    }
    return (int32_t)out_val;
}
