/**
 * @file shell.h
 * @brief Partição isolada de Shell de Manutenção/Diagnóstico em Ring 3 (Slice M2, zero heap).
 * SPDX-License-Identifier: Apache-2.0
 * @req HLR-SHELL-001, HLR-SHELL-002, HLR-SHELL-004, HLR-SYS-003, HLR-SAFE-002
 * @llr LLR-SHELL-001, LLR-SHELL-002, LLR-SHELL-003
 */
#ifndef JANA_SHELL_H
#define JANA_SHELL_H

#include "jana/mc_sched.h"
#include "jana/posix/jana_time.h"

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
    JANA_SHELL_CMD_UNKNOWN = 7
} jana_shell_cmd_id_t;

typedef struct {
    jana_shell_cmd_id_t cmd_id;
    uint32_t argc;
    uint32_t arg_offset[JANA_SHELL_MAX_ARGS];
    uint32_t arg_len[JANA_SHELL_MAX_ARGS];
} jana_shell_parsed_t;

typedef struct {
    uint64_t core_major_frames[JANA_MAX_CORES];
    int64_t mono_sec;
    int64_t mono_nsec;
    uint32_t core_active_partition[JANA_MAX_CORES];
    uint32_t num_cores;
    uint32_t num_partitions;
    uint32_t major_frame_ticks;
    bool space_isolation_active;
    bool nxe_enabled;
    bool smep_enabled;
    bool smap_enabled;
} jana_shell_telemetry_t;

/*@
  predicate jana_shell_valid_parsed{L}(jana_shell_parsed_t *cmd) =
    \valid_read(cmd) &&
    (cmd->argc <= JANA_SHELL_MAX_ARGS) &&
    ((cmd->argc == 0) ==> (cmd->cmd_id == JANA_SHELL_CMD_EMPTY)) &&
    (\forall integer k; 0 <= k < cmd->argc ==>
      (cmd->arg_len[k] >= 1) &&
      (cmd->arg_offset[k] < JANA_SHELL_LINE_MAX) &&
      (cmd->arg_offset[k] + cmd->arg_len[k] <= JANA_SHELL_LINE_MAX));

  predicate jana_shell_valid_telemetry{L}(jana_shell_telemetry_t *t) =
    \valid_read(t) &&
    (1 <= t->num_cores <= JANA_MAX_CORES) &&
    (1 <= t->num_partitions <= JANA_MAX_PARTITIONS) &&
    (1 <= t->major_frame_ticks <= UINT32_MAX) &&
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

#endif /* JANA_SHELL_H */
