/**
 * @file ivshmem.c
 * @brief Implementação do driver PCI mínimo IVSHMEM hv-land (probe estático + validação BAR0/BAR1/BAR2).
 * @req HLR-IPC-002, HLR-SYS-003, HLR-SYS-004, HLR-SAFE-001
 * @llr LLR-IVSHMEM-001, LLR-IVSHMEM-002
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana/ivshmem.h"
#include "io.h"

#define JANA_PCI_BUS_SHIFT        16U
#define JANA_PCI_SLOT_SHIFT       11U
#define JANA_PCI_FUNC_SHIFT       8U
#define JANA_PCI_REG_MASK         0xFCU
#define JANA_PCI_DEV_SHIFT        16U
#define JANA_PCI_MASK_16          0xFFFFU
#define JANA_PCI_BAR_HI_SHIFT     32U
#define JANA_PCI_BAR_HI_OFFSET    4U
#define JANA_PCI_BAR_STEP_64      8U
#define JANA_PCI_CMD_IO_SPACE     0x0001U
#define JANA_PCI_REG_BAR4         0x20U
#define JANA_PCI_BAR_SIZE_MASK64  0xFFFFFFFFFFFFFFF0ULL
#define JANA_PCI_BAR32_MASK_HI    0xFFFFFFFF00000000ULL

static uint32_t jana_pci_cfg_addr(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset)
{
    return JANA_PCI_ENABLE_BIT |
           ((uint32_t)bus << JANA_PCI_BUS_SHIFT) |
           ((uint32_t)slot << JANA_PCI_SLOT_SHIFT) |
           ((uint32_t)func << JANA_PCI_FUNC_SHIFT) |
           ((uint32_t)offset & JANA_PCI_REG_MASK);
}

static uint32_t jana_pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset)
{
    jana_outl(JANA_PCI_CONFIG_ADDR_PORT, jana_pci_cfg_addr(bus, slot, func, offset));
    return jana_inl(JANA_PCI_CONFIG_DATA_PORT);
}

static void jana_pci_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t val)
{
    jana_outl(JANA_PCI_CONFIG_ADDR_PORT, jana_pci_cfg_addr(bus, slot, func, offset));
    jana_outl(JANA_PCI_CONFIG_DATA_PORT, val);
}

static bool jana_ivshmem_ranges_disjoint(uint64_t base_a,
                                         uint64_t size_a,
                                         uint64_t base_b,
                                         uint64_t size_b)
{
    if ((size_a == 0ULL) || (size_b == 0ULL)) {
        return false;
    }
    if ((base_a > (UINT64_MAX - size_a)) || (base_b > (UINT64_MAX - size_b))) {
        return false;
    }
    return ((base_a + size_a) <= base_b) || ((base_b + size_b) <= base_a);
}

static void jana_ivshmem_zero_device(jana_ivshmem_device_t *dev)
{
    dev->bars.bar0_phys = 0ULL;
    dev->bars.bar0_size = 0ULL;
    dev->bars.bar1_phys = 0ULL;
    dev->bars.bar1_size = 0ULL;
    dev->bars.bar2_phys = 0ULL;
    dev->bars.bar2_size = 0ULL;
    dev->bars.vendor_id = 0U;
    dev->bars.device_id = 0U;
    dev->bars.bus = 0U;
    dev->bars.slot = 0U;
    dev->bars.func = 0U;
    dev->bars.bar1_msix_present = false;
    dev->peer_id = 0U;
    dev->present = false;
    dev->initialized = false;
    dev->reserved0 = 0U;
    dev->reserved1 = 0U;
}

static jana_status_t jana_pci_probe_bar(uint8_t bus,
                                        uint8_t slot,
                                        uint8_t func,
                                        uint8_t bar_offset,
                                        uint64_t *out_phys,
                                        uint64_t *out_size,
                                        bool *out_is_64bit)
{
    uint32_t orig_lo = 0U;
    uint32_t orig_hi = 0U;
    uint32_t mask_lo = 0U;
    uint32_t mask_hi = 0U;
    bool is_64 = false;

    orig_lo = jana_pci_read32(bus, slot, func, bar_offset);
    if ((orig_lo & JANA_PCI_BAR_IO_SPACE) != 0U) {
        return JANA_ERR_INVALID_ARG;
    }

    is_64 = ((orig_lo & JANA_PCI_BAR_TYPE_MASK) == JANA_PCI_BAR_TYPE_64);
    if (is_64) {
        if (bar_offset > (uint8_t)JANA_PCI_REG_BAR4) {
            return JANA_ERR_INVALID_ARG;
        }
        orig_hi = jana_pci_read32(bus, slot, func, (uint8_t)(bar_offset + JANA_PCI_BAR_HI_OFFSET));
    }

    jana_pci_write32(bus, slot, func, bar_offset, JANA_PCI_BAR_ALL_ONES);
    mask_lo = jana_pci_read32(bus, slot, func, bar_offset);
    jana_pci_write32(bus, slot, func, bar_offset, orig_lo);

    if (is_64) {
        jana_pci_write32(bus, slot, func, (uint8_t)(bar_offset + JANA_PCI_BAR_HI_OFFSET),
                         JANA_PCI_BAR_ALL_ONES);
        mask_hi = jana_pci_read32(bus, slot, func, (uint8_t)(bar_offset + JANA_PCI_BAR_HI_OFFSET));
        jana_pci_write32(bus, slot, func, (uint8_t)(bar_offset + JANA_PCI_BAR_HI_OFFSET), orig_hi);
    }

    return jana_ivshmem_decode_bar_pair(orig_lo, orig_hi, mask_lo, mask_hi,
                                        out_phys, out_size, out_is_64bit);
}

jana_status_t jana_ivshmem_decode_bar_pair(uint32_t bar_lo,
                                           uint32_t bar_hi,
                                           uint32_t mask_lo,
                                           uint32_t mask_hi,
                                           uint64_t *out_phys,
                                           uint64_t *out_size,
                                           bool *out_is_64bit)
{
    uint64_t raw_addr = 0ULL;
    uint64_t raw_mask = 0ULL;
    uint32_t addr_lo = bar_lo & JANA_PCI_BAR_MEM_ADDR_MASK;
    uint32_t size_mask_lo = mask_lo & JANA_PCI_BAR_MEM_ADDR_MASK;
    bool is_64 = false;

    if ((out_phys == NULL) || (out_size == NULL) || (out_is_64bit == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if ((bar_lo & JANA_PCI_BAR_IO_SPACE) != 0U) {
        return JANA_ERR_INVALID_ARG;
    }

    is_64 = ((bar_lo & JANA_PCI_BAR_TYPE_MASK) == JANA_PCI_BAR_TYPE_64);
    if (is_64) {
        raw_addr = ((uint64_t)bar_hi << JANA_PCI_BAR_HI_SHIFT) | (uint64_t)addr_lo;
        raw_mask = ((uint64_t)mask_hi << JANA_PCI_BAR_HI_SHIFT) | (uint64_t)size_mask_lo;
    } else {
        if (size_mask_lo == 0U) {
            *out_phys = 0ULL;
            *out_size = 0ULL;
            *out_is_64bit = false;
            return JANA_OK;
        }
        raw_addr = (uint64_t)addr_lo;
        raw_mask = (uint64_t)size_mask_lo | JANA_PCI_BAR32_MASK_HI;
    }

    raw_mask &= JANA_PCI_BAR_SIZE_MASK64;
    if ((raw_mask == 0ULL) || ((~raw_mask) == UINT64_MAX)) {
        *out_phys = 0ULL;
        *out_size = 0ULL;
        *out_is_64bit = is_64;
        return JANA_OK;
    }

    {
        uint64_t decoded_size = (~raw_mask) + 1ULL;
        if ((decoded_size & (decoded_size - 1ULL)) != 0ULL) {
            return JANA_ERR_INVALID_ARG;
        }
        *out_phys = raw_addr;
        *out_size = decoded_size;
        *out_is_64bit = is_64;
    }
    return JANA_OK;
}

jana_status_t jana_ivshmem_validate_bars(const jana_ivshmem_pci_bars_t *bars)
{
    if (bars == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if ((bars->vendor_id != JANA_PCI_VENDOR_REDHAT) ||
        (bars->device_id != JANA_PCI_DEVICE_IVSHMEM)) {
        return JANA_ERR_INVALID_ARG;
    }

    if ((bars->bar0_phys == 0ULL) ||
        (bars->bar0_size < JANA_IVSHMEM_MIN_BAR0_SIZE) ||
        ((bars->bar0_phys & JANA_IVSHMEM_PAGE_MASK) != 0ULL) ||
        (bars->bar0_size > JANA_IVSHMEM_MAX_PHYS) ||
        (bars->bar0_phys > (JANA_IVSHMEM_MAX_PHYS - bars->bar0_size))) {
        return JANA_ERR_INVALID_ARG;
    }

    if ((bars->bar2_phys == 0ULL) ||
        (bars->bar2_size < JANA_IVSHMEM_MIN_BAR2_SIZE) ||
        ((bars->bar2_phys & JANA_IVSHMEM_PAGE_MASK) != 0ULL) ||
        ((bars->bar2_size & JANA_IVSHMEM_PAGE_MASK) != 0ULL) ||
        (bars->bar2_size > JANA_IVSHMEM_MAX_PHYS) ||
        (bars->bar2_phys > (JANA_IVSHMEM_MAX_PHYS - bars->bar2_size))) {
        return JANA_ERR_INVALID_ARG;
    }

    if (!jana_ivshmem_ranges_disjoint(bars->bar0_phys, bars->bar0_size,
                                      bars->bar2_phys, bars->bar2_size)) {
        return JANA_ERR_INVALID_ARG;
    }

    if (bars->bar1_msix_present) {
        if ((bars->bar1_phys == 0ULL) ||
            (bars->bar1_size < JANA_IVSHMEM_MIN_BAR1_SIZE) ||
            (bars->bar1_size > JANA_IVSHMEM_MAX_PHYS) ||
            (bars->bar1_phys > (JANA_IVSHMEM_MAX_PHYS - bars->bar1_size))) {
            return JANA_ERR_INVALID_ARG;
        }
        if (!jana_ivshmem_ranges_disjoint(bars->bar0_phys, bars->bar0_size,
                                          bars->bar1_phys, bars->bar1_size) ||
            !jana_ivshmem_ranges_disjoint(bars->bar1_phys, bars->bar1_size,
                                          bars->bar2_phys, bars->bar2_size)) {
            return JANA_ERR_INVALID_ARG;
        }
    }

    return JANA_OK;
}

jana_status_t jana_ivshmem_init_from_bars(jana_ivshmem_device_t *dev,
                                          const jana_ivshmem_pci_bars_t *bars,
                                          uint32_t peer_id)
{
    jana_status_t st = JANA_OK;

    if ((dev == NULL) || (bars == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    st = jana_ivshmem_validate_bars(bars);
    if (st != JANA_OK) {
        jana_ivshmem_zero_device(dev);
        return st;
    }

    dev->bars.bar0_phys = bars->bar0_phys;
    dev->bars.bar0_size = bars->bar0_size;
    dev->bars.bar1_phys = bars->bar1_phys;
    dev->bars.bar1_size = bars->bar1_size;
    dev->bars.bar2_phys = bars->bar2_phys;
    dev->bars.bar2_size = bars->bar2_size;
    dev->bars.vendor_id = bars->vendor_id;
    dev->bars.device_id = bars->device_id;
    dev->bars.bus = bars->bus;
    dev->bars.slot = bars->slot;
    dev->bars.func = bars->func;
    dev->bars.bar1_msix_present = bars->bar1_msix_present;
    dev->peer_id = peer_id;
    dev->present = true;
    dev->initialized = true;
    dev->reserved0 = 0U;
    dev->reserved1 = 0U;
    return JANA_OK;
}

jana_status_t jana_ivshmem_probe_pci(jana_ivshmem_device_t *dev)
{
    uint8_t slot = 0U;

    if (dev == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    jana_ivshmem_zero_device(dev);

    for (slot = 0U; slot < JANA_PCI_MAX_SLOTS; slot++) {
        uint32_t id_reg = jana_pci_read32(0U, slot, 0U, JANA_PCI_REG_VENDOR_ID);
        uint16_t vendor = (uint16_t)(id_reg & JANA_PCI_MASK_16);
        uint16_t device = (uint16_t)((id_reg >> JANA_PCI_DEV_SHIFT) & JANA_PCI_MASK_16);

        if ((vendor == JANA_PCI_VENDOR_REDHAT) && (device == JANA_PCI_DEVICE_IVSHMEM)) {
            jana_ivshmem_pci_bars_t bars = { 0 };
            uint32_t orig_cmd = 0U;
            uint32_t cmd_enable = (uint32_t)JANA_PCI_CMD_MEM_SPACE | (uint32_t)JANA_PCI_CMD_BUS_MASTER;
            uint8_t bar_off = (uint8_t)JANA_PCI_REG_BAR0;
            bool is_64 = false;
            jana_status_t st = JANA_OK;

            bars.vendor_id = vendor;
            bars.device_id = device;
            bars.bus = 0U;
            bars.slot = slot;
            bars.func = 0U;

            orig_cmd = jana_pci_read32(0U, slot, 0U, JANA_PCI_REG_COMMAND);
            /* Desabilita decodificação de memória/I/O durante escrita 0xFFFFFFFF nos BARs */
            jana_pci_write32(0U, slot, 0U, JANA_PCI_REG_COMMAND,
                             orig_cmd & (~((uint32_t)JANA_PCI_CMD_MEM_SPACE | JANA_PCI_CMD_IO_SPACE)));

            st = jana_pci_probe_bar(0U, slot, 0U, bar_off,
                                    &bars.bar0_phys, &bars.bar0_size, &is_64);
            if (st != JANA_OK) {
                jana_pci_write32(0U, slot, 0U, JANA_PCI_REG_COMMAND, orig_cmd);
                return st;
            }
            bar_off = (uint8_t)(bar_off + (is_64 ? JANA_PCI_BAR_STEP_64 : JANA_PCI_BAR_HI_OFFSET));

            st = jana_pci_probe_bar(0U, slot, 0U, bar_off,
                                    &bars.bar1_phys, &bars.bar1_size, &is_64);
            if (st != JANA_OK) {
                jana_pci_write32(0U, slot, 0U, JANA_PCI_REG_COMMAND, orig_cmd);
                return st;
            }
            bars.bar1_msix_present = (bars.bar1_size >= JANA_IVSHMEM_MIN_BAR1_SIZE) &&
                                     (bars.bar1_phys != 0ULL);
            bar_off = (uint8_t)(bar_off + (is_64 ? JANA_PCI_BAR_STEP_64 : JANA_PCI_BAR_HI_OFFSET));

            st = jana_pci_probe_bar(0U, slot, 0U, bar_off,
                                    &bars.bar2_phys, &bars.bar2_size, &is_64);
            if (st != JANA_OK) {
                jana_pci_write32(0U, slot, 0U, JANA_PCI_REG_COMMAND, orig_cmd);
                return st;
            }

            st = jana_ivshmem_init_from_bars(dev, &bars, 0U);
            if (st != JANA_OK) {
                jana_pci_write32(0U, slot, 0U, JANA_PCI_REG_COMMAND, orig_cmd);
                return st;
            }

            jana_pci_write32(0U, slot, 0U, JANA_PCI_REG_COMMAND, orig_cmd | cmd_enable);
            return JANA_OK;
        }
    }

    /* Fallback determinístico quando QEMU ou plataforma não anexa dispositivo IVSHMEM */
    dev->present = false;
    dev->initialized = true;
    return JANA_OK;
}

uint32_t jana_ivshmem_build_doorbell(uint16_t target_peer_id, uint16_t vector_id)
{
    return ((uint32_t)target_peer_id << JANA_IVSHMEM_DOORBELL_SHIFT) | (uint32_t)vector_id;
}
