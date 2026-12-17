/**
 * @file vtd_io.h
 * @brief Driver Opcional USB xHCI / I/O Industrial Restrito em Ring 3 via Intel VT-d (Allowlist Estática, Zero Heap, M5).
 * @req HLR-IO-002, HLR-SYS-003, HLR-SYS-006, HLR-SAFE-002
 * @llr LLR-VTDIO-001, LLR-VTDIO-002
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_VTD_IO_H
#define JANA_VTD_IO_H

#include "jana/space_part.h"

#define JANA_XHCI_MAX_ALLOWED     8U
#define JANA_XHCI_QUEUE_SLOTS     16U
#define JANA_VTD_MIN_MMIO_SIZE    4096ULL
#define JANA_VTD_MAX_MMIO_SIZE    0x01000000ULL
#define JANA_VTD_MIN_DMA_SIZE     4096ULL
#define JANA_VTD_MAX_DMA_SIZE     0x01000000ULL
#define JANA_VTD_MAX_PHYS         0x1000000000ULL
#define JANA_VTD_PAGE_MASK        0xFFFULL
#define JANA_VTD_DMA_ALIGN_MASK   63ULL
#define JANA_VTD_MAX_XFER_BYTES   1024U
#define JANA_VTD_MAX_IOMMU_DOM    64U
#define JANA_VTD_PCI_BAD_ID       0xFFFFU
#define JANA_VTD_DIR_IN           0U
#define JANA_VTD_DIR_OUT          1U

typedef struct {
    uint32_t endpoint_mask;
    uint16_t vendor_id;
    uint16_t product_id;
} jana_vtd_allow_entry_t;

typedef struct {
    jana_vtd_allow_entry_t allowlist[JANA_XHCI_MAX_ALLOWED];
    uint64_t mmio_base_phys;
    uint64_t mmio_size;
    uint64_t dma_base_phys;
    uint64_t dma_size;
    uint32_t partition_id;
    uint32_t partition_ring;
    uint32_t iommu_domain_id;
    uint32_t num_allowed;
    uint32_t reserved_u32;
    bool dynamic_hotplug_disabled;
    uint8_t reserved0;
    uint8_t reserved1;
    uint8_t reserved2;
} jana_vtd_io_config_t;

typedef struct {
    uint64_t dma_offset;
    uint32_t length_bytes;
    uint32_t endpoint_mask;
    uint16_t vendor_id;
    uint16_t product_id;
    uint8_t direction;
    bool valid;
    uint8_t reserved0;
    uint8_t reserved1;
} jana_vtd_xfer_req_t;

typedef struct {
    jana_vtd_io_config_t config;
    jana_vtd_xfer_req_t queue[JANA_XHCI_QUEUE_SLOTS];
    uint32_t q_head;
    uint32_t q_tail;
    uint32_t q_count;
    uint32_t rejected_hotplug_count;
    uint32_t completed_count;
    bool initialized;
    uint8_t reserved0;
    uint8_t reserved1;
    uint8_t reserved2;
} jana_vtd_io_state_t;

/*@
  predicate jana_vtd_valid_entry{L}(jana_vtd_allow_entry_t *e) =
    \valid_read(e) &&
    (e->vendor_id != 0U) && (e->vendor_id != JANA_VTD_PCI_BAD_ID) &&
    (e->product_id != 0U) && (e->product_id != JANA_VTD_PCI_BAD_ID) &&
    (e->endpoint_mask != 0U);

  predicate jana_vtd_valid_config{L}(jana_vtd_io_config_t *cfg) =
    \valid_read(cfg) &&
    (cfg->partition_id < JANA_MAX_PARTITIONS) &&
    (cfg->partition_ring == JANA_RING3_USER) &&
    (1 <= cfg->iommu_domain_id <= JANA_VTD_MAX_IOMMU_DOM) &&
    (1 <= cfg->num_allowed <= JANA_XHCI_MAX_ALLOWED) &&
    (cfg->dynamic_hotplug_disabled == \true) &&
    (cfg->mmio_base_phys != 0ULL) &&
    (cfg->mmio_base_phys < JANA_VTD_MAX_PHYS) &&
    ((cfg->mmio_base_phys & JANA_VTD_PAGE_MASK) == 0ULL) &&
    (JANA_VTD_MIN_MMIO_SIZE <= cfg->mmio_size <= JANA_VTD_MAX_MMIO_SIZE) &&
    (cfg->dma_base_phys != 0ULL) &&
    (cfg->dma_base_phys < JANA_VTD_MAX_PHYS) &&
    ((cfg->dma_base_phys & JANA_VTD_PAGE_MASK) == 0ULL) &&
    (JANA_VTD_MIN_DMA_SIZE <= cfg->dma_size <= JANA_VTD_MAX_DMA_SIZE) &&
    (((cfg->mmio_base_phys + cfg->mmio_size) <= cfg->dma_base_phys) ||
     ((cfg->dma_base_phys + cfg->dma_size) <= cfg->mmio_base_phys)) &&
    (\forall integer i; 0 <= i < cfg->num_allowed ==>
      jana_vtd_valid_entry(&cfg->allowlist[i]));

  predicate jana_vtd_valid_state{L}(jana_vtd_io_state_t *st) =
    \valid_read(st) &&
    (st->initialized == \true) &&
    jana_vtd_valid_config(&st->config) &&
    (st->q_head < JANA_XHCI_QUEUE_SLOTS) &&
    (st->q_tail < JANA_XHCI_QUEUE_SLOTS) &&
    (st->q_count <= JANA_XHCI_QUEUE_SLOTS);
*/

/*@
  requires (cfg == \null) || \valid_read(cfg);
  assigns \nothing;
  behavior null_ptr:
    assumes cfg == \null;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes cfg != \null;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) <==> jana_vtd_valid_config(cfg);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_vtd_io_validate_config(const jana_vtd_io_config_t *cfg);

/*@
  requires (st == \null) || \valid(st);
  requires (cfg == \null) || \valid_read(cfg);
  requires (st != \null) && (cfg != \null) ==> \separated(st, cfg);
  behavior null_args:
    assumes (st == \null) || (cfg == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (st != \null) && (cfg != \null);
    assigns *st;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_ERR_INVALID_ARG) ==> (st->initialized == \false);
    ensures (\result == JANA_OK) ==> jana_vtd_valid_state(st);
    ensures (\result == JANA_OK) ==> (st->config.partition_ring == JANA_RING3_USER);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_vtd_io_init(jana_vtd_io_state_t *st, const jana_vtd_io_config_t *cfg);

/*@
  requires (st == \null) || \valid(st);
  requires (out_slot_idx == \null) || \valid(out_slot_idx);
  requires (st != \null) && (out_slot_idx != \null) ==> \separated(st, out_slot_idx);
  behavior null_args:
    assumes (st == \null) || (out_slot_idx == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (st != \null) && (out_slot_idx != \null);
    assigns st->rejected_hotplug_count, *out_slot_idx;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_INVALID_ARG) ||
            (\result == JANA_ERR_DENIED);
    ensures (\result == JANA_OK) ==> jana_vtd_valid_state(st);
    ensures (\result == JANA_OK) ==> (*out_slot_idx < st->config.num_allowed);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_vtd_io_authorize_device(jana_vtd_io_state_t *st,
                                           uint16_t vendor_id,
                                           uint16_t product_id,
                                           uint32_t req_ep_mask,
                                           uint32_t *out_slot_idx);

/*@
  requires (st == \null) || \valid(st);
  requires (req == \null) || \valid_read(req);
  requires (st != \null) && (req != \null) ==> \separated(st, req);
  behavior null_args:
    assumes (st == \null) || (req == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (st != \null) && (req != \null);
    assigns st->queue[0 .. JANA_XHCI_QUEUE_SLOTS - 1],
            st->q_head,
            st->q_count,
            st->rejected_hotplug_count;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_INVALID_ARG) ||
            (\result == JANA_ERR_DENIED) ||
            (\result == JANA_ERR_OVERFLOW);
    ensures (\result == JANA_OK) ==> jana_vtd_valid_state(st);
    ensures (\result == JANA_OK) ==> (st->q_count == \old(st->q_count) + 1);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_vtd_io_submit_xfer(jana_vtd_io_state_t *st, const jana_vtd_xfer_req_t *req);

/*@
  requires (st == \null) || \valid(st);
  requires (out_req == \null) || \valid(out_req);
  requires (st != \null) && (out_req != \null) ==> \separated(st, out_req);
  behavior null_args:
    assumes (st == \null) || (out_req == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (st != \null) && (out_req != \null);
    assigns st->queue[0 .. JANA_XHCI_QUEUE_SLOTS - 1].valid,
            st->q_tail,
            st->q_count,
            st->completed_count,
            *out_req;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED) || (\result == JANA_ERR_EMPTY);
    ensures (\result == JANA_OK) ==> jana_vtd_valid_state(st);
    ensures (\result == JANA_OK) ==> (st->q_count == \old(st->q_count) - 1);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_vtd_io_complete_xfer(jana_vtd_io_state_t *st, jana_vtd_xfer_req_t *out_req);

#endif /* JANA_VTD_IO_H */
