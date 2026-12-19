/*
 * JANA RTOS - Bootstrap x86_64 Long Mode (Multiboot1 + Multiboot2 + PVH ELF Note)
 * Rastreabilidade: HLR-SYS-001, HLR-SYS-006, HLR-TSP-SPACE-001, HLR-TSP-SPACE-003, LLR-BOOT-001, LLR-BOOT-002
 * Desvio MISRA DEV-002: Código assembly isolado para transição de modo x86_64.
 * SPDX-License-Identifier: Apache-2.0
 */

.set MB1_MAGIC,         0x1BADB002
.set MB1_FLAGS,         0x00000000
.set MB1_CHECKSUM,      -(MB1_MAGIC + MB1_FLAGS)

.set MB2_MAGIC,         0xE85250D6
.set MB2_ARCH_I386,     0x00000000
.set MB2_HDR_LEN,       (mb2_header_end - mb2_header_start)
.set MB2_CHECKSUM,      -(MB2_MAGIC + MB2_ARCH_I386 + MB2_HDR_LEN)

.set XEN_ELFNOTE_PHYS32_ENTRY, 18

.section .multiboot, "a"
.align 4
mb1_header_start:
    .long MB1_MAGIC
    .long MB1_FLAGS
    .long MB1_CHECKSUM

.align 8
mb2_header_start:
    .long MB2_MAGIC
    .long MB2_ARCH_I386
    .long MB2_HDR_LEN
    .long MB2_CHECKSUM
    /* End tag */
    .word 0
    .word 0
    .long 8
mb2_header_end:

.section .note.pvh, "a", @note
.align 4
    .long 4                         /* namesz */
    .long 4                         /* descsz */
    .long XEN_ELFNOTE_PHYS32_ENTRY  /* type */
    .asciz "Xen"                    /* name (4 bytes incl. NUL) */
    .long _start32                  /* desc: 32-bit physical entry */

.section .text.boot, "ax"
.code32
.global _start32
.type _start32, @function
_start32:
    cli
    cld
    movl $boot_stack_top, %esp

    /* Zerar tabelas de páginas estáticas (4 * 4096 bytes = 4096 dwords) */
    xorl %eax, %eax
    movl $boot_pml4, %edi
    movl $4096, %ecx
    rep stosl

    /* PML4[0] -> boot_pdpt (P | RW | US = 0x07; PDPT[0]/PDPT[3] mantêm US=0 para kernel/MMIO) */
    movl $boot_pdpt, %eax
    orl  $0x07, %eax
    movl %eax, boot_pml4

    /* PDPT[0] -> boot_pd (P | RW = 0x03, Supervisor-only) */
    movl $boot_pd, %eax
    orl  $0x03, %eax
    movl %eax, boot_pdpt

    /* PDPT[3] (3..4 GiB) -> boot_pd_mmio (P | RW = 0x03, Supervisor-only) */
    movl $boot_pd_mmio, %eax
    orl  $0x03, %eax
    movl %eax, boot_pdpt + 24

    /* PD_MMIO[503] -> 0xFEE00000 (LAPIC MMIO 2 MiB: P | RW | PWT | PCD | PS = 0x9B) */
    movl $0xFEE0009B, boot_pd_mmio + (503 * 8)
    movl $0x00000000, boot_pd_mmio + (503 * 8) + 4

    /* PD[0..511] -> Identity map 1 GiB usando páginas de 2 MiB (P | RW | PS = 0x83) */
    xorl %ecx, %ecx
    movl $0x00000083, %eax
.Lfill_pd:
    movl %eax, boot_pd(, %ecx, 8)
    movl $0, boot_pd + 4(, %ecx, 8)
    addl $0x00200000, %eax
    incl %ecx
    cmpl $512, %ecx
    jl .Lfill_pd

    /* Carregar CR3 com boot_pml4 */
    movl $boot_pml4, %eax
    movl %eax, %cr3

    /* Habilitar PAE em CR4 (bit 5) */
    movl %cr4, %eax
    orl  $0x20, %eax
    movl %eax, %cr4

    /* Habilitar Long Mode em IA32_EFER (MSR 0xC0000080, bit 8 LME) */
    movl $0xC0000080, %ecx
    rdmsr
    orl  $0x0100, %eax
    wrmsr

    /* Habilitar Paging (PG bit 31) e Write Protect (WP bit 16) em CR0 */
    movl %cr0, %eax
    orl  $0x80010000, %eax
    movl %eax, %cr0

    /* Carregar GDT 64-bit e saltar para Long Mode */
    lgdt gdt64_ptr
    ljmp $0x08, $_start64

.code64
.global _start64
.type _start64, @function
_start64:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss

    movq $boot_stack_top, %rsp

    /* Zerar seção .bss (não inclui .boot_tables) */
    movq $__bss_start, %rdi
    movq $__bss_end, %rcx
    subq %rdi, %rcx
    xorl %eax, %eax
    rep stosb

    call jana_kmain

.Lhalt:
    cli
    hlt
    jmp .Lhalt

.section .rodata.boot, "a"
.align 16
.global gdt64_start
gdt64_start:
    .quad 0x0000000000000000        /* 0x00: Null descriptor */
    .quad 0x00AF9A000000FFFF        /* 0x08: 64-bit Code (Ring 0, RX) */
    .quad 0x00CF92000000FFFF        /* 0x10: 64-bit Data (Ring 0, RW) */
    .quad 0x00AFFA000000FFFF        /* 0x18: 64-bit Code (Ring 3, RX, DPL=3) */
    .quad 0x00CFF2000000FFFF        /* 0x20: 64-bit Data (Ring 3, RW, DPL=3) */
    .quad 0x0000000000000000        /* 0x28: 64-bit TSS descriptor (low 8 bytes) */
    .quad 0x0000000000000000        /* 0x30: 64-bit TSS descriptor (high 8 bytes) */
gdt64_end:

gdt64_ptr:
    .word (gdt64_end - gdt64_start - 1)
    .quad gdt64_start

/*
 * Relocatable SMP AP Trampoline (copied to physical 0x8000, SIPI vector 0x08).
 * Mailbox at 0x8F00:
 *   0x8F00: uint64_t cr3 (boot_pml4 physical address)
 *   0x8F08: uint64_t rsp (AP kernel stack top, 16-byte aligned)
 *   0x8F10: uint64_t core_id (passed in %rdi)
 *   0x8F18: uint64_t entry64 (jana_smp_ap_entry64)
 */
.align 16
.global jana_ap_trampoline_start
.global jana_ap_trampoline_end
jana_ap_trampoline_start:
.code16
    cli
    cld
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss

    movw $(0x8000 + (jana_ap_gdt_ptr - jana_ap_trampoline_start)), %bx
    lgdt (%bx)

    movl %cr0, %eax
    orl  $0x00000001, %eax
    movl %eax, %cr0
    ljmpl $0x08, $(0x8000 + (jana_ap_pm32 - jana_ap_trampoline_start))

.code32
.align 16
jana_ap_pm32:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss

    movl 0x8F00, %eax
    movl %eax, %cr3

    movl %cr4, %eax
    orl  $0x20, %eax
    movl %eax, %cr4

    movl $0xC0000080, %ecx
    rdmsr
    orl  $0x0100, %eax
    wrmsr

    movl %cr0, %eax
    orl  $0x80010000, %eax
    movl %eax, %cr0

    ljmpl $0x18, $(0x8000 + (jana_ap_lm64 - jana_ap_trampoline_start))

.code64
.align 16
jana_ap_lm64:
    movw $0x20, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss

    movq 0x8F08, %rsp
    movq 0x8F10, %rdi
    movq 0x8F18, %rax
    call *%rax

.Lap_halt:
    cli
    hlt
    jmp .Lap_halt

.align 16
jana_ap_gdt:
    .quad 0x0000000000000000        /* 0x00: Null */
    .quad 0x00CF9A000000FFFF        /* 0x08: 32-bit Code */
    .quad 0x00CF92000000FFFF        /* 0x10: 32-bit Data */
    .quad 0x00AF9A000000FFFF        /* 0x18: 64-bit Code */
    .quad 0x00CF92000000FFFF        /* 0x20: 64-bit Data */
jana_ap_gdt_end:

jana_ap_gdt_ptr:
    .word (jana_ap_gdt_end - jana_ap_gdt - 1)
    .long (0x8000 + (jana_ap_gdt - jana_ap_trampoline_start))
jana_ap_trampoline_end:

.section .boot_tables, "aw", @nobits
.align 4096
.global boot_pml4
boot_pml4:
    .skip 4096
.global boot_pdpt
boot_pdpt:
    .skip 4096
.global boot_pd
boot_pd:
    .skip 4096
.global boot_pd_mmio
boot_pd_mmio:
    .skip 4096
boot_stack_bottom:
    .skip 16384
boot_stack_top:
