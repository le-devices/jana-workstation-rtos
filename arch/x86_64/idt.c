/**
 * @file idt.c
 * @brief Configuração estática da IDT de 256 entradas x86_64 e despacho de exceções ao Health Monitor (M4).
 * @req HLR-SAFE-005, HLR-SYS-003, HLR-SYS-004, HLR-SYS-006, HLR-SAFE-001
 * @llr LLR-IDT-001, LLR-IDT-002
 * SPDX-License-Identifier: Apache-2.0
 */
#include "idt.h"
#include "cpu.h"
#include "io.h"
#include "smp.h"

#define JANA_IDT_MASK_16       0xFFFFULL
#define JANA_IDT_MASK_32       0xFFFFFFFFULL
#define JANA_IDT_SHIFT_16      16U
#define JANA_IDT_SHIFT_32      32U
#define JANA_IDT_UD2_INSN_SZ   2ULL
#define JANA_IDT_RPL_MASK      3ULL
#define JANA_IDT_RPL_USER      3ULL
#define JANA_IDT_RFLAGS_USER   0x0002ULL
#define JANA_PIC_CMD_MASTER    0x0020U
#define JANA_PIC_EOI           0x20U

extern void jana_isr_de(void);
extern void jana_isr_ud(void);
extern void jana_isr_df(void);
extern void jana_isr_gp(void);
extern void jana_isr_pf(void);
extern void jana_isr_irq0(void);
extern void jana_isr_syscall(void);
extern void jana_isr_default(void);
extern uint64_t g_ring3_resume_rip;
extern uint64_t g_ring3_resume_rsp;

static jana_idt_entry_t g_idt[JANA_IDT_ENTRIES];
static jana_hm_state_t *g_idt_hm = NULL;
static uint32_t g_idt_active_part = 0U;
static volatile uint32_t g_idt_irq0_ticks = 0U;
static volatile uint64_t g_idt_fault_ticks = 0ULL;
static volatile uint32_t g_idt_last_action = JANA_HM_ACT_IGNORE;
static volatile bool g_idt_ud_selftest_armed = false;
static volatile bool g_idt_ud_caught = false;
static volatile bool g_idt_ring3_armed = false;
static volatile bool g_idt_ring3_ping_ok = false;
static volatile bool g_idt_ring3_done_ok = false;
static jana_slot_ctx_t *g_idt_slot_ctx = NULL;
static volatile uint32_t g_idt_slot_quantum = 0U;
static volatile uint64_t g_idt_mono_ns = 0ULL;

static void jana_idt_save_slot_frame(jana_slot_ctx_t *ctx, const jana_isr_frame_t *frame)
{
    ctx->rax = frame->rax;
    ctx->rbx = frame->rbx;
    ctx->rcx = frame->rcx;
    ctx->rdx = frame->rdx;
    ctx->rsi = frame->rsi;
    ctx->rdi = frame->rdi;
    ctx->rbp = frame->rbp;
    ctx->r8 = frame->r8;
    ctx->r9 = frame->r9;
    ctx->r10 = frame->r10;
    ctx->r11 = frame->r11;
    ctx->r12 = frame->r12;
    ctx->r13 = frame->r13;
    ctx->r14 = frame->r14;
    ctx->r15 = frame->r15;
    ctx->rip = frame->rip;
    ctx->rsp = frame->rsp;
    ctx->rflags = frame->rflags;
}

static void jana_idt_resume_kernel(jana_isr_frame_t *frame)
{
    g_idt_slot_ctx = NULL;
    g_idt_slot_quantum = 0U;
    frame->rip = g_ring3_resume_rip;
    frame->cs = (uint64_t)JANA_GDT_SEL_KCODE;
    frame->rflags = JANA_IDT_RFLAGS_USER;
    frame->rsp = g_ring3_resume_rsp;
    frame->ss = (uint64_t)JANA_GDT_SEL_KDATA;
}

static void jana_idt_set_gate(uint32_t vec,
                              void (*handler)(void),
                              uint8_t ist,
                              uint8_t type_attr)
{
    uintptr_t hptr = (uintptr_t)handler;
    uint64_t addr = (uint64_t)hptr;

    if (vec >= JANA_IDT_ENTRIES) {
        return;
    }

    g_idt[vec].offset_lo = (uint16_t)(addr & JANA_IDT_MASK_16);
    g_idt[vec].selector = (uint16_t)JANA_GDT_SEL_KCODE;
    g_idt[vec].ist = ist;
    g_idt[vec].type_attr = type_attr;
    g_idt[vec].offset_mid = (uint16_t)((addr >> JANA_IDT_SHIFT_16) & JANA_IDT_MASK_16);
    g_idt[vec].offset_hi = (uint32_t)((addr >> JANA_IDT_SHIFT_32) & JANA_IDT_MASK_32);
    g_idt[vec].zero = 0U;
}

jana_status_t jana_idt_init(jana_hm_state_t *hm, uint32_t active_partition_id)
{
    uint32_t v = 0U;
    uintptr_t idt_addr = 0U;
    uint16_t idt_limit = 0U;

    if (hm == NULL) {
        return JANA_ERR_NULL_PTR;
    }
    if (!hm->initialized || (active_partition_id >= hm->num_partitions)) {
        return JANA_ERR_INVALID_ARG;
    }

    for (v = 0U; v < JANA_IDT_ENTRIES; v++) {
        jana_idt_set_gate(v, jana_isr_default, JANA_IDT_IST_NONE, JANA_IDT_ATTR_INT_GATE);
    }

    jana_idt_set_gate(JANA_IDT_VEC_DE, jana_isr_de, JANA_IDT_IST_NONE, JANA_IDT_ATTR_INT_GATE);
    jana_idt_set_gate(JANA_IDT_VEC_UD, jana_isr_ud, JANA_IDT_IST_NONE, JANA_IDT_ATTR_INT_GATE);
    jana_idt_set_gate(JANA_IDT_VEC_DF, jana_isr_df, JANA_IDT_IST_DF, JANA_IDT_ATTR_INT_GATE);
    jana_idt_set_gate(JANA_IDT_VEC_GP, jana_isr_gp, JANA_IDT_IST_NONE, JANA_IDT_ATTR_INT_GATE);
    jana_idt_set_gate(JANA_IDT_VEC_PF, jana_isr_pf, JANA_IDT_IST_NONE, JANA_IDT_ATTR_INT_GATE);
    jana_idt_set_gate(JANA_IDT_VEC_IRQ0, jana_isr_irq0, JANA_IDT_IST_NONE, JANA_IDT_ATTR_INT_GATE);
    jana_idt_set_gate(JANA_IDT_VEC_SYSCALL, jana_isr_syscall, JANA_IDT_IST_NONE, JANA_IDT_ATTR_USER_GATE);

    g_idt_hm = hm;
    g_idt_active_part = active_partition_id;
    g_idt_irq0_ticks = 0U;
    g_idt_fault_ticks = 0ULL;
    g_idt_last_action = JANA_HM_ACT_IGNORE;
    g_idt_ud_selftest_armed = false;
    g_idt_ud_caught = false;
    g_idt_ring3_armed = false;
    g_idt_ring3_ping_ok = false;
    g_idt_ring3_done_ok = false;
    g_idt_slot_ctx = NULL;
    g_idt_slot_quantum = 0U;

    idt_addr = (uintptr_t)&g_idt[0];
    idt_limit = (uint16_t)(sizeof(g_idt) - 1U);
    jana_cpu_load_idt((uint64_t)idt_addr, idt_limit);
    return JANA_OK;
}

void jana_idt_load_current(void)
{
    uintptr_t idt_addr = (uintptr_t)&g_idt[0];
    uint16_t idt_limit = (uint16_t)(sizeof(g_idt) - 1U);
    jana_cpu_load_idt((uint64_t)idt_addr, idt_limit);
}

void jana_idt_set_slot_ctx(jana_slot_ctx_t *ctx, uint32_t quantum_ticks)
{
    g_idt_slot_ctx = ctx;
    g_idt_slot_quantum = (quantum_ticks > 0U) ? quantum_ticks : 1U;
}

void jana_idt_set_mono_ns(uint64_t mono_ns)
{
    g_idt_mono_ns = mono_ns;
}

void jana_idt_set_active_partition(uint32_t partition_id)
{
    if ((g_idt_hm != NULL) && (partition_id < g_idt_hm->num_partitions)) {
        g_idt_active_part = partition_id;
    }
}

void jana_idt_arm_ud_selftest(bool enable)
{
    g_idt_ud_caught = false;
    g_idt_ud_selftest_armed = enable;
}

bool jana_idt_ud_selftest_caught(void)
{
    return g_idt_ud_caught;
}

void jana_idt_arm_ring3_selftest(bool enable)
{
    g_idt_ring3_ping_ok = false;
    g_idt_ring3_done_ok = false;
    g_idt_ring3_armed = enable;
}

bool jana_idt_ring3_selftest_passed(void)
{
    return g_idt_ring3_ping_ok && g_idt_ring3_done_ok;
}

uint32_t jana_idt_get_irq0_count(void)
{
    return g_idt_irq0_ticks;
}

uint32_t jana_idt_get_last_action(void)
{
    return g_idt_last_action;
}

void jana_idt_dispatch(jana_isr_frame_t *frame)
{
    uint32_t fault_class = JANA_HM_FAULT_GP;
    uint32_t action = JANA_HM_ACT_IGNORE;
    uint64_t vec = 0ULL;

    if (frame == NULL) {
        return;
    }

    vec = frame->vector;
    if (vec == (uint64_t)JANA_IDT_VEC_IRQ0) {
        if (g_idt_irq0_ticks < UINT32_MAX) {
            g_idt_irq0_ticks += 1U;
        }
        jana_outb(JANA_PIC_CMD_MASTER, JANA_PIC_EOI);
        if ((g_idt_slot_ctx != NULL) && ((frame->cs & JANA_IDT_RPL_MASK) == JANA_IDT_RPL_USER)) {
            if (g_idt_slot_quantum > 0U) {
                g_idt_slot_quantum -= 1U;
            }
            if (g_idt_slot_quantum == 0U) {
                if (g_idt_slot_ctx->preempt_count < UINT32_MAX) {
                    g_idt_slot_ctx->preempt_count += 1U;
                }
                jana_idt_save_slot_frame(g_idt_slot_ctx, frame);
                jana_idt_resume_kernel(frame);
            }
        }
        return;
    }

    if (vec == (uint64_t)JANA_IDT_VEC_SYSCALL) {
        if (((frame->cs & JANA_IDT_RPL_MASK) == JANA_IDT_RPL_USER) &&
            (frame->cs == (uint64_t)JANA_GDT_SEL_UCODE_R3) &&
            (frame->ss == (uint64_t)JANA_GDT_SEL_UDATA_R3)) {
            if (g_idt_ring3_armed) {
                if ((frame->rax == JANA_RING3_SYSCALL_PING) &&
                    (frame->rdi == JANA_RING3_ARG_MAGIC)) {
                    g_idt_ring3_ping_ok = true;
                    frame->rax = JANA_RING3_PING_MAGIC;
                    return;
                }
                if ((frame->rax == JANA_RING3_SYSCALL_DONE) &&
                    g_idt_ring3_ping_ok &&
                    (frame->rdi == JANA_RING3_PING_MAGIC)) {
                    g_idt_ring3_done_ok = true;
                    g_idt_ring3_armed = false;
                    jana_idt_resume_kernel(frame);
                    return;
                }
            }
            if (g_idt_slot_ctx != NULL) {
                if (frame->rax == JANA_RING3_SYSCALL_HEARTBEAT) {
                    if (g_idt_slot_ctx->run_steps < UINT32_MAX) {
                        g_idt_slot_ctx->run_steps += 1U;
                    }
                    g_idt_slot_ctx->last_heartbeat_word = frame->rdi;
                    frame->rax = (uint64_t)g_idt_slot_ctx->run_steps;
                    return;
                }
                if (frame->rax == JANA_RING3_SYSCALL_YIELD) {
                    if (g_idt_slot_ctx->yield_count < UINT32_MAX) {
                        g_idt_slot_ctx->yield_count += 1U;
                    }
                    jana_idt_save_slot_frame(g_idt_slot_ctx, frame);
                    jana_idt_resume_kernel(frame);
                    return;
                }
                if (frame->rax == JANA_RING3_SYSCALL_EXIT) {
                    g_idt_slot_ctx->exited = true;
                    g_idt_slot_ctx->exit_code = (uint32_t)(frame->rdi & JANA_IDT_MASK_32);
                    jana_idt_save_slot_frame(g_idt_slot_ctx, frame);
                    jana_idt_resume_kernel(frame);
                    return;
                }
                if (frame->rax == JANA_RING3_SYSCALL_CLOCK_NS) {
                    frame->rax = g_idt_mono_ns;
                    return;
                }
                if (frame->rax == JANA_RING3_SYSCALL_SLOT_ID) {
                    frame->rax = (uint64_t)g_idt_active_part;
                    return;
                }
                if (frame->rax == JANA_RING3_SYSCALL_RDTSC_SNAP) {
                    frame->rax = jana_cpu_rdtsc();
                    return;
                }
            }
        }
        return;
    }

    if (vec == (uint64_t)JANA_IDT_VEC_DE) {
        fault_class = JANA_HM_FAULT_DE;
    } else if (vec == (uint64_t)JANA_IDT_VEC_UD) {
        fault_class = JANA_HM_FAULT_UD;
    } else if (vec == (uint64_t)JANA_IDT_VEC_DF) {
        fault_class = JANA_HM_FAULT_DF;
    } else if (vec == (uint64_t)JANA_IDT_VEC_GP) {
        fault_class = JANA_HM_FAULT_GP;
    } else if (vec == (uint64_t)JANA_IDT_VEC_PF) {
        fault_class = JANA_HM_FAULT_PF;
    } else {
        return;
    }

    if (g_idt_fault_ticks < UINT64_MAX) {
        g_idt_fault_ticks += 1ULL;
    }

    if (g_idt_hm != NULL) {
        if (jana_hm_report_fault(g_idt_hm, g_idt_active_part, fault_class,
                                 frame->rip, frame->error_code,
                                 g_idt_fault_ticks, &action) == JANA_OK) {
            g_idt_last_action = action;
        }
    }

    if ((vec == (uint64_t)JANA_IDT_VEC_UD) && g_idt_ud_selftest_armed) {
        g_idt_ud_selftest_armed = false;
        g_idt_ud_caught = true;
        frame->rip += JANA_IDT_UD2_INSN_SZ;
        return;
    }

    if ((g_idt_slot_ctx != NULL) && ((frame->cs & JANA_IDT_RPL_MASK) == JANA_IDT_RPL_USER)) {
        if (g_idt_slot_ctx->fault_count < UINT32_MAX) {
            g_idt_slot_ctx->fault_count += 1U;
        }
        g_idt_slot_ctx->faulted = true;
        jana_idt_save_slot_frame(g_idt_slot_ctx, frame);
        jana_idt_resume_kernel(frame);
    }
}
