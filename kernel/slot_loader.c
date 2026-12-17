/**
 * @file slot_loader.c
 * @brief Implementação verificada da máquina OPERATIONAL/MAINTENANCE e loader ELF64 W^X em slots estáticos.
 * @req HLR-SHELL-003, HLR-SHELL-005, HLR-SYS-003, HLR-TSP-SPACE-003, HLR-TSP-SPACE-004, HLR-SAFE-002
 * @llr LLR-SLOT-001, LLR-SLOT-002, LLR-SLOT-003, LLR-SLOT-004
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana/slot_loader.h"

#define JANA_SLOT_IDX_3             3U
#define JANA_SLOT_IDX_4             4U
#define JANA_SLOT_IDX_5             5U
#define JANA_SLOT_IDX_6             6U
#define JANA_SLOT_IDX_7             7U

#define JANA_ELF_OFF_CLASS          4U
#define JANA_ELF_OFF_DATA           5U
#define JANA_ELF_OFF_TYPE           16U
#define JANA_ELF_OFF_MACHINE        18U
#define JANA_ELF_OFF_ENTRY          24U
#define JANA_ELF_OFF_PHOFF          32U
#define JANA_ELF_OFF_EHSIZE         52U
#define JANA_ELF_OFF_PHENTSIZE      54U
#define JANA_ELF_OFF_PHNUM          56U

#define JANA_PHDR_OFF_TYPE          0U
#define JANA_PHDR_OFF_FLAGS         4U
#define JANA_PHDR_OFF_VADDR         16U
#define JANA_PHDR_OFF_FILESZ        32U
#define JANA_PHDR_OFF_MEMSZ         40U

#define JANA_FNV1A_OFFSET           14695981039346656037ULL
#define JANA_FNV1A_PRIME            1099511628211ULL
#define JANA_MIX_LOW56_MASK         0x00FFFFFFFFFFFFFFULL
#define JANA_MIX_SHIFT_56           56U
#define JANA_BYTE_SHIFT_8           8U
#define JANA_BYTE_SHIFT_16          16U
#define JANA_BYTE_SHIFT_24          24U
#define JANA_BYTE_SHIFT_32          32U
#define JANA_BYTE_MASK_FF           0xFFULL
#define JANA_SLOT_STACK_GUARD       16ULL

/*@
  requires off <= JANA_ELF_HDR_BUF_MAX - 2;
  requires \valid_read(buf + (off .. off + 1));
  assigns \nothing;
*/
static uint16_t jana_elf_read_u16(const uint8_t *buf, uint32_t off)
{
    uint32_t b0 = (uint32_t)buf[off];
    uint32_t b1 = (uint32_t)buf[off + 1U];
    uint32_t val = b0 | (b1 << JANA_BYTE_SHIFT_8);
    return (uint16_t)val;
}

/*@
  requires off <= JANA_ELF_HDR_BUF_MAX - 4;
  requires \valid_read(buf + (off .. off + 3));
  assigns \nothing;
*/
static uint32_t jana_elf_read_u32(const uint8_t *buf, uint32_t off)
{
    uint32_t b0 = (uint32_t)buf[off];
    uint32_t b1 = (uint32_t)buf[off + 1U];
    uint32_t b2 = (uint32_t)buf[off + 2U];
    uint32_t b3 = (uint32_t)buf[off + JANA_SLOT_IDX_3];
    return b0 |
           (b1 << JANA_BYTE_SHIFT_8) |
           (b2 << JANA_BYTE_SHIFT_16) |
           (b3 << JANA_BYTE_SHIFT_24);
}

/*@
  requires off <= JANA_ELF_HDR_BUF_MAX - 8;
  requires \valid_read(buf + (off .. off + 7));
  assigns \nothing;
*/
static uint64_t jana_elf_read_u64(const uint8_t *buf, uint32_t off)
{
    uint64_t lo = (uint64_t)jana_elf_read_u32(buf, off);
    uint64_t hi = (uint64_t)jana_elf_read_u32(buf, off + JANA_SLOT_IDX_4);
    return lo | (hi << JANA_BYTE_SHIFT_32);
}

/*@
  assigns \nothing;
*/
static uint64_t jana_fnv1a_mix_u64(uint64_t h, uint64_t val)
{
    uint32_t b = 0U;
    uint64_t acc = h;

    /*@
      loop invariant 0 <= b <= 8;
      loop assigns b, acc;
      loop variant 8 - b;
    */
    for (b = 0U; b < 8U; b++) {
        uint32_t shift = b * JANA_BYTE_SHIFT_8;
        uint64_t shifted = val >> shift;
        uint64_t byte_val = shifted & JANA_BYTE_MASK_FF;
        uint64_t lo = acc & JANA_MIX_LOW56_MASK;
        uint64_t hi = (acc >> JANA_MIX_SHIFT_56) & JANA_BYTE_MASK_FF;
        acc = ((lo << JANA_BYTE_SHIFT_8) | hi) ^ byte_val ^ JANA_FNV1A_PRIME;
    }

    return acc;
}

/*@
  requires \valid_read(s);
  requires idx < JANA_MAX_PARTITIONS;
  assigns \nothing;
  ensures (\result == \true) <==> jana_slot_valid_slot(s, idx);
*/
static bool jana_slot_is_one_valid(const jana_static_slot_t *s, uint32_t idx)
{
    uint64_t expected_base = JANA_SLOT_PHYS_START + ((uint64_t)idx * JANA_SLOT_PHYS_WINDOW);

    if ((s->slot_id != idx) ||
        (s->phys_base != expected_base) ||
        (s->phys_size != JANA_SLOT_PHYS_WINDOW) ||
        (s->phdr_count > JANA_SLOT_MAX_PHDRS)) {
        return false;
    }

    if ((s->state != JANA_SLOT_EMPTY) &&
        (s->state != JANA_SLOT_INSTALLED) &&
        (s->state != JANA_SLOT_RUNNING)) {
        return false;
    }

    if ((s->state == JANA_SLOT_EMPTY) &&
        ((s->ipc_cap_mask != 0U) ||
         (!s->quiesced) ||
         (s->entry_vaddr != 0ULL) ||
         (s->integrity_tag != 0ULL))) {
        return false;
    }

    return true;
}

/*@
  requires \valid_read(tbl);
  assigns \nothing;
  ensures (\result == \true) <==> jana_slot_valid_table(tbl);
*/
static bool jana_slot_is_table_valid(const jana_slot_table_t *tbl)
{
    uint32_t i = 0U;

    if (!tbl->initialized ||
        ((tbl->op_mode != JANA_MODE_OPERATIONAL) && (tbl->op_mode != JANA_MODE_MAINTENANCE)) ||
        (tbl->num_slots == 0U) ||
        (tbl->num_slots > JANA_MAX_PARTITIONS)) {
        return false;
    }

    /*@
      loop invariant 0 <= i <= JANA_MAX_PARTITIONS;
      loop invariant \forall integer k; 0 <= k < i ==>
        jana_slot_valid_slot(&tbl->slots[k], k);
      loop assigns i;
      loop variant JANA_MAX_PARTITIONS - i;
    */
    for (i = 0U; i < JANA_MAX_PARTITIONS; i++) {
        if (!jana_slot_is_one_valid(&tbl->slots[i], i)) {
            return false;
        }
    }

    return true;
}

/*@
  requires \valid(bk);
  assigns *bk;
  ensures jana_slot_backing_zero(bk);
*/
static void jana_slot_zero_backing(jana_slot_backing_t *bk)
{
    uint32_t k = 0U;

    /*@
      loop invariant 0 <= k <= JANA_SLOT_PML4_ENTRIES;
      loop invariant \forall integer a; 0 <= a < k ==> bk->pml4_entries[a] == 0;
      loop assigns k, bk->pml4_entries[0 .. JANA_SLOT_PML4_ENTRIES - 1];
      loop variant JANA_SLOT_PML4_ENTRIES - k;
    */
    for (k = 0U; k < JANA_SLOT_PML4_ENTRIES; k++) {
        bk->pml4_entries[k] = 0ULL;
    }

    /*@
      loop invariant 0 <= k <= JANA_SLOT_SAVED_REGS;
      loop invariant \forall integer a; 0 <= a < k ==> bk->saved_regs[a] == 0;
      loop assigns k, bk->saved_regs[0 .. JANA_SLOT_SAVED_REGS - 1];
      loop variant JANA_SLOT_SAVED_REGS - k;
    */
    for (k = 0U; k < JANA_SLOT_SAVED_REGS; k++) {
        bk->saved_regs[k] = 0ULL;
    }

    /*@
      loop invariant 0 <= k <= JANA_SLOT_RAM_WORDS;
      loop invariant \forall integer a; 0 <= a < k ==> bk->ram_words[a] == 0;
      loop assigns k, bk->ram_words[0 .. JANA_SLOT_RAM_WORDS - 1];
      loop variant JANA_SLOT_RAM_WORDS - k;
    */
    for (k = 0U; k < JANA_SLOT_RAM_WORDS; k++) {
        bk->ram_words[k] = 0ULL;
    }
}

/*@
  requires \valid(bk);
  requires \valid_read(img);
  requires \separated(bk, img);
  requires 1 <= img->phnum <= JANA_SLOT_MAX_PHDRS;
  assigns *bk;
*/
static void jana_slot_populate_backing(jana_slot_backing_t *bk,
                                       uint64_t slot_top,
                                       const jana_elf64_image_t *img)
{
    uint32_t k = 0U;
    uint32_t p_cnt = (uint32_t)img->phnum;

    /*@
      loop invariant 0 <= k <= p_cnt;
      loop assigns k, bk->pml4_entries[0 .. JANA_SLOT_PML4_ENTRIES - 1];
      loop variant p_cnt - k;
    */
    for (k = 0U; k < p_cnt; k++) {
        uint64_t pte = 0ULL;
        bool writable = ((img->phdrs[k].flags & JANA_ELF_PF_W) != 0U);
        bool executable = ((img->phdrs[k].flags & JANA_ELF_PF_X) != 0U);
        uint64_t aligned_addr = img->phdrs[k].vaddr & (~JANA_PAGE_MASK);
        if ((aligned_addr < JANA_SPACE_MAX_PHYS_ADDR) &&
            (jana_space_make_pte(aligned_addr, writable, executable, true, &pte) == JANA_OK)) {
            bk->pml4_entries[k] = pte;
        } else {
            bk->pml4_entries[k] = JANA_PTE_PRESENT | JANA_PTE_USER | JANA_PTE_NX;
        }
    }

    bk->saved_regs[0] = img->entry_vaddr;
    bk->saved_regs[1] = slot_top;
    bk->ram_words[0] = (uint64_t)img->magic;
    bk->ram_words[1] = img->entry_vaddr;
}

/*@
  requires \valid(s);
  requires \valid(bk);
  requires \valid_read(img);
  requires \separated(s, bk, img);
  requires jana_slot_valid_slot(s, idx);
  requires s->state == JANA_SLOT_EMPTY;
  requires 1 <= img->phnum <= JANA_SLOT_MAX_PHDRS;
  assigns s->entry_vaddr, s->integrity_tag, s->phdr_count,
          s->ipc_cap_mask, s->quiesced, s->state, *bk;
  ensures jana_slot_valid_slot(s, idx);
  ensures s->state == JANA_SLOT_INSTALLED;
*/
static void jana_slot_commit_install(jana_static_slot_t *s,
                                     jana_slot_backing_t *bk,
                                     uint32_t idx,
                                     const jana_elf64_image_t *img,
                                     uint32_t ipc_cap_mask)
{
    uint64_t slot_top = (s->phys_base + s->phys_size) - JANA_SLOT_STACK_GUARD;

    (void)idx;
    s->entry_vaddr = img->entry_vaddr;
    s->integrity_tag = img->integrity_tag;
    s->phdr_count = (uint32_t)img->phnum;
    s->ipc_cap_mask = ipc_cap_mask;
    s->quiesced = false;
    s->state = JANA_SLOT_INSTALLED;

    jana_slot_populate_backing(bk, slot_top, img);
}

/*@
  requires \valid(s);
  requires \valid(bk);
  requires \separated(s, bk);
  requires jana_slot_valid_slot(s, idx);
  assigns s->quiesced, s->ipc_cap_mask, s->entry_vaddr, s->integrity_tag,
          s->phdr_count, s->state, s->scrub_count, *bk;
  ensures jana_slot_valid_slot(s, idx);
  ensures jana_slot_scrubbed_zero(s, bk);
*/
static void jana_slot_scrub_one(jana_static_slot_t *s,
                                jana_slot_backing_t *bk,
                                uint32_t idx)
{
    (void)idx;
    jana_slot_zero_backing(bk);
    s->quiesced = true;
    s->ipc_cap_mask = 0U;
    s->entry_vaddr = 0ULL;
    s->integrity_tag = 0ULL;
    s->phdr_count = 0U;
    s->state = JANA_SLOT_EMPTY;

    if (s->scrub_count < UINT32_MAX) {
        s->scrub_count += 1U;
    }
}

/*@
  requires \valid(slots + (0 .. JANA_MAX_PARTITIONS - 1));
  assigns slots[0 .. JANA_MAX_PARTITIONS - 1];
  ensures \forall integer k; 0 <= k < JANA_MAX_PARTITIONS ==>
    jana_slot_valid_slot(&slots[k], k);
*/
static void jana_slot_init_all_slots(jana_static_slot_t *slots)
{
    uint32_t i = 0U;

    /*@
      loop invariant 0 <= i <= JANA_MAX_PARTITIONS;
      loop invariant \forall integer a; 0 <= a < i ==>
        ((slots[a].phys_base == JANA_SLOT_PHYS_START + a * JANA_SLOT_PHYS_WINDOW) &&
         (slots[a].phys_size == JANA_SLOT_PHYS_WINDOW) &&
         (slots[a].entry_vaddr == 0) &&
         (slots[a].integrity_tag == 0));
      loop assigns i,
                   slots[0 .. JANA_MAX_PARTITIONS - 1].phys_base,
                   slots[0 .. JANA_MAX_PARTITIONS - 1].phys_size,
                   slots[0 .. JANA_MAX_PARTITIONS - 1].pml4_phys_addr,
                   slots[0 .. JANA_MAX_PARTITIONS - 1].entry_vaddr,
                   slots[0 .. JANA_MAX_PARTITIONS - 1].integrity_tag;
      loop variant JANA_MAX_PARTITIONS - i;
    */
    for (i = 0U; i < JANA_MAX_PARTITIONS; i++) {
        uint64_t base = JANA_SLOT_PHYS_START + ((uint64_t)i * JANA_SLOT_PHYS_WINDOW);

        slots[i].phys_base = base;
        slots[i].phys_size = JANA_SLOT_PHYS_WINDOW;
        slots[i].pml4_phys_addr = base + (JANA_SLOT_PHYS_WINDOW - JANA_PAGE_SIZE);
        slots[i].entry_vaddr = 0ULL;
        slots[i].integrity_tag = 0ULL;
    }

    /*@
      loop invariant 0 <= i <= JANA_MAX_PARTITIONS;
      loop invariant \forall integer a; 0 <= a < i ==>
        ((slots[a].slot_id == a) &&
         (slots[a].state == JANA_SLOT_EMPTY) &&
         (slots[a].phdr_count == 0) &&
         (slots[a].ipc_cap_mask == 0) &&
         (slots[a].quiesced == \true));
      loop assigns i,
                   slots[0 .. JANA_MAX_PARTITIONS - 1].slot_id,
                   slots[0 .. JANA_MAX_PARTITIONS - 1].state,
                   slots[0 .. JANA_MAX_PARTITIONS - 1].ipc_cap_mask,
                   slots[0 .. JANA_MAX_PARTITIONS - 1].scrub_count,
                   slots[0 .. JANA_MAX_PARTITIONS - 1].phdr_count,
                   slots[0 .. JANA_MAX_PARTITIONS - 1].quiesced,
                   slots[0 .. JANA_MAX_PARTITIONS - 1].reserved0,
                   slots[0 .. JANA_MAX_PARTITIONS - 1].reserved1,
                   slots[0 .. JANA_MAX_PARTITIONS - 1].reserved2;
      loop variant JANA_MAX_PARTITIONS - i;
    */
    for (i = 0U; i < JANA_MAX_PARTITIONS; i++) {
        slots[i].slot_id = i;
        slots[i].state = JANA_SLOT_EMPTY;
        slots[i].ipc_cap_mask = 0U;
        slots[i].scrub_count = 0U;
        slots[i].phdr_count = 0U;
        slots[i].quiesced = true;
        slots[i].reserved0 = 0U;
        slots[i].reserved1 = 0U;
        slots[i].reserved2 = 0U;
    }
}

jana_status_t jana_slot_table_init(jana_slot_table_t *tbl,
                                   uint32_t num_slots,
                                   uint32_t initial_mode)
{
    uint32_t i = 0U;

    if (tbl == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if ((num_slots == 0U) ||
        (num_slots > JANA_MAX_PARTITIONS) ||
        ((initial_mode != JANA_MODE_OPERATIONAL) && (initial_mode != JANA_MODE_MAINTENANCE))) {
        tbl->initialized = false;
        return JANA_ERR_INVALID_ARG;
    }

    /*@
      loop invariant 0 <= i <= JANA_MAX_PARTITIONS;
      loop assigns i, tbl->backing[0 .. JANA_MAX_PARTITIONS - 1];
      loop variant JANA_MAX_PARTITIONS - i;
    */
    for (i = 0U; i < JANA_MAX_PARTITIONS; i++) {
        jana_slot_zero_backing(&tbl->backing[i]);
    }

    tbl->op_mode = initial_mode;
    tbl->num_slots = num_slots;
    tbl->initialized = true;
    tbl->reserved0 = 0U;
    tbl->reserved1 = 0U;
    tbl->reserved2 = 0U;

    jana_slot_init_all_slots(tbl->slots);

    return JANA_OK;
}

jana_status_t jana_slot_set_mode(jana_slot_table_t *tbl, uint32_t new_mode)
{
    if (tbl == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_slot_is_table_valid(tbl)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if ((new_mode != JANA_MODE_OPERATIONAL) && (new_mode != JANA_MODE_MAINTENANCE)) {
        return JANA_ERR_INVALID_ARG;
    }

    tbl->op_mode = new_mode;
    return JANA_OK;
}

uint64_t jana_slot_compute_integrity(const jana_elf64_image_t *img)
{
    uint64_t h = JANA_FNV1A_OFFSET;
    uint32_t i = 0U;
    uint32_t cnt = 0U;

    if (img == NULL) {
        return 0ULL;
    }

    h = jana_fnv1a_mix_u64(h, (uint64_t)img->magic);
    h = jana_fnv1a_mix_u64(h, (uint64_t)img->elf_type);
    h = jana_fnv1a_mix_u64(h, (uint64_t)img->machine);
    h = jana_fnv1a_mix_u64(h, (uint64_t)img->phnum);
    h = jana_fnv1a_mix_u64(h, img->entry_vaddr);

    cnt = (uint32_t)img->phnum;
    if (cnt > JANA_SLOT_MAX_PHDRS) {
        cnt = JANA_SLOT_MAX_PHDRS;
    }

    /*@
      loop invariant 0 <= i <= cnt;
      loop assigns i, h;
      loop variant cnt - i;
    */
    for (i = 0U; i < cnt; i++) {
        h = jana_fnv1a_mix_u64(h, (uint64_t)img->phdrs[i].p_type);
        h = jana_fnv1a_mix_u64(h, (uint64_t)img->phdrs[i].flags);
        h = jana_fnv1a_mix_u64(h, img->phdrs[i].vaddr);
        h = jana_fnv1a_mix_u64(h, img->phdrs[i].filesz);
        h = jana_fnv1a_mix_u64(h, img->phdrs[i].memsz);
    }

    if (h == 0ULL) {
        h = 1ULL;
    }
    return h;
}

jana_status_t jana_slot_parse_elf64(const uint8_t *raw,
                                    size_t raw_len,
                                    uint64_t integrity_tag,
                                    jana_elf64_image_t *out_img)
{
    uint32_t magic = 0U;
    uint16_t ehsize = 0U;
    uint16_t phentsize = 0U;
    uint16_t phnum = 0U;
    uint64_t phoff = 0ULL;
    uint32_t i = 0U;

    if ((raw == NULL) || (out_img == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if ((raw_len < (size_t)JANA_ELF_EHDR_SIZE) || (raw_len > (size_t)JANA_ELF_HDR_BUF_MAX)) {
        return JANA_ERR_INVALID_ARG;
    }

    magic = jana_elf_read_u32(raw, 0U);
    ehsize = jana_elf_read_u16(raw, JANA_ELF_OFF_EHSIZE);
    phentsize = jana_elf_read_u16(raw, JANA_ELF_OFF_PHENTSIZE);
    phnum = jana_elf_read_u16(raw, JANA_ELF_OFF_PHNUM);
    phoff = jana_elf_read_u64(raw, JANA_ELF_OFF_PHOFF);

    if ((magic != JANA_ELF_MAGIC) ||
        (raw[JANA_ELF_OFF_CLASS] != (uint8_t)JANA_ELF_CLASS64) ||
        (raw[JANA_ELF_OFF_DATA] != (uint8_t)JANA_ELF_DATA2LSB) ||
        (ehsize != (uint16_t)JANA_ELF_EHDR_SIZE) ||
        (phentsize != (uint16_t)JANA_ELF_PHDR_SIZE) ||
        (phnum == 0U) ||
        (phnum > (uint16_t)JANA_SLOT_MAX_PHDRS) ||
        (phoff != (uint64_t)JANA_ELF_EHDR_SIZE)) {
        return JANA_ERR_INVALID_ARG;
    }

    if (raw_len < ((size_t)JANA_ELF_EHDR_SIZE + ((size_t)phnum * (size_t)JANA_ELF_PHDR_SIZE))) {
        return JANA_ERR_INVALID_ARG;
    }

    out_img->magic = magic;
    out_img->elf_class = raw[JANA_ELF_OFF_CLASS];
    out_img->elf_data = raw[JANA_ELF_OFF_DATA];
    out_img->elf_type = jana_elf_read_u16(raw, JANA_ELF_OFF_TYPE);
    out_img->machine = jana_elf_read_u16(raw, JANA_ELF_OFF_MACHINE);
    out_img->phnum = phnum;
    out_img->entry_vaddr = jana_elf_read_u64(raw, JANA_ELF_OFF_ENTRY);
    out_img->integrity_tag = integrity_tag;
    out_img->reserved0 = 0U;

    /*@
      loop invariant 0 <= i <= JANA_SLOT_MAX_PHDRS;
      loop assigns i, out_img->phdrs[0 .. JANA_SLOT_MAX_PHDRS - 1];
      loop variant JANA_SLOT_MAX_PHDRS - i;
    */
    for (i = 0U; i < JANA_SLOT_MAX_PHDRS; i++) {
        if (i < (uint32_t)phnum) {
            uint32_t off = JANA_ELF_EHDR_SIZE + (i * JANA_ELF_PHDR_SIZE);
            out_img->phdrs[i].p_type = jana_elf_read_u32(raw, off + JANA_PHDR_OFF_TYPE);
            out_img->phdrs[i].flags = jana_elf_read_u32(raw, off + JANA_PHDR_OFF_FLAGS);
            out_img->phdrs[i].vaddr = jana_elf_read_u64(raw, off + JANA_PHDR_OFF_VADDR);
            out_img->phdrs[i].filesz = jana_elf_read_u64(raw, off + JANA_PHDR_OFF_FILESZ);
            out_img->phdrs[i].memsz = jana_elf_read_u64(raw, off + JANA_PHDR_OFF_MEMSZ);
        } else {
            out_img->phdrs[i].p_type = 0U;
            out_img->phdrs[i].flags = 0U;
            out_img->phdrs[i].vaddr = 0ULL;
            out_img->phdrs[i].filesz = 0ULL;
            out_img->phdrs[i].memsz = 0ULL;
        }
    }

    return JANA_OK;
}

jana_status_t jana_slot_validate_image_fit(const jana_static_slot_t *slot,
                                           const jana_elf64_image_t *img)
{
    uint32_t i = 0U;
    uint32_t phnum = 0U;
    bool entry_covered = false;

    if ((slot == NULL) || (img == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if ((slot->phys_size == 0ULL) || (slot->phys_base > (UINT64_MAX - slot->phys_size))) {
        return JANA_ERR_INVALID_ARG;
    }

    if ((img->magic != JANA_ELF_MAGIC) ||
        (img->elf_class != (uint8_t)JANA_ELF_CLASS64) ||
        (img->elf_data != (uint8_t)JANA_ELF_DATA2LSB) ||
        (img->elf_type != (uint16_t)JANA_ELF_ET_EXEC) ||
        (img->machine != (uint16_t)JANA_ELF_EM_X86_64) ||
        (img->phnum == 0U) ||
        (img->phnum > (uint16_t)JANA_SLOT_MAX_PHDRS)) {
        return JANA_ERR_INVALID_ARG;
    }

    if ((img->integrity_tag == 0ULL) ||
        (img->integrity_tag != jana_slot_compute_integrity(img))) {
        return JANA_ERR_INVALID_ARG;
    }

    phnum = (uint32_t)img->phnum;

    /*@
      loop invariant 0 <= i <= phnum;
      loop invariant \forall integer k; 0 <= k < i ==>
        (img->phdrs[k].memsz >= 1) &&
        (img->phdrs[k].vaddr >= slot->phys_base) &&
        (img->phdrs[k].memsz <= slot->phys_size) &&
        (img->phdrs[k].vaddr <= (slot->phys_base + slot->phys_size) - img->phdrs[k].memsz);
      loop assigns i, entry_covered;
      loop variant phnum - i;
    */
    for (i = 0U; i < phnum; i++) {
        const jana_elf64_phdr_t *ph = &img->phdrs[i];
        bool writable = false;
        bool executable = false;
        uint32_t j = 0U;
        uint64_t seg_i_start = 0ULL;
        uint64_t seg_i_end = 0ULL;
        uint64_t page_i_first = 0ULL;
        uint64_t page_i_last = 0ULL;

        if (ph->p_type != JANA_ELF_PT_LOAD) {
            return JANA_ERR_INVALID_ARG;
        }

        if ((ph->flags == 0U) || (ph->flags > JANA_ELF_PF_ALL_MASK)) {
            return JANA_ERR_INVALID_ARG;
        }

        writable = ((ph->flags & JANA_ELF_PF_W) != 0U);
        executable = ((ph->flags & JANA_ELF_PF_X) != 0U);

        /* Enforçamento estrito W^X por segmento */
        if (writable && executable) {
            return JANA_ERR_INVALID_ARG;
        }

        if ((ph->memsz == 0ULL) || (ph->filesz > ph->memsz)) {
            return JANA_ERR_INVALID_ARG;
        }

        if ((ph->vaddr < slot->phys_base) ||
            (ph->memsz > slot->phys_size) ||
            (ph->vaddr > ((slot->phys_base + slot->phys_size) - ph->memsz))) {
            return JANA_ERR_INVALID_ARG;
        }

        seg_i_start = ph->vaddr;
        seg_i_end = ph->vaddr + ph->memsz;
        page_i_first = seg_i_start & (~JANA_PAGE_MASK);
        page_i_last = (seg_i_end - 1ULL) & (~JANA_PAGE_MASK);

        /*@
          loop invariant 0 <= j <= i;
          loop assigns j;
          loop variant i - j;
        */
        for (j = 0U; j < i; j++) {
            const jana_elf64_phdr_t *prev = &img->phdrs[j];
            uint64_t seg_j_start = prev->vaddr;
            uint64_t seg_j_end = prev->vaddr + prev->memsz;
            uint64_t page_j_first = seg_j_start & (~JANA_PAGE_MASK);
            uint64_t page_j_last = (seg_j_end - 1ULL) & (~JANA_PAGE_MASK);

            if ((seg_i_start < seg_j_end) && (seg_j_start < seg_i_end)) {
                return JANA_ERR_INVALID_ARG;
            }

            if ((page_i_first <= page_j_last) && (page_j_first <= page_i_last) &&
                (((ph->flags | prev->flags) & (JANA_ELF_PF_W | JANA_ELF_PF_X)) ==
                 (JANA_ELF_PF_W | JANA_ELF_PF_X))) {
                return JANA_ERR_INVALID_ARG;
            }
        }

        if (executable &&
            (img->entry_vaddr >= ph->vaddr) &&
            (img->entry_vaddr < (ph->vaddr + ph->memsz))) {
            entry_covered = true;
        }
    }

    if (!entry_covered) {
        return JANA_ERR_INVALID_ARG;
    }

    return JANA_OK;
}

jana_status_t jana_slot_install(jana_slot_table_t *tbl,
                                uint32_t slot_id,
                                const jana_elf64_image_t *img,
                                uint32_t ipc_cap_mask)
{
    if ((tbl == NULL) || (img == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_slot_is_table_valid(tbl)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (tbl->op_mode != JANA_MODE_MAINTENANCE) {
        return JANA_ERR_DENIED;
    }

    if (slot_id >= tbl->num_slots) {
        return JANA_ERR_INVALID_ARG;
    }

    if (tbl->slots[slot_id].state != JANA_SLOT_EMPTY) {
        return JANA_ERR_INVALID_ARG;
    }

    if (jana_slot_validate_image_fit(&tbl->slots[slot_id], img) != JANA_OK) {
        return JANA_ERR_INVALID_ARG;
    }

    /*@ assert \separated(&tbl->slots[0 .. JANA_MAX_PARTITIONS - 1], &tbl->backing[slot_id]); */
    jana_slot_commit_install(&tbl->slots[slot_id], &tbl->backing[slot_id],
                             slot_id, img, ipc_cap_mask);

    return JANA_OK;
}

jana_status_t jana_slot_start(jana_slot_table_t *tbl, uint32_t slot_id)
{
    if (tbl == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_slot_is_table_valid(tbl)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (tbl->op_mode != JANA_MODE_MAINTENANCE) {
        return JANA_ERR_DENIED;
    }

    if (slot_id >= tbl->num_slots) {
        return JANA_ERR_INVALID_ARG;
    }

    if (tbl->slots[slot_id].state != JANA_SLOT_INSTALLED) {
        return JANA_ERR_INVALID_ARG;
    }

    tbl->slots[slot_id].quiesced = false;
    tbl->slots[slot_id].state = JANA_SLOT_RUNNING;
    return JANA_OK;
}

jana_status_t jana_slot_stop(jana_slot_table_t *tbl, uint32_t slot_id)
{
    if (tbl == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_slot_is_table_valid(tbl)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (tbl->op_mode != JANA_MODE_MAINTENANCE) {
        return JANA_ERR_DENIED;
    }

    if (slot_id >= tbl->num_slots) {
        return JANA_ERR_INVALID_ARG;
    }

    if (tbl->slots[slot_id].state != JANA_SLOT_RUNNING) {
        return JANA_ERR_INVALID_ARG;
    }

    tbl->slots[slot_id].quiesced = true;
    tbl->slots[slot_id].state = JANA_SLOT_INSTALLED;
    return JANA_OK;
}

jana_status_t jana_slot_uninstall(jana_slot_table_t *tbl, uint32_t slot_id)
{
    if (tbl == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_slot_is_table_valid(tbl)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (tbl->op_mode != JANA_MODE_MAINTENANCE) {
        return JANA_ERR_DENIED;
    }

    if (slot_id >= tbl->num_slots) {
        return JANA_ERR_INVALID_ARG;
    }

    if (tbl->slots[slot_id].state == JANA_SLOT_EMPTY) {
        return JANA_ERR_INVALID_ARG;
    }

    /*@ assert \separated(&tbl->slots[0 .. JANA_MAX_PARTITIONS - 1], &tbl->backing[slot_id]); */
    jana_slot_scrub_one(&tbl->slots[slot_id], &tbl->backing[slot_id], slot_id);

    return JANA_OK;
}
