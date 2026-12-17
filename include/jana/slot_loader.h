/**
 * @file slot_loader.h
 * @brief Máquina de estados OPERATIONAL/MAINTENANCE e carregador ELF64 W^X em slots estáticos sem heap.
 * @req HLR-SHELL-003, HLR-SHELL-005, HLR-SYS-003, HLR-TSP-SPACE-003, HLR-TSP-SPACE-004, HLR-SAFE-002
 * @llr LLR-SLOT-001, LLR-SLOT-002, LLR-SLOT-003, LLR-SLOT-004
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_SLOT_LOADER_H
#define JANA_SLOT_LOADER_H

#include "jana/space_part.h"

#define JANA_MODE_OPERATIONAL   0U
#define JANA_MODE_MAINTENANCE   1U

#define JANA_SLOT_EMPTY         0U
#define JANA_SLOT_INSTALLED     1U
#define JANA_SLOT_RUNNING       2U

#define JANA_SLOT_MAX_PHDRS     4U
#define JANA_SLOT_PML4_ENTRIES  8U
#define JANA_SLOT_SAVED_REGS    16U
#define JANA_SLOT_RAM_WORDS     16U

#define JANA_ELF_MAGIC          0x464C457FU
#define JANA_ELF_CLASS64        2U
#define JANA_ELF_DATA2LSB       1U
#define JANA_ELF_ET_EXEC        2U
#define JANA_ELF_EM_X86_64      62U
#define JANA_ELF_PT_LOAD        1U
#define JANA_ELF_PF_X           1U
#define JANA_ELF_PF_W           2U
#define JANA_ELF_PF_R           4U
#define JANA_ELF_PF_ALL_MASK    7U
#define JANA_ELF_EHDR_SIZE      64U
#define JANA_ELF_PHDR_SIZE      56U
#define JANA_ELF_HDR_BUF_MAX    288U

#define JANA_SLOT_PHYS_START    0x04000000ULL
#define JANA_SLOT_PHYS_WINDOW   0x00100000ULL

typedef struct {
    uint64_t vaddr;
    uint64_t filesz;
    uint64_t memsz;
    uint32_t p_type;
    uint32_t flags;
} jana_elf64_phdr_t;

typedef struct {
    jana_elf64_phdr_t phdrs[JANA_SLOT_MAX_PHDRS];
    uint64_t entry_vaddr;
    uint64_t integrity_tag;
    uint32_t magic;
    uint16_t elf_type;
    uint16_t machine;
    uint16_t phnum;
    uint8_t elf_class;
    uint8_t elf_data;
    uint32_t reserved0;
} jana_elf64_image_t;

typedef struct {
    uint64_t phys_base;
    uint64_t phys_size;
    uint64_t pml4_phys_addr;
    uint64_t entry_vaddr;
    uint64_t integrity_tag;
    uint32_t slot_id;
    uint32_t state;
    uint32_t ipc_cap_mask;
    uint32_t scrub_count;
    uint32_t phdr_count;
    bool quiesced;
    uint8_t reserved0;
    uint8_t reserved1;
    uint8_t reserved2;
} jana_static_slot_t;

typedef struct {
    uint64_t pml4_entries[JANA_SLOT_PML4_ENTRIES];
    uint64_t saved_regs[JANA_SLOT_SAVED_REGS];
    uint64_t ram_words[JANA_SLOT_RAM_WORDS];
} jana_slot_backing_t;

typedef struct {
    jana_static_slot_t slots[JANA_MAX_PARTITIONS];
    jana_slot_backing_t backing[JANA_MAX_PARTITIONS];
    uint32_t op_mode;
    uint32_t num_slots;
    bool initialized;
    uint8_t reserved0;
    uint8_t reserved1;
    uint8_t reserved2;
} jana_slot_table_t;

/*@
  predicate jana_slot_valid_mode(integer m) =
    (m == JANA_MODE_OPERATIONAL) || (m == JANA_MODE_MAINTENANCE);

  predicate jana_slot_valid_state_val(integer s) =
    (s == JANA_SLOT_EMPTY) || (s == JANA_SLOT_INSTALLED) || (s == JANA_SLOT_RUNNING);

  predicate jana_slot_valid_slot{L}(jana_static_slot_t *s, integer idx) =
    \valid_read(s) &&
    (s->slot_id == idx) &&
    (s->phys_base == JANA_SLOT_PHYS_START + idx * JANA_SLOT_PHYS_WINDOW) &&
    (s->phys_size == JANA_SLOT_PHYS_WINDOW) &&
    jana_slot_valid_state_val(s->state) &&
    (s->phdr_count <= JANA_SLOT_MAX_PHDRS) &&
    ((s->state == JANA_SLOT_EMPTY) ==>
      ((s->ipc_cap_mask == 0) &&
       (s->quiesced == \true) &&
       (s->entry_vaddr == 0) &&
       (s->integrity_tag == 0)));

  predicate jana_slot_valid_table{L}(jana_slot_table_t *tbl) =
    \valid_read(tbl) &&
    (tbl->initialized == \true) &&
    jana_slot_valid_mode(tbl->op_mode) &&
    (1 <= tbl->num_slots <= JANA_MAX_PARTITIONS) &&
    (\forall integer k; 0 <= k < JANA_MAX_PARTITIONS ==>
      jana_slot_valid_slot(&tbl->slots[k], k));

  predicate jana_slot_backing_zero{L}(jana_slot_backing_t *bk) =
    \valid_read(bk) &&
    (\forall integer a; 0 <= a < JANA_SLOT_PML4_ENTRIES ==> bk->pml4_entries[a] == 0) &&
    (\forall integer b; 0 <= b < JANA_SLOT_SAVED_REGS ==> bk->saved_regs[b] == 0) &&
    (\forall integer c; 0 <= c < JANA_SLOT_RAM_WORDS ==> bk->ram_words[c] == 0);

  predicate jana_slot_scrubbed_zero{L}(jana_static_slot_t *s, jana_slot_backing_t *bk) =
    \valid_read(s) &&
    (s->state == JANA_SLOT_EMPTY) &&
    (s->ipc_cap_mask == 0) &&
    (s->quiesced == \true) &&
    (s->entry_vaddr == 0) &&
    (s->integrity_tag == 0) &&
    jana_slot_backing_zero(bk);
*/

/*@
  requires (tbl == \null) || \valid(tbl);
  behavior null_ptr:
    assumes tbl == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes tbl != \null;
    assigns *tbl;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_ERR_INVALID_ARG) ==> (tbl->initialized == \false);
    ensures (\result == JANA_OK) ==> jana_slot_valid_table(tbl);
    ensures (\result == JANA_OK) ==> (tbl->op_mode == initial_mode);
    ensures (\result == JANA_OK) ==> (tbl->num_slots == num_slots);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_slot_table_init(jana_slot_table_t *tbl,
                                   uint32_t num_slots,
                                   uint32_t initial_mode);

/*@
  requires (tbl == \null) || \valid(tbl);
  behavior null_ptr:
    assumes tbl == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes tbl != \null;
    assigns tbl->op_mode;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> jana_slot_valid_table(tbl);
    ensures (\result == JANA_OK) ==> (tbl->op_mode == new_mode);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_slot_set_mode(jana_slot_table_t *tbl, uint32_t new_mode);

/*@
  requires (img == \null) || \valid_read(img);
  assigns \nothing;
  behavior null_ptr:
    assumes img == \null;
    ensures \result == 0;
  behavior non_null:
    assumes (img != \null) && \valid_read(img);
    ensures (\result >= 0);
  complete behaviors;
  disjoint behaviors;
*/
uint64_t jana_slot_compute_integrity(const jana_elf64_image_t *img);

/*@
  requires (raw == \null) ||
           ((raw_len >= JANA_ELF_EHDR_SIZE) && (raw_len <= JANA_ELF_HDR_BUF_MAX) ==>
             \valid_read(raw + (0 .. raw_len - 1)));
  requires (out_img == \null) || \valid(out_img);
  requires (raw != \null) && (out_img != \null) &&
           (raw_len >= JANA_ELF_EHDR_SIZE) && (raw_len <= JANA_ELF_HDR_BUF_MAX) ==>
    \separated(raw + (0 .. raw_len - 1), out_img);
  behavior null_args:
    assumes (raw == \null) || (out_img == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (raw != \null) && (out_img != \null);
    assigns *out_img;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==>
      (out_img->magic == JANA_ELF_MAGIC) &&
      (1 <= out_img->phnum <= JANA_SLOT_MAX_PHDRS);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_slot_parse_elf64(const uint8_t *raw,
                                    size_t raw_len,
                                    uint64_t integrity_tag,
                                    jana_elf64_image_t *out_img);

/*@
  requires (slot == \null) || \valid_read(slot);
  requires (img == \null) || \valid_read(img);
  assigns \nothing;
  behavior null_args:
    assumes (slot == \null) || (img == \null);
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (slot != \null) && (img != \null);
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==>
      (img->magic == JANA_ELF_MAGIC) &&
      (1 <= img->phnum <= JANA_SLOT_MAX_PHDRS);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_slot_validate_image_fit(const jana_static_slot_t *slot,
                                           const jana_elf64_image_t *img);

/*@
  requires (tbl == \null) || \valid(tbl);
  requires (img == \null) || \valid_read(img);
  requires (tbl != \null) && (img != \null) ==> \separated(tbl, img);
  behavior null_args:
    assumes (tbl == \null) || (img == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (tbl != \null) && (img != \null);
    assigns tbl->slots[0 .. JANA_MAX_PARTITIONS - 1],
            tbl->backing[0 .. JANA_MAX_PARTITIONS - 1];
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_DENIED) ||
            (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> jana_slot_valid_table(tbl);
    ensures (\result == JANA_OK) ==>
      (slot_id < tbl->num_slots) &&
      (tbl->slots[slot_id].state == JANA_SLOT_INSTALLED);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_slot_install(jana_slot_table_t *tbl,
                                uint32_t slot_id,
                                const jana_elf64_image_t *img,
                                uint32_t ipc_cap_mask);

/*@
  requires (tbl == \null) || \valid(tbl);
  behavior null_ptr:
    assumes tbl == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes tbl != \null;
    assigns tbl->slots[0 .. JANA_MAX_PARTITIONS - 1].state,
            tbl->slots[0 .. JANA_MAX_PARTITIONS - 1].quiesced;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_DENIED) ||
            (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> jana_slot_valid_table(tbl);
    ensures (\result == JANA_OK) ==>
      (slot_id < tbl->num_slots) &&
      (tbl->slots[slot_id].state == JANA_SLOT_RUNNING);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_slot_start(jana_slot_table_t *tbl, uint32_t slot_id);

/*@
  requires (tbl == \null) || \valid(tbl);
  behavior null_ptr:
    assumes tbl == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes tbl != \null;
    assigns tbl->slots[0 .. JANA_MAX_PARTITIONS - 1].state,
            tbl->slots[0 .. JANA_MAX_PARTITIONS - 1].quiesced;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_DENIED) ||
            (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> jana_slot_valid_table(tbl);
    ensures (\result == JANA_OK) ==>
      (slot_id < tbl->num_slots) &&
      (tbl->slots[slot_id].state == JANA_SLOT_INSTALLED) &&
      (tbl->slots[slot_id].quiesced == \true);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_slot_stop(jana_slot_table_t *tbl, uint32_t slot_id);

/*@
  requires (tbl == \null) || \valid(tbl);
  behavior null_ptr:
    assumes tbl == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes tbl != \null;
    assigns tbl->slots[0 .. JANA_MAX_PARTITIONS - 1],
            tbl->backing[0 .. JANA_MAX_PARTITIONS - 1];
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_DENIED) ||
            (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> jana_slot_valid_table(tbl);
    ensures (\result == JANA_OK) ==>
      (slot_id < tbl->num_slots) &&
      jana_slot_scrubbed_zero(&tbl->slots[slot_id], &tbl->backing[slot_id]);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_slot_uninstall(jana_slot_table_t *tbl, uint32_t slot_id);

#endif /* JANA_SLOT_LOADER_H */
