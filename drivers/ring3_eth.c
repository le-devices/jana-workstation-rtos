/**
 * @file ring3_eth.c
 * @brief Driver Ethernet Crítico em Partição Isolada Ring 3 via Intel VT-d (Anéis DMA Estáticos, TSN/PTP, Zero Heap, M5).
 * @req HLR-IO-001, HLR-SYS-003, HLR-SYS-006, HLR-SAFE-002
 * @llr LLR-ETH-001, LLR-ETH-002, LLR-ETH-003
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana/net_eth.h"

/*@
  requires \valid_read(cfg);
  assigns \nothing;
  ensures (\result == \true) <==> jana_eth_valid_config(cfg);
*/
static bool jana_eth_cfg_ok(const jana_eth_vtd_config_t *cfg)
{
    bool disjoint = false;

    if ((cfg->partition_id >= JANA_MAX_PARTITIONS) ||
        (cfg->partition_ring != JANA_RING3_USER) ||
        (cfg->iommu_domain_id == 0U) ||
        (cfg->iommu_domain_id > JANA_ETH_MAX_IOMMU_DOM) ||
        (cfg->pci_bdf == 0U) ||
        (cfg->vendor_id == 0U) ||
        (cfg->vendor_id == JANA_ETH_PCI_BAD_ID) ||
        (cfg->device_id == 0U) ||
        (cfg->device_id == JANA_ETH_PCI_BAD_ID) ||
        (!cfg->msix_enabled)) {
        return false;
    }

    if ((cfg->bar0_mmio_phys == 0ULL) ||
        (cfg->bar0_mmio_phys >= JANA_ETH_MAX_PHYS) ||
        ((cfg->bar0_mmio_phys & JANA_ETH_PAGE_MASK) != 0ULL) ||
        (cfg->bar0_mmio_size < JANA_ETH_MIN_BAR0_SIZE) ||
        (cfg->bar0_mmio_size > JANA_ETH_MAX_BAR0_SIZE)) {
        return false;
    }

    if ((cfg->dma_region_base == 0ULL) ||
        (cfg->dma_region_base >= JANA_ETH_MAX_PHYS) ||
        ((cfg->dma_region_base & JANA_ETH_PAGE_MASK) != 0ULL) ||
        (cfg->dma_region_size < JANA_ETH_MIN_DMA_SIZE) ||
        (cfg->dma_region_size > JANA_ETH_MAX_DMA_SIZE)) {
        return false;
    }

    disjoint = ((cfg->bar0_mmio_phys + cfg->bar0_mmio_size) <= cfg->dma_region_base) ||
               ((cfg->dma_region_base + cfg->dma_region_size) <= cfg->bar0_mmio_phys);
    if (!disjoint) {
        return false;
    }

    if ((cfg->qbv_cycle_ns == 0ULL) ||
        (cfg->qbv_cycle_ns > JANA_ETH_MAX_QBV_NS) ||
        (cfg->qbv_gate_open_ns >= cfg->qbv_gate_close_ns) ||
        (cfg->qbv_gate_close_ns > cfg->qbv_cycle_ns)) {
        return false;
    }

    return true;
}

/*@
  requires \valid_read(eth);
  assigns \nothing;
  ensures (\result == \true) <==> jana_eth_valid_state(eth);
*/
static bool jana_eth_state_ok(const jana_eth_state_t *eth)
{
    if ((!eth->initialized) ||
        (!eth->fail_operational) ||
        (!jana_eth_cfg_ok(&eth->config))) {
        return false;
    }

    if ((eth->tx_head >= JANA_ETH_RING_SLOTS) ||
        (eth->tx_tail >= JANA_ETH_RING_SLOTS) ||
        (eth->tx_count > JANA_ETH_RING_SLOTS) ||
        (eth->rx_head >= JANA_ETH_RING_SLOTS) ||
        (eth->rx_tail >= JANA_ETH_RING_SLOTS) ||
        (eth->rx_count > JANA_ETH_RING_SLOTS)) {
        return false;
    }

    return true;
}

/*@
  requires \valid(eth);
  assigns eth->tx_descs[0 .. JANA_ETH_RING_SLOTS - 1],
          eth->rx_descs[0 .. JANA_ETH_RING_SLOTS - 1],
          eth->tx_frames[0 .. JANA_ETH_RING_SLOTS - 1],
          eth->rx_frames[0 .. JANA_ETH_RING_SLOTS - 1];
*/
static void jana_eth_reset_rings(jana_eth_state_t *eth)
{
    uint32_t i = 0U;

    /*@
      loop invariant 0 <= i <= JANA_ETH_RING_SLOTS;
      loop assigns i,
                   eth->tx_descs[0 .. JANA_ETH_RING_SLOTS - 1],
                   eth->rx_descs[0 .. JANA_ETH_RING_SLOTS - 1],
                   eth->tx_frames[0 .. JANA_ETH_RING_SLOTS - 1],
                   eth->rx_frames[0 .. JANA_ETH_RING_SLOTS - 1];
      loop variant JANA_ETH_RING_SLOTS - i;
    */
    for (i = 0U; i < JANA_ETH_RING_SLOTS; i++) {
        eth->tx_descs[i].dma_phys_addr = 0ULL;
        eth->tx_descs[i].ptp_timestamp_ns = 0ULL;
        eth->tx_descs[i].frame_len = 0U;
        eth->tx_descs[i].seq = 0U;
        eth->tx_descs[i].vlan_pcp = 0U;
        eth->tx_descs[i].valid = false;
        eth->tx_descs[i].reserved0 = 0U;
        eth->tx_descs[i].reserved1 = 0U;
        eth->tx_descs[i].reserved2 = 0U;

        eth->rx_descs[i].dma_phys_addr = 0ULL;
        eth->rx_descs[i].ptp_timestamp_ns = 0ULL;
        eth->rx_descs[i].frame_len = 0U;
        eth->rx_descs[i].seq = 0U;
        eth->rx_descs[i].vlan_pcp = 0U;
        eth->rx_descs[i].valid = false;
        eth->rx_descs[i].reserved0 = 0U;
        eth->rx_descs[i].reserved1 = 0U;
        eth->rx_descs[i].reserved2 = 0U;

        eth->tx_frames[i].words[0] = 0ULL;
        eth->tx_frames[i].words[1] = 0ULL;
        eth->tx_frames[i].words[2] = 0ULL;
        eth->tx_frames[i].words[JANA_ETH_WORD_3] = 0ULL;

        eth->rx_frames[i].words[0] = 0ULL;
        eth->rx_frames[i].words[1] = 0ULL;
        eth->rx_frames[i].words[2] = 0ULL;
        eth->rx_frames[i].words[JANA_ETH_WORD_3] = 0ULL;
    }
}

/*@
  requires \valid(desc);
  requires \valid(slot);
  requires \valid_read(payload);
  requires \separated(desc, slot, payload);
  assigns *desc, *slot;
*/
static void jana_eth_write_slot(jana_eth_desc_t *desc,
                                jana_eth_payload_t *slot,
                                uint64_t dma_phys,
                                uint64_t ptp_ns,
                                uint32_t frame_len,
                                uint32_t seq,
                                uint8_t vlan_pcp,
                                const jana_eth_payload_t *payload)
{
    desc->dma_phys_addr = dma_phys;
    desc->ptp_timestamp_ns = ptp_ns;
    desc->frame_len = frame_len;
    desc->seq = seq;
    desc->vlan_pcp = vlan_pcp;
    desc->valid = true;
    desc->reserved0 = 0U;
    desc->reserved1 = 0U;
    desc->reserved2 = 0U;

    slot->words[0] = payload->words[0];
    slot->words[1] = payload->words[1];
    slot->words[2] = payload->words[2];
    slot->words[JANA_ETH_WORD_3] = payload->words[JANA_ETH_WORD_3];
}

/*@
  requires \valid(dst);
  requires \valid_read(src);
  requires jana_eth_valid_config(src);
  requires \separated(dst, src);
  assigns dst->bar0_mmio_phys,
          dst->bar0_mmio_size,
          dst->dma_region_base,
          dst->dma_region_size,
          dst->qbv_cycle_ns,
          dst->qbv_gate_open_ns,
          dst->qbv_gate_close_ns,
          dst->partition_id,
          dst->partition_ring,
          dst->iommu_domain_id,
          dst->pci_bdf,
          dst->vendor_id,
          dst->device_id,
          dst->msix_enabled,
          dst->tsn_ptp_enabled;
  ensures jana_eth_valid_config(dst);
*/
static void jana_eth_copy_cfg(jana_eth_vtd_config_t *dst, const jana_eth_vtd_config_t *src)
{
    dst->bar0_mmio_phys = src->bar0_mmio_phys;
    dst->bar0_mmio_size = src->bar0_mmio_size;
    dst->dma_region_base = src->dma_region_base;
    dst->dma_region_size = src->dma_region_size;
    dst->qbv_cycle_ns = src->qbv_cycle_ns;
    dst->qbv_gate_open_ns = src->qbv_gate_open_ns;
    dst->qbv_gate_close_ns = src->qbv_gate_close_ns;
    dst->partition_id = src->partition_id;
    dst->partition_ring = src->partition_ring;
    dst->iommu_domain_id = src->iommu_domain_id;
    dst->pci_bdf = src->pci_bdf;
    dst->vendor_id = src->vendor_id;
    dst->device_id = src->device_id;
    dst->msix_enabled = src->msix_enabled;
    dst->tsn_ptp_enabled = src->tsn_ptp_enabled;
}

/*@
  requires \valid(dst);
  requires \valid_read(src);
  requires \separated(dst, src);
  assigns dst->dma_phys_addr,
          dst->ptp_timestamp_ns,
          dst->frame_len,
          dst->seq,
          dst->vlan_pcp,
          dst->valid,
          dst->reserved0,
          dst->reserved1,
          dst->reserved2;
*/
static void jana_eth_copy_desc(jana_eth_desc_t *dst, const jana_eth_desc_t *src)
{
    dst->dma_phys_addr = src->dma_phys_addr;
    dst->ptp_timestamp_ns = src->ptp_timestamp_ns;
    dst->frame_len = src->frame_len;
    dst->seq = src->seq;
    dst->vlan_pcp = src->vlan_pcp;
    dst->valid = src->valid;
    dst->reserved0 = src->reserved0;
    dst->reserved1 = src->reserved1;
    dst->reserved2 = src->reserved2;
}

jana_status_t jana_eth_validate_config(const jana_eth_vtd_config_t *cfg)
{
    if (cfg == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_eth_cfg_ok(cfg)) {
        return JANA_ERR_INVALID_ARG;
    }

    return JANA_OK;
}

/*@
  requires \valid(eth);
  requires jana_eth_valid_config(&eth->config);
  assigns eth->last_tx_ptp_ns,
          eth->last_rx_ptp_ns,
          eth->tx_head,
          eth->tx_tail,
          eth->tx_count,
          eth->rx_head,
          eth->rx_tail,
          eth->rx_count,
          eth->tx_seq_next,
          eth->rx_seq_next,
          eth->linux_svm_up,
          eth->fail_operational,
          eth->reserved0,
          eth->initialized;
  ensures jana_eth_valid_state(eth);
  ensures eth->config.partition_ring == JANA_RING3_USER;
  ensures eth->fail_operational == \true;
*/
static void jana_eth_init_finalize(jana_eth_state_t *eth)
{
    eth->last_tx_ptp_ns = 0ULL;
    eth->last_rx_ptp_ns = 0ULL;
    eth->tx_head = 0U;
    eth->tx_tail = 0U;
    eth->tx_count = 0U;
    eth->rx_head = 0U;
    eth->rx_tail = 0U;
    eth->rx_count = 0U;
    eth->tx_seq_next = 1U;
    eth->rx_seq_next = 1U;
    eth->linux_svm_up = true;
    eth->fail_operational = true;
    eth->reserved0 = 0U;
    eth->initialized = true;
}

jana_status_t jana_eth_init(jana_eth_state_t *eth, const jana_eth_vtd_config_t *cfg)
{
    if ((eth == NULL) || (cfg == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_eth_cfg_ok(cfg)) {
        eth->initialized = false;
        return JANA_ERR_INVALID_ARG;
    }

    jana_eth_reset_rings(eth);
    jana_eth_copy_cfg(&eth->config, cfg);
    /*@ assert jana_eth_valid_config(&eth->config); */
    jana_eth_init_finalize(eth);
    return JANA_OK;
}

jana_status_t jana_eth_set_linux_status(jana_eth_state_t *eth, bool linux_svm_up)
{
    if (eth == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_eth_state_ok(eth)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    eth->linux_svm_up = linux_svm_up;
    return JANA_OK;
}

jana_status_t jana_eth_tx_enqueue(jana_eth_state_t *eth,
                                  uint64_t ptp_now_ns,
                                  uint64_t dma_offset,
                                  uint32_t frame_len,
                                  uint8_t vlan_pcp,
                                  const jana_eth_payload_t *payload)
{
    uint32_t idx = 0U;
    uint32_t seq = 0U;

    if ((eth == NULL) || (payload == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_eth_state_ok(eth)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if ((frame_len < JANA_ETH_MIN_FRAME_BYTES) ||
        (frame_len > JANA_ETH_MAX_FRAME_BYTES) ||
        (vlan_pcp > JANA_ETH_MAX_PCP) ||
        ((dma_offset & JANA_ETH_DMA_ALIGN_MASK) != 0ULL) ||
        (dma_offset > (eth->config.dma_region_size - (uint64_t)frame_len)) ||
        (ptp_now_ns < eth->last_tx_ptp_ns)) {
        return JANA_ERR_INVALID_ARG;
    }

    if (eth->config.tsn_ptp_enabled) {
        uint64_t phase = ptp_now_ns % eth->config.qbv_cycle_ns;
        if ((phase < eth->config.qbv_gate_open_ns) ||
            (phase >= eth->config.qbv_gate_close_ns)) {
            return JANA_ERR_DENIED;
        }
    }

    if (eth->tx_count >= JANA_ETH_RING_SLOTS) {
        return JANA_ERR_OVERFLOW;
    }

    idx = eth->tx_head;
    seq = eth->tx_seq_next;
    jana_eth_write_slot(&eth->tx_descs[idx],
                        &eth->tx_frames[idx],
                        eth->config.dma_region_base + dma_offset,
                        ptp_now_ns,
                        frame_len,
                        seq,
                        vlan_pcp,
                        payload);

    eth->tx_head = (idx + 1U) % JANA_ETH_RING_SLOTS;
    eth->tx_count += 1U;
    eth->last_tx_ptp_ns = ptp_now_ns;
    if (eth->tx_seq_next < UINT32_MAX) {
        eth->tx_seq_next += 1U;
    }
    return JANA_OK;
}

jana_status_t jana_eth_tx_complete(jana_eth_state_t *eth, jana_eth_desc_t *out_desc)
{
    uint32_t idx = 0U;

    if ((eth == NULL) || (out_desc == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_eth_state_ok(eth)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (eth->tx_count == 0U) {
        return JANA_ERR_EMPTY;
    }

    idx = eth->tx_tail;
    jana_eth_copy_desc(out_desc, &eth->tx_descs[idx]);
    eth->tx_descs[idx].valid = false;
    eth->tx_tail = (idx + 1U) % JANA_ETH_RING_SLOTS;
    eth->tx_count -= 1U;
    return JANA_OK;
}

jana_status_t jana_eth_rx_push(jana_eth_state_t *eth,
                               uint64_t ptp_rx_ns,
                               uint64_t dma_offset,
                               uint32_t frame_len,
                               uint8_t vlan_pcp,
                               const jana_eth_payload_t *payload)
{
    uint32_t idx = 0U;
    uint32_t seq = 0U;

    if ((eth == NULL) || (payload == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_eth_state_ok(eth)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if ((frame_len < JANA_ETH_MIN_FRAME_BYTES) ||
        (frame_len > JANA_ETH_MAX_FRAME_BYTES) ||
        (vlan_pcp > JANA_ETH_MAX_PCP) ||
        ((dma_offset & JANA_ETH_DMA_ALIGN_MASK) != 0ULL) ||
        (dma_offset > (eth->config.dma_region_size - (uint64_t)frame_len)) ||
        (ptp_rx_ns < eth->last_rx_ptp_ns)) {
        return JANA_ERR_INVALID_ARG;
    }

    if (eth->rx_count >= JANA_ETH_RING_SLOTS) {
        return JANA_ERR_OVERFLOW;
    }

    idx = eth->rx_head;
    seq = eth->rx_seq_next;
    jana_eth_write_slot(&eth->rx_descs[idx],
                        &eth->rx_frames[idx],
                        eth->config.dma_region_base + dma_offset,
                        ptp_rx_ns,
                        frame_len,
                        seq,
                        vlan_pcp,
                        payload);

    eth->rx_head = (idx + 1U) % JANA_ETH_RING_SLOTS;
    eth->rx_count += 1U;
    eth->last_rx_ptp_ns = ptp_rx_ns;
    if (eth->rx_seq_next < UINT32_MAX) {
        eth->rx_seq_next += 1U;
    }
    return JANA_OK;
}

jana_status_t jana_eth_rx_poll(jana_eth_state_t *eth,
                               jana_eth_desc_t *out_desc,
                               jana_eth_payload_t *out_payload)
{
    uint32_t idx = 0U;

    if ((eth == NULL) || (out_desc == NULL) || (out_payload == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_eth_state_ok(eth)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (eth->rx_count == 0U) {
        return JANA_ERR_EMPTY;
    }

    idx = eth->rx_tail;
    jana_eth_copy_desc(out_desc, &eth->rx_descs[idx]);
    out_payload->words[0] = eth->rx_frames[idx].words[0];
    out_payload->words[1] = eth->rx_frames[idx].words[1];
    out_payload->words[2] = eth->rx_frames[idx].words[2];
    out_payload->words[JANA_ETH_WORD_3] = eth->rx_frames[idx].words[JANA_ETH_WORD_3];
    eth->rx_descs[idx].valid = false;
    eth->rx_tail = (idx + 1U) % JANA_ETH_RING_SLOTS;
    eth->rx_count -= 1U;
    return JANA_OK;
}
