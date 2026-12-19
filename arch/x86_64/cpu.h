/**
 * @file cpu.h
 * @brief Primitivas isoladas de proteção de hardware x86_64 (WP, NXE, SMEP, SMAP, TLB/Reg scrub).
 * @req HLR-SYS-004, HLR-SYS-006, HLR-TSP-SPACE-001, HLR-TSP-SPACE-004, HLR-TSP-SPACE-006, HLR-SAFE-001
 * @llr LLR-ARCH-001, LLR-ARCH-002
 *
 * Desvio MISRA DEV-001: Uso isolado de __asm__ volatile para registradores de controle,
 * MSRs, CPUID e sanitização de registradores/TLB sem equivalente em C11 padrão.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_ARCH_X86_64_CPU_H
#define JANA_ARCH_X86_64_CPU_H

#include <stdbool.h>
#include <stdint.h>

#define JANA_CR0_WP             (1ULL << 16)
#define JANA_CR4_SMEP           (1ULL << 7)
#define JANA_CR4_SMAP           (1ULL << 20)
#define JANA_MSR_IA32_EFER      0xC0000080U
#define JANA_EFER_NXE           (1ULL << 11)
#define JANA_MSR_SHIFT_HI       32U
#define JANA_MSR_MASK_LO        0xFFFFFFFFULL

#define JANA_CPUID_STD_MAX      0x00000000U
#define JANA_CPUID_EXT_FEAT_07  0x00000007U
#define JANA_CPUID_EXT_MAX      0x80000000U
#define JANA_CPUID_EXT_FEAT_81  0x80000001U
#define JANA_CPUID_81_EDX_NX    0x00100000U
#define JANA_CPUID_07_EBX_SMEP  0x00000080U
#define JANA_CPUID_07_EBX_SMAP  0x00100000U
#define JANA_DT_WORDS           5U
#define JANA_DT_SHIFT_16        16U
#define JANA_DT_SHIFT_32        32U
#define JANA_DT_SHIFT_48        48U
#define JANA_DT_WORD_MASK       0xFFFFULL

typedef struct {
    bool wp_enabled;
    bool nxe_enabled;
    bool smep_supported;
    bool smep_enabled;
    bool smap_supported;
    bool smap_enabled;
} jana_cpu_protections_t;

static inline uint64_t jana_cpu_read_cr0(void)
{
    uint64_t val = 0ULL;
    __asm__ volatile("mov %%cr0, %0" : "=r"(val));
    return val;
}

static inline void jana_cpu_write_cr0(uint64_t val)
{
    __asm__ volatile("mov %0, %%cr0" : : "r"(val) : "memory");
}

static inline uint64_t jana_cpu_read_cr3(void)
{
    uint64_t val = 0ULL;
    __asm__ volatile("mov %%cr3, %0" : "=r"(val));
    return val;
}

static inline void jana_cpu_write_cr3(uint64_t cr3)
{
    __asm__ volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
}

static inline uint64_t jana_cpu_read_cr4(void)
{
    uint64_t val = 0ULL;
    __asm__ volatile("mov %%cr4, %0" : "=r"(val));
    return val;
}

static inline void jana_cpu_write_cr4(uint64_t val)
{
    __asm__ volatile("mov %0, %%cr4" : : "r"(val) : "memory");
}

static inline uint64_t jana_cpu_rdmsr(uint32_t msr)
{
    uint32_t lo = 0U;
    uint32_t hi = 0U;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << JANA_MSR_SHIFT_HI) | (uint64_t)lo;
}

static inline uint64_t jana_cpu_rdtsc(void)
{
    uint32_t lo = 0U;
    uint32_t hi = 0U;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << JANA_MSR_SHIFT_HI) | (uint64_t)lo;
}

static inline void jana_cpu_wrmsr(uint32_t msr, uint64_t val)
{
    uint32_t lo = (uint32_t)(val & JANA_MSR_MASK_LO);
    uint32_t hi = (uint32_t)(val >> JANA_MSR_SHIFT_HI);
    __asm__ volatile("wrmsr" : : "c"(msr), "a"(lo), "d"(hi) : "memory");
}

static inline void jana_cpu_cpuid(uint32_t leaf,
                                  uint32_t subleaf,
                                  uint32_t *eax,
                                  uint32_t *ebx,
                                  uint32_t *ecx,
                                  uint32_t *edx)
{
    /* cppcheck-suppress variableScope */
    uint32_t a = 0U;
    /* cppcheck-suppress variableScope */
    uint32_t b = 0U;
    /* cppcheck-suppress variableScope */
    uint32_t c = 0U;
    /* cppcheck-suppress variableScope */
    uint32_t d = 0U;
    __asm__ volatile("cpuid"
                     : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                     : "a"(leaf), "c"(subleaf));
    if (eax != NULL) {
        *eax = a;
    }
    if (ebx != NULL) {
        *ebx = b;
    }
    if (ecx != NULL) {
        *ecx = c;
    }
    if (edx != NULL) {
        *edx = d;
    }
}

static inline void jana_arch_enable_protections(jana_cpu_protections_t *out)
{
    uint32_t max_std = 0U;
    uint32_t max_ext = 0U;
    uint32_t eax = 0U;
    uint32_t ebx = 0U;
    uint32_t ecx = 0U;
    uint32_t edx = 0U;
    uint64_t cr0 = 0ULL;
    uint64_t cr4 = 0ULL;
    uint64_t efer = 0ULL;
    bool nx_supported = false;
    bool smep_supported = false;
    bool smap_supported = false;

    cr0 = jana_cpu_read_cr0();
    if ((cr0 & JANA_CR0_WP) == 0ULL) {
        jana_cpu_write_cr0(cr0 | JANA_CR0_WP);
        cr0 = jana_cpu_read_cr0();
    }

    jana_cpu_cpuid(JANA_CPUID_EXT_MAX, 0U, &max_ext, &ebx, &ecx, &edx);
    if (max_ext >= JANA_CPUID_EXT_FEAT_81) {
        jana_cpu_cpuid(JANA_CPUID_EXT_FEAT_81, 0U, &eax, &ebx, &ecx, &edx);
        nx_supported = ((edx & JANA_CPUID_81_EDX_NX) != 0U);
    }

    efer = jana_cpu_rdmsr(JANA_MSR_IA32_EFER);
    if (nx_supported && ((efer & JANA_EFER_NXE) == 0ULL)) {
        jana_cpu_wrmsr(JANA_MSR_IA32_EFER, efer | JANA_EFER_NXE);
        efer = jana_cpu_rdmsr(JANA_MSR_IA32_EFER);
    }

    jana_cpu_cpuid(JANA_CPUID_STD_MAX, 0U, &max_std, &ebx, &ecx, &edx);
    if (max_std >= JANA_CPUID_EXT_FEAT_07) {
        jana_cpu_cpuid(JANA_CPUID_EXT_FEAT_07, 0U, &eax, &ebx, &ecx, &edx);
        smep_supported = ((ebx & JANA_CPUID_07_EBX_SMEP) != 0U);
        smap_supported = ((ebx & JANA_CPUID_07_EBX_SMAP) != 0U);
    }

    cr4 = jana_cpu_read_cr4();
    if (smep_supported) {
        cr4 |= JANA_CR4_SMEP;
    }
    if (smap_supported) {
        cr4 |= JANA_CR4_SMAP;
    }
    if (smep_supported || smap_supported) {
        jana_cpu_write_cr4(cr4);
        cr4 = jana_cpu_read_cr4();
    }

    if (out != NULL) {
        out->wp_enabled = ((cr0 & JANA_CR0_WP) != 0ULL);
        out->nxe_enabled = ((efer & JANA_EFER_NXE) != 0ULL);
        out->smep_supported = smep_supported;
        out->smep_enabled = ((cr4 & JANA_CR4_SMEP) != 0ULL);
        out->smap_supported = smap_supported;
        out->smap_enabled = ((cr4 & JANA_CR4_SMAP) != 0ULL);
    }
}

static inline void jana_arch_scrub_and_flush_tlb(uint64_t next_cr3, bool scrub_regs)
{
    if (next_cr3 != 0ULL) {
        jana_cpu_write_cr3(next_cr3);
    }

    if (scrub_regs) {
        __asm__ volatile(
            "xorl %%eax, %%eax\n\t"
            "xorl %%ecx, %%ecx\n\t"
            "xorl %%edx, %%edx\n\t"
            "xorl %%esi, %%esi\n\t"
            "xorl %%edi, %%edi\n\t"
            "xorl %%r8d, %%r8d\n\t"
            "xorl %%r9d, %%r9d\n\t"
            "xorl %%r10d, %%r10d\n\t"
            "xorl %%r11d, %%r11d"
            :
            :
            : "rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "cc", "memory");
    }
}

static inline void jana_cpu_pause(void)
{
    __asm__ volatile("pause" : : : "memory");
}

static inline void jana_cpu_halt_once(void)
{
    __asm__ volatile("hlt" : : : "memory");
}

static inline void jana_cpu_sti(void)
{
    __asm__ volatile("sti" : : : "memory");
}

static inline void jana_cpu_cli(void)
{
    __asm__ volatile("cli" : : : "memory");
}

static inline void jana_cpu_trigger_ud2_test(void)
{
    __asm__ volatile("ud2" : : : "memory");
}

static inline void jana_cpu_load_gdt(uint64_t gdt_base, uint16_t gdt_limit)
{
    uint16_t raw_dt[JANA_DT_WORDS];

    raw_dt[0] = gdt_limit;
    raw_dt[1] = (uint16_t)(gdt_base & JANA_DT_WORD_MASK);
    raw_dt[2] = (uint16_t)((gdt_base >> JANA_DT_SHIFT_16) & JANA_DT_WORD_MASK);
    raw_dt[3] = (uint16_t)((gdt_base >> JANA_DT_SHIFT_32) & JANA_DT_WORD_MASK);
    raw_dt[4] = (uint16_t)((gdt_base >> JANA_DT_SHIFT_48) & JANA_DT_WORD_MASK);

    __asm__ volatile(
        "lgdt (%0)\n\t"
        "movw $0x10, %%ax\n\t"
        "movw %%ax, %%ds\n\t"
        "movw %%ax, %%es\n\t"
        "movw %%ax, %%fs\n\t"
        "movw %%ax, %%gs\n\t"
        "movw %%ax, %%ss\n\t"
        "pushq $0x08\n\t"
        "leaq 1f(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n\t"
        "1:"
        :
        : "r"(raw_dt)
        : "rax", "memory");
}

static inline void jana_cpu_load_tss(uint16_t tss_selector)
{
    __asm__ volatile("ltr %0" : : "r"(tss_selector) : "memory");
}

static inline void jana_cpu_load_idt(uint64_t idt_base, uint16_t idt_limit)
{
    uint16_t raw_dt[JANA_DT_WORDS];

    raw_dt[0] = idt_limit;
    raw_dt[1] = (uint16_t)(idt_base & JANA_DT_WORD_MASK);
    raw_dt[2] = (uint16_t)((idt_base >> JANA_DT_SHIFT_16) & JANA_DT_WORD_MASK);
    raw_dt[3] = (uint16_t)((idt_base >> JANA_DT_SHIFT_32) & JANA_DT_WORD_MASK);
    raw_dt[4] = (uint16_t)((idt_base >> JANA_DT_SHIFT_48) & JANA_DT_WORD_MASK);

    __asm__ volatile("lidt (%0)" : : "r"(raw_dt) : "memory");
}

#endif /* JANA_ARCH_X86_64_CPU_H */
