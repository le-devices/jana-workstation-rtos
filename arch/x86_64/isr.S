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
.global jana_isr_syscall
.global jana_isr_default
.global jana_arch_enter_ring3_selftest
.global jana_arch_run_slot_quantum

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

.type jana_isr_syscall, @function
jana_isr_syscall:
    pushq $0
    pushq $128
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

.type jana_arch_enter_ring3_selftest, @function
jana_arch_enter_ring3_selftest:
    pushq %rbx
    pushq %rbp
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15

    leaq .Lring3_resume(%rip), %rax
    movq %rax, g_ring3_resume_rip(%rip)
    movq %rsp, g_ring3_resume_rsp(%rip)

    movw $0x23, %ax
    movw %ax, %ds
    movw %ax, %es

    pushq $0x23
    pushq %rsi
    pushq $0x0002
    pushq $0x1B
    pushq %rdi
    iretq

.Lring3_resume:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbp
    popq %rbx
    movl $1, %eax
    ret

.type jana_arch_run_slot_quantum, @function
jana_arch_run_slot_quantum:
    pushq %rbx
    pushq %rbp
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15

    movq %cr3, %rax
    movq %rax, g_slot_kernel_cr3(%rip)
    leaq .Lslot_resume(%rip), %rax
    movq %rax, g_ring3_resume_rip(%rip)
    movq %rsp, g_ring3_resume_rsp(%rip)

    /* Load slot disjoint PML4 into CR3 (offset 144) */
    movq 144(%rdi), %rax
    movq %rax, %cr3

    movw $0x23, %ax
    movw %ax, %ds
    movw %ax, %es

    /* Build iretq frame: SS, RSP (128), RFLAGS (136 | IF), CS, RIP (120) */
    pushq $0x23
    pushq 128(%rdi)
    movq 136(%rdi), %rax
    orq  $0x0202, %rax
    andq $0x0000000000000FFF, %rax
    pushq %rax
    pushq $0x1B
    pushq 120(%rdi)

    /* Restore Ring 3 GPRs from jana_slot_ctx_t (restore rdi last) */
    movq 0(%rdi), %rax
    movq 8(%rdi), %rbx
    movq 16(%rdi), %rcx
    movq 24(%rdi), %rdx
    movq 32(%rdi), %rsi
    movq 48(%rdi), %rbp
    movq 56(%rdi), %r8
    movq 64(%rdi), %r9
    movq 72(%rdi), %r10
    movq 80(%rdi), %r11
    movq 88(%rdi), %r12
    movq 96(%rdi), %r13
    movq 104(%rdi), %r14
    movq 112(%rdi), %r15
    movq 40(%rdi), %rdi
    iretq

.Lslot_resume:
    movq g_slot_kernel_cr3(%rip), %rax
    movq %rax, %cr3
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbp
    popq %rbx
    ret

.section .bss
.align 8
.global g_ring3_resume_rip
g_ring3_resume_rip:
    .quad 0
.global g_ring3_resume_rsp
g_ring3_resume_rsp:
    .quad 0
.global g_slot_kernel_cr3
g_slot_kernel_cr3:
    .quad 0
