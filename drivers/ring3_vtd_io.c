/**
 * @file ring3_vtd_io.c
 * @brief Driver Opcional USB xHCI / I/O Industrial em Partição Isolada Ring 3 via Intel VT-d (Allowlist Estática, Zero Heap, M5).
 * @req HLR-IO-002, HLR-SYS-003, HLR-SYS-006, HLR-SAFE-002
 * @llr LLR-VTDIO-001, LLR-VTDIO-002
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana/vtd_io.h"

/*@
  requires \valid_read(e);
  assigns \nothing;
  ensures (\result == \true) <==> jana_vtd_valid_entry(e);
*/
static bool jana_vtd_entry_ok(const jana_vtd_allow_entry_t *e)
{
    if ((e->vendor_id == 0U) ||
        (e->vendor_id == JANA_VTD_PCI_BAD_ID) ||
        (e->product_id == 0U) ||
        (e->product_id == JANA_VTD_PCI_BAD_ID) ||
        (e->endpoint_mask == 0U)) {
        return false;
    }
    return true;
}

/*@
  requires \valid_read(cfg);
  assigns \nothing;
  ensures (\result == \true) <==> jana_vtd_valid_config(cfg);
*/
static bool jana_vtd_cfg_ok(const jana_vtd_io_config_t *cfg)
{
    uint32_t i = 0U;
    bool disjoint = false;

    if ((cfg->partition_id >= JANA_MAX_PARTITIONS) ||
        (cfg->partition_ring != JANA_RING3_USER) ||
        (cfg->iommu_domain_id == 0U) ||
        (cfg->iommu_domain_id > JANA_VTD_MAX_IOMMU_DOM) ||
        (cfg->num_allowed == 0U) ||
        (cfg->num_allowed > JANA_XHCI_MAX_ALLOWED) ||
        (!cfg->dynamic_hotplug_disabled)) {
        return false;
    }

    if ((cfg->mmio_base_phys == 0ULL) ||
        (cfg->mmio_base_phys >= JANA_VTD_MAX_PHYS) ||
        ((cfg->mmio_base_phys & JANA_VTD_PAGE_MASK) != 0ULL) ||
        (cfg->mmio_size < JANA_VTD_MIN_MMIO_SIZE) ||
        (cfg->mmio_size > JANA_VTD_MAX_MMIO_SIZE)) {
        return false;
    }

    if ((cfg->dma_base_phys == 0ULL) ||
        (cfg->dma_base_phys >= JANA_VTD_MAX_PHYS) ||
        ((cfg->dma_base_phys & JANA_VTD_PAGE_MASK) != 0ULL) ||
        (cfg->dma_size < JANA_VTD_MIN_DMA_SIZE) ||
        (cfg->dma_size > JANA_VTD_MAX_DMA_SIZE)) {
        return false;
    }

    disjoint = ((cfg->mmio_base_phys + cfg->mmio_size) <= cfg->dma_base_phys) ||
               ((cfg->dma_base_phys + cfg->dma_size) <= cfg->mmio_base_phys);
    if (!disjoint) {
        return false;
    }

    /*@
      loop invariant 0 <= i <= cfg->num_allowed;
      loop invariant \forall integer k; 0 <= k < i ==>
        jana_vtd_valid_entry(&cfg->allowlist[k]);
      loop assigns i;
      loop variant cfg->num_allowed - i;
    */
    for (i = 0U; i < cfg->num_allowed; i++) {
        if (!jana_vtd_entry_ok(&cfg->allowlist[i])) {
            return false;
        }
    }

    return true;
}

/*@
  requires \valid_read(st);
  assigns \nothing;
  ensures (\result == \true) <==> jana_vtd_valid_state(st);
*/
static bool jana_vtd_state_ok(const jana_vtd_io_state_t *st)
{
    if ((!st->initialized) || (!jana_vtd_cfg_ok(&st->config))) {
        return false;
    }

    if ((st->q_head >= JANA_XHCI_QUEUE_SLOTS) ||
        (st->q_tail >= JANA_XHCI_QUEUE_SLOTS) ||
        (st->q_count > JANA_XHCI_QUEUE_SLOTS)) {
        return false;
    }

    return true;
}

/*@
  requires \valid(st);
  assigns st->queue[0 .. JANA_XHCI_QUEUE_SLOTS - 1];
*/
static void jana_vtd_reset_queue(jana_vtd_io_state_t *st)
{
    uint32_t i = 0U;

    /*@
      loop invariant 0 <= i <= JANA_XHCI_QUEUE_SLOTS;
      loop assigns i, st->queue[0 .. JANA_XHCI_QUEUE_SLOTS - 1];
      loop variant JANA_XHCI_QUEUE_SLOTS - i;
    */
    for (i = 0U; i < JANA_XHCI_QUEUE_SLOTS; i++) {
        st->queue[i].dma_offset = 0ULL;
        st->queue[i].length_bytes = 0U;
        st->queue[i].endpoint_mask = 0U;
        st->queue[i].vendor_id = 0U;
        st->queue[i].product_id = 0U;
        st->queue[i].direction = 0U;
        st->queue[i].valid = false;
        st->queue[i].reserved0 = 0U;
        st->queue[i].reserved1 = 0U;
    }
}

/*@
  requires \valid_read(st);
  requires jana_vtd_valid_state(st);
  requires \valid(out_idx);
  requires \separated(st, out_idx);
  assigns *out_idx;
  ensures (\result == \true) ==> (*out_idx < st->config.num_allowed);
*/
static bool jana_vtd_find_allowed(const jana_vtd_io_state_t *st,
                                  uint16_t vendor_id,
                                  uint16_t product_id,
                                  uint32_t req_ep_mask,
                                  uint32_t *out_idx)
{
    uint32_t i = 0U;

    /*@
      loop invariant 0 <= i <= st->config.num_allowed;
      loop assigns i;
      loop variant st->config.num_allowed - i;
    */
    for (i = 0U; i < st->config.num_allowed; i++) {
        if ((st->config.allowlist[i].vendor_id == vendor_id) &&
            (st->config.allowlist[i].product_id == product_id) &&
            ((st->config.allowlist[i].endpoint_mask & req_ep_mask) == req_ep_mask)) {
            *out_idx = i;
            return true;
        }
    }

    *out_idx = 0U;
    return false;
}

/*@
  requires \valid(dst);
  requires \valid_read(src);
  requires jana_vtd_valid_config(src);
  requires \separated(dst, src);
  assigns dst->allowlist[0 .. JANA_XHCI_MAX_ALLOWED - 1],
          dst->mmio_base_phys,
          dst->mmio_size,
          dst->dma_base_phys,
          dst->dma_size,
          dst->partition_id,
          dst->partition_ring,
          dst->iommu_domain_id,
          dst->num_allowed,
          dst->reserved_u32,
          dst->dynamic_hotplug_disabled,
          dst->reserved0,
          dst->reserved1,
          dst->reserved2;
  ensures jana_vtd_valid_config(dst);
*/
static void jana_vtd_copy_cfg(jana_vtd_io_config_t *dst, const jana_vtd_io_config_t *src)
{
    uint32_t i = 0U;

    dst->mmio_base_phys = src->mmio_base_phys;
    dst->mmio_size = src->mmio_size;
    dst->dma_base_phys = src->dma_base_phys;
    dst->dma_size = src->dma_size;
    dst->partition_id = src->partition_id;
    dst->partition_ring = src->partition_ring;
    dst->iommu_domain_id = src->iommu_domain_id;
    dst->num_allowed = src->num_allowed;
    dst->reserved_u32 = 0U;
    dst->dynamic_hotplug_disabled = src->dynamic_hotplug_disabled;
    dst->reserved0 = 0U;
    dst->reserved1 = 0U;
    dst->reserved2 = 0U;

    /*@
      loop invariant 0 <= i <= JANA_XHCI_MAX_ALLOWED;
      loop invariant \forall integer k; 0 <= k < i && k < dst->num_allowed ==>
        jana_vtd_valid_entry(&dst->allowlist[k]);
      loop assigns i, dst->allowlist[0 .. JANA_XHCI_MAX_ALLOWED - 1];
      loop variant JANA_XHCI_MAX_ALLOWED - i;
    */
    for (i = 0U; i < JANA_XHCI_MAX_ALLOWED; i++) {
        dst->allowlist[i].endpoint_mask = src->allowlist[i].endpoint_mask;
        dst->allowlist[i].vendor_id = src->allowlist[i].vendor_id;
        dst->allowlist[i].product_id = src->allowlist[i].product_id;
    }
}

/*@
  requires \valid(dst);
  requires \valid_read(src);
  requires \separated(dst, src);
  assigns dst->dma_offset,
          dst->length_bytes,
          dst->endpoint_mask,
          dst->vendor_id,
          dst->product_id,
          dst->direction,
          dst->valid,
          dst->reserved0,
          dst->reserved1;
*/
static void jana_vtd_copy_req(jana_vtd_xfer_req_t *dst, const jana_vtd_xfer_req_t *src, bool valid_val)
{
    dst->dma_offset = src->dma_offset;
    dst->length_bytes = src->length_bytes;
    dst->endpoint_mask = src->endpoint_mask;
    dst->vendor_id = src->vendor_id;
    dst->product_id = src->product_id;
    dst->direction = src->direction;
    dst->valid = valid_val;
    dst->reserved0 = 0U;
    dst->reserved1 = 0U;
}

jana_status_t jana_vtd_io_validate_config(const jana_vtd_io_config_t *cfg)
{
    if (cfg == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_vtd_cfg_ok(cfg)) {
        return JANA_ERR_INVALID_ARG;
    }

    return JANA_OK;
}

/*@
  requires \valid(st);
  requires jana_vtd_valid_config(&st->config);
  assigns st->q_head,
          st->q_tail,
          st->q_count,
          st->rejected_hotplug_count,
          st->completed_count,
          st->reserved0,
          st->reserved1,
          st->reserved2,
          st->initialized;
  ensures jana_vtd_valid_state(st);
  ensures st->config.partition_ring == JANA_RING3_USER;
*/
static void jana_vtd_io_init_finalize(jana_vtd_io_state_t *st)
{
    st->q_head = 0U;
    st->q_tail = 0U;
    st->q_count = 0U;
    st->rejected_hotplug_count = 0U;
    st->completed_count = 0U;
    st->reserved0 = 0U;
    st->reserved1 = 0U;
    st->reserved2 = 0U;
    st->initialized = true;
}

jana_status_t jana_vtd_io_init(jana_vtd_io_state_t *st, const jana_vtd_io_config_t *cfg)
{
    if ((st == NULL) || (cfg == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_vtd_cfg_ok(cfg)) {
        st->initialized = false;
        return JANA_ERR_INVALID_ARG;
    }

    jana_vtd_reset_queue(st);
    jana_vtd_copy_cfg(&st->config, cfg);
    /*@ assert jana_vtd_valid_config(&st->config); */
    jana_vtd_io_init_finalize(st);
    return JANA_OK;
}

jana_status_t jana_vtd_io_authorize_device(jana_vtd_io_state_t *st,
                                           uint16_t vendor_id,
                                           uint16_t product_id,
                                           uint32_t req_ep_mask,
                                           uint32_t *out_slot_idx)
{
    uint32_t idx = 0U;

    if ((st == NULL) || (out_slot_idx == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_vtd_state_ok(st)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if ((vendor_id == 0U) ||
        (vendor_id == JANA_VTD_PCI_BAD_ID) ||
        (product_id == 0U) ||
        (product_id == JANA_VTD_PCI_BAD_ID) ||
        (req_ep_mask == 0U)) {
        return JANA_ERR_INVALID_ARG;
    }

    if (!jana_vtd_find_allowed(st, vendor_id, product_id, req_ep_mask, &idx)) {
        if (st->rejected_hotplug_count < UINT32_MAX) {
            st->rejected_hotplug_count += 1U;
        }
        return JANA_ERR_DENIED;
    }

    *out_slot_idx = idx;
    return JANA_OK;
}

jana_status_t jana_vtd_io_submit_xfer(jana_vtd_io_state_t *st, const jana_vtd_xfer_req_t *req)
{
    uint32_t idx = 0U;
    uint32_t allow_idx = 0U;

    if ((st == NULL) || (req == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_vtd_state_ok(st)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if ((req->length_bytes == 0U) ||
        (req->length_bytes > JANA_VTD_MAX_XFER_BYTES) ||
        (req->endpoint_mask == 0U) ||
        ((req->direction != JANA_VTD_DIR_IN) && (req->direction != JANA_VTD_DIR_OUT)) ||
        ((req->dma_offset & JANA_VTD_DMA_ALIGN_MASK) != 0ULL) ||
        (req->dma_offset > (st->config.dma_size - (uint64_t)req->length_bytes))) {
        return JANA_ERR_INVALID_ARG;
    }

    if (!jana_vtd_find_allowed(st, req->vendor_id, req->product_id, req->endpoint_mask, &allow_idx)) {
        if (st->rejected_hotplug_count < UINT32_MAX) {
            st->rejected_hotplug_count += 1U;
        }
        return JANA_ERR_DENIED;
    }

    if (st->q_count >= JANA_XHCI_QUEUE_SLOTS) {
        return JANA_ERR_OVERFLOW;
    }

    idx = st->q_head;
    jana_vtd_copy_req(&st->queue[idx], req, true);
    st->q_head = (idx + 1U) % JANA_XHCI_QUEUE_SLOTS;
    st->q_count += 1U;
    return JANA_OK;
}

jana_status_t jana_vtd_io_complete_xfer(jana_vtd_io_state_t *st, jana_vtd_xfer_req_t *out_req)
{
    uint32_t idx = 0U;

    if ((st == NULL) || (out_req == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_vtd_state_ok(st)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (st->q_count == 0U) {
        return JANA_ERR_EMPTY;
    }

    idx = st->q_tail;
    jana_vtd_copy_req(out_req, &st->queue[idx], st->queue[idx].valid);
    st->queue[idx].valid = false;
    st->q_tail = (idx + 1U) % JANA_XHCI_QUEUE_SLOTS;
    st->q_count -= 1U;
    if (st->completed_count < UINT32_MAX) {
        st->completed_count += 1U;
    }
    return JANA_OK;
}
