/**
 * @file net_eth.h
 * @brief Driver Ethernet Crítico Dedicado em Ring 3 via Intel VT-d (Anéis DMA Estáticos, TSN/PTP, Zero Heap, M5).
 * @req HLR-IO-001, HLR-SYS-003, HLR-SYS-006, HLR-SAFE-002
 * @llr LLR-ETH-001, LLR-ETH-002, LLR-ETH-003
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_NET_ETH_H
#define JANA_NET_ETH_H

#include "jana/space_part.h"

#define JANA_ETH_RING_SLOTS       16U
#define JANA_ETH_FRAME_WORDS      4U
#define JANA_ETH_WORD_3           3U
#define JANA_ETH_MIN_BAR0_SIZE    4096ULL
#define JANA_ETH_MAX_BAR0_SIZE    0x01000000ULL
#define JANA_ETH_MIN_DMA_SIZE     65536ULL
#define JANA_ETH_MAX_DMA_SIZE     0x04000000ULL
#define JANA_ETH_MAX_PHYS         0x1000000000ULL
#define JANA_ETH_PAGE_MASK        0xFFFULL
#define JANA_ETH_DMA_ALIGN_MASK   63ULL
#define JANA_ETH_MIN_FRAME_BYTES  64U
#define JANA_ETH_MAX_FRAME_BYTES  1518U
#define JANA_ETH_MAX_PCP          7U
#define JANA_ETH_MAX_IOMMU_DOM    64U
#define JANA_ETH_MAX_QBV_NS       1000000000ULL
#define JANA_ETH_PCI_BAD_ID       0xFFFFU

typedef struct {
    uint64_t words[JANA_ETH_FRAME_WORDS];
} jana_eth_payload_t;

typedef struct {
    uint64_t bar0_mmio_phys;
    uint64_t bar0_mmio_size;
    uint64_t dma_region_base;
    uint64_t dma_region_size;
    uint64_t qbv_cycle_ns;
    uint64_t qbv_gate_open_ns;
    uint64_t qbv_gate_close_ns;
    uint32_t partition_id;
    uint32_t partition_ring;
    uint32_t iommu_domain_id;
    uint16_t pci_bdf;
    uint16_t vendor_id;
    uint16_t device_id;
    bool msix_enabled;
    bool tsn_ptp_enabled;
} jana_eth_vtd_config_t;

typedef struct {
    uint64_t dma_phys_addr;
    uint64_t ptp_timestamp_ns;
    uint32_t frame_len;
    uint32_t seq;
    uint8_t vlan_pcp;
    bool valid;
    uint8_t reserved0;
    uint8_t reserved1;
    uint32_t reserved2;
} jana_eth_desc_t;

typedef struct {
    jana_eth_vtd_config_t config;
    jana_eth_desc_t tx_descs[JANA_ETH_RING_SLOTS];
    jana_eth_desc_t rx_descs[JANA_ETH_RING_SLOTS];
    jana_eth_payload_t tx_frames[JANA_ETH_RING_SLOTS];
    jana_eth_payload_t rx_frames[JANA_ETH_RING_SLOTS];
    uint64_t last_tx_ptp_ns;
    uint64_t last_rx_ptp_ns;
    uint32_t tx_head;
    uint32_t tx_tail;
    uint32_t tx_count;
    uint32_t rx_head;
    uint32_t rx_tail;
    uint32_t rx_count;
    uint32_t tx_seq_next;
    uint32_t rx_seq_next;
    bool linux_svm_up;
    bool fail_operational;
    bool initialized;
    uint8_t reserved0;
} jana_eth_state_t;

/*@
  predicate jana_eth_valid_config{L}(jana_eth_vtd_config_t *cfg) =
    \valid_read(cfg) &&
    (cfg->partition_id < JANA_MAX_PARTITIONS) &&
    (cfg->partition_ring == JANA_RING3_USER) &&
    (1 <= cfg->iommu_domain_id <= JANA_ETH_MAX_IOMMU_DOM) &&
    (cfg->pci_bdf != 0U) &&
    (cfg->vendor_id != 0U) && (cfg->vendor_id != JANA_ETH_PCI_BAD_ID) &&
    (cfg->device_id != 0U) && (cfg->device_id != JANA_ETH_PCI_BAD_ID) &&
    (cfg->msix_enabled == \true) &&
    (cfg->bar0_mmio_phys != 0ULL) &&
    (cfg->bar0_mmio_phys < JANA_ETH_MAX_PHYS) &&
    ((cfg->bar0_mmio_phys & JANA_ETH_PAGE_MASK) == 0ULL) &&
    (JANA_ETH_MIN_BAR0_SIZE <= cfg->bar0_mmio_size <= JANA_ETH_MAX_BAR0_SIZE) &&
    (cfg->dma_region_base != 0ULL) &&
    (cfg->dma_region_base < JANA_ETH_MAX_PHYS) &&
    ((cfg->dma_region_base & JANA_ETH_PAGE_MASK) == 0ULL) &&
    (JANA_ETH_MIN_DMA_SIZE <= cfg->dma_region_size <= JANA_ETH_MAX_DMA_SIZE) &&
    (((cfg->bar0_mmio_phys + cfg->bar0_mmio_size) <= cfg->dma_region_base) ||
     ((cfg->dma_region_base + cfg->dma_region_size) <= cfg->bar0_mmio_phys)) &&
    (1ULL <= cfg->qbv_cycle_ns <= JANA_ETH_MAX_QBV_NS) &&
    (cfg->qbv_gate_open_ns < cfg->qbv_gate_close_ns) &&
    (cfg->qbv_gate_close_ns <= cfg->qbv_cycle_ns);

  predicate jana_eth_valid_state{L}(jana_eth_state_t *eth) =
    \valid_read(eth) &&
    (eth->initialized == \true) &&
    (eth->fail_operational == \true) &&
    jana_eth_valid_config(&eth->config) &&
    (eth->tx_head < JANA_ETH_RING_SLOTS) &&
    (eth->tx_tail < JANA_ETH_RING_SLOTS) &&
    (eth->tx_count <= JANA_ETH_RING_SLOTS) &&
    (eth->rx_head < JANA_ETH_RING_SLOTS) &&
    (eth->rx_tail < JANA_ETH_RING_SLOTS) &&
    (eth->rx_count <= JANA_ETH_RING_SLOTS);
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
    ensures (\result == JANA_OK) <==> jana_eth_valid_config(cfg);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_eth_validate_config(const jana_eth_vtd_config_t *cfg);

/*@
  requires (eth == \null) || \valid(eth);
  requires (cfg == \null) || \valid_read(cfg);
  requires (eth != \null) && (cfg != \null) ==> \separated(eth, cfg);
  behavior null_args:
    assumes (eth == \null) || (cfg == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (eth != \null) && (cfg != \null);
    assigns *eth;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_ERR_INVALID_ARG) ==> (eth->initialized == \false);
    ensures (\result == JANA_OK) ==> jana_eth_valid_state(eth);
    ensures (\result == JANA_OK) ==> (eth->config.partition_ring == JANA_RING3_USER);
    ensures (\result == JANA_OK) ==> (eth->fail_operational == \true);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_eth_init(jana_eth_state_t *eth, const jana_eth_vtd_config_t *cfg);

/*@
  requires (eth == \null) || \valid(eth);
  behavior null_ptr:
    assumes eth == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes eth != \null;
    assigns eth->linux_svm_up;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED);
    ensures (\result == JANA_OK) ==> jana_eth_valid_state(eth);
    ensures (\result == JANA_OK) ==> (eth->linux_svm_up == linux_svm_up);
    ensures (\result == JANA_OK) ==> (eth->fail_operational == \true);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_eth_set_linux_status(jana_eth_state_t *eth, bool linux_svm_up);

/*@
  requires (eth == \null) || \valid(eth);
  requires (payload == \null) || \valid_read(payload);
  requires (eth != \null) && (payload != \null) ==> \separated(eth, payload);
  behavior null_args:
    assumes (eth == \null) || (payload == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (eth != \null) && (payload != \null);
    assigns eth->tx_descs[0 .. JANA_ETH_RING_SLOTS - 1],
            eth->tx_frames[0 .. JANA_ETH_RING_SLOTS - 1],
            eth->tx_head,
            eth->tx_count,
            eth->last_tx_ptp_ns,
            eth->tx_seq_next;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_INVALID_ARG) ||
            (\result == JANA_ERR_DENIED) ||
            (\result == JANA_ERR_OVERFLOW);
    ensures (\result == JANA_OK) ==> jana_eth_valid_state(eth);
    ensures (\result == JANA_OK) ==> (eth->last_tx_ptp_ns == ptp_now_ns);
    ensures (\result == JANA_OK) ==> (eth->tx_count == \old(eth->tx_count) + 1);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_eth_tx_enqueue(jana_eth_state_t *eth,
                                  uint64_t ptp_now_ns,
                                  uint64_t dma_offset,
                                  uint32_t frame_len,
                                  uint8_t vlan_pcp,
                                  const jana_eth_payload_t *payload);

/*@
  requires (eth == \null) || \valid(eth);
  requires (out_desc == \null) || \valid(out_desc);
  requires (eth != \null) && (out_desc != \null) ==> \separated(eth, out_desc);
  behavior null_args:
    assumes (eth == \null) || (out_desc == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (eth != \null) && (out_desc != \null);
    assigns eth->tx_descs[0 .. JANA_ETH_RING_SLOTS - 1].valid,
            eth->tx_tail,
            eth->tx_count,
            *out_desc;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED) || (\result == JANA_ERR_EMPTY);
    ensures (\result == JANA_OK) ==> jana_eth_valid_state(eth);
    ensures (\result == JANA_OK) ==> (eth->tx_count == \old(eth->tx_count) - 1);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_eth_tx_complete(jana_eth_state_t *eth, jana_eth_desc_t *out_desc);

/*@
  requires (eth == \null) || \valid(eth);
  requires (payload == \null) || \valid_read(payload);
  requires (eth != \null) && (payload != \null) ==> \separated(eth, payload);
  behavior null_args:
    assumes (eth == \null) || (payload == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (eth != \null) && (payload != \null);
    assigns eth->rx_descs[0 .. JANA_ETH_RING_SLOTS - 1],
            eth->rx_frames[0 .. JANA_ETH_RING_SLOTS - 1],
            eth->rx_head,
            eth->rx_count,
            eth->last_rx_ptp_ns,
            eth->rx_seq_next;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_INVALID_ARG) ||
            (\result == JANA_ERR_OVERFLOW);
    ensures (\result == JANA_OK) ==> jana_eth_valid_state(eth);
    ensures (\result == JANA_OK) ==> (eth->last_rx_ptp_ns == ptp_rx_ns);
    ensures (\result == JANA_OK) ==> (eth->rx_count == \old(eth->rx_count) + 1);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_eth_rx_push(jana_eth_state_t *eth,
                               uint64_t ptp_rx_ns,
                               uint64_t dma_offset,
                               uint32_t frame_len,
                               uint8_t vlan_pcp,
                               const jana_eth_payload_t *payload);

/*@
  requires (eth == \null) || \valid(eth);
  requires (out_desc == \null) || \valid(out_desc);
  requires (out_payload == \null) || \valid(out_payload);
  requires (eth != \null) && (out_desc != \null) ==> \separated(eth, out_desc);
  requires (eth != \null) && (out_payload != \null) ==> \separated(eth, out_payload);
  requires (out_desc != \null) && (out_payload != \null) ==> \separated(out_desc, out_payload);
  behavior null_args:
    assumes (eth == \null) || (out_desc == \null) || (out_payload == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (eth != \null) && (out_desc != \null) && (out_payload != \null);
    assigns eth->rx_descs[0 .. JANA_ETH_RING_SLOTS - 1].valid,
            eth->rx_tail,
            eth->rx_count,
            *out_desc,
            *out_payload;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED) || (\result == JANA_ERR_EMPTY);
    ensures (\result == JANA_OK) ==> jana_eth_valid_state(eth);
    ensures (\result == JANA_OK) ==> (eth->rx_count == \old(eth->rx_count) - 1);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_eth_rx_poll(jana_eth_state_t *eth,
                               jana_eth_desc_t *out_desc,
                               jana_eth_payload_t *out_payload);

#endif /* JANA_NET_ETH_H */
