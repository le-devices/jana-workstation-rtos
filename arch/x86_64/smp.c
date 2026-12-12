/**
 * @file smp.c
 * @brief Inicialização estática SMP por núcleo e construtores ICR LAPIC x86_64.
 * @req HLR-MC-004, HLR-MC-005, HLR-SYS-003, HLR-SAFE-001
 * @llr LLR-SMP-001, LLR-SMP-002
 * SPDX-License-Identifier: Apache-2.0
 */
#include "smp.h"

#define JANA_SMP_ADDR_SHIFT_HI 32U
#define JANA_SMP_ADDR_MASK_LO  0xFFFFFFFFULL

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

jana_status_t jana_smp_init_cores(uint32_t num_cores, uint64_t bsp_pml4_phys)
{
    uint32_t c = 0U;

    if ((num_cores == 0U) || (num_cores > JANA_MAX_CORES) || (bsp_pml4_phys == 0ULL)) {
        return JANA_ERR_INVALID_ARG;
    }

    for (c = 0U; c < JANA_MAX_CORES; c++) {
        jana_per_core_hw_t *hw = &g_per_core_hw[c];
        uintptr_t stack_top = (uintptr_t)&hw->kernel_stack[JANA_SMP_STACK_SIZE];
        uint64_t rsp0_addr = (uint64_t)stack_top;

        jana_smp_zero_tss(&hw->tss);
        hw->tss.rsp0_lo = (uint32_t)(rsp0_addr & JANA_SMP_ADDR_MASK_LO);
        hw->tss.rsp0_hi = (uint32_t)(rsp0_addr >> JANA_SMP_ADDR_SHIFT_HI);
        hw->pml4_root_phys = bsp_pml4_phys;
        hw->core_id = c;
        hw->apic_id = c;
        hw->online = (c < num_cores);
    }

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

        if (((base_addr & (uintptr_t)JANA_SMP_CACHELINE_MASK) != 0U) ||
            ((tss_addr & (uintptr_t)JANA_SMP_CACHELINE_MASK) != 0U) ||
            ((stack_addr & (uintptr_t)JANA_SMP_CACHELINE_MASK) != 0U)) {
            return false;
        }
        if (!hw->online || (hw->core_id != c) || (hw->pml4_root_phys == 0ULL)) {
            return false;
        }
        if (hw->tss.iomap_base != (uint16_t)sizeof(jana_tss64_t)) {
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
