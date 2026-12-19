/**
 * @file smp.h
 * @brief Descritores estáticos SMP por núcleo (alinhados a 64B, GDT gravável, TSS64+IST1, PML4) e LAPIC MMIO/ICR.
 * @req HLR-MC-004, HLR-MC-005, HLR-SYS-003, HLR-SYS-004, HLR-SYS-006, HLR-SAFE-001, HLR-SAFE-005
 * @llr LLR-SMP-001, LLR-SMP-002, LLR-ARCH-003
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_ARCH_X86_64_SMP_H
#define JANA_ARCH_X86_64_SMP_H

#include "jana/mc_sched.h"
#include "jana/slot_loader.h"

#define JANA_SMP_STACK_SIZE      4096U
#define JANA_SMP_DF_STACK_SIZE   4096U
#define JANA_SMP_TSS_IST_WORDS   14U
#define JANA_SMP_GDT_ENTRIES     7U
#define JANA_SMP_CACHELINE_MASK  63ULL

#define JANA_GDT_SEL_KCODE       0x08U
#define JANA_GDT_SEL_KDATA       0x10U
#define JANA_GDT_SEL_UCODE       0x18U
#define JANA_GDT_SEL_UCODE_R3    0x1BU
#define JANA_GDT_SEL_UDATA       0x20U
#define JANA_GDT_SEL_UDATA_R3    0x23U
#define JANA_GDT_SEL_TSS         0x28U

#define JANA_LAPIC_BASE_PHYS     0xFEE00000ULL
#define JANA_LAPIC_REG_ID        0x020U
#define JANA_LAPIC_REG_VERSION   0x030U
#define JANA_LAPIC_REG_EOI       0x0B0U
#define JANA_LAPIC_REG_SVR       0x0F0U
#define JANA_LAPIC_SVR_ENABLE    0x000001FFU
#define JANA_LAPIC_REG_ICR_LO    0x300U
#define JANA_LAPIC_REG_ICR_HI    0x310U
#define JANA_LAPIC_DELIV_FIXED   0x00000000U
#define JANA_LAPIC_DELIV_INIT    0x00000500U
#define JANA_LAPIC_DELIV_SIPI    0x00000600U
#define JANA_LAPIC_LEVEL_ASSERT  0x00004000U
#define JANA_LAPIC_TRIG_LEVEL    0x00008000U
#define JANA_LAPIC_DEST_SHIFT    24U
#define JANA_LAPIC_MAX_APIC_ID   255U
#define JANA_LAPIC_MIN_IPI_VEC   0x20U

#define JANA_AP_TRAMPOLINE_PHYS  0x00008000ULL
#define JANA_AP_MAILBOX_PHYS     0x00008F00ULL
#define JANA_AP_SIPI_VECTOR      0x08U
#define JANA_IVSHMEM_VIRT_BASE   0xFE800000ULL
#define JANA_IVSHMEM_MAP_PAGES   16U
#define JANA_IVSHMEM_MIN_MAP_SZ  65536ULL
#define JANA_LIVE_SLOT_COUNT     4U
#define JANA_SLOT_STACK_OFFSET   0x6000ULL
#define JANA_SLOT_STACK_TOP_OFF  0x6FF0ULL

typedef struct {
    uint32_t reserved0;
    uint32_t rsp0_lo;
    uint32_t rsp0_hi;
    uint32_t rsp1_lo;
    uint32_t rsp1_hi;
    uint32_t rsp2_lo;
    uint32_t rsp2_hi;
    uint32_t reserved1;
    uint32_t reserved2;
    uint32_t ist_words[JANA_SMP_TSS_IST_WORDS];
    uint32_t reserved3;
    uint32_t reserved4;
    uint16_t reserved5;
    uint16_t iomap_base;
} jana_tss64_t;

typedef struct {
    JANA_CACHELINE_ALIGN uint8_t kernel_stack[JANA_SMP_STACK_SIZE];
    JANA_CACHELINE_ALIGN uint8_t df_stack[JANA_SMP_DF_STACK_SIZE];
    JANA_CACHELINE_ALIGN jana_tss64_t tss;
    JANA_CACHELINE_ALIGN uint64_t gdt[JANA_SMP_GDT_ENTRIES];
    uint64_t pml4_root_phys;
    uint32_t core_id;
    uint32_t apic_id;
    bool online;
} jana_per_core_hw_t;

jana_status_t jana_smp_init_cores(uint32_t num_cores, uint64_t bsp_pml4_phys);
jana_status_t jana_smp_load_core_tables(uint32_t core_id);
const jana_per_core_hw_t *jana_smp_get_core_hw(uint32_t core_id);
bool jana_smp_verify_alignment(uint32_t num_cores);

jana_status_t jana_lapic_build_init_icr(uint32_t apic_id,
                                        uint32_t *out_icr_hi,
                                        uint32_t *out_icr_lo);
jana_status_t jana_lapic_build_sipi_icr(uint32_t apic_id,
                                        uint8_t vector_page,
                                        uint32_t *out_icr_hi,
                                        uint32_t *out_icr_lo);
jana_status_t jana_lapic_build_ipi_icr(uint32_t apic_id,
                                       uint8_t vector,
                                       uint32_t *out_icr_hi,
                                       uint32_t *out_icr_lo);

jana_status_t jana_arch_map_lapic_mmio(bool nxe_enabled, uint32_t *out_lapic_ver);
jana_status_t jana_arch_map_user_selftest_pages(bool nxe_enabled,
                                                uint64_t *out_user_rip,
                                                uint64_t *out_user_rsp);
void jana_smp_ap_entry64(uint32_t core_id);
uint32_t jana_smp_boot_aps(uint32_t target_cores);
uint32_t jana_smp_get_online_count(void);
uint32_t jana_smp_get_ap_ticks(uint32_t core_id);
jana_status_t jana_smp_spsc_roundtrip(uint32_t tag,
                                      uint32_t payload,
                                      uint32_t *out_reply_tag,
                                      uint32_t *out_reply_payload);
jana_status_t jana_arch_map_ivshmem_bar2(uint64_t bar2_phys,
                                         uint64_t bar2_size,
                                         bool nxe_enabled,
                                         uint64_t *out_virt_base);
jana_status_t jana_arch_slot_load_elf(uint32_t slot_id,
                                      const uint8_t *raw_elf,
                                      size_t raw_len,
                                      const jana_elf64_image_t *img,
                                      bool nxe_enabled,
                                      uint64_t *out_pml4_phys,
                                      uint64_t *out_entry_rip,
                                      uint64_t *out_user_rsp);
jana_status_t jana_arch_slot_scrub(uint32_t slot_id);

#endif /* JANA_ARCH_X86_64_SMP_H */
