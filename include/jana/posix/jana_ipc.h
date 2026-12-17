/**
 * @file jana_ipc.h
 * @brief Núcleo formalmente verificado para POSIX shm_open/mmap e filas de mensagens mq_* (zero heap).
 * @req HLR-IPC-004, HLR-POSIX-005, HLR-POSIX-001, HLR-SYS-003, HLR-SAFE-002
 * @llr LLR-IPC-001, LLR-IPC-002, LLR-IPC-003
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_POSIX_IPC_INTERNAL_H
#define JANA_POSIX_IPC_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "jana/posix/jana_errno.h"

#define JANA_POSIX_MAX_SHM      4U
#define JANA_POSIX_SHM_SIZE     4096U
#define JANA_POSIX_SHM_FD_BASE  100

#define JANA_POSIX_MAX_MQ       4U
#define JANA_POSIX_MQ_MAXMSG    8U
#define JANA_POSIX_MQ_SLOTS     9U
#define JANA_POSIX_MQ_MSGSIZE   16U
#define JANA_POSIX_MQ_BUF_MAX   256U
#define JANA_POSIX_MQD_BASE     200

#define JANA_POSIX_IPC_NAME_MAX 16U

#define JANA_O_RDONLY           0x0001U
#define JANA_O_WRONLY           0x0002U
#define JANA_O_RDWR             0x0003U
#define JANA_O_ACCMODE          0x0003U
#define JANA_O_CREAT            0x0010U
#define JANA_O_EXCL             0x0020U
#define JANA_O_NONBLOCK         0x0040U

#define JANA_PROT_NONE          0x0U
#define JANA_PROT_READ          0x1U
#define JANA_PROT_WRITE         0x2U
#define JANA_PROT_EXEC          0x4U
#define JANA_PROT_ALL_MASK      0x7U

#define JANA_MAP_SHARED         0x1U
#define JANA_MAP_PRIVATE        0x2U

typedef struct {
    uint64_t phys_base;
    uint32_t size_bytes;
    uint32_t open_flags;
    uint32_t map_count;
    uint32_t name_len;
    char name[JANA_POSIX_IPC_NAME_MAX];
    bool in_use;
    bool open;
    bool ivshmem_backed;
    uint8_t reserved0;
} jana_shm_region_t;

typedef struct {
    uint32_t len;
    uint32_t prio;
    uint8_t bytes[JANA_POSIX_MQ_MSGSIZE];
} jana_mq_slot_t;

typedef struct {
    uint32_t head;
    uint32_t tail;
    uint32_t maxmsg;
    uint32_t msgsize;
    uint32_t open_flags;
    uint32_t name_len;
    char name[JANA_POSIX_IPC_NAME_MAX];
    bool in_use;
    bool open;
    uint8_t reserved0;
    uint8_t reserved1;
} jana_mq_desc_t;

typedef struct {
    jana_mq_slot_t slots[JANA_POSIX_MQ_SLOTS];
} jana_mq_ring_t;

typedef struct {
    jana_shm_region_t shm[JANA_POSIX_MAX_SHM];
    jana_mq_desc_t mq[JANA_POSIX_MAX_MQ];
    jana_mq_ring_t mq_slots[JANA_POSIX_MAX_MQ];
    bool initialized;
    uint8_t reserved0;
    uint8_t reserved1;
    uint8_t reserved2;
} jana_ipc_table_t;

/*@
  predicate jana_ipc_valid_shm{L}(jana_shm_region_t *s) =
    \valid_read(s) &&
    ((s->in_use == \true) ==>
      ((s->size_bytes >= 1) &&
       (s->size_bytes <= JANA_POSIX_SHM_SIZE) &&
       (1 <= s->name_len < JANA_POSIX_IPC_NAME_MAX)));

  predicate jana_ipc_valid_mq{L}(jana_mq_desc_t *m) =
    \valid_read(m) &&
    (m->head < JANA_POSIX_MQ_SLOTS) &&
    (m->tail < JANA_POSIX_MQ_SLOTS) &&
    ((m->in_use == \true) ==>
      ((1 <= m->maxmsg <= JANA_POSIX_MQ_MAXMSG) &&
       (1 <= m->msgsize <= JANA_POSIX_MQ_MSGSIZE) &&
       (1 <= m->name_len < JANA_POSIX_IPC_NAME_MAX)));

  predicate jana_ipc_valid_table{L}(jana_ipc_table_t *tbl) =
    \valid_read(tbl) &&
    (tbl->initialized == \true) &&
    (\forall integer k; 0 <= k < JANA_POSIX_MAX_SHM ==>
      jana_ipc_valid_shm(&tbl->shm[k])) &&
    (\forall integer k; 0 <= k < JANA_POSIX_MAX_MQ ==>
      jana_ipc_valid_mq(&tbl->mq[k]));
*/

/*@
  requires (tbl == \null) || \valid(tbl);
  behavior null_ptr:
    assumes tbl == \null;
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes tbl != \null;
    assigns *tbl;
    ensures \result == JANA_POSIX_OK;
    ensures jana_ipc_valid_table(tbl);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_ipc_table_init(jana_ipc_table_t *tbl);

/*@
  requires (tbl == \null) || \valid(tbl);
  requires (name == \null) || \valid_read(name + (0 .. JANA_POSIX_IPC_NAME_MAX - 1));
  requires (out_fd == \null) || \valid(out_fd);
  requires (tbl != \null) && (name != \null) ==>
    \separated(tbl, name + (0 .. JANA_POSIX_IPC_NAME_MAX - 1));
  requires (tbl != \null) && (out_fd != \null) ==> \separated(tbl, out_fd);
  requires (name != \null) && (out_fd != \null) ==>
    \separated(name + (0 .. JANA_POSIX_IPC_NAME_MAX - 1), out_fd);
  behavior null_args:
    assumes (tbl == \null) || (name == \null) || (out_fd == \null);
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes (tbl != \null) && (name != \null) && (out_fd != \null);
    assigns tbl->shm[0 .. JANA_POSIX_MAX_SHM - 1], *out_fd;
    ensures (\result == JANA_POSIX_OK) ||
            (\result == -JANA_EINVAL) ||
            (\result == -JANA_ENOENT) ||
            (\result == -JANA_EEXIST) ||
            (\result == -JANA_ENOMEM);
    ensures (\result == JANA_POSIX_OK) ==> jana_ipc_valid_table(tbl);
    ensures (\result == JANA_POSIX_OK) ==>
      (JANA_POSIX_SHM_FD_BASE <= *out_fd < JANA_POSIX_SHM_FD_BASE + JANA_POSIX_MAX_SHM);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_posix_shm_open(jana_ipc_table_t *tbl,
                            const char *name,
                            uint32_t oflag,
                            uint64_t phys_base,
                            int32_t *out_fd);

/*@
  requires (tbl == \null) || \valid(tbl);
  requires (out_slot == \null) || \valid(out_slot);
  requires (out_offset == \null) || \valid(out_offset);
  requires (tbl != \null) && (out_slot != \null) ==> \separated(tbl, out_slot);
  requires (tbl != \null) && (out_offset != \null) ==> \separated(tbl, out_offset);
  requires (out_slot != \null) && (out_offset != \null) ==> \separated(out_slot, out_offset);
  behavior null_args:
    assumes (tbl == \null) || (out_slot == \null) || (out_offset == \null);
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes (tbl != \null) && (out_slot != \null) && (out_offset != \null);
    assigns tbl->shm[0 .. JANA_POSIX_MAX_SHM - 1].map_count, *out_slot, *out_offset;
    ensures (\result == JANA_POSIX_OK) ||
            (\result == -JANA_EINVAL) ||
            (\result == -JANA_EBADF) ||
            (\result == -JANA_EACCES);
    ensures (\result == JANA_POSIX_OK) ==> jana_ipc_valid_table(tbl);
    ensures (\result == JANA_POSIX_OK) ==> (*out_slot < JANA_POSIX_MAX_SHM);
    ensures (\result == JANA_POSIX_OK) ==> (*out_offset + length <= JANA_POSIX_SHM_SIZE);
    ensures (\result == JANA_POSIX_OK) ==> !((prot & JANA_PROT_WRITE) != 0 && (prot & JANA_PROT_EXEC) != 0);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_posix_shm_mmap(jana_ipc_table_t *tbl,
                            int32_t fd,
                            size_t length,
                            uint32_t prot,
                            uint32_t flags,
                            uint32_t offset,
                            uint32_t *out_slot,
                            uint32_t *out_offset);

/*@
  requires (tbl == \null) || \valid(tbl);
  behavior null_ptr:
    assumes tbl == \null;
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes tbl != \null;
    assigns tbl->shm[0 .. JANA_POSIX_MAX_SHM - 1].map_count,
            tbl->shm[0 .. JANA_POSIX_MAX_SHM - 1].in_use;
    ensures (\result == JANA_POSIX_OK) || (\result == -JANA_EINVAL);
    ensures (\result == JANA_POSIX_OK) ==> jana_ipc_valid_table(tbl);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_posix_shm_munmap(jana_ipc_table_t *tbl, uint32_t slot, size_t length);

/*@
  requires (tbl == \null) || \valid(tbl);
  behavior null_ptr:
    assumes tbl == \null;
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes tbl != \null;
    assigns tbl->shm[0 .. JANA_POSIX_MAX_SHM - 1].open,
            tbl->shm[0 .. JANA_POSIX_MAX_SHM - 1].in_use;
    ensures (\result == JANA_POSIX_OK) || (\result == -JANA_EINVAL) || (\result == -JANA_EBADF);
    ensures (\result == JANA_POSIX_OK) ==> jana_ipc_valid_table(tbl);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_posix_shm_close(jana_ipc_table_t *tbl, int32_t fd);

/*@
  requires (tbl == \null) || \valid(tbl);
  requires (name == \null) || \valid_read(name + (0 .. JANA_POSIX_IPC_NAME_MAX - 1));
  requires (out_mqd == \null) || \valid(out_mqd);
  requires (tbl != \null) && (name != \null) ==>
    \separated(tbl, name + (0 .. JANA_POSIX_IPC_NAME_MAX - 1));
  requires (tbl != \null) && (out_mqd != \null) ==> \separated(tbl, out_mqd);
  requires (name != \null) && (out_mqd != \null) ==>
    \separated(name + (0 .. JANA_POSIX_IPC_NAME_MAX - 1), out_mqd);
  behavior null_args:
    assumes (tbl == \null) || (name == \null) || (out_mqd == \null);
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes (tbl != \null) && (name != \null) && (out_mqd != \null);
    assigns tbl->mq[0 .. JANA_POSIX_MAX_MQ - 1],
            tbl->mq_slots[0 .. JANA_POSIX_MAX_MQ - 1],
            *out_mqd;
    ensures (\result == JANA_POSIX_OK) ||
            (\result == -JANA_EINVAL) ||
            (\result == -JANA_ENOENT) ||
            (\result == -JANA_EEXIST) ||
            (\result == -JANA_ENOMEM);
    ensures (\result == JANA_POSIX_OK) ==> jana_ipc_valid_table(tbl);
    ensures (\result == JANA_POSIX_OK) ==>
      (JANA_POSIX_MQD_BASE <= *out_mqd < JANA_POSIX_MQD_BASE + JANA_POSIX_MAX_MQ);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_posix_mq_open(jana_ipc_table_t *tbl,
                           const char *name,
                           uint32_t oflag,
                           uint32_t maxmsg,
                           uint32_t msgsize,
                           int32_t *out_mqd);

/*@
  requires (tbl == \null) || \valid(tbl);
  requires (msg == \null) ||
           ((msg_len <= JANA_POSIX_MQ_MSGSIZE) ==>
             ((msg_len == 0) || \valid_read(msg + (0 .. msg_len - 1))));
  requires (tbl != \null) && (msg != \null) && (msg_len > 0) && (msg_len <= JANA_POSIX_MQ_MSGSIZE) ==>
    \separated(tbl, msg + (0 .. msg_len - 1));
  behavior null_args:
    assumes (tbl == \null) || (msg == \null);
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes (tbl != \null) && (msg != \null);
    assigns tbl->mq[0 .. JANA_POSIX_MAX_MQ - 1].head,
            tbl->mq_slots[0 .. JANA_POSIX_MAX_MQ - 1];
    ensures (\result == JANA_POSIX_OK) ||
            (\result == -JANA_EINVAL) ||
            (\result == -JANA_EBADF) ||
            (\result == -JANA_EACCES) ||
            (\result == -JANA_EAGAIN) ||
            (\result == -JANA_EMSGSIZE);
    ensures (\result == JANA_POSIX_OK) ==> jana_ipc_valid_table(tbl);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_posix_mq_send(jana_ipc_table_t *tbl,
                           int32_t mqdes,
                           const uint8_t *msg,
                           size_t msg_len,
                           uint32_t prio);

/*@
  requires (tbl == \null) || \valid(tbl);
  requires (out_buf == \null) ||
           ((buf_len == 0) ||
            \valid(out_buf + (0 .. ((buf_len <= JANA_POSIX_MQ_MSGSIZE) ? (buf_len - 1) : (JANA_POSIX_MQ_MSGSIZE - 1)))));
  requires (out_len == \null) || \valid(out_len);
  requires (out_prio == \null) || \valid(out_prio);
  requires (tbl != \null) && (out_buf != \null) && (buf_len > 0) ==>
    \separated(tbl, out_buf + (0 .. ((buf_len <= JANA_POSIX_MQ_MSGSIZE) ? (buf_len - 1) : (JANA_POSIX_MQ_MSGSIZE - 1))));
  requires (tbl != \null) && (out_len != \null) ==> \separated(tbl, out_len);
  requires (tbl != \null) && (out_prio != \null) ==> \separated(tbl, out_prio);
  requires (out_buf != \null) && (out_len != \null) && (buf_len > 0) ==>
    \separated(out_buf + (0 .. ((buf_len <= JANA_POSIX_MQ_MSGSIZE) ? (buf_len - 1) : (JANA_POSIX_MQ_MSGSIZE - 1))), out_len);
  requires (out_buf != \null) && (out_prio != \null) && (buf_len > 0) ==>
    \separated(out_buf + (0 .. ((buf_len <= JANA_POSIX_MQ_MSGSIZE) ? (buf_len - 1) : (JANA_POSIX_MQ_MSGSIZE - 1))), out_prio);
  requires (out_len != \null) && (out_prio != \null) ==> \separated(out_len, out_prio);
  behavior null_args:
    assumes (tbl == \null) || (out_buf == \null) || (out_len == \null) || (out_prio == \null);
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes (tbl != \null) && (out_buf != \null) && (out_len != \null) && (out_prio != \null);
    assigns tbl->mq[0 .. JANA_POSIX_MAX_MQ - 1].tail,
            out_buf[0 .. ((buf_len <= JANA_POSIX_MQ_MSGSIZE) ? (buf_len - 1) : (JANA_POSIX_MQ_MSGSIZE - 1))],
            *out_len,
            *out_prio;
    ensures (\result == JANA_POSIX_OK) ||
            (\result == -JANA_EINVAL) ||
            (\result == -JANA_EBADF) ||
            (\result == -JANA_EACCES) ||
            (\result == -JANA_EAGAIN) ||
            (\result == -JANA_EMSGSIZE);
    ensures (\result == JANA_POSIX_OK) ==> jana_ipc_valid_table(tbl);
    ensures (\result == JANA_POSIX_OK) ==> (*out_len <= buf_len);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_posix_mq_receive(jana_ipc_table_t *tbl,
                              int32_t mqdes,
                              uint8_t *out_buf,
                              size_t buf_len,
                              size_t *out_len,
                              uint32_t *out_prio);

/*@
  requires (tbl == \null) || \valid(tbl);
  behavior null_ptr:
    assumes tbl == \null;
    assigns \nothing;
    ensures \result == -JANA_EINVAL;
  behavior non_null:
    assumes tbl != \null;
    assigns tbl->mq[0 .. JANA_POSIX_MAX_MQ - 1],
            tbl->mq_slots[0 .. JANA_POSIX_MAX_MQ - 1];
    ensures (\result == JANA_POSIX_OK) || (\result == -JANA_EINVAL) || (\result == -JANA_EBADF);
    ensures (\result == JANA_POSIX_OK) ==> jana_ipc_valid_table(tbl);
  complete behaviors;
  disjoint behaviors;
*/
int32_t jana_posix_mq_close(jana_ipc_table_t *tbl, int32_t mqdes);

#endif /* JANA_POSIX_IPC_INTERNAL_H */
