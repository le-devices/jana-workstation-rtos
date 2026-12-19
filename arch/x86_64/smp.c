/**
 * @file smp.c
 * @brief Inicialização estática SMP por núcleo, GDT gravável + TSS64 (IST1) e construtores ICR LAPIC x86_64.
 * @req HLR-MC-004, HLR-MC-005, HLR-SYS-003, HLR-SAFE-001, HLR-SAFE-005
 * @llr LLR-SMP-001, LLR-SMP-002
 * SPDX-License-Identifier: Apache-2.0
 */
#include "smp.h"
#include "cpu.h"
#include "idt.h"
#include "io.h"
#include "jana/spsc_ring.h"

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
#define JANA_PT_ENTRIES        512U
#define JANA_USER_PAGE_SIZE    4096U
#define JANA_USER_PDPT_IDX     1U
#define JANA_LAPIC_PD_IDX      503U
#define JANA_LAPIC_PTE_FLAGS   0x000000000000009BULL
#define JANA_PTE_BIT_NX        0x8000000000000000ULL
#define JANA_PTE_USER_RX       0x0000000000000005ULL
#define JANA_PTE_USER_RW       0x0000000000000007ULL
#define JANA_PAGE_ADDR_MASK    0x000FFFFFFFFFF000ULL
#define JANA_USER_CODE_VADDR   0x40000000ULL
#define JANA_USER_STACK_TOP    0x40001FF0ULL
#define JANA_USER_STUB_BYTES   25U

#define JANA_IVSHMEM_PD_IDX    500U
#define JANA_IVSHMEM_PAGE_RW   0x0000000000000003ULL
#define JANA_AP_DELAY_SPINS    120000U
#define JANA_AP_POLL_SPINS     2000000U
#define JANA_AP_SIPI_RETRY_AT  1000000U
#define JANA_AP_MAX_TRAMP_SZ   3840U
#define JANA_AP_MBOX_CR3_OFF   0ULL
#define JANA_AP_MBOX_RSP_OFF   8ULL
#define JANA_AP_MBOX_CID_OFF   16ULL
#define JANA_AP_MBOX_ENT_OFF   24ULL
#define JANA_SPSC_POLL_SPINS   500000U
#define JANA_SLOT_PT_MASK      0x001FFFFFULL
#define JANA_SLOT_PD_SHIFT     21U
#define JANA_SLOT_PT_SHIFT     12U
#define JANA_SLOT_CODE_OFF     0x1000ULL
#define JANA_SLOT_DATA_OFF     0x4000ULL
#define JANA_SLOT_CODE_PAGES   2U
#define JANA_SLOT_DATA_PAGES   2U
#define JANA_ELF64_OFF_PHOFF   32U
#define JANA_ELF64_OFF_PHENTSZ 54U
#define JANA_ELF64_OFF_PHNUM   56U
#define JANA_ELF64_PH_OFF_OFF  8U
#define JANA_ELF64_PH_OFF_VA   16U
#define JANA_ELF64_PH_OFF_FSZ  32U
#define JANA_ELF64_PH_OFF_MSZ  40U
#define JANA_ELF64_SHIFT_BYTE  8U
#define JANA_ELF64_MASK_BYTE   0xFFULL
#define JANA_ELF64_U64_BYTES   8U
#define JANA_AP_SPSC_XOR_MASK  0xA5A5A5A5U
#define JANA_SLOT_PT_CODE0_OFF 1U
#define JANA_SLOT_PT_CODE1_OFF 2U
#define JANA_SLOT_PT_DATA0_OFF 4U
#define JANA_SLOT_PT_DATA1_OFF 5U
#define JANA_SLOT_PT_STACK_OFF 6U
#define JANA_PDPT_MMIO_IDX     3U

#if !defined(__FRAMAC__) && !defined(CBMC) && !defined(__CPPCHECK__)
#define JANA_PAGE_ALIGN _Alignas(4096)
#else
#define JANA_PAGE_ALIGN
#endif

extern uint64_t boot_pml4[JANA_PT_ENTRIES];
extern uint64_t boot_pdpt[JANA_PT_ENTRIES];
extern uint64_t boot_pd[JANA_PT_ENTRIES];
extern uint64_t boot_pd_mmio[JANA_PT_ENTRIES];
extern const uint8_t jana_ap_trampoline_start[JANA_AP_MAX_TRAMP_SZ];
extern const uint8_t jana_ap_trampoline_end[1];

typedef struct {
    JANA_PAGE_ALIGN uint64_t pml4[JANA_PT_ENTRIES];
    JANA_PAGE_ALIGN uint64_t pdpt[JANA_PT_ENTRIES];
    JANA_PAGE_ALIGN uint64_t pd[JANA_PT_ENTRIES];
    JANA_PAGE_ALIGN uint64_t pt[JANA_PT_ENTRIES];
    JANA_PAGE_ALIGN uint8_t code_pages[JANA_SLOT_CODE_PAGES][JANA_USER_PAGE_SIZE];
    JANA_PAGE_ALIGN uint8_t data_pages[JANA_SLOT_DATA_PAGES][JANA_USER_PAGE_SIZE];
    JANA_PAGE_ALIGN uint8_t stack_page[JANA_USER_PAGE_SIZE];
} jana_slot_hw_mem_t;

static JANA_CACHELINE_ALIGN jana_per_core_hw_t g_per_core_hw[JANA_MAX_CORES];
static jana_slot_hw_mem_t g_slot_hw[JANA_LIVE_SLOT_COUNT];
static jana_spsc_ring_t g_live_spsc_bsp_to_ap;
static jana_spsc_ring_t g_live_spsc_ap_to_bsp;
static volatile uint32_t g_ap_online_flags[JANA_MAX_CORES];
static volatile uint32_t g_ap_exec_ticks[JANA_MAX_CORES];
static uint32_t g_smp_online_count = 1U;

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

jana_status_t jana_arch_map_lapic_mmio(bool nxe_enabled, uint32_t *out_lapic_ver)
{
    uint64_t pde = JANA_LAPIC_BASE_PHYS | JANA_LAPIC_PTE_FLAGS;
    uint64_t cr3 = 0ULL;

    if (out_lapic_ver == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (nxe_enabled) {
        pde |= JANA_PTE_BIT_NX;
    }
    boot_pd_mmio[JANA_LAPIC_PD_IDX] = pde;

    cr3 = jana_cpu_read_cr3();
    jana_cpu_write_cr3(cr3);

    if (boot_pd_mmio[JANA_LAPIC_PD_IDX] != pde) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    *out_lapic_ver = jana_mmio_read32(JANA_LAPIC_BASE_PHYS + (uint64_t)JANA_LAPIC_REG_VERSION);
    return JANA_OK;
}

jana_status_t jana_arch_map_user_selftest_pages(bool nxe_enabled,
                                                uint64_t *out_user_rip,
                                                uint64_t *out_user_rsp)
{
    static JANA_PAGE_ALIGN uint64_t g_user_pd[JANA_PT_ENTRIES];
    static JANA_PAGE_ALIGN uint64_t g_user_pt[JANA_PT_ENTRIES];
    static JANA_PAGE_ALIGN uint8_t g_user_code_page[JANA_USER_PAGE_SIZE];
    static JANA_PAGE_ALIGN uint8_t g_user_stack_page[JANA_USER_PAGE_SIZE];
    static const uint8_t r3_stub[JANA_USER_STUB_BYTES] = {
        0xB8U, 0x01U, 0x00U, 0x00U, 0x00U, /* movl $1, %eax */
        0xBFU, 0x41U, 0x4EU, 0x41U, 0x4AU, /* movl $0x4A414E41, %edi */
        0x57U,                             /* pushq %rdi */
        0x5FU,                             /* popq %rdi */
        0xCDU, 0x80U,                      /* int $0x80 (PING) */
        0x89U, 0xC7U,                      /* movl %eax, %edi */
        0xB8U, 0x02U, 0x00U, 0x00U, 0x00U, /* movl $2, %eax */
        0xCDU, 0x80U,                      /* int $0x80 (DONE) */
        0xEBU, 0xFEU                       /* jmp . */
    };
    uint32_t i = 0U;
    uintptr_t pd_addr = (uintptr_t)&g_user_pd[0];
    uintptr_t pt_addr = (uintptr_t)&g_user_pt[0];
    uintptr_t code_addr = (uintptr_t)&g_user_code_page[0];
    uintptr_t stack_addr = (uintptr_t)&g_user_stack_page[0];
    uint64_t cr3 = 0ULL;

    if ((out_user_rip == NULL) || (out_user_rsp == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    for (i = 0U; i < JANA_PT_ENTRIES; i++) {
        g_user_pd[i] = 0ULL;
        g_user_pt[i] = 0ULL;
    }
    for (i = 0U; i < JANA_USER_PAGE_SIZE; i++) {
        g_user_code_page[i] = 0U;
        g_user_stack_page[i] = 0U;
    }
    for (i = 0U; i < JANA_USER_STUB_BYTES; i++) {
        g_user_code_page[i] = r3_stub[i];
    }

    g_user_pt[0] = ((uint64_t)code_addr & JANA_PAGE_ADDR_MASK) | JANA_PTE_USER_RX;
    g_user_pt[1] = ((uint64_t)stack_addr & JANA_PAGE_ADDR_MASK) | JANA_PTE_USER_RW;
    if (nxe_enabled) {
        g_user_pt[1] |= JANA_PTE_BIT_NX;
    }
    g_user_pd[0] = ((uint64_t)pt_addr & JANA_PAGE_ADDR_MASK) | JANA_PTE_USER_RW;
    boot_pdpt[JANA_USER_PDPT_IDX] = ((uint64_t)pd_addr & JANA_PAGE_ADDR_MASK) | JANA_PTE_USER_RW;

    cr3 = jana_cpu_read_cr3();
    jana_cpu_write_cr3(cr3);

    *out_user_rip = JANA_USER_CODE_VADDR;
    *out_user_rsp = JANA_USER_STACK_TOP;
    return JANA_OK;
}

static uint16_t jana_elf_rd16(const uint8_t *buf, size_t off)
{
    uint16_t lo = (uint16_t)buf[off];
    uint16_t hi = (uint16_t)buf[off + 1U];
    return (uint16_t)(lo | (uint16_t)(hi << JANA_ELF64_SHIFT_BYTE));
}

static uint64_t jana_elf_rd64(const uint8_t *buf, size_t off)
{
    uint64_t val = 0ULL;
    size_t i = 0U;

    for (i = 0U; i < JANA_ELF64_U64_BYTES; i++) {
        uint64_t b = (uint64_t)buf[off + i] & JANA_ELF64_MASK_BYTE;
        val |= (b << (i * JANA_ELF64_SHIFT_BYTE));
    }
    return val;
}

static void jana_ap_delay(uint32_t spins)
{
    uint32_t i = 0U;

    for (i = 0U; i < spins; i++) {
        jana_cpu_pause();
    }
}

void jana_smp_ap_entry64(uint32_t core_id)
{
    if ((core_id == 0U) || (core_id >= JANA_MAX_CORES)) {
        for (;;) {
            jana_cpu_halt_once();
        }
    } else {
        jana_ipc_msg_t in_msg = { 0 };
        jana_ipc_msg_t out_msg = { 0 };

        jana_arch_enable_protections(NULL);
        (void)jana_smp_load_core_tables(core_id);
        jana_idt_load_current();
        jana_mmio_write32(JANA_LAPIC_BASE_PHYS + (uint64_t)JANA_LAPIC_REG_SVR,
                          JANA_LAPIC_SVR_ENABLE);

#if !defined(__FRAMAC__) && !defined(CBMC) && !defined(__CPPCHECK__)
        __atomic_store_n(&g_ap_online_flags[core_id], 1U, __ATOMIC_RELEASE);
#else
        g_ap_online_flags[core_id] = 1U;
#endif

        for (;;) {
            if (jana_spsc_dequeue(&g_live_spsc_bsp_to_ap, &in_msg) == JANA_OK) {
#if !defined(__FRAMAC__) && !defined(CBMC) && !defined(__CPPCHECK__)
                (void)__atomic_fetch_add(&g_ap_exec_ticks[core_id], 1U, __ATOMIC_RELAXED);
#else
                g_ap_exec_ticks[core_id] += 1U;
#endif
                out_msg.src_core = core_id;
                out_msg.dst_core = 0U;
                out_msg.src_partition = in_msg.dst_partition;
                out_msg.dst_partition = in_msg.src_partition;
                out_msg.tag = (in_msg.tag < UINT32_MAX) ? (in_msg.tag + 1U) : in_msg.tag;
                out_msg.payload = in_msg.payload ^ JANA_AP_SPSC_XOR_MASK;
                (void)jana_spsc_enqueue(&g_live_spsc_ap_to_bsp, &out_msg);
            }
            jana_cpu_pause();
        }
    }
}

uint32_t jana_smp_boot_aps(uint32_t target_cores)
{
    uint32_t limit = target_cores;
    uint32_t online = 1U;
    uint32_t c = 0U;
    uintptr_t t_start = (uintptr_t)&jana_ap_trampoline_start[0];
    uintptr_t t_end = (uintptr_t)&jana_ap_trampoline_end[0];
    size_t t_len = (t_end >= t_start) ? (size_t)(t_end - t_start) : 0U;
    uintptr_t pml4_addr = (uintptr_t)&boot_pml4[0];
    uintptr_t entry_addr = (uintptr_t)&jana_smp_ap_entry64;
    size_t idx = 0U;

    if (limit > JANA_MAX_CORES) {
        limit = JANA_MAX_CORES;
    }

    jana_mmio_write32(JANA_LAPIC_BASE_PHYS + (uint64_t)JANA_LAPIC_REG_SVR,
                      JANA_LAPIC_SVR_ENABLE);
    (void)jana_spsc_init(&g_live_spsc_bsp_to_ap, 0U, 1U);
    (void)jana_spsc_init(&g_live_spsc_ap_to_bsp, 1U, 0U);
    g_ap_online_flags[0] = 1U;
    g_ap_exec_ticks[0] = 0U;

    for (c = 1U; c < JANA_MAX_CORES; c++) {
        g_ap_online_flags[c] = 0U;
        g_ap_exec_ticks[c] = 0U;
    }

    if ((t_len == 0U) || (t_len > JANA_AP_MAX_TRAMP_SZ) || (limit <= 1U)) {
        g_smp_online_count = 1U;
        return 1U;
    }

    for (idx = 0U; idx < t_len; idx++) {
        jana_mmio_write8(JANA_AP_TRAMPOLINE_PHYS + (uint64_t)idx,
                         jana_ap_trampoline_start[idx]);
    }

    for (c = 1U; c < limit; c++) {
        uint32_t icr_hi = 0U;
        uint32_t icr_lo = 0U;
        uint32_t ap_ready = 0U;
        uintptr_t stack_top = (uintptr_t)&g_per_core_hw[c].kernel_stack[JANA_SMP_STACK_SIZE];

        jana_mmio_write64(JANA_AP_MAILBOX_PHYS + JANA_AP_MBOX_CR3_OFF, (uint64_t)pml4_addr);
        jana_mmio_write64(JANA_AP_MAILBOX_PHYS + JANA_AP_MBOX_RSP_OFF, (uint64_t)stack_top);
        jana_mmio_write64(JANA_AP_MAILBOX_PHYS + JANA_AP_MBOX_CID_OFF, (uint64_t)c);
        jana_mmio_write64(JANA_AP_MAILBOX_PHYS + JANA_AP_MBOX_ENT_OFF, (uint64_t)entry_addr);

        if (jana_lapic_build_init_icr(c, &icr_hi, &icr_lo) == JANA_OK) {
            jana_mmio_write32(JANA_LAPIC_BASE_PHYS + (uint64_t)JANA_LAPIC_REG_ICR_HI, icr_hi);
            jana_mmio_write32(JANA_LAPIC_BASE_PHYS + (uint64_t)JANA_LAPIC_REG_ICR_LO, icr_lo);
            jana_ap_delay(JANA_AP_DELAY_SPINS);
            /* INIT de-assert */
            jana_mmio_write32(JANA_LAPIC_BASE_PHYS + (uint64_t)JANA_LAPIC_REG_ICR_HI, icr_hi);
            jana_mmio_write32(JANA_LAPIC_BASE_PHYS + (uint64_t)JANA_LAPIC_REG_ICR_LO,
                              JANA_LAPIC_DELIV_INIT | JANA_LAPIC_TRIG_LEVEL);
            jana_ap_delay(JANA_AP_DELAY_SPINS);
        }

        if (jana_lapic_build_sipi_icr(c, (uint8_t)JANA_AP_SIPI_VECTOR, &icr_hi, &icr_lo) == JANA_OK) {
            uint32_t poll = 0U;
            jana_mmio_write32(JANA_LAPIC_BASE_PHYS + (uint64_t)JANA_LAPIC_REG_ICR_HI, icr_hi);
            jana_mmio_write32(JANA_LAPIC_BASE_PHYS + (uint64_t)JANA_LAPIC_REG_ICR_LO, icr_lo);

            for (poll = 0U; poll < JANA_AP_POLL_SPINS; poll++) {
#if !defined(__FRAMAC__) && !defined(CBMC) && !defined(__CPPCHECK__)
                ap_ready = __atomic_load_n(&g_ap_online_flags[c], __ATOMIC_ACQUIRE);
#else
                ap_ready = g_ap_online_flags[c];
#endif
                if (ap_ready != 0U) {
                    break;
                }
                if (poll == JANA_AP_SIPI_RETRY_AT) {
                    jana_mmio_write32(JANA_LAPIC_BASE_PHYS + (uint64_t)JANA_LAPIC_REG_ICR_HI, icr_hi);
                    jana_mmio_write32(JANA_LAPIC_BASE_PHYS + (uint64_t)JANA_LAPIC_REG_ICR_LO, icr_lo);
                }
                jana_cpu_pause();
            }
        }

        if (ap_ready != 0U) {
            online += 1U;
        }
    }

    g_smp_online_count = online;
    return online;
}

uint32_t jana_smp_get_online_count(void)
{
    return g_smp_online_count;
}

uint32_t jana_smp_get_ap_ticks(uint32_t core_id)
{
    if (core_id >= JANA_MAX_CORES) {
        return 0U;
    }
#if !defined(__FRAMAC__) && !defined(CBMC) && !defined(__CPPCHECK__)
    return __atomic_load_n(&g_ap_exec_ticks[core_id], __ATOMIC_RELAXED);
#else
    return g_ap_exec_ticks[core_id];
#endif
}

jana_status_t jana_smp_spsc_roundtrip(uint32_t tag,
                                      uint32_t payload,
                                      uint32_t *out_reply_tag,
                                      uint32_t *out_reply_payload)
{
    jana_ipc_msg_t req = { 0 };
    jana_ipc_msg_t rep = { 0 };
    uint32_t spin = 0U;
    jana_status_t st = JANA_OK;

    if ((out_reply_tag == NULL) || (out_reply_payload == NULL)) {
        return JANA_ERR_NULL_PTR;
    }
    if (g_smp_online_count < 2U) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    req.src_core = 0U;
    req.dst_core = 1U;
    req.src_partition = 0U;
    req.dst_partition = 1U;
    req.tag = tag;
    req.payload = payload;

    st = jana_spsc_enqueue(&g_live_spsc_bsp_to_ap, &req);
    if (st != JANA_OK) {
        return st;
    }

    for (spin = 0U; spin < JANA_SPSC_POLL_SPINS; spin++) {
        if (jana_spsc_dequeue(&g_live_spsc_ap_to_bsp, &rep) == JANA_OK) {
            *out_reply_tag = rep.tag;
            *out_reply_payload = rep.payload;
            return JANA_OK;
        }
        jana_cpu_pause();
    }

    return JANA_ERR_TIMEOUT;
}

jana_status_t jana_arch_map_ivshmem_bar2(uint64_t bar2_phys,
                                         uint64_t bar2_size,
                                         bool nxe_enabled,
                                         uint64_t *out_virt_base)
{
    static JANA_PAGE_ALIGN uint64_t g_ivshmem_pt[JANA_PT_ENTRIES];
    uint32_t i = 0U;
    uintptr_t pt_addr = (uintptr_t)&g_ivshmem_pt[0];
    uint64_t cr3 = 0ULL;

    if (out_virt_base == NULL) {
        return JANA_ERR_NULL_PTR;
    }
    if ((bar2_phys == 0ULL) ||
        ((bar2_phys & ((uint64_t)JANA_USER_PAGE_SIZE - 1ULL)) != 0ULL) ||
        (bar2_size < JANA_IVSHMEM_MIN_MAP_SZ)) {
        return JANA_ERR_INVALID_ARG;
    }

    for (i = 0U; i < JANA_PT_ENTRIES; i++) {
        g_ivshmem_pt[i] = 0ULL;
    }
    for (i = 0U; i < JANA_IVSHMEM_MAP_PAGES; i++) {
        uint64_t pte = ((bar2_phys + ((uint64_t)i * (uint64_t)JANA_USER_PAGE_SIZE)) &
                        JANA_PAGE_ADDR_MASK) |
                       JANA_IVSHMEM_PAGE_RW;
        if (nxe_enabled) {
            pte |= JANA_PTE_BIT_NX;
        }
        g_ivshmem_pt[i] = pte;
    }

    boot_pd_mmio[JANA_IVSHMEM_PD_IDX] =
        ((uint64_t)pt_addr & JANA_PAGE_ADDR_MASK) | JANA_IVSHMEM_PAGE_RW;

    cr3 = jana_cpu_read_cr3();
    jana_cpu_write_cr3(cr3);

    *out_virt_base = JANA_IVSHMEM_VIRT_BASE;
    return JANA_OK;
}

static void jana_slot_zero_hw(jana_slot_hw_mem_t *mem)
{
    uint32_t i = 0U;
    uint32_t p = 0U;

    for (i = 0U; i < JANA_PT_ENTRIES; i++) {
        mem->pml4[i] = 0ULL;
        mem->pdpt[i] = 0ULL;
        mem->pd[i] = 0ULL;
        mem->pt[i] = 0ULL;
    }
    for (p = 0U; p < JANA_SLOT_CODE_PAGES; p++) {
        for (i = 0U; i < JANA_USER_PAGE_SIZE; i++) {
            mem->code_pages[p][i] = 0U;
        }
    }
    for (p = 0U; p < JANA_SLOT_DATA_PAGES; p++) {
        for (i = 0U; i < JANA_USER_PAGE_SIZE; i++) {
            mem->data_pages[p][i] = 0U;
        }
    }
    for (i = 0U; i < JANA_USER_PAGE_SIZE; i++) {
        mem->stack_page[i] = 0U;
    }
}

static void jana_slot_copy_segment_bytes(uint8_t *dst_base,
                                         size_t dst_cap,
                                         const uint8_t *raw_elf,
                                         size_t raw_len,
                                         uint64_t p_offset,
                                         uint64_t p_filesz)
{
    size_t b = 0U;

    for (b = 0U; b < (size_t)p_filesz; b++) {
        if ((b < dst_cap) && (((size_t)p_offset + b) < raw_len)) {
            dst_base[b] = raw_elf[(size_t)p_offset + b];
        }
    }
}

jana_status_t jana_arch_slot_load_elf(uint32_t slot_id,
                                      const uint8_t *raw_elf,
                                      size_t raw_len,
                                      const jana_elf64_image_t *img,
                                      bool nxe_enabled,
                                      uint64_t *out_pml4_phys,
                                      uint64_t *out_entry_rip,
                                      uint64_t *out_user_rsp)
{
    jana_slot_hw_mem_t *mem = NULL;
    uint64_t slot_base = 0ULL;
    uint32_t pd_idx = 0U;
    uint32_t pt_base_idx = 0U;
    uint64_t e_phoff = 0ULL;
    uint16_t e_phentsize = 0U;
    uint16_t e_phnum = 0U;
    uint16_t s = 0U;
    uint32_t i = 0U;

    if ((raw_elf == NULL) || (img == NULL) ||
        (out_pml4_phys == NULL) || (out_entry_rip == NULL) || (out_user_rsp == NULL)) {
        return JANA_ERR_NULL_PTR;
    }
    if ((slot_id >= JANA_LIVE_SLOT_COUNT) || (raw_len < (size_t)JANA_ELF_EHDR_SIZE)) {
        return JANA_ERR_INVALID_ARG;
    }

    mem = &g_slot_hw[slot_id];
    jana_slot_zero_hw(mem);

    slot_base = JANA_SLOT_PHYS_START + ((uint64_t)slot_id * JANA_SLOT_PHYS_WINDOW);
    pd_idx = (uint32_t)(slot_base >> JANA_SLOT_PD_SHIFT);
    pt_base_idx = (uint32_t)((slot_base & JANA_SLOT_PT_MASK) >> JANA_SLOT_PT_SHIFT);

    e_phoff = jana_elf_rd64(raw_elf, JANA_ELF64_OFF_PHOFF);
    e_phentsize = jana_elf_rd16(raw_elf, JANA_ELF64_OFF_PHENTSZ);
    e_phnum = jana_elf_rd16(raw_elf, JANA_ELF64_OFF_PHNUM);
    if ((e_phentsize < (uint16_t)JANA_ELF_PHDR_SIZE) ||
        (e_phnum == 0U) ||
        (e_phnum > (uint16_t)JANA_SLOT_MAX_PHDRS)) {
        return JANA_ERR_INVALID_ARG;
    }

    for (s = 0U; s < e_phnum; s++) {
        size_t ph_off = (size_t)e_phoff + ((size_t)s * (size_t)e_phentsize);
        uint64_t p_offset = 0ULL;
        uint64_t p_vaddr = 0ULL;
        uint64_t p_filesz = 0ULL;
        uint64_t p_memsz = 0ULL;
        uint32_t p_flags = img->phdrs[s].flags;

        if ((ph_off + (size_t)JANA_ELF_PHDR_SIZE) > raw_len) {
            jana_slot_zero_hw(mem);
            return JANA_ERR_INVALID_ARG;
        }
        p_offset = jana_elf_rd64(raw_elf, ph_off + JANA_ELF64_PH_OFF_OFF);
        p_vaddr = jana_elf_rd64(raw_elf, ph_off + JANA_ELF64_PH_OFF_VA);
        p_filesz = jana_elf_rd64(raw_elf, ph_off + JANA_ELF64_PH_OFF_FSZ);
        p_memsz = jana_elf_rd64(raw_elf, ph_off + JANA_ELF64_PH_OFF_MSZ);

        if ((p_vaddr < slot_base) || (p_filesz > p_memsz) ||
            (p_offset > (uint64_t)raw_len) || (p_filesz > ((uint64_t)raw_len - p_offset))) {
            jana_slot_zero_hw(mem);
            return JANA_ERR_INVALID_ARG;
        }

        if (((p_flags & JANA_ELF_PF_X) != 0U) && ((p_flags & JANA_ELF_PF_W) == 0U)) {
            uint64_t rel = p_vaddr - slot_base;
            size_t cap = (size_t)JANA_SLOT_CODE_PAGES * (size_t)JANA_USER_PAGE_SIZE;
            if ((rel != JANA_SLOT_CODE_OFF) || (p_memsz > (uint64_t)cap)) {
                jana_slot_zero_hw(mem);
                return JANA_ERR_INVALID_ARG;
            }
            jana_slot_copy_segment_bytes(&mem->code_pages[0][0], cap,
                                         raw_elf, raw_len, p_offset, p_filesz);
            mem->pt[pt_base_idx + JANA_SLOT_PT_CODE0_OFF] =
                ((uint64_t)(uintptr_t)&mem->code_pages[0][0] & JANA_PAGE_ADDR_MASK) |
                JANA_PTE_USER_RX;
            if (p_memsz > (uint64_t)JANA_USER_PAGE_SIZE) {
                mem->pt[pt_base_idx + JANA_SLOT_PT_CODE1_OFF] =
                    ((uint64_t)(uintptr_t)&mem->code_pages[1][0] & JANA_PAGE_ADDR_MASK) |
                    JANA_PTE_USER_RX;
            }
        } else if (((p_flags & JANA_ELF_PF_W) != 0U) && ((p_flags & JANA_ELF_PF_X) == 0U)) {
            uint64_t rel = p_vaddr - slot_base;
            size_t cap = (size_t)JANA_SLOT_DATA_PAGES * (size_t)JANA_USER_PAGE_SIZE;
            uint64_t flags = JANA_PTE_USER_RW | (nxe_enabled ? JANA_PTE_BIT_NX : 0ULL);
            if ((rel != JANA_SLOT_DATA_OFF) || (p_memsz > (uint64_t)cap)) {
                jana_slot_zero_hw(mem);
                return JANA_ERR_INVALID_ARG;
            }
            jana_slot_copy_segment_bytes(&mem->data_pages[0][0], cap,
                                         raw_elf, raw_len, p_offset, p_filesz);
            mem->pt[pt_base_idx + JANA_SLOT_PT_DATA0_OFF] =
                ((uint64_t)(uintptr_t)&mem->data_pages[0][0] & JANA_PAGE_ADDR_MASK) | flags;
            if (p_memsz > (uint64_t)JANA_USER_PAGE_SIZE) {
                mem->pt[pt_base_idx + JANA_SLOT_PT_DATA1_OFF] =
                    ((uint64_t)(uintptr_t)&mem->data_pages[1][0] & JANA_PAGE_ADDR_MASK) | flags;
            }
        } else {
            jana_slot_zero_hw(mem);
            return JANA_ERR_INVALID_ARG;
        }
    }

    /* Stack page mapped RW+NX at slot_base + 0x6000 (isolated with guard pages) */
    mem->pt[pt_base_idx + JANA_SLOT_PT_STACK_OFF] =
        ((uint64_t)(uintptr_t)&mem->stack_page[0] & JANA_PAGE_ADDR_MASK) |
        JANA_PTE_USER_RW | (nxe_enabled ? JANA_PTE_BIT_NX : 0ULL);

    /* Copy supervisor-only 1 GiB identity map + MMIO PDPT[3]; replace ONLY slot PD entry */
    for (i = 0U; i < JANA_PT_ENTRIES; i++) {
        mem->pd[i] = boot_pd[i];
    }
    mem->pd[pd_idx] = ((uint64_t)(uintptr_t)&mem->pt[0] & JANA_PAGE_ADDR_MASK) | JANA_PTE_USER_RW;
    mem->pdpt[0] = ((uint64_t)(uintptr_t)&mem->pd[0] & JANA_PAGE_ADDR_MASK) | JANA_PTE_USER_RW;
    mem->pdpt[JANA_PDPT_MMIO_IDX] = boot_pdpt[JANA_PDPT_MMIO_IDX];
    mem->pml4[0] = ((uint64_t)(uintptr_t)&mem->pdpt[0] & JANA_PAGE_ADDR_MASK) | JANA_PTE_USER_RW;

    *out_pml4_phys = (uint64_t)(uintptr_t)&mem->pml4[0];
    *out_entry_rip = img->entry_vaddr;
    *out_user_rsp = slot_base + JANA_SLOT_STACK_TOP_OFF;
    return JANA_OK;
}

jana_status_t jana_arch_slot_scrub(uint32_t slot_id)
{
    if (slot_id >= JANA_LIVE_SLOT_COUNT) {
        return JANA_ERR_INVALID_ARG;
    }

    jana_arch_scrub_and_flush_tlb((uint64_t)(uintptr_t)&boot_pml4[0], false);
    jana_slot_zero_hw(&g_slot_hw[slot_id]);
    jana_arch_scrub_and_flush_tlb((uint64_t)(uintptr_t)&boot_pml4[0], false);
    return JANA_OK;
}
