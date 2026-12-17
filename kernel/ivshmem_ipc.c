/**
 * @file ivshmem_ipc.c
 * @brief Implementação verificada SPSC lock-free bidirecional sobre IVSHMEM hv-land.
 * @req HLR-IPC-003, HLR-SYS-003, HLR-SAFE-002
 * @llr LLR-IVSHMEM-003, LLR-IVSHMEM-004
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana/ivshmem_ipc.h"

/*@
  requires \valid_read(ptr);
  assigns \nothing;
  ensures \result == *ptr;
*/
static inline uint32_t jana_ivshmem_load_acquire(const uint32_t *ptr)
{
#if !defined(__FRAMAC__) && !defined(CBMC) && !defined(__CPPCHECK__)
    return __atomic_load_n(ptr, __ATOMIC_ACQUIRE);
#else
    return *ptr;
#endif
}

/*@
  requires \valid(ptr);
  assigns *ptr;
  ensures *ptr == val;
*/
static inline void jana_ivshmem_store_release(uint32_t *ptr, uint32_t val)
{
#if !defined(__FRAMAC__) && !defined(CBMC) && !defined(__CPPCHECK__)
    __atomic_store_n(ptr, val, __ATOMIC_RELEASE);
#else
    *ptr = val;
#endif
}

/*@
  requires \valid(dst);
  requires \valid_read(src);
  requires \separated(dst, src);
  assigns *dst;
  ensures dst->seq == src->seq;
  ensures dst->msg_type == src->msg_type;
  ensures dst->payload_bytes == src->payload_bytes;
*/
static void jana_ivshmem_copy_msg(jana_ivshmem_msg_t *dst, const jana_ivshmem_msg_t *src)
{
    uint32_t w = 0U;

    dst->seq = src->seq;
    dst->msg_type = src->msg_type;
    dst->payload_bytes = src->payload_bytes;

    /*@
      loop invariant 0 <= w <= JANA_IVSHMEM_IPC_WORDS;
      loop assigns w, dst->words[0 .. JANA_IVSHMEM_IPC_WORDS - 1];
      loop variant JANA_IVSHMEM_IPC_WORDS - w;
    */
    for (w = 0U; w < JANA_IVSHMEM_IPC_WORDS; w++) {
        dst->words[w] = src->words[w];
    }
}

/*@
  requires \valid(ring);
  assigns *ring;
  ensures jana_ivshmem_valid_ring(ring);
  ensures (ring->head == 0) && (ring->tail == 0);
*/
static void jana_ivshmem_zero_ring(jana_ivshmem_ring_t *ring)
{
    uint32_t i = 0U;

    ring->head = 0U;
    ring->tail = 0U;

    /*@
      loop invariant 0 <= i <= JANA_IVSHMEM_IPC_SLOTS;
      loop assigns i, ring->slots[0 .. JANA_IVSHMEM_IPC_SLOTS - 1];
      loop variant JANA_IVSHMEM_IPC_SLOTS - i;
    */
    for (i = 0U; i < JANA_IVSHMEM_IPC_SLOTS; i++) {
        uint32_t w = 0U;
        ring->slots[i].seq = 0ULL;
        ring->slots[i].msg_type = 0U;
        ring->slots[i].payload_bytes = 0U;

        /*@
          loop invariant 0 <= w <= JANA_IVSHMEM_IPC_WORDS;
          loop assigns w, ring->slots[i].words[0 .. JANA_IVSHMEM_IPC_WORDS - 1];
          loop variant JANA_IVSHMEM_IPC_WORDS - w;
        */
        while (w < JANA_IVSHMEM_IPC_WORDS) {
            ring->slots[i].words[w] = 0ULL;
            w += 1U;
        }
    }
}

/*@
  requires \valid_read(w);
  assigns \nothing;
  ensures (\result == \true) <==> jana_ivshmem_valid_wire(w);
*/
static bool jana_ivshmem_is_wire_valid(const jana_ivshmem_wire_t *w)
{
    if ((w->magic != JANA_IVSHMEM_IPC_MAGIC) ||
        (w->version != JANA_IVSHMEM_IPC_VERSION) ||
        (w->ring_slots != JANA_IVSHMEM_IPC_SLOTS) ||
        (w->msg_words != JANA_IVSHMEM_IPC_WORDS) ||
        (w->rtos_ready != 1U)) {
        return false;
    }

    if ((w->rtos_to_linux.head >= JANA_IVSHMEM_IPC_SLOTS) ||
        (w->rtos_to_linux.tail >= JANA_IVSHMEM_IPC_SLOTS) ||
        (w->linux_to_rtos.head >= JANA_IVSHMEM_IPC_SLOTS) ||
        (w->linux_to_rtos.tail >= JANA_IVSHMEM_IPC_SLOTS)) {
        return false;
    }

    return true;
}

/*@
  requires \valid(ring);
  requires \valid_read(msg);
  requires \separated(ring, msg);
  requires jana_ivshmem_valid_ring(ring);
  requires msg->payload_bytes <= JANA_IVSHMEM_IPC_MAX_BYTES;
  assigns ring->head, ring->slots[0 .. JANA_IVSHMEM_IPC_SLOTS - 1];
  ensures (\result == JANA_OK) || (\result == JANA_ERR_OVERFLOW);
  ensures jana_ivshmem_valid_ring(ring);
  ensures (\result == JANA_OK) ==>
    (ring->head == (\old(ring->head) + 1) % JANA_IVSHMEM_IPC_SLOTS);
  ensures ring->tail == \old(ring->tail);
*/
static jana_status_t jana_ivshmem_ring_enqueue(jana_ivshmem_ring_t *ring,
                                               const jana_ivshmem_msg_t *msg)
{
    uint32_t cur_head = ring->head;
    uint32_t cur_tail = jana_ivshmem_load_acquire(&ring->tail);
    uint32_t next_head = 0U;

    if ((cur_head >= JANA_IVSHMEM_IPC_SLOTS) || (cur_tail >= JANA_IVSHMEM_IPC_SLOTS)) {
        return JANA_ERR_OVERFLOW;
    }

    next_head = (cur_head + 1U) % JANA_IVSHMEM_IPC_SLOTS;
    if (next_head == cur_tail) {
        return JANA_ERR_OVERFLOW;
    }

    jana_ivshmem_copy_msg(&ring->slots[cur_head], msg);
    jana_ivshmem_store_release(&ring->head, next_head);
    return JANA_OK;
}

/*@
  requires \valid(ring);
  requires \valid(out_msg);
  requires \separated(ring, out_msg);
  requires jana_ivshmem_valid_ring(ring);
  assigns ring->tail, *out_msg;
  ensures (\result == JANA_OK) || (\result == JANA_ERR_EMPTY) || (\result == JANA_ERR_NOT_INITIALIZED);
  ensures jana_ivshmem_valid_ring(ring);
  ensures (\result == JANA_OK) ==> jana_ivshmem_valid_msg(out_msg);
  ensures (\result == JANA_OK) ==>
    (ring->tail == (\old(ring->tail) + 1) % JANA_IVSHMEM_IPC_SLOTS);
  ensures ring->head == \old(ring->head);
*/
static jana_status_t jana_ivshmem_ring_dequeue(jana_ivshmem_ring_t *ring,
                                               jana_ivshmem_msg_t *out_msg)
{
    uint32_t cur_head = jana_ivshmem_load_acquire(&ring->head);
    uint32_t cur_tail = ring->tail;
    uint32_t next_tail = 0U;

    if ((cur_head >= JANA_IVSHMEM_IPC_SLOTS) || (cur_tail >= JANA_IVSHMEM_IPC_SLOTS)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (cur_head == cur_tail) {
        return JANA_ERR_EMPTY;
    }

    if (ring->slots[cur_tail].payload_bytes > JANA_IVSHMEM_IPC_MAX_BYTES) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    jana_ivshmem_copy_msg(out_msg, &ring->slots[cur_tail]);
    next_tail = (cur_tail + 1U) % JANA_IVSHMEM_IPC_SLOTS;
    jana_ivshmem_store_release(&ring->tail, next_tail);
    return JANA_OK;
}

jana_status_t jana_ivshmem_wire_init(jana_ivshmem_wire_t *wire)
{
    if (wire == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    wire->rtos_heartbeat = 0ULL;
    wire->linux_heartbeat = 0ULL;
    wire->magic = JANA_IVSHMEM_IPC_MAGIC;
    wire->version = JANA_IVSHMEM_IPC_VERSION;
    wire->ring_slots = JANA_IVSHMEM_IPC_SLOTS;
    wire->msg_words = JANA_IVSHMEM_IPC_WORDS;
    wire->rtos_ready = 1U;
    wire->linux_ready = 0U;

    jana_ivshmem_zero_ring(&wire->rtos_to_linux);
    jana_ivshmem_zero_ring(&wire->linux_to_rtos);
    return JANA_OK;
}

jana_status_t jana_ivshmem_wire_validate(const jana_ivshmem_wire_t *wire)
{
    if (wire == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_ivshmem_is_wire_valid(wire)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    return JANA_OK;
}

jana_status_t jana_ivshmem_ring_count(const jana_ivshmem_wire_t *wire,
                                      jana_ivshmem_dir_t dir,
                                      uint32_t *out_count)
{
    const jana_ivshmem_ring_t *ring = NULL;
    uint32_t cur_head = 0U;
    uint32_t cur_tail = 0U;

    if ((wire == NULL) || (out_count == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if ((dir != JANA_IVSHMEM_DIR_RTOS_TO_LINUX) &&
        (dir != JANA_IVSHMEM_DIR_LINUX_TO_RTOS)) {
        return JANA_ERR_INVALID_ARG;
    }

    if (!jana_ivshmem_is_wire_valid(wire)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    ring = (dir == JANA_IVSHMEM_DIR_RTOS_TO_LINUX)
               ? &wire->rtos_to_linux
               : &wire->linux_to_rtos;

    cur_head = jana_ivshmem_load_acquire(&ring->head);
    cur_tail = jana_ivshmem_load_acquire(&ring->tail);

    if ((cur_head >= JANA_IVSHMEM_IPC_SLOTS) || (cur_tail >= JANA_IVSHMEM_IPC_SLOTS)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (cur_head >= cur_tail) {
        *out_count = cur_head - cur_tail;
    } else {
        *out_count = (JANA_IVSHMEM_IPC_SLOTS - cur_tail) + cur_head;
    }

    return JANA_OK;
}

jana_status_t jana_ivshmem_send(jana_ivshmem_wire_t *wire,
                                jana_ivshmem_dir_t dir,
                                const jana_ivshmem_msg_t *msg)
{
    if ((wire == NULL) || (msg == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if ((dir != JANA_IVSHMEM_DIR_RTOS_TO_LINUX) &&
        (dir != JANA_IVSHMEM_DIR_LINUX_TO_RTOS)) {
        return JANA_ERR_INVALID_ARG;
    }

    if (msg->payload_bytes > JANA_IVSHMEM_IPC_MAX_BYTES) {
        return JANA_ERR_INVALID_ARG;
    }

    if (!jana_ivshmem_is_wire_valid(wire)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (dir == JANA_IVSHMEM_DIR_RTOS_TO_LINUX) {
        return jana_ivshmem_ring_enqueue(&wire->rtos_to_linux, msg);
    }

    return jana_ivshmem_ring_enqueue(&wire->linux_to_rtos, msg);
}

jana_status_t jana_ivshmem_recv(jana_ivshmem_wire_t *wire,
                                jana_ivshmem_dir_t dir,
                                jana_ivshmem_msg_t *out_msg)
{
    if ((wire == NULL) || (out_msg == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if ((dir != JANA_IVSHMEM_DIR_RTOS_TO_LINUX) &&
        (dir != JANA_IVSHMEM_DIR_LINUX_TO_RTOS)) {
        return JANA_ERR_INVALID_ARG;
    }

    if (!jana_ivshmem_is_wire_valid(wire)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (dir == JANA_IVSHMEM_DIR_RTOS_TO_LINUX) {
        return jana_ivshmem_ring_dequeue(&wire->rtos_to_linux, out_msg);
    }

    return jana_ivshmem_ring_dequeue(&wire->linux_to_rtos, out_msg);
}

jana_status_t jana_ivshmem_pulse_heartbeat(jana_ivshmem_wire_t *wire)
{
    if (wire == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_ivshmem_is_wire_valid(wire)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (wire->rtos_heartbeat < UINT64_MAX) {
        wire->rtos_heartbeat += 1ULL;
    }

    return JANA_OK;
}
