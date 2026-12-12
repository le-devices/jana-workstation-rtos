/**
 * @file space_part.h
 * @brief Gerenciador estático de particionamento espacial, PML4 W^X/NX e IPC por capacidades.
 * SPDX-License-Identifier: Apache-2.0
 * @req HLR-SYS-006, HLR-TSP-SPACE-003, HLR-TSP-SPACE-004, HLR-TSP-SPACE-006, HLR-SAFE-002
 * @llr LLR-SPACE-001, LLR-SPACE-002, LLR-SPACE-003, LLR-SPACE-004
 */
#ifndef JANA_SPACE_PART_H
#define JANA_SPACE_PART_H

#include "jana/tsp_sched.h"

#define JANA_PAGE_SIZE           4096ULL
#define JANA_PAGE_MASK           0xFFFULL
#define JANA_SPACE_MIN_USER_ADDR 0x00400000ULL
#define JANA_SPACE_MAX_PHYS_ADDR 0x40000000ULL
#define JANA_MAX_IPC_CHANNELS    16U

#define JANA_RING0_KERNEL        0U
#define JANA_RING3_USER          3U

#define JANA_PTE_PRESENT         0x0000000000000001ULL
#define JANA_PTE_WRITABLE        0x0000000000000002ULL
#define JANA_PTE_USER            0x0000000000000004ULL
#define JANA_PTE_NX              0x8000000000000000ULL

#define JANA_CAP_READ            1U
#define JANA_CAP_WRITE           2U
#define JANA_CAP_TELEMETRY_RO    4U
#define JANA_CAP_ALL_MASK        7U

typedef struct {
    uint64_t base_addr;
    uint64_t size_bytes;
} jana_mem_region_t;

typedef struct {
    jana_mem_region_t code_region;
    jana_mem_region_t data_region;
    jana_mem_region_t stack_region;
    uint64_t pml4_phys_addr;
    uint32_t partition_id;
    uint32_t ring;
} jana_partition_space_cfg_t;

typedef struct {
    uint32_t channel_id;
    uint32_t sender_partition_id;
    uint32_t receiver_partition_id;
    uint32_t rights;
} jana_ipc_cap_t;

typedef struct {
    jana_partition_space_cfg_t partitions[JANA_MAX_PARTITIONS];
    jana_ipc_cap_t caps[JANA_MAX_IPC_CHANNELS];
    uint32_t num_partitions;
    uint32_t num_caps;
} jana_space_config_t;

typedef struct {
    jana_space_config_t config;
    uint64_t active_cr3;
    uint32_t active_partition_id;
    uint32_t context_switch_count;
    uint32_t tlb_flush_count;
    uint32_t reg_scrub_count;
    bool initialized;
} jana_space_state_t;

/*@
  predicate jana_space_region_valid_bounds(integer base_addr, integer size_bytes) =
    (base_addr >= JANA_SPACE_MIN_USER_ADDR) &&
    (size_bytes >= JANA_PAGE_SIZE) &&
    (size_bytes <= JANA_SPACE_MAX_PHYS_ADDR) &&
    (base_addr <= JANA_SPACE_MAX_PHYS_ADDR - size_bytes) &&
    ((base_addr & (integer)JANA_PAGE_MASK) == 0) &&
    ((size_bytes & (integer)JANA_PAGE_MASK) == 0);

  predicate jana_space_pair_disjoint_only(integer base_a, integer size_a,
                                          integer base_b, integer size_b) =
    (base_a + size_a <= base_b) || (base_b + size_b <= base_a);

  predicate jana_space_pair_disjoint_logic(integer base_a, integer size_a,
                                           integer base_b, integer size_b) =
    jana_space_region_valid_bounds(base_a, size_a) &&
    jana_space_region_valid_bounds(base_b, size_b) &&
    jana_space_pair_disjoint_only(base_a, size_a, base_b, size_b);

  predicate jana_space_part_valid{L}(jana_partition_space_cfg_t *p, integer expected_id) =
    \valid_read(p) &&
    (p->partition_id == expected_id) &&
    (p->ring == JANA_RING3_USER) &&
    (p->pml4_phys_addr >= JANA_SPACE_MIN_USER_ADDR) &&
    (p->pml4_phys_addr <= JANA_SPACE_MAX_PHYS_ADDR - JANA_PAGE_SIZE) &&
    ((p->pml4_phys_addr & (integer)JANA_PAGE_MASK) == 0) &&
    jana_space_pair_disjoint_logic(p->code_region.base_addr, p->code_region.size_bytes,
                                   p->data_region.base_addr, p->data_region.size_bytes) &&
    jana_space_pair_disjoint_logic(p->code_region.base_addr, p->code_region.size_bytes,
                                   p->stack_region.base_addr, p->stack_region.size_bytes) &&
    jana_space_pair_disjoint_logic(p->data_region.base_addr, p->data_region.size_bytes,
                                   p->stack_region.base_addr, p->stack_region.size_bytes);

  predicate jana_space_parts_isolated{L}(jana_partition_space_cfg_t *pa,
                                         jana_partition_space_cfg_t *pb) =
    (pa->pml4_phys_addr != pb->pml4_phys_addr) &&
    jana_space_pair_disjoint_only(pa->code_region.base_addr, pa->code_region.size_bytes,
                                  pb->code_region.base_addr, pb->code_region.size_bytes) &&
    jana_space_pair_disjoint_only(pa->code_region.base_addr, pa->code_region.size_bytes,
                                  pb->data_region.base_addr, pb->data_region.size_bytes) &&
    jana_space_pair_disjoint_only(pa->code_region.base_addr, pa->code_region.size_bytes,
                                  pb->stack_region.base_addr, pb->stack_region.size_bytes) &&
    jana_space_pair_disjoint_only(pa->data_region.base_addr, pa->data_region.size_bytes,
                                  pb->code_region.base_addr, pb->code_region.size_bytes) &&
    jana_space_pair_disjoint_only(pa->data_region.base_addr, pa->data_region.size_bytes,
                                  pb->data_region.base_addr, pb->data_region.size_bytes) &&
    jana_space_pair_disjoint_only(pa->data_region.base_addr, pa->data_region.size_bytes,
                                  pb->stack_region.base_addr, pb->stack_region.size_bytes) &&
    jana_space_pair_disjoint_only(pa->stack_region.base_addr, pa->stack_region.size_bytes,
                                  pb->code_region.base_addr, pb->code_region.size_bytes) &&
    jana_space_pair_disjoint_only(pa->stack_region.base_addr, pa->stack_region.size_bytes,
                                  pb->data_region.base_addr, pb->data_region.size_bytes) &&
    jana_space_pair_disjoint_only(pa->stack_region.base_addr, pa->stack_region.size_bytes,
                                  pb->stack_region.base_addr, pb->stack_region.size_bytes);

  predicate jana_space_cap_valid{L}(jana_ipc_cap_t *c, integer n_parts) =
    \valid_read(c) &&
    (c->sender_partition_id < n_parts) &&
    (c->receiver_partition_id < n_parts) &&
    (c->sender_partition_id != c->receiver_partition_id) &&
    (1 <= c->rights <= JANA_CAP_ALL_MASK);

  predicate jana_space_cfg_header_valid{L}(jana_space_config_t *cfg) =
    \valid_read(cfg) &&
    (1 <= cfg->num_partitions <= JANA_MAX_PARTITIONS) &&
    (cfg->num_caps <= JANA_MAX_IPC_CHANNELS);

  predicate jana_space_part_isolated_from_all{L}(jana_space_config_t *cfg, integer i) =
    (i >= cfg->num_partitions) ||
    (\forall integer j; 0 <= j < cfg->num_partitions && j != i ==>
      jana_space_parts_isolated(&cfg->partitions[i], &cfg->partitions[j]));

  predicate jana_space_all_parts_valid{L}(jana_space_config_t *cfg) =
    \forall integer i; 0 <= i < cfg->num_partitions ==>
      jana_space_part_valid(&cfg->partitions[i], i);

  predicate jana_space_all_parts_isolated{L}(jana_space_config_t *cfg) =
    jana_space_part_isolated_from_all(cfg, 0) &&
    jana_space_part_isolated_from_all(cfg, 1) &&
    jana_space_part_isolated_from_all(cfg, 2) &&
    jana_space_part_isolated_from_all(cfg, 3) &&
    jana_space_part_isolated_from_all(cfg, 4) &&
    jana_space_part_isolated_from_all(cfg, 5) &&
    jana_space_part_isolated_from_all(cfg, 6) &&
    jana_space_part_isolated_from_all(cfg, 7);

  predicate jana_space_all_caps_valid{L}(jana_space_config_t *cfg) =
    \forall integer k; 0 <= k < cfg->num_caps ==>
      jana_space_cap_valid(&cfg->caps[k], cfg->num_partitions);

  predicate jana_space_valid_config{L}(jana_space_config_t *cfg) =
    jana_space_cfg_header_valid(cfg) &&
    jana_space_all_parts_valid(cfg) &&
    jana_space_all_parts_isolated(cfg) &&
    jana_space_all_caps_valid(cfg);

  predicate jana_space_valid_state{L}(jana_space_state_t *st) =
    \valid_read(st) &&
    (st->initialized == \true) &&
    jana_space_valid_config(&st->config) &&
    (st->active_partition_id < st->config.num_partitions) &&
    (st->active_cr3 == st->config.partitions[st->active_partition_id].pml4_phys_addr);
*/

/*@
  assigns \nothing;
  ensures (\result == \true) <==>
    ((size_a > 0) && (size_b > 0) &&
     (base_a <= UINT64_MAX - size_a) &&
     (base_b <= UINT64_MAX - size_b) &&
     ((base_a + size_a <= base_b) || (base_b + size_b <= base_a)));
*/
bool jana_space_regions_disjoint(uint64_t base_a,
                                 uint64_t size_a,
                                 uint64_t base_b,
                                 uint64_t size_b);

/*@
  requires (out_pte == \null) || \valid(out_pte);
  behavior null_ptr:
    assumes out_pte == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior bad_args:
    assumes (out_pte != \null) &&
            (((writable == \true) && (executable == \true)) ||
             ((phys_addr & (integer)JANA_PAGE_MASK) != 0) ||
             (phys_addr >= JANA_SPACE_MAX_PHYS_ADDR));
    assigns \nothing;
    ensures \result == JANA_ERR_INVALID_ARG;
  behavior ok_pte:
    assumes (out_pte != \null) &&
            !((writable == \true) && (executable == \true)) &&
            ((phys_addr & (integer)JANA_PAGE_MASK) == 0) &&
            (phys_addr < JANA_SPACE_MAX_PHYS_ADDR);
    assigns *out_pte;
    ensures \result == JANA_OK;
    ensures ((*out_pte & (integer)JANA_PTE_PRESENT) != 0);
    ensures (executable == \true) ==> ((*out_pte & (integer)JANA_PTE_NX) == 0);
    ensures (executable == \false) ==> ((*out_pte & (integer)JANA_PTE_NX) != 0);
    ensures (writable == \true) ==> ((*out_pte & (integer)JANA_PTE_WRITABLE) != 0);
    ensures (writable == \false) ==> ((*out_pte & (integer)JANA_PTE_WRITABLE) == 0);
    ensures (user_accessible == \true) ==> ((*out_pte & (integer)JANA_PTE_USER) != 0);
    ensures (user_accessible == \false) ==> ((*out_pte & (integer)JANA_PTE_USER) == 0);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_space_make_pte(uint64_t phys_addr,
                                  bool writable,
                                  bool executable,
                                  bool user_accessible,
                                  uint64_t *out_pte);

/*@
  requires (cfg == \null) || \valid_read(cfg);
  assigns \nothing;
  behavior null_cfg:
    assumes cfg == \null;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (cfg != \null) && \valid_read(cfg);
    ensures (\result == JANA_OK) <==> jana_space_valid_config(cfg);
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_space_validate_config(const jana_space_config_t *cfg);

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
    ensures (\result == JANA_OK) ==> jana_space_valid_state(st);
    ensures (\result == JANA_OK) ==> (st->active_partition_id == 0);
    ensures (\result == JANA_OK) ==> (st->active_cr3 == \old(cfg->partitions[0].pml4_phys_addr));
    ensures (\result == JANA_OK) ==> (st->context_switch_count == 0);
    ensures (\result == JANA_OK) ==> (st->tlb_flush_count == 0);
    ensures (\result == JANA_OK) ==> (st->reg_scrub_count == 0);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_space_init(jana_space_state_t *st, const jana_space_config_t *cfg);

/*@
  requires (st == \null) || \valid(st);
  requires (out_next_cr3 == \null) || \valid(out_next_cr3);
  requires (out_scrub_required == \null) || \valid(out_scrub_required);
  requires (st != \null) && (out_next_cr3 != \null) ==> \separated(st, out_next_cr3);
  requires (st != \null) && (out_scrub_required != \null) ==> \separated(st, out_scrub_required);
  requires (out_next_cr3 != \null) && (out_scrub_required != \null) ==>
    \separated(out_next_cr3, out_scrub_required);
  behavior null_args:
    assumes (st == \null) || (out_next_cr3 == \null) || (out_scrub_required == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (st != \null) && (out_next_cr3 != \null) && (out_scrub_required != \null);
    assigns st->active_cr3,
            st->active_partition_id,
            st->context_switch_count,
            st->tlb_flush_count,
            st->reg_scrub_count,
            *out_next_cr3,
            *out_scrub_required;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> jana_space_valid_state(st);
    ensures (\result == JANA_OK) ==> (st->active_partition_id == target_partition_id);
    ensures (\result == JANA_OK) ==>
            (*out_next_cr3 == st->config.partitions[target_partition_id].pml4_phys_addr);
    ensures (\result == JANA_OK) ==>
            (*out_next_cr3 == st->active_cr3);
    ensures (\result == JANA_OK) && (target_partition_id != \old(st->active_partition_id)) ==>
            (*out_scrub_required == \true);
    ensures (\result == JANA_OK) && (target_partition_id == \old(st->active_partition_id)) ==>
            (*out_scrub_required == \false);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_space_switch_partition(jana_space_state_t *st,
                                          uint32_t target_partition_id,
                                          uint64_t *out_next_cr3,
                                          bool *out_scrub_required);

/*@
  requires (st == \null) || \valid_read(st);
  requires (out_allowed == \null) || \valid(out_allowed);
  requires (st != \null) && (out_allowed != \null) ==> \separated(st, out_allowed);
  behavior null_args:
    assumes (st == \null) || (out_allowed == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (st != \null) && (out_allowed != \null);
    assigns *out_allowed;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> jana_space_valid_state(st);
    ensures (\result == JANA_OK) ==>
      ((*out_allowed == \true) <==>
       ((src_part != dst_part) &&
        (req_rights != 0) &&
        (\exists integer k; 0 <= k < st->config.num_caps &&
          (st->config.caps[k].sender_partition_id == src_part) &&
          (st->config.caps[k].receiver_partition_id == dst_part) &&
          ((st->config.caps[k].rights & req_rights) == req_rights))));
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_space_check_ipc_cap(const jana_space_state_t *st,
                                       uint32_t src_part,
                                       uint32_t dst_part,
                                       uint32_t req_rights,
                                       bool *out_allowed);

#endif /* JANA_SPACE_PART_H */
