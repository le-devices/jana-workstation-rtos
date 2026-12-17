/**
 * @file jana_shell_bridge.c
 * @brief Host C bridge for JANA Studio executing real shell/jana_shell.c and kernel/slot_loader.c.
 * @req HLR-IDE-003, HLR-IDE-004, HLR-SHELL-001, HLR-SHELL-005
 * @llr LLR-IDE-006, LLR-IDE-007
 * SPDX-License-Identifier: Apache-2.0
 */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "jana/shell.h"
#include "jana/slot_loader.h"

#define JANA_BRIDGE_STATE_MAGIC   0x4A534231U
#define JANA_BRIDGE_DEFAULT_CORES 2U
#define JANA_BRIDGE_DEFAULT_PARTS 3U
#define JANA_BRIDGE_DEFAULT_MF    6U
#define JANA_BRIDGE_MIN_CAP_BITS  16U

typedef struct {
    uint32_t magic;
    uint32_t reserved0;
    jana_slot_table_t slots;
    jana_shell_telemetry_t telem;
} jana_bridge_state_t;

static jana_bridge_state_t g_state;
static jana_elf64_image_t g_elf_img;
static jana_shell_parsed_t g_parsed;
static char g_out_buf[JANA_SHELL_OUT_MAX];
static uint8_t g_raw_elf[JANA_ELF_HDR_BUF_MAX];

static void bridge_init_default_state(jana_bridge_state_t *st)
{
    uint32_t i = 0U;

    (void)memset(st, 0, sizeof(*st));
    st->magic = JANA_BRIDGE_STATE_MAGIC;
    st->reserved0 = 0U;
    (void)jana_slot_table_init(&st->slots, JANA_MAX_PARTITIONS, JANA_MODE_OPERATIONAL);

    st->telem.num_cores = JANA_BRIDGE_DEFAULT_CORES;
    st->telem.num_partitions = JANA_BRIDGE_DEFAULT_PARTS;
    st->telem.major_frame_ticks = JANA_BRIDGE_DEFAULT_MF;
    st->telem.op_mode = st->slots.op_mode;
    st->telem.mono_sec = 0;
    st->telem.mono_nsec = 12000000;
    st->telem.core_active_partition[0] = 0U;
    st->telem.core_active_partition[1] = 1U;
    st->telem.core_major_frames[0] = 2ULL;
    st->telem.core_major_frames[1] = 2ULL;

    for (i = 0U; i < JANA_BRIDGE_DEFAULT_PARTS; i++) {
        uint64_t base = (uint64_t)(i + 1U) * 0x01000000ULL;
        st->telem.part_code_base[i] = base;
        st->telem.part_data_base[i] = base + 0x00010000ULL;
        st->telem.part_pml4_phys[i] = base + 0x00030000ULL;
        st->telem.hm_part_states[i] = JANA_HM_STATE_HEALTHY;
        st->telem.hm_part_faults[i] = 0U;
    }

    for (i = 0U; i < JANA_MAX_PARTITIONS; i++) {
        st->telem.slot_states[i] = st->slots.slots[i].state;
    }

    st->telem.space_isolation_active = true;
    st->telem.nxe_enabled = true;
    st->telem.smep_enabled = true;
    st->telem.smap_enabled = true;
    st->telem.ivshmem_present = true;
    st->telem.ivshmem_ipc_ready = true;
    st->telem.ivshmem_peer_id = 1U;
    st->telem.ipc_cap_count = 2U;
    st->telem.hm_hb_state = JANA_HB_ONLINE;
    st->telem.pwr_max_cstate = JANA_PWR_C1E;
    st->telem.pwr_pstate_locked = true;
    st->telem.pwr_cat_active = true;
    st->telem.pwr_pstate_ratio = 24U;
}

static bool bridge_load_state(const char *path, jana_bridge_state_t *st)
{
    FILE *fp = NULL;
    size_t n = 0U;

    if (path == NULL) {
        bridge_init_default_state(st);
        return true;
    }

    fp = fopen(path, "rb");
    if (fp == NULL) {
        bridge_init_default_state(st);
        return true;
    }

    n = fread(st, 1U, sizeof(*st), fp);
    (void)fclose(fp);
    if ((n != sizeof(*st)) || (st->magic != JANA_BRIDGE_STATE_MAGIC) || (st->reserved0 != 0U) || (!st->slots.initialized)) {
        bridge_init_default_state(st);
    }
    return true;
}

static bool bridge_save_state(const char *path, const jana_bridge_state_t *st)
{
    FILE *fp = NULL;
    size_t n = 0U;

    if (path == NULL) {
        return true;
    }
    fp = fopen(path, "wb");
    if (fp == NULL) {
        return false;
    }
    n = fwrite(st, 1U, sizeof(*st), fp);
    (void)fclose(fp);
    return n == sizeof(*st);
}

static bool bridge_is_backing_zero(const jana_slot_backing_t *bk)
{
    uint32_t i = 0U;

    for (i = 0U; i < JANA_SLOT_PML4_ENTRIES; i++) {
        if (bk->pml4_entries[i] != 0ULL) {
            return false;
        }
    }
    for (i = 0U; i < JANA_SLOT_SAVED_REGS; i++) {
        if (bk->saved_regs[i] != 0ULL) {
            return false;
        }
    }
    for (i = 0U; i < JANA_SLOT_RAM_WORDS; i++) {
        if (bk->ram_words[i] != 0ULL) {
            return false;
        }
    }
    return true;
}

static void print_json_escaped(const char *s)
{
    const char *p = s;
    putchar('"');
    while ((p != NULL) && (*p != '\0')) {
        unsigned char c = (unsigned char)*p;
        if (c == '"') {
            fputs("\\\"", stdout);
        } else if (c == '\\') {
            fputs("\\\\", stdout);
        } else if (c == '\n') {
            fputs("\\n", stdout);
        } else if (c == '\r') {
            fputs("\\r", stdout);
        } else if (c == '\t') {
            fputs("\\t", stdout);
        } else if (c < 0x20U) {
            printf("\\u%04x", (unsigned int)c);
        } else {
            putchar((int)c);
        }
        p++;
    }
    putchar('"');
}

static bool read_elf_header_bytes(const char *elf_path, size_t *out_len)
{
    FILE *fp = fopen(elf_path, "rb");
    size_t n = 0U;

    if (fp == NULL) {
        return false;
    }
    (void)memset(g_raw_elf, 0, sizeof(g_raw_elf));
    n = fread(g_raw_elf, 1U, JANA_ELF_HDR_BUF_MAX, fp);
    (void)fclose(fp);
    if (n < JANA_ELF_EHDR_SIZE) {
        return false;
    }
    *out_len = n;
    return true;
}

static void print_state_json(jana_status_t status, const char *output)
{
    uint32_t i = 0U;

    printf("{\n");
    printf("  \"status\": %u,\n", (unsigned int)status);
    printf("  \"op_mode\": \"%s\",\n",
           (g_state.slots.op_mode == JANA_MODE_MAINTENANCE) ? "MAINTENANCE" : "OPERATIONAL");
    printf("  \"output\": ");
    print_json_escaped(output);
    printf(",\n");
    printf("  \"slots\": [\n");
    for (i = 0U; i < g_state.slots.num_slots; i++) {
        const jana_static_slot_t *s = &g_state.slots.slots[i];
        bool zero = bridge_is_backing_zero(&g_state.slots.backing[i]);
        const char *st_name = "EMPTY";
        if (s->state == JANA_SLOT_INSTALLED) {
            st_name = "INSTALLED";
        } else if (s->state == JANA_SLOT_RUNNING) {
            st_name = "RUNNING";
        }
        printf("    {\"slot_id\": %u, \"state\": \"%s\", \"phys_base\": \"0x%08" PRIx64
               "\", \"phys_size\": %" PRIu64 ", \"entry_vaddr\": \"0x%08" PRIx64
               "\", \"integrity_tag\": \"0x%016" PRIx64 "\", \"ipc_cap_mask\": %u, "
               "\"scrub_count\": %u, \"quiesced\": %s, \"backing_all_zero\": %s}%s\n",
               s->slot_id,
               st_name,
               s->phys_base,
               s->phys_size,
               s->entry_vaddr,
               s->integrity_tag,
               s->ipc_cap_mask,
               s->scrub_count,
               s->quiesced ? "true" : "false",
               zero ? "true" : "false",
               ((i + 1U) < g_state.slots.num_slots) ? "," : "");
    }
    printf("  ]\n");
    printf("}\n");
}

static int cmd_sign_elf(const char *elf_path, int32_t slot_id)
{
    size_t raw_len = 0U;
    jana_status_t st = JANA_OK;
    uint64_t tag = 0ULL;
    bool fit_ok = false;

    if (!read_elf_header_bytes(elf_path, &raw_len)) {
        fprintf(stderr, "Failed to read ELF64 header from %s\n", elf_path);
        return 1;
    }

    st = jana_slot_parse_elf64(g_raw_elf, raw_len, 1ULL, &g_elf_img);
    if (st != JANA_OK) {
        fprintf(stderr, "jana_slot_parse_elf64 failed: %u\n", (unsigned int)st);
        return 1;
    }

    tag = jana_slot_compute_integrity(&g_elf_img);
    g_elf_img.integrity_tag = tag;

    if ((slot_id >= 0) && ((uint32_t)slot_id < JANA_MAX_PARTITIONS)) {
        bridge_init_default_state(&g_state);
        fit_ok = (jana_slot_validate_image_fit(&g_state.slots.slots[(uint32_t)slot_id], &g_elf_img) == JANA_OK);
    }

    printf("{\n");
    printf("  \"elf_path\": ");
    print_json_escaped(elf_path);
    printf(",\n");
    printf("  \"magic\": \"0x%08x\",\n", g_elf_img.magic);
    printf("  \"elf_type\": %u,\n", (unsigned int)g_elf_img.elf_type);
    printf("  \"machine\": %u,\n", (unsigned int)g_elf_img.machine);
    printf("  \"phnum\": %u,\n", (unsigned int)g_elf_img.phnum);
    printf("  \"entry_vaddr\": \"0x%016" PRIx64 "\",\n", g_elf_img.entry_vaddr);
    printf("  \"integrity_tag_hex\": \"0x%016" PRIx64 "\",\n", tag);
    printf("  \"integrity_tag_u64\": %" PRIu64 ",\n", tag);
    printf("  \"slot_fit_checked\": %s,\n", (slot_id >= 0) ? "true" : "false");
    printf("  \"slot_fit_ok\": %s\n", fit_ok ? "true" : "false");
    printf("}\n");
    return 0;
}

int main(int argc, char **argv)
{
    const char *state_path = NULL;
    const char *cmd_str = NULL;
    const char *elf_path = NULL;
    const char *sign_elf_path = NULL;
    const char *tag_str = NULL;
    bool reset_state = false;
    int32_t slot_id = -1;
    int i = 1;
    const jana_elf64_image_t *img_ptr = NULL;
    size_t out_len = 0U;
    jana_status_t st = JANA_OK;

    while (i < argc) {
        if ((strcmp(argv[i], "--state") == 0) && ((i + 1) < argc)) {
            state_path = argv[i + 1];
            i += 2;
        } else if ((strcmp(argv[i], "--cmd") == 0) && ((i + 1) < argc)) {
            cmd_str = argv[i + 1];
            i += 2;
        } else if ((strcmp(argv[i], "--elf") == 0) && ((i + 1) < argc)) {
            elf_path = argv[i + 1];
            i += 2;
        } else if ((strcmp(argv[i], "--tag") == 0) && ((i + 1) < argc)) {
            tag_str = argv[i + 1];
            i += 2;
        } else if ((strcmp(argv[i], "--sign-elf") == 0) && ((i + 1) < argc)) {
            sign_elf_path = argv[i + 1];
            i += 2;
        } else if ((strcmp(argv[i], "--slot") == 0) && ((i + 1) < argc)) {
            char *endp = NULL;
            long parsed_slot = 0L;
            errno = 0;
            parsed_slot = strtol(argv[i + 1], &endp, 10);
            if ((errno != 0) || (endp == argv[i + 1]) || (*endp != '\0') ||
                (parsed_slot < 0L) || (parsed_slot >= (long)JANA_MAX_PARTITIONS)) {
                fprintf(stderr, "Invalid --slot argument: %s\n", argv[i + 1]);
                return 2;
            }
            slot_id = (int32_t)parsed_slot;
            i += 2;
        } else if (strcmp(argv[i], "--reset") == 0) {
            reset_state = true;
            i += 1;
        } else {
            fprintf(stderr, "Unknown argument: %s\n", argv[i]);
            return 2;
        }
    }

    if (sign_elf_path != NULL) {
        return cmd_sign_elf(sign_elf_path, slot_id);
    }

    if (reset_state) {
        bridge_init_default_state(&g_state);
        if (!bridge_save_state(state_path, &g_state)) {
            fprintf(stderr, "Failed to save reset state\n");
            return 1;
        }
        print_state_json(JANA_OK, "state reset\n");
        return 0;
    }

    if (cmd_str == NULL) {
        fprintf(stderr, "Usage: %s [--state file] --cmd \"<cmd>\" [--elf path --tag hex] | --sign-elf path\n",
                argv[0]);
        return 2;
    }

    (void)bridge_load_state(state_path, &g_state);

    if (elf_path != NULL) {
        size_t raw_len = 0U;
        uint64_t tag = 0ULL;
        if (!read_elf_header_bytes(elf_path, &raw_len)) {
            fprintf(stderr, "Failed to read ELF file: %s\n", elf_path);
            return 1;
        }
        if (jana_slot_parse_elf64(g_raw_elf, raw_len, 1ULL, &g_elf_img) != JANA_OK) {
            fprintf(stderr, "Invalid ELF64 header: %s\n", elf_path);
            return 1;
        }
        if (tag_str != NULL) {
            char *tag_end = NULL;
            errno = 0;
            tag = strtoull(tag_str, &tag_end, 0);
            if ((errno != 0) || (tag_end == tag_str) || (*tag_end != '\0')) {
                fprintf(stderr, "Invalid --tag argument: %s\n", tag_str);
                return 2;
            }
        } else {
            tag = jana_slot_compute_integrity(&g_elf_img);
        }
        g_elf_img.integrity_tag = tag;
        img_ptr = &g_elf_img;
    }

    st = jana_shell_parse_line(cmd_str, strlen(cmd_str), &g_parsed);
    if (st != JANA_OK) {
        print_state_json(st, "err: parse failed\n");
        return 1;
    }

    (void)memset(g_out_buf, 0, sizeof(g_out_buf));
    st = jana_shell_dispatch(&g_parsed,
                             &g_state.slots,
                             img_ptr,
                             &g_state.telem,
                             g_out_buf,
                             sizeof(g_out_buf),
                             &out_len);

    g_state.telem.op_mode = g_state.slots.op_mode;
    for (uint32_t k = 0U; k < JANA_MAX_PARTITIONS; k++) {
        g_state.telem.slot_states[k] = g_state.slots.slots[k].state;
    }

    if (!bridge_save_state(state_path, &g_state)) {
        fprintf(stderr, "Failed to save state\n");
        return 1;
    }

    print_state_json(st, g_out_buf);
    return (st == JANA_OK) ? 0 : 1;
}
