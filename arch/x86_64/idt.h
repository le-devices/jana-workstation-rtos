/**
 * @file idt.h
 * @brief Tabela IDT estática de 256 entradas x86_64 (#DE/#UD/#DF/#GP/#PF, IST1, int 0x80 DPL=3) e despacho ao Health Monitor (M4/M5).
 * @req HLR-SAFE-005, HLR-SYS-003, HLR-SYS-004, HLR-SYS-006, HLR-SAFE-001
 * @llr LLR-IDT-001, LLR-IDT-002, LLR-ARCH-003
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_ARCH_X86_64_IDT_H
#define JANA_ARCH_X86_64_IDT_H

#include "jana/hm.h"

#define JANA_IDT_ENTRIES        256U
#define JANA_IDT_VEC_DE         0U
#define JANA_IDT_VEC_UD         6U
#define JANA_IDT_VEC_DF         8U
#define JANA_IDT_VEC_GP         13U
#define JANA_IDT_VEC_PF         14U
#define JANA_IDT_VEC_IRQ0       32U
#define JANA_IDT_VEC_SYSCALL    128U
#define JANA_IDT_VEC_DEFAULT    255U

#define JANA_IDT_ATTR_INT_GATE  0x8EU
#define JANA_IDT_ATTR_USER_GATE 0xEEU
#define JANA_IDT_IST_NONE       0U
#define JANA_IDT_IST_DF         1U

#define JANA_RING3_SYSCALL_PING      1ULL
#define JANA_RING3_SYSCALL_DONE      2ULL
#define JANA_RING3_SYSCALL_HEARTBEAT  3ULL
#define JANA_RING3_SYSCALL_YIELD      4ULL
#define JANA_RING3_SYSCALL_EXIT       5ULL
#define JANA_RING3_SYSCALL_CLOCK_NS   6ULL
#define JANA_RING3_SYSCALL_SLOT_ID    7ULL
#define JANA_RING3_SYSCALL_RDTSC_SNAP 8ULL
#define JANA_RING3_ARG_MAGIC         0x4A414E41ULL
#define JANA_RING3_PING_MAGIC        0x52334F4BULL
#define JANA_SLOT_RUN_QUANTUM_TICKS  3U

typedef struct {
    uint64_t rax;
    uint64_t rbx;
    uint64_t rcx;
    uint64_t rdx;
    uint64_t rsi;
    uint64_t rdi;
    uint64_t rbp;
    uint64_t r8;
    uint64_t r9;
    uint64_t r10;
    uint64_t r11;
    uint64_t r12;
    uint64_t r13;
    uint64_t r14;
    uint64_t r15;
    uint64_t rip;
    uint64_t rsp;
    uint64_t rflags;
    uint64_t pml4_phys;
    uint64_t last_heartbeat_word;
    uint32_t run_steps;
    uint32_t yield_count;
    uint32_t preempt_count;
    uint32_t fault_count;
    uint32_t exit_code;
    uint32_t reserved0;
    bool active;
    bool exited;
    bool faulted;
    uint8_t reserved1;
    uint32_t reserved2;
} jana_slot_ctx_t;

typedef struct {
    uint16_t offset_lo;
    uint16_t selector;
    uint8_t ist;
    uint8_t type_attr;
    uint16_t offset_mid;
    uint32_t offset_hi;
    uint32_t zero;
} jana_idt_entry_t;

typedef struct {
    uint64_t rax;
    uint64_t rbx;
    uint64_t rcx;
    uint64_t rdx;
    uint64_t rsi;
    uint64_t rdi;
    uint64_t rbp;
    uint64_t r8;
    uint64_t r9;
    uint64_t r10;
    uint64_t r11;
    uint64_t r12;
    uint64_t r13;
    uint64_t r14;
    uint64_t r15;
    uint64_t vector;
    uint64_t error_code;
    uint64_t rip;
    uint64_t cs;
    uint64_t rflags;
    uint64_t rsp;
    uint64_t ss;
} jana_isr_frame_t;

jana_status_t jana_idt_init(jana_hm_state_t *hm, uint32_t active_partition_id);
void jana_idt_load_current(void);
void jana_idt_set_active_partition(uint32_t partition_id);
void jana_idt_arm_ud_selftest(bool enable);
bool jana_idt_ud_selftest_caught(void);
void jana_idt_arm_ring3_selftest(bool enable);
bool jana_idt_ring3_selftest_passed(void);
void jana_idt_set_slot_ctx(jana_slot_ctx_t *ctx, uint32_t quantum_ticks);
void jana_idt_set_mono_ns(uint64_t mono_ns);
uint32_t jana_idt_get_irq0_count(void);
uint32_t jana_idt_get_last_action(void);
void jana_idt_dispatch(jana_isr_frame_t *frame);
bool jana_arch_enter_ring3_selftest(uint64_t user_rip, uint64_t user_rsp);
void jana_arch_run_slot_quantum(jana_slot_ctx_t *ctx);

#endif /* JANA_ARCH_X86_64_IDT_H */
