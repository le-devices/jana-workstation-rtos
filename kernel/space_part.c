/**
 * @file space_part.c
 * @brief Implementação verificada de particionamento espacial, PML4 W^X e capacidades IPC.
 * SPDX-License-Identifier: Apache-2.0
 * @req HLR-SYS-006, HLR-TSP-SPACE-003, HLR-TSP-SPACE-004, HLR-TSP-SPACE-006, HLR-SAFE-002
 * @llr LLR-SPACE-001, LLR-SPACE-002, LLR-SPACE-003, LLR-SPACE-004
 */
#include "jana/space_part.h"

#define JANA_SPACE_PART_3 3U
#define JANA_SPACE_PART_4 4U
#define JANA_SPACE_PART_5 5U
#define JANA_SPACE_PART_6 6U
#define JANA_SPACE_PART_7 7U

/*@
  assigns \nothing;
  ensures (\result == \true) <==>
    jana_space_region_valid_bounds(base_addr, size_bytes);
*/
static bool jana_space_valid_region(uint64_t base_addr, uint64_t size_bytes)
{
    if ((base_addr < JANA_SPACE_MIN_USER_ADDR) ||
        (size_bytes < JANA_PAGE_SIZE) ||
        (size_bytes > JANA_SPACE_MAX_PHYS_ADDR)) {
        return false;
    }

    if (base_addr > (JANA_SPACE_MAX_PHYS_ADDR - size_bytes)) {
        return false;
    }

    if (((base_addr & JANA_PAGE_MASK) != 0ULL) ||
        ((size_bytes & JANA_PAGE_MASK) != 0ULL)) {
        return false;
    }

    return true;
}

/*@
  requires \valid_read(pa);
  requires \valid_read(pb);
  requires jana_space_region_valid_bounds(pa->code_region.base_addr, pa->code_region.size_bytes);
  requires jana_space_region_valid_bounds(pa->data_region.base_addr, pa->data_region.size_bytes);
  requires jana_space_region_valid_bounds(pa->stack_region.base_addr, pa->stack_region.size_bytes);
  requires jana_space_region_valid_bounds(pb->code_region.base_addr, pb->code_region.size_bytes);
  requires jana_space_region_valid_bounds(pb->data_region.base_addr, pb->data_region.size_bytes);
  requires jana_space_region_valid_bounds(pb->stack_region.base_addr, pb->stack_region.size_bytes);
  assigns \nothing;
  ensures (\result == \true) <==> jana_space_parts_isolated(pa, pb);
*/
static bool jana_space_pair_disjoint_ok(const jana_partition_space_cfg_t *pa,
                                        const jana_partition_space_cfg_t *pb)
{
    if (pa->pml4_phys_addr == pb->pml4_phys_addr) {
        return false;
    }

    if (!jana_space_regions_disjoint(pa->code_region.base_addr, pa->code_region.size_bytes,
                                     pb->code_region.base_addr, pb->code_region.size_bytes) ||
        !jana_space_regions_disjoint(pa->code_region.base_addr, pa->code_region.size_bytes,
                                     pb->data_region.base_addr, pb->data_region.size_bytes) ||
        !jana_space_regions_disjoint(pa->code_region.base_addr, pa->code_region.size_bytes,
                                     pb->stack_region.base_addr, pb->stack_region.size_bytes)) {
        return false;
    }

    if (!jana_space_regions_disjoint(pa->data_region.base_addr, pa->data_region.size_bytes,
                                     pb->code_region.base_addr, pb->code_region.size_bytes) ||
        !jana_space_regions_disjoint(pa->data_region.base_addr, pa->data_region.size_bytes,
                                     pb->data_region.base_addr, pb->data_region.size_bytes) ||
        !jana_space_regions_disjoint(pa->data_region.base_addr, pa->data_region.size_bytes,
                                     pb->stack_region.base_addr, pb->stack_region.size_bytes)) {
        return false;
    }

    if (!jana_space_regions_disjoint(pa->stack_region.base_addr, pa->stack_region.size_bytes,
                                     pb->code_region.base_addr, pb->code_region.size_bytes) ||
        !jana_space_regions_disjoint(pa->stack_region.base_addr, pa->stack_region.size_bytes,
                                     pb->data_region.base_addr, pb->data_region.size_bytes) ||
        !jana_space_regions_disjoint(pa->stack_region.base_addr, pa->stack_region.size_bytes,
                                     pb->stack_region.base_addr, pb->stack_region.size_bytes)) {
        return false;
    }

    return true;
}

/*@
  requires \valid_read(p);
  assigns \nothing;
  ensures (\result == \true) <==> jana_space_part_valid(p, expected_id);
*/
static bool jana_space_validate_partition(const jana_partition_space_cfg_t *p,
                                          uint32_t expected_id)
{
    if ((p->partition_id != expected_id) || (p->ring != JANA_RING3_USER)) {
        return false;
    }

    if ((p->pml4_phys_addr < JANA_SPACE_MIN_USER_ADDR) ||
        (p->pml4_phys_addr > (JANA_SPACE_MAX_PHYS_ADDR - JANA_PAGE_SIZE)) ||
        ((p->pml4_phys_addr & JANA_PAGE_MASK) != 0ULL)) {
        return false;
    }

    if (!jana_space_valid_region(p->code_region.base_addr, p->code_region.size_bytes) ||
        !jana_space_valid_region(p->data_region.base_addr, p->data_region.size_bytes) ||
        !jana_space_valid_region(p->stack_region.base_addr, p->stack_region.size_bytes)) {
        return false;
    }

    if (!jana_space_regions_disjoint(p->code_region.base_addr, p->code_region.size_bytes,
                                     p->data_region.base_addr, p->data_region.size_bytes) ||
        !jana_space_regions_disjoint(p->code_region.base_addr, p->code_region.size_bytes,
                                     p->stack_region.base_addr, p->stack_region.size_bytes) ||
        !jana_space_regions_disjoint(p->data_region.base_addr, p->data_region.size_bytes,
                                     p->stack_region.base_addr, p->stack_region.size_bytes)) {
        return false;
    }

    return true;
}

/*@
  requires \valid_read(cfg);
  requires jana_space_cfg_header_valid(cfg);
  assigns \nothing;
  ensures (\result == \true) <==> jana_space_all_parts_valid(cfg);
*/
static bool jana_space_check_all_parts_valid(const jana_space_config_t *cfg)
{
    uint32_t i = 0U;

    /*@
      loop invariant 0 <= i <= cfg->num_partitions;
      loop invariant \forall integer a; 0 <= a < i ==>
        jana_space_part_valid(&cfg->partitions[a], a);
      loop assigns i;
      loop variant cfg->num_partitions - i;
    */
    for (i = 0U; i < cfg->num_partitions; i++) {
        if (!jana_space_validate_partition(&cfg->partitions[i], i)) {
            return false;
        }
    }

    return true;
}

/*@
  requires \valid_read(cfg);
  requires jana_space_cfg_header_valid(cfg);
  requires jana_space_all_parts_valid(cfg);
  requires 0 <= idx < JANA_MAX_PARTITIONS;
  assigns \nothing;
  ensures (\result == \true) <==> jana_space_part_isolated_from_all(cfg, idx);
*/
static bool jana_space_check_part_isolated(const jana_space_config_t *cfg, uint32_t idx)
{
    uint32_t j = 0U;

    if (idx >= cfg->num_partitions) {
        return true;
    }

    /*@
      loop invariant 0 <= j <= cfg->num_partitions;
      loop invariant \forall integer b; 0 <= b < j && b != idx ==>
        jana_space_parts_isolated(&cfg->partitions[idx], &cfg->partitions[b]);
      loop assigns j;
      loop variant cfg->num_partitions - j;
    */
    for (j = 0U; j < cfg->num_partitions; j++) {
        if ((idx != j) &&
            !jana_space_pair_disjoint_ok(&cfg->partitions[idx], &cfg->partitions[j])) {
            return false;
        }
    }

    return true;
}

/*@
  requires \valid_read(cfg);
  requires jana_space_cfg_header_valid(cfg);
  requires jana_space_all_parts_valid(cfg);
  assigns \nothing;
  ensures (\result == \true) <==> jana_space_all_parts_isolated(cfg);
*/
static bool jana_space_check_all_isolated(const jana_space_config_t *cfg)
{
    if (!jana_space_check_part_isolated(cfg, 0U) ||
        !jana_space_check_part_isolated(cfg, 1U) ||
        !jana_space_check_part_isolated(cfg, 2U) ||
        !jana_space_check_part_isolated(cfg, JANA_SPACE_PART_3) ||
        !jana_space_check_part_isolated(cfg, JANA_SPACE_PART_4) ||
        !jana_space_check_part_isolated(cfg, JANA_SPACE_PART_5) ||
        !jana_space_check_part_isolated(cfg, JANA_SPACE_PART_6) ||
        !jana_space_check_part_isolated(cfg, JANA_SPACE_PART_7)) {
        return false;
    }

    return true;
}

/*@
  requires \valid_read(cfg);
  requires jana_space_cfg_header_valid(cfg);
  assigns \nothing;
  ensures (\result == \true) <==> jana_space_all_caps_valid(cfg);
*/
static bool jana_space_check_all_caps(const jana_space_config_t *cfg)
{
    uint32_t k = 0U;

    /*@
      loop invariant 0 <= k <= cfg->num_caps;
      loop invariant \forall integer c; 0 <= c < k ==>
        jana_space_cap_valid(&cfg->caps[c], cfg->num_partitions);
      loop assigns k;
      loop variant cfg->num_caps - k;
    */
    for (k = 0U; k < cfg->num_caps; k++) {
        const jana_ipc_cap_t *cap = &cfg->caps[k];
        if ((cap->sender_partition_id >= cfg->num_partitions) ||
            (cap->receiver_partition_id >= cfg->num_partitions) ||
            (cap->sender_partition_id == cap->receiver_partition_id) ||
            (cap->rights == 0U) ||
            (cap->rights > JANA_CAP_ALL_MASK)) {
            return false;
        }
    }

    return true;
}

/*@
  requires \valid(dst);
  requires \valid_read(src);
  requires \separated(dst, src);
  assigns *dst;
  ensures dst->code_region.base_addr == src->code_region.base_addr;
  ensures dst->code_region.size_bytes == src->code_region.size_bytes;
  ensures dst->data_region.base_addr == src->data_region.base_addr;
  ensures dst->data_region.size_bytes == src->data_region.size_bytes;
  ensures dst->stack_region.base_addr == src->stack_region.base_addr;
  ensures dst->stack_region.size_bytes == src->stack_region.size_bytes;
  ensures dst->pml4_phys_addr == src->pml4_phys_addr;
  ensures dst->partition_id == src->partition_id;
  ensures dst->ring == src->ring;
*/
static void jana_space_copy_one_part(jana_partition_space_cfg_t *dst,
                                     const jana_partition_space_cfg_t *src)
{
    dst->code_region.base_addr = src->code_region.base_addr;
    dst->code_region.size_bytes = src->code_region.size_bytes;
    dst->data_region.base_addr = src->data_region.base_addr;
    dst->data_region.size_bytes = src->data_region.size_bytes;
    dst->stack_region.base_addr = src->stack_region.base_addr;
    dst->stack_region.size_bytes = src->stack_region.size_bytes;
    dst->pml4_phys_addr = src->pml4_phys_addr;
    dst->partition_id = src->partition_id;
    dst->ring = src->ring;
}

/*@
  requires \valid(dst);
  requires \valid_read(src);
  requires \separated(dst, src);
  assigns *dst;
  ensures dst->channel_id == src->channel_id;
  ensures dst->sender_partition_id == src->sender_partition_id;
  ensures dst->receiver_partition_id == src->receiver_partition_id;
  ensures dst->rights == src->rights;
*/
static void jana_space_copy_one_cap(jana_ipc_cap_t *dst, const jana_ipc_cap_t *src)
{
    dst->channel_id = src->channel_id;
    dst->sender_partition_id = src->sender_partition_id;
    dst->receiver_partition_id = src->receiver_partition_id;
    dst->rights = src->rights;
}

/*@
  requires \valid(dst);
  requires \valid_read(src);
  requires \separated(dst, src);
  assigns *dst;
  ensures dst->num_partitions == src->num_partitions;
  ensures dst->num_caps == src->num_caps;
  ensures dst->partitions[0].pml4_phys_addr == src->partitions[0].pml4_phys_addr;
*/
static void jana_space_copy_config(jana_space_config_t *dst,
                                   const jana_space_config_t *src)
{
    uint32_t i = 0U;
    uint32_t k = 0U;

    /*@
      loop invariant 0 <= i <= JANA_MAX_PARTITIONS;
      loop invariant \forall integer a; 0 <= a < i ==>
        dst->partitions[a].pml4_phys_addr == src->partitions[a].pml4_phys_addr;
      loop assigns i, dst->partitions[0 .. JANA_MAX_PARTITIONS - 1];
      loop variant JANA_MAX_PARTITIONS - i;
    */
    for (i = 0U; i < JANA_MAX_PARTITIONS; i++) {
        jana_space_copy_one_part(&dst->partitions[i], &src->partitions[i]);
    }

    /*@
      loop invariant 0 <= k <= JANA_MAX_IPC_CHANNELS;
      loop assigns k, dst->caps[0 .. JANA_MAX_IPC_CHANNELS - 1];
      loop variant JANA_MAX_IPC_CHANNELS - k;
    */
    for (k = 0U; k < JANA_MAX_IPC_CHANNELS; k++) {
        jana_space_copy_one_cap(&dst->caps[k], &src->caps[k]);
    }

    dst->num_partitions = src->num_partitions;
    dst->num_caps = src->num_caps;
}

bool jana_space_regions_disjoint(uint64_t base_a,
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

jana_status_t jana_space_make_pte(uint64_t phys_addr,
                                  bool writable,
                                  bool executable,
                                  bool user_accessible,
                                  uint64_t *out_pte)
{
    uint64_t pte = 0ULL;

    if (out_pte == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if ((writable && executable) ||
        ((phys_addr & JANA_PAGE_MASK) != 0ULL) ||
        (phys_addr >= JANA_SPACE_MAX_PHYS_ADDR)) {
        return JANA_ERR_INVALID_ARG;
    }

    pte = phys_addr | JANA_PTE_PRESENT;
    if (writable) {
        pte |= JANA_PTE_WRITABLE;
    }
    if (user_accessible) {
        pte |= JANA_PTE_USER;
    }
    if (!executable) {
        pte |= JANA_PTE_NX;
    }

    *out_pte = pte;
    return JANA_OK;
}

jana_status_t jana_space_validate_config(const jana_space_config_t *cfg)
{
    if (cfg == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if ((cfg->num_partitions == 0U) ||
        (cfg->num_partitions > JANA_MAX_PARTITIONS) ||
        (cfg->num_caps > JANA_MAX_IPC_CHANNELS)) {
        return JANA_ERR_INVALID_ARG;
    }

    if (!jana_space_check_all_parts_valid(cfg)) {
        return JANA_ERR_INVALID_ARG;
    }

    if (!jana_space_check_all_isolated(cfg)) {
        return JANA_ERR_INVALID_ARG;
    }

    if (!jana_space_check_all_caps(cfg)) {
        return JANA_ERR_INVALID_ARG;
    }

    return JANA_OK;
}

/*@
  requires \valid(st);
  requires st->initialized == \true;
  requires 1 <= st->config.num_partitions <= JANA_MAX_PARTITIONS;
  requires st->config.num_caps <= JANA_MAX_IPC_CHANNELS;
  assigns st->active_partition_id, st->active_cr3,
          st->context_switch_count, st->tlb_flush_count, st->reg_scrub_count,
          st->initialized;
  ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
  ensures (\result == JANA_ERR_INVALID_ARG) ==> (st->initialized == \false);
  ensures (\result == JANA_OK) ==> jana_space_valid_state(st);
  ensures (\result == JANA_OK) ==> (st->active_partition_id == 0);
  ensures (\result == JANA_OK) ==> (st->active_cr3 == st->config.partitions[0].pml4_phys_addr);
  ensures (\result == JANA_OK) ==> (st->context_switch_count == 0);
  ensures (\result == JANA_OK) ==> (st->tlb_flush_count == 0);
  ensures (\result == JANA_OK) ==> (st->reg_scrub_count == 0);
*/
static jana_status_t jana_space_finalize_init(jana_space_state_t *st)
{
    st->active_partition_id = 0U;
    st->active_cr3 = st->config.partitions[0].pml4_phys_addr;
    st->context_switch_count = 0U;
    st->tlb_flush_count = 0U;
    st->reg_scrub_count = 0U;
    if (jana_space_validate_config(&st->config) != JANA_OK) {
        st->initialized = false;
        return JANA_ERR_INVALID_ARG;
    }
    st->initialized = true;
    return JANA_OK;
}

/*@
  requires \valid(st);
  requires jana_space_valid_config(&st->config);
  requires st->active_partition_id < st->config.num_partitions;
  requires st->active_cr3 == st->config.partitions[st->active_partition_id].pml4_phys_addr;
  assigns st->context_switch_count, st->tlb_flush_count, st->reg_scrub_count;
  ensures jana_space_valid_config(&st->config);
  ensures st->active_partition_id == \old(st->active_partition_id);
  ensures st->active_cr3 == \old(st->active_cr3);
*/
static void jana_space_record_switch(jana_space_state_t *st)
{
    if (st->context_switch_count < UINT32_MAX) {
        st->context_switch_count += 1U;
    }
    if (st->tlb_flush_count < UINT32_MAX) {
        st->tlb_flush_count += 1U;
    }
    if (st->reg_scrub_count < UINT32_MAX) {
        st->reg_scrub_count += 1U;
    }

    /*@ assert jana_space_cfg_header_valid(&st->config); */
    /*@ assert jana_space_all_parts_valid(&st->config); */
    /*@ assert jana_space_all_parts_isolated(&st->config); */
    /*@ assert jana_space_all_caps_valid(&st->config); */
}

/*@
  requires \valid(st);
  requires \valid(out_next_cr3);
  requires \valid(out_scrub_required);
  requires \separated(st, out_next_cr3, out_scrub_required);
  requires st->initialized == \true;
  requires jana_space_valid_config(&st->config);
  requires st->active_partition_id < st->config.num_partitions;
  requires st->active_cr3 == st->config.partitions[st->active_partition_id].pml4_phys_addr;
  requires target_partition_id < st->config.num_partitions;
  assigns st->active_cr3,
          st->active_partition_id,
          st->context_switch_count,
          st->tlb_flush_count,
          st->reg_scrub_count,
          *out_next_cr3,
          *out_scrub_required;
  ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED);
  ensures (\result == JANA_OK) ==> jana_space_valid_state(st);
  ensures (\result == JANA_OK) ==> (st->active_partition_id == target_partition_id);
  ensures (\result == JANA_OK) ==>
          (*out_next_cr3 == st->config.partitions[target_partition_id].pml4_phys_addr);
  ensures (\result == JANA_OK) ==> (*out_next_cr3 == st->active_cr3);
  ensures (\result == JANA_OK) && (target_partition_id != \old(st->active_partition_id)) ==>
          (*out_scrub_required == \true);
  ensures (\result == JANA_OK) && (target_partition_id == \old(st->active_partition_id)) ==>
          (*out_scrub_required == \false);
*/
static jana_status_t jana_space_commit_switch(jana_space_state_t *st,
                                              uint32_t target_partition_id,
                                              uint64_t *out_next_cr3,
                                              bool *out_scrub_required)
{
    bool switched = (target_partition_id != st->active_partition_id);

    if (switched) {
        st->active_partition_id = target_partition_id;
        st->active_cr3 = st->config.partitions[target_partition_id].pml4_phys_addr;
        /*@ assert jana_space_cfg_header_valid(&st->config); */
        /*@ assert jana_space_all_parts_valid(&st->config); */
        /*@ assert jana_space_part_isolated_from_all(&st->config, 0); */
        /*@ assert jana_space_part_isolated_from_all(&st->config, 1); */
        /*@ assert jana_space_part_isolated_from_all(&st->config, 2); */
        /*@ assert jana_space_part_isolated_from_all(&st->config, 3); */
        /*@ assert jana_space_part_isolated_from_all(&st->config, 4); */
        /*@ assert jana_space_part_isolated_from_all(&st->config, 5); */
        /*@ assert jana_space_part_isolated_from_all(&st->config, 6); */
        /*@ assert jana_space_part_isolated_from_all(&st->config, 7); */
        /*@ assert jana_space_all_caps_valid(&st->config); */
        jana_space_record_switch(st);
    }

    *out_next_cr3 = st->active_cr3;
    *out_scrub_required = switched;

    /*@ assert jana_space_valid_config(&st->config); */
    /*@ assert st->active_partition_id < st->config.num_partitions; */
    /*@ assert st->active_cr3 == st->config.partitions[st->active_partition_id].pml4_phys_addr; */
    return JANA_OK;
}

jana_status_t jana_space_init(jana_space_state_t *st, const jana_space_config_t *cfg)
{
    if ((st == NULL) || (cfg == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if ((cfg->num_partitions == 0U) ||
        (cfg->num_partitions > JANA_MAX_PARTITIONS) ||
        (cfg->num_caps > JANA_MAX_IPC_CHANNELS)) {
        st->initialized = false;
        return JANA_ERR_INVALID_ARG;
    }

    jana_space_copy_config(&st->config, cfg);
    st->initialized = true;
    return jana_space_finalize_init(st);
}

jana_status_t jana_space_switch_partition(jana_space_state_t *st,
                                          uint32_t target_partition_id,
                                          uint64_t *out_next_cr3,
                                          bool *out_scrub_required)
{
    if ((st == NULL) || (out_next_cr3 == NULL) || (out_scrub_required == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!st->initialized ||
        (st->config.num_partitions == 0U) ||
        (st->config.num_partitions > JANA_MAX_PARTITIONS) ||
        (st->config.num_caps > JANA_MAX_IPC_CHANNELS) ||
        (st->active_partition_id >= st->config.num_partitions) ||
        (st->active_cr3 != st->config.partitions[st->active_partition_id].pml4_phys_addr)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (jana_space_validate_config(&st->config) != JANA_OK) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (target_partition_id >= st->config.num_partitions) {
        return JANA_ERR_INVALID_ARG;
    }

    return jana_space_commit_switch(st, target_partition_id, out_next_cr3, out_scrub_required);
}

jana_status_t jana_space_check_ipc_cap(const jana_space_state_t *st,
                                       uint32_t src_part,
                                       uint32_t dst_part,
                                       uint32_t req_rights,
                                       bool *out_allowed)
{
    uint32_t k = 0U;

    if ((st == NULL) || (out_allowed == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!st->initialized ||
        (st->config.num_partitions == 0U) ||
        (st->config.num_partitions > JANA_MAX_PARTITIONS) ||
        (st->config.num_caps > JANA_MAX_IPC_CHANNELS) ||
        (st->active_partition_id >= st->config.num_partitions) ||
        (st->active_cr3 != st->config.partitions[st->active_partition_id].pml4_phys_addr) ||
        (jana_space_validate_config(&st->config) != JANA_OK)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if ((src_part >= st->config.num_partitions) ||
        (dst_part >= st->config.num_partitions) ||
        (req_rights == 0U) ||
        (req_rights > JANA_CAP_ALL_MASK)) {
        return JANA_ERR_INVALID_ARG;
    }

    if (src_part == dst_part) {
        *out_allowed = false;
        return JANA_OK;
    }

    /*@
      loop invariant 0 <= k <= st->config.num_caps;
      loop invariant \forall integer c; 0 <= c < k ==>
        !((st->config.caps[c].sender_partition_id == src_part) &&
          (st->config.caps[c].receiver_partition_id == dst_part) &&
          ((st->config.caps[c].rights & req_rights) == req_rights));
      loop assigns k;
      loop variant st->config.num_caps - k;
    */
    for (k = 0U; k < st->config.num_caps; k++) {
        if ((st->config.caps[k].sender_partition_id == src_part) &&
            (st->config.caps[k].receiver_partition_id == dst_part) &&
            ((st->config.caps[k].rights & req_rights) == req_rights)) {
            *out_allowed = true;
            return JANA_OK;
        }
    }

    *out_allowed = false;
    return JANA_OK;
}
