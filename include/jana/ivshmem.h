/**
 * @file ivshmem.h
 * @brief Driver PCI mínimo para IVSHMEM hv-land (BAR0 controle, BAR1 MSI-X, BAR2 RAM compartilhada).
 * @req HLR-IPC-002, HLR-SYS-003, HLR-SYS-004, HLR-SYS-006, HLR-SAFE-001
 * @llr LLR-IVSHMEM-001, LLR-IVSHMEM-002
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_IVSHMEM_H
#define JANA_IVSHMEM_H

#include "jana/types.h"

#define JANA_PCI_CONFIG_ADDR_PORT   0x0CF8U
#define JANA_PCI_CONFIG_DATA_PORT   0x0CFCU
#define JANA_PCI_ENABLE_BIT         0x80000000U
#define JANA_PCI_VENDOR_REDHAT      0x1AF4U
#define JANA_PCI_DEVICE_IVSHMEM     0x1110U
#define JANA_PCI_INVALID_VENDOR     0xFFFFU
#define JANA_PCI_MAX_SLOTS          32U

#define JANA_PCI_REG_VENDOR_ID      0x00U
#define JANA_PCI_REG_COMMAND        0x04U
#define JANA_PCI_REG_BAR0           0x10U
#define JANA_PCI_REG_BAR1           0x14U
#define JANA_PCI_REG_BAR2           0x18U
#define JANA_PCI_REG_BAR3           0x1CU

#define JANA_PCI_CMD_MEM_SPACE      0x0002U
#define JANA_PCI_CMD_BUS_MASTER     0x0004U

#define JANA_PCI_BAR_IO_SPACE       0x00000001U
#define JANA_PCI_BAR_TYPE_MASK      0x00000006U
#define JANA_PCI_BAR_TYPE_64        0x00000004U
#define JANA_PCI_BAR_MEM_ADDR_MASK  0xFFFFFFF0U
#define JANA_PCI_BAR_ALL_ONES       0xFFFFFFFFU

#define JANA_IVSHMEM_REG_INTR_MASK   0x00U
#define JANA_IVSHMEM_REG_INTR_STATUS 0x04U
#define JANA_IVSHMEM_REG_IVPOSITION  0x08U
#define JANA_IVSHMEM_REG_DOORBELL    0x0CU

#define JANA_IVSHMEM_MIN_BAR0_SIZE  256ULL
#define JANA_IVSHMEM_MIN_BAR1_SIZE  32ULL
#define JANA_IVSHMEM_MIN_BAR2_SIZE  4096ULL
#define JANA_IVSHMEM_PAGE_MASK      0xFFFULL
#define JANA_IVSHMEM_MAX_PHYS       0x1000000000ULL
#define JANA_IVSHMEM_DOORBELL_SHIFT 16U

typedef struct {
    uint64_t bar0_phys;
    uint64_t bar0_size;
    uint64_t bar1_phys;
    uint64_t bar1_size;
    uint64_t bar2_phys;
    uint64_t bar2_size;
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t bus;
    uint8_t slot;
    uint8_t func;
    bool bar1_msix_present;
} jana_ivshmem_pci_bars_t;

typedef struct {
    jana_ivshmem_pci_bars_t bars;
    uint32_t peer_id;
    bool present;
    bool initialized;
    uint8_t reserved0;
    uint8_t reserved1;
} jana_ivshmem_device_t;

jana_status_t jana_ivshmem_decode_bar_pair(uint32_t bar_lo,
                                           uint32_t bar_hi,
                                           uint32_t mask_lo,
                                           uint32_t mask_hi,
                                           uint64_t *out_phys,
                                           uint64_t *out_size,
                                           bool *out_is_64bit);

jana_status_t jana_ivshmem_validate_bars(const jana_ivshmem_pci_bars_t *bars);

jana_status_t jana_ivshmem_init_from_bars(jana_ivshmem_device_t *dev,
                                          const jana_ivshmem_pci_bars_t *bars,
                                          uint32_t peer_id);

jana_status_t jana_ivshmem_probe_pci(jana_ivshmem_device_t *dev);

uint32_t jana_ivshmem_build_doorbell(uint16_t target_peer_id, uint16_t vector_id);

#endif /* JANA_IVSHMEM_H */
