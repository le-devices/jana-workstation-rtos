/**
 * @file jana_debug_engine.c
 * @brief Native live RTOS debug engine linked directly to verified JANA modules (zero heap).
 * @req HLR-IDE-003, HLR-SAFE-005, HLR-IO-003, HLR-SYS-003, HLR-POSIX-004, HLR-POSIX-005, HLR-IPC-003
 * @llr LLR-IDE-005, LLR-IDE-006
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

#include "jana/hm.h"
#include "jana/ivshmem_ipc.h"
#include "jana/mc_sched.h"
#include "jana/posix/jana_ipc.h"
#include "jana/posix/jana_pthread.h"
#include "jana/posix/jana_time.h"
#include "jana/power_mgr.h"
#include "jana/slot_loader.h"
#include "jana/space_part.h"
#include "jana/spsc_ring.h"

#define JANA_DBG_CMD_MAX         1024U
#define JANA_DBG_MAX_BPS         16U
#define JANA_DBG_MAX_WPS         16U
#define JANA_DBG_TIMELINE_SLOTS  32U
#define JANA_DBG_LOC_MAX         96U
#define JANA_DBG_TELEM_LEN       16U
#define JANA_DBG_LAT_LEN         8U
#define JANA_DBG_IPC_BUF_LEN     32U
#define JANA_DBG_MEM_DUMP_MAX    256U
#define JANA_DBG_PHASE_COUNT     8U
#define JANA_DBG_DEFAULT_CORES   2U
#define JANA_DBG_DEFAULT_PARTS   3U
#define JANA_DBG_DEFAULT_MF      6U
#define JANA_DBG_DEFAULT_TICK_NS 1000000LL

typedef enum {
    JANA_VAL_U8 = 0,
    JANA_VAL_U16 = 1,
    JANA_VAL_U32 = 2,
    JANA_VAL_U64 = 3,
    JANA_VAL_I32 = 4,
    JANA_VAL_I64 = 5,
    JANA_VAL_BOOL = 6
} jana_val_kind_t;

typedef struct {
    const char *name;
    const char *c_type;
    const char *category;
    void *ptr;
    size_t size_bytes;
    jana_val_kind_t kind;
    bool is_mutable;
} jana_dbg_scalar_desc_t;

typedef struct {
    const char *name;
    const void *ptr;
    size_t size_bytes;
} jana_dbg_mem_region_t;

typedef struct {
    uint64_t rip;
    uint64_t rsp;
    uint64_t rbp;
    uint64_t rax;
    uint64_t rdi;
    uint64_t rsi;
    uint64_t rdx;
    uint64_t rcx;
    uint64_t rflags;
    uint64_t cr0;
    uint64_t cr3;
    uint64_t cr4;
} jana_dbg_regs_t;

typedef struct {
    uint32_t id;
    uint32_t hit_count;
    bool active;
    bool enabled;
    char location[JANA_DBG_LOC_MAX];
} jana_dbg_bp_t;

typedef struct {
    uint64_t last_raw;
    uint32_t id;
    uint32_t hit_count;
    size_t size_bytes;
    void *ptr;
    jana_val_kind_t kind;
    bool active;
    bool enabled;
    char expr[JANA_DBG_LOC_MAX];
    char old_val[48];
    char new_val[48];
} jana_dbg_wp_t;

typedef struct {
    uint64_t seq;
    uint64_t tick;
    uint32_t core;
    uint32_t partition;
    uint32_t phase;
    uint32_t depth;
    const char *event_kind;
    const char *func;
    char detail[64];
} jana_dbg_timeline_entry_t;

static const jana_mc_schedule_config_t g_default_mc_cfg = {
    .num_cores = JANA_DBG_DEFAULT_CORES,
    .num_global_partitions = JANA_DBG_DEFAULT_PARTS,
    .major_frame_ticks = JANA_DBG_DEFAULT_MF,
    .partition_owner_core = { 0U, 1U, 0U },
    .core_configs = {
        {
            .num_partitions = JANA_DBG_DEFAULT_PARTS,
            .num_windows = 2U,
            .major_frame_ticks = JANA_DBG_DEFAULT_MF,
            .windows = {
                { .partition_id = 0U, .duration_ticks = 4U },
                { .partition_id = 2U, .duration_ticks = 2U }
            }
        },
        {
            .num_partitions = JANA_DBG_DEFAULT_PARTS,
            .num_windows = 1U,
            .major_frame_ticks = JANA_DBG_DEFAULT_MF,
            .windows = {
                { .partition_id = 1U, .duration_ticks = 6U }
            }
        }
    }
};

static const jana_space_config_t g_default_space_cfg = {
    .num_partitions = JANA_DBG_DEFAULT_PARTS,
    .num_caps = 2U,
    .partitions = {
        {
            .code_region = { .base_addr = 0x01000000ULL, .size_bytes = 0x00010000ULL },
            .data_region = { .base_addr = 0x01010000ULL, .size_bytes = 0x00010000ULL },
            .stack_region = { .base_addr = 0x01020000ULL, .size_bytes = 0x00010000ULL },
            .pml4_phys_addr = 0x01030000ULL,
            .partition_id = 0U,
            .ring = JANA_RING3_USER
        },
        {
            .code_region = { .base_addr = 0x02000000ULL, .size_bytes = 0x00010000ULL },
            .data_region = { .base_addr = 0x02010000ULL, .size_bytes = 0x00010000ULL },
            .stack_region = { .base_addr = 0x02020000ULL, .size_bytes = 0x00010000ULL },
            .pml4_phys_addr = 0x02030000ULL,
            .partition_id = 1U,
            .ring = JANA_RING3_USER
        },
        {
            .code_region = { .base_addr = 0x03000000ULL, .size_bytes = 0x00010000ULL },
            .data_region = { .base_addr = 0x03010000ULL, .size_bytes = 0x00010000ULL },
            .stack_region = { .base_addr = 0x03020000ULL, .size_bytes = 0x00010000ULL },
            .pml4_phys_addr = 0x03030000ULL,
            .partition_id = 2U,
            .ring = JANA_RING3_USER
        }
    },
    .caps = {
        {
            .channel_id = 0U,
            .sender_partition_id = 0U,
            .receiver_partition_id = 1U,
            .rights = JANA_CAP_READ | JANA_CAP_WRITE
        },
        {
            .channel_id = 1U,
            .sender_partition_id = 2U,
            .receiver_partition_id = 0U,
            .rights = JANA_CAP_TELEMETRY_RO
        }
    }
};

static jana_mc_sched_state_t g_mc_sched;
static jana_space_state_t g_space_state;
static jana_spsc_ring_t g_spsc_ring;
static jana_slot_table_t g_slot_table;
static jana_hm_config_t g_hm_cfg;
static jana_hm_state_t g_hm_state;
static jana_hm_hb_t g_hm_hb;
static jana_pwr_config_t g_pwr_cfg;
static jana_pwr_state_t g_pwr_state;
static jana_posix_clock_t g_posix_clock;
static jana_timespec_t g_clock_ts;
static jana_pthread_table_t g_pthread_tbl;
static jana_ipc_table_t g_ipc_tbl;
static jana_ivshmem_wire_t g_ivshmem_wire;

static int32_t g_mq_cmd_fd = -1;
static int32_t g_mq_telem_fd = -1;
static int32_t g_mq_fault_fd = -1;
static int32_t g_shm_iv_fd = -1;
static int32_t g_shm_telem_fd = -1;
static uint32_t g_selected_tid = 0U;

static int32_t g_telemetry_samples[JANA_DBG_TELEM_LEN];
static uint64_t g_latency_ns_hist[JANA_DBG_LAT_LEN];
static uint8_t g_ipc_payload_buf[JANA_DBG_IPC_BUF_LEN];

static uint64_t g_dbg_tick = 0ULL;
static uint32_t g_dbg_phase = 0U;
static uint32_t g_dbg_call_depth = 0U;
static uint32_t g_dbg_active_core = 0U;
static uint32_t g_dbg_last_status = 0U;
static bool g_dbg_stopped = false;
static int32_t g_dbg_last_hit_bp = -1;
static int32_t g_dbg_last_hit_wp = -1;
static jana_dbg_regs_t g_dbg_regs;
static jana_dbg_bp_t g_breakpoints[JANA_DBG_MAX_BPS];
static uint32_t g_next_bp_id = 1U;
static jana_dbg_wp_t g_watchpoints[JANA_DBG_MAX_WPS];
static uint32_t g_next_wp_id = 1U;
static jana_dbg_timeline_entry_t g_timeline[JANA_DBG_TIMELINE_SLOTS];
static uint64_t g_timeline_seq = 0ULL;
static uint32_t g_timeline_head = 0U;
static uint32_t g_timeline_count = 0U;

static char g_cmd_buf[JANA_DBG_CMD_MAX];
static uint8_t g_dump_scratch[JANA_DBG_MEM_DUMP_MAX];
static char g_tl_detail[64];
static uint8_t g_mq_tx_buf[JANA_POSIX_MQ_MSGSIZE];
static uint8_t g_mq_rx_buf[JANA_POSIX_MQ_MSGSIZE];
static jana_ivshmem_msg_t g_iv_msg_tmp;

typedef void (*jana_void_fn_t)(void);

static uint64_t ptr_to_u64(const void *p)
{
    uintptr_t u = (uintptr_t)p;
    return (uint64_t)u;
}

static uint64_t fn_to_u64(jana_void_fn_t fn)
{
    uint64_t val = 0ULL;
    (void)memcpy(&val, &fn, sizeof(val));
    return val;
}

static void print_json_str(const char *s)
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

static const char *hm_fault_name(uint32_t fc)
{
    switch (fc) {
    case JANA_HM_FAULT_DE:
        return "#DE";
    case JANA_HM_FAULT_UD:
        return "#UD";
    case JANA_HM_FAULT_DF:
        return "#DF";
    case JANA_HM_FAULT_GP:
        return "#GP";
    case JANA_HM_FAULT_PF:
        return "#PF";
    case JANA_HM_FAULT_TSP_OVERRUN:
        return "TSP_OVERRUN";
    case JANA_HM_FAULT_LINUX_HB_LOSS:
        return "LINUX_HB_LOSS";
    default:
        return "UNKNOWN";
    }
}

static const char *hm_action_name(uint32_t act)
{
    switch (act) {
    case JANA_HM_ACT_IGNORE:
        return "IGNORE";
    case JANA_HM_ACT_RESTART_PART:
        return "RESTART_PART";
    case JANA_HM_ACT_STOP_PART:
        return "STOP_PART";
    case JANA_HM_ACT_SAFE_MODE:
        return "SAFE_MODE";
    default:
        return "UNKNOWN";
    }
}

static const char *hm_part_state_name(uint32_t st)
{
    switch (st) {
    case JANA_HM_STATE_HEALTHY:
        return "HEALTHY";
    case JANA_HM_STATE_RESTARTING:
        return "RESTARTING";
    case JANA_HM_STATE_STOPPED:
        return "STOPPED";
    case JANA_HM_STATE_ISOLATED:
        return "ISOLATED";
    default:
        return "UNKNOWN";
    }
}

static const char *hm_hb_state_name(uint32_t st)
{
    switch (st) {
    case JANA_HB_ONLINE:
        return "ONLINE";
    case JANA_HB_LOST:
        return "LOST";
    case JANA_HB_SAFE_DEGRADED:
        return "SAFE_DEGRADED";
    default:
        return "UNKNOWN";
    }
}

static const char *phase_func_name(uint32_t phase)
{
    switch (phase) {
    case 0U:
        return "jana_mc_sched_tick_core";
    case 1U:
        return "jana_space_switch_partition";
    case 2U:
        return "jana_spsc_enqueue";
    case 3U:
        return "jana_pwr_select_cstate";
    case 4U:
        return "jana_posix_clock_advance_tick";
    case 5U:
        return "jana_hm_hb_tick";
    case 6U:
        return "jana_pthread_select_next";
    default:
        return "jana_posix_mq_send";
    }
}

static const char *phase_file_name(uint32_t phase)
{
    switch (phase) {
    case 0U:
        return "kernel/mc_sched.c";
    case 1U:
        return "kernel/space_part.c";
    case 2U:
        return "kernel/spsc_ring.c";
    case 3U:
        return "kernel/power_mgr.c";
    case 4U:
        return "posix/posix_time.c";
    case 5U:
        return "kernel/hm.c";
    case 6U:
        return "posix/posix_pthread.c";
    default:
        return "posix/posix_ipc.c";
    }
}

static uint32_t phase_line_no(uint32_t phase)
{
    switch (phase) {
    case 0U:
        return 613U;
    case 1U:
        return 540U;
    case 2U:
        return 126U;
    case 3U:
        return 267U;
    case 4U:
        return 57U;
    case 5U:
        return 556U;
    case 6U:
        return 173U;
    default:
        return 740U;
    }
}

static uint64_t phase_outer_fn_addr(uint32_t phase)
{
    switch (phase) {
    case 0U:
        return fn_to_u64((jana_void_fn_t)jana_mc_sched_tick_core);
    case 1U:
        return fn_to_u64((jana_void_fn_t)jana_space_switch_partition);
    case 2U:
        return fn_to_u64((jana_void_fn_t)jana_spsc_enqueue);
    case 3U:
        return fn_to_u64((jana_void_fn_t)jana_pwr_select_cstate);
    case 4U:
        return fn_to_u64((jana_void_fn_t)jana_posix_clock_advance_tick);
    case 5U:
        return fn_to_u64((jana_void_fn_t)jana_hm_hb_tick);
    case 6U:
        return fn_to_u64((jana_void_fn_t)jana_pthread_select_next);
    default:
        return fn_to_u64((jana_void_fn_t)jana_posix_mq_send);
    }
}

static const char *phase_inner_func_name(uint32_t phase)
{
    switch (phase) {
    case 0U:
        return "jana_sched_tick";
    case 1U:
        return "jana_space_make_pte";
    case 2U:
        return "jana_spsc_count";
    case 3U:
        return "jana_pwr_exit_idle";
    case 4U:
        return "jana_posix_clock_gettime";
    case 5U:
        return "jana_hm_trace_read";
    case 6U:
        return "jana_pthread_mutex_lock";
    default:
        return "jana_ivshmem_send";
    }
}

static const char *phase_inner_file_name(uint32_t phase)
{
    switch (phase) {
    case 0U:
        return "kernel/tsp_sched.c";
    case 1U:
        return "kernel/space_part.c";
    case 2U:
        return "kernel/spsc_ring.c";
    case 3U:
        return "kernel/power_mgr.c";
    case 4U:
        return "posix/posix_time.c";
    case 5U:
        return "kernel/hm.c";
    case 6U:
        return "posix/posix_pthread.c";
    default:
        return "kernel/ivshmem_ipc.c";
    }
}

static uint32_t phase_inner_line_no(uint32_t phase)
{
    switch (phase) {
    case 0U:
        return 452U;
    case 1U:
        return 341U;
    case 2U:
        return 101U;
    case 3U:
        return 334U;
    case 4U:
        return 84U;
    case 5U:
        return 364U;
    case 6U:
        return 248U;
    default:
        return 272U;
    }
}

static uint64_t phase_inner_fn_addr(uint32_t phase)
{
    switch (phase) {
    case 0U:
        return fn_to_u64((jana_void_fn_t)jana_sched_tick);
    case 1U:
        return fn_to_u64((jana_void_fn_t)jana_space_make_pte);
    case 2U:
        return fn_to_u64((jana_void_fn_t)jana_spsc_count);
    case 3U:
        return fn_to_u64((jana_void_fn_t)jana_pwr_exit_idle);
    case 4U:
        return fn_to_u64((jana_void_fn_t)jana_posix_clock_gettime);
    case 5U:
        return fn_to_u64((jana_void_fn_t)jana_hm_trace_read);
    case 6U:
        return fn_to_u64((jana_void_fn_t)jana_pthread_mutex_lock);
    default:
        return fn_to_u64((jana_void_fn_t)jana_ivshmem_send);
    }
}

static void push_timeline(const char *ev_kind, const char *fn_name, const char *detail_str)
{
    jana_dbg_timeline_entry_t *e = &g_timeline[g_timeline_head];

    g_timeline_seq += 1ULL;
    e->seq = g_timeline_seq;
    e->tick = g_dbg_tick;
    e->core = g_dbg_active_core;
    e->partition = g_mc_sched.core_states[g_dbg_active_core].active_partition_id;
    e->phase = g_dbg_phase;
    e->depth = g_dbg_call_depth;
    e->event_kind = ev_kind;
    e->func = fn_name;
    (void)memset(e->detail, 0, sizeof(e->detail));
    if (detail_str != NULL) {
        size_t dlen = strlen(detail_str);
        if (dlen >= sizeof(e->detail)) {
            dlen = sizeof(e->detail) - 1U;
        }
        (void)memcpy(e->detail, detail_str, dlen);
        e->detail[dlen] = '\0';
    }
    g_timeline_head = (g_timeline_head + 1U) % JANA_DBG_TIMELINE_SLOTS;
    if (g_timeline_count < JANA_DBG_TIMELINE_SLOTS) {
        g_timeline_count += 1U;
    }
}

static uint64_t read_raw_u64(const void *ptr, size_t sz)
{
    uint64_t out = 0ULL;
    size_t copy_sz = (sz > sizeof(out)) ? sizeof(out) : sz;
    if (ptr != NULL) {
        (void)memcpy(&out, ptr, copy_sz);
    }
    return out;
}

static void sync_registers_for_phase(void)
{
    uint64_t cr3_val = g_space_state.active_cr3;
    g_dbg_regs.cr0 = 0x80050033ULL; /* PG | WP | NE | ET | MP | PE */
    g_dbg_regs.cr3 = cr3_val;
    g_dbg_regs.cr4 = 0x003006B0ULL; /* SMAP | SMEP | OSFXSR | OSXMMEXCPT | PAE */
    g_dbg_regs.rflags = 0x00000202ULL;
    g_dbg_regs.rsp = 0x0102FF00ULL - ((uint64_t)g_dbg_phase * 0x20ULL) - ((uint64_t)g_dbg_call_depth * 0x10ULL);
    g_dbg_regs.rbp = 0x0102FF80ULL;
    g_dbg_regs.rax = (uint64_t)g_dbg_last_status;
    g_dbg_regs.rdi = (uint64_t)g_dbg_active_core;
    g_dbg_regs.rsi = (uint64_t)g_mc_sched.core_states[g_dbg_active_core].active_partition_id;
    g_dbg_regs.rdx = g_dbg_tick;
    g_dbg_regs.rcx = (uint64_t)g_mc_sched.core_states[g_dbg_active_core].ticks_remaining_in_window;

    if (g_dbg_call_depth > 0U) {
        g_dbg_regs.rip = phase_inner_fn_addr(g_dbg_phase);
    } else {
        g_dbg_regs.rip = phase_outer_fn_addr(g_dbg_phase);
    }
}

static void init_hm_only(void)
{
    uint32_t p = 0U;
    uint32_t act = JANA_HM_ACT_IGNORE;

    g_hm_cfg.num_partitions = JANA_DBG_DEFAULT_PARTS;
    for (p = 0U; p < JANA_DBG_DEFAULT_PARTS; p++) {
        uint32_t f = 0U;
        for (f = 0U; f < JANA_HM_MAX_FAULT_CLASSES; f++) {
            g_hm_cfg.policies[p].actions[f] = JANA_HM_ACT_IGNORE;
        }
    }
    g_hm_cfg.policies[0].actions[JANA_HM_FAULT_DE] = JANA_HM_ACT_RESTART_PART;
    g_hm_cfg.policies[0].actions[JANA_HM_FAULT_UD] = JANA_HM_ACT_RESTART_PART;
    g_hm_cfg.policies[0].actions[JANA_HM_FAULT_DF] = JANA_HM_ACT_SAFE_MODE;
    g_hm_cfg.policies[0].actions[JANA_HM_FAULT_GP] = JANA_HM_ACT_STOP_PART;
    g_hm_cfg.policies[0].actions[JANA_HM_FAULT_PF] = JANA_HM_ACT_STOP_PART;
    g_hm_cfg.policies[1].actions[JANA_HM_FAULT_DE] = JANA_HM_ACT_RESTART_PART;
    g_hm_cfg.policies[1].actions[JANA_HM_FAULT_UD] = JANA_HM_ACT_STOP_PART;
    g_hm_cfg.policies[1].actions[JANA_HM_FAULT_DF] = JANA_HM_ACT_SAFE_MODE;
    g_hm_cfg.policies[1].actions[JANA_HM_FAULT_GP] = JANA_HM_ACT_STOP_PART;
    g_hm_cfg.policies[1].actions[JANA_HM_FAULT_PF] = JANA_HM_ACT_STOP_PART;
    g_hm_cfg.policies[1].actions[JANA_HM_FAULT_LINUX_HB_LOSS] = JANA_HM_ACT_SAFE_MODE;
    g_hm_cfg.policies[2].actions[JANA_HM_FAULT_UD] = JANA_HM_ACT_STOP_PART;
    g_hm_cfg.policies[2].actions[JANA_HM_FAULT_DF] = JANA_HM_ACT_SAFE_MODE;
    g_hm_cfg.policies[2].actions[JANA_HM_FAULT_GP] = JANA_HM_ACT_STOP_PART;
    g_hm_cfg.policies[2].actions[JANA_HM_FAULT_PF] = JANA_HM_ACT_STOP_PART;

    (void)jana_hm_init(&g_hm_state, &g_hm_cfg);
    (void)jana_hm_hb_init(&g_hm_hb, 3U, 2U);
    (void)jana_hm_hb_feed(&g_hm_hb, 1ULL);
    (void)jana_hm_report_fault(&g_hm_state, 0U, JANA_HM_FAULT_UD,
                               fn_to_u64((jana_void_fn_t)jana_mc_sched_tick_core),
                               0x0U, 1ULL, &act);
    (void)jana_hm_recover_partition(&g_hm_state, 0U);
}

static void init_threads_and_queues(void)
{
    static const char mq_cmd_name[JANA_POSIX_IPC_NAME_MAX] = "/cmd_q";
    static const char mq_telem_name[JANA_POSIX_IPC_NAME_MAX] = "/telem_q";
    static const char mq_fault_name[JANA_POSIX_IPC_NAME_MAX] = "/fault_q";
    static const char shm_iv_name[JANA_POSIX_IPC_NAME_MAX] = "/ivshmem_rt";
    static const char shm_tel_name[JANA_POSIX_IPC_NAME_MAX] = "/telem_shm";
    static const char init_cmd1[] = "MODE_OP";
    static const char init_cmd2[] = "SYNC_TSP";
    static const char init_tel1[] = "ALT_1024M";
    uint32_t id_tmp = 0U;
    uint32_t slot_tmp = 0U;
    uint32_t off_tmp = 0U;

    (void)jana_pthread_table_init(&g_pthread_tbl, 0U);
    (void)jana_pthread_create(&g_pthread_tbl, 28U, 100U, &id_tmp); /* tid 0: ControlLoop */
    (void)jana_pthread_create(&g_pthread_tbl, 16U, 101U, &id_tmp); /* tid 1: TelemetryTx */
    (void)jana_pthread_create(&g_pthread_tbl, 24U, 102U, &id_tmp); /* tid 2: WatchdogMon */
    (void)jana_pthread_create(&g_pthread_tbl, 30U, 103U, &id_tmp); /* tid 3: SensorAcq */
    (void)jana_pthread_mutex_init(&g_pthread_tbl, JANA_PTHREAD_PRIO_PROTECT, 30U, &id_tmp); /* mid 0 */
    (void)jana_pthread_mutex_init(&g_pthread_tbl, JANA_PTHREAD_PRIO_PROTECT, 26U, &id_tmp); /* mid 1 */
    (void)jana_sem_init(&g_pthread_tbl, 1U, &id_tmp); /* sid 0: frame sync */
    (void)jana_sem_init(&g_pthread_tbl, 0U, &id_tmp); /* sid 1: rx ready */
    (void)jana_pthread_select_next(&g_pthread_tbl, &g_selected_tid);

    (void)jana_ipc_table_init(&g_ipc_tbl);
    (void)jana_posix_shm_open(&g_ipc_tbl, shm_iv_name, JANA_O_RDWR | JANA_O_CREAT, 0x05000000ULL, &g_shm_iv_fd);
    (void)jana_posix_shm_mmap(&g_ipc_tbl, g_shm_iv_fd, 4096U, JANA_PROT_READ | JANA_PROT_WRITE, JANA_MAP_SHARED, 0U, &slot_tmp, &off_tmp);
    (void)jana_posix_shm_open(&g_ipc_tbl, shm_tel_name, JANA_O_RDONLY | JANA_O_CREAT, 0x05010000ULL, &g_shm_telem_fd);
    (void)jana_posix_shm_mmap(&g_ipc_tbl, g_shm_telem_fd, 2048U, JANA_PROT_READ, JANA_MAP_SHARED, 0U, &slot_tmp, &off_tmp);

    (void)jana_posix_mq_open(&g_ipc_tbl, mq_cmd_name, JANA_O_RDWR | JANA_O_CREAT | JANA_O_NONBLOCK, 8U, 16U, &g_mq_cmd_fd);
    (void)jana_posix_mq_open(&g_ipc_tbl, mq_telem_name, JANA_O_RDWR | JANA_O_CREAT | JANA_O_NONBLOCK, 8U, 16U, &g_mq_telem_fd);
    (void)jana_posix_mq_open(&g_ipc_tbl, mq_fault_name, JANA_O_RDWR | JANA_O_CREAT | JANA_O_NONBLOCK, 4U, 16U, &g_mq_fault_fd);

    (void)memset(g_mq_tx_buf, 0, sizeof(g_mq_tx_buf));
    (void)memcpy(g_mq_tx_buf, init_cmd1, sizeof(init_cmd1) - 1U);
    (void)jana_posix_mq_send(&g_ipc_tbl, g_mq_cmd_fd, g_mq_tx_buf, sizeof(init_cmd1) - 1U, 3U);

    (void)memset(g_mq_tx_buf, 0, sizeof(g_mq_tx_buf));
    (void)memcpy(g_mq_tx_buf, init_cmd2, sizeof(init_cmd2) - 1U);
    (void)jana_posix_mq_send(&g_ipc_tbl, g_mq_cmd_fd, g_mq_tx_buf, sizeof(init_cmd2) - 1U, 2U);

    (void)memset(g_mq_tx_buf, 0, sizeof(g_mq_tx_buf));
    (void)memcpy(g_mq_tx_buf, init_tel1, sizeof(init_tel1) - 1U);
    (void)jana_posix_mq_send(&g_ipc_tbl, g_mq_telem_fd, g_mq_tx_buf, sizeof(init_tel1) - 1U, 1U);

    (void)jana_ivshmem_wire_init(&g_ivshmem_wire);
    g_ivshmem_wire.linux_ready = 1U;
    g_ivshmem_wire.linux_heartbeat = 1ULL;
    (void)memset(&g_iv_msg_tmp, 0, sizeof(g_iv_msg_tmp));
    g_iv_msg_tmp.seq = 1ULL;
    g_iv_msg_tmp.msg_type = 1U;
    g_iv_msg_tmp.payload_bytes = 8U;
    g_iv_msg_tmp.words[0] = 0x52544F535F4F4B31ULL; /* "RTOS_OK1" */
    (void)jana_ivshmem_send(&g_ivshmem_wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &g_iv_msg_tmp);
    g_iv_msg_tmp.seq = 10ULL;
    g_iv_msg_tmp.msg_type = 2U;
    g_iv_msg_tmp.payload_bytes = 8U;
    g_iv_msg_tmp.words[0] = 0x4C4E585F50494E47ULL; /* "LNX_PING" */
    (void)jana_ivshmem_send(&g_ivshmem_wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS, &g_iv_msg_tmp);
}

static void init_rtos_state(void)
{
    uint32_t i = 0U;
    static const char init_msg[] = "JANA_RTOS_LIVE_IPC_BUF";

    (void)jana_mc_sched_init(&g_mc_sched, &g_default_mc_cfg);
    (void)jana_space_init(&g_space_state, &g_default_space_cfg);
    (void)jana_spsc_init(&g_spsc_ring, 0U, 1U);
    (void)jana_slot_table_init(&g_slot_table, JANA_MAX_PARTITIONS, JANA_MODE_OPERATIONAL);

    for (i = 0U; i < JANA_SLOT_RAM_WORDS; i++) {
        g_slot_table.backing[0].ram_words[i] = 0x4A414E4100000000ULL + (uint64_t)i;
        g_slot_table.backing[0].saved_regs[i] = 0x0000000001000000ULL + ((uint64_t)i * 8ULL);
    }

    init_hm_only();

    (void)memset(&g_pwr_cfg, 0, sizeof(g_pwr_cfg));
    g_pwr_cfg.num_cores = JANA_DBG_DEFAULT_CORES;
    g_pwr_cfg.max_allowed_cstate = JANA_PWR_C1E;
    g_pwr_cfg.guard_band_ns = 50000ULL;
    g_pwr_cfg.fixed_pstate_ratio = 24U;
    g_pwr_cfg.cat_active = true;
    g_pwr_cfg.fixed_pstate_locked = true;
    g_pwr_cfg.states[JANA_PWR_C0].state_id = JANA_PWR_C0;
    g_pwr_cfg.states[JANA_PWR_C0].supported = true;
    g_pwr_cfg.states[JANA_PWR_C0].preserves_cache = true;
    g_pwr_cfg.states[JANA_PWR_C0].allowed_in_operational = true;
    g_pwr_cfg.states[JANA_PWR_C1].state_id = JANA_PWR_C1;
    g_pwr_cfg.states[JANA_PWR_C1].entry_latency_ns = 1000ULL;
    g_pwr_cfg.states[JANA_PWR_C1].exit_latency_ns = 2000ULL;
    g_pwr_cfg.states[JANA_PWR_C1].supported = true;
    g_pwr_cfg.states[JANA_PWR_C1].preserves_cache = true;
    g_pwr_cfg.states[JANA_PWR_C1].allowed_in_operational = true;
    g_pwr_cfg.states[JANA_PWR_C1E].state_id = JANA_PWR_C1E;
    g_pwr_cfg.states[JANA_PWR_C1E].entry_latency_ns = 10000ULL;
    g_pwr_cfg.states[JANA_PWR_C1E].exit_latency_ns = 20000ULL;
    g_pwr_cfg.states[JANA_PWR_C1E].supported = true;
    g_pwr_cfg.states[JANA_PWR_C1E].preserves_cache = true;
    g_pwr_cfg.states[JANA_PWR_C1E].allowed_in_operational = true;
    g_pwr_cfg.states[JANA_PWR_C2].state_id = JANA_PWR_C2;
    g_pwr_cfg.states[JANA_PWR_C2].entry_latency_ns = 50000ULL;
    g_pwr_cfg.states[JANA_PWR_C2].exit_latency_ns = 100000ULL;
    g_pwr_cfg.states[JANA_PWR_C2].supported = true;
    g_pwr_cfg.states[JANA_PWR_C2].preserves_cache = false;
    g_pwr_cfg.states[JANA_PWR_C2].allowed_in_operational = false;
    (void)jana_pwr_init(&g_pwr_state, &g_pwr_cfg, JANA_MODE_OPERATIONAL);

    (void)jana_posix_clock_init(&g_posix_clock, JANA_DBG_DEFAULT_TICK_NS);
    (void)jana_posix_clock_gettime(&g_posix_clock, JANA_CLOCK_MONOTONIC, &g_clock_ts);

    init_threads_and_queues();

    for (i = 0U; i < JANA_DBG_TELEM_LEN; i++) {
        g_telemetry_samples[i] = 100 + ((int32_t)i * 15);
    }
    for (i = 0U; i < JANA_DBG_LAT_LEN; i++) {
        g_latency_ns_hist[i] = 1200ULL + ((uint64_t)i * 250ULL);
    }
    (void)memset(g_ipc_payload_buf, 0, sizeof(g_ipc_payload_buf));
    (void)memcpy(g_ipc_payload_buf, init_msg, sizeof(init_msg) - 1U);

    g_dbg_tick = 0ULL;
    g_dbg_phase = 0U;
    g_dbg_call_depth = 0U;
    g_dbg_active_core = 0U;
    g_dbg_last_status = JANA_OK;
    g_dbg_stopped = false;
    g_dbg_last_hit_bp = -1;
    g_dbg_last_hit_wp = -1;
    g_timeline_seq = 0ULL;
    g_timeline_head = 0U;
    g_timeline_count = 0U;
    for (i = 0U; i < JANA_DBG_MAX_WPS; i++) {
        if (g_watchpoints[i].active) {
            g_watchpoints[i].last_raw = read_raw_u64(g_watchpoints[i].ptr, g_watchpoints[i].size_bytes);
        }
    }
    sync_registers_for_phase();
    push_timeline("INIT", "jana_mc_sched_tick_core", "RTOS state initialized");
}

static int32_t check_phase_breakpoint(uint32_t phase, bool *out_hit_inner)
{
    const char *fn = phase_func_name(phase);
    const char *fl = phase_file_name(phase);
    uint32_t ln = phase_line_no(phase);
    const char *ifn = phase_inner_func_name(phase);
    const char *ifl = phase_inner_file_name(phase);
    uint32_t iln = phase_inner_line_no(phase);
    char fl_ln[JANA_DBG_LOC_MAX];
    char ifl_ln[JANA_DBG_LOC_MAX];
    uint32_t i = 0U;

    if (out_hit_inner != NULL) {
        *out_hit_inner = false;
    }
    (void)snprintf(fl_ln, sizeof(fl_ln), "%s:%u", fl, ln);
    (void)snprintf(ifl_ln, sizeof(ifl_ln), "%s:%u", ifl, iln);
    for (i = 0U; i < JANA_DBG_MAX_BPS; i++) {
        if (g_breakpoints[i].active && g_breakpoints[i].enabled) {
            if ((strcmp(g_breakpoints[i].location, fn) == 0) ||
                (strcmp(g_breakpoints[i].location, fl_ln) == 0)) {
                g_breakpoints[i].hit_count += 1U;
                return (int32_t)g_breakpoints[i].id;
            }
            if ((strcmp(g_breakpoints[i].location, ifn) == 0) ||
                (strcmp(g_breakpoints[i].location, ifl_ln) == 0)) {
                g_breakpoints[i].hit_count += 1U;
                if (out_hit_inner != NULL) {
                    *out_hit_inner = true;
                }
                return (int32_t)g_breakpoints[i].id;
            }
        }
    }
    return -1;
}

static void format_scalar_value(const void *ptr, jana_val_kind_t kind, char *dec_buf, size_t dec_cap, char *hex_buf, size_t hex_cap);

static int32_t check_watchpoints(void)
{
    uint32_t i = 0U;
    int32_t hit = -1;
    static char wp_hex_tmp[32];

    for (i = 0U; i < JANA_DBG_MAX_WPS; i++) {
        if (g_watchpoints[i].active && g_watchpoints[i].enabled && (g_watchpoints[i].ptr != NULL)) {
            uint64_t cur = read_raw_u64(g_watchpoints[i].ptr, g_watchpoints[i].size_bytes);
            if (cur != g_watchpoints[i].last_raw) {
                uint64_t prev = g_watchpoints[i].last_raw;
                format_scalar_value(&prev, g_watchpoints[i].kind,
                                    g_watchpoints[i].old_val, sizeof(g_watchpoints[i].old_val),
                                    wp_hex_tmp, sizeof(wp_hex_tmp));
                format_scalar_value(g_watchpoints[i].ptr, g_watchpoints[i].kind,
                                    g_watchpoints[i].new_val, sizeof(g_watchpoints[i].new_val),
                                    wp_hex_tmp, sizeof(wp_hex_tmp));
                g_watchpoints[i].last_raw = cur;
                g_watchpoints[i].hit_count += 1U;
                if (hit < 0) {
                    hit = (int32_t)g_watchpoints[i].id;
                    (void)snprintf(g_tl_detail, sizeof(g_tl_detail), "%s: %s -> %s",
                                   g_watchpoints[i].expr, g_watchpoints[i].old_val, g_watchpoints[i].new_val);
                    push_timeline("WATCHPOINT", phase_func_name(g_dbg_phase), g_tl_detail);
                }
            }
        }
    }
    return hit;
}

static void execute_one_phase(void)
{
    uint32_t next_part = 0U;
    bool switched = false;
    uint64_t next_cr3 = 0ULL;
    bool scrub = false;
    uint32_t sel_cstate = JANA_PWR_C0;
    uint32_t hb_state = JANA_HB_ONLINE;
    jana_ipc_msg_t msg;

    g_dbg_stopped = false;
    g_dbg_call_depth = 0U;
    switch (g_dbg_phase) {
    case 0U:
        g_dbg_last_status = (uint32_t)jana_mc_sched_tick_core(&g_mc_sched, 0U, &next_part, &switched);
        (void)jana_mc_sched_tick_core(&g_mc_sched, 1U, &next_part, &switched);
        g_dbg_tick += 1ULL;
        (void)snprintf(g_tl_detail, sizeof(g_tl_detail), "tick=%" PRIu64 " part=%u",
                       g_dbg_tick, g_mc_sched.core_states[0].active_partition_id);
        push_timeline(switched ? "CTX_SWITCH" : "TSP_TICK", "jana_mc_sched_tick_core", g_tl_detail);
        break;
    case 1U:
        next_part = g_mc_sched.core_states[g_dbg_active_core].active_partition_id;
        g_dbg_last_status = (uint32_t)jana_space_switch_partition(&g_space_state, next_part, &next_cr3, &scrub);
        (void)snprintf(g_tl_detail, sizeof(g_tl_detail), "cr3=0x%" PRIx64 " scrub=%u", next_cr3, scrub ? 1U : 0U);
        push_timeline("SPACE_PML4", "jana_space_switch_partition", g_tl_detail);
        break;
    case 2U: {
        uint32_t idx = (uint32_t)(g_dbg_tick % JANA_DBG_TELEM_LEN);
        uint32_t lat_idx = (uint32_t)(g_dbg_tick % JANA_DBG_LAT_LEN);
        msg.src_core = 0U;
        msg.dst_core = 1U;
        msg.src_partition = 0U;
        msg.dst_partition = 1U;
        msg.tag = (uint32_t)g_dbg_tick;
        msg.payload = (uint32_t)(1000U + (uint32_t)(g_dbg_tick * 17ULL));
        if (jana_spsc_enqueue(&g_spsc_ring, &msg) == JANA_ERR_OVERFLOW) {
            jana_ipc_msg_t drained;
            (void)jana_spsc_dequeue(&g_spsc_ring, &drained);
            g_dbg_last_status = (uint32_t)jana_spsc_enqueue(&g_spsc_ring, &msg);
        } else {
            g_dbg_last_status = JANA_OK;
        }
        g_telemetry_samples[idx] = (int32_t)(100 + (int32_t)((g_dbg_tick * 23ULL) % 250ULL));
        g_latency_ns_hist[lat_idx] = 1100ULL + ((g_dbg_tick * 137ULL) % 900ULL);
        (void)snprintf(g_tl_detail, sizeof(g_tl_detail), "spsc tag=%u payload=%u", msg.tag, msg.payload);
        push_timeline("SPSC_IPC", "jana_spsc_enqueue", g_tl_detail);
        break;
    }
    case 3U:
        g_dbg_last_status = (uint32_t)jana_pwr_select_cstate(&g_pwr_state, 0U, 100000ULL, &sel_cstate);
        (void)jana_pwr_select_cstate(&g_pwr_state, 1U, 100000ULL, &sel_cstate);
        (void)snprintf(g_tl_detail, sizeof(g_tl_detail), "cstate=%u", sel_cstate);
        push_timeline("PWR_CSTATE", "jana_pwr_select_cstate", g_tl_detail);
        break;
    case 4U:
        (void)jana_posix_clock_advance_tick(&g_posix_clock);
        g_dbg_last_status = (uint32_t)jana_posix_clock_gettime(&g_posix_clock, JANA_CLOCK_MONOTONIC, &g_clock_ts);
        (void)snprintf(g_tl_detail, sizeof(g_tl_detail), "mono=%lld.%09llds",
                       (long long)g_clock_ts.tv_sec, (long long)g_clock_ts.tv_nsec);
        push_timeline("POSIX_CLK", "jana_posix_clock_advance_tick", g_tl_detail);
        break;
    case 5U:
        if ((g_dbg_tick % 2ULL) == 0ULL) {
            (void)jana_hm_hb_feed(&g_hm_hb, g_hm_hb.last_seq + 1ULL);
        }
        g_dbg_last_status = (uint32_t)jana_hm_hb_tick(&g_hm_hb, &g_hm_state, 1U, g_dbg_tick, &hb_state);
        (void)snprintf(g_tl_detail, sizeof(g_tl_detail), "hb=%s seq=%" PRIu64,
                       hm_hb_state_name(g_hm_hb.state), g_hm_hb.last_seq);
        push_timeline("HM_HB", "jana_hm_hb_tick", g_tl_detail);
        break;
    case 6U:
        if (!g_pthread_tbl.mutexes[0].locked) {
            (void)jana_pthread_mutex_lock(&g_pthread_tbl, 1U, 0U);
            (void)jana_sem_post(&g_pthread_tbl, 1U);
        } else {
            (void)jana_pthread_mutex_unlock(&g_pthread_tbl, 1U, 0U);
            (void)jana_sem_trywait(&g_pthread_tbl, 1U);
        }
        g_dbg_last_status = (uint32_t)jana_pthread_select_next(&g_pthread_tbl, &g_selected_tid);
        (void)snprintf(g_tl_detail, sizeof(g_tl_detail), "next_tid=%u mtx0=%s",
                       g_selected_tid, g_pthread_tbl.mutexes[0].locked ? "LOCKED" : "FREE");
        push_timeline("PTHREAD_SYNC", "jana_pthread_select_next", g_tl_detail);
        break;
    default: {
        size_t rx_len = 0U;
        uint32_t rx_prio = 0U;
        int32_t mq_st = 0;
        (void)snprintf((char *)g_mq_tx_buf, sizeof(g_mq_tx_buf), "TEL_%" PRIu64, g_dbg_tick);
        mq_st = jana_posix_mq_send(&g_ipc_tbl, g_mq_telem_fd, g_mq_tx_buf, strlen((const char *)g_mq_tx_buf), 2U);
        if (mq_st == -JANA_EAGAIN) {
            (void)jana_posix_mq_receive(&g_ipc_tbl, g_mq_telem_fd, g_mq_rx_buf, sizeof(g_mq_rx_buf), &rx_len, &rx_prio);
            mq_st = jana_posix_mq_send(&g_ipc_tbl, g_mq_telem_fd, g_mq_tx_buf, strlen((const char *)g_mq_tx_buf), 2U);
        }
        (void)jana_ivshmem_pulse_heartbeat(&g_ivshmem_wire);
        (void)memset(&g_iv_msg_tmp, 0, sizeof(g_iv_msg_tmp));
        g_iv_msg_tmp.seq = g_dbg_tick + 1ULL;
        g_iv_msg_tmp.msg_type = 1U;
        g_iv_msg_tmp.payload_bytes = 8U;
        g_iv_msg_tmp.words[0] = 0x54454C454D3030ULL + g_dbg_tick;
        if (jana_ivshmem_send(&g_ivshmem_wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &g_iv_msg_tmp) == JANA_ERR_OVERFLOW) {
            jana_ivshmem_msg_t dummy;
            (void)jana_ivshmem_recv(&g_ivshmem_wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &dummy);
            (void)jana_ivshmem_send(&g_ivshmem_wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &g_iv_msg_tmp);
        }
        g_dbg_last_status = (mq_st == JANA_POSIX_OK) ? JANA_OK : JANA_ERR_INVALID_ARG;
        (void)snprintf(g_tl_detail, sizeof(g_tl_detail), "mq_telem=%s iv_hb=%" PRIu64,
                       (const char *)g_mq_tx_buf, g_ivshmem_wire.rtos_heartbeat);
        push_timeline("MQ_IVSHMEM", "jana_posix_mq_send", g_tl_detail);
        break;
    }
    }

    {
        bool hit_inner = false;
        g_dbg_phase = (g_dbg_phase + 1U) % JANA_DBG_PHASE_COUNT;
        g_dbg_last_hit_bp = check_phase_breakpoint(g_dbg_phase, &hit_inner);
        if (g_dbg_last_hit_bp > 0) {
            if (hit_inner) {
                g_dbg_call_depth = 1U;
            }
            push_timeline("BREAKPOINT",
                          hit_inner ? phase_inner_func_name(g_dbg_phase) : phase_func_name(g_dbg_phase),
                          "breakpoint hit");
        }
    }
    g_dbg_last_hit_wp = check_watchpoints();
    sync_registers_for_phase();
}

static size_t get_scalar_descriptors(const jana_dbg_scalar_desc_t **out_list)
{
    static const jana_dbg_scalar_desc_t scalars[] = {
        { "g_dbg_tick", "uint64_t", "debugger", &g_dbg_tick, sizeof(g_dbg_tick), JANA_VAL_U64, true },
        { "g_dbg_active_core", "uint32_t", "debugger", &g_dbg_active_core, sizeof(g_dbg_active_core), JANA_VAL_U32, true },
        { "g_dbg_phase", "uint32_t", "debugger", &g_dbg_phase, sizeof(g_dbg_phase), JANA_VAL_U32, false },
        { "g_dbg_last_status", "uint32_t", "debugger", &g_dbg_last_status, sizeof(g_dbg_last_status), JANA_VAL_U32, false },
        { "g_mc_sched.num_cores", "uint32_t", "mc_sched", &g_mc_sched.num_cores, sizeof(g_mc_sched.num_cores), JANA_VAL_U32, false },
        { "g_mc_sched.major_frame_ticks", "uint32_t", "mc_sched", &g_mc_sched.major_frame_ticks, sizeof(g_mc_sched.major_frame_ticks), JANA_VAL_U32, false },
        { "g_mc_sched.core_states[0].active_partition_id", "uint32_t", "mc_sched", &g_mc_sched.core_states[0].active_partition_id, sizeof(g_mc_sched.core_states[0].active_partition_id), JANA_VAL_U32, true },
        { "g_mc_sched.core_states[0].ticks_remaining_in_window", "uint32_t", "mc_sched", &g_mc_sched.core_states[0].ticks_remaining_in_window, sizeof(g_mc_sched.core_states[0].ticks_remaining_in_window), JANA_VAL_U32, true },
        { "g_mc_sched.core_states[0].major_frame_elapsed_ticks", "uint32_t", "mc_sched", &g_mc_sched.core_states[0].major_frame_elapsed_ticks, sizeof(g_mc_sched.core_states[0].major_frame_elapsed_ticks), JANA_VAL_U32, true },
        { "g_mc_sched.core_states[0].major_frame_count", "uint64_t", "mc_sched", &g_mc_sched.core_states[0].major_frame_count, sizeof(g_mc_sched.core_states[0].major_frame_count), JANA_VAL_U64, true },
        { "g_mc_sched.core_states[1].active_partition_id", "uint32_t", "mc_sched", &g_mc_sched.core_states[1].active_partition_id, sizeof(g_mc_sched.core_states[1].active_partition_id), JANA_VAL_U32, true },
        { "g_mc_sched.core_states[1].ticks_remaining_in_window", "uint32_t", "mc_sched", &g_mc_sched.core_states[1].ticks_remaining_in_window, sizeof(g_mc_sched.core_states[1].ticks_remaining_in_window), JANA_VAL_U32, true },
        { "g_mc_sched.core_states[1].major_frame_elapsed_ticks", "uint32_t", "mc_sched", &g_mc_sched.core_states[1].major_frame_elapsed_ticks, sizeof(g_mc_sched.core_states[1].major_frame_elapsed_ticks), JANA_VAL_U32, true },
        { "g_mc_sched.core_states[1].major_frame_count", "uint64_t", "mc_sched", &g_mc_sched.core_states[1].major_frame_count, sizeof(g_mc_sched.core_states[1].major_frame_count), JANA_VAL_U64, true },
        { "g_space_state.active_partition_id", "uint32_t", "space_part", &g_space_state.active_partition_id, sizeof(g_space_state.active_partition_id), JANA_VAL_U32, true },
        { "g_space_state.active_cr3", "uint64_t", "space_part", &g_space_state.active_cr3, sizeof(g_space_state.active_cr3), JANA_VAL_U64, true },
        { "g_space_state.context_switch_count", "uint32_t", "space_part", &g_space_state.context_switch_count, sizeof(g_space_state.context_switch_count), JANA_VAL_U32, true },
        { "g_spsc_ring.head", "uint32_t", "spsc_ring", &g_spsc_ring.head, sizeof(g_spsc_ring.head), JANA_VAL_U32, true },
        { "g_spsc_ring.tail", "uint32_t", "spsc_ring", &g_spsc_ring.tail, sizeof(g_spsc_ring.tail), JANA_VAL_U32, true },
        { "g_hm_state.safe_mode", "bool", "hm", &g_hm_state.safe_mode, sizeof(g_hm_state.safe_mode), JANA_VAL_BOOL, true },
        { "g_hm_state.trace.count", "uint32_t", "hm", &g_hm_state.trace.count, sizeof(g_hm_state.trace.count), JANA_VAL_U32, false },
        { "g_hm_state.trace.total_events", "uint32_t", "hm", &g_hm_state.trace.total_events, sizeof(g_hm_state.trace.total_events), JANA_VAL_U32, false },
        { "g_hm_hb.state", "uint32_t", "hm", &g_hm_hb.state, sizeof(g_hm_hb.state), JANA_VAL_U32, true },
        { "g_hm_hb.missed_ticks", "uint32_t", "hm", &g_hm_hb.missed_ticks, sizeof(g_hm_hb.missed_ticks), JANA_VAL_U32, true },
        { "g_pwr_state.op_mode", "uint32_t", "power_mgr", &g_pwr_state.op_mode, sizeof(g_pwr_state.op_mode), JANA_VAL_U32, true },
        { "g_pwr_state.config.guard_band_ns", "uint64_t", "power_mgr", &g_pwr_state.config.guard_band_ns, sizeof(g_pwr_state.config.guard_band_ns), JANA_VAL_U64, true },
        { "g_pwr_state.cores[0].current_cstate", "uint32_t", "power_mgr", &g_pwr_state.cores[0].current_cstate, sizeof(g_pwr_state.cores[0].current_cstate), JANA_VAL_U32, true },
        { "g_clock_ts.tv_sec", "int64_t", "posix_time", &g_clock_ts.tv_sec, sizeof(g_clock_ts.tv_sec), JANA_VAL_I64, true },
        { "g_clock_ts.tv_nsec", "int64_t", "posix_time", &g_clock_ts.tv_nsec, sizeof(g_clock_ts.tv_nsec), JANA_VAL_I64, true },
        { "g_slot_table.op_mode", "uint32_t", "slot_loader", &g_slot_table.op_mode, sizeof(g_slot_table.op_mode), JANA_VAL_U32, true },
        { "g_selected_tid", "uint32_t", "pthread", &g_selected_tid, sizeof(g_selected_tid), JANA_VAL_U32, false },
        { "g_pthread_tbl.thread_count", "uint32_t", "pthread", &g_pthread_tbl.thread_count, sizeof(g_pthread_tbl.thread_count), JANA_VAL_U32, false },
        { "g_pthread_tbl.threads[1].effective_priority", "uint32_t", "pthread", &g_pthread_tbl.threads[1].effective_priority, sizeof(g_pthread_tbl.threads[1].effective_priority), JANA_VAL_U32, false },
        { "g_pthread_tbl.mutexes[0].locked", "bool", "pthread", &g_pthread_tbl.mutexes[0].locked, sizeof(g_pthread_tbl.mutexes[0].locked), JANA_VAL_BOOL, false },
        { "g_pthread_tbl.sems[0].value", "uint32_t", "pthread", &g_pthread_tbl.sems[0].value, sizeof(g_pthread_tbl.sems[0].value), JANA_VAL_U32, false },
        { "g_ipc_tbl.mq[1].head", "uint32_t", "posix_ipc", &g_ipc_tbl.mq[1].head, sizeof(g_ipc_tbl.mq[1].head), JANA_VAL_U32, false },
        { "g_ipc_tbl.mq[1].tail", "uint32_t", "posix_ipc", &g_ipc_tbl.mq[1].tail, sizeof(g_ipc_tbl.mq[1].tail), JANA_VAL_U32, false },
        { "g_ivshmem_wire.rtos_heartbeat", "uint64_t", "ivshmem", &g_ivshmem_wire.rtos_heartbeat, sizeof(g_ivshmem_wire.rtos_heartbeat), JANA_VAL_U64, false },
        { "g_ivshmem_wire.linux_heartbeat", "uint64_t", "ivshmem", &g_ivshmem_wire.linux_heartbeat, sizeof(g_ivshmem_wire.linux_heartbeat), JANA_VAL_U64, true }
    };
    *out_list = scalars;
    return sizeof(scalars) / sizeof(scalars[0]);
}

static size_t get_mem_regions(const jana_dbg_mem_region_t **out_list)
{
    static const jana_dbg_mem_region_t regions[] = {
        { "g_mc_sched", &g_mc_sched, sizeof(g_mc_sched) },
        { "g_space_state", &g_space_state, sizeof(g_space_state) },
        { "g_spsc_ring", &g_spsc_ring, sizeof(g_spsc_ring) },
        { "g_slot_table", &g_slot_table, sizeof(g_slot_table) },
        { "g_hm_state", &g_hm_state, sizeof(g_hm_state) },
        { "g_hm_hb", &g_hm_hb, sizeof(g_hm_hb) },
        { "g_pwr_state", &g_pwr_state, sizeof(g_pwr_state) },
        { "g_posix_clock", &g_posix_clock, sizeof(g_posix_clock) },
        { "g_clock_ts", &g_clock_ts, sizeof(g_clock_ts) },
        { "g_pthread_tbl", &g_pthread_tbl, sizeof(g_pthread_tbl) },
        { "g_ipc_tbl", &g_ipc_tbl, sizeof(g_ipc_tbl) },
        { "g_ivshmem_wire", &g_ivshmem_wire, sizeof(g_ivshmem_wire) },
        { "g_telemetry_samples", g_telemetry_samples, sizeof(g_telemetry_samples) },
        { "g_latency_ns_hist", g_latency_ns_hist, sizeof(g_latency_ns_hist) },
        { "g_ipc_payload_buf", g_ipc_payload_buf, sizeof(g_ipc_payload_buf) },
        { "g_dbg_tick", &g_dbg_tick, sizeof(g_dbg_tick) },
        { "g_dbg_active_core", &g_dbg_active_core, sizeof(g_dbg_active_core) },
        { "g_dbg_phase", &g_dbg_phase, sizeof(g_dbg_phase) },
        { "g_dbg_last_status", &g_dbg_last_status, sizeof(g_dbg_last_status) },
        { "g_dbg_regs", &g_dbg_regs, sizeof(g_dbg_regs) }
    };
    *out_list = regions;
    return sizeof(regions) / sizeof(regions[0]);
}

static void format_scalar_value(const void *ptr, jana_val_kind_t kind, char *dec_buf, size_t dec_cap, char *hex_buf, size_t hex_cap)
{
    switch (kind) {
    case JANA_VAL_U8: {
        uint8_t v = 0U;
        (void)memcpy(&v, ptr, sizeof(v));
        (void)snprintf(dec_buf, dec_cap, "%u", (unsigned int)v);
        (void)snprintf(hex_buf, hex_cap, "0x%02x", (unsigned int)v);
        break;
    }
    case JANA_VAL_U16: {
        uint16_t v = 0U;
        (void)memcpy(&v, ptr, sizeof(v));
        (void)snprintf(dec_buf, dec_cap, "%u", (unsigned int)v);
        (void)snprintf(hex_buf, hex_cap, "0x%04x", (unsigned int)v);
        break;
    }
    case JANA_VAL_U32: {
        uint32_t v = 0U;
        (void)memcpy(&v, ptr, sizeof(v));
        (void)snprintf(dec_buf, dec_cap, "%u", v);
        (void)snprintf(hex_buf, hex_cap, "0x%08x", v);
        break;
    }
    case JANA_VAL_U64: {
        uint64_t v = 0ULL;
        (void)memcpy(&v, ptr, sizeof(v));
        (void)snprintf(dec_buf, dec_cap, "%" PRIu64, v);
        (void)snprintf(hex_buf, hex_cap, "0x%016" PRIx64, v);
        break;
    }
    case JANA_VAL_I32: {
        int32_t v = 0;
        uint32_t u = 0U;
        (void)memcpy(&v, ptr, sizeof(v));
        (void)memcpy(&u, ptr, sizeof(u));
        (void)snprintf(dec_buf, dec_cap, "%d", v);
        (void)snprintf(hex_buf, hex_cap, "0x%08x", u);
        break;
    }
    case JANA_VAL_I64: {
        int64_t v = 0LL;
        uint64_t u = 0ULL;
        (void)memcpy(&v, ptr, sizeof(v));
        (void)memcpy(&u, ptr, sizeof(u));
        (void)snprintf(dec_buf, dec_cap, "%" PRId64, v);
        (void)snprintf(hex_buf, hex_cap, "0x%016" PRIx64, u);
        break;
    }
    case JANA_VAL_BOOL: {
        bool v = false;
        (void)memcpy(&v, ptr, sizeof(v));
        (void)snprintf(dec_buf, dec_cap, "%s", v ? "true" : "false");
        (void)snprintf(hex_buf, hex_cap, "0x%02x", v ? 1U : 0U);
        break;
    }
    }
}

static bool parse_and_write_scalar(void *ptr, jana_val_kind_t kind, const char *val_str, char *err_buf, size_t err_cap)
{
    char *endp = NULL;

    if ((ptr == NULL) || (val_str == NULL) || (val_str[0] == '\0')) {
        (void)snprintf(err_buf, err_cap, "Empty value");
        return false;
    }

    switch (kind) {
    case JANA_VAL_U8:
    case JANA_VAL_U16:
    case JANA_VAL_U32:
    case JANA_VAL_U64: {
        unsigned long long parsed = 0ULL;
        if (val_str[0] == '-') {
            (void)snprintf(err_buf, err_cap, "Negative value rejected for unsigned type");
            return false;
        }
        errno = 0;
        parsed = strtoull(val_str, &endp, 0);
        if ((errno != 0) || (endp == val_str) || (*endp != '\0')) {
            (void)snprintf(err_buf, err_cap, "Invalid unsigned integer syntax");
            return false;
        }
        if ((kind == JANA_VAL_U8) && (parsed > (unsigned long long)UINT8_MAX)) {
            (void)snprintf(err_buf, err_cap, "Value exceeds uint8_t range (0..255)");
            return false;
        }
        if ((kind == JANA_VAL_U16) && (parsed > (unsigned long long)UINT16_MAX)) {
            (void)snprintf(err_buf, err_cap, "Value exceeds uint16_t range (0..65535)");
            return false;
        }
        if ((kind == JANA_VAL_U32) && (parsed > (unsigned long long)UINT32_MAX)) {
            (void)snprintf(err_buf, err_cap, "Value exceeds uint32_t range (0..4294967295)");
            return false;
        }
        if (kind == JANA_VAL_U8) {
            uint8_t v = (uint8_t)parsed;
            (void)memcpy(ptr, &v, sizeof(v));
        } else if (kind == JANA_VAL_U16) {
            uint16_t v = (uint16_t)parsed;
            (void)memcpy(ptr, &v, sizeof(v));
        } else if (kind == JANA_VAL_U32) {
            uint32_t v = (uint32_t)parsed;
            (void)memcpy(ptr, &v, sizeof(v));
        } else {
            uint64_t v = (uint64_t)parsed;
            (void)memcpy(ptr, &v, sizeof(v));
        }
        return true;
    }
    case JANA_VAL_I32:
    case JANA_VAL_I64: {
        long long parsed = 0LL;
        errno = 0;
        parsed = strtoll(val_str, &endp, 0);
        if ((errno != 0) || (endp == val_str) || (*endp != '\0')) {
            (void)snprintf(err_buf, err_cap, "Invalid signed integer syntax");
            return false;
        }
        if ((kind == JANA_VAL_I32) && ((parsed < (long long)INT32_MIN) || (parsed > (long long)INT32_MAX))) {
            (void)snprintf(err_buf, err_cap, "Value exceeds int32_t range");
            return false;
        }
        if (kind == JANA_VAL_I32) {
            int32_t v = (int32_t)parsed;
            (void)memcpy(ptr, &v, sizeof(v));
        } else {
            int64_t v = (int64_t)parsed;
            (void)memcpy(ptr, &v, sizeof(v));
        }
        return true;
    }
    case JANA_VAL_BOOL: {
        bool v = false;
        if ((strcmp(val_str, "true") == 0) || (strcmp(val_str, "1") == 0)) {
            v = true;
        } else if ((strcmp(val_str, "false") == 0) || (strcmp(val_str, "0") == 0)) {
            v = false;
        } else {
            (void)snprintf(err_buf, err_cap, "Boolean must be true/false or 1/0");
            return false;
        }
        (void)memcpy(ptr, &v, sizeof(v));
        return true;
    }
    }
    return false;
}

static bool resolve_target_expr(const char *expr,
                                void **out_ptr,
                                size_t *out_size,
                                jana_val_kind_t *out_kind,
                                const char **out_ctype,
                                bool *out_mutable,
                                char *err_buf,
                                size_t err_cap)
{
    const jana_dbg_scalar_desc_t *scalars = NULL;
    size_t n_scalars = get_scalar_descriptors(&scalars);
    size_t i = 0U;
    uint32_t idx = 0U;
    char tail[64];

    for (i = 0U; i < n_scalars; i++) {
        if (strcmp(expr, scalars[i].name) == 0) {
            *out_ptr = scalars[i].ptr;
            *out_size = scalars[i].size_bytes;
            *out_kind = scalars[i].kind;
            *out_ctype = scalars[i].c_type;
            *out_mutable = scalars[i].is_mutable;
            return true;
        }
    }

    (void)memset(tail, 0, sizeof(tail));
    if (sscanf(expr, "g_telemetry_samples[%u%63s", &idx, tail) == 2 && (strcmp(tail, "]") == 0)) {
        if (idx >= JANA_DBG_TELEM_LEN) {
            (void)snprintf(err_buf, err_cap, "Index %u out of bounds (0..%u)", idx, JANA_DBG_TELEM_LEN - 1U);
            return false;
        }
        *out_ptr = &g_telemetry_samples[idx];
        *out_size = sizeof(g_telemetry_samples[idx]);
        *out_kind = JANA_VAL_I32;
        *out_ctype = "int32_t";
        *out_mutable = true;
        return true;
    }

    if (sscanf(expr, "g_latency_ns_hist[%u%63s", &idx, tail) == 2 && (strcmp(tail, "]") == 0)) {
        if (idx >= JANA_DBG_LAT_LEN) {
            (void)snprintf(err_buf, err_cap, "Index %u out of bounds (0..%u)", idx, JANA_DBG_LAT_LEN - 1U);
            return false;
        }
        *out_ptr = &g_latency_ns_hist[idx];
        *out_size = sizeof(g_latency_ns_hist[idx]);
        *out_kind = JANA_VAL_U64;
        *out_ctype = "uint64_t";
        *out_mutable = true;
        return true;
    }

    if (sscanf(expr, "g_ipc_payload_buf[%u%63s", &idx, tail) == 2 && (strcmp(tail, "]") == 0)) {
        if (idx >= JANA_DBG_IPC_BUF_LEN) {
            (void)snprintf(err_buf, err_cap, "Index %u out of bounds (0..%u)", idx, JANA_DBG_IPC_BUF_LEN - 1U);
            return false;
        }
        *out_ptr = &g_ipc_payload_buf[idx];
        *out_size = sizeof(g_ipc_payload_buf[idx]);
        *out_kind = JANA_VAL_U8;
        *out_ctype = "uint8_t";
        *out_mutable = true;
        return true;
    }

    if (sscanf(expr, "g_mc_sched.partition_owner_core[%u%63s", &idx, tail) == 2 && (strcmp(tail, "]") == 0)) {
        if (idx >= JANA_MAX_PARTITIONS) {
            (void)snprintf(err_buf, err_cap, "Index %u out of bounds (0..%u)", idx, JANA_MAX_PARTITIONS - 1U);
            return false;
        }
        *out_ptr = &g_mc_sched.partition_owner_core[idx];
        *out_size = sizeof(g_mc_sched.partition_owner_core[idx]);
        *out_kind = JANA_VAL_U32;
        *out_ctype = "uint32_t";
        *out_mutable = true;
        return true;
    }

    if (sscanf(expr, "g_mc_sched.core_states[0].window_start_ticks[%u%63s", &idx, tail) == 2 && (strcmp(tail, "]") == 0)) {
        if (idx >= JANA_MAX_WINDOWS) {
            (void)snprintf(err_buf, err_cap, "Index %u out of bounds (0..%u)", idx, JANA_MAX_WINDOWS - 1U);
            return false;
        }
        *out_ptr = &g_mc_sched.core_states[0].window_start_ticks[idx];
        *out_size = sizeof(g_mc_sched.core_states[0].window_start_ticks[idx]);
        *out_kind = JANA_VAL_U32;
        *out_ctype = "uint32_t";
        *out_mutable = true;
        return true;
    }

    if (sscanf(expr, "g_slot_table.backing[0].ram_words[%u%63s", &idx, tail) == 2 && (strcmp(tail, "]") == 0)) {
        if (idx >= JANA_SLOT_RAM_WORDS) {
            (void)snprintf(err_buf, err_cap, "Index %u out of bounds (0..%u)", idx, JANA_SLOT_RAM_WORDS - 1U);
            return false;
        }
        *out_ptr = &g_slot_table.backing[0].ram_words[idx];
        *out_size = sizeof(g_slot_table.backing[0].ram_words[idx]);
        *out_kind = JANA_VAL_U64;
        *out_ctype = "uint64_t";
        *out_mutable = true;
        return true;
    }

    if (sscanf(expr, "g_pwr_state.cores[0].residency_ns[%u%63s", &idx, tail) == 2 && (strcmp(tail, "]") == 0)) {
        if (idx >= JANA_PWR_MAX_STATES) {
            (void)snprintf(err_buf, err_cap, "Index %u out of bounds (0..%u)", idx, JANA_PWR_MAX_STATES - 1U);
            return false;
        }
        *out_ptr = &g_pwr_state.cores[0].residency_ns[idx];
        *out_size = sizeof(g_pwr_state.cores[0].residency_ns[idx]);
        *out_kind = JANA_VAL_U64;
        *out_ctype = "uint64_t";
        *out_mutable = true;
        return true;
    }

    if (sscanf(expr, "g_mc_sched.core_states[0].config.windows[%u].%63s", &idx, tail) == 2) {
        if (idx >= JANA_MAX_WINDOWS) {
            (void)snprintf(err_buf, err_cap, "Window index %u out of bounds (0..%u)", idx, JANA_MAX_WINDOWS - 1U);
            return false;
        }
        if (strcmp(tail, "partition_id") == 0) {
            *out_ptr = &g_mc_sched.core_states[0].config.windows[idx].partition_id;
            *out_size = sizeof(uint32_t);
            *out_kind = JANA_VAL_U32;
            *out_ctype = "uint32_t";
            *out_mutable = true;
            return true;
        }
        if (strcmp(tail, "duration_ticks") == 0) {
            *out_ptr = &g_mc_sched.core_states[0].config.windows[idx].duration_ticks;
            *out_size = sizeof(uint32_t);
            *out_kind = JANA_VAL_U32;
            *out_ctype = "uint32_t";
            *out_mutable = true;
            return true;
        }
    }

    if (sscanf(expr, "g_spsc_ring.slots[%u].%63s", &idx, tail) == 2) {
        if (idx >= JANA_SPSC_SLOTS) {
            (void)snprintf(err_buf, err_cap, "Slot index %u out of bounds (0..%u)", idx, JANA_SPSC_SLOTS - 1U);
            return false;
        }
        if (strcmp(tail, "tag") == 0) {
            *out_ptr = &g_spsc_ring.slots[idx].tag;
            *out_size = sizeof(uint32_t);
            *out_kind = JANA_VAL_U32;
            *out_ctype = "uint32_t";
            *out_mutable = true;
            return true;
        }
        if (strcmp(tail, "payload") == 0) {
            *out_ptr = &g_spsc_ring.slots[idx].payload;
            *out_size = sizeof(uint32_t);
            *out_kind = JANA_VAL_U32;
            *out_ctype = "uint32_t";
            *out_mutable = true;
            return true;
        }
        if (strcmp(tail, "src_partition") == 0) {
            *out_ptr = &g_spsc_ring.slots[idx].src_partition;
            *out_size = sizeof(uint32_t);
            *out_kind = JANA_VAL_U32;
            *out_ctype = "uint32_t";
            *out_mutable = true;
            return true;
        }
        if (strcmp(tail, "dst_partition") == 0) {
            *out_ptr = &g_spsc_ring.slots[idx].dst_partition;
            *out_size = sizeof(uint32_t);
            *out_kind = JANA_VAL_U32;
            *out_ctype = "uint32_t";
            *out_mutable = true;
            return true;
        }
    }

    if (sscanf(expr, "g_hm_state.parts[%u].%63s", &idx, tail) == 2) {
        if (idx >= JANA_MAX_PARTITIONS) {
            (void)snprintf(err_buf, err_cap, "Partition index %u out of bounds (0..%u)", idx, JANA_MAX_PARTITIONS - 1U);
            return false;
        }
        if (strcmp(tail, "state") == 0) {
            *out_ptr = &g_hm_state.parts[idx].state;
            *out_size = sizeof(uint32_t);
            *out_kind = JANA_VAL_U32;
            *out_ctype = "uint32_t";
            *out_mutable = true;
            return true;
        }
        if (strcmp(tail, "fault_count") == 0) {
            *out_ptr = &g_hm_state.parts[idx].fault_count;
            *out_size = sizeof(uint32_t);
            *out_kind = JANA_VAL_U32;
            *out_ctype = "uint32_t";
            *out_mutable = true;
            return true;
        }
        if (strcmp(tail, "restart_count") == 0) {
            *out_ptr = &g_hm_state.parts[idx].restart_count;
            *out_size = sizeof(uint32_t);
            *out_kind = JANA_VAL_U32;
            *out_ctype = "uint32_t";
            *out_mutable = true;
            return true;
        }
        if (strcmp(tail, "last_rip") == 0) {
            *out_ptr = &g_hm_state.parts[idx].last_rip;
            *out_size = sizeof(uint64_t);
            *out_kind = JANA_VAL_U64;
            *out_ctype = "uint64_t";
            *out_mutable = true;
            return true;
        }
    }

    if (sscanf(expr, "g_pthread_tbl.threads[%u].%63s", &idx, tail) == 2) {
        if (idx >= g_pthread_tbl.thread_count) {
            (void)snprintf(err_buf, err_cap, "Thread index %u out of bounds", idx);
            return false;
        }
        if (strcmp(tail, "effective_priority") == 0) {
            *out_ptr = &g_pthread_tbl.threads[idx].effective_priority;
            *out_size = sizeof(uint32_t);
            *out_kind = JANA_VAL_U32;
            *out_ctype = "uint32_t";
            *out_mutable = false;
            return true;
        }
        if (strcmp(tail, "held_mutex_count") == 0) {
            *out_ptr = &g_pthread_tbl.threads[idx].held_mutex_count;
            *out_size = sizeof(uint32_t);
            *out_kind = JANA_VAL_U32;
            *out_ctype = "uint32_t";
            *out_mutable = false;
            return true;
        }
    }

    if (sscanf(expr, "g_pthread_tbl.mutexes[%u].%63s", &idx, tail) == 2) {
        if (idx >= g_pthread_tbl.mutex_count) {
            (void)snprintf(err_buf, err_cap, "Mutex index %u out of bounds", idx);
            return false;
        }
        if (strcmp(tail, "locked") == 0) {
            *out_ptr = &g_pthread_tbl.mutexes[idx].locked;
            *out_size = sizeof(bool);
            *out_kind = JANA_VAL_BOOL;
            *out_ctype = "bool";
            *out_mutable = false;
            return true;
        }
        if (strcmp(tail, "owner_tid") == 0) {
            *out_ptr = &g_pthread_tbl.mutexes[idx].owner_tid;
            *out_size = sizeof(uint32_t);
            *out_kind = JANA_VAL_U32;
            *out_ctype = "uint32_t";
            *out_mutable = false;
            return true;
        }
    }

    if (sscanf(expr, "g_pthread_tbl.sems[%u].%63s", &idx, tail) == 2) {
        if (idx >= g_pthread_tbl.sem_count) {
            (void)snprintf(err_buf, err_cap, "Semaphore index %u out of bounds", idx);
            return false;
        }
        if (strcmp(tail, "value") == 0) {
            *out_ptr = &g_pthread_tbl.sems[idx].value;
            *out_size = sizeof(uint32_t);
            *out_kind = JANA_VAL_U32;
            *out_ctype = "uint32_t";
            *out_mutable = false;
            return true;
        }
    }

    if (sscanf(expr, "g_ipc_tbl.mq[%u].%63s", &idx, tail) == 2) {
        if (idx >= JANA_POSIX_MAX_MQ) {
            (void)snprintf(err_buf, err_cap, "MQ index %u out of bounds", idx);
            return false;
        }
        if (strcmp(tail, "head") == 0) {
            *out_ptr = &g_ipc_tbl.mq[idx].head;
            *out_size = sizeof(uint32_t);
            *out_kind = JANA_VAL_U32;
            *out_ctype = "uint32_t";
            *out_mutable = false;
            return true;
        }
        if (strcmp(tail, "tail") == 0) {
            *out_ptr = &g_ipc_tbl.mq[idx].tail;
            *out_size = sizeof(uint32_t);
            *out_kind = JANA_VAL_U32;
            *out_ctype = "uint32_t";
            *out_mutable = false;
            return true;
        }
    }

    (void)snprintf(err_buf, err_cap, "Unknown or non-addressable debug expression: %s", expr);
    return false;
}

static bool validate_domain_constraint(const char *expr, uint64_t uval, char *err_buf, size_t err_cap)
{
    if ((strcmp(expr, "g_dbg_active_core") == 0) && (uval >= JANA_DBG_DEFAULT_CORES)) {
        (void)snprintf(err_buf, err_cap, "g_dbg_active_core must be < %u", JANA_DBG_DEFAULT_CORES);
        return false;
    }
    if ((strcmp(expr, "g_hm_hb.state") == 0) && (uval >= JANA_HB_MAX_STATES)) {
        (void)snprintf(err_buf, err_cap, "g_hm_hb.state must be in 0..%u", JANA_HB_MAX_STATES - 1U);
        return false;
    }
    if ((strcmp(expr, "g_pwr_state.op_mode") == 0 || strcmp(expr, "g_slot_table.op_mode") == 0) &&
        (uval > JANA_MODE_MAINTENANCE)) {
        (void)snprintf(err_buf, err_cap, "op_mode must be 0 (OPERATIONAL) or 1 (MAINTENANCE)");
        return false;
    }
    if ((strcmp(expr, "g_spsc_ring.head") == 0 || strcmp(expr, "g_spsc_ring.tail") == 0) &&
        (uval >= JANA_SPSC_SLOTS)) {
        (void)snprintf(err_buf, err_cap, "SPSC index must be < %u", JANA_SPSC_SLOTS);
        return false;
    }
    if ((strncmp(expr, "g_hm_state.parts[", 17) == 0) && (strstr(expr, ".state") != NULL) &&
        (uval >= JANA_HM_MAX_STATES)) {
        (void)snprintf(err_buf, err_cap, "HM partition state must be in 0..%u", JANA_HM_MAX_STATES - 1U);
        return false;
    }
    if ((strcmp(expr, "g_pwr_state.cores[0].current_cstate") == 0) && (uval >= JANA_PWR_MAX_STATES)) {
        (void)snprintf(err_buf, err_cap, "C-state must be in 0..%u", JANA_PWR_MAX_STATES - 1U);
        return false;
    }
    return true;
}

static bool validate_mem_range(uint64_t addr, size_t len, const void **out_ptr)
{
    const jana_dbg_mem_region_t *regions = NULL;
    size_t n = get_mem_regions(&regions);
    size_t i = 0U;

    if ((len == 0U) || (len > JANA_DBG_MEM_DUMP_MAX)) {
        return false;
    }

    for (i = 0U; i < n; i++) {
        uint64_t base = ptr_to_u64(regions[i].ptr);
        uint64_t end = base + (uint64_t)regions[i].size_bytes;
        if ((addr >= base) && (addr < end) && ((addr - base) <= (uint64_t)regions[i].size_bytes) &&
            ((uint64_t)len <= (end - addr))) {
            size_t off = (size_t)(addr - base);
            const uint8_t *raw = (const uint8_t *)regions[i].ptr;
            *out_ptr = raw + off;
            return true;
        }
    }
    return false;
}

static void print_memory_dump_json(uint64_t base_addr, const void *ptr, size_t len)
{
    size_t clamped = (len > JANA_DBG_MEM_DUMP_MAX) ? JANA_DBG_MEM_DUMP_MAX : len;
    size_t row = 0U;

    (void)memcpy(g_dump_scratch, ptr, clamped);
    printf("{\"base_addr\": \"0x%016" PRIx64 "\", \"size_bytes\": %zu, \"rows\": [", base_addr, clamped);
    for (row = 0U; row < clamped; row += 16U) {
        size_t row_len = ((clamped - row) < 16U) ? (clamped - row) : 16U;
        size_t j = 0U;
        char ascii[17];
        if (row > 0U) {
            printf(", ");
        }
        printf("{\"addr\": \"0x%016" PRIx64 "\", \"offset\": %zu, \"bytes\": [", base_addr + (uint64_t)row, row);
        for (j = 0U; j < row_len; j++) {
            uint8_t b = g_dump_scratch[row + j];
            if (j > 0U) {
                printf(", ");
            }
            printf("%u", (unsigned int)b);
            ascii[j] = ((b >= 0x20U) && (b <= 0x7EU)) ? (char)b : '.';
        }
        ascii[row_len] = '\0';
        printf("], \"ascii\": ");
        print_json_str(ascii);
        printf("}");
    }
    printf("]}");
}

static void print_breakpoints_array(void)
{
    uint32_t i = 0U;
    bool first = true;
    printf("[");
    for (i = 0U; i < JANA_DBG_MAX_BPS; i++) {
        if (g_breakpoints[i].active) {
            if (!first) {
                printf(", ");
            }
            first = false;
            printf("{\"id\": %u, \"location\": ", g_breakpoints[i].id);
            print_json_str(g_breakpoints[i].location);
            printf(", \"enabled\": %s, \"hit_count\": %u}",
                   g_breakpoints[i].enabled ? "true" : "false",
                   g_breakpoints[i].hit_count);
        }
    }
    printf("]");
}

static void print_watchpoints_array(void)
{
    uint32_t i = 0U;
    bool first = true;
    printf("[");
    for (i = 0U; i < JANA_DBG_MAX_WPS; i++) {
        if (g_watchpoints[i].active) {
            if (!first) {
                printf(", ");
            }
            first = false;
            printf("{\"id\": %u, \"expr\": ", g_watchpoints[i].id);
            print_json_str(g_watchpoints[i].expr);
            printf(", \"enabled\": %s, \"hit_count\": %u, \"old_value\": ",
                   g_watchpoints[i].enabled ? "true" : "false",
                   g_watchpoints[i].hit_count);
            print_json_str(g_watchpoints[i].old_val);
            printf(", \"new_value\": ");
            print_json_str(g_watchpoints[i].new_val);
            printf("}");
        }
    }
    printf("]");
}

static void print_timeline_array(void)
{
    uint32_t i = 0U;
    uint32_t start = 0U;

    printf("[");
    if (g_timeline_count == JANA_DBG_TIMELINE_SLOTS) {
        start = g_timeline_head;
    }
    for (i = 0U; i < g_timeline_count; i++) {
        uint32_t idx = (start + i) % JANA_DBG_TIMELINE_SLOTS;
        const jana_dbg_timeline_entry_t *e = &g_timeline[idx];
        if (i > 0U) {
            printf(", ");
        }
        printf("{\"seq\": %" PRIu64 ", \"tick\": %" PRIu64 ", \"core\": %u, \"partition\": %u, "
               "\"phase\": %u, \"depth\": %u, \"event\": ",
               e->seq, e->tick, e->core, e->partition, e->phase, e->depth);
        print_json_str(e->event_kind);
        printf(", \"func\": ");
        print_json_str(e->func);
        printf(", \"detail\": ");
        print_json_str(e->detail);
        printf("}");
    }
    printf("]");
}

static const char *thread_state_name(uint32_t st)
{
    switch (st) {
    case JANA_THREAD_READY:
        return "READY";
    case JANA_THREAD_BLOCKED:
        return "BLOCKED";
    case JANA_THREAD_EXITED:
        return "EXITED";
    default:
        return "UNUSED";
    }
}

static const char *thread_alias(uint32_t entry_id)
{
    switch (entry_id) {
    case 100U:
        return "ControlLoop";
    case 101U:
        return "TelemetryTx";
    case 102U:
        return "WatchdogMon";
    case 103U:
        return "SensorAcq";
    default:
        return "WorkerThread";
    }
}

static void print_threads_object(void)
{
    uint32_t i = 0U;
    static const char *const mtx_names[2] = { "mtx_flight_state", "mtx_ipc_bus" };
    static const char *const sem_names[2] = { "sem_frame_sync", "sem_rx_ready" };

    printf("{");
    printf("\"partition_id\": %u, \"selected_tid\": %u, ", g_pthread_tbl.partition_id, g_selected_tid);
    printf("\"thread_count\": %u, \"mutex_count\": %u, \"sem_count\": %u, ",
           g_pthread_tbl.thread_count, g_pthread_tbl.mutex_count, g_pthread_tbl.sem_count);
    printf("\"threads\": [");
    for (i = 0U; i < g_pthread_tbl.thread_count; i++) {
        const jana_pthread_tcb_t *t = &g_pthread_tbl.threads[i];
        bool boosted = (t->effective_priority > t->base_priority);
        if (i > 0U) {
            printf(", ");
        }
        printf("{\"tid\": %u, \"name\": \"%s\", \"state\": \"%s\", \"base_priority\": %u, "
               "\"effective_priority\": %u, \"boosted\": %s, \"entry_id\": %u, "
               "\"held_mutex_count\": %u, \"running_selected\": %s, \"addr\": \"0x%016" PRIx64 "\"}",
               i, thread_alias(t->entry_id), thread_state_name(t->state),
               t->base_priority, t->effective_priority, boosted ? "true" : "false",
               t->entry_id, t->held_mutex_count, (i == g_selected_tid) ? "true" : "false",
               ptr_to_u64(t));
    }
    printf("], \"mutexes\": [");
    for (i = 0U; i < g_pthread_tbl.mutex_count; i++) {
        const jana_pthread_mutex_t *m = &g_pthread_tbl.mutexes[i];
        const char *mname = (i < 2U) ? mtx_names[i] : "mtx_static";
        if (i > 0U) {
            printf(", ");
        }
        printf("{\"mid\": %u, \"name\": \"%s\", \"protocol\": \"%s\", \"prioceiling\": %u, "
               "\"locked\": %s, \"owner_tid\": %u, \"initialized\": %s, \"addr\": \"0x%016" PRIx64 "\"}",
               i, mname,
               (m->protocol == JANA_PTHREAD_PRIO_PROTECT) ? "PTHREAD_PRIO_PROTECT" : "PTHREAD_PRIO_NONE",
               m->prioceiling, m->locked ? "true" : "false", m->owner_tid,
               m->initialized ? "true" : "false", ptr_to_u64(m));
    }
    printf("], \"semaphores\": [");
    for (i = 0U; i < g_pthread_tbl.sem_count; i++) {
        const jana_posix_sem_t *s = &g_pthread_tbl.sems[i];
        const char *sname = (i < 2U) ? sem_names[i] : "sem_static";
        if (i > 0U) {
            printf(", ");
        }
        printf("{\"sid\": %u, \"name\": \"%s\", \"value\": %u, \"max_value\": %u, "
               "\"initialized\": %s, \"addr\": \"0x%016" PRIx64 "\"}",
               i, sname, s->value, JANA_SEM_VALUE_MAX,
               s->initialized ? "true" : "false", ptr_to_u64(s));
    }
    printf("]}");
}

static char g_q_ascii[JANA_POSIX_MQ_MSGSIZE + 1U];
static char g_q_hex[(JANA_POSIX_MQ_MSGSIZE * 2U) + 1U];
static char g_iv_txt[JANA_IVSHMEM_IPC_MAX_BYTES + 1U];

static void format_bytes_hex_ascii(const uint8_t *buf, uint32_t len, uint32_t cap)
{
    uint32_t n = (len > cap) ? cap : len;
    uint32_t i = 0U;
    static const char hex_tbl[] = "0123456789abcdef";

    for (i = 0U; i < n; i++) {
        uint8_t b = buf[i];
        g_q_hex[i * 2U] = hex_tbl[(b >> 4U) & 0xFU];
        g_q_hex[(i * 2U) + 1U] = hex_tbl[b & 0xFU];
        g_q_ascii[i] = ((b >= 0x20U) && (b <= 0x7EU)) ? (char)b : '.';
    }
    g_q_hex[n * 2U] = '\0';
    g_q_ascii[n] = '\0';
}

static void unpack_iv_words_ascii(const jana_ivshmem_msg_t *m)
{
    uint32_t len = m->payload_bytes;
    uint32_t i = 0U;
    if (len > JANA_IVSHMEM_IPC_MAX_BYTES) {
        len = JANA_IVSHMEM_IPC_MAX_BYTES;
    }
    for (i = 0U; i < len; i++) {
        uint32_t wi = i / 8U;
        uint32_t bi = i % 8U;
        uint8_t b = (uint8_t)((m->words[wi] >> (bi * 8U)) & 0xFFULL);
        g_iv_txt[i] = ((b >= 0x20U) && (b <= 0x7EU)) ? (char)b : '.';
    }
    g_iv_txt[len] = '\0';
}

static void print_ivshmem_ring_msgs(const jana_ivshmem_ring_t *r)
{
    uint32_t used = (r->head >= r->tail) ? (r->head - r->tail) : (JANA_IVSHMEM_IPC_SLOTS - r->tail + r->head);
    uint32_t k = 0U;
    printf("[");
    for (k = 0U; k < used; k++) {
        uint32_t sidx = (r->tail + k) % JANA_IVSHMEM_IPC_SLOTS;
        const jana_ivshmem_msg_t *m = &r->slots[sidx];
        unpack_iv_words_ascii(m);
        if (k > 0U) {
            printf(", ");
        }
        printf("{\"slot\": %u, \"seq\": %" PRIu64 ", \"msg_type\": %u, \"bytes\": %u, \"text\": ",
               sidx, m->seq, m->msg_type, m->payload_bytes);
        print_json_str(g_iv_txt);
        printf("}");
    }
    printf("]");
}

static void print_queues_object(void)
{
    uint32_t i = 0U;
    uint32_t spsc_used = 0U;
    uint32_t iv_r2l = 0U;
    uint32_t iv_l2r = 0U;
    bool iv_valid = (jana_ivshmem_wire_validate(&g_ivshmem_wire) == JANA_OK);

    (void)jana_spsc_count(&g_spsc_ring, &spsc_used);
    (void)jana_ivshmem_ring_count(&g_ivshmem_wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &iv_r2l);
    (void)jana_ivshmem_ring_count(&g_ivshmem_wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS, &iv_l2r);

    printf("{");
    /* 1. POSIX mq_* */
    printf("\"mq\": [");
    {
        bool first_mq = true;
        for (i = 0U; i < JANA_POSIX_MAX_MQ; i++) {
            const jana_mq_desc_t *mq = &g_ipc_tbl.mq[i];
            if (mq->in_use) {
                uint32_t used = (mq->head >= mq->tail) ? (mq->head - mq->tail) : (JANA_POSIX_MQ_SLOTS - mq->tail + mq->head);
                uint32_t k = 0U;
                if (!first_mq) {
                    printf(", ");
                }
                first_mq = false;
                printf("{\"mqdes\": %d, \"name\": ", JANA_POSIX_MQD_BASE + (int32_t)i);
                print_json_str(mq->name);
                printf(", \"open\": %s, \"head\": %u, \"tail\": %u, \"used\": %u, \"maxmsg\": %u, \"msgsize\": %u, \"messages\": [",
                       mq->open ? "true" : "false", mq->head, mq->tail, used, mq->maxmsg, mq->msgsize);
                for (k = 0U; k < used; k++) {
                    uint32_t sidx = (mq->tail + k) % JANA_POSIX_MQ_SLOTS;
                    const jana_mq_slot_t *sl = &g_ipc_tbl.mq_slots[i].slots[sidx];
                    format_bytes_hex_ascii(sl->bytes, sl->len, JANA_POSIX_MQ_MSGSIZE);
                    if (k > 0U) {
                        printf(", ");
                    }
                    printf("{\"slot\": %u, \"len\": %u, \"prio\": %u, \"hex\": ", sidx, sl->len, sl->prio);
                    print_json_str(g_q_hex);
                    printf(", \"ascii\": ");
                    print_json_str(g_q_ascii);
                    printf("}");
                }
                printf("]}");
            }
        }
    }
    printf("], ");

    /* 2. POSIX shm_open / mmap */
    printf("\"shm\": [");
    {
        bool first_shm = true;
        for (i = 0U; i < JANA_POSIX_MAX_SHM; i++) {
            const jana_shm_region_t *sh = &g_ipc_tbl.shm[i];
            if (sh->in_use) {
                if (!first_shm) {
                    printf(", ");
                }
                first_shm = false;
                printf("{\"fd\": %d, \"name\": ", JANA_POSIX_SHM_FD_BASE + (int32_t)i);
                print_json_str(sh->name);
                printf(", \"phys_base\": \"0x%08" PRIx64 "\", \"size_bytes\": %u, \"map_count\": %u, "
                       "\"open\": %s, \"ivshmem_backed\": %s}",
                       sh->phys_base, sh->size_bytes, sh->map_count,
                       sh->open ? "true" : "false", sh->ivshmem_backed ? "true" : "false");
            }
        }
    }
    printf("], ");

    /* 3. SPSC inter-core ring */
    printf("\"spsc\": {\"producer_core\": %u, \"consumer_core\": %u, \"head\": %u, \"tail\": %u, "
           "\"used\": %u, \"capacity\": %u, \"messages\": [",
           g_spsc_ring.producer_core, g_spsc_ring.consumer_core,
           g_spsc_ring.head, g_spsc_ring.tail, spsc_used, JANA_SPSC_CAPACITY);
    for (i = 0U; i < spsc_used; i++) {
        uint32_t sidx = (g_spsc_ring.tail + i) % JANA_SPSC_SLOTS;
        const jana_ipc_msg_t *m = &g_spsc_ring.slots[sidx];
        if (i > 0U) {
            printf(", ");
        }
        printf("{\"slot\": %u, \"src_core\": %u, \"dst_core\": %u, \"src_part\": %u, \"dst_part\": %u, "
               "\"tag\": %u, \"payload\": %u}",
               sidx, m->src_core, m->dst_core, m->src_partition, m->dst_partition, m->tag, m->payload);
    }
    printf("]}, ");

    /* 4. IVSHMEM bidirectional wire */
    printf("\"ivshmem\": {\"magic\": \"0x%08x\", \"valid\": %s, \"rtos_ready\": %u, \"linux_ready\": %u, "
           "\"rtos_heartbeat\": %" PRIu64 ", \"linux_heartbeat\": %" PRIu64 ", "
           "\"capacity\": %u, \"r2l_used\": %u, \"l2r_used\": %u, \"r2l_messages\": ",
           g_ivshmem_wire.magic, iv_valid ? "true" : "false",
           g_ivshmem_wire.rtos_ready, g_ivshmem_wire.linux_ready,
           g_ivshmem_wire.rtos_heartbeat, g_ivshmem_wire.linux_heartbeat,
           JANA_IVSHMEM_IPC_CAPACITY, iv_r2l, iv_l2r);
    print_ivshmem_ring_msgs(&g_ivshmem_wire.rtos_to_linux);
    printf(", \"l2r_messages\": ");
    print_ivshmem_ring_msgs(&g_ivshmem_wire.linux_to_rtos);
    printf("}, ");

    /* 5. IPC Capabilities Matrix */
    printf("\"ipc_caps\": [");
    for (i = 0U; i < g_space_state.config.num_caps; i++) {
        const jana_ipc_cap_t *c = &g_space_state.config.caps[i];
        if (i > 0U) {
            printf(", ");
        }
        printf("{\"channel_id\": %u, \"sender_partition\": %u, \"receiver_partition\": %u, \"rights_mask\": %u, \"rights\": \"",
               c->channel_id, c->sender_partition_id, c->receiver_partition_id, c->rights);
        if ((c->rights & JANA_CAP_READ) != 0U) {
            printf("R");
        }
        if ((c->rights & JANA_CAP_WRITE) != 0U) {
            printf("W");
        }
        if ((c->rights & JANA_CAP_TELEMETRY_RO) != 0U) {
            printf("T");
        }
        printf("\"}");
    }
    printf("]}");
}

static void print_status_json(void)
{
    const char *state_str = "PAUSED";
    if (g_dbg_stopped) {
        state_str = "STOPPED";
    } else if (g_dbg_last_hit_bp > 0) {
        state_str = "BREAKPOINT";
    } else if (g_dbg_last_hit_wp > 0) {
        state_str = "WATCHPOINT";
    }

    printf("{");
    printf("\"ok\": true, ");
    printf("\"backend\": \"native-rtos\", ");
    printf("\"session_state\": \"%s\", ", state_str);
    printf("\"tick\": %" PRIu64 ", ", g_dbg_tick);
    printf("\"phase\": %u, ", g_dbg_phase);
    printf("\"call_depth\": %u, ", g_dbg_call_depth);
    printf("\"active_core\": %u, ", g_dbg_active_core);
    printf("\"active_partition\": %u, ", g_mc_sched.core_states[g_dbg_active_core].active_partition_id);
    printf("\"last_status\": %u, ", g_dbg_last_status);
    printf("\"last_hit_bp\": %d, ", g_dbg_last_hit_bp);
    printf("\"last_hit_wp\": %d, ", g_dbg_last_hit_wp);
    printf("\"registers\": {");
    printf("\"rip\": \"0x%016" PRIx64 "\", ", g_dbg_regs.rip);
    printf("\"rsp\": \"0x%016" PRIx64 "\", ", g_dbg_regs.rsp);
    printf("\"rbp\": \"0x%016" PRIx64 "\", ", g_dbg_regs.rbp);
    printf("\"rax\": \"0x%016" PRIx64 "\", ", g_dbg_regs.rax);
    printf("\"rdi\": \"0x%016" PRIx64 "\", ", g_dbg_regs.rdi);
    printf("\"rsi\": \"0x%016" PRIx64 "\", ", g_dbg_regs.rsi);
    printf("\"rdx\": \"0x%016" PRIx64 "\", ", g_dbg_regs.rdx);
    printf("\"rcx\": \"0x%016" PRIx64 "\", ", g_dbg_regs.rcx);
    printf("\"rflags\": \"0x%016" PRIx64 "\", ", g_dbg_regs.rflags);
    printf("\"cr0\": \"0x%016" PRIx64 "\", ", g_dbg_regs.cr0);
    printf("\"cr3\": \"0x%016" PRIx64 "\", ", g_dbg_regs.cr3);
    printf("\"cr4\": \"0x%016" PRIx64 "\"", g_dbg_regs.cr4);
    printf("}, ");
    printf("\"call_stack\": [");
    if (g_dbg_call_depth > 0U) {
        printf("{\"level\": 0, \"func\": \"%s\", \"file\": \"%s\", \"line\": %u, \"addr\": \"0x%016" PRIx64 "\"}, ",
               phase_inner_func_name(g_dbg_phase), phase_inner_file_name(g_dbg_phase),
               phase_inner_line_no(g_dbg_phase), g_dbg_regs.rip);
        printf("{\"level\": 1, \"func\": \"%s\", \"file\": \"%s\", \"line\": %u, \"addr\": \"0x%016" PRIx64 "\"}, ",
               phase_func_name(g_dbg_phase), phase_file_name(g_dbg_phase),
               phase_line_no(g_dbg_phase), phase_outer_fn_addr(g_dbg_phase));
        printf("{\"level\": 2, \"func\": \"jana_kmain\", \"file\": \"kernel/kmain.c\", \"line\": 1185, \"addr\": \"0x%016" PRIx64 "\"}",
               fn_to_u64((jana_void_fn_t)init_rtos_state));
    } else {
        printf("{\"level\": 0, \"func\": \"%s\", \"file\": \"%s\", \"line\": %u, \"addr\": \"0x%016" PRIx64 "\"}, ",
               phase_func_name(g_dbg_phase), phase_file_name(g_dbg_phase), phase_line_no(g_dbg_phase), g_dbg_regs.rip);
        printf("{\"level\": 1, \"func\": \"jana_kmain\", \"file\": \"kernel/kmain.c\", \"line\": 1185, \"addr\": \"0x%016" PRIx64 "\"}",
               fn_to_u64((jana_void_fn_t)init_rtos_state));
    }
    printf("], ");
    printf("\"breakpoints\": ");
    print_breakpoints_array();
    printf(", \"watchpoints\": ");
    print_watchpoints_array();
    printf(", \"timeline\": ");
    print_timeline_array();
    printf("}\n");
}

static char g_dec_buf[48];
static char g_hex_buf[32];
static char g_err_buf[160];
static char g_old_dec[48];
static char g_old_hex[32];
static char g_new_dec[48];
static char g_new_hex[32];
static jana_hm_trace_entry_t g_hm_trace_tmp;

static void print_inspect_json(void)
{
    const jana_dbg_scalar_desc_t *scalars = NULL;
    size_t n_scalars = get_scalar_descriptors(&scalars);
    size_t i = 0U;
    uint32_t k = 0U;

    printf("{\"ok\": true, \"backend\": \"native-rtos\", \"tick\": %" PRIu64 ", ", g_dbg_tick);

    /* Variables (Scalars + Whole Structs) */
    printf("\"variables\": [");
    for (i = 0U; i < n_scalars; i++) {
        format_scalar_value(scalars[i].ptr, scalars[i].kind, g_dec_buf, sizeof(g_dec_buf), g_hex_buf, sizeof(g_hex_buf));
        if (i > 0U) {
            printf(", ");
        }
        printf("{\"name\": ");
        print_json_str(scalars[i].name);
        printf(", \"c_type\": ");
        print_json_str(scalars[i].c_type);
        printf(", \"category\": ");
        print_json_str(scalars[i].category);
        printf(", \"kind\": \"scalar\", \"size_bytes\": %zu, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": ",
               scalars[i].size_bytes, ptr_to_u64(scalars[i].ptr));
        print_json_str(g_dec_buf);
        printf(", \"value_hex\": ");
        print_json_str(g_hex_buf);
        printf(", \"mutable\": %s}", scalars[i].is_mutable ? "true" : "false");
    }

    /* Append aggregate struct entries */
    {
        static const struct {
            const char *name;
            const char *c_type;
            const char *category;
            const void *ptr;
            size_t sz;
            const char *summary;
        } structs[] = {
            { "g_mc_sched", "jana_mc_sched_state_t", "mc_sched", &g_mc_sched, sizeof(g_mc_sched), "multicore TSP state" },
            { "g_space_state", "jana_space_state_t", "space_part", &g_space_state, sizeof(g_space_state), "PML4 & IPC caps" },
            { "g_spsc_ring", "jana_spsc_ring_t", "spsc_ring", &g_spsc_ring, sizeof(g_spsc_ring), "lock-free SPSC ring" },
            { "g_slot_table", "jana_slot_table_t", "slot_loader", &g_slot_table, sizeof(g_slot_table), "static slot table" },
            { "g_hm_state", "jana_hm_state_t", "hm", &g_hm_state, sizeof(g_hm_state), "ARINC 653 Health Monitor" },
            { "g_hm_hb", "jana_hm_hb_t", "hm", &g_hm_hb, sizeof(g_hm_hb), "Linux Service VM heartbeat" },
            { "g_pwr_state", "jana_pwr_state_t", "power_mgr", &g_pwr_state, sizeof(g_pwr_state), "C-state power manager" },
            { "g_clock_ts", "jana_timespec_t", "posix_time", &g_clock_ts, sizeof(g_clock_ts), "CLOCK_MONOTONIC timespec" },
            { "g_pthread_tbl", "jana_pthread_table_t", "pthread", &g_pthread_tbl, sizeof(g_pthread_tbl), "POSIX threads, PRIO_PROTECT mutexes & sems" },
            { "g_ipc_tbl", "jana_ipc_table_t", "posix_ipc", &g_ipc_tbl, sizeof(g_ipc_tbl), "POSIX mq_* & shm_open/mmap tables" },
            { "g_ivshmem_wire", "jana_ivshmem_wire_t", "ivshmem", &g_ivshmem_wire, sizeof(g_ivshmem_wire), "IVSHMEM bidirectional SPSC wire" }
        };
        size_t ns = sizeof(structs) / sizeof(structs[0]);
        for (i = 0U; i < ns; i++) {
            printf(", {\"name\": \"%s\", \"c_type\": \"%s\", \"category\": \"%s\", \"kind\": \"struct\", "
                   "\"size_bytes\": %zu, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": \"%s\", "
                   "\"value_hex\": \"0x%016" PRIx64 "\", \"mutable\": false}",
                   structs[i].name, structs[i].c_type, structs[i].category, structs[i].sz,
                   ptr_to_u64(structs[i].ptr), structs[i].summary, ptr_to_u64(structs[i].ptr));
        }
    }
    printf("], ");

    /* Arrays */
    printf("\"arrays\": [");

    /* 1. g_telemetry_samples */
    printf("{\"name\": \"g_telemetry_samples\", \"c_type\": \"int32_t[16]\", \"elem_type\": \"int32_t\", "
           "\"size_bytes\": %zu, \"elem_size\": %zu, \"length\": %u, \"base_addr\": \"0x%016" PRIx64 "\", "
           "\"mutable\": true, \"is_numeric\": true, \"is_struct_array\": false, \"elements\": [",
           sizeof(g_telemetry_samples), sizeof(g_telemetry_samples[0]), JANA_DBG_TELEM_LEN,
           ptr_to_u64(g_telemetry_samples));
    for (k = 0U; k < JANA_DBG_TELEM_LEN; k++) {
        format_scalar_value(&g_telemetry_samples[k], JANA_VAL_I32, g_dec_buf, sizeof(g_dec_buf), g_hex_buf, sizeof(g_hex_buf));
        if (k > 0U) {
            printf(", ");
        }
        printf("{\"index\": %u, \"expr\": \"g_telemetry_samples[%u]\", \"addr\": \"0x%016" PRIx64 "\", "
               "\"value_dec\": \"%s\", \"value_hex\": \"%s\", \"numeric\": %d}",
               k, k, ptr_to_u64(&g_telemetry_samples[k]), g_dec_buf, g_hex_buf, g_telemetry_samples[k]);
    }
    printf("]}");

    /* 2. g_latency_ns_hist */
    printf(", {\"name\": \"g_latency_ns_hist\", \"c_type\": \"uint64_t[8]\", \"elem_type\": \"uint64_t\", "
           "\"size_bytes\": %zu, \"elem_size\": %zu, \"length\": %u, \"base_addr\": \"0x%016" PRIx64 "\", "
           "\"mutable\": true, \"is_numeric\": true, \"is_struct_array\": false, \"elements\": [",
           sizeof(g_latency_ns_hist), sizeof(g_latency_ns_hist[0]), JANA_DBG_LAT_LEN,
           ptr_to_u64(g_latency_ns_hist));
    for (k = 0U; k < JANA_DBG_LAT_LEN; k++) {
        format_scalar_value(&g_latency_ns_hist[k], JANA_VAL_U64, g_dec_buf, sizeof(g_dec_buf), g_hex_buf, sizeof(g_hex_buf));
        if (k > 0U) {
            printf(", ");
        }
        printf("{\"index\": %u, \"expr\": \"g_latency_ns_hist[%u]\", \"addr\": \"0x%016" PRIx64 "\", "
               "\"value_dec\": \"%s\", \"value_hex\": \"%s\", \"numeric\": %" PRIu64 "}",
               k, k, ptr_to_u64(&g_latency_ns_hist[k]), g_dec_buf, g_hex_buf, g_latency_ns_hist[k]);
    }
    printf("]}");

    /* 3. g_mc_sched.partition_owner_core */
    printf(", {\"name\": \"g_mc_sched.partition_owner_core\", \"c_type\": \"uint32_t[8]\", \"elem_type\": \"uint32_t\", "
           "\"size_bytes\": %zu, \"elem_size\": %zu, \"length\": %u, \"base_addr\": \"0x%016" PRIx64 "\", "
           "\"mutable\": true, \"is_numeric\": true, \"is_struct_array\": false, \"elements\": [",
           sizeof(g_mc_sched.partition_owner_core), sizeof(g_mc_sched.partition_owner_core[0]), JANA_MAX_PARTITIONS,
           ptr_to_u64(g_mc_sched.partition_owner_core));
    for (k = 0U; k < JANA_MAX_PARTITIONS; k++) {
        format_scalar_value(&g_mc_sched.partition_owner_core[k], JANA_VAL_U32, g_dec_buf, sizeof(g_dec_buf), g_hex_buf, sizeof(g_hex_buf));
        if (k > 0U) {
            printf(", ");
        }
        printf("{\"index\": %u, \"expr\": \"g_mc_sched.partition_owner_core[%u]\", \"addr\": \"0x%016" PRIx64 "\", "
               "\"value_dec\": \"%s\", \"value_hex\": \"%s\", \"numeric\": %u}",
               k, k, ptr_to_u64(&g_mc_sched.partition_owner_core[k]), g_dec_buf, g_hex_buf, g_mc_sched.partition_owner_core[k]);
    }
    printf("]}");

    /* 4. g_mc_sched.core_states[0].window_start_ticks */
    printf(", {\"name\": \"g_mc_sched.core_states[0].window_start_ticks\", \"c_type\": \"uint32_t[16]\", \"elem_type\": \"uint32_t\", "
           "\"size_bytes\": %zu, \"elem_size\": %zu, \"length\": %u, \"base_addr\": \"0x%016" PRIx64 "\", "
           "\"mutable\": true, \"is_numeric\": true, \"is_struct_array\": false, \"elements\": [",
           sizeof(g_mc_sched.core_states[0].window_start_ticks), sizeof(g_mc_sched.core_states[0].window_start_ticks[0]), JANA_MAX_WINDOWS,
           ptr_to_u64(g_mc_sched.core_states[0].window_start_ticks));
    for (k = 0U; k < JANA_MAX_WINDOWS; k++) {
        format_scalar_value(&g_mc_sched.core_states[0].window_start_ticks[k], JANA_VAL_U32, g_dec_buf, sizeof(g_dec_buf), g_hex_buf, sizeof(g_hex_buf));
        if (k > 0U) {
            printf(", ");
        }
        printf("{\"index\": %u, \"expr\": \"g_mc_sched.core_states[0].window_start_ticks[%u]\", \"addr\": \"0x%016" PRIx64 "\", "
               "\"value_dec\": \"%s\", \"value_hex\": \"%s\", \"numeric\": %u}",
               k, k, ptr_to_u64(&g_mc_sched.core_states[0].window_start_ticks[k]), g_dec_buf, g_hex_buf,
               g_mc_sched.core_states[0].window_start_ticks[k]);
    }
    printf("]}");

    /* 5. g_ipc_payload_buf */
    printf(", {\"name\": \"g_ipc_payload_buf\", \"c_type\": \"uint8_t[32]\", \"elem_type\": \"uint8_t\", "
           "\"size_bytes\": %zu, \"elem_size\": %zu, \"length\": %u, \"base_addr\": \"0x%016" PRIx64 "\", "
           "\"mutable\": true, \"is_numeric\": true, \"is_struct_array\": false, \"elements\": [",
           sizeof(g_ipc_payload_buf), sizeof(g_ipc_payload_buf[0]), JANA_DBG_IPC_BUF_LEN,
           ptr_to_u64(g_ipc_payload_buf));
    for (k = 0U; k < JANA_DBG_IPC_BUF_LEN; k++) {
        format_scalar_value(&g_ipc_payload_buf[k], JANA_VAL_U8, g_dec_buf, sizeof(g_dec_buf), g_hex_buf, sizeof(g_hex_buf));
        if (k > 0U) {
            printf(", ");
        }
        printf("{\"index\": %u, \"expr\": \"g_ipc_payload_buf[%u]\", \"addr\": \"0x%016" PRIx64 "\", "
               "\"value_dec\": \"%s\", \"value_hex\": \"%s\", \"numeric\": %u}",
               k, k, ptr_to_u64(&g_ipc_payload_buf[k]), g_dec_buf, g_hex_buf, (unsigned int)g_ipc_payload_buf[k]);
    }
    printf("]}");

    /* 6. g_slot_table.backing[0].ram_words */
    printf(", {\"name\": \"g_slot_table.backing[0].ram_words\", \"c_type\": \"uint64_t[16]\", \"elem_type\": \"uint64_t\", "
           "\"size_bytes\": %zu, \"elem_size\": %zu, \"length\": %u, \"base_addr\": \"0x%016" PRIx64 "\", "
           "\"mutable\": true, \"is_numeric\": true, \"is_struct_array\": false, \"elements\": [",
           sizeof(g_slot_table.backing[0].ram_words), sizeof(g_slot_table.backing[0].ram_words[0]), JANA_SLOT_RAM_WORDS,
           ptr_to_u64(g_slot_table.backing[0].ram_words));
    for (k = 0U; k < JANA_SLOT_RAM_WORDS; k++) {
        format_scalar_value(&g_slot_table.backing[0].ram_words[k], JANA_VAL_U64, g_dec_buf, sizeof(g_dec_buf), g_hex_buf, sizeof(g_hex_buf));
        if (k > 0U) {
            printf(", ");
        }
        printf("{\"index\": %u, \"expr\": \"g_slot_table.backing[0].ram_words[%u]\", \"addr\": \"0x%016" PRIx64 "\", "
               "\"value_dec\": \"%s\", \"value_hex\": \"%s\", \"numeric\": %" PRIu64 "}",
               k, k, ptr_to_u64(&g_slot_table.backing[0].ram_words[k]), g_dec_buf, g_hex_buf,
               g_slot_table.backing[0].ram_words[k]);
    }
    printf("]}");

    /* 7. Struct array: g_mc_sched.core_states[0].config.windows */
    printf(", {\"name\": \"g_mc_sched.core_states[0].config.windows\", \"c_type\": \"jana_time_window_t[16]\", "
           "\"elem_type\": \"jana_time_window_t\", \"size_bytes\": %zu, \"elem_size\": %zu, \"length\": %u, "
           "\"base_addr\": \"0x%016" PRIx64 "\", \"mutable\": true, \"is_numeric\": false, \"is_struct_array\": true, \"elements\": [",
           sizeof(g_mc_sched.core_states[0].config.windows), sizeof(g_mc_sched.core_states[0].config.windows[0]),
           JANA_MAX_WINDOWS, ptr_to_u64(g_mc_sched.core_states[0].config.windows));
    for (k = 0U; k < JANA_MAX_WINDOWS; k++) {
        const jana_time_window_t *w = &g_mc_sched.core_states[0].config.windows[k];
        if (k > 0U) {
            printf(", ");
        }
        printf("{\"index\": %u, \"addr\": \"0x%016" PRIx64 "\", \"numeric\": %u, \"fields\": ["
               "{\"field\": \"partition_id\", \"expr\": \"g_mc_sched.core_states[0].config.windows[%u].partition_id\", "
               "\"c_type\": \"uint32_t\", \"size_bytes\": %zu, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": \"%u\", \"value_hex\": \"0x%08x\", \"mutable\": true}, "
               "{\"field\": \"duration_ticks\", \"expr\": \"g_mc_sched.core_states[0].config.windows[%u].duration_ticks\", "
               "\"c_type\": \"uint32_t\", \"size_bytes\": %zu, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": \"%u\", \"value_hex\": \"0x%08x\", \"mutable\": true}"
               "]}",
               k, ptr_to_u64(w), w->duration_ticks,
               k, sizeof(w->partition_id), ptr_to_u64(&w->partition_id), w->partition_id, w->partition_id,
               k, sizeof(w->duration_ticks), ptr_to_u64(&w->duration_ticks), w->duration_ticks, w->duration_ticks);
    }
    printf("]}");

    /* 8. Struct array: g_spsc_ring.slots */
    printf(", {\"name\": \"g_spsc_ring.slots\", \"c_type\": \"jana_ipc_msg_t[17]\", \"elem_type\": \"jana_ipc_msg_t\", "
           "\"size_bytes\": %zu, \"elem_size\": %zu, \"length\": %u, \"base_addr\": \"0x%016" PRIx64 "\", "
           "\"mutable\": true, \"is_numeric\": false, \"is_struct_array\": true, \"elements\": [",
           sizeof(g_spsc_ring.slots), sizeof(g_spsc_ring.slots[0]), JANA_SPSC_SLOTS, ptr_to_u64(g_spsc_ring.slots));
    for (k = 0U; k < JANA_SPSC_SLOTS; k++) {
        const jana_ipc_msg_t *m = &g_spsc_ring.slots[k];
        if (k > 0U) {
            printf(", ");
        }
        printf("{\"index\": %u, \"addr\": \"0x%016" PRIx64 "\", \"numeric\": %u, \"fields\": ["
               "{\"field\": \"src_partition\", \"expr\": \"g_spsc_ring.slots[%u].src_partition\", \"c_type\": \"uint32_t\", \"size_bytes\": 4, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": \"%u\", \"value_hex\": \"0x%08x\", \"mutable\": true}, "
               "{\"field\": \"dst_partition\", \"expr\": \"g_spsc_ring.slots[%u].dst_partition\", \"c_type\": \"uint32_t\", \"size_bytes\": 4, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": \"%u\", \"value_hex\": \"0x%08x\", \"mutable\": true}, "
               "{\"field\": \"tag\", \"expr\": \"g_spsc_ring.slots[%u].tag\", \"c_type\": \"uint32_t\", \"size_bytes\": 4, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": \"%u\", \"value_hex\": \"0x%08x\", \"mutable\": true}, "
               "{\"field\": \"payload\", \"expr\": \"g_spsc_ring.slots[%u].payload\", \"c_type\": \"uint32_t\", \"size_bytes\": 4, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": \"%u\", \"value_hex\": \"0x%08x\", \"mutable\": true}"
               "]}",
               k, ptr_to_u64(m), m->payload,
               k, ptr_to_u64(&m->src_partition), m->src_partition, m->src_partition,
               k, ptr_to_u64(&m->dst_partition), m->dst_partition, m->dst_partition,
               k, ptr_to_u64(&m->tag), m->tag, m->tag,
               k, ptr_to_u64(&m->payload), m->payload, m->payload);
    }
    printf("]}");

    /* 9. Struct array: g_hm_state.parts */
    printf(", {\"name\": \"g_hm_state.parts\", \"c_type\": \"jana_hm_part_status_t[8]\", \"elem_type\": \"jana_hm_part_status_t\", "
           "\"size_bytes\": %zu, \"elem_size\": %zu, \"length\": %u, \"base_addr\": \"0x%016" PRIx64 "\", "
           "\"mutable\": true, \"is_numeric\": false, \"is_struct_array\": true, \"elements\": [",
           sizeof(g_hm_state.parts), sizeof(g_hm_state.parts[0]), JANA_MAX_PARTITIONS, ptr_to_u64(g_hm_state.parts));
    for (k = 0U; k < JANA_MAX_PARTITIONS; k++) {
        const jana_hm_part_status_t *ps = &g_hm_state.parts[k];
        if (k > 0U) {
            printf(", ");
        }
        printf("{\"index\": %u, \"addr\": \"0x%016" PRIx64 "\", \"numeric\": %u, \"fields\": ["
               "{\"field\": \"state\", \"expr\": \"g_hm_state.parts[%u].state\", \"c_type\": \"uint32_t\", \"size_bytes\": 4, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": \"%u\", \"value_hex\": \"0x%08x\", \"mutable\": true}, "
               "{\"field\": \"fault_count\", \"expr\": \"g_hm_state.parts[%u].fault_count\", \"c_type\": \"uint32_t\", \"size_bytes\": 4, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": \"%u\", \"value_hex\": \"0x%08x\", \"mutable\": true}, "
               "{\"field\": \"restart_count\", \"expr\": \"g_hm_state.parts[%u].restart_count\", \"c_type\": \"uint32_t\", \"size_bytes\": 4, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": \"%u\", \"value_hex\": \"0x%08x\", \"mutable\": true}, "
               "{\"field\": \"last_rip\", \"expr\": \"g_hm_state.parts[%u].last_rip\", \"c_type\": \"uint64_t\", \"size_bytes\": 8, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": \"%" PRIu64 "\", \"value_hex\": \"0x%016" PRIx64 "\", \"mutable\": true}"
               "]}",
               k, ptr_to_u64(ps), ps->fault_count,
               k, ptr_to_u64(&ps->state), ps->state, ps->state,
               k, ptr_to_u64(&ps->fault_count), ps->fault_count, ps->fault_count,
               k, ptr_to_u64(&ps->restart_count), ps->restart_count, ps->restart_count,
               k, ptr_to_u64(&ps->last_rip), ps->last_rip, ps->last_rip);
    }
    printf("]}");

    /* 10. Struct array: g_hm_state.trace.entries */
    printf(", {\"name\": \"g_hm_state.trace.entries\", \"c_type\": \"jana_hm_trace_entry_t[16]\", \"elem_type\": \"jana_hm_trace_entry_t\", "
           "\"size_bytes\": %zu, \"elem_size\": %zu, \"length\": %u, \"base_addr\": \"0x%016" PRIx64 "\", "
           "\"mutable\": false, \"is_numeric\": false, \"is_struct_array\": true, \"elements\": [",
           sizeof(g_hm_state.trace.entries), sizeof(g_hm_state.trace.entries[0]), JANA_TRACE_SLOTS, ptr_to_u64(g_hm_state.trace.entries));
    for (k = 0U; k < JANA_TRACE_SLOTS; k++) {
        const jana_hm_trace_entry_t *te = &g_hm_state.trace.entries[k];
        if (k > 0U) {
            printf(", ");
        }
        printf("{\"index\": %u, \"addr\": \"0x%016" PRIx64 "\", \"numeric\": %u, \"fields\": ["
               "{\"field\": \"seq\", \"expr\": \"g_hm_state.trace.entries[%u].seq\", \"c_type\": \"uint32_t\", \"size_bytes\": 4, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": \"%u\", \"value_hex\": \"0x%08x\", \"mutable\": false}, "
               "{\"field\": \"tick\", \"expr\": \"g_hm_state.trace.entries[%u].tick\", \"c_type\": \"uint64_t\", \"size_bytes\": 8, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": \"%" PRIu64 "\", \"value_hex\": \"0x%016" PRIx64 "\", \"mutable\": false}, "
               "{\"field\": \"partition_id\", \"expr\": \"g_hm_state.trace.entries[%u].partition_id\", \"c_type\": \"uint32_t\", \"size_bytes\": 4, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": \"%u\", \"value_hex\": \"0x%08x\", \"mutable\": false}, "
               "{\"field\": \"fault_class\", \"expr\": \"g_hm_state.trace.entries[%u].fault_class\", \"c_type\": \"uint32_t\", \"size_bytes\": 4, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": \"%u\", \"value_hex\": \"0x%08x\", \"mutable\": false}, "
               "{\"field\": \"rip\", \"expr\": \"g_hm_state.trace.entries[%u].rip\", \"c_type\": \"uint64_t\", \"size_bytes\": 8, \"addr\": \"0x%016" PRIx64 "\", \"value_dec\": \"%" PRIu64 "\", \"value_hex\": \"0x%016" PRIx64 "\", \"mutable\": false}"
               "]}",
               k, ptr_to_u64(te), te->seq,
               k, ptr_to_u64(&te->seq), te->seq, te->seq,
               k, ptr_to_u64(&te->tick), te->tick, te->tick,
               k, ptr_to_u64(&te->partition_id), te->partition_id, te->partition_id,
               k, ptr_to_u64(&te->fault_class), te->fault_class, te->fault_class,
               k, ptr_to_u64(&te->rip), te->rip, te->rip);
    }
    printf("]}");

    printf("], \"threads\": ");
    print_threads_object();
    printf(", \"queues\": ");
    print_queues_object();
    printf("}\n");
}

static const char *status_code_message(jana_status_t st)
{
    switch (st) {
    case JANA_OK:
        return "OK";
    case JANA_ERR_NULL_PTR:
        return "JANA_ERR_NULL_PTR";
    case JANA_ERR_INVALID_ARG:
        return "JANA_ERR_INVALID_ARG";
    case JANA_ERR_NOT_INITIALIZED:
        return "JANA_ERR_NOT_INITIALIZED";
    case JANA_ERR_DENIED:
        return "JANA_ERR_DENIED (partition ISOLATED or safe_mode active)";
    default:
        return "JANA_ERR";
    }
}

static void print_hm_status_json(jana_status_t op_status, uint32_t last_action)
{
    uint32_t i = 0U;

    printf("{");
    printf("\"ok\": %s, ", (op_status == JANA_OK) ? "true" : "false");
    printf("\"status_code\": %u, ", (unsigned int)op_status);
    printf("\"status_message\": ");
    print_json_str(status_code_message(op_status));
    printf(", ");
    printf("\"last_action\": \"%s\", ", hm_action_name(last_action));
    printf("\"source\": \"kernel/hm.c (live)\", ");
    printf("\"num_partitions\": %u, ", g_hm_state.num_partitions);
    printf("\"safe_mode\": %s, ", g_hm_state.safe_mode ? "true" : "false");
    printf("\"trace_capacity\": %u, ", JANA_TRACE_SLOTS);
    printf("\"trace_count\": %u, ", g_hm_state.trace.count);
    printf("\"trace_total\": %u, ", g_hm_state.trace.total_events);
    printf("\"parts\": [");
    for (i = 0U; i < g_hm_state.num_partitions; i++) {
        const jana_hm_part_status_t *ps = &g_hm_state.parts[i];
        if (i > 0U) {
            printf(", ");
        }
        printf("{\"partition_id\": %u, \"state\": \"%s\", \"fault_count\": %u, \"restart_count\": %u, "
               "\"last_fault_class\": \"%s\", \"last_rip\": \"0x%016" PRIx64 "\", \"last_err_code\": \"0x%" PRIx64 "\", "
               "\"last_fault_tick\": %" PRIu64 "}",
               i, hm_part_state_name(ps->state), ps->fault_count, ps->restart_count,
               hm_fault_name(ps->last_fault_class), ps->last_rip, ps->last_err_code, ps->last_fault_tick);
    }
    printf("], ");
    printf("\"heartbeat\": {");
    printf("\"state\": \"%s\", ", hm_hb_state_name(g_hm_hb.state));
    printf("\"last_seq\": %" PRIu64 ", ", g_hm_hb.last_seq);
    printf("\"timeout_ticks\": %u, ", g_hm_hb.timeout_ticks);
    printf("\"grace_ticks\": %u, ", g_hm_hb.grace_ticks);
    printf("\"missed_ticks\": %u, ", g_hm_hb.missed_ticks);
    printf("\"feed_count\": %u, ", g_hm_hb.feed_count);
    printf("\"lost_events\": %u, ", g_hm_hb.lost_events);
    printf("\"degraded_events\": %u", g_hm_hb.degraded_events);
    printf("}, ");
    printf("\"trace\": [");
    for (i = 0U; i < g_hm_state.trace.count; i++) {
        (void)memset(&g_hm_trace_tmp, 0, sizeof(g_hm_trace_tmp));
        if (jana_hm_trace_read(&g_hm_state.trace, i, &g_hm_trace_tmp) == JANA_OK) {
            if (i > 0U) {
                printf(", ");
            }
            printf("{\"seq\": %u, \"tick\": %" PRIu64 ", \"partition_id\": %u, "
                   "\"fault_class\": \"%s\", \"action\": \"%s\", \"rip\": \"0x%016" PRIx64 "\", "
                   "\"err_code\": \"0x%" PRIx64 "\", \"containment\": \"%s\"}",
                   g_hm_trace_tmp.seq, g_hm_trace_tmp.tick, g_hm_trace_tmp.partition_id,
                   hm_fault_name(g_hm_trace_tmp.fault_class), hm_action_name(g_hm_trace_tmp.action),
                   g_hm_trace_tmp.rip, g_hm_trace_tmp.err_code,
                   (g_hm_trace_tmp.action == JANA_HM_ACT_SAFE_MODE) ? "system safe mode engaged" : "sibling partitions unaffected");
        }
    }
    printf("], \"threads\": ");
    print_threads_object();
    printf(", \"queues\": ");
    print_queues_object();
    printf("}\n");
}

static void handle_write_command(const char *expr, const char *val_str)
{
    void *ptr = NULL;
    size_t sz = 0U;
    jana_val_kind_t kind = JANA_VAL_U32;
    const char *ctype = NULL;
    bool is_mut = false;
    const void *dump_ptr = NULL;
    uint64_t dump_addr = 0ULL;
    size_t dump_len = 32U;

    (void)memset(g_err_buf, 0, sizeof(g_err_buf));
    if (!resolve_target_expr(expr, &ptr, &sz, &kind, &ctype, &is_mut, g_err_buf, sizeof(g_err_buf))) {
        printf("{\"ok\": false, \"error\": ");
        print_json_str(g_err_buf);
        printf("}\n");
        return;
    }

    if (!is_mut) {
        printf("{\"ok\": false, \"error\": \"Target is read-only (immutable in live debug)\"}\n");
        return;
    }

    format_scalar_value(ptr, kind, g_old_dec, sizeof(g_old_dec), g_old_hex, sizeof(g_old_hex));

    if ((kind == JANA_VAL_U8) || (kind == JANA_VAL_U16) || (kind == JANA_VAL_U32) || (kind == JANA_VAL_U64)) {
        char *ep = NULL;
        uint64_t ucheck = 0ULL;
        if (val_str[0] == '-') {
            printf("{\"ok\": false, \"error\": \"Negative value rejected for unsigned type\"}\n");
            return;
        }
        errno = 0;
        ucheck = (uint64_t)strtoull(val_str, &ep, 0);
        if ((errno == 0) && (ep != val_str) && (*ep == '\0')) {
            if (!validate_domain_constraint(expr, ucheck, g_err_buf, sizeof(g_err_buf))) {
                printf("{\"ok\": false, \"error\": ");
                print_json_str(g_err_buf);
                printf("}\n");
                return;
            }
        }
    }

    if (!parse_and_write_scalar(ptr, kind, val_str, g_err_buf, sizeof(g_err_buf))) {
        printf("{\"ok\": false, \"error\": ");
        print_json_str(g_err_buf);
        printf("}\n");
        return;
    }

    /* Immediate readback verification from live memory */
    format_scalar_value(ptr, kind, g_new_dec, sizeof(g_new_dec), g_new_hex, sizeof(g_new_hex));
    dump_addr = ptr_to_u64(ptr);
    if (!validate_mem_range(dump_addr, dump_len, &dump_ptr)) {
        dump_len = sz;
        (void)validate_mem_range(dump_addr, dump_len, &dump_ptr);
    }

    printf("{");
    printf("\"ok\": true, ");
    printf("\"expr\": ");
    print_json_str(expr);
    printf(", \"c_type\": ");
    print_json_str(ctype);
    printf(", \"size_bytes\": %zu, ", sz);
    printf("\"addr\": \"0x%016" PRIx64 "\", ", dump_addr);
    printf("\"old_value_dec\": ");
    print_json_str(g_old_dec);
    printf(", \"old_value_hex\": ");
    print_json_str(g_old_hex);
    printf(", \"new_value_dec\": ");
    print_json_str(g_new_dec);
    printf(", \"new_value_hex\": ");
    print_json_str(g_new_hex);
    printf(", \"verified_readback\": true, ");
    printf("\"memory_dump\": ");
    if (dump_ptr != NULL) {
        print_memory_dump_json(dump_addr, dump_ptr, dump_len);
    } else {
        printf("null");
    }
    printf("}\n");
}

static char g_expr_buf[160];
static char g_val_buf[96];
static char g_mem_target[160];

static void handle_bp_add(const char *loc)
{
    uint32_t i = 0U;
    size_t loc_len = strlen(loc);

    if ((loc_len == 0U) || (loc_len >= JANA_DBG_LOC_MAX)) {
        printf("{\"ok\": false, \"error\": \"Breakpoint location empty or too long (max 95 chars)\"}\n");
        return;
    }
    for (i = 0U; i < JANA_DBG_MAX_BPS; i++) {
        if (!g_breakpoints[i].active) {
            g_breakpoints[i].id = g_next_bp_id++;
            g_breakpoints[i].hit_count = 0U;
            g_breakpoints[i].active = true;
            g_breakpoints[i].enabled = true;
            (void)memcpy(g_breakpoints[i].location, loc, loc_len + 1U);
            printf("{\"ok\": true, \"breakpoints\": ");
            print_breakpoints_array();
            printf("}\n");
            return;
        }
    }
    printf("{\"ok\": false, \"error\": \"Maximum breakpoints reached (16)\"}\n");
}

static void handle_mem_command(const char *args)
{
    unsigned int req_len = 64U;
    uint64_t addr = 0ULL;
    const void *mem_ptr = NULL;
    const jana_dbg_mem_region_t *regions = NULL;
    size_t n_reg = get_mem_regions(&regions);
    size_t i = 0U;
    bool matched_name = false;
    char len_buf[24];
    int parsed_cnt = 0;

    (void)memset(g_mem_target, 0, sizeof(g_mem_target));
    (void)memset(len_buf, 0, sizeof(len_buf));
    parsed_cnt = sscanf(args, "%159s %23s", g_mem_target, len_buf);
    if (parsed_cnt < 1) {
        printf("{\"ok\": false, \"error\": \"Usage: MEM <addr_or_name> [len]\"}\n");
        return;
    }
    if (parsed_cnt == 2) {
        char *lep = NULL;
        unsigned long parsed_len = 0UL;
        if (len_buf[0] == '-') {
            printf("{\"ok\": false, \"error\": \"Memory dump length must be positive\"}\n");
            return;
        }
        errno = 0;
        parsed_len = strtoul(len_buf, &lep, 0);
        if ((errno != 0) || (lep == len_buf) || (*lep != '\0')) {
            printf("{\"ok\": false, \"error\": \"Invalid memory dump length\"}\n");
            return;
        }
        req_len = (parsed_len > (unsigned long)JANA_DBG_MEM_DUMP_MAX) ? JANA_DBG_MEM_DUMP_MAX : (unsigned int)parsed_len;
    }
    if (req_len == 0U) {
        req_len = 16U;
    }
    if (req_len > JANA_DBG_MEM_DUMP_MAX) {
        req_len = JANA_DBG_MEM_DUMP_MAX;
    }

    for (i = 0U; i < n_reg; i++) {
        if (strcmp(g_mem_target, regions[i].name) == 0) {
            addr = ptr_to_u64(regions[i].ptr);
            if (req_len > regions[i].size_bytes) {
                req_len = (unsigned int)regions[i].size_bytes;
            }
            matched_name = true;
            break;
        }
    }
    if (!matched_name) {
        char *ep = NULL;
        errno = 0;
        addr = (uint64_t)strtoull(g_mem_target, &ep, 0);
        if ((errno != 0) || (ep == g_mem_target) || (*ep != '\0')) {
            printf("{\"ok\": false, \"error\": \"Unknown memory target or invalid hex address\"}\n");
            return;
        }
    }

    if (!validate_mem_range(addr, (size_t)req_len, &mem_ptr)) {
        printf("{\"ok\": false, \"error\": \"Address/length outside registered RTOS debug regions\"}\n");
        return;
    }
    printf("{\"ok\": true, \"memory\": ");
    print_memory_dump_json(addr, mem_ptr, (size_t)req_len);
    printf("}\n");
}

static void handle_wp_add(const char *expr)
{
    void *ptr = NULL;
    size_t sz = 0U;
    jana_val_kind_t kind = JANA_VAL_U32;
    const char *ctype = NULL;
    bool is_mut = false;
    uint32_t i = 0U;
    size_t elen = strlen(expr);

    if ((elen == 0U) || (elen >= JANA_DBG_LOC_MAX)) {
        printf("{\"ok\": false, \"error\": \"Watchpoint expression empty or too long\"}\n");
        return;
    }
    (void)memset(g_err_buf, 0, sizeof(g_err_buf));
    if (!resolve_target_expr(expr, &ptr, &sz, &kind, &ctype, &is_mut, g_err_buf, sizeof(g_err_buf))) {
        printf("{\"ok\": false, \"error\": ");
        print_json_str(g_err_buf);
        printf("}\n");
        return;
    }
    (void)is_mut;
    (void)ctype;
    for (i = 0U; i < JANA_DBG_MAX_WPS; i++) {
        if (!g_watchpoints[i].active) {
            g_watchpoints[i].id = g_next_wp_id++;
            g_watchpoints[i].hit_count = 0U;
            g_watchpoints[i].ptr = ptr;
            g_watchpoints[i].size_bytes = sz;
            g_watchpoints[i].kind = kind;
            g_watchpoints[i].last_raw = read_raw_u64(ptr, sz);
            g_watchpoints[i].active = true;
            g_watchpoints[i].enabled = true;
            (void)memcpy(g_watchpoints[i].expr, expr, elen + 1U);
            format_scalar_value(ptr, kind, g_watchpoints[i].old_val, sizeof(g_watchpoints[i].old_val), g_hex_buf, sizeof(g_hex_buf));
            (void)memcpy(g_watchpoints[i].new_val, g_watchpoints[i].old_val, sizeof(g_watchpoints[i].new_val));
            printf("{\"ok\": true, \"watchpoints\": ");
            print_watchpoints_array();
            printf("}\n");
            return;
        }
    }
    printf("{\"ok\": false, \"error\": \"Maximum watchpoints reached (16)\"}\n");
}

static char g_op_name[32];
static char g_op_payload[64];

static void handle_thread_op(const char *args)
{
    unsigned int id_val = 0U;
    unsigned int tid_val = 0U;
    int32_t res = JANA_POSIX_OK;
    int n = 0;

    (void)memset(g_op_name, 0, sizeof(g_op_name));
    n = sscanf(args, "%31s %u %u", g_op_name, &id_val, &tid_val);
    if (n < 2) {
        printf("{\"ok\": false, \"error\": \"Usage: THREAD_OP <lock_mutex|unlock_mutex|sem_post|sem_trywait> <id> [tid]\"}\n");
        return;
    }
    if (strcmp(g_op_name, "lock_mutex") == 0) {
        res = jana_pthread_mutex_lock(&g_pthread_tbl, (uint32_t)tid_val, (uint32_t)id_val);
    } else if (strcmp(g_op_name, "unlock_mutex") == 0) {
        res = jana_pthread_mutex_unlock(&g_pthread_tbl, (uint32_t)tid_val, (uint32_t)id_val);
    } else if (strcmp(g_op_name, "sem_post") == 0) {
        res = jana_sem_post(&g_pthread_tbl, (uint32_t)id_val);
    } else if (strcmp(g_op_name, "sem_trywait") == 0) {
        res = jana_sem_trywait(&g_pthread_tbl, (uint32_t)id_val);
    } else {
        printf("{\"ok\": false, \"error\": \"Unsupported THREAD_OP action\"}\n");
        return;
    }
    (void)jana_pthread_select_next(&g_pthread_tbl, &g_selected_tid);
    (void)snprintf(g_tl_detail, sizeof(g_tl_detail), "%s id=%u tid=%u rc=%d", g_op_name, id_val, tid_val, res);
    push_timeline("THREAD_OP", "jana_pthread_select_next", g_tl_detail);
    printf("{\"ok\": %s, \"posix_rc\": %d, \"threads\": ", (res == JANA_POSIX_OK) ? "true" : "false", res);
    print_threads_object();
    printf("}\n");
}

static void handle_queue_op(const char *args)
{
    unsigned int idx_val = 0U;
    unsigned int prio_val = 1U;
    bool ok = false;

    (void)memset(g_op_name, 0, sizeof(g_op_name));
    (void)memset(g_op_payload, 0, sizeof(g_op_payload));
    if (sscanf(args, "%31s %u %63s %u", g_op_name, &idx_val, g_op_payload, &prio_val) < 1) {
        printf("{\"ok\": false, \"error\": \"Usage: QUEUE_OP <mq_send|mq_recv|spsc_enqueue|spsc_dequeue|ivshmem_send|ivshmem_recv> ...\"}\n");
        return;
    }

    if (strcmp(g_op_name, "mq_send") == 0) {
        size_t plen = strlen(g_op_payload);
        if (plen == 0U) {
            (void)snprintf(g_op_payload, sizeof(g_op_payload), "IDE_MSG");
            plen = strlen(g_op_payload);
        }
        if (plen > JANA_POSIX_MQ_MSGSIZE) {
            plen = JANA_POSIX_MQ_MSGSIZE;
        }
        ok = (jana_posix_mq_send(&g_ipc_tbl, JANA_POSIX_MQD_BASE + (int32_t)idx_val,
                                 (const uint8_t *)g_op_payload, plen, (uint32_t)prio_val) == JANA_POSIX_OK);
    } else if (strcmp(g_op_name, "mq_recv") == 0) {
        size_t rx_len = 0U;
        uint32_t rx_prio = 0U;
        ok = (jana_posix_mq_receive(&g_ipc_tbl, JANA_POSIX_MQD_BASE + (int32_t)idx_val,
                                    g_mq_rx_buf, sizeof(g_mq_rx_buf), &rx_len, &rx_prio) == JANA_POSIX_OK);
    } else if (strcmp(g_op_name, "spsc_enqueue") == 0) {
        jana_ipc_msg_t msg;
        msg.src_core = 0U;
        msg.dst_core = 1U;
        msg.src_partition = 0U;
        msg.dst_partition = 1U;
        msg.tag = (uint32_t)g_dbg_tick + 1U;
        msg.payload = (uint32_t)strtoul(g_op_payload[0] ? g_op_payload : "4242", NULL, 0);
        ok = (jana_spsc_enqueue(&g_spsc_ring, &msg) == JANA_OK);
    } else if (strcmp(g_op_name, "spsc_dequeue") == 0) {
        jana_ipc_msg_t msg;
        ok = (jana_spsc_dequeue(&g_spsc_ring, &msg) == JANA_OK);
    } else if (strcmp(g_op_name, "ivshmem_send") == 0) {
        size_t plen = strlen(g_op_payload);
        size_t k = 0U;
        jana_ivshmem_dir_t dir = (idx_val == 0U) ? JANA_IVSHMEM_DIR_RTOS_TO_LINUX : JANA_IVSHMEM_DIR_LINUX_TO_RTOS;
        if (plen == 0U) {
            (void)snprintf(g_op_payload, sizeof(g_op_payload), "IDE_IV_TX");
            plen = strlen(g_op_payload);
        }
        if (plen > JANA_IVSHMEM_IPC_MAX_BYTES) {
            plen = JANA_IVSHMEM_IPC_MAX_BYTES;
        }
        (void)memset(&g_iv_msg_tmp, 0, sizeof(g_iv_msg_tmp));
        g_iv_msg_tmp.seq = g_dbg_tick + 100ULL;
        g_iv_msg_tmp.msg_type = (uint32_t)prio_val;
        g_iv_msg_tmp.payload_bytes = (uint32_t)plen;
        for (k = 0U; k < plen; k++) {
            g_iv_msg_tmp.words[k / 8U] |= ((uint64_t)(unsigned char)g_op_payload[k]) << ((k % 8U) * 8U);
        }
        ok = (jana_ivshmem_send(&g_ivshmem_wire, dir, &g_iv_msg_tmp) == JANA_OK);
    } else if (strcmp(g_op_name, "ivshmem_recv") == 0) {
        jana_ivshmem_dir_t dir = (idx_val == 0U) ? JANA_IVSHMEM_DIR_RTOS_TO_LINUX : JANA_IVSHMEM_DIR_LINUX_TO_RTOS;
        ok = (jana_ivshmem_recv(&g_ivshmem_wire, dir, &g_iv_msg_tmp) == JANA_OK);
    } else {
        printf("{\"ok\": false, \"error\": \"Unsupported QUEUE_OP action\"}\n");
        return;
    }

    {
        const char *op_fn = "jana_posix_mq_send";
        if (strcmp(g_op_name, "mq_recv") == 0) {
            op_fn = "jana_posix_mq_receive";
        } else if (strcmp(g_op_name, "spsc_enqueue") == 0) {
            op_fn = "jana_spsc_enqueue";
        } else if (strcmp(g_op_name, "spsc_dequeue") == 0) {
            op_fn = "jana_spsc_dequeue";
        } else if (strcmp(g_op_name, "ivshmem_send") == 0) {
            op_fn = "jana_ivshmem_send";
        } else if (strcmp(g_op_name, "ivshmem_recv") == 0) {
            op_fn = "jana_ivshmem_recv";
        }
        (void)snprintf(g_tl_detail, sizeof(g_tl_detail), "%s idx=%u ok=%u", g_op_name, idx_val, ok ? 1U : 0U);
        push_timeline("QUEUE_OP", op_fn, g_tl_detail);
    }
    printf("{\"ok\": %s, \"queues\": ", ok ? "true" : "false");
    print_queues_object();
    printf("}\n");
}

static bool process_command_line(char *line)
{
    size_t len = strlen(line);
    while ((len > 0U) && ((line[len - 1U] == '\n') || (line[len - 1U] == '\r'))) {
        line[len - 1U] = '\0';
        len -= 1U;
    }
    if (len == 0U) {
        return true;
    }

    if (strcmp(line, "QUIT") == 0) {
        printf("{\"ok\": true, \"quit\": true}\n");
        return false;
    }
    if (strcmp(line, "STATUS") == 0) {
        print_status_json();
        return true;
    }
    if (strcmp(line, "PAUSE") == 0) {
        g_dbg_stopped = false;
        g_dbg_last_hit_bp = -1;
        g_dbg_last_hit_wp = -1;
        push_timeline("PAUSE", phase_func_name(g_dbg_phase), "execution paused");
        print_status_json();
        return true;
    }
    if ((strcmp(line, "STEP") == 0) || (strcmp(line, "STEP_OVER") == 0)) {
        execute_one_phase();
        print_status_json();
        return true;
    }
    if (strcmp(line, "STEP_INTO") == 0) {
        g_dbg_stopped = false;
        if (g_dbg_call_depth == 0U) {
            g_dbg_last_hit_bp = -1;
            g_dbg_last_hit_wp = -1;
            g_dbg_call_depth = 1U;
            sync_registers_for_phase();
            push_timeline("STEP_INTO", phase_inner_func_name(g_dbg_phase), "entered inner RTOS function");
        } else {
            execute_one_phase();
        }
        print_status_json();
        return true;
    }
    if (strcmp(line, "STEP_OUT") == 0) {
        g_dbg_stopped = false;
        if (g_dbg_call_depth > 0U) {
            g_dbg_last_hit_bp = -1;
            g_dbg_last_hit_wp = -1;
            g_dbg_call_depth = 0U;
            sync_registers_for_phase();
            push_timeline("STEP_OUT", phase_func_name(g_dbg_phase), "returned to caller frame");
        } else {
            execute_one_phase();
        }
        print_status_json();
        return true;
    }
    if (strcmp(line, "CONTINUE") == 0) {
        uint32_t s = 0U;
        for (s = 0U; s < 32U; s++) {
            execute_one_phase();
            if ((g_dbg_last_hit_bp > 0) || (g_dbg_last_hit_wp > 0)) {
                break;
            }
        }
        print_status_json();
        return true;
    }
    if (strcmp(line, "RESET") == 0) {
        init_rtos_state();
        print_status_json();
        return true;
    }
    if (strcmp(line, "STOP") == 0) {
        g_dbg_stopped = true;
        push_timeline("STOP", phase_func_name(g_dbg_phase), "debug session stopped");
        print_status_json();
        return true;
    }
    if (strcmp(line, "INSPECT") == 0) {
        print_inspect_json();
        return true;
    }
    if (strcmp(line, "THREADS") == 0) {
        printf("{\"ok\": true, \"backend\": \"native-rtos\", \"threads\": ");
        print_threads_object();
        printf("}\n");
        return true;
    }
    if (strcmp(line, "QUEUES") == 0) {
        printf("{\"ok\": true, \"backend\": \"native-rtos\", \"queues\": ");
        print_queues_object();
        printf("}\n");
        return true;
    }
    if (strncmp(line, "THREAD_OP ", 10) == 0) {
        handle_thread_op(line + 10);
        return true;
    }
    if (strncmp(line, "QUEUE_OP ", 9) == 0) {
        handle_queue_op(line + 9);
        return true;
    }
    if (strncmp(line, "WP_ADD ", 7) == 0) {
        handle_wp_add(line + 7);
        return true;
    }
    if (strncmp(line, "WP_DEL ", 7) == 0) {
        uint32_t id = (uint32_t)strtoul(line + 7, NULL, 10);
        uint32_t i = 0U;
        for (i = 0U; i < JANA_DBG_MAX_WPS; i++) {
            if (g_watchpoints[i].active && (g_watchpoints[i].id == id)) {
                g_watchpoints[i].active = false;
                if (g_dbg_last_hit_wp == (int32_t)id) {
                    g_dbg_last_hit_wp = -1;
                }
                printf("{\"ok\": true, \"watchpoints\": ");
                print_watchpoints_array();
                printf("}\n");
                return true;
            }
        }
        printf("{\"ok\": false, \"error\": \"Watchpoint ID not found\"}\n");
        return true;
    }
    if (strncmp(line, "WP_TOGGLE ", 10) == 0) {
        uint32_t id = (uint32_t)strtoul(line + 10, NULL, 10);
        uint32_t i = 0U;
        for (i = 0U; i < JANA_DBG_MAX_WPS; i++) {
            if (g_watchpoints[i].active && (g_watchpoints[i].id == id)) {
                g_watchpoints[i].enabled = !g_watchpoints[i].enabled;
                if ((!g_watchpoints[i].enabled) && (g_dbg_last_hit_wp == (int32_t)id)) {
                    g_dbg_last_hit_wp = -1;
                }
                printf("{\"ok\": true, \"watchpoints\": ");
                print_watchpoints_array();
                printf("}\n");
                return true;
            }
        }
        printf("{\"ok\": false, \"error\": \"Watchpoint ID not found\"}\n");
        return true;
    }
    if (strcmp(line, "WP_CLEAR") == 0) {
        uint32_t i = 0U;
        for (i = 0U; i < JANA_DBG_MAX_WPS; i++) {
            g_watchpoints[i].active = false;
        }
        g_dbg_last_hit_wp = -1;
        printf("{\"ok\": true, \"watchpoints\": []}\n");
        return true;
    }
    if (strcmp(line, "HM_STATUS") == 0) {
        print_hm_status_json(JANA_OK, JANA_HM_ACT_IGNORE);
        return true;
    }
    if (strcmp(line, "HM_RESET") == 0) {
        init_hm_only();
        print_hm_status_json(JANA_OK, JANA_HM_ACT_IGNORE);
        return true;
    }
    if (strncmp(line, "BP_ADD ", 7) == 0) {
        handle_bp_add(line + 7);
        return true;
    }
    if (strncmp(line, "BP_DEL ", 7) == 0) {
        uint32_t id = (uint32_t)strtoul(line + 7, NULL, 10);
        uint32_t i = 0U;
        for (i = 0U; i < JANA_DBG_MAX_BPS; i++) {
            if (g_breakpoints[i].active && (g_breakpoints[i].id == id)) {
                g_breakpoints[i].active = false;
                if (g_dbg_last_hit_bp == (int32_t)id) {
                    g_dbg_last_hit_bp = -1;
                }
                printf("{\"ok\": true, \"breakpoints\": ");
                print_breakpoints_array();
                printf("}\n");
                return true;
            }
        }
        printf("{\"ok\": false, \"error\": \"Breakpoint ID not found\"}\n");
        return true;
    }
    if (strncmp(line, "BP_TOGGLE ", 10) == 0) {
        uint32_t id = (uint32_t)strtoul(line + 10, NULL, 10);
        uint32_t i = 0U;
        for (i = 0U; i < JANA_DBG_MAX_BPS; i++) {
            if (g_breakpoints[i].active && (g_breakpoints[i].id == id)) {
                g_breakpoints[i].enabled = !g_breakpoints[i].enabled;
                if ((!g_breakpoints[i].enabled) && (g_dbg_last_hit_bp == (int32_t)id)) {
                    g_dbg_last_hit_bp = -1;
                }
                printf("{\"ok\": true, \"breakpoints\": ");
                print_breakpoints_array();
                printf("}\n");
                return true;
            }
        }
        printf("{\"ok\": false, \"error\": \"Breakpoint ID not found\"}\n");
        return true;
    }
    if (strcmp(line, "BP_CLEAR") == 0) {
        uint32_t i = 0U;
        for (i = 0U; i < JANA_DBG_MAX_BPS; i++) {
            g_breakpoints[i].active = false;
        }
        g_dbg_last_hit_bp = -1;
        printf("{\"ok\": true, \"breakpoints\": []}\n");
        return true;
    }
    if (strncmp(line, "WRITE ", 6) == 0) {
        (void)memset(g_expr_buf, 0, sizeof(g_expr_buf));
        (void)memset(g_val_buf, 0, sizeof(g_val_buf));
        if (sscanf(line + 6, "%159s %95s", g_expr_buf, g_val_buf) != 2) {
            printf("{\"ok\": false, \"error\": \"Usage: WRITE <expr> <value>\"}\n");
            return true;
        }
        handle_write_command(g_expr_buf, g_val_buf);
        return true;
    }
    if (strncmp(line, "MEM ", 4) == 0) {
        handle_mem_command(line + 4);
        return true;
    }
    if (strncmp(line, "HM_FAULT ", 9) == 0) {
        unsigned int pid = 0U;
        unsigned int fc = 0U;
        unsigned long long rip = 0ULL;
        unsigned long long errc = 0ULL;
        unsigned long long tick = 0ULL;
        uint32_t act = JANA_HM_ACT_IGNORE;
        jana_status_t st = JANA_OK;

        if (sscanf(line + 9, "%u %u %llx %llx %llu", &pid, &fc, &rip, &errc, &tick) != 5) {
            printf("{\"ok\": false, \"error\": \"Usage: HM_FAULT <part_id> <fault_class> <rip_hex> <err_hex> <tick>\"}\n");
            return true;
        }
        st = jana_hm_report_fault(&g_hm_state, (uint32_t)pid, (uint32_t)fc,
                                  (uint64_t)rip, (uint64_t)errc, (uint64_t)tick, &act);
        print_hm_status_json(st, act);
        return true;
    }
    if (strncmp(line, "HM_RECOVER ", 11) == 0) {
        unsigned int pid = 0U;
        jana_status_t st = JANA_OK;
        if (sscanf(line + 11, "%u", &pid) != 1) {
            printf("{\"ok\": false, \"error\": \"Usage: HM_RECOVER <part_id>\"}\n");
            return true;
        }
        st = jana_hm_recover_partition(&g_hm_state, (uint32_t)pid);
        print_hm_status_json(st, JANA_HM_ACT_IGNORE);
        return true;
    }
    if (strncmp(line, "HM_HB_FEED ", 11) == 0) {
        unsigned long long seq = 0ULL;
        jana_status_t st = JANA_OK;
        if (sscanf(line + 11, "%llu", &seq) != 1) {
            printf("{\"ok\": false, \"error\": \"Usage: HM_HB_FEED <seq>\"}\n");
            return true;
        }
        st = jana_hm_hb_feed(&g_hm_hb, (uint64_t)seq);
        print_hm_status_json(st, JANA_HM_ACT_IGNORE);
        return true;
    }
    if (strncmp(line, "HM_HB_TICK ", 11) == 0) {
        unsigned int pid = 1U;
        unsigned long long tick = 0ULL;
        uint32_t hb_st = 0U;
        jana_status_t st = JANA_OK;
        if (sscanf(line + 11, "%u %llu", &pid, &tick) != 2) {
            printf("{\"ok\": false, \"error\": \"Usage: HM_HB_TICK <linux_part_id> <tick>\"}\n");
            return true;
        }
        st = jana_hm_hb_tick(&g_hm_hb, &g_hm_state, (uint32_t)pid, (uint64_t)tick, &hb_st);
        print_hm_status_json(st, JANA_HM_ACT_IGNORE);
        return true;
    }

    printf("{\"ok\": false, \"error\": ");
    print_json_str("Unknown debug command");
    printf("}\n");
    return true;
}

int main(int argc, char **argv)
{
    init_rtos_state();

    if ((argc == 3) && (strcmp(argv[1], "--once") == 0)) {
        (void)snprintf(g_cmd_buf, sizeof(g_cmd_buf), "%s", argv[2]);
        (void)process_command_line(g_cmd_buf);
        (void)fflush(stdout);
        return 0;
    }

    while (fgets(g_cmd_buf, (int)sizeof(g_cmd_buf), stdin) != NULL) {
        bool keep_going = process_command_line(g_cmd_buf);
        (void)fflush(stdout);
        if (!keep_going) {
            break;
        }
    }

    return 0;
}
