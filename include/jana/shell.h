/**
 * @file shell.h
 * @brief Partição isolada de Shell de Manutenção/Diagnóstico em Ring 3 (M2+M3+M4, zero heap, mode gate + slots estáticos + debug read-only).
 * SPDX-License-Identifier: Apache-2.0
 * @req HLR-SHELL-001, HLR-SHELL-002, HLR-SHELL-003, HLR-SHELL-004, HLR-SHELL-005, HLR-PWR-003, HLR-SYS-003, HLR-SAFE-002
 * @llr LLR-SHELL-001, LLR-SHELL-002, LLR-SHELL-003, LLR-SHELL-004, LLR-SHELL-005
 */
#ifndef JANA_SHELL_H
#define JANA_SHELL_H

#include "jana/hm.h"
#include "jana/mc_sched.h"
#include "jana/posix/jana_time.h"
#include "jana/power_mgr.h"
#include "jana/slot_loader.h"

#define JANA_SHELL_LINE_MAX    256U
#define JANA_SHELL_MAX_ARGS    8U
#define JANA_SHELL_OUT_MAX     512U
#define JANA_SHELL_MIN_OUT_CAP 64U

typedef enum {
    JANA_SHELL_CMD_EMPTY = 0,
    JANA_SHELL_CMD_HELP = 1,
    JANA_SHELL_CMD_STATUS = 2,
    JANA_SHELL_CMD_PS = 3,
    JANA_SHELL_CMD_CORES = 4,
    JANA_SHELL_CMD_CLOCK = 5,
    JANA_SHELL_CMD_SCHED = 6,
    JANA_SHELL_CMD_MODE = 7,
    JANA_SHELL_CMD_APP = 8,
    JANA_SHELL_CMD_MEMMAP = 9,
    JANA_SHELL_CMD_TRACE = 10,
    JANA_SHELL_CMD_HM = 11,
    JANA_SHELL_CMD_IPC = 12,
    JANA_SHELL_CMD_POWER = 13,
    JANA_SHELL_CMD_UNKNOWN = 14
} jana_shell_cmd_id_t;

typedef enum {
    JANA_SHELL_SUB_NONE = 0,
    JANA_SHELL_SUB_MODE_OP = 1,
    JANA_SHELL_SUB_MODE_MAINT = 2,
    JANA_SHELL_SUB_APP_LIST = 3,
    JANA_SHELL_SUB_APP_STATUS = 4,
    JANA_SHELL_SUB_APP_INSTALL = 5,
    JANA_SHELL_SUB_APP_START = 6,
    JANA_SHELL_SUB_APP_STOP = 7,
    JANA_SHELL_SUB_APP_UNINSTALL = 8,
    JANA_SHELL_SUB_INVALID = 9
} jana_shell_subcmd_t;

typedef struct {
    uint32_t arg_offset[JANA_SHELL_MAX_ARGS];
    uint32_t arg_len[JANA_SHELL_MAX_ARGS];
    jana_shell_cmd_id_t cmd_id;
    jana_shell_subcmd_t subcmd;
    uint32_t argc;
    uint32_t target_slot;
    bool has_slot_arg;
    uint8_t reserved0;
    uint8_t reserved1;
    uint8_t reserved2;
} jana_shell_parsed_t;

typedef struct {
    uint64_t core_major_frames[JANA_MAX_CORES];
    uint64_t part_pml4_phys[JANA_MAX_PARTITIONS];
    uint64_t part_code_base[JANA_MAX_PARTITIONS];
    uint64_t part_data_base[JANA_MAX_PARTITIONS];
    uint64_t pwr_residency_ns[JANA_MAX_CORES];
    uint64_t trace_last_tick;
    int64_t mono_sec;
    int64_t mono_nsec;
    uint32_t core_active_partition[JANA_MAX_CORES];
    uint32_t slot_states[JANA_MAX_PARTITIONS];
    uint32_t hm_part_states[JANA_MAX_PARTITIONS];
    uint32_t hm_part_faults[JANA_MAX_PARTITIONS];
    uint32_t pwr_core_cstate[JANA_MAX_CORES];
    uint32_t num_cores;
    uint32_t num_partitions;
    uint32_t major_frame_ticks;
    uint32_t op_mode;
    uint32_t ivshmem_peer_id;
    uint32_t ipc_cap_count;
    uint32_t ipc_rtos_to_linux_cnt;
    uint32_t ipc_linux_to_rtos_cnt;
    uint32_t trace_total;
    uint32_t trace_count;
    uint32_t trace_last_part;
    uint32_t trace_last_fault;
    uint32_t trace_last_action;
    uint32_t hm_hb_state;
    uint32_t pwr_max_cstate;
    uint32_t pwr_pstate_ratio;
    bool space_isolation_active;
    bool nxe_enabled;
    bool smep_enabled;
    bool smap_enabled;
    bool ivshmem_present;
    bool ivshmem_ipc_ready;
    bool hm_safe_mode;
    bool pwr_cat_active;
    bool pwr_pstate_locked;
    uint8_t reserved0;
    uint8_t reserved1;
    uint8_t reserved2;
    uint8_t reserved3;
    uint8_t reserved4;
    uint8_t reserved5;
    uint8_t reserved6;
} jana_shell_telemetry_t;

/*@
  predicate jana_shell_valid_parsed{L}(jana_shell_parsed_t *cmd) =
    \valid_read(cmd) &&
    (cmd->argc <= JANA_SHELL_MAX_ARGS) &&
    ((cmd->argc == 0) ==> (cmd->cmd_id == JANA_SHELL_CMD_EMPTY)) &&
    ((cmd->has_slot_arg == \true) ==> (cmd->target_slot < JANA_MAX_PARTITIONS)) &&
    (\forall integer k; 0 <= k < cmd->argc ==>
      (cmd->arg_len[k] >= 1) &&
      (cmd->arg_offset[k] < JANA_SHELL_LINE_MAX) &&
      (cmd->arg_offset[k] + cmd->arg_len[k] <= JANA_SHELL_LINE_MAX));

  predicate jana_shell_valid_telemetry{L}(jana_shell_telemetry_t *t) =
    \valid_read(t) &&
    (1 <= t->num_cores <= JANA_MAX_CORES) &&
    (1 <= t->num_partitions <= JANA_MAX_PARTITIONS) &&
    (1 <= t->major_frame_ticks <= UINT32_MAX) &&
    jana_slot_valid_mode(t->op_mode) &&
    (t->trace_count <= JANA_TRACE_SLOTS) &&
    (t->hm_hb_state < JANA_HB_MAX_STATES) &&
    (t->pwr_max_cstate < JANA_PWR_MAX_STATES) &&
    (t->mono_sec >= 0) &&
    (0 <= t->mono_nsec < JANA_NSEC_PER_SEC);
*/

/*@
  requires (line == \null) || ((line_len <= JANA_SHELL_LINE_MAX) ==> \valid_read(line + (0 .. line_len - 1)));
  requires (out_cmd == \null) || \valid(out_cmd);
  requires (line != \null) && (out_cmd != \null) && (line_len > 0) && (line_len <= JANA_SHELL_LINE_MAX) ==>
    \separated(line + (0 .. line_len - 1), out_cmd);
  behavior null_args:
    assumes (line == \null) || (out_cmd == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (line != \null) && (out_cmd != \null);
    assigns *out_cmd;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
    ensures (line_len > JANA_SHELL_LINE_MAX) ==> (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> jana_shell_valid_parsed(out_cmd);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_shell_parse_line(const char *line,
                                    size_t line_len,
                                    jana_shell_parsed_t *out_cmd);

/*@
  requires (cmd == \null) || \valid_read(cmd);
  requires (telem == \null) || \valid_read(telem);
  requires (out_buf == \null) ||
           ((out_cap >= JANA_SHELL_MIN_OUT_CAP) && (out_cap <= JANA_SHELL_OUT_MAX) ==>
             \valid(out_buf + (0 .. out_cap - 1)));
  requires (out_len == \null) || \valid(out_len);
  requires (cmd != \null) && (out_buf != \null) && (out_cap >= JANA_SHELL_MIN_OUT_CAP) && (out_cap <= JANA_SHELL_OUT_MAX) ==>
    \separated(cmd, out_buf + (0 .. out_cap - 1));
  requires (telem != \null) && (out_buf != \null) && (out_cap >= JANA_SHELL_MIN_OUT_CAP) && (out_cap <= JANA_SHELL_OUT_MAX) ==>
    \separated(telem, out_buf + (0 .. out_cap - 1));
  requires (out_len != \null) && (out_buf != \null) && (out_cap >= JANA_SHELL_MIN_OUT_CAP) && (out_cap <= JANA_SHELL_OUT_MAX) ==>
    \separated(out_len, out_buf + (0 .. out_cap - 1));
  requires (cmd != \null) && (out_len != \null) ==> \separated(cmd, out_len);
  requires (telem != \null) && (out_len != \null) ==> \separated(telem, out_len);
  behavior null_args:
    assumes (cmd == \null) || (telem == \null) || (out_buf == \null) || (out_len == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior bad_cap:
    assumes (cmd != \null) && (telem != \null) && (out_buf != \null) && (out_len != \null) &&
            ((out_cap < JANA_SHELL_MIN_OUT_CAP) || (out_cap > JANA_SHELL_OUT_MAX));
    assigns \nothing;
    ensures \result == JANA_ERR_INVALID_ARG;
  behavior non_null_ok_cap:
    assumes (cmd != \null) && (telem != \null) && (out_buf != \null) && (out_len != \null) &&
            (out_cap >= JANA_SHELL_MIN_OUT_CAP) && (out_cap <= JANA_SHELL_OUT_MAX);
    assigns out_buf[0 .. out_cap - 1], *out_len;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> (*out_len < out_cap);
    ensures (\result == JANA_OK) ==> (out_buf[*out_len] == '\0');
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_shell_execute(const jana_shell_parsed_t *cmd,
                                 const jana_shell_telemetry_t *telem,
                                 char *out_buf,
                                 size_t out_cap,
                                 size_t *out_len);

/*@
  requires (cmd == \null) || \valid_read(cmd);
  requires (slots == \null) || \valid(slots);
  requires (img == \null) || \valid_read(img);
  requires (telem == \null) || \valid_read(telem);
  requires (out_buf == \null) ||
           ((out_cap >= JANA_SHELL_MIN_OUT_CAP) && (out_cap <= JANA_SHELL_OUT_MAX) ==>
             \valid(out_buf + (0 .. out_cap - 1)));
  requires (out_len == \null) || \valid(out_len);
  requires (cmd != \null) && (slots != \null) ==> \separated(cmd, slots);
  requires (cmd != \null) && (out_buf != \null) && (out_cap >= JANA_SHELL_MIN_OUT_CAP) && (out_cap <= JANA_SHELL_OUT_MAX) ==>
    \separated(cmd, out_buf + (0 .. out_cap - 1));
  requires (cmd != \null) && (out_len != \null) ==> \separated(cmd, out_len);
  requires (slots != \null) && (img != \null) ==> \separated(slots, img);
  requires (slots != \null) && (telem != \null) ==> \separated(slots, telem);
  requires (slots != \null) && (out_buf != \null) && (out_cap >= JANA_SHELL_MIN_OUT_CAP) && (out_cap <= JANA_SHELL_OUT_MAX) ==>
    \separated(slots, out_buf + (0 .. out_cap - 1));
  requires (slots != \null) && (out_len != \null) ==> \separated(slots, out_len);
  requires (telem != \null) && (out_buf != \null) && (out_cap >= JANA_SHELL_MIN_OUT_CAP) && (out_cap <= JANA_SHELL_OUT_MAX) ==>
    \separated(telem, out_buf + (0 .. out_cap - 1));
  requires (telem != \null) && (out_len != \null) ==> \separated(telem, out_len);
  requires (out_len != \null) && (out_buf != \null) && (out_cap >= JANA_SHELL_MIN_OUT_CAP) && (out_cap <= JANA_SHELL_OUT_MAX) ==>
    \separated(out_len, out_buf + (0 .. out_cap - 1));
  behavior null_args:
    assumes (cmd == \null) || (slots == \null) || (telem == \null) || (out_buf == \null) || (out_len == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior bad_cap:
    assumes (cmd != \null) && (slots != \null) && (telem != \null) && (out_buf != \null) && (out_len != \null) &&
            ((out_cap < JANA_SHELL_MIN_OUT_CAP) || (out_cap > JANA_SHELL_OUT_MAX));
    assigns \nothing;
    ensures \result == JANA_ERR_INVALID_ARG;
  behavior non_null_ok_cap:
    assumes (cmd != \null) && (slots != \null) && (telem != \null) && (out_buf != \null) && (out_len != \null) &&
            (out_cap >= JANA_SHELL_MIN_OUT_CAP) && (out_cap <= JANA_SHELL_OUT_MAX);
    assigns slots->op_mode,
            slots->slots[0 .. JANA_MAX_PARTITIONS - 1],
            slots->backing[0 .. JANA_MAX_PARTITIONS - 1],
            out_buf[0 .. out_cap - 1],
            *out_len;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG) || (\result == JANA_ERR_NOT_INITIALIZED);
    ensures (\result == JANA_OK) ==> (*out_len < out_cap);
    ensures (\result == JANA_OK) ==> (out_buf[*out_len] == '\0');
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_shell_dispatch(const jana_shell_parsed_t *cmd,
                                  jana_slot_table_t *slots,
                                  const jana_elf64_image_t *img,
                                  const jana_shell_telemetry_t *telem,
                                  char *out_buf,
                                  size_t out_cap,
                                  size_t *out_len);

#endif /* JANA_SHELL_H */
