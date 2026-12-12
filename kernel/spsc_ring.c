/**
 * @file spsc_ring.c
 * @brief Implementação lock-free do buffer SPSC inter-núcleo (CAST-32A / HLR-MC-005).
 * SPDX-License-Identifier: Apache-2.0
 * @req HLR-MC-005, HLR-SYS-003, HLR-SAFE-002
 * @llr LLR-SPSC-001, LLR-SPSC-002
 */
#include "jana/spsc_ring.h"

/*@
  requires \valid_read(ptr);
  assigns \nothing;
  ensures \result == *ptr;
*/
static inline uint32_t jana_spsc_load_acquire(const uint32_t *ptr)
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
static inline void jana_spsc_store_release(uint32_t *ptr, uint32_t val)
{
#if !defined(__FRAMAC__) && !defined(CBMC) && !defined(__CPPCHECK__)
    __atomic_store_n(ptr, val, __ATOMIC_RELEASE);
#else
    *ptr = val;
#endif
}

/*@
  requires \valid_read(ring);
  assigns \nothing;
  ensures (\result == \true) <==> jana_spsc_valid_ring(ring);
*/
static bool jana_spsc_is_valid(const jana_spsc_ring_t *ring)
{
    if (!ring->initialized) {
        return false;
    }

    if ((ring->producer_core >= JANA_MAX_CORES) ||
        (ring->consumer_core >= JANA_MAX_CORES) ||
        (ring->producer_core == ring->consumer_core)) {
        return false;
    }

    if ((ring->head >= JANA_SPSC_SLOTS) || (ring->tail >= JANA_SPSC_SLOTS)) {
        return false;
    }

    return true;
}

jana_status_t jana_spsc_init(jana_spsc_ring_t *ring,
                             uint32_t producer_core,
                             uint32_t consumer_core)
{
    uint32_t i = 0U;

    if (ring == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if ((producer_core >= JANA_MAX_CORES) ||
        (consumer_core >= JANA_MAX_CORES) ||
        (producer_core == consumer_core)) {
        ring->initialized = false;
        return JANA_ERR_INVALID_ARG;
    }

    /*@
      loop invariant 0 <= i <= JANA_SPSC_SLOTS;
      loop assigns i, ring->slots[0 .. JANA_SPSC_SLOTS - 1];
      loop variant JANA_SPSC_SLOTS - i;
    */
    for (i = 0U; i < JANA_SPSC_SLOTS; i++) {
        ring->slots[i].src_core = 0U;
        ring->slots[i].dst_core = 0U;
        ring->slots[i].src_partition = 0U;
        ring->slots[i].dst_partition = 0U;
        ring->slots[i].tag = 0U;
        ring->slots[i].payload = 0U;
    }

    ring->head = 0U;
    ring->tail = 0U;
    ring->producer_core = producer_core;
    ring->consumer_core = consumer_core;
    ring->initialized = true;
    return JANA_OK;
}

jana_status_t jana_spsc_count(const jana_spsc_ring_t *ring, uint32_t *out_count)
{
    uint32_t cur_head = 0U;
    uint32_t cur_tail = 0U;

    if ((ring == NULL) || (out_count == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_spsc_is_valid(ring)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    cur_head = jana_spsc_load_acquire(&ring->head);
    cur_tail = jana_spsc_load_acquire(&ring->tail);

    if (cur_head >= cur_tail) {
        *out_count = cur_head - cur_tail;
    } else {
        *out_count = (JANA_SPSC_SLOTS - cur_tail) + cur_head;
    }

    return JANA_OK;
}

jana_status_t jana_spsc_enqueue(jana_spsc_ring_t *ring, const jana_ipc_msg_t *msg)
{
    uint32_t cur_head = 0U;
    uint32_t cur_tail = 0U;
    uint32_t next_head = 0U;

    if ((ring == NULL) || (msg == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_spsc_is_valid(ring)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    cur_head = ring->head;
    cur_tail = jana_spsc_load_acquire(&ring->tail);
    next_head = (cur_head + 1U) % JANA_SPSC_SLOTS;

    if (next_head == cur_tail) {
        return JANA_ERR_OVERFLOW;
    }

    ring->slots[cur_head].src_core = msg->src_core;
    ring->slots[cur_head].dst_core = msg->dst_core;
    ring->slots[cur_head].src_partition = msg->src_partition;
    ring->slots[cur_head].dst_partition = msg->dst_partition;
    ring->slots[cur_head].tag = msg->tag;
    ring->slots[cur_head].payload = msg->payload;

    jana_spsc_store_release(&ring->head, next_head);
    return JANA_OK;
}

jana_status_t jana_spsc_dequeue(jana_spsc_ring_t *ring, jana_ipc_msg_t *out_msg)
{
    uint32_t cur_head = 0U;
    uint32_t cur_tail = 0U;
    uint32_t next_tail = 0U;

    if ((ring == NULL) || (out_msg == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_spsc_is_valid(ring)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    cur_head = jana_spsc_load_acquire(&ring->head);
    cur_tail = ring->tail;

    if (cur_head == cur_tail) {
        return JANA_ERR_EMPTY;
    }

    out_msg->src_core = ring->slots[cur_tail].src_core;
    out_msg->dst_core = ring->slots[cur_tail].dst_core;
    out_msg->src_partition = ring->slots[cur_tail].src_partition;
    out_msg->dst_partition = ring->slots[cur_tail].dst_partition;
    out_msg->tag = ring->slots[cur_tail].tag;
    out_msg->payload = ring->slots[cur_tail].payload;

    next_tail = (cur_tail + 1U) % JANA_SPSC_SLOTS;
    jana_spsc_store_release(&ring->tail, next_tail);
    return JANA_OK;
}
