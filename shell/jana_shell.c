/**
 * @file jana_shell.c
 * @brief Implementação verificada do Shell de Manutenção/Diagnóstico em Ring 3 (Slice M2).
 * SPDX-License-Identifier: Apache-2.0
 * @req HLR-SHELL-001, HLR-SHELL-002, HLR-SHELL-004, HLR-SYS-003, HLR-SAFE-002
 * @llr LLR-SHELL-001, LLR-SHELL-002, LLR-SHELL-003
 */
#include "jana/shell.h"

#define JANA_SHELL_U64_TMP_CAP   24U
#define JANA_SHELL_DEC_BASE      10ULL
#define JANA_SHELL_LEN_HELP      4U
#define JANA_SHELL_LEN_STATUS    6U
#define JANA_SHELL_LEN_PS        2U
#define JANA_SHELL_LEN_CORES     5U
#define JANA_SHELL_LEN_CLOCK     5U
#define JANA_SHELL_LEN_SCHED     5U

#define JANA_SHELL_LIT_HELP_LEN  39U
#define JANA_SHELL_LIT_PARTS_LEN 14U
#define JANA_SHELL_LIT_ISO_LEN   5U
#define JANA_SHELL_LIT_NXE_LEN   5U
#define JANA_SHELL_LIT_SMEP_LEN  6U
#define JANA_SHELL_LIT_SMAP_LEN  6U
#define JANA_SHELL_LIT_CORES_LEN 6U
#define JANA_SHELL_LIT_MONO_LEN  5U
#define JANA_SHELL_LIT_NS_LEN    3U
#define JANA_SHELL_LIT_SCHED_LEN 16U
#define JANA_SHELL_LIT_MF0_LEN   5U
#define JANA_SHELL_LIT_ERR_LEN   17U

/*@
  assigns \nothing;
*/
static bool jana_shell_is_space(char ch)
{
    return (ch == ' ') || (ch == '\t');
}

/*@
  requires (a != \null) && \valid_read(a + (0 .. len - 1));
  requires (b != \null) && (b_len <= 16) && \valid_read(b + (0 .. b_len));
  requires len <= JANA_SHELL_LINE_MAX;
  assigns \nothing;
*/
static bool jana_shell_eq_literal(const char *a,
                                  uint32_t len,
                                  const char *b,
                                  uint32_t b_len)
{
    uint32_t i = 0U;

    if (len != b_len) {
        return false;
    }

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
  requires tok_len >= 1U;
  requires tok_len <= JANA_SHELL_LINE_MAX;
  requires \valid_read(tok + (0 .. tok_len - 1));
  assigns \nothing;
*/
static jana_shell_cmd_id_t jana_shell_match_cmd(const char *tok, uint32_t tok_len)
{
    if (jana_shell_eq_literal(tok, tok_len, "help", JANA_SHELL_LEN_HELP)) {
        return JANA_SHELL_CMD_HELP;
    }
    if (jana_shell_eq_literal(tok, tok_len, "status", JANA_SHELL_LEN_STATUS)) {
        return JANA_SHELL_CMD_STATUS;
    }
    if (jana_shell_eq_literal(tok, tok_len, "ps", JANA_SHELL_LEN_PS)) {
        return JANA_SHELL_CMD_PS;
    }
    if (jana_shell_eq_literal(tok, tok_len, "cores", JANA_SHELL_LEN_CORES)) {
        return JANA_SHELL_CMD_CORES;
    }
    if (jana_shell_eq_literal(tok, tok_len, "clock", JANA_SHELL_LEN_CLOCK)) {
        return JANA_SHELL_CMD_CLOCK;
    }
    if (jana_shell_eq_literal(tok, tok_len, "sched", JANA_SHELL_LEN_SCHED)) {
        return JANA_SHELL_CMD_SCHED;
    }
    return JANA_SHELL_CMD_UNKNOWN;
}

/*@
  requires \valid(out_cmd);
  assigns *out_cmd;
  ensures out_cmd->cmd_id == JANA_SHELL_CMD_EMPTY;
  ensures out_cmd->argc == 0;
*/
static void jana_shell_reset_parsed(jana_shell_parsed_t *out_cmd)
{
    uint32_t k = 0U;

    out_cmd->cmd_id = JANA_SHELL_CMD_EMPTY;
    out_cmd->argc = 0U;

    /*@
      loop invariant 0 <= k <= JANA_SHELL_MAX_ARGS;
      loop assigns k, out_cmd->arg_offset[0 .. JANA_SHELL_MAX_ARGS - 1],
                   out_cmd->arg_len[0 .. JANA_SHELL_MAX_ARGS - 1];
      loop variant JANA_SHELL_MAX_ARGS - k;
    */
    for (k = 0U; k < JANA_SHELL_MAX_ARGS; k++) {
        out_cmd->arg_offset[k] = 0U;
        out_cmd->arg_len[k] = 0U;
    }
}

/*@
  requires line_len <= JANA_SHELL_LINE_MAX;
  requires (line_len == 0) || \valid_read(line + (0 .. line_len - 1));
  assigns \nothing;
  ensures 0 <= \result <= line_len;
*/
static uint32_t jana_shell_effective_len(const char *line, uint32_t line_len)
{
    uint32_t eff = 0U;

    /*@
      loop invariant 0 <= eff <= line_len;
      loop assigns eff;
      loop variant line_len - eff;
    */
    for (eff = 0U; eff < line_len; eff++) {
        char c = line[eff];
        if ((c == '\0') || (c == '\r') || (c == '\n')) {
            break;
        }
    }

    return eff;
}

/*@
  requires eff_len <= JANA_SHELL_LINE_MAX;
  requires start <= eff_len;
  requires (eff_len == 0) || \valid_read(line + (0 .. eff_len - 1));
  assigns \nothing;
  ensures start <= \result <= eff_len;
*/
static uint32_t jana_shell_skip_spaces(const char *line, uint32_t start, uint32_t eff_len)
{
    uint32_t idx = start;

    /*@
      loop invariant start <= idx <= eff_len;
      loop assigns idx;
      loop variant eff_len - idx;
    */
    while ((idx < eff_len) && jana_shell_is_space(line[idx])) {
        idx += 1U;
    }

    return idx;
}

/*@
  requires eff_len <= JANA_SHELL_LINE_MAX;
  requires start <= eff_len;
  requires (eff_len == 0) || \valid_read(line + (0 .. eff_len - 1));
  assigns \nothing;
  ensures start <= \result <= eff_len;
*/
static uint32_t jana_shell_scan_token(const char *line, uint32_t start, uint32_t eff_len)
{
    uint32_t idx = start;

    /*@
      loop invariant start <= idx <= eff_len;
      loop assigns idx;
      loop variant eff_len - idx;
    */
    while ((idx < eff_len) && !jana_shell_is_space(line[idx])) {
        idx += 1U;
    }

    return idx;
}

/*@
  requires out_cap >= JANA_SHELL_MIN_OUT_CAP;
  requires out_cap <= JANA_SHELL_OUT_MAX;
  requires \valid(out_buf + (0 .. out_cap - 1));
  requires \valid(pos);
  requires *pos < out_cap;
  requires \separated(pos, out_buf + (0 .. out_cap - 1));
  requires \valid_read(lit + (0 .. lit_len));
  requires lit_len <= 128;
  requires \separated(lit + (0 .. lit_len), out_buf + (0 .. out_cap - 1), pos);
  assigns out_buf[0 .. out_cap - 1], *pos;
  ensures *pos < out_cap;
  ensures *pos >= \old(*pos);
*/
static void jana_shell_append_lit(char *out_buf,
                                  size_t out_cap,
                                  size_t *pos,
                                  const char *lit,
                                  size_t lit_len)
{
    size_t i = 0U;

    /*@
      loop invariant 0 <= i <= lit_len;
      loop invariant \at(*pos, Pre) <= *pos < out_cap;
      loop assigns i, *pos, out_buf[0 .. out_cap - 1];
      loop variant lit_len - i;
    */
    for (i = 0U; i < lit_len; i++) {
        if ((*pos + 1U) >= out_cap) {
            break;
        }
        out_buf[*pos] = lit[i];
        *pos += 1U;
    }
}

/*@
  requires out_cap >= JANA_SHELL_MIN_OUT_CAP;
  requires out_cap <= JANA_SHELL_OUT_MAX;
  requires \valid(out_buf + (0 .. out_cap - 1));
  requires \valid(pos);
  requires *pos < out_cap;
  requires \separated(pos, out_buf + (0 .. out_cap - 1));
  assigns out_buf[0 .. out_cap - 1], *pos;
  ensures *pos < out_cap;
  ensures *pos >= \old(*pos);
*/
static void jana_shell_append_u64(char *out_buf,
                                  size_t out_cap,
                                  size_t *pos,
                                  uint64_t val)
{
    static const char digits[10] = {
        '0', '1', '2', '3', '4', '5', '6', '7', '8', '9'
    };
    char tmp[JANA_SHELL_U64_TMP_CAP];
    size_t count = 0U;
    uint64_t rem = val;

    if (rem == 0ULL) {
        if ((*pos + 1U) < out_cap) {
            out_buf[*pos] = '0';
            *pos += 1U;
        }
        return;
    }

    /*@
      loop invariant 0 <= count <= JANA_SHELL_U64_TMP_CAP;
      loop assigns count, rem, tmp[0 .. JANA_SHELL_U64_TMP_CAP - 1];
      loop variant rem;
    */
    while ((rem > 0ULL) && (count < (size_t)JANA_SHELL_U64_TMP_CAP)) {
        uint64_t digit = rem % JANA_SHELL_DEC_BASE;
        tmp[count] = digits[digit];
        count += 1U;
        rem /= JANA_SHELL_DEC_BASE;
    }

    /*@
      loop invariant 0 <= count <= JANA_SHELL_U64_TMP_CAP;
      loop invariant \at(*pos, Pre) <= *pos < out_cap;
      loop assigns count, *pos, out_buf[0 .. out_cap - 1];
      loop variant count;
    */
    while (count > 0U) {
        count -= 1U;
        if ((*pos + 1U) >= out_cap) {
            break;
        }
        out_buf[*pos] = tmp[count];
        *pos += 1U;
    }
}

/*@
  requires \valid_read(telem);
  requires jana_shell_valid_telemetry(telem);
  requires out_cap >= JANA_SHELL_MIN_OUT_CAP;
  requires out_cap <= JANA_SHELL_OUT_MAX;
  requires \valid(out_buf + (0 .. out_cap - 1));
  requires \valid(pos);
  requires *pos < out_cap;
  requires \separated(telem, pos, out_buf + (0 .. out_cap - 1));
  assigns out_buf[0 .. out_cap - 1], *pos;
  ensures *pos < out_cap;
*/
static void jana_shell_fmt_status(const jana_shell_telemetry_t *telem,
                                  char *out_buf,
                                  size_t out_cap,
                                  size_t *pos)
{
    jana_shell_append_lit(out_buf, out_cap, pos, "status: parts=", JANA_SHELL_LIT_PARTS_LEN);
    jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->num_partitions);
    jana_shell_append_lit(out_buf, out_cap, pos, " iso=", JANA_SHELL_LIT_ISO_LEN);
    jana_shell_append_u64(out_buf, out_cap, pos, telem->space_isolation_active ? 1ULL : 0ULL);
    jana_shell_append_lit(out_buf, out_cap, pos, " nxe=", JANA_SHELL_LIT_NXE_LEN);
    jana_shell_append_u64(out_buf, out_cap, pos, telem->nxe_enabled ? 1ULL : 0ULL);
    jana_shell_append_lit(out_buf, out_cap, pos, " smep=", JANA_SHELL_LIT_SMEP_LEN);
    jana_shell_append_u64(out_buf, out_cap, pos, telem->smep_enabled ? 1ULL : 0ULL);
    jana_shell_append_lit(out_buf, out_cap, pos, " smap=", JANA_SHELL_LIT_SMAP_LEN);
    jana_shell_append_u64(out_buf, out_cap, pos, telem->smap_enabled ? 1ULL : 0ULL);
    jana_shell_append_lit(out_buf, out_cap, pos, "\n", 1U);
}

/*@
  requires \valid_read(telem);
  requires jana_shell_valid_telemetry(telem);
  requires out_cap >= JANA_SHELL_MIN_OUT_CAP;
  requires out_cap <= JANA_SHELL_OUT_MAX;
  requires \valid(out_buf + (0 .. out_cap - 1));
  requires \valid(pos);
  requires *pos < out_cap;
  requires \separated(telem, pos, out_buf + (0 .. out_cap - 1));
  assigns out_buf[0 .. out_cap - 1], *pos;
  ensures *pos < out_cap;
*/
static void jana_shell_fmt_cores(const jana_shell_telemetry_t *telem,
                                 char *out_buf,
                                 size_t out_cap,
                                 size_t *pos)
{
    uint32_t c = 0U;

    jana_shell_append_lit(out_buf, out_cap, pos, "cores=", JANA_SHELL_LIT_CORES_LEN);
    jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->num_cores);

    /*@
      loop invariant 0 <= c <= telem->num_cores;
      loop invariant *pos < out_cap;
      loop assigns c, *pos, out_buf[0 .. out_cap - 1];
      loop variant telem->num_cores - c;
    */
    for (c = 0U; c < telem->num_cores; c++) {
        jana_shell_append_lit(out_buf, out_cap, pos, " c", 2U);
        jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)c);
        jana_shell_append_lit(out_buf, out_cap, pos, ":p", 2U);
        jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->core_active_partition[c]);
    }
    jana_shell_append_lit(out_buf, out_cap, pos, "\n", 1U);
}

/*@
  requires \valid_read(telem);
  requires jana_shell_valid_telemetry(telem);
  requires out_cap >= JANA_SHELL_MIN_OUT_CAP;
  requires out_cap <= JANA_SHELL_OUT_MAX;
  requires \valid(out_buf + (0 .. out_cap - 1));
  requires \valid(pos);
  requires *pos < out_cap;
  requires \separated(telem, pos, out_buf + (0 .. out_cap - 1));
  assigns out_buf[0 .. out_cap - 1], *pos;
  ensures *pos < out_cap;
*/
static void jana_shell_fmt_clock(const jana_shell_telemetry_t *telem,
                                 char *out_buf,
                                 size_t out_cap,
                                 size_t *pos)
{
    jana_shell_append_lit(out_buf, out_cap, pos, "mono=", JANA_SHELL_LIT_MONO_LEN);
    jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->mono_sec);
    jana_shell_append_lit(out_buf, out_cap, pos, "s+", 2U);
    jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->mono_nsec);
    jana_shell_append_lit(out_buf, out_cap, pos, "ns\n", JANA_SHELL_LIT_NS_LEN);
}

/*@
  requires \valid_read(telem);
  requires jana_shell_valid_telemetry(telem);
  requires out_cap >= JANA_SHELL_MIN_OUT_CAP;
  requires out_cap <= JANA_SHELL_OUT_MAX;
  requires \valid(out_buf + (0 .. out_cap - 1));
  requires \valid(pos);
  requires *pos < out_cap;
  requires \separated(telem, pos, out_buf + (0 .. out_cap - 1));
  assigns out_buf[0 .. out_cap - 1], *pos;
  ensures *pos < out_cap;
*/
static void jana_shell_fmt_sched(const jana_shell_telemetry_t *telem,
                                 char *out_buf,
                                 size_t out_cap,
                                 size_t *pos)
{
    jana_shell_append_lit(out_buf, out_cap, pos, "sched: mf_ticks=", JANA_SHELL_LIT_SCHED_LEN);
    jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->major_frame_ticks);
    jana_shell_append_lit(out_buf, out_cap, pos, " mf0=", JANA_SHELL_LIT_MF0_LEN);
    jana_shell_append_u64(out_buf, out_cap, pos, telem->core_major_frames[0]);
    jana_shell_append_lit(out_buf, out_cap, pos, "\n", 1U);
}

jana_status_t jana_shell_parse_line(const char *line,
                                    size_t line_len,
                                    jana_shell_parsed_t *out_cmd)
{
    uint32_t i = 0U;
    uint32_t effective_len = 0U;
    bool done = false;
    jana_status_t status = JANA_OK;

    if ((line == NULL) || (out_cmd == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (line_len > (size_t)JANA_SHELL_LINE_MAX) {
        return JANA_ERR_INVALID_ARG;
    }

    jana_shell_reset_parsed(out_cmd);
    effective_len = jana_shell_effective_len(line, (uint32_t)line_len);

    i = 0U;
    /*@
      loop invariant 0 <= i <= effective_len <= line_len <= JANA_SHELL_LINE_MAX;
      loop invariant 0 <= out_cmd->argc <= JANA_SHELL_MAX_ARGS;
      loop invariant (status == JANA_OK) || (status == JANA_ERR_INVALID_ARG);
      loop invariant \forall integer a; 0 <= a < out_cmd->argc ==>
        (out_cmd->arg_len[a] >= 1) &&
        (out_cmd->arg_offset[a] < effective_len) &&
        (out_cmd->arg_offset[a] + out_cmd->arg_len[a] <= effective_len);
      loop assigns i, done, status, out_cmd->argc,
                   out_cmd->arg_offset[0 .. JANA_SHELL_MAX_ARGS - 1],
                   out_cmd->arg_len[0 .. JANA_SHELL_MAX_ARGS - 1];
      loop variant (effective_len - i) + (done ? 0 : 1);
    */
    while ((i < effective_len) && (!done)) {
        uint32_t start = jana_shell_skip_spaces(line, i, effective_len);

        if (start >= effective_len) {
            done = true;
        } else if (out_cmd->argc >= JANA_SHELL_MAX_ARGS) {
            status = JANA_ERR_INVALID_ARG;
            done = true;
        } else {
            uint32_t end = jana_shell_scan_token(line, start, effective_len);
            if (end <= start) {
                done = true;
            } else {
                uint32_t tok_len = end - start;
                out_cmd->arg_offset[out_cmd->argc] = start;
                out_cmd->arg_len[out_cmd->argc] = tok_len;
                out_cmd->argc += 1U;
                i = end;
            }
        }
    }

    if (status != JANA_OK) {
        return status;
    }

    if (out_cmd->argc == 0U) {
        out_cmd->cmd_id = JANA_SHELL_CMD_EMPTY;
        return JANA_OK;
    }

    out_cmd->cmd_id = jana_shell_match_cmd(&line[out_cmd->arg_offset[0]],
                                           out_cmd->arg_len[0]);
    return JANA_OK;
}

jana_status_t jana_shell_execute(const jana_shell_parsed_t *cmd,
                                 const jana_shell_telemetry_t *telem,
                                 char *out_buf,
                                 size_t out_cap,
                                 size_t *out_len)
{
    size_t pos = 0U;

    if ((cmd == NULL) || (telem == NULL) || (out_buf == NULL) || (out_len == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if ((out_cap < (size_t)JANA_SHELL_MIN_OUT_CAP) || (out_cap > (size_t)JANA_SHELL_OUT_MAX)) {
        return JANA_ERR_INVALID_ARG;
    }

    if ((telem->num_cores == 0U) ||
        (telem->num_cores > JANA_MAX_CORES) ||
        (telem->num_partitions == 0U) ||
        (telem->num_partitions > JANA_MAX_PARTITIONS) ||
        (telem->major_frame_ticks == 0U) ||
        (telem->mono_sec < 0LL) ||
        (telem->mono_nsec < 0LL) ||
        (telem->mono_nsec >= JANA_NSEC_PER_SEC)) {
        return JANA_ERR_INVALID_ARG;
    }

    if (cmd->cmd_id == JANA_SHELL_CMD_HELP) {
        jana_shell_append_lit(out_buf, out_cap, &pos, "cmds: help status ps cores clock sched\n",
                              JANA_SHELL_LIT_HELP_LEN);
    } else if ((cmd->cmd_id == JANA_SHELL_CMD_STATUS) || (cmd->cmd_id == JANA_SHELL_CMD_PS)) {
        jana_shell_fmt_status(telem, out_buf, out_cap, &pos);
    } else if (cmd->cmd_id == JANA_SHELL_CMD_CORES) {
        jana_shell_fmt_cores(telem, out_buf, out_cap, &pos);
    } else if (cmd->cmd_id == JANA_SHELL_CMD_CLOCK) {
        jana_shell_fmt_clock(telem, out_buf, out_cap, &pos);
    } else if (cmd->cmd_id == JANA_SHELL_CMD_SCHED) {
        jana_shell_fmt_sched(telem, out_buf, out_cap, &pos);
    } else if (cmd->cmd_id == JANA_SHELL_CMD_EMPTY) {
        pos = 0U;
    } else {
        jana_shell_append_lit(out_buf, out_cap, &pos, "err: unknown cmd\n", JANA_SHELL_LIT_ERR_LEN);
    }

    out_buf[pos] = '\0';
    *out_len = pos;
    return JANA_OK;
}
