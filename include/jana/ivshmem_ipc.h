/**
 * @file ivshmem_ipc.h
 * @brief Protocolo SPSC lock-free bidirecional sobre IVSHMEM hv-land (RTOS <-> Linux /dev/uioX) com ACSL.
 * @req HLR-IPC-003, HLR-SYS-003, HLR-SAFE-002
 * @llr LLR-IVSHMEM-003, LLR-IVSHMEM-004
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_IVSHMEM_IPC_H
#define JANA_IVSHMEM_IPC_H

#include "jana/mc_sched.h"

#define JANA_IVSHMEM_IPC_MAGIC      0x4A414E41U
#define JANA_IVSHMEM_IPC_VERSION    1U
#define JANA_IVSHMEM_IPC_CAPACITY   16U
#define JANA_IVSHMEM_IPC_SLOTS      17U
#define JANA_IVSHMEM_IPC_WORDS      4U
#define JANA_IVSHMEM_IPC_MAX_BYTES  32U

typedef enum {
    JANA_IVSHMEM_DIR_RTOS_TO_LINUX = 0,
    JANA_IVSHMEM_DIR_LINUX_TO_RTOS = 1
} jana_ivshmem_dir_t;

typedef struct {
    uint64_t seq;
    uint64_t words[JANA_IVSHMEM_IPC_WORDS];
    uint32_t msg_type;
    uint32_t payload_bytes;
} jana_ivshmem_msg_t;

typedef struct {
    JANA_CACHELINE_ALIGN uint32_t head;
    JANA_CACHELINE_ALIGN uint32_t tail;
    jana_ivshmem_msg_t slots[JANA_IVSHMEM_IPC_SLOTS];
} jana_ivshmem_ring_t;

typedef struct {
    uint64_t rtos_heartbeat;
    uint64_t linux_heartbeat;
    uint32_t magic;
    uint32_t version;
    uint32_t ring_slots;
    uint32_t msg_words;
    uint32_t rtos_ready;
    uint32_t linux_ready;
    jana_ivshmem_ring_t rtos_to_linux;
    jana_ivshmem_ring_t linux_to_rtos;
} jana_ivshmem_wire_t;

/*@
  logic integer jana_ivshmem_used(integer head, integer tail) =
    (head >= tail) ? (head - tail) : (JANA_IVSHMEM_IPC_SLOTS - tail + head);

  predicate jana_ivshmem_valid_hdr{L}(jana_ivshmem_wire_t *w) =
    \valid_read(w) &&
    (w->magic == JANA_IVSHMEM_IPC_MAGIC) &&
    (w->version == JANA_IVSHMEM_IPC_VERSION) &&
    (w->ring_slots == JANA_IVSHMEM_IPC_SLOTS) &&
    (w->msg_words == JANA_IVSHMEM_IPC_WORDS) &&
    (w->rtos_ready == 1U);

  predicate jana_ivshmem_valid_ring{L}(jana_ivshmem_ring_t *r) =
    \valid_read(r) &&
    (r->head < JANA_IVSHMEM_IPC_SLOTS) &&
    (r->tail < JANA_IVSHMEM_IPC_SLOTS);

  predicate jana_ivshmem_valid_wire{L}(jana_ivshmem_wire_t *w) =
    jana_ivshmem_valid_hdr(w) &&
    jana_ivshmem_valid_ring(&w->rtos_to_linux) &&
    jana_ivshmem_valid_ring(&w->linux_to_rtos);

  predicate jana_ivshmem_valid_msg{L}(jana_ivshmem_msg_t *m) =
    \valid_read(m) &&
    (m->payload_bytes <= JANA_IVSHMEM_IPC_MAX_BYTES);
*/

/*@
  requires (wire == \null) || \valid(wire);
  behavior null_ptr:
    assumes wire == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes wire != \null;
    assigns *wire;
    ensures \result == JANA_OK;
    ensures jana_ivshmem_valid_wire(wire);
    ensures (wire->rtos_to_linux.head == 0) && (wire->rtos_to_linux.tail == 0);
    ensures (wire->linux_to_rtos.head == 0) && (wire->linux_to_rtos.tail == 0);
    ensures wire->rtos_heartbeat == 0;
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_ivshmem_wire_init(jana_ivshmem_wire_t *wire);

/*@
  requires (wire == \null) || \valid_read(wire);
  assigns \nothing;
  behavior null_ptr:
    assumes wire == \null;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (wire != \null) && \valid_read(wire);
    ensures (\result == JANA_OK) <==> jana_ivshmem_valid_wire(wire);
    ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_ivshmem_wire_validate(const jana_ivshmem_wire_t *wire);

/*@
  requires (wire == \null) || \valid_read(wire);
  requires (out_count == \null) || \valid(out_count);
  requires (wire != \null) && (out_count != \null) ==> \separated(wire, out_count);
  behavior null_args:
    assumes (wire == \null) || (out_count == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (wire != \null) && (out_count != \null);
    assigns *out_count;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_INVALID_ARG) ||
            (\result == JANA_ERR_NOT_INITIALIZED);
    ensures (\result == JANA_OK) ==> (*out_count <= JANA_IVSHMEM_IPC_CAPACITY);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_ivshmem_ring_count(const jana_ivshmem_wire_t *wire,
                                      jana_ivshmem_dir_t dir,
                                      uint32_t *out_count);

/*@
  requires (wire == \null) || \valid(wire);
  requires (msg == \null) || \valid_read(msg);
  requires (wire != \null) && (msg != \null) ==> \separated(wire, msg);
  behavior null_args:
    assumes (wire == \null) || (msg == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (wire != \null) && (msg != \null);
    assigns wire->rtos_to_linux.head,
            wire->rtos_to_linux.slots[0 .. JANA_IVSHMEM_IPC_SLOTS - 1],
            wire->linux_to_rtos.head,
            wire->linux_to_rtos.slots[0 .. JANA_IVSHMEM_IPC_SLOTS - 1];
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_INVALID_ARG) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_OVERFLOW);
    ensures (\result == JANA_OK) ==> jana_ivshmem_valid_wire(wire);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_ivshmem_send(jana_ivshmem_wire_t *wire,
                                jana_ivshmem_dir_t dir,
                                const jana_ivshmem_msg_t *msg);

/*@
  requires (wire == \null) || \valid(wire);
  requires (out_msg == \null) || \valid(out_msg);
  requires (wire != \null) && (out_msg != \null) ==> \separated(wire, out_msg);
  behavior null_args:
    assumes (wire == \null) || (out_msg == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (wire != \null) && (out_msg != \null);
    assigns wire->rtos_to_linux.tail,
            wire->linux_to_rtos.tail,
            *out_msg;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_INVALID_ARG) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_EMPTY);
    ensures (\result == JANA_OK) ==> jana_ivshmem_valid_wire(wire);
    ensures (\result == JANA_OK) ==> jana_ivshmem_valid_msg(out_msg);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_ivshmem_recv(jana_ivshmem_wire_t *wire,
                                jana_ivshmem_dir_t dir,
                                jana_ivshmem_msg_t *out_msg);

/*@
  requires (wire == \null) || \valid(wire);
  behavior null_ptr:
    assumes wire == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes wire != \null;
    assigns wire->rtos_heartbeat;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED);
    ensures (\result == JANA_OK) ==> jana_ivshmem_valid_wire(wire);
    ensures (\result == JANA_OK) && (\old(wire->rtos_heartbeat) < UINT64_MAX) ==>
      (wire->rtos_heartbeat == \old(wire->rtos_heartbeat) + 1);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_ivshmem_pulse_heartbeat(jana_ivshmem_wire_t *wire);

#endif /* JANA_IVSHMEM_IPC_H */
