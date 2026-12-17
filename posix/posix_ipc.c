/**
 * @file posix_ipc.c
 * @brief Implementação verificada de shm_open/mmap e mq_* POSIX sem heap.
 * @req HLR-IPC-004, HLR-POSIX-005, HLR-POSIX-001, HLR-SYS-003, HLR-SAFE-002
 * @llr LLR-IPC-001, LLR-IPC-002, LLR-IPC-003
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana/posix/jana_ipc.h"

#define JANA_IPC_IDX_3 3U

/*@
  requires \valid_read(name + (0 .. JANA_POSIX_IPC_NAME_MAX - 1));
  assigns \nothing;
  ensures (0 <= \result < JANA_POSIX_IPC_NAME_MAX);
*/
static uint32_t jana_ipc_parse_name_len(const char *name)
{
    uint32_t i = 0U;

    if (name[0] != '/') {
        return 0U;
    }

    /*@
      loop invariant 0 <= i <= JANA_POSIX_IPC_NAME_MAX;
      loop assigns i;
      loop variant JANA_POSIX_IPC_NAME_MAX - i;
    */
    for (i = 0U; i < JANA_POSIX_IPC_NAME_MAX; i++) {
        if (name[i] == '\0') {
            return i;
        }
    }

    return 0U;
}

/*@
  requires \valid_read(a + (0 .. JANA_POSIX_IPC_NAME_MAX - 1));
  requires \valid_read(b + (0 .. JANA_POSIX_IPC_NAME_MAX - 1));
  requires 1 <= len < JANA_POSIX_IPC_NAME_MAX;
  assigns \nothing;
*/
static bool jana_ipc_name_eq(const char *a, const char *b, uint32_t len)
{
    uint32_t i = 0U;

    /*@
      loop invariant 0 <= i <= len;
      loop assigns i;
      loop variant len - i;
    */
    for (i = 0U; i < len; i++) {
        if (a[i] != b[i]) {
            return false;
        }
    }

    return true;
}

/*@
  requires \valid(dst + (0 .. JANA_POSIX_IPC_NAME_MAX - 1));
  requires \valid_read(src + (0 .. JANA_POSIX_IPC_NAME_MAX - 1));
  requires \separated(dst + (0 .. JANA_POSIX_IPC_NAME_MAX - 1),
                      src + (0 .. JANA_POSIX_IPC_NAME_MAX - 1));
  requires 1 <= len < JANA_POSIX_IPC_NAME_MAX;
  assigns dst[0 .. JANA_POSIX_IPC_NAME_MAX - 1];
*/
static void jana_ipc_copy_name(char *dst, const char *src, uint32_t len)
{
    uint32_t i = 0U;

    /*@
      loop invariant 0 <= i <= JANA_POSIX_IPC_NAME_MAX;
      loop assigns i, dst[0 .. JANA_POSIX_IPC_NAME_MAX - 1];
      loop variant JANA_POSIX_IPC_NAME_MAX - i;
    */
    for (i = 0U; i < JANA_POSIX_IPC_NAME_MAX; i++) {
        if (i < len) {
            dst[i] = src[i];
        } else {
            dst[i] = '\0';
        }
    }
}

/*@
  requires \valid_read(s);
  assigns \nothing;
  ensures (\result == \true) <==> jana_ipc_valid_shm(s);
*/
static bool jana_ipc_is_one_shm_valid(const jana_shm_region_t *s)
{
    if (s->in_use &&
        ((s->size_bytes == 0U) ||
         (s->size_bytes > JANA_POSIX_SHM_SIZE) ||
         (s->name_len == 0U) ||
         (s->name_len >= JANA_POSIX_IPC_NAME_MAX))) {
        return false;
    }

    return true;
}

/*@
  requires \valid_read(m);
  assigns \nothing;
  ensures (\result == \true) <==> jana_ipc_valid_mq(m);
*/
static bool jana_ipc_is_one_mq_valid(const jana_mq_desc_t *m)
{
    if ((m->head >= JANA_POSIX_MQ_SLOTS) || (m->tail >= JANA_POSIX_MQ_SLOTS)) {
        return false;
    }

    if (m->in_use) {
        if ((m->maxmsg == 0U) ||
            (m->maxmsg > JANA_POSIX_MQ_MAXMSG) ||
            (m->msgsize == 0U) ||
            (m->msgsize > JANA_POSIX_MQ_MSGSIZE) ||
            (m->name_len == 0U) ||
            (m->name_len >= JANA_POSIX_IPC_NAME_MAX)) {
            return false;
        }
    }

    return true;
}

/*@
  requires \valid_read(tbl);
  assigns \nothing;
  ensures (\result == \true) <==> jana_ipc_valid_table(tbl);
*/
static bool jana_ipc_table_is_valid(const jana_ipc_table_t *tbl)
{
    uint32_t i = 0U;

    if (!tbl->initialized) {
        return false;
    }

    /*@
      loop invariant 0 <= i <= JANA_POSIX_MAX_SHM;
      loop invariant \forall integer k; 0 <= k < i ==>
        jana_ipc_valid_shm(&tbl->shm[k]);
      loop assigns i;
      loop variant JANA_POSIX_MAX_SHM - i;
    */
    for (i = 0U; i < JANA_POSIX_MAX_SHM; i++) {
        if (!jana_ipc_is_one_shm_valid(&tbl->shm[i])) {
            return false;
        }
    }

    /*@
      loop invariant 0 <= i <= JANA_POSIX_MAX_MQ;
      loop invariant \forall integer k; 0 <= k < i ==>
        jana_ipc_valid_mq(&tbl->mq[k]);
      loop assigns i;
      loop variant JANA_POSIX_MAX_MQ - i;
    */
    for (i = 0U; i < JANA_POSIX_MAX_MQ; i++) {
        if (!jana_ipc_is_one_mq_valid(&tbl->mq[i])) {
            return false;
        }
    }

    return true;
}

/* Reset of shm regions handled by jana_ipc_init_all_shm */

/*@
  requires \valid(ring);
  assigns *ring;
*/
static void jana_ipc_zero_mq_slots(jana_mq_ring_t *ring)
{
    uint32_t k = 0U;

    /*@
      loop invariant 0 <= k <= JANA_POSIX_MQ_SLOTS;
      loop assigns k, ring->slots[0 .. JANA_POSIX_MQ_SLOTS - 1];
      loop variant JANA_POSIX_MQ_SLOTS - k;
    */
    for (k = 0U; k < JANA_POSIX_MQ_SLOTS; k++) {
        uint32_t b = 0U;
        ring->slots[k].len = 0U;
        ring->slots[k].prio = 0U;
        /*@
          loop invariant 0 <= b <= JANA_POSIX_MQ_MSGSIZE;
          loop assigns b, ring->slots[k].bytes[0 .. JANA_POSIX_MQ_MSGSIZE - 1];
          loop variant JANA_POSIX_MQ_MSGSIZE - b;
        */
        while (b < JANA_POSIX_MQ_MSGSIZE) {
            ring->slots[k].bytes[b] = 0U;
            b += 1U;
        }
    }
}

/*@
  requires \valid(m);
  assigns m->head, m->tail, m->maxmsg, m->msgsize, m->open_flags, m->name_len,
          m->in_use, m->open, m->reserved0, m->reserved1,
          m->name[0 .. JANA_POSIX_IPC_NAME_MAX - 1];
  ensures jana_ipc_valid_mq(m);
  ensures m->in_use == \false;
*/
static void jana_ipc_reset_mq_desc(jana_mq_desc_t *m)
{
    uint32_t n = 0U;

    m->head = 0U;
    m->tail = 0U;
    m->maxmsg = 0U;
    m->msgsize = 0U;
    m->open_flags = 0U;
    m->name_len = 0U;
    m->in_use = false;
    m->open = false;
    m->reserved0 = 0U;
    m->reserved1 = 0U;

    /*@
      loop invariant 0 <= n <= JANA_POSIX_IPC_NAME_MAX;
      loop assigns n, m->name[0 .. JANA_POSIX_IPC_NAME_MAX - 1];
      loop variant JANA_POSIX_IPC_NAME_MAX - n;
    */
    for (n = 0U; n < JANA_POSIX_IPC_NAME_MAX; n++) {
        m->name[n] = '\0';
    }
}

/*@
  requires \valid(mq);
  requires \valid(slot);
  requires \valid_read(msg + (0 .. msg_len - 1));
  requires \separated(mq, slot, msg + (0 .. msg_len - 1));
  requires jana_ipc_valid_mq(mq);
  requires mq->in_use == \true;
  requires msg_len <= mq->msgsize;
  assigns mq->head, *slot;
  ensures jana_ipc_valid_mq(mq);
*/
static void jana_ipc_mq_push_slot(jana_mq_desc_t *mq,
                                  jana_mq_slot_t *slot,
                                  const uint8_t *msg,
                                  uint32_t msg_len,
                                  uint32_t prio)
{
    uint32_t cur_head = mq->head;
    uint32_t next_head = (cur_head + 1U) % JANA_POSIX_MQ_SLOTS;
    uint32_t k = 0U;

    slot->len = msg_len;
    slot->prio = prio;

    /*@
      loop invariant 0 <= k <= msg_len;
      loop assigns k, slot->bytes[0 .. JANA_POSIX_MQ_MSGSIZE - 1];
      loop variant msg_len - k;
    */
    for (k = 0U; k < msg_len; k++) {
        slot->bytes[k] = msg[k];
    }

    mq->head = next_head;
}

/*@
  requires \valid(mq);
  requires \valid_read(slot);
  requires jana_ipc_valid_mq(mq);
  requires mq->in_use == \true;
  requires \valid(out_buf + (0 .. mq->msgsize - 1));
  requires \valid(out_len);
  requires \valid(out_prio);
  requires \separated(mq, slot, out_buf + (0 .. mq->msgsize - 1), out_len, out_prio);
  requires mq->msgsize <= buf_len;
  assigns mq->tail, out_buf[0 .. mq->msgsize - 1], *out_len, *out_prio;
  ensures jana_ipc_valid_mq(mq);
  ensures *out_len <= buf_len;
*/
static void jana_ipc_mq_pop_slot(jana_mq_desc_t *mq,
                                 const jana_mq_slot_t *slot,
                                 uint8_t *out_buf,
                                 size_t buf_len,
                                 size_t *out_len,
                                 uint32_t *out_prio)
{
    uint32_t cur_tail = mq->tail;
    uint32_t copy_len = slot->len;
    uint32_t k = 0U;

    (void)buf_len;
    if (copy_len > mq->msgsize) {
        copy_len = mq->msgsize;
    }
    /*@
      loop invariant 0 <= k <= copy_len;
      loop assigns k, out_buf[0 .. copy_len - 1];
      loop variant copy_len - k;
    */
    for (k = 0U; k < copy_len; k++) {
        out_buf[k] = slot->bytes[k];
    }

    *out_len = (size_t)copy_len;
    *out_prio = slot->prio;
    mq->tail = (cur_tail + 1U) % JANA_POSIX_MQ_SLOTS;
}

/*@
  requires \valid(m);
  requires \valid(ring);
  requires \valid_read(name + (0 .. JANA_POSIX_IPC_NAME_MAX - 1));
  requires \separated(m, ring, name + (0 .. JANA_POSIX_IPC_NAME_MAX - 1));
  requires 1 <= maxmsg <= JANA_POSIX_MQ_MAXMSG;
  requires 1 <= msgsize <= JANA_POSIX_MQ_MSGSIZE;
  requires 1 <= nlen < JANA_POSIX_IPC_NAME_MAX;
  assigns m->head, m->tail, m->maxmsg, m->msgsize, m->open_flags, m->name_len,
          m->in_use, m->open, m->reserved0, m->reserved1,
          m->name[0 .. JANA_POSIX_IPC_NAME_MAX - 1], *ring;
  ensures jana_ipc_valid_mq(m);
*/
static void jana_ipc_commit_mq_open(jana_mq_desc_t *m,
                                    jana_mq_ring_t *ring,
                                    const char *name,
                                    uint32_t nlen,
                                    uint32_t oflag,
                                    uint32_t maxmsg,
                                    uint32_t msgsize)
{
    jana_ipc_zero_mq_slots(ring);
    jana_ipc_reset_mq_desc(m);
    m->maxmsg = maxmsg;
    m->msgsize = msgsize;
    m->open_flags = oflag;
    m->name_len = nlen;
    jana_ipc_copy_name(m->name, name, nlen);
    m->in_use = true;
    m->open = true;
}

/*@
  requires \valid(shm + (0 .. JANA_POSIX_MAX_SHM - 1));
  assigns shm[0 .. JANA_POSIX_MAX_SHM - 1];
  ensures \forall integer k; 0 <= k < JANA_POSIX_MAX_SHM ==>
    jana_ipc_valid_shm(&shm[k]);
*/
static void jana_ipc_init_all_shm(jana_shm_region_t *shm)
{
    uint32_t i = 0U;

    /*@
      loop invariant 0 <= i <= JANA_POSIX_MAX_SHM;
      loop invariant \forall integer a; 0 <= a < i ==>
        ((shm[a].in_use == \false));
      loop assigns i, shm[0 .. JANA_POSIX_MAX_SHM - 1];
      loop variant JANA_POSIX_MAX_SHM - i;
    */
    for (i = 0U; i < JANA_POSIX_MAX_SHM; i++) {
        uint32_t n = 0U;
        shm[i].phys_base = 0ULL;
        shm[i].size_bytes = 0U;
        shm[i].open_flags = 0U;
        shm[i].map_count = 0U;
        shm[i].name_len = 0U;
        /*@
          loop invariant 0 <= n <= JANA_POSIX_IPC_NAME_MAX;
          loop assigns n, shm[i].name[0 .. JANA_POSIX_IPC_NAME_MAX - 1];
          loop variant JANA_POSIX_IPC_NAME_MAX - n;
        */
        for (n = 0U; n < JANA_POSIX_IPC_NAME_MAX; n++) {
            shm[i].name[n] = '\0';
        }
        shm[i].in_use = false;
        shm[i].open = false;
        shm[i].ivshmem_backed = false;
        shm[i].reserved0 = 0U;
    }
}

/*@
  requires \valid(mq + (0 .. JANA_POSIX_MAX_MQ - 1));
  assigns mq[0 .. JANA_POSIX_MAX_MQ - 1];
  ensures \forall integer k; 0 <= k < JANA_POSIX_MAX_MQ ==>
    jana_ipc_valid_mq(&mq[k]);
*/
static void jana_ipc_init_all_mq(jana_mq_desc_t *mq)
{
    uint32_t i = 0U;

    /*@
      loop invariant 0 <= i <= JANA_POSIX_MAX_MQ;
      loop invariant \forall integer a; 0 <= a < i ==>
        ((mq[a].head < JANA_POSIX_MQ_SLOTS) &&
         (mq[a].tail < JANA_POSIX_MQ_SLOTS) &&
         (mq[a].in_use == \false));
      loop assigns i, mq[0 .. JANA_POSIX_MAX_MQ - 1];
      loop variant JANA_POSIX_MAX_MQ - i;
    */
    for (i = 0U; i < JANA_POSIX_MAX_MQ; i++) {
        uint32_t n = 0U;
        mq[i].head = 0U;
        mq[i].tail = 0U;
        mq[i].maxmsg = 0U;
        mq[i].msgsize = 0U;
        mq[i].open_flags = 0U;
        mq[i].name_len = 0U;
        mq[i].in_use = false;
        mq[i].open = false;
        mq[i].reserved0 = 0U;
        mq[i].reserved1 = 0U;
        /*@
          loop invariant 0 <= n <= JANA_POSIX_IPC_NAME_MAX;
          loop assigns n, mq[i].name[0 .. JANA_POSIX_IPC_NAME_MAX - 1];
          loop variant JANA_POSIX_IPC_NAME_MAX - n;
        */
        for (n = 0U; n < JANA_POSIX_IPC_NAME_MAX; n++) {
            mq[i].name[n] = '\0';
        }
    }
}

int32_t jana_ipc_table_init(jana_ipc_table_t *tbl)
{
    uint32_t i = 0U;

    if (tbl == NULL) {
        return -JANA_EINVAL;
    }

    /*@
      loop invariant 0 <= i <= JANA_POSIX_MAX_MQ;
      loop assigns i, tbl->mq_slots[0 .. JANA_POSIX_MAX_MQ - 1];
      loop variant JANA_POSIX_MAX_MQ - i;
    */
    for (i = 0U; i < JANA_POSIX_MAX_MQ; i++) {
        jana_ipc_zero_mq_slots(&tbl->mq_slots[i]);
    }

    tbl->initialized = true;
    tbl->reserved0 = 0U;
    tbl->reserved1 = 0U;
    tbl->reserved2 = 0U;

    jana_ipc_init_all_shm(tbl->shm);
    jana_ipc_init_all_mq(tbl->mq);

    return JANA_POSIX_OK;
}

int32_t jana_posix_shm_open(jana_ipc_table_t *tbl,
                            const char *name,
                            uint32_t oflag,
                            uint64_t phys_base,
                            int32_t *out_fd)
{
    uint32_t nlen = 0U;
    uint32_t acc = oflag & JANA_O_ACCMODE;
    uint32_t i = 0U;
    uint32_t free_idx = JANA_POSIX_MAX_SHM;

    if ((tbl == NULL) || (name == NULL) || (out_fd == NULL)) {
        return -JANA_EINVAL;
    }

    if (!jana_ipc_table_is_valid(tbl)) {
        return -JANA_EINVAL;
    }

    if ((acc != JANA_O_RDONLY) && (acc != JANA_O_RDWR)) {
        return -JANA_EINVAL;
    }

    nlen = jana_ipc_parse_name_len(name);
    if ((nlen == 0U) || (nlen >= JANA_POSIX_IPC_NAME_MAX)) {
        return -JANA_EINVAL;
    }

    /*@
      loop invariant 0 <= i <= JANA_POSIX_MAX_SHM;
      loop invariant free_idx <= JANA_POSIX_MAX_SHM;
      loop invariant (free_idx < JANA_POSIX_MAX_SHM) ==> (tbl->shm[free_idx].in_use == \false);
      loop assigns i, free_idx;
      loop variant JANA_POSIX_MAX_SHM - i;
    */
    for (i = 0U; i < JANA_POSIX_MAX_SHM; i++) {
        if (tbl->shm[i].in_use) {
            if ((tbl->shm[i].name_len == nlen) &&
                jana_ipc_name_eq(tbl->shm[i].name, name, nlen)) {
                if (((oflag & JANA_O_CREAT) != 0U) && ((oflag & JANA_O_EXCL) != 0U)) {
                    return -JANA_EEXIST;
                }
                tbl->shm[i].open = true;
                tbl->shm[i].open_flags = oflag;
                *out_fd = JANA_POSIX_SHM_FD_BASE + (int32_t)i;
                return JANA_POSIX_OK;
            }
        } else if (free_idx == JANA_POSIX_MAX_SHM) {
            free_idx = i;
        } else {
            /* ja possui slot livre */
        }
    }

    if ((oflag & JANA_O_CREAT) == 0U) {
        return -JANA_ENOENT;
    }

    if (free_idx >= JANA_POSIX_MAX_SHM) {
        return -JANA_ENOMEM;
    }

    tbl->shm[free_idx].phys_base = phys_base;
    tbl->shm[free_idx].size_bytes = JANA_POSIX_SHM_SIZE;
    tbl->shm[free_idx].open_flags = oflag;
    tbl->shm[free_idx].map_count = 0U;
    tbl->shm[free_idx].name_len = nlen;
    jana_ipc_copy_name(tbl->shm[free_idx].name, name, nlen);
    tbl->shm[free_idx].in_use = true;
    tbl->shm[free_idx].open = true;
    tbl->shm[free_idx].ivshmem_backed = (phys_base != 0ULL);
    tbl->shm[free_idx].reserved0 = 0U;

    *out_fd = JANA_POSIX_SHM_FD_BASE + (int32_t)free_idx;
    return JANA_POSIX_OK;
}

int32_t jana_posix_shm_mmap(jana_ipc_table_t *tbl,
                            int32_t fd,
                            size_t length,
                            uint32_t prot,
                            uint32_t flags,
                            uint32_t offset,
                            uint32_t *out_slot,
                            uint32_t *out_offset)
{
    int32_t rel = 0;
    uint32_t slot = 0U;
    const jana_shm_region_t *reg = NULL;
    uint32_t acc = 0U;

    if ((tbl == NULL) || (out_slot == NULL) || (out_offset == NULL)) {
        return -JANA_EINVAL;
    }

    if (!jana_ipc_table_is_valid(tbl)) {
        return -JANA_EINVAL;
    }

    if ((fd < JANA_POSIX_SHM_FD_BASE) ||
        (fd >= (JANA_POSIX_SHM_FD_BASE + (int32_t)JANA_POSIX_MAX_SHM))) {
        return -JANA_EBADF;
    }

    rel = fd - JANA_POSIX_SHM_FD_BASE;
    slot = (uint32_t)rel;
    reg = &tbl->shm[slot];
    if (!reg->in_use || !reg->open) {
        return -JANA_EBADF;
    }

    if ((prot > JANA_PROT_ALL_MASK) ||
        (((prot & JANA_PROT_WRITE) != 0U) && ((prot & JANA_PROT_EXEC) != 0U))) {
        return -JANA_EINVAL;
    }

    if ((flags != JANA_MAP_SHARED) && (flags != JANA_MAP_PRIVATE)) {
        return -JANA_EINVAL;
    }

    acc = reg->open_flags & JANA_O_ACCMODE;
    if (((prot & JANA_PROT_WRITE) != 0U) && (acc == JANA_O_RDONLY)) {
        return -JANA_EACCES;
    }

    if ((length == 0U) ||
        (length > (size_t)reg->size_bytes) ||
        (offset > (reg->size_bytes - (uint32_t)length))) {
        return -JANA_EINVAL;
    }

    if (tbl->shm[slot].map_count < UINT32_MAX) {
        tbl->shm[slot].map_count += 1U;
    }
    *out_slot = slot;
    *out_offset = offset;
    return JANA_POSIX_OK;
}

int32_t jana_posix_shm_munmap(jana_ipc_table_t *tbl, uint32_t slot, size_t length)
{
    if (tbl == NULL) {
        return -JANA_EINVAL;
    }

    if (!jana_ipc_table_is_valid(tbl) ||
        (slot >= JANA_POSIX_MAX_SHM) ||
        (length == 0U) ||
        (length > (size_t)JANA_POSIX_SHM_SIZE)) {
        return -JANA_EINVAL;
    }

    if (!tbl->shm[slot].in_use || (tbl->shm[slot].map_count == 0U)) {
        return -JANA_EINVAL;
    }

    tbl->shm[slot].map_count -= 1U;
    if ((tbl->shm[slot].map_count == 0U) && (!tbl->shm[slot].open)) {
        tbl->shm[slot].in_use = false;
    }

    return JANA_POSIX_OK;
}

int32_t jana_posix_shm_close(jana_ipc_table_t *tbl, int32_t fd)
{
    int32_t rel = 0;
    uint32_t slot = 0U;

    if (tbl == NULL) {
        return -JANA_EINVAL;
    }

    if (!jana_ipc_table_is_valid(tbl)) {
        return -JANA_EINVAL;
    }

    if ((fd < JANA_POSIX_SHM_FD_BASE) ||
        (fd >= (JANA_POSIX_SHM_FD_BASE + (int32_t)JANA_POSIX_MAX_SHM))) {
        return -JANA_EBADF;
    }

    rel = fd - JANA_POSIX_SHM_FD_BASE;
    slot = (uint32_t)rel;
    if (!tbl->shm[slot].in_use || !tbl->shm[slot].open) {
        return -JANA_EBADF;
    }

    tbl->shm[slot].open = false;
    if (tbl->shm[slot].map_count == 0U) {
        tbl->shm[slot].in_use = false;
    }

    return JANA_POSIX_OK;
}

int32_t jana_posix_mq_open(jana_ipc_table_t *tbl,
                           const char *name,
                           uint32_t oflag,
                           uint32_t maxmsg,
                           uint32_t msgsize,
                           int32_t *out_mqd)
{
    uint32_t nlen = 0U;
    uint32_t acc = oflag & JANA_O_ACCMODE;
    uint32_t i = 0U;
    uint32_t free_idx = JANA_POSIX_MAX_MQ;

    if ((tbl == NULL) || (name == NULL) || (out_mqd == NULL)) {
        return -JANA_EINVAL;
    }

    if (!jana_ipc_table_is_valid(tbl)) {
        return -JANA_EINVAL;
    }

    if ((acc != JANA_O_RDONLY) && (acc != JANA_O_WRONLY) && (acc != JANA_O_RDWR)) {
        return -JANA_EINVAL;
    }

    nlen = jana_ipc_parse_name_len(name);
    if ((nlen == 0U) || (nlen >= JANA_POSIX_IPC_NAME_MAX)) {
        return -JANA_EINVAL;
    }

    /*@
      loop invariant 0 <= i <= JANA_POSIX_MAX_MQ;
      loop invariant free_idx <= JANA_POSIX_MAX_MQ;
      loop invariant (free_idx < JANA_POSIX_MAX_MQ) ==> (tbl->mq[free_idx].in_use == \false);
      loop assigns i, free_idx;
      loop variant JANA_POSIX_MAX_MQ - i;
    */
    for (i = 0U; i < JANA_POSIX_MAX_MQ; i++) {
        if (tbl->mq[i].in_use) {
            if ((tbl->mq[i].name_len == nlen) &&
                jana_ipc_name_eq(tbl->mq[i].name, name, nlen)) {
                if (((oflag & JANA_O_CREAT) != 0U) && ((oflag & JANA_O_EXCL) != 0U)) {
                    return -JANA_EEXIST;
                }
                tbl->mq[i].open = true;
                tbl->mq[i].open_flags = oflag;
                *out_mqd = JANA_POSIX_MQD_BASE + (int32_t)i;
                return JANA_POSIX_OK;
            }
        } else if (free_idx == JANA_POSIX_MAX_MQ) {
            free_idx = i;
        } else {
            /* ja possui slot livre */
        }
    }

    if ((oflag & JANA_O_CREAT) == 0U) {
        return -JANA_ENOENT;
    }

    if ((maxmsg == 0U) || (maxmsg > JANA_POSIX_MQ_MAXMSG) ||
        (msgsize == 0U) || (msgsize > JANA_POSIX_MQ_MSGSIZE)) {
        return -JANA_EINVAL;
    }

    if (free_idx >= JANA_POSIX_MAX_MQ) {
        return -JANA_ENOMEM;
    }

    if (free_idx == 0U) {
        jana_ipc_commit_mq_open(&tbl->mq[0], &tbl->mq_slots[0],
                                name, nlen, oflag, maxmsg, msgsize);
    } else if (free_idx == 1U) {
        jana_ipc_commit_mq_open(&tbl->mq[1], &tbl->mq_slots[1],
                                name, nlen, oflag, maxmsg, msgsize);
    } else if (free_idx == 2U) {
        jana_ipc_commit_mq_open(&tbl->mq[2], &tbl->mq_slots[2],
                                name, nlen, oflag, maxmsg, msgsize);
    } else {
        jana_ipc_commit_mq_open(&tbl->mq[JANA_IPC_IDX_3], &tbl->mq_slots[JANA_IPC_IDX_3],
                                name, nlen, oflag, maxmsg, msgsize);
    }

    *out_mqd = JANA_POSIX_MQD_BASE + (int32_t)free_idx;
    return JANA_POSIX_OK;
}

int32_t jana_posix_mq_send(jana_ipc_table_t *tbl,
                           int32_t mqdes,
                           const uint8_t *msg,
                           size_t msg_len,
                           uint32_t prio)
{
    int32_t rel = 0;
    uint32_t idx = 0U;
    const jana_mq_desc_t *mq = NULL;
    uint32_t acc = 0U;
    uint32_t used = 0U;

    if ((tbl == NULL) || (msg == NULL)) {
        return -JANA_EINVAL;
    }

    if (!jana_ipc_table_is_valid(tbl)) {
        return -JANA_EINVAL;
    }

    if ((mqdes < JANA_POSIX_MQD_BASE) ||
        (mqdes >= (JANA_POSIX_MQD_BASE + (int32_t)JANA_POSIX_MAX_MQ))) {
        return -JANA_EBADF;
    }

    rel = mqdes - JANA_POSIX_MQD_BASE;
    idx = (uint32_t)rel;
    mq = &tbl->mq[idx];
    if (!mq->in_use || !mq->open) {
        return -JANA_EBADF;
    }

    acc = mq->open_flags & JANA_O_ACCMODE;
    if ((acc != JANA_O_WRONLY) && (acc != JANA_O_RDWR)) {
        return -JANA_EACCES;
    }

    if (msg_len > (size_t)mq->msgsize) {
        return -JANA_EMSGSIZE;
    }

    if (mq->head >= mq->tail) {
        used = mq->head - mq->tail;
    } else {
        used = (JANA_POSIX_MQ_SLOTS - mq->tail) + mq->head;
    }

    if (used >= mq->maxmsg) {
        return -JANA_EAGAIN;
    }

    /*@ assert \separated(&tbl->shm[0 .. JANA_POSIX_MAX_SHM - 1],
                          &tbl->mq_slots[idx].slots[mq->head]); */
    /*@ assert \separated(&tbl->mq[0 .. JANA_POSIX_MAX_MQ - 1],
                          &tbl->mq_slots[idx].slots[mq->head]); */
    jana_ipc_mq_push_slot(&tbl->mq[idx], &tbl->mq_slots[idx].slots[mq->head],
                          msg, (uint32_t)msg_len, prio);
    return JANA_POSIX_OK;
}

int32_t jana_posix_mq_receive(jana_ipc_table_t *tbl,
                              int32_t mqdes,
                              uint8_t *out_buf,
                              size_t buf_len,
                              size_t *out_len,
                              uint32_t *out_prio)
{
    int32_t rel = 0;
    uint32_t idx = 0U;
    jana_mq_desc_t *mq = NULL;
    uint32_t acc = 0U;

    if ((tbl == NULL) || (out_buf == NULL) || (out_len == NULL) || (out_prio == NULL)) {
        return -JANA_EINVAL;
    }

    if (!jana_ipc_table_is_valid(tbl)) {
        return -JANA_EINVAL;
    }

    if ((mqdes < JANA_POSIX_MQD_BASE) ||
        (mqdes >= (JANA_POSIX_MQD_BASE + (int32_t)JANA_POSIX_MAX_MQ))) {
        return -JANA_EBADF;
    }

    rel = mqdes - JANA_POSIX_MQD_BASE;
    idx = (uint32_t)rel;
    mq = &tbl->mq[idx];
    if (!mq->in_use || !mq->open) {
        return -JANA_EBADF;
    }

    acc = mq->open_flags & JANA_O_ACCMODE;
    if ((acc != JANA_O_RDONLY) && (acc != JANA_O_RDWR)) {
        return -JANA_EACCES;
    }

    if (buf_len < (size_t)mq->msgsize) {
        return -JANA_EMSGSIZE;
    }

    if (mq->head == mq->tail) {
        return -JANA_EAGAIN;
    }

    if (tbl->mq_slots[idx].slots[mq->tail].len > mq->msgsize) {
        return -JANA_EINVAL;
    }

    jana_ipc_mq_pop_slot(mq, &tbl->mq_slots[idx].slots[mq->tail],
                         out_buf, buf_len, out_len, out_prio);
    return JANA_POSIX_OK;
}

int32_t jana_posix_mq_close(jana_ipc_table_t *tbl, int32_t mqdes)
{
    int32_t rel = 0;
    uint32_t idx = 0U;

    if (tbl == NULL) {
        return -JANA_EINVAL;
    }

    if (!jana_ipc_table_is_valid(tbl)) {
        return -JANA_EINVAL;
    }

    if ((mqdes < JANA_POSIX_MQD_BASE) ||
        (mqdes >= (JANA_POSIX_MQD_BASE + (int32_t)JANA_POSIX_MAX_MQ))) {
        return -JANA_EBADF;
    }

    rel = mqdes - JANA_POSIX_MQD_BASE;
    idx = (uint32_t)rel;
    if (!tbl->mq[idx].in_use || !tbl->mq[idx].open) {
        return -JANA_EBADF;
    }

    /*@ assert \separated(&tbl->shm[0 .. JANA_POSIX_MAX_SHM - 1], &tbl->mq_slots[idx]); */
    /*@ assert \separated(&tbl->mq[0 .. JANA_POSIX_MAX_MQ - 1], &tbl->mq_slots[idx]); */
    jana_ipc_zero_mq_slots(&tbl->mq_slots[idx]);
    jana_ipc_reset_mq_desc(&tbl->mq[idx]);
    return JANA_POSIX_OK;
}
