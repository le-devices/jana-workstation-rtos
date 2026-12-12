/**
 * @file spsc_ring.h
 * @brief Buffer circular SPSC lock-free entre núcleos (CAST-32A / HLR-MC-005) com ACSL.
 * SPDX-License-Identifier: Apache-2.0
 * @req HLR-MC-005, HLR-SYS-003, HLR-SAFE-002
 * @llr LLR-SPSC-001, LLR-SPSC-002
 */
#ifndef JANA_SPSC_RING_H
#define JANA_SPSC_RING_H

#include "jana/mc_sched.h"

#define JANA_SPSC_CAPACITY 16U
#define JANA_SPSC_SLOTS    17U

typedef struct {
    uint32_t src_core;
    uint32_t dst_core;
    uint32_t src_partition;
    uint32_t dst_partition;
    uint32_t tag;
    uint32_t payload;
} jana_ipc_msg_t;

typedef struct {
    JANA_CACHELINE_ALIGN uint32_t head;
    JANA_CACHELINE_ALIGN uint32_t tail;
    jana_ipc_msg_t slots[JANA_SPSC_SLOTS];
    uint32_t producer_core;
    uint32_t consumer_core;
    bool initialized;
} jana_spsc_ring_t;

/*@
  logic integer jana_spsc_used(integer head, integer tail) =
    (head >= tail) ? (head - tail) : (JANA_SPSC_SLOTS - tail + head);

  predicate jana_spsc_valid_ring{L}(jana_spsc_ring_t *ring) =
    \valid_read(ring) &&
    (ring->initialized == \true) &&
    (ring->producer_core < JANA_MAX_CORES) &&
    (ring->consumer_core < JANA_MAX_CORES) &&
    (ring->producer_core != ring->consumer_core) &&
    (ring->head < JANA_SPSC_SLOTS) &&
    (ring->tail < JANA_SPSC_SLOTS);
*/

/*@
  requires (ring == \null) || \valid(ring);
  behavior null_ptr:
    assumes ring == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes ring != \null;
    assigns *ring;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_ERR_INVALID_ARG) ==> (ring->initialized == \false);
    ensures (\result == JANA_OK) ==> jana_spsc_valid_ring(ring);
    ensures (\result == JANA_OK) ==> (ring->head == 0) && (ring->tail == 0);
    ensures (\result == JANA_OK) ==> (ring->producer_core == producer_core);
    ensures (\result == JANA_OK) ==> (ring->consumer_core == consumer_core);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_spsc_init(jana_spsc_ring_t *ring,
                             uint32_t producer_core,
                             uint32_t consumer_core);

/*@
  requires (ring == \null) || \valid_read(ring);
  requires (out_count == \null) || \valid(out_count);
  requires (ring != \null) && (out_count != \null) ==> \separated(ring, out_count);
  behavior null_args:
    assumes (ring == \null) || (out_count == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (ring != \null) && (out_count != \null);
    assigns *out_count;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED);
    ensures (!jana_spsc_valid_ring(ring)) ==> (\result == JANA_ERR_NOT_INITIALIZED);
    ensures (\result == JANA_OK) ==> jana_spsc_valid_ring(ring);
    ensures (\result == JANA_OK) ==> (*out_count <= JANA_SPSC_CAPACITY);
    ensures (\result == JANA_OK) ==> (*out_count == jana_spsc_used(ring->head, ring->tail));
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_spsc_count(const jana_spsc_ring_t *ring, uint32_t *out_count);

/*@
  requires (ring == \null) || \valid(ring);
  requires (msg == \null) || \valid_read(msg);
  requires (ring != \null) && (msg != \null) ==> \separated(ring, msg);
  behavior null_args:
    assumes (ring == \null) || (msg == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (ring != \null) && (msg != \null);
    assigns ring->slots[0 .. JANA_SPSC_SLOTS - 1], ring->head;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_OVERFLOW);
    ensures (!jana_spsc_valid_ring(\old(ring))) ==> (\result == JANA_ERR_NOT_INITIALIZED);
    ensures (\result == JANA_OK) ==> jana_spsc_valid_ring(ring);
    ensures (\result == JANA_OK) ==>
      (ring->head == (\old(ring->head) + 1) % JANA_SPSC_SLOTS);
    ensures (\result == JANA_OK) ==> (ring->tail == \old(ring->tail));
    ensures (\result == JANA_OK) ==>
      (jana_spsc_used(ring->head, ring->tail) ==
       jana_spsc_used(\old(ring->head), \old(ring->tail)) + 1);
    ensures (\result == JANA_ERR_OVERFLOW) ==>
      (jana_spsc_used(\old(ring->head), \old(ring->tail)) == JANA_SPSC_CAPACITY);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_spsc_enqueue(jana_spsc_ring_t *ring, const jana_ipc_msg_t *msg);

/*@
  requires (ring == \null) || \valid(ring);
  requires (out_msg == \null) || \valid(out_msg);
  requires (ring != \null) && (out_msg != \null) ==> \separated(ring, out_msg);
  behavior null_args:
    assumes (ring == \null) || (out_msg == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (ring != \null) && (out_msg != \null);
    assigns ring->tail, *out_msg;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_EMPTY);
    ensures (!jana_spsc_valid_ring(\old(ring))) ==> (\result == JANA_ERR_NOT_INITIALIZED);
    ensures (\result == JANA_OK) ==> jana_spsc_valid_ring(ring);
    ensures (\result == JANA_OK) ==>
      (ring->tail == (\old(ring->tail) + 1) % JANA_SPSC_SLOTS);
    ensures (\result == JANA_OK) ==> (ring->head == \old(ring->head));
    ensures (\result == JANA_OK) ==>
      (jana_spsc_used(ring->head, ring->tail) ==
       jana_spsc_used(\old(ring->head), \old(ring->tail)) - 1);
    ensures (\result == JANA_OK) ==>
      (out_msg->src_core == \old(ring->slots[ring->tail].src_core)) &&
      (out_msg->dst_core == \old(ring->slots[ring->tail].dst_core)) &&
      (out_msg->src_partition == \old(ring->slots[ring->tail].src_partition)) &&
      (out_msg->dst_partition == \old(ring->slots[ring->tail].dst_partition)) &&
      (out_msg->tag == \old(ring->slots[ring->tail].tag)) &&
      (out_msg->payload == \old(ring->slots[ring->tail].payload));
    ensures (\result == JANA_ERR_EMPTY) ==>
      (jana_spsc_used(\old(ring->head), \old(ring->tail)) == 0);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_spsc_dequeue(jana_spsc_ring_t *ring, jana_ipc_msg_t *out_msg);

#endif /* JANA_SPSC_RING_H */
