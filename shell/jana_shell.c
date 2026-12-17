/**
 * @file jana_shell.c
 * @brief Implementação verificada do Shell de Manutenção/Diagnóstico em Ring 3 (M2+M3+M4, mode gate + slots estáticos + debug read-only).
 * SPDX-License-Identifier: Apache-2.0
 * @req HLR-SHELL-001, HLR-SHELL-002, HLR-SHELL-003, HLR-SHELL-004, HLR-SHELL-005, HLR-PWR-003, HLR-SYS-003, HLR-SAFE-002
 * @llr LLR-SHELL-001, LLR-SHELL-002, LLR-SHELL-003, LLR-SHELL-004, LLR-SHELL-005
 */
#include "jana/shell.h"

#define JANA_SHELL_U64_TMP_CAP   24U
#define JANA_SHELL_HEX_TMP_CAP   16U
#define JANA_SHELL_HEX_MASK      15ULL
#define JANA_SHELL_HEX_SHIFT     4U
#define JANA_SHELL_DEC_BASE      10ULL
#define JANA_SHELL_LEN_HELP      4U
#define JANA_SHELL_LEN_STATUS    6U
#define JANA_SHELL_LEN_PS        2U
#define JANA_SHELL_LEN_CORES     5U
#define JANA_SHELL_LEN_CLOCK     5U
#define JANA_SHELL_LEN_SCHED     5U
#define JANA_SHELL_LEN_MODE      4U
#define JANA_SHELL_LEN_APP       3U
#define JANA_SHELL_LEN_MEMMAP    6U
#define JANA_SHELL_LEN_TRACE     5U
#define JANA_SHELL_LEN_HM        2U
#define JANA_SHELL_LEN_IPC       3U
#define JANA_SHELL_LEN_POWER     5U

#define JANA_SHELL_LEN_OP        2U
#define JANA_SHELL_LEN_OP_LONG   11U
#define JANA_SHELL_LEN_MAINT     5U
#define JANA_SHELL_LEN_MAINT_L   11U
#define JANA_SHELL_LEN_LIST      4U
#define JANA_SHELL_LEN_INSTALL   7U
#define JANA_SHELL_LEN_START     5U
#define JANA_SHELL_LEN_STOP      4U
#define JANA_SHELL_LEN_UNINSTALL 9U
#define JANA_SHELL_ARG_2         2U
#define JANA_SHELL_ARG_3         3U

#define JANA_SHELL_LIT_HELP_LEN  74U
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
#define JANA_SHELL_LIT_MODE_OP   17U
#define JANA_SHELL_LIT_MODE_MN   17U
#define JANA_SHELL_LIT_DENIED    27U
#define JANA_SHELL_LIT_BAD_MODE  18U
#define JANA_SHELL_LIT_BAD_APP   17U
#define JANA_SHELL_LIT_BAD_SLOT  14U
#define JANA_SHELL_LIT_APP_FAIL  19U
#define JANA_SHELL_LIT_APP_OK    16U
#define JANA_SHELL_LIT_MAINT_OK  24U
#define JANA_SHELL_LIT_MEMMAP    7U
#define JANA_SHELL_LIT_PML4_HEX  8U
#define JANA_SHELL_LIT_CODE_HEX  8U
#define JANA_SHELL_LIT_DATA_HEX  8U
#define JANA_SHELL_LIT_TRACE     13U
#define JANA_SHELL_LIT_CNT       5U
#define JANA_SHELL_LIT_LAST_P    8U
#define JANA_SHELL_LIT_F         3U
#define JANA_SHELL_LIT_ACT       5U
#define JANA_SHELL_LIT_HM        9U
#define JANA_SHELL_LIT_HB        4U
#define JANA_SHELL_LIT_IPC       10U
#define JANA_SHELL_LIT_R2L       5U
#define JANA_SHELL_LIT_L2R       5U
#define JANA_SHELL_LIT_IVS       5U
#define JANA_SHELL_LIT_POWER     13U
#define JANA_SHELL_LIT_PLOCK     8U
#define JANA_SHELL_LIT_CAT       5U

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
    if (jana_shell_eq_literal(tok, tok_len, "mode", JANA_SHELL_LEN_MODE)) {
        return JANA_SHELL_CMD_MODE;
    }
    if (jana_shell_eq_literal(tok, tok_len, "app", JANA_SHELL_LEN_APP)) {
        return JANA_SHELL_CMD_APP;
    }
    if (jana_shell_eq_literal(tok, tok_len, "memmap", JANA_SHELL_LEN_MEMMAP)) {
        return JANA_SHELL_CMD_MEMMAP;
    }
    if (jana_shell_eq_literal(tok, tok_len, "trace", JANA_SHELL_LEN_TRACE)) {
        return JANA_SHELL_CMD_TRACE;
    }
    if (jana_shell_eq_literal(tok, tok_len, "hm", JANA_SHELL_LEN_HM)) {
        return JANA_SHELL_CMD_HM;
    }
    if (jana_shell_eq_literal(tok, tok_len, "ipc", JANA_SHELL_LEN_IPC)) {
        return JANA_SHELL_CMD_IPC;
    }
    if (jana_shell_eq_literal(tok, tok_len, "power", JANA_SHELL_LEN_POWER)) {
        return JANA_SHELL_CMD_POWER;
    }
    return JANA_SHELL_CMD_UNKNOWN;
}

/*@
  requires (tok_len >= 1U) && (tok_len <= JANA_SHELL_LINE_MAX);
  requires \valid_read(tok + (0 .. tok_len - 1));
  requires \valid(out_slot);
  assigns *out_slot;
  ensures (\result == \true) ==> (*out_slot < JANA_MAX_PARTITIONS);
*/
static bool jana_shell_parse_slot_digit(const char *tok, uint32_t tok_len, uint32_t *out_slot)
{
    int32_t digit_val = 0;
    uint32_t idx = 0U;

    if (tok_len != 1U) {
        return false;
    }

    if ((tok[0] < '0') || (tok[0] > '7')) {
        return false;
    }

    digit_val = (int32_t)tok[0] - (int32_t)'0';
    idx = (uint32_t)digit_val;
    if (idx >= JANA_MAX_PARTITIONS) {
        return false;
    }

    *out_slot = idx;
    return true;
}

/*@
  requires eff_len <= JANA_SHELL_LINE_MAX;
  requires (eff_len == 0) || \valid_read(line + (0 .. eff_len - 1));
  requires \valid(out_cmd);
  requires (eff_len > 0) ==> \separated(line + (0 .. eff_len - 1), out_cmd);
  requires out_cmd->argc >= 1;
  requires out_cmd->argc <= JANA_SHELL_MAX_ARGS;
  requires \forall integer k; 0 <= k < out_cmd->argc ==>
    (out_cmd->arg_len[k] >= 1) &&
    (out_cmd->arg_offset[k] < eff_len) &&
    (out_cmd->arg_offset[k] + out_cmd->arg_len[k] <= eff_len);
  assigns out_cmd->subcmd, out_cmd->target_slot, out_cmd->has_slot_arg;
  ensures (out_cmd->has_slot_arg == \true) ==> (out_cmd->target_slot < JANA_MAX_PARTITIONS);
*/
static void jana_shell_parse_subcmd(const char *line, uint32_t eff_len, jana_shell_parsed_t *out_cmd)
{
    (void)eff_len;
    out_cmd->target_slot = 0U;
    out_cmd->has_slot_arg = false;
    if (out_cmd->cmd_id == JANA_SHELL_CMD_MODE) {
        if (out_cmd->argc == 1U) {
            out_cmd->subcmd = JANA_SHELL_SUB_NONE;
        } else if (out_cmd->argc == JANA_SHELL_ARG_2) {
            const char *a1 = &line[out_cmd->arg_offset[1]];
            uint32_t l1 = out_cmd->arg_len[1];
            if (jana_shell_eq_literal(a1, l1, "op", JANA_SHELL_LEN_OP) ||
                jana_shell_eq_literal(a1, l1, "operational", JANA_SHELL_LEN_OP_LONG)) {
                out_cmd->subcmd = JANA_SHELL_SUB_MODE_OP;
            } else if (jana_shell_eq_literal(a1, l1, "maint", JANA_SHELL_LEN_MAINT) ||
                       jana_shell_eq_literal(a1, l1, "maintenance", JANA_SHELL_LEN_MAINT_L)) {
                out_cmd->subcmd = JANA_SHELL_SUB_MODE_MAINT;
            } else {
                out_cmd->subcmd = JANA_SHELL_SUB_INVALID;
            }
        } else {
            out_cmd->subcmd = JANA_SHELL_SUB_INVALID;
        }
        return;
    }

    if (out_cmd->cmd_id == JANA_SHELL_CMD_APP) {
        if (out_cmd->argc < JANA_SHELL_ARG_2) {
            out_cmd->subcmd = JANA_SHELL_SUB_INVALID;
            return;
        }
        {
            const char *a1 = &line[out_cmd->arg_offset[1]];
            uint32_t l1 = out_cmd->arg_len[1];
            if ((out_cmd->argc == JANA_SHELL_ARG_2) &&
                jana_shell_eq_literal(a1, l1, "list", JANA_SHELL_LEN_LIST)) {
                out_cmd->subcmd = JANA_SHELL_SUB_APP_LIST;
                return;
            }
            if (out_cmd->argc == JANA_SHELL_ARG_3) {
                uint32_t slot = 0U;
                const char *a2 = &line[out_cmd->arg_offset[2]];
                uint32_t l2 = out_cmd->arg_len[2];
                if (!jana_shell_parse_slot_digit(a2, l2, &slot)) {
                    out_cmd->subcmd = JANA_SHELL_SUB_INVALID;
                    return;
                }
                out_cmd->target_slot = slot;
                out_cmd->has_slot_arg = true;
                if (jana_shell_eq_literal(a1, l1, "status", JANA_SHELL_LEN_STATUS)) {
                    out_cmd->subcmd = JANA_SHELL_SUB_APP_STATUS;
                } else if (jana_shell_eq_literal(a1, l1, "install", JANA_SHELL_LEN_INSTALL)) {
                    out_cmd->subcmd = JANA_SHELL_SUB_APP_INSTALL;
                } else if (jana_shell_eq_literal(a1, l1, "start", JANA_SHELL_LEN_START)) {
                    out_cmd->subcmd = JANA_SHELL_SUB_APP_START;
                } else if (jana_shell_eq_literal(a1, l1, "stop", JANA_SHELL_LEN_STOP)) {
                    out_cmd->subcmd = JANA_SHELL_SUB_APP_STOP;
                } else if (jana_shell_eq_literal(a1, l1, "uninstall", JANA_SHELL_LEN_UNINSTALL)) {
                    out_cmd->subcmd = JANA_SHELL_SUB_APP_UNINSTALL;
                } else {
                    out_cmd->subcmd = JANA_SHELL_SUB_INVALID;
                }
                return;
            }
        }
        out_cmd->subcmd = JANA_SHELL_SUB_INVALID;
    }
}

/*@
  requires \valid(out_cmd);
  assigns *out_cmd;
  ensures out_cmd->cmd_id == JANA_SHELL_CMD_EMPTY;
  ensures out_cmd->subcmd == JANA_SHELL_SUB_NONE;
  ensures out_cmd->argc == 0;
  ensures out_cmd->target_slot == 0;
  ensures out_cmd->has_slot_arg == \false;
*/
static void jana_shell_reset_parsed(jana_shell_parsed_t *out_cmd)
{
    uint32_t k = 0U;

    out_cmd->cmd_id = JANA_SHELL_CMD_EMPTY;
    out_cmd->subcmd = JANA_SHELL_SUB_NONE;
    out_cmd->argc = 0U;
    out_cmd->target_slot = 0U;
    out_cmd->has_slot_arg = false;
    out_cmd->reserved0 = 0U;
    out_cmd->reserved1 = 0U;
    out_cmd->reserved2 = 0U;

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
static void jana_shell_append_hex64(char *out_buf,
                                    size_t out_cap,
                                    size_t *pos,
                                    uint64_t val)
{
    static const char hex_digits[16] = {
        '0', '1', '2', '3', '4', '5', '6', '7',
        '8', '9', 'A', 'B', 'C', 'D', 'E', 'F'
    };
    char tmp[JANA_SHELL_HEX_TMP_CAP];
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
      loop invariant 0 <= count <= JANA_SHELL_HEX_TMP_CAP;
      loop assigns count, rem, tmp[0 .. JANA_SHELL_HEX_TMP_CAP - 1];
      loop variant rem;
    */
    while ((rem > 0ULL) && (count < (size_t)JANA_SHELL_HEX_TMP_CAP)) {
        uint64_t nib = rem & JANA_SHELL_HEX_MASK;
        tmp[count] = hex_digits[nib];
        count += 1U;
        rem >>= JANA_SHELL_HEX_SHIFT;
    }

    /*@
      loop invariant 0 <= count <= JANA_SHELL_HEX_TMP_CAP;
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

/*@
  requires \valid_read(cmd);
  requires \valid_read(telem);
  requires jana_shell_valid_telemetry(telem);
  requires out_cap >= JANA_SHELL_MIN_OUT_CAP;
  requires out_cap <= JANA_SHELL_OUT_MAX;
  requires \valid(out_buf + (0 .. out_cap - 1));
  requires \valid(pos);
  requires *pos < out_cap;
  requires \separated(cmd, pos, out_buf + (0 .. out_cap - 1));
  requires \separated(telem, pos, out_buf + (0 .. out_cap - 1));
  assigns out_buf[0 .. out_cap - 1], *pos;
  ensures *pos < out_cap;
*/
static void jana_shell_fmt_app(const jana_shell_parsed_t *cmd,
                               const jana_shell_telemetry_t *telem,
                               char *out_buf,
                               size_t out_cap,
                               size_t *pos)
{
    if (cmd->subcmd == JANA_SHELL_SUB_APP_LIST) {
        uint32_t s = 0U;
        jana_shell_append_lit(out_buf, out_cap, pos, "apps:", JANA_SHELL_LEN_APP + 2U);
        /*@
          loop invariant 0 <= s <= telem->num_partitions;
          loop invariant *pos < out_cap;
          loop assigns s, *pos, out_buf[0 .. out_cap - 1];
          loop variant telem->num_partitions - s;
        */
        while (s < telem->num_partitions) {
            jana_shell_append_lit(out_buf, out_cap, pos, " s", 2U);
            jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)s);
            jana_shell_append_lit(out_buf, out_cap, pos, "=", 1U);
            jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->slot_states[s]);
            s += 1U;
        }
        jana_shell_append_lit(out_buf, out_cap, pos, "\n", 1U);
    } else if (cmd->subcmd == JANA_SHELL_SUB_APP_STATUS) {
        if ((!cmd->has_slot_arg) || (cmd->target_slot >= telem->num_partitions)) {
            jana_shell_append_lit(out_buf, out_cap, pos, "err: bad slot\n", JANA_SHELL_LIT_BAD_SLOT);
        } else {
            jana_shell_append_lit(out_buf, out_cap, pos, "app=", JANA_SHELL_LEN_MODE);
            jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)cmd->target_slot);
            jana_shell_append_lit(out_buf, out_cap, pos, " st=", JANA_SHELL_LEN_MODE);
            jana_shell_append_u64(out_buf, out_cap, pos,
                                  (uint64_t)telem->slot_states[cmd->target_slot]);
            jana_shell_append_lit(out_buf, out_cap, pos, "\n", 1U);
        }
    } else if ((cmd->subcmd == JANA_SHELL_SUB_APP_INSTALL) ||
               (cmd->subcmd == JANA_SHELL_SUB_APP_START) ||
               (cmd->subcmd == JANA_SHELL_SUB_APP_STOP) ||
               (cmd->subcmd == JANA_SHELL_SUB_APP_UNINSTALL)) {
        if (telem->op_mode == JANA_MODE_OPERATIONAL) {
            jana_shell_append_lit(out_buf, out_cap, pos,
                                  "err: denied in OPERATIONAL\n",
                                  JANA_SHELL_LIT_DENIED);
        } else {
            jana_shell_append_lit(out_buf, out_cap, pos,
                                  "ok: maintenance allowed\n",
                                  JANA_SHELL_LIT_MAINT_OK);
        }
    } else {
        jana_shell_append_lit(out_buf, out_cap, pos, "err: bad app arg\n", JANA_SHELL_LIT_BAD_APP);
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
static void jana_shell_fmt_memmap(const jana_shell_telemetry_t *telem,
                                   char *out_buf,
                                   size_t out_cap,
                                   size_t *pos)
{
    uint32_t p = 0U;

    jana_shell_append_lit(out_buf, out_cap, pos, "memmap:", JANA_SHELL_LIT_MEMMAP);
    /*@
      loop invariant 0 <= p <= telem->num_partitions;
      loop invariant *pos < out_cap;
      loop assigns p, *pos, out_buf[0 .. out_cap - 1];
      loop variant telem->num_partitions - p;
    */
    for (p = 0U; p < telem->num_partitions; p++) {
        jana_shell_append_lit(out_buf, out_cap, pos, " p", 2U);
        jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)p);
        jana_shell_append_lit(out_buf, out_cap, pos, " pml4=0x", JANA_SHELL_LIT_PML4_HEX);
        jana_shell_append_hex64(out_buf, out_cap, pos, telem->part_pml4_phys[p]);
        jana_shell_append_lit(out_buf, out_cap, pos, " code=0x", JANA_SHELL_LIT_CODE_HEX);
        jana_shell_append_hex64(out_buf, out_cap, pos, telem->part_code_base[p]);
        jana_shell_append_lit(out_buf, out_cap, pos, " data=0x", JANA_SHELL_LIT_DATA_HEX);
        jana_shell_append_hex64(out_buf, out_cap, pos, telem->part_data_base[p]);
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
static void jana_shell_fmt_trace(const jana_shell_telemetry_t *telem,
                                  char *out_buf,
                                  size_t out_cap,
                                  size_t *pos)
{
    jana_shell_append_lit(out_buf, out_cap, pos, "trace: total=", JANA_SHELL_LIT_TRACE);
    jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->trace_total);
    jana_shell_append_lit(out_buf, out_cap, pos, " cnt=", JANA_SHELL_LIT_CNT);
    jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->trace_count);
    jana_shell_append_lit(out_buf, out_cap, pos, " last_p=", JANA_SHELL_LIT_LAST_P);
    jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->trace_last_part);
    jana_shell_append_lit(out_buf, out_cap, pos, " f=", JANA_SHELL_LIT_F);
    jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->trace_last_fault);
    jana_shell_append_lit(out_buf, out_cap, pos, " act=", JANA_SHELL_LIT_ACT);
    jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->trace_last_action);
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
static void jana_shell_fmt_hm(const jana_shell_telemetry_t *telem,
                               char *out_buf,
                               size_t out_cap,
                               size_t *pos)
{
    uint32_t p = 0U;

    jana_shell_append_lit(out_buf, out_cap, pos, "hm: safe=", JANA_SHELL_LIT_HM);
    jana_shell_append_u64(out_buf, out_cap, pos, telem->hm_safe_mode ? 1ULL : 0ULL);
    jana_shell_append_lit(out_buf, out_cap, pos, " hb=", JANA_SHELL_LIT_HB);
    jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->hm_hb_state);

    /*@
      loop invariant 0 <= p <= telem->num_partitions;
      loop invariant *pos < out_cap;
      loop assigns p, *pos, out_buf[0 .. out_cap - 1];
      loop variant telem->num_partitions - p;
    */
    for (p = 0U; p < telem->num_partitions; p++) {
        jana_shell_append_lit(out_buf, out_cap, pos, " p", 2U);
        jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)p);
        jana_shell_append_lit(out_buf, out_cap, pos, ":s", 2U);
        jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->hm_part_states[p]);
        jana_shell_append_lit(out_buf, out_cap, pos, "/f", 2U);
        jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->hm_part_faults[p]);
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
static void jana_shell_fmt_ipc(const jana_shell_telemetry_t *telem,
                                char *out_buf,
                                size_t out_cap,
                                size_t *pos)
{
    jana_shell_append_lit(out_buf, out_cap, pos, "ipc: caps=", JANA_SHELL_LIT_IPC);
    jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->ipc_cap_count);
    jana_shell_append_lit(out_buf, out_cap, pos, " r2l=", JANA_SHELL_LIT_R2L);
    jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->ipc_rtos_to_linux_cnt);
    jana_shell_append_lit(out_buf, out_cap, pos, " l2r=", JANA_SHELL_LIT_L2R);
    jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->ipc_linux_to_rtos_cnt);
    jana_shell_append_lit(out_buf, out_cap, pos, " ivs=", JANA_SHELL_LIT_IVS);
    jana_shell_append_u64(out_buf, out_cap, pos, telem->ivshmem_ipc_ready ? 1ULL : 0ULL);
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
static void jana_shell_fmt_power(const jana_shell_telemetry_t *telem,
                                  char *out_buf,
                                  size_t out_cap,
                                  size_t *pos)
{
    uint32_t c = 0U;

    jana_shell_append_lit(out_buf, out_cap, pos, "power: max_c=", JANA_SHELL_LIT_POWER);
    jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->pwr_max_cstate);
    jana_shell_append_lit(out_buf, out_cap, pos, " p_lock=", JANA_SHELL_LIT_PLOCK);
    jana_shell_append_u64(out_buf, out_cap, pos, telem->pwr_pstate_locked ? 1ULL : 0ULL);
    jana_shell_append_lit(out_buf, out_cap, pos, " cat=", JANA_SHELL_LIT_CAT);
    jana_shell_append_u64(out_buf, out_cap, pos, telem->pwr_cat_active ? 1ULL : 0ULL);

    /*@
      loop invariant 0 <= c <= telem->num_cores;
      loop invariant *pos < out_cap;
      loop assigns c, *pos, out_buf[0 .. out_cap - 1];
      loop variant telem->num_cores - c;
    */
    for (c = 0U; c < telem->num_cores; c++) {
        jana_shell_append_lit(out_buf, out_cap, pos, " c", 2U);
        jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)c);
        jana_shell_append_lit(out_buf, out_cap, pos, ":C", 2U);
        jana_shell_append_u64(out_buf, out_cap, pos, (uint64_t)telem->pwr_core_cstate[c]);
    }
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
    if ((out_cmd->cmd_id == JANA_SHELL_CMD_MODE) || (out_cmd->cmd_id == JANA_SHELL_CMD_APP)) {
        jana_shell_parse_subcmd(line, effective_len, out_cmd);
    } else {
        out_cmd->subcmd = JANA_SHELL_SUB_NONE;
    }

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
        ((telem->op_mode != JANA_MODE_OPERATIONAL) && (telem->op_mode != JANA_MODE_MAINTENANCE)) ||
        (telem->trace_count > JANA_TRACE_SLOTS) ||
        (telem->hm_hb_state >= JANA_HB_MAX_STATES) ||
        (telem->pwr_max_cstate >= JANA_PWR_MAX_STATES) ||
        (telem->mono_sec < 0LL) ||
        (telem->mono_nsec < 0LL) ||
        (telem->mono_nsec >= JANA_NSEC_PER_SEC)) {
        return JANA_ERR_INVALID_ARG;
    }

    if (cmd->cmd_id == JANA_SHELL_CMD_HELP) {
        jana_shell_append_lit(out_buf, out_cap, &pos,
                              "cmds: help status ps cores clock sched mode app memmap trace hm ipc power\n",
                              JANA_SHELL_LIT_HELP_LEN);
    } else if ((cmd->cmd_id == JANA_SHELL_CMD_STATUS) || (cmd->cmd_id == JANA_SHELL_CMD_PS)) {
        jana_shell_fmt_status(telem, out_buf, out_cap, &pos);
    } else if (cmd->cmd_id == JANA_SHELL_CMD_CORES) {
        jana_shell_fmt_cores(telem, out_buf, out_cap, &pos);
    } else if (cmd->cmd_id == JANA_SHELL_CMD_CLOCK) {
        jana_shell_fmt_clock(telem, out_buf, out_cap, &pos);
    } else if (cmd->cmd_id == JANA_SHELL_CMD_SCHED) {
        jana_shell_fmt_sched(telem, out_buf, out_cap, &pos);
    } else if (cmd->cmd_id == JANA_SHELL_CMD_MODE) {
        if (cmd->subcmd == JANA_SHELL_SUB_INVALID) {
            jana_shell_append_lit(out_buf, out_cap, &pos,
                                  "err: bad mode arg\n",
                                  JANA_SHELL_LIT_BAD_MODE);
        } else if (telem->op_mode == JANA_MODE_OPERATIONAL) {
            jana_shell_append_lit(out_buf, out_cap, &pos,
                                  "mode=OPERATIONAL\n",
                                  JANA_SHELL_LIT_MODE_OP);
        } else {
            jana_shell_append_lit(out_buf, out_cap, &pos,
                                  "mode=MAINTENANCE\n",
                                  JANA_SHELL_LIT_MODE_MN);
        }
    } else if (cmd->cmd_id == JANA_SHELL_CMD_APP) {
        jana_shell_fmt_app(cmd, telem, out_buf, out_cap, &pos);
    } else if (cmd->cmd_id == JANA_SHELL_CMD_MEMMAP) {
        jana_shell_fmt_memmap(telem, out_buf, out_cap, &pos);
    } else if (cmd->cmd_id == JANA_SHELL_CMD_TRACE) {
        jana_shell_fmt_trace(telem, out_buf, out_cap, &pos);
    } else if (cmd->cmd_id == JANA_SHELL_CMD_HM) {
        jana_shell_fmt_hm(telem, out_buf, out_cap, &pos);
    } else if (cmd->cmd_id == JANA_SHELL_CMD_IPC) {
        jana_shell_fmt_ipc(telem, out_buf, out_cap, &pos);
    } else if (cmd->cmd_id == JANA_SHELL_CMD_POWER) {
        jana_shell_fmt_power(telem, out_buf, out_cap, &pos);
    } else if (cmd->cmd_id == JANA_SHELL_CMD_EMPTY) {
        pos = 0U;
    } else {
        jana_shell_append_lit(out_buf, out_cap, &pos, "err: unknown cmd\n", JANA_SHELL_LIT_ERR_LEN);
    }

    out_buf[pos] = '\0';
    *out_len = pos;
    return JANA_OK;
}

/*@
  requires \valid_read(cmd);
  requires \valid(slots);
  requires (img == \null) || \valid_read(img);
  requires (img != \null) ==> \separated(slots, img);
  requires out_cap >= JANA_SHELL_MIN_OUT_CAP;
  requires out_cap <= JANA_SHELL_OUT_MAX;
  requires \valid(out_buf + (0 .. out_cap - 1));
  requires \valid(pos);
  requires *pos == 0;
  requires \separated(cmd, slots, pos, out_buf + (0 .. out_cap - 1));
  assigns slots->slots[0 .. JANA_MAX_PARTITIONS - 1],
          slots->backing[0 .. JANA_MAX_PARTITIONS - 1],
          out_buf[0 .. out_cap - 1],
          *pos;
  ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED);
  ensures (\result == JANA_OK) ==> (*pos < out_cap);
*/
static jana_status_t jana_shell_dispatch_app(const jana_shell_parsed_t *cmd,
                                             jana_slot_table_t *slots,
                                             const jana_elf64_image_t *img,
                                             char *out_buf,
                                             size_t out_cap,
                                             size_t *pos)
{
    jana_status_t op_st = JANA_OK;

    if (!cmd->has_slot_arg) {
        jana_shell_append_lit(out_buf, out_cap, pos, "err: bad slot\n", JANA_SHELL_LIT_BAD_SLOT);
        return JANA_OK;
    }

    if (cmd->subcmd == JANA_SHELL_SUB_APP_INSTALL) {
        if (img == NULL) {
            op_st = JANA_ERR_INVALID_ARG;
        } else {
            op_st = jana_slot_install(slots, cmd->target_slot, img, JANA_CAP_READ);
        }
    } else if (cmd->subcmd == JANA_SHELL_SUB_APP_START) {
        op_st = jana_slot_start(slots, cmd->target_slot);
    } else if (cmd->subcmd == JANA_SHELL_SUB_APP_STOP) {
        op_st = jana_slot_stop(slots, cmd->target_slot);
    } else {
        op_st = jana_slot_uninstall(slots, cmd->target_slot);
    }

    if (op_st == JANA_ERR_NOT_INITIALIZED) {
        return JANA_ERR_NOT_INITIALIZED;
    }
    if (op_st == JANA_ERR_DENIED) {
        jana_shell_append_lit(out_buf, out_cap, pos,
                              "err: denied in OPERATIONAL\n",
                              JANA_SHELL_LIT_DENIED);
    } else if (op_st != JANA_OK) {
        jana_shell_append_lit(out_buf, out_cap, pos,
                              "err: app op failed\n",
                              JANA_SHELL_LIT_APP_FAIL);
    } else {
        jana_shell_append_lit(out_buf, out_cap, pos,
                              "ok: app op done\n",
                              JANA_SHELL_LIT_APP_OK);
    }

    return JANA_OK;
}

jana_status_t jana_shell_dispatch(const jana_shell_parsed_t *cmd,
                                  jana_slot_table_t *slots,
                                  const jana_elf64_image_t *img,
                                  const jana_shell_telemetry_t *telem,
                                  char *out_buf,
                                  size_t out_cap,
                                  size_t *out_len)
{
    size_t pos = 0U;

    if ((cmd == NULL) || (slots == NULL) || (telem == NULL) ||
        (out_buf == NULL) || (out_len == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if ((out_cap < (size_t)JANA_SHELL_MIN_OUT_CAP) || (out_cap > (size_t)JANA_SHELL_OUT_MAX)) {
        return JANA_ERR_INVALID_ARG;
    }

    if (!slots->initialized) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if ((cmd->cmd_id == JANA_SHELL_CMD_MODE) &&
        ((cmd->subcmd == JANA_SHELL_SUB_MODE_OP) || (cmd->subcmd == JANA_SHELL_SUB_MODE_MAINT))) {
        uint32_t target_mode = (cmd->subcmd == JANA_SHELL_SUB_MODE_OP)
                                   ? JANA_MODE_OPERATIONAL
                                   : JANA_MODE_MAINTENANCE;
        jana_status_t op_st = jana_slot_set_mode(slots, target_mode);
        if (op_st != JANA_OK) {
            return op_st;
        }
        if (target_mode == JANA_MODE_OPERATIONAL) {
            jana_shell_append_lit(out_buf, out_cap, &pos, "mode=OPERATIONAL\n",
                                  JANA_SHELL_LIT_MODE_OP);
        } else {
            jana_shell_append_lit(out_buf, out_cap, &pos, "mode=MAINTENANCE\n",
                                  JANA_SHELL_LIT_MODE_MN);
        }
        out_buf[pos] = '\0';
        *out_len = pos;
        return JANA_OK;
    }

    if ((cmd->cmd_id == JANA_SHELL_CMD_APP) &&
        ((cmd->subcmd == JANA_SHELL_SUB_APP_INSTALL) ||
         (cmd->subcmd == JANA_SHELL_SUB_APP_START) ||
         (cmd->subcmd == JANA_SHELL_SUB_APP_STOP) ||
         (cmd->subcmd == JANA_SHELL_SUB_APP_UNINSTALL))) {
        jana_status_t app_st = jana_shell_dispatch_app(cmd, slots, img, out_buf, out_cap, &pos);
        if (app_st != JANA_OK) {
            return app_st;
        }
        out_buf[pos] = '\0';
        *out_len = pos;
        return JANA_OK;
    }

    return jana_shell_execute(cmd, telem, out_buf, out_cap, out_len);
}
