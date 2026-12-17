/*
 * JANA RTOS Workstation - Stubs de Interrupção/Exceção x86_64 (GPR-only, 0 SSE/FPU)
 * Rastreabilidade: HLR-SAFE-005, HLR-SYS-004, HLR-SYS-006, LLR-IDT-001, LLR-IDT-002
 * Desvio MISRA DEV-002: Código assembly isolado para entrada/saída de exceções IDT (#DE/#UD/#DF/#GP/#PF).
 * SPDX-License-Identifier: Apache-2.0
 */

.section .text
.code64

.extern jana_idt_dispatch

.global jana_isr_de
.global jana_isr_ud
.global jana_isr_df
.global jana_isr_gp
.global jana_isr_pf
.global jana_isr_irq0
.global jana_isr_default

.type jana_isr_de, @function
jana_isr_de:
    pushq $0
    pushq $0
    jmp jana_isr_common

.type jana_isr_ud, @function
jana_isr_ud:
    pushq $0
    pushq $6
    jmp jana_isr_common

.type jana_isr_df, @function
jana_isr_df:
    /* CPU already pushed error code (0) for #DF */
    pushq $8
    jmp jana_isr_common

.type jana_isr_gp, @function
jana_isr_gp:
    /* CPU already pushed error code for #GP */
    pushq $13
    jmp jana_isr_common

.type jana_isr_pf, @function
jana_isr_pf:
    /* CPU already pushed error code for #PF */
    pushq $14
    jmp jana_isr_common

.type jana_isr_irq0, @function
jana_isr_irq0:
    pushq $0
    pushq $32
    jmp jana_isr_common

.type jana_isr_default, @function
jana_isr_default:
    pushq $0
    pushq $255
    jmp jana_isr_common

jana_isr_common:
    cld
    pushq %r15
    pushq %r14
    pushq %r13
    pushq %r12
    pushq %r11
    pushq %r10
    pushq %r9
    pushq %r8
    pushq %rbp
    pushq %rdi
    pushq %rsi
    pushq %rdx
    pushq %rcx
    pushq %rbx
    pushq %rax

    movq %rsp, %rdi
    call jana_idt_dispatch

    popq %rax
    popq %rbx
    popq %rcx
    popq %rdx
    popq %rsi
    popq %rdi
    popq %rbp
    popq %r8
    popq %r9
    popq %r10
    popq %r11
    popq %r12
    popq %r13
    popq %r14
    popq %r15

    addq $16, %rsp
    iretq
