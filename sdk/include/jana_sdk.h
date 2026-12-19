/**
 * @file jana_sdk.h
 * @brief SDK Freestanding Ring 3 (libjana-posix) para JANA RTOS Workstation (Zero Heap, Zero SSE/FPU).
 * @req HLR-POSIX-001, HLR-SHELL-005, HLR-IDE-004
 * @llr LLR-SLOT-001, LLR-IDE-007
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_SDK_H
#define JANA_SDK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define JANA_SYS_HEARTBEAT   3ULL
#define JANA_SYS_YIELD       4ULL
#define JANA_SYS_EXIT        5ULL
#define JANA_SYS_CLOCK_NS    6ULL
#define JANA_SYS_SLOT_ID     7ULL
#define JANA_SYS_RDTSC_SNAP  8ULL

#define JANA_RT_OK           0
#define JANA_RT_EINVAL       (-22)
#define JANA_RT_EAGAIN       (-11)

#define JANA_RT_MQ_SLOTS     8U
#define JANA_RT_MQ_MSG_BYTES 32U
#define JANA_RT_NSEC_PER_SEC 1000000000ULL
#define JANA_RT_Q16_SHIFT    16U

typedef struct {
    int64_t tv_sec;
    int64_t tv_nsec;
} jana_rt_timespec_t;

typedef struct {
    uint8_t bytes[JANA_RT_MQ_MSG_BYTES];
    uint32_t len;
    uint32_t prio;
} jana_rt_mq_msg_t;

typedef struct {
    jana_rt_mq_msg_t slots[JANA_RT_MQ_SLOTS];
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    bool initialized;
    uint8_t reserved0;
    uint8_t reserved1;
    uint8_t reserved2;
} jana_rt_mq_t;

typedef struct {
    int64_t integral_q16;
    int32_t kp_q16;
    int32_t ki_q16;
    int32_t kd_q16;
    int32_t prev_err;
    int32_t out_min;
    int32_t out_max;
} jana_rt_pid_t;

/* Ring 3 int 0x80 syscall wrappers */
uint64_t jana_sys_heartbeat(uint64_t word);
void jana_sys_yield(void);
void jana_sys_exit(uint32_t code);
uint64_t jana_sys_clock_gettime_ns(void);
uint64_t jana_sys_get_slot_id(void);
uint64_t jana_sys_rdtsc(void);

/* Deterministic zero-heap POSIX/RT helpers */
int32_t jana_rt_clock_gettime(jana_rt_timespec_t *ts);
int32_t jana_rt_mq_init(jana_rt_mq_t *mq);
int32_t jana_rt_mq_send(jana_rt_mq_t *mq, const uint8_t *msg, uint32_t len, uint32_t prio);
int32_t jana_rt_mq_receive(jana_rt_mq_t *mq, uint8_t *out, uint32_t cap, uint32_t *out_len, uint32_t *out_prio);

/* Integer Q16.16 fixed-point PID controller (zero SSE/FPU) */
void jana_rt_pid_init(jana_rt_pid_t *pid, int32_t kp_q16, int32_t ki_q16, int32_t kd_q16, int32_t out_min, int32_t out_max);
int32_t jana_rt_pid_step(jana_rt_pid_t *pid, int32_t setpoint, int32_t measured);

/* Application entry point implemented by each Ring 3 partition */
int jana_app_main(void);

#endif /* JANA_SDK_H */
