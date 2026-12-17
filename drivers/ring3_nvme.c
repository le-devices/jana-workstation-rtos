/**
 * @file ring3_nvme.c
 * @brief Driver Opcional NVMe Secundário Raw-LBA / Log Circular em Partição Isolada Ring 3 via Intel VT-d (M5).
 * @req HLR-SYS-007, HLR-SYS-003, HLR-SYS-006, HLR-SAFE-002
 * @llr LLR-NVME-001, LLR-NVME-002, LLR-NVME-003
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana/nvme_raw.h"

/*@
  requires \valid_read(cfg);
  assigns \nothing;
  ensures (\result == \true) <==> jana_nvme_valid_config(cfg);
*/
static bool jana_nvme_cfg_ok(const jana_nvme_vtd_config_t *cfg)
{
    bool disjoint = false;

    if ((cfg->partition_id >= JANA_MAX_PARTITIONS) ||
        (cfg->partition_ring != JANA_RING3_USER) ||
        (cfg->iommu_domain_id == 0U) ||
        (cfg->iommu_domain_id > JANA_NVME_MAX_IOMMU_DOM) ||
        (cfg->pci_bdf == 0U) ||
        (!cfg->is_secondary_controller) ||
        (!cfg->dynamic_fs_disabled)) {
        return false;
    }

    if ((cfg->bar0_mmio_phys == 0ULL) ||
        (cfg->bar0_mmio_phys >= JANA_NVME_MAX_PHYS) ||
        ((cfg->bar0_mmio_phys & JANA_NVME_PAGE_MASK) != 0ULL) ||
        (cfg->bar0_mmio_size < JANA_NVME_MIN_BAR0_SIZE) ||
        (cfg->bar0_mmio_size > JANA_NVME_MAX_BAR0_SIZE)) {
        return false;
    }

    if ((cfg->dma_base_phys == 0ULL) ||
        (cfg->dma_base_phys >= JANA_NVME_MAX_PHYS) ||
        ((cfg->dma_base_phys & JANA_NVME_PAGE_MASK) != 0ULL) ||
        (cfg->dma_size < JANA_NVME_MIN_DMA_SIZE) ||
        (cfg->dma_size > JANA_NVME_MAX_DMA_SIZE)) {
        return false;
    }

    disjoint = ((cfg->bar0_mmio_phys + cfg->bar0_mmio_size) <= cfg->dma_base_phys) ||
               ((cfg->dma_base_phys + cfg->dma_size) <= cfg->bar0_mmio_phys);
    if (!disjoint) {
        return false;
    }

    if ((cfg->lba_window_count == 0ULL) ||
        (cfg->lba_window_count > JANA_NVME_MAX_WINDOW_LBAS) ||
        (cfg->lba_window_start > (UINT64_MAX - cfg->lba_window_count))) {
        return false;
    }

    return true;
}

/*@
  requires \valid_read(nvme);
  assigns \nothing;
  ensures (\result == \true) <==> jana_nvme_valid_state(nvme);
*/
static bool jana_nvme_state_ok(const jana_nvme_state_t *nvme)
{
    if ((!nvme->initialized) ||
        (!nvme->linux_main_ssd_default) ||
        (!jana_nvme_cfg_ok(&nvme->config))) {
        return false;
    }

    if ((nvme->next_seq_tag == 0ULL) ||
        (nvme->log_write_offset >= nvme->config.lba_window_count) ||
        (nvme->sq_head >= JANA_NVME_QUEUE_SLOTS) ||
        (nvme->sq_tail >= JANA_NVME_QUEUE_SLOTS) ||
        (nvme->sq_count > JANA_NVME_QUEUE_SLOTS) ||
        (nvme->cq_head >= JANA_NVME_QUEUE_SLOTS) ||
        (nvme->cq_tail >= JANA_NVME_QUEUE_SLOTS) ||
        (nvme->cq_count > JANA_NVME_QUEUE_SLOTS) ||
        (nvme->log_write_idx >= JANA_NVME_LOG_SLOTS) ||
        (nvme->log_count > JANA_NVME_LOG_SLOTS)) {
        return false;
    }

    return true;
}

/*@
  requires \valid(nvme);
  assigns nvme->sq[0 .. JANA_NVME_QUEUE_SLOTS - 1],
          nvme->cq[0 .. JANA_NVME_QUEUE_SLOTS - 1],
          nvme->log_ring[0 .. JANA_NVME_LOG_SLOTS - 1];
*/
static void jana_nvme_reset_queues(jana_nvme_state_t *nvme)
{
    uint32_t i = 0U;

    /*@
      loop invariant 0 <= i <= JANA_NVME_QUEUE_SLOTS;
      loop assigns i,
                   nvme->sq[0 .. JANA_NVME_QUEUE_SLOTS - 1],
                   nvme->cq[0 .. JANA_NVME_QUEUE_SLOTS - 1],
                   nvme->log_ring[0 .. JANA_NVME_LOG_SLOTS - 1];
      loop variant JANA_NVME_QUEUE_SLOTS - i;
    */
    for (i = 0U; i < JANA_NVME_QUEUE_SLOTS; i++) {
        nvme->sq[i].lba = 0ULL;
        nvme->sq[i].dma_phys_addr = 0ULL;
        nvme->sq[i].seq_tag = 0ULL;
        nvme->sq[i].w0 = 0ULL;
        nvme->sq[i].w1 = 0ULL;
        nvme->sq[i].crc_tag = 0U;
        nvme->sq[i].op_type = 0U;
        nvme->sq[i].reserved3 = 0U;
        nvme->sq[i].valid = false;
        nvme->sq[i].reserved0 = 0U;
        nvme->sq[i].reserved1 = 0U;
        nvme->sq[i].reserved2 = 0U;

        nvme->cq[i].lba = 0ULL;
        nvme->cq[i].seq_tag = 0ULL;
        nvme->cq[i].crc_tag = 0U;
        nvme->cq[i].status = 0U;

        nvme->log_ring[i].lba = 0ULL;
        nvme->log_ring[i].seq_tag = 0ULL;
        nvme->log_ring[i].w0 = 0ULL;
        nvme->log_ring[i].w1 = 0ULL;
        nvme->log_ring[i].crc_tag = 0U;
        nvme->log_ring[i].valid = false;
        nvme->log_ring[i].reserved0 = 0U;
        nvme->log_ring[i].reserved1 = 0U;
        nvme->log_ring[i].reserved2 = 0U;
    }
}

/*@
  requires \valid(sqe);
  requires \valid(rec);
  requires \separated(sqe, rec);
  assigns sqe->lba,
          sqe->dma_phys_addr,
          sqe->seq_tag,
          sqe->w0,
          sqe->w1,
          sqe->crc_tag,
          sqe->op_type,
          sqe->reserved3,
          sqe->valid,
          sqe->reserved0,
          sqe->reserved1,
          sqe->reserved2,
          rec->lba,
          rec->seq_tag,
          rec->w0,
          rec->w1,
          rec->crc_tag,
          rec->valid,
          rec->reserved0,
          rec->reserved1,
          rec->reserved2;
*/
static void jana_nvme_write_log_slot(jana_nvme_sqe_t *sqe,
                                     jana_nvme_log_record_t *rec,
                                     uint64_t lba,
                                     uint64_t dma_phys,
                                     uint64_t seq,
                                     uint64_t w0,
                                     uint64_t w1,
                                     uint32_t tag)
{
    sqe->lba = lba;
    sqe->dma_phys_addr = dma_phys;
    sqe->seq_tag = seq;
    sqe->w0 = w0;
    sqe->w1 = w1;
    sqe->crc_tag = tag;
    sqe->op_type = JANA_NVME_OP_WRITE;
    sqe->reserved3 = 0U;
    sqe->valid = true;
    sqe->reserved0 = 0U;
    sqe->reserved1 = 0U;
    sqe->reserved2 = 0U;

    rec->lba = lba;
    rec->seq_tag = seq;
    rec->w0 = w0;
    rec->w1 = w1;
    rec->crc_tag = tag;
    rec->valid = true;
    rec->reserved0 = 0U;
    rec->reserved1 = 0U;
    rec->reserved2 = 0U;
}

/*@
  requires \valid(dst);
  requires \valid_read(src);
  requires jana_nvme_valid_config(src);
  requires \separated(dst, src);
  assigns dst->bar0_mmio_phys,
          dst->bar0_mmio_size,
          dst->dma_base_phys,
          dst->dma_size,
          dst->lba_window_start,
          dst->lba_window_count,
          dst->partition_id,
          dst->partition_ring,
          dst->iommu_domain_id,
          dst->pci_bdf,
          dst->is_secondary_controller,
          dst->dynamic_fs_disabled;
  ensures jana_nvme_valid_config(dst);
*/
static void jana_nvme_copy_cfg(jana_nvme_vtd_config_t *dst, const jana_nvme_vtd_config_t *src)
{
    dst->bar0_mmio_phys = src->bar0_mmio_phys;
    dst->bar0_mmio_size = src->bar0_mmio_size;
    dst->dma_base_phys = src->dma_base_phys;
    dst->dma_size = src->dma_size;
    dst->lba_window_start = src->lba_window_start;
    dst->lba_window_count = src->lba_window_count;
    dst->partition_id = src->partition_id;
    dst->partition_ring = src->partition_ring;
    dst->iommu_domain_id = src->iommu_domain_id;
    dst->pci_bdf = src->pci_bdf;
    dst->is_secondary_controller = src->is_secondary_controller;
    dst->dynamic_fs_disabled = src->dynamic_fs_disabled;
}

/*@
  requires \valid(dst);
  requires \valid_read(src);
  requires \separated(dst, src);
  assigns dst->lba,
          dst->seq_tag,
          dst->w0,
          dst->w1,
          dst->crc_tag,
          dst->valid,
          dst->reserved0,
          dst->reserved1,
          dst->reserved2;
  ensures dst->lba == src->lba;
  ensures dst->seq_tag == src->seq_tag;
  ensures dst->w0 == src->w0;
  ensures dst->w1 == src->w1;
  ensures dst->crc_tag == src->crc_tag;
  ensures dst->valid == src->valid;
*/
static void jana_nvme_copy_rec(jana_nvme_log_record_t *dst, const jana_nvme_log_record_t *src)
{
    dst->lba = src->lba;
    dst->seq_tag = src->seq_tag;
    dst->w0 = src->w0;
    dst->w1 = src->w1;
    dst->crc_tag = src->crc_tag;
    dst->valid = src->valid;
    dst->reserved0 = src->reserved0;
    dst->reserved1 = src->reserved1;
    dst->reserved2 = src->reserved2;
}

/*@
  assigns \nothing;
*/
static uint32_t jana_nvme_hash_tag(uint64_t lba, uint64_t seq_tag, uint64_t w0, uint64_t w1)
{
    uint32_t h = JANA_NVME_TAG_SEED;

    h ^= (uint32_t)(lba & JANA_NVME_MASK_32);
    h ^= (uint32_t)(lba >> JANA_NVME_SHIFT_32);
    h += (uint32_t)(seq_tag & JANA_NVME_MASK_32);
    h ^= (uint32_t)(w0 & JANA_NVME_MASK_32);
    h += (uint32_t)(w0 >> JANA_NVME_SHIFT_32);
    h ^= (uint32_t)(w1 & JANA_NVME_MASK_32);
    h += JANA_NVME_TAG_MIX;
    return h;
}

uint32_t jana_nvme_compute_tag(uint64_t lba, uint64_t seq_tag, uint64_t w0, uint64_t w1)
{
    return jana_nvme_hash_tag(lba, seq_tag, w0, w1);
}

jana_status_t jana_nvme_validate_config(const jana_nvme_vtd_config_t *cfg)
{
    if (cfg == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_nvme_cfg_ok(cfg)) {
        return JANA_ERR_INVALID_ARG;
    }

    return JANA_OK;
}

/*@
  requires \valid(nvme);
  requires jana_nvme_valid_config(&nvme->config);
  assigns nvme->next_seq_tag,
          nvme->log_write_offset,
          nvme->sq_head,
          nvme->sq_tail,
          nvme->sq_count,
          nvme->cq_head,
          nvme->cq_tail,
          nvme->cq_count,
          nvme->log_write_idx,
          nvme->log_count,
          nvme->reserved2,
          nvme->linux_main_ssd_default,
          nvme->reserved0,
          nvme->reserved1,
          nvme->initialized;
  ensures jana_nvme_valid_state(nvme);
  ensures nvme->config.partition_ring == JANA_RING3_USER;
  ensures nvme->linux_main_ssd_default == \true;
*/
static void jana_nvme_init_finalize(jana_nvme_state_t *nvme)
{
    nvme->next_seq_tag = 1ULL;
    nvme->log_write_offset = 0ULL;
    nvme->sq_head = 0U;
    nvme->sq_tail = 0U;
    nvme->sq_count = 0U;
    nvme->cq_head = 0U;
    nvme->cq_tail = 0U;
    nvme->cq_count = 0U;
    nvme->log_write_idx = 0U;
    nvme->log_count = 0U;
    nvme->reserved2 = 0U;
    nvme->linux_main_ssd_default = true;
    nvme->reserved0 = 0U;
    nvme->reserved1 = 0U;
    nvme->initialized = true;
}

jana_status_t jana_nvme_init(jana_nvme_state_t *nvme, const jana_nvme_vtd_config_t *cfg)
{
    if ((nvme == NULL) || (cfg == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_nvme_cfg_ok(cfg)) {
        nvme->initialized = false;
        return JANA_ERR_INVALID_ARG;
    }

    jana_nvme_reset_queues(nvme);
    jana_nvme_copy_cfg(&nvme->config, cfg);
    /*@ assert jana_nvme_valid_config(&nvme->config); */
    jana_nvme_init_finalize(nvme);
    return JANA_OK;
}

jana_status_t jana_nvme_append_log(jana_nvme_state_t *nvme,
                                   uint64_t w0,
                                   uint64_t w1,
                                   uint64_t dma_offset,
                                   uint64_t *out_lba,
                                   uint64_t *out_seq)
{
    uint64_t lba = 0ULL;
    uint64_t seq = 0ULL;
    uint64_t next_off = 0ULL;
    uint32_t tag = 0U;
    uint32_t sq_idx = 0U;
    uint32_t log_idx = 0U;

    if ((nvme == NULL) || (out_lba == NULL) || (out_seq == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_nvme_state_ok(nvme)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (((dma_offset & JANA_NVME_DMA_ALIGN_MASK) != 0ULL) ||
        (dma_offset > (nvme->config.dma_size - JANA_NVME_SECTOR_BYTES))) {
        return JANA_ERR_INVALID_ARG;
    }

    if (nvme->sq_count >= JANA_NVME_QUEUE_SLOTS) {
        return JANA_ERR_OVERFLOW;
    }

    lba = nvme->config.lba_window_start + nvme->log_write_offset;
    seq = nvme->next_seq_tag;
    tag = jana_nvme_hash_tag(lba, seq, w0, w1);

    sq_idx = nvme->sq_head;
    log_idx = nvme->log_write_idx;
    jana_nvme_write_log_slot(&nvme->sq[sq_idx],
                             &nvme->log_ring[log_idx],
                             lba,
                             nvme->config.dma_base_phys + dma_offset,
                             seq,
                             w0,
                             w1,
                             tag);

    nvme->sq_head = (sq_idx + 1U) % JANA_NVME_QUEUE_SLOTS;
    nvme->sq_count += 1U;
    nvme->log_write_idx = (log_idx + 1U) % JANA_NVME_LOG_SLOTS;
    if (nvme->log_count < JANA_NVME_LOG_SLOTS) {
        nvme->log_count += 1U;
    }
    next_off = nvme->log_write_offset + 1ULL;
    if (next_off >= nvme->config.lba_window_count) {
        next_off = 0ULL;
    }
    nvme->log_write_offset = next_off;
    if (nvme->next_seq_tag < UINT64_MAX) {
        nvme->next_seq_tag += 1ULL;
    }

    *out_lba = lba;
    *out_seq = seq;
    return JANA_OK;
}

jana_status_t jana_nvme_complete_io(jana_nvme_state_t *nvme, jana_nvme_cqe_t *out_cqe)
{
    uint32_t s_idx = 0U;
    uint32_t c_idx = 0U;

    if ((nvme == NULL) || (out_cqe == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_nvme_state_ok(nvme)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (nvme->sq_count == 0U) {
        return JANA_ERR_EMPTY;
    }

    if (nvme->cq_count >= JANA_NVME_QUEUE_SLOTS) {
        return JANA_ERR_OVERFLOW;
    }

    s_idx = nvme->sq_tail;
    c_idx = nvme->cq_head;
    nvme->cq[c_idx].lba = nvme->sq[s_idx].lba;
    nvme->cq[c_idx].seq_tag = nvme->sq[s_idx].seq_tag;
    nvme->cq[c_idx].crc_tag = nvme->sq[s_idx].crc_tag;
    nvme->cq[c_idx].status = (uint32_t)JANA_OK;

    nvme->sq[s_idx].valid = false;
    nvme->sq_tail = (s_idx + 1U) % JANA_NVME_QUEUE_SLOTS;
    nvme->sq_count -= 1U;

    nvme->cq_head = (c_idx + 1U) % JANA_NVME_QUEUE_SLOTS;
    nvme->cq_count += 1U;

    out_cqe->lba = nvme->cq[nvme->cq_tail].lba;
    out_cqe->seq_tag = nvme->cq[nvme->cq_tail].seq_tag;
    out_cqe->crc_tag = nvme->cq[nvme->cq_tail].crc_tag;
    out_cqe->status = nvme->cq[nvme->cq_tail].status;
    nvme->cq_tail = (nvme->cq_tail + 1U) % JANA_NVME_QUEUE_SLOTS;
    nvme->cq_count -= 1U;
    return JANA_OK;
}

jana_status_t jana_nvme_read_log_by_lba(const jana_nvme_state_t *nvme,
                                        uint64_t lba,
                                        uint64_t dma_offset,
                                        jana_nvme_log_record_t *out_rec)
{
    uint32_t i = 0U;
    bool found = false;
    jana_nvme_log_record_t best = { 0 };

    if ((nvme == NULL) || (out_rec == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_nvme_state_ok(nvme)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if ((lba < nvme->config.lba_window_start) ||
        (lba >= (nvme->config.lba_window_start + nvme->config.lba_window_count)) ||
        ((dma_offset & JANA_NVME_DMA_ALIGN_MASK) != 0ULL) ||
        (dma_offset > (nvme->config.dma_size - JANA_NVME_SECTOR_BYTES))) {
        return JANA_ERR_INVALID_ARG;
    }

    /*@
      loop invariant 0 <= i <= JANA_NVME_LOG_SLOTS;
      loop invariant found ==> (best.lba == lba);
      loop assigns i, found, best;
      loop variant JANA_NVME_LOG_SLOTS - i;
    */
    for (i = 0U; i < JANA_NVME_LOG_SLOTS; i++) {
        if (nvme->log_ring[i].valid && (nvme->log_ring[i].lba == lba)) {
            if ((!found) || (nvme->log_ring[i].seq_tag > best.seq_tag)) {
                jana_nvme_copy_rec(&best, &nvme->log_ring[i]);
                found = true;
            }
        }
    }

    if (!found) {
        return JANA_ERR_EMPTY;
    }

    if (jana_nvme_hash_tag(best.lba, best.seq_tag, best.w0, best.w1) != best.crc_tag) {
        return JANA_ERR_INVALID_ARG;
    }

    jana_nvme_copy_rec(out_rec, &best);
    return JANA_OK;
}
