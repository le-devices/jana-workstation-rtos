/**
 * @file nvme_raw.h
 * @brief Driver Opcional NVMe Secundário Raw-LBA / Log Circular em Ring 3 via Intel VT-d (Zero Heap, Sem Filesystem Dinâmico, M5).
 * @req HLR-SYS-007, HLR-SYS-003, HLR-SYS-006, HLR-SAFE-002
 * @llr LLR-NVME-001, LLR-NVME-002, LLR-NVME-003
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_NVME_RAW_H
#define JANA_NVME_RAW_H

#include "jana/space_part.h"

#define JANA_NVME_QUEUE_SLOTS       16U
#define JANA_NVME_LOG_SLOTS         16U
#define JANA_NVME_SECTOR_BYTES      512ULL
#define JANA_NVME_MIN_BAR0_SIZE     4096ULL
#define JANA_NVME_MAX_BAR0_SIZE     0x01000000ULL
#define JANA_NVME_MIN_DMA_SIZE      8192ULL
#define JANA_NVME_MAX_DMA_SIZE      0x01000000ULL
#define JANA_NVME_MAX_PHYS          0x1000000000ULL
#define JANA_NVME_PAGE_MASK         0xFFFULL
#define JANA_NVME_DMA_ALIGN_MASK    63ULL
#define JANA_NVME_MAX_IOMMU_DOM     64U
#define JANA_NVME_MAX_WINDOW_LBAS   1024ULL
#define JANA_NVME_OP_WRITE          1U
#define JANA_NVME_OP_READ           2U
#define JANA_NVME_TAG_SEED          0x4A4E564DU
#define JANA_NVME_TAG_MIX           0x9E3779B1U
#define JANA_NVME_SHIFT_32          32U
#define JANA_NVME_MASK_32           0xFFFFFFFFULL

typedef struct {
    uint64_t bar0_mmio_phys;
    uint64_t bar0_mmio_size;
    uint64_t dma_base_phys;
    uint64_t dma_size;
    uint64_t lba_window_start;
    uint64_t lba_window_count;
    uint32_t partition_id;
    uint32_t partition_ring;
    uint32_t iommu_domain_id;
    uint16_t pci_bdf;
    bool is_secondary_controller;
    bool dynamic_fs_disabled;
} jana_nvme_vtd_config_t;

typedef struct {
    uint64_t lba;
    uint64_t dma_phys_addr;
    uint64_t seq_tag;
    uint64_t w0;
    uint64_t w1;
    uint32_t crc_tag;
    uint32_t op_type;
    uint32_t reserved3;
    bool valid;
    uint8_t reserved0;
    uint8_t reserved1;
    uint8_t reserved2;
} jana_nvme_sqe_t;

typedef struct {
    uint64_t lba;
    uint64_t seq_tag;
    uint32_t crc_tag;
    uint32_t status;
} jana_nvme_cqe_t;

typedef struct {
    uint64_t lba;
    uint64_t seq_tag;
    uint64_t w0;
    uint64_t w1;
    uint32_t crc_tag;
    bool valid;
    uint8_t reserved0;
    uint8_t reserved1;
    uint8_t reserved2;
} jana_nvme_log_record_t;

typedef struct {
    jana_nvme_vtd_config_t config;
    jana_nvme_sqe_t sq[JANA_NVME_QUEUE_SLOTS];
    jana_nvme_cqe_t cq[JANA_NVME_QUEUE_SLOTS];
    jana_nvme_log_record_t log_ring[JANA_NVME_LOG_SLOTS];
    uint64_t next_seq_tag;
    uint64_t log_write_offset;
    uint32_t sq_head;
    uint32_t sq_tail;
    uint32_t sq_count;
    uint32_t cq_head;
    uint32_t cq_tail;
    uint32_t cq_count;
    uint32_t log_write_idx;
    uint32_t log_count;
    uint32_t reserved2;
    bool linux_main_ssd_default;
    bool initialized;
    uint8_t reserved0;
    uint8_t reserved1;
} jana_nvme_state_t;

/*@
  predicate jana_nvme_valid_config{L}(jana_nvme_vtd_config_t *cfg) =
    \valid_read(cfg) &&
    (cfg->partition_id < JANA_MAX_PARTITIONS) &&
    (cfg->partition_ring == JANA_RING3_USER) &&
    (1 <= cfg->iommu_domain_id <= JANA_NVME_MAX_IOMMU_DOM) &&
    (cfg->pci_bdf != 0U) &&
    (cfg->is_secondary_controller == \true) &&
    (cfg->dynamic_fs_disabled == \true) &&
    (cfg->bar0_mmio_phys != 0ULL) &&
    (cfg->bar0_mmio_phys < JANA_NVME_MAX_PHYS) &&
    ((cfg->bar0_mmio_phys & JANA_NVME_PAGE_MASK) == 0ULL) &&
    (JANA_NVME_MIN_BAR0_SIZE <= cfg->bar0_mmio_size <= JANA_NVME_MAX_BAR0_SIZE) &&
    (cfg->dma_base_phys != 0ULL) &&
    (cfg->dma_base_phys < JANA_NVME_MAX_PHYS) &&
    ((cfg->dma_base_phys & JANA_NVME_PAGE_MASK) == 0ULL) &&
    (JANA_NVME_MIN_DMA_SIZE <= cfg->dma_size <= JANA_NVME_MAX_DMA_SIZE) &&
    (((cfg->bar0_mmio_phys + cfg->bar0_mmio_size) <= cfg->dma_base_phys) ||
     ((cfg->dma_base_phys + cfg->dma_size) <= cfg->bar0_mmio_phys)) &&
    (1ULL <= cfg->lba_window_count <= JANA_NVME_MAX_WINDOW_LBAS) &&
    (cfg->lba_window_start <= (UINT64_MAX - cfg->lba_window_count));

  predicate jana_nvme_valid_state{L}(jana_nvme_state_t *nvme) =
    \valid_read(nvme) &&
    (nvme->initialized == \true) &&
    (nvme->linux_main_ssd_default == \true) &&
    jana_nvme_valid_config(&nvme->config) &&
    (nvme->next_seq_tag >= 1ULL) &&
    (nvme->log_write_offset < nvme->config.lba_window_count) &&
    (nvme->sq_head < JANA_NVME_QUEUE_SLOTS) &&
    (nvme->sq_tail < JANA_NVME_QUEUE_SLOTS) &&
    (nvme->sq_count <= JANA_NVME_QUEUE_SLOTS) &&
    (nvme->cq_head < JANA_NVME_QUEUE_SLOTS) &&
    (nvme->cq_tail < JANA_NVME_QUEUE_SLOTS) &&
    (nvme->cq_count <= JANA_NVME_QUEUE_SLOTS) &&
    (nvme->log_write_idx < JANA_NVME_LOG_SLOTS) &&
    (nvme->log_count <= JANA_NVME_LOG_SLOTS);
*/

/*@
  assigns \nothing;
*/
uint32_t jana_nvme_compute_tag(uint64_t lba, uint64_t seq_tag, uint64_t w0, uint64_t w1);

/*@
  requires (cfg == \null) || \valid_read(cfg);
  assigns \nothing;
  behavior null_ptr:
    assumes cfg == \null;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes cfg != \null;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) <==> jana_nvme_valid_config(cfg);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_nvme_validate_config(const jana_nvme_vtd_config_t *cfg);

/*@
  requires (nvme == \null) || \valid(nvme);
  requires (cfg == \null) || \valid_read(cfg);
  requires (nvme != \null) && (cfg != \null) ==> \separated(nvme, cfg);
  behavior null_args:
    assumes (nvme == \null) || (cfg == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (nvme != \null) && (cfg != \null);
    assigns *nvme;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_ERR_INVALID_ARG) ==> (nvme->initialized == \false);
    ensures (\result == JANA_OK) ==> jana_nvme_valid_state(nvme);
    ensures (\result == JANA_OK) ==> (nvme->config.partition_ring == JANA_RING3_USER);
    ensures (\result == JANA_OK) ==> (nvme->linux_main_ssd_default == \true);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_nvme_init(jana_nvme_state_t *nvme, const jana_nvme_vtd_config_t *cfg);

/*@
  requires (nvme == \null) || \valid(nvme);
  requires (out_lba == \null) || \valid(out_lba);
  requires (out_seq == \null) || \valid(out_seq);
  requires (nvme != \null) && (out_lba != \null) ==> \separated(nvme, out_lba);
  requires (nvme != \null) && (out_seq != \null) ==> \separated(nvme, out_seq);
  requires (out_lba != \null) && (out_seq != \null) ==> \separated(out_lba, out_seq);
  behavior null_args:
    assumes (nvme == \null) || (out_lba == \null) || (out_seq == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (nvme != \null) && (out_lba != \null) && (out_seq != \null);
    assigns nvme->sq[0 .. JANA_NVME_QUEUE_SLOTS - 1],
            nvme->log_ring[0 .. JANA_NVME_LOG_SLOTS - 1],
            nvme->sq_head,
            nvme->sq_count,
            nvme->next_seq_tag,
            nvme->log_write_offset,
            nvme->log_write_idx,
            nvme->log_count,
            *out_lba,
            *out_seq;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_INVALID_ARG) ||
            (\result == JANA_ERR_OVERFLOW);
    ensures (\result == JANA_OK) ==> jana_nvme_valid_state(nvme);
    ensures (\result == JANA_OK) ==>
      (nvme->config.lba_window_start <= *out_lba <
       nvme->config.lba_window_start + nvme->config.lba_window_count);
    ensures (\result == JANA_OK) ==> (*out_seq == \old(nvme->next_seq_tag));
    ensures (\result == JANA_OK) ==> (nvme->sq_count == \old(nvme->sq_count) + 1);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_nvme_append_log(jana_nvme_state_t *nvme,
                                   uint64_t w0,
                                   uint64_t w1,
                                   uint64_t dma_offset,
                                   uint64_t *out_lba,
                                   uint64_t *out_seq);

/*@
  requires (nvme == \null) || \valid(nvme);
  requires (out_cqe == \null) || \valid(out_cqe);
  requires (nvme != \null) && (out_cqe != \null) ==> \separated(nvme, out_cqe);
  behavior null_args:
    assumes (nvme == \null) || (out_cqe == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (nvme != \null) && (out_cqe != \null);
    assigns nvme->sq[0 .. JANA_NVME_QUEUE_SLOTS - 1].valid,
            nvme->cq[0 .. JANA_NVME_QUEUE_SLOTS - 1],
            nvme->sq_tail,
            nvme->sq_count,
            nvme->cq_head,
            nvme->cq_tail,
            nvme->cq_count,
            *out_cqe;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_EMPTY) ||
            (\result == JANA_ERR_OVERFLOW);
    ensures (\result == JANA_OK) ==> jana_nvme_valid_state(nvme);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_nvme_complete_io(jana_nvme_state_t *nvme, jana_nvme_cqe_t *out_cqe);

/*@
  requires (nvme == \null) || \valid_read(nvme);
  requires (out_rec == \null) || \valid(out_rec);
  requires (nvme != \null) && (out_rec != \null) ==> \separated(nvme, out_rec);
  behavior null_args:
    assumes (nvme == \null) || (out_rec == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (nvme != \null) && (out_rec != \null);
    assigns *out_rec;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_INVALID_ARG) ||
            (\result == JANA_ERR_EMPTY);
    ensures (\result == JANA_OK) ==>
      (nvme->config.lba_window_start <= out_rec->lba <
       nvme->config.lba_window_start + nvme->config.lba_window_count);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_nvme_read_log_by_lba(const jana_nvme_state_t *nvme,
                                        uint64_t lba,
                                        uint64_t dma_offset,
                                        jana_nvme_log_record_t *out_rec);

#endif /* JANA_NVME_RAW_H */
