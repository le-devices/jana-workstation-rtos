/**
 * @file smp.c
 * @brief Inicialização estática SMP por núcleo, GDT gravável + TSS64 (IST1) e construtores ICR LAPIC x86_64.
 * @req HLR-MC-004, HLR-MC-005, HLR-SYS-003, HLR-SAFE-001, HLR-SAFE-005
 * @llr LLR-SMP-001, LLR-SMP-002
 * SPDX-License-Identifier: Apache-2.0
 */
#include "smp.h"
#include "cpu.h"

#define JANA_SMP_ADDR_SHIFT_HI 32U
#define JANA_SMP_ADDR_MASK_LO  0xFFFFFFFFULL
#define JANA_GDT_DESC_KCODE    0x00AF9A000000FFFFULL
#define JANA_GDT_DESC_KDATA    0x00CF92000000FFFFULL
#define JANA_GDT_DESC_UCODE    0x00AFFA000000FFFFULL
#define JANA_GDT_DESC_UDATA    0x00CFF2000000FFFFULL
#define JANA_GDT_IDX_NULL      0U
#define JANA_GDT_IDX_KCODE     1U
#define JANA_GDT_IDX_KDATA     2U
#define JANA_GDT_IDX_UCODE     3U
#define JANA_GDT_IDX_UDATA     4U
#define JANA_GDT_IDX_TSS_LO    5U
#define JANA_GDT_IDX_TSS_HI    6U
#define JANA_TSS_ACCESS_AVAIL  0x89ULL
#define JANA_TSS_LIM_MASK_LO   0xFFFFULL
#define JANA_TSS_BASE_MASK_24  0xFFFFFFULL
#define JANA_TSS_BASE_MASK_8   0xFFULL
#define JANA_TSS_SHIFT_16      16U
#define JANA_TSS_SHIFT_24      24U
#define JANA_TSS_SHIFT_40      40U
#define JANA_TSS_SHIFT_56      56U

static JANA_CACHELINE_ALIGN jana_per_core_hw_t g_per_core_hw[JANA_MAX_CORES];

static void jana_smp_zero_tss(jana_tss64_t *tss)
{
    uint32_t i = 0U;

    tss->reserved0 = 0U;
    tss->rsp0_lo = 0U;
    tss->rsp0_hi = 0U;
    tss->rsp1_lo = 0U;
    tss->rsp1_hi = 0U;
    tss->rsp2_lo = 0U;
    tss->rsp2_hi = 0U;
    tss->reserved1 = 0U;
    tss->reserved2 = 0U;
    for (i = 0U; i < JANA_SMP_TSS_IST_WORDS; i++) {
        tss->ist_words[i] = 0U;
    }
    tss->reserved3 = 0U;
    tss->reserved4 = 0U;
    tss->reserved5 = 0U;
    tss->iomap_base = (uint16_t)sizeof(jana_tss64_t);
}

static void jana_smp_build_gdt(jana_per_core_hw_t *hw)
{
    uintptr_t tss_ptr = (uintptr_t)&hw->tss;
    uint64_t tss_base = (uint64_t)tss_ptr;
    uint64_t tss_limit = (uint64_t)(sizeof(jana_tss64_t) - 1U);
    uint64_t desc_lo = 0ULL;
    uint64_t desc_hi = 0ULL;

    hw->gdt[JANA_GDT_IDX_NULL] = 0ULL;
    hw->gdt[JANA_GDT_IDX_KCODE] = JANA_GDT_DESC_KCODE;
    hw->gdt[JANA_GDT_IDX_KDATA] = JANA_GDT_DESC_KDATA;
    hw->gdt[JANA_GDT_IDX_UCODE] = JANA_GDT_DESC_UCODE;
    hw->gdt[JANA_GDT_IDX_UDATA] = JANA_GDT_DESC_UDATA;

    desc_lo = (tss_limit & JANA_TSS_LIM_MASK_LO) |
              ((tss_base & JANA_TSS_BASE_MASK_24) << JANA_TSS_SHIFT_16) |
              (JANA_TSS_ACCESS_AVAIL << JANA_TSS_SHIFT_40) |
              (((tss_base >> JANA_TSS_SHIFT_24) & JANA_TSS_BASE_MASK_8) << JANA_TSS_SHIFT_56);
    desc_hi = (tss_base >> JANA_SMP_ADDR_SHIFT_HI) & JANA_SMP_ADDR_MASK_LO;

    hw->gdt[JANA_GDT_IDX_TSS_LO] = desc_lo;
    hw->gdt[JANA_GDT_IDX_TSS_HI] = desc_hi;
}

jana_status_t jana_smp_init_cores(uint32_t num_cores, uint64_t bsp_pml4_phys)
{
    uint32_t c = 0U;

    if ((num_cores == 0U) || (num_cores > JANA_MAX_CORES) || (bsp_pml4_phys == 0ULL)) {
        return JANA_ERR_INVALID_ARG;
    }

    for (c = 0U; c < JANA_MAX_CORES; c++) {
        jana_per_core_hw_t *hw = &g_per_core_hw[c];
        uintptr_t stack_top = (uintptr_t)&hw->kernel_stack[JANA_SMP_STACK_SIZE];
        uintptr_t df_top = (uintptr_t)&hw->df_stack[JANA_SMP_DF_STACK_SIZE];
        uint64_t rsp0_addr = (uint64_t)stack_top;
        uint64_t ist1_addr = (uint64_t)df_top;

        jana_smp_zero_tss(&hw->tss);
        hw->tss.rsp0_lo = (uint32_t)(rsp0_addr & JANA_SMP_ADDR_MASK_LO);
        hw->tss.rsp0_hi = (uint32_t)(rsp0_addr >> JANA_SMP_ADDR_SHIFT_HI);
        hw->tss.ist_words[0] = (uint32_t)(ist1_addr & JANA_SMP_ADDR_MASK_LO);
        hw->tss.ist_words[1] = (uint32_t)(ist1_addr >> JANA_SMP_ADDR_SHIFT_HI);
        jana_smp_build_gdt(hw);
        hw->pml4_root_phys = bsp_pml4_phys;
        hw->core_id = c;
        hw->apic_id = c;
        hw->online = (c < num_cores);
    }

    return JANA_OK;
}

jana_status_t jana_smp_load_core_tables(uint32_t core_id)
{
    jana_per_core_hw_t *hw = NULL;
    uintptr_t gdt_ptr = 0U;
    uint16_t gdt_limit = 0U;

    if (core_id >= JANA_MAX_CORES) {
        return JANA_ERR_INVALID_ARG;
    }

    hw = &g_per_core_hw[core_id];
    if (!hw->online || (hw->gdt[JANA_GDT_IDX_TSS_LO] == 0ULL)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    /* Rebuild writable TSS descriptor in case ltr previously set the Busy bit */
    jana_smp_build_gdt(hw);

    gdt_ptr = (uintptr_t)&hw->gdt[0];
    gdt_limit = (uint16_t)(sizeof(hw->gdt) - 1U);
    jana_cpu_load_gdt((uint64_t)gdt_ptr, gdt_limit);
    jana_cpu_load_tss((uint16_t)JANA_GDT_SEL_TSS);
    return JANA_OK;
}

const jana_per_core_hw_t *jana_smp_get_core_hw(uint32_t core_id)
{
    if (core_id >= JANA_MAX_CORES) {
        return NULL;
    }
    return &g_per_core_hw[core_id];
}

bool jana_smp_verify_alignment(uint32_t num_cores)
{
    uint32_t c = 0U;

    if ((num_cores == 0U) || (num_cores > JANA_MAX_CORES)) {
        return false;
    }

    for (c = 0U; c < num_cores; c++) {
        const jana_per_core_hw_t *hw = &g_per_core_hw[c];
        uintptr_t base_addr = (uintptr_t)hw;
        uintptr_t tss_addr = (uintptr_t)&hw->tss;
        uintptr_t stack_addr = (uintptr_t)&hw->kernel_stack[0];
        uintptr_t df_addr = (uintptr_t)&hw->df_stack[0];
        uintptr_t gdt_addr = (uintptr_t)&hw->gdt[0];

        if (((base_addr & (uintptr_t)JANA_SMP_CACHELINE_MASK) != 0U) ||
            ((tss_addr & (uintptr_t)JANA_SMP_CACHELINE_MASK) != 0U) ||
            ((stack_addr & (uintptr_t)JANA_SMP_CACHELINE_MASK) != 0U) ||
            ((df_addr & (uintptr_t)JANA_SMP_CACHELINE_MASK) != 0U) ||
            ((gdt_addr & (uintptr_t)JANA_SMP_CACHELINE_MASK) != 0U)) {
            return false;
        }
        if (!hw->online || (hw->core_id != c) || (hw->pml4_root_phys == 0ULL)) {
            return false;
        }
        if ((hw->tss.iomap_base != (uint16_t)sizeof(jana_tss64_t)) ||
            ((hw->tss.ist_words[0] | hw->tss.ist_words[1]) == 0U) ||
            (hw->gdt[JANA_GDT_IDX_TSS_LO] == 0ULL)) {
            return false;
        }
    }

    return true;
}

jana_status_t jana_lapic_build_init_icr(uint32_t apic_id,
                                        uint32_t *out_icr_hi,
                                        uint32_t *out_icr_lo)
{
    if ((out_icr_hi == NULL) || (out_icr_lo == NULL)) {
        return JANA_ERR_NULL_PTR;
    }
    if (apic_id > JANA_LAPIC_MAX_APIC_ID) {
        return JANA_ERR_INVALID_ARG;
    }

    *out_icr_hi = apic_id << JANA_LAPIC_DEST_SHIFT;
    *out_icr_lo = JANA_LAPIC_DELIV_INIT | JANA_LAPIC_LEVEL_ASSERT | JANA_LAPIC_TRIG_LEVEL;
    return JANA_OK;
}

jana_status_t jana_lapic_build_sipi_icr(uint32_t apic_id,
                                        uint8_t vector_page,
                                        uint32_t *out_icr_hi,
                                        uint32_t *out_icr_lo)
{
    if ((out_icr_hi == NULL) || (out_icr_lo == NULL)) {
        return JANA_ERR_NULL_PTR;
    }
    if (apic_id > JANA_LAPIC_MAX_APIC_ID) {
        return JANA_ERR_INVALID_ARG;
    }

    *out_icr_hi = apic_id << JANA_LAPIC_DEST_SHIFT;
    *out_icr_lo = JANA_LAPIC_DELIV_SIPI | JANA_LAPIC_LEVEL_ASSERT | (uint32_t)vector_page;
    return JANA_OK;
}

jana_status_t jana_lapic_build_ipi_icr(uint32_t apic_id,
                                       uint8_t vector,
                                       uint32_t *out_icr_hi,
                                       uint32_t *out_icr_lo)
{
    if ((out_icr_hi == NULL) || (out_icr_lo == NULL)) {
        return JANA_ERR_NULL_PTR;
    }
    if ((apic_id > JANA_LAPIC_MAX_APIC_ID) || (vector < (uint8_t)JANA_LAPIC_MIN_IPI_VEC)) {
        return JANA_ERR_INVALID_ARG;
    }

    *out_icr_hi = apic_id << JANA_LAPIC_DEST_SHIFT;
    *out_icr_lo = JANA_LAPIC_DELIV_FIXED | JANA_LAPIC_LEVEL_ASSERT | (uint32_t)vector;
    return JANA_OK;
}
