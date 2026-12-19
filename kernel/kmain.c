/**
 * @file kmain.c
 * @brief Ponto de entrada C do kernel JANA RTOS Workstation POSIX Multicore (Milestone 5).
 * @req HLR-SYS-001, HLR-SYS-002, HLR-SYS-006, HLR-SYS-007, HLR-TSP-SPACE-003, HLR-TSP-SPACE-004, HLR-TSP-SPACE-006, HLR-POSIX-001, HLR-POSIX-002, HLR-POSIX-003, HLR-POSIX-004, HLR-POSIX-005, HLR-TSP-TIME-006, HLR-MC-002, HLR-MC-003, HLR-MC-004, HLR-MC-005, HLR-IPC-002, HLR-IPC-003, HLR-IPC-004, HLR-SHELL-001, HLR-SHELL-003, HLR-SHELL-004, HLR-SHELL-005, HLR-SAFE-005, HLR-IO-001, HLR-IO-002, HLR-IO-003, HLR-PWR-001, HLR-PWR-002, HLR-PWR-003
 * @llr LLR-SCHED-006, LLR-HM-001, LLR-HM-002, LLR-HM-003, LLR-HM-004, LLR-PWR-001, LLR-PWR-002, LLR-PWR-003, LLR-IDT-001, LLR-IDT-002, LLR-SHELL-005, LLR-ARCH-003, LLR-ETH-001, LLR-ETH-002, LLR-ETH-003, LLR-VTDIO-001, LLR-VTDIO-002, LLR-NVME-001, LLR-NVME-002, LLR-NVME-003
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <fcntl.h>
#include <mqueue.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "cpu.h"
#include "idt.h"
#include "io.h"
#include "jana/hm.h"
#include "jana/ivshmem.h"
#include "jana/ivshmem_ipc.h"
#include "jana/live_elf_mailbox.h"
#include "jana/mc_sched.h"
#include "jana/net_eth.h"
#include "jana/nvme_raw.h"
#include "jana/power_mgr.h"
#include "jana/shell.h"
#include "jana/slot_loader.h"
#include "jana/space_part.h"
#include "jana/spsc_ring.h"
#include "jana/vtd_io.h"
#include "jana/vuart.h"
#include "smp.h"

#define JANA_SELFTEST_CORES   2U
#define JANA_SELFTEST_TICKS   12U
#define JANA_EXPECTED_FRAMES  2ULL
#define JANA_EXPECTED_MONO_NS 12000000LL
#define JANA_SHELL_CMD_COUNT  10U

void jana_kmain(void);

static const jana_mc_schedule_config_t g_mc_cfg = {
    .num_cores = JANA_SELFTEST_CORES,
    .num_global_partitions = 3U,
    .major_frame_ticks = 6U,
    .partition_owner_core = { 0U, 1U, 0U },
    .core_configs = {
        {
            .num_partitions = 3U,
            .num_windows = 2U,
            .major_frame_ticks = 6U,
            .windows = {
                { .partition_id = 0U, .duration_ticks = 4U },
                { .partition_id = 2U, .duration_ticks = 2U }
            }
        },
        {
            .num_partitions = 3U,
            .num_windows = 1U,
            .major_frame_ticks = 6U,
            .windows = {
                { .partition_id = 1U, .duration_ticks = 6U }
            }
        }
    }
};

static const jana_space_config_t g_space_cfg = {
    .num_partitions = 3U,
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
static jana_cpu_protections_t g_protections;
static jana_shell_parsed_t g_shell_parsed;
static jana_shell_telemetry_t g_shell_telem;
static char g_shell_out[JANA_SHELL_OUT_MAX];
static jana_ivshmem_device_t g_ivshmem_dev;
static jana_ivshmem_device_t g_ivshmem_pci_dev;
static jana_ivshmem_wire_t g_ivshmem_wire;
static jana_slot_table_t g_slot_table;
static jana_elf64_image_t g_elf_img;
static uint8_t g_raw_elf[192];
static jana_hm_config_t g_hm_cfg;
static jana_hm_state_t g_hm_state;
static jana_hm_hb_t g_hm_hb;
static jana_pwr_config_t g_pwr_cfg;
static jana_pwr_state_t g_pwr_state;
static jana_eth_state_t g_eth_state;
static jana_vtd_io_state_t g_vtd_io_state;
static jana_nvme_state_t g_nvme_state;
static jana_ivshmem_wire_t *g_ivshmem_live_wire = NULL;
static jana_live_elf_mailbox_t *g_ivshmem_live_mailbox = NULL;
#ifdef JANA_QEMU_LIVE_RUNTIME
#define JANA_LIVE_TIMELINE_SLOTS 16U
#define JANA_LIVE_TIMELINE_SHOW  8U

typedef struct {
    uint64_t tsc_delta;
    uint64_t hb_word;
    uint32_t slot_id;
    uint32_t steps;
    uint32_t yields;
    uint32_t preempts;
} jana_live_timeline_entry_t;

static jana_slot_ctx_t g_slot_ctx[JANA_LIVE_SLOT_COUNT];
static jana_elf64_image_t g_live_elf_img;
static char g_live_line[JANA_SHELL_LINE_MAX];
static uint64_t g_last_linux_hb_seen = 0ULL;
static jana_ivshmem_msg_t g_live_ipc_in;
static jana_ivshmem_msg_t g_live_ipc_out;
static jana_live_timeline_entry_t g_live_timeline[JANA_LIVE_TIMELINE_SLOTS];
static uint32_t g_live_timeline_write = 0U;
static uint32_t g_live_timeline_count = 0U;
#endif

static void jana_wr_le16(uint8_t *buf, uint32_t off, uint16_t val)
{
    buf[off] = (uint8_t)(val & 0xFFU);
    buf[off + 1U] = (uint8_t)((val >> 8U) & 0xFFU);
}

static void jana_wr_le32(uint8_t *buf, uint32_t off, uint32_t val)
{
    buf[off] = (uint8_t)(val & 0xFFU);
    buf[off + 1U] = (uint8_t)((val >> 8U) & 0xFFU);
    buf[off + 2U] = (uint8_t)((val >> 16U) & 0xFFU);
    buf[off + 3U] = (uint8_t)((val >> 24U) & 0xFFU);
}

static void jana_wr_le64(uint8_t *buf, uint32_t off, uint64_t val)
{
    jana_wr_le32(buf, off, (uint32_t)(val & 0xFFFFFFFFULL));
    jana_wr_le32(buf, off + 4U, (uint32_t)((val >> 32U) & 0xFFFFFFFFULL));
}

static void jana_build_test_elf64(uint8_t *buf, size_t len, uint64_t slot_base)
{
    size_t i = 0U;
    uint32_t p0 = JANA_ELF_EHDR_SIZE;
    uint32_t p1 = JANA_ELF_EHDR_SIZE + JANA_ELF_PHDR_SIZE;

    for (i = 0U; i < len; i++) {
        buf[i] = 0U;
    }

    jana_wr_le32(buf, 0U, JANA_ELF_MAGIC);
    buf[4U] = (uint8_t)JANA_ELF_CLASS64;
    buf[5U] = (uint8_t)JANA_ELF_DATA2LSB;
    buf[6U] = 1U;
    jana_wr_le16(buf, 16U, (uint16_t)JANA_ELF_ET_EXEC);
    jana_wr_le16(buf, 18U, (uint16_t)JANA_ELF_EM_X86_64);
    jana_wr_le32(buf, 20U, 1U);
    jana_wr_le64(buf, 24U, slot_base + 0x100ULL);
    jana_wr_le64(buf, 32U, (uint64_t)JANA_ELF_EHDR_SIZE);
    jana_wr_le16(buf, 52U, (uint16_t)JANA_ELF_EHDR_SIZE);
    jana_wr_le16(buf, 54U, (uint16_t)JANA_ELF_PHDR_SIZE);
    jana_wr_le16(buf, 56U, 2U);

    /* PHDR 0: RX code segment */
    jana_wr_le32(buf, p0 + 0U, JANA_ELF_PT_LOAD);
    jana_wr_le32(buf, p0 + 4U, JANA_ELF_PF_R | JANA_ELF_PF_X);
    jana_wr_le64(buf, p0 + 16U, slot_base);
    jana_wr_le64(buf, p0 + 32U, 0x1000ULL);
    jana_wr_le64(buf, p0 + 40U, 0x1000ULL);

    /* PHDR 1: RW data segment */
    jana_wr_le32(buf, p1 + 0U, JANA_ELF_PT_LOAD);
    jana_wr_le32(buf, p1 + 4U, JANA_ELF_PF_R | JANA_ELF_PF_W);
    jana_wr_le64(buf, p1 + 16U, slot_base + 0x10000ULL);
    jana_wr_le64(buf, p1 + 32U, 0x1000ULL);
    jana_wr_le64(buf, p1 + 40U, 0x2000ULL);
}

static void jana_kprint(const char *msg)
{
    size_t len = 0U;

    if (msg == NULL) {
        return;
    }

    while ((msg[len] != '\0') && (len < (size_t)JANA_POSIX_WRITE_MAX)) {
        len += 1U;
    }

    (void)write(STDOUT_FILENO, msg, len);
}

static size_t jana_kstrlen(const char *str)
{
    size_t len = 0U;

    if (str == NULL) {
        return 0U;
    }

    while ((str[len] != '\0') && (len < (size_t)JANA_SHELL_LINE_MAX)) {
        len += 1U;
    }

    return len;
}

static bool jana_test_hw_and_smp(void)
{
    uint64_t bsp_cr3 = 0ULL;
    uint32_t icr_hi = 0U;
    uint32_t icr_lo = 0U;

    jana_arch_enable_protections(&g_protections);
    if (!g_protections.wp_enabled ||
        !g_protections.nxe_enabled ||
        !g_protections.smep_enabled ||
        !g_protections.smap_enabled) {
        return false;
    }

    bsp_cr3 = jana_cpu_read_cr3();
    if (jana_smp_init_cores(JANA_SELFTEST_CORES, bsp_cr3) != JANA_OK) {
        return false;
    }
    if (!jana_smp_verify_alignment(JANA_SELFTEST_CORES)) {
        return false;
    }
    if ((jana_lapic_build_init_icr(1U, &icr_hi, &icr_lo) != JANA_OK) ||
        (jana_lapic_build_sipi_icr(1U, 0x08U, &icr_hi, &icr_lo) != JANA_OK) ||
        (jana_lapic_build_ipi_icr(1U, 0x30U, &icr_hi, &icr_lo) != JANA_OK)) {
        return false;
    }
    if (jana_smp_get_core_hw(0U) == NULL) {
        return false;
    }
    if (jana_smp_load_core_tables(0U) != JANA_OK) {
        return false;
    }

    jana_kprint("[JANA] HW WP=1 NXE=1 SMEP=1 SMAP=1 SMP=64B_ALIGNED GDT+TSS64=OK\n");
    return true;
}

static bool jana_test_space_and_spsc(void)
{
    uint64_t pte_rx = 0ULL;
    uint64_t pte_rw_nx = 0ULL;
    uint64_t pte_bad = 0ULL;
    uint64_t next_cr3 = 0ULL;
    bool scrub = false;
    bool cap_allowed = false;
    jana_ipc_msg_t tx_msg = {
        .src_core = 0U,
        .dst_core = 1U,
        .src_partition = 0U,
        .dst_partition = 1U,
        .tag = 0xAAU,
        .payload = 0x1234U
    };
    jana_ipc_msg_t rx_msg = { 0 };
    uint32_t ring_count = 0U;

    if (jana_space_make_pte(0x01000000ULL, false, true, true, &pte_rx) != JANA_OK) {
        return false;
    }
    if (jana_space_make_pte(0x01010000ULL, true, false, true, &pte_rw_nx) != JANA_OK) {
        return false;
    }
    if (jana_space_make_pte(0x01020000ULL, true, true, true, &pte_bad) != JANA_ERR_INVALID_ARG) {
        return false;
    }
    if (((pte_rx & JANA_PTE_NX) != 0ULL) || ((pte_rw_nx & JANA_PTE_NX) == 0ULL)) {
        return false;
    }

    if (jana_space_init(&g_space_state, &g_space_cfg) != JANA_OK) {
        return false;
    }
    if (jana_space_switch_partition(&g_space_state, 1U, &next_cr3, &scrub) != JANA_OK) {
        return false;
    }
    if (!scrub || (next_cr3 != g_space_cfg.partitions[1].pml4_phys_addr)) {
        return false;
    }
    jana_arch_scrub_and_flush_tlb(jana_cpu_read_cr3(), scrub);

    if (jana_space_check_ipc_cap(&g_space_state, 0U, 1U, JANA_CAP_WRITE, &cap_allowed) != JANA_OK) {
        return false;
    }
    if (!cap_allowed) {
        return false;
    }
    if (jana_space_check_ipc_cap(&g_space_state, 1U, 0U, JANA_CAP_WRITE, &cap_allowed) != JANA_OK) {
        return false;
    }
    if (cap_allowed) {
        return false;
    }

    if (jana_spsc_init(&g_spsc_ring, 0U, 1U) != JANA_OK) {
        return false;
    }
    if (jana_spsc_enqueue(&g_spsc_ring, &tx_msg) != JANA_OK) {
        return false;
    }
    if ((jana_spsc_count(&g_spsc_ring, &ring_count) != JANA_OK) || (ring_count != 1U)) {
        return false;
    }
    if (jana_spsc_dequeue(&g_spsc_ring, &rx_msg) != JANA_OK) {
        return false;
    }
    if ((rx_msg.tag != tx_msg.tag) || (rx_msg.payload != tx_msg.payload)) {
        return false;
    }
    if (jana_spsc_dequeue(&g_spsc_ring, &rx_msg) != JANA_ERR_EMPTY) {
        return false;
    }

    return true;
}

static bool jana_test_posix_threads_and_sync(void)
{
    pthread_attr_t attr_lo;
    pthread_attr_t attr_hi;
    struct sched_param sp = { .sched_priority = 0 };
    pthread_t tid_lo = 0U;
    pthread_t tid_hi = 0U;
    pthread_t tid_next = 0U;
    pthread_mutexattr_t mattr;
    pthread_mutex_t mtx = 0U;
    sem_t sem = 0U;
    uint32_t eff_prio = 0U;
    struct timespec sleep_req = { .tv_sec = 0, .tv_nsec = 500000LL };
    struct timespec sleep_rem = { .tv_sec = 0, .tv_nsec = 0 };

    if (jana_posix_pthread_reset(0U) != 0) {
        return false;
    }

    if ((pthread_attr_init(&attr_lo) != 0) || (pthread_attr_init(&attr_hi) != 0)) {
        return false;
    }
    sp.sched_priority = 4;
    if (pthread_attr_setschedparam(&attr_lo, &sp) != 0) {
        return false;
    }
    sp.sched_priority = 12;
    if (pthread_attr_setschedparam(&attr_hi, &sp) != 0) {
        return false;
    }

    if ((pthread_create(&tid_lo, &attr_lo, NULL, NULL) != 0) ||
        (pthread_create(&tid_hi, &attr_hi, NULL, NULL) != 0)) {
        return false;
    }

    if ((jana_posix_pthread_select_next(&tid_next) != 0) || (tid_next != tid_hi)) {
        return false;
    }

    if ((pthread_mutexattr_init(&mattr) != 0) ||
        (pthread_mutexattr_setprotocol(&mattr, (int)PTHREAD_PRIO_PROTECT) != 0) ||
        (pthread_mutexattr_setprioceiling(&mattr, 24) != 0) ||
        (pthread_mutex_init(&mtx, &mattr) != 0)) {
        return false;
    }

    if ((jana_posix_pthread_set_current(tid_lo) != 0) || (pthread_mutex_lock(&mtx) != 0)) {
        return false;
    }
    if ((jana_posix_pthread_get_effective_prio(tid_lo, &eff_prio) != 0) || (eff_prio != 24U)) {
        return false;
    }
    if ((jana_posix_pthread_select_next(&tid_next) != 0) || (tid_next != tid_lo)) {
        return false;
    }
    if (pthread_mutex_unlock(&mtx) != 0) {
        return false;
    }
    if ((jana_posix_pthread_get_effective_prio(tid_lo, &eff_prio) != 0) || (eff_prio != 4U)) {
        return false;
    }

    if ((sem_init(&sem, 0, 1U) != 0) ||
        (sem_post(&sem) != 0) ||
        (sem_trywait(&sem) != 0) ||
        (sem_trywait(&sem) != 0)) {
        return false;
    }

    if (clock_nanosleep(CLOCK_MONOTONIC, 0, &sleep_req, &sleep_rem) != 0) {
        return false;
    }
    if (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &sleep_rem, NULL) != 0) {
        return false;
    }

    return true;
}

static bool jana_test_ring3_shell(const struct timespec *now)
{
    static const char *const cmds[JANA_SHELL_CMD_COUNT] = {
        "help",
        "status",
        "cores",
        "clock",
        "sched",
        "memmap",
        "trace",
        "hm",
        "ipc",
        "power"
    };
    uint32_t i = 0U;

    g_shell_telem.num_cores = g_mc_sched.num_cores;
    g_shell_telem.num_partitions = g_mc_sched.num_global_partitions;
    g_shell_telem.major_frame_ticks = g_mc_sched.major_frame_ticks;
    g_shell_telem.core_active_partition[0] = g_mc_sched.core_states[0].active_partition_id;
    g_shell_telem.core_active_partition[1] = g_mc_sched.core_states[1].active_partition_id;
    g_shell_telem.core_major_frames[0] = g_mc_sched.core_states[0].major_frame_count;
    g_shell_telem.core_major_frames[1] = g_mc_sched.core_states[1].major_frame_count;
    for (i = 0U; i < g_space_cfg.num_partitions; i++) {
        g_shell_telem.part_pml4_phys[i] = g_space_cfg.partitions[i].pml4_phys_addr;
        g_shell_telem.part_code_base[i] = g_space_cfg.partitions[i].code_region.base_addr;
        g_shell_telem.part_data_base[i] = g_space_cfg.partitions[i].data_region.base_addr;
        g_shell_telem.hm_part_states[i] = g_hm_state.parts[i].state;
        g_shell_telem.hm_part_faults[i] = g_hm_state.parts[i].fault_count;
    }
    g_shell_telem.mono_sec = (int64_t)now->tv_sec;
    g_shell_telem.mono_nsec = now->tv_nsec;
    g_shell_telem.space_isolation_active = g_space_state.initialized;
    g_shell_telem.nxe_enabled = g_protections.nxe_enabled;
    g_shell_telem.smep_enabled = g_protections.smep_enabled;
    g_shell_telem.smap_enabled = g_protections.smap_enabled;
    g_shell_telem.trace_total = g_hm_state.trace.total_events;
    g_shell_telem.trace_count = g_hm_state.trace.count;
    if (g_hm_state.trace.count > 0U) {
        jana_hm_trace_entry_t last_tr = { 0 };
        if (jana_hm_trace_read(&g_hm_state.trace, g_hm_state.trace.count - 1U, &last_tr) == JANA_OK) {
            g_shell_telem.trace_last_tick = last_tr.tick;
            g_shell_telem.trace_last_part = last_tr.partition_id;
            g_shell_telem.trace_last_fault = last_tr.fault_class;
            g_shell_telem.trace_last_action = last_tr.action;
        }
    }
    g_shell_telem.hm_safe_mode = g_hm_state.safe_mode;
    g_shell_telem.hm_hb_state = g_hm_hb.state;
    g_shell_telem.ipc_cap_count = g_space_cfg.num_caps;
    g_shell_telem.ivshmem_present = g_ivshmem_dev.present;
    g_shell_telem.ivshmem_ipc_ready = (g_ivshmem_wire.rtos_ready == 1U);
    g_shell_telem.pwr_max_cstate = g_pwr_state.config.max_allowed_cstate;
    g_shell_telem.pwr_pstate_ratio = g_pwr_state.config.fixed_pstate_ratio;
    g_shell_telem.pwr_cat_active = g_pwr_state.config.cat_active;
    g_shell_telem.pwr_pstate_locked = g_pwr_state.config.fixed_pstate_locked;
    g_shell_telem.pwr_core_cstate[0] = g_pwr_state.cores[0].current_cstate;
    g_shell_telem.pwr_core_cstate[1] = g_pwr_state.cores[1].current_cstate;

    for (i = 0U; i < JANA_SHELL_CMD_COUNT; i++) {
        size_t cmd_len = jana_kstrlen(cmds[i]);
        size_t out_len = 0U;
        if (jana_shell_parse_line(cmds[i], cmd_len, &g_shell_parsed) != JANA_OK) {
            return false;
        }
        if (jana_shell_execute(&g_shell_parsed, &g_shell_telem,
                               g_shell_out, JANA_SHELL_OUT_MAX, &out_len) != JANA_OK) {
            return false;
        }
        if (out_len == 0U) {
            return false;
        }
        jana_kprint("[SHELL] ");
        jana_kprint(g_shell_out);
    }

    return true;
}

static bool jana_test_ivshmem_and_ipc(void)
{
    jana_ivshmem_pci_bars_t sim_bars = { 0 };
    jana_ivshmem_msg_t tx = { 0 };
    jana_ivshmem_msg_t rx = { 0 };
    struct mq_attr attr = { .mq_flags = 0, .mq_maxmsg = 4, .mq_msgsize = 16, .mq_curmsgs = 0 };
    uint64_t bar_phys = 0ULL;
    uint64_t bar_size = 0ULL;
    bool is64 = false;
    bool pci_present = false;
    int shm_fd = -1;
    void *mapped = NULL;
    volatile uint8_t *shm_bytes = NULL;
    mqd_t mqd = (mqd_t)-1;
    char mq_tx[8] = "M3_PING";
    char mq_rx[16] = { 0 };
    unsigned int mq_prio = 0U;
    ssize_t rbytes = 0;

    if (jana_ivshmem_probe_pci(&g_ivshmem_dev) != JANA_OK) {
        return false;
    }
    pci_present = g_ivshmem_dev.present;
    if (pci_present) {
        if (jana_ivshmem_validate_bars(&g_ivshmem_dev.bars) != JANA_OK) {
            return false;
        }
        g_ivshmem_pci_dev = g_ivshmem_dev;
    }

    if (jana_ivshmem_decode_bar_pair(0U, 0U, 0U, 0U, &bar_phys, &bar_size, &is64) != JANA_OK) {
        return false;
    }
    if (is64 || (bar_phys != 0ULL) || (bar_size != 0ULL)) {
        return false;
    }

    if (jana_ivshmem_decode_bar_pair(0x20000004U, 0x00000001U, 0xFFF0000CU, 0xFFFFFFFFU,
                                     &bar_phys, &bar_size, &is64) != JANA_OK) {
        return false;
    }
    if (!is64 || (bar_phys != 0x0000000120000000ULL) || (bar_size != 0x100000ULL)) {
        return false;
    }

    if (jana_ivshmem_decode_bar_pair(0xFEBC0000U, 0U, 0xFFFFFF00U, 0U,
                                     &bar_phys, &bar_size, &is64) != JANA_OK) {
        return false;
    }
    if (is64 || (bar_phys != 0xFEBC0000ULL) || (bar_size != 256ULL)) {
        return false;
    }

    sim_bars.bar0_phys = bar_phys;
    sim_bars.bar0_size = bar_size;
    sim_bars.bar2_phys = 0x20000000ULL;
    sim_bars.bar2_size = 0x00100000ULL;
    sim_bars.vendor_id = JANA_PCI_VENDOR_REDHAT;
    sim_bars.device_id = JANA_PCI_DEVICE_IVSHMEM;

    if (jana_ivshmem_init_from_bars(&g_ivshmem_dev, &sim_bars, 1U) != JANA_OK) {
        return false;
    }
    sim_bars.bar2_phys = bar_phys;
    if (jana_ivshmem_validate_bars(&sim_bars) != JANA_ERR_INVALID_ARG) {
        return false;
    }
    if (jana_ivshmem_build_doorbell(1U, 0U) != 0x00010000U) {
        return false;
    }

    if (jana_ivshmem_wire_init(&g_ivshmem_wire) != JANA_OK) {
        return false;
    }
    if (jana_ivshmem_wire_validate(&g_ivshmem_wire) != JANA_OK) {
        return false;
    }

    tx.seq = 1ULL;
    tx.msg_type = 0x31U;
    tx.payload_bytes = 16U;
    tx.words[0] = 0xCAFEBABE12345678ULL;
    tx.words[1] = 0x00000000DEADBEEFULL;

    if (jana_ivshmem_send(&g_ivshmem_wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &tx) != JANA_OK) {
        return false;
    }
    if (jana_ivshmem_recv(&g_ivshmem_wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &rx) != JANA_OK) {
        return false;
    }
    if ((rx.words[0] != tx.words[0]) || (rx.words[1] != tx.words[1])) {
        return false;
    }

    if (jana_ivshmem_send(&g_ivshmem_wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS, &tx) != JANA_OK) {
        return false;
    }
    if (jana_ivshmem_recv(&g_ivshmem_wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS, &rx) != JANA_OK) {
        return false;
    }
    if (jana_ivshmem_pulse_heartbeat(&g_ivshmem_wire) != JANA_OK) {
        return false;
    }

    if (jana_posix_ipc_reset() != 0) {
        return false;
    }
    shm_fd = shm_open("/hv_shm", O_CREAT | O_EXCL | O_RDWR, 0U);
    if (shm_fd < 0) {
        return false;
    }
    if (mmap(NULL, JANA_PAGE_SIZE, PROT_WRITE | PROT_EXEC, MAP_SHARED, shm_fd, 0) != MAP_FAILED) {
        return false;
    }
    mapped = mmap(NULL, JANA_PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
    if (mapped == MAP_FAILED) {
        return false;
    }
    shm_bytes = (volatile uint8_t *)mapped;
    shm_bytes[0] = 0x5AU;
    if (shm_bytes[0] != 0x5AU) {
        return false;
    }
    if ((munmap(mapped, JANA_PAGE_SIZE) != 0) || (close(shm_fd) != 0)) {
        return false;
    }

    mqd = mq_open("/hv_mq", O_CREAT | O_EXCL | O_RDWR, 0U, &attr);
    if (mqd < (mqd_t)0) {
        return false;
    }
    if (mq_send(mqd, mq_tx, 8U, 5U) != 0) {
        return false;
    }
    rbytes = mq_receive(mqd, mq_rx, sizeof(mq_rx), &mq_prio);
    if ((rbytes != 8) || (mq_prio != 5U) || (mq_rx[0] != 'M') || (mq_rx[6] != 'G')) {
        return false;
    }
    if (mq_close(mqd) != 0) {
        return false;
    }

    jana_kprint("[JANA] M3 ivshmem_probe=");
    jana_kprint(pci_present ? "PCI" : "FALLBACK");
    jana_kprint(" spsc_wire=OK shm_mq=OK\n");
    return true;
}

static bool jana_test_slot_loader_and_shell_m3(void)
{
    static const char *const m3_cmds[8] = {
        "mode",
        "app install 0",
        "mode maint",
        "app install 0",
        "app start 0",
        "app stop 0",
        "app uninstall 0",
        "mode op"
    };
    static const uint32_t expected_states[8] = {
        JANA_SLOT_EMPTY,
        JANA_SLOT_EMPTY,
        JANA_SLOT_EMPTY,
        JANA_SLOT_INSTALLED,
        JANA_SLOT_RUNNING,
        JANA_SLOT_INSTALLED,
        JANA_SLOT_EMPTY,
        JANA_SLOT_EMPTY
    };
    uint64_t tag = 0ULL;
    size_t raw_len = (size_t)JANA_ELF_EHDR_SIZE + (2U * (size_t)JANA_ELF_PHDR_SIZE);
    uint32_t i = 0U;

    if (jana_slot_table_init(&g_slot_table, 4U, JANA_MODE_OPERATIONAL) != JANA_OK) {
        return false;
    }

    jana_build_test_elf64(g_raw_elf, sizeof(g_raw_elf), JANA_SLOT_PHYS_START);
    if (jana_slot_parse_elf64(g_raw_elf, raw_len, 1ULL, &g_elf_img) != JANA_OK) {
        return false;
    }
    tag = jana_slot_compute_integrity(&g_elf_img);
    if (tag == 0ULL) {
        return false;
    }
    g_elf_img.integrity_tag = tag;

    if (jana_slot_install(&g_slot_table, 0U, &g_elf_img, JANA_CAP_READ) != JANA_ERR_DENIED) {
        return false;
    }

    for (i = 0U; i < 8U; i++) {
        size_t cmd_len = jana_kstrlen(m3_cmds[i]);
        size_t out_len = 0U;
        if (jana_shell_parse_line(m3_cmds[i], cmd_len, &g_shell_parsed) != JANA_OK) {
            return false;
        }
        if (jana_shell_dispatch(&g_shell_parsed, &g_slot_table, &g_elf_img,
                                &g_shell_telem, g_shell_out, JANA_SHELL_OUT_MAX,
                                &out_len) != JANA_OK) {
            return false;
        }
        if (out_len == 0U) {
            return false;
        }
        if (g_slot_table.slots[0].state != expected_states[i]) {
            return false;
        }
        if ((i == 1U) && ((g_shell_out[0] != 'e') || (g_shell_out[5] != 'd'))) {
            return false;
        }
        if ((i == 3U) && ((g_shell_out[0] != 'o') || (g_shell_out[1] != 'k'))) {
            return false;
        }
        jana_kprint("[SHELL-M3] ");
        jana_kprint(g_shell_out);
    }

    if ((g_slot_table.op_mode != JANA_MODE_OPERATIONAL) ||
        (g_slot_table.slots[0].state != JANA_SLOT_EMPTY) ||
        (!g_slot_table.slots[0].quiesced) ||
        (g_slot_table.slots[0].ipc_cap_mask != 0U) ||
        (g_slot_table.slots[0].scrub_count != 1U) ||
        (g_slot_table.backing[0].ram_words[0] != 0ULL) ||
        (g_slot_table.backing[0].pml4_entries[0] != 0ULL) ||
        (g_slot_table.backing[0].saved_regs[0] != 0ULL)) {
        return false;
    }

    jana_kprint("[JANA] M3 slot_loader=OK maint_gate=OK scrub_zero=OK\n");
    return true;
}

static bool jana_test_idt_hm_and_hb(void)
{
    uint32_t p = 0U;
    uint32_t f = 0U;
    uint32_t hb_st = 0U;
    jana_hm_trace_entry_t tr_e = { 0 };

    g_hm_cfg.num_partitions = 3U;
    for (p = 0U; p < 3U; p++) {
        for (f = 0U; f < JANA_HM_MAX_FAULT_CLASSES; f++) {
            g_hm_cfg.policies[p].actions[f] = JANA_HM_ACT_IGNORE;
        }
    }
    g_hm_cfg.policies[0].actions[JANA_HM_FAULT_UD] = JANA_HM_ACT_RESTART_PART;
    g_hm_cfg.policies[1].actions[JANA_HM_FAULT_GP] = JANA_HM_ACT_STOP_PART;
    g_hm_cfg.policies[2].actions[JANA_HM_FAULT_DF] = JANA_HM_ACT_SAFE_MODE;
    g_hm_cfg.policies[2].actions[JANA_HM_FAULT_LINUX_HB_LOSS] = JANA_HM_ACT_STOP_PART;

    if (jana_hm_init(&g_hm_state, &g_hm_cfg) != JANA_OK) {
        return false;
    }
    if (jana_idt_init(&g_hm_state, 0U) != JANA_OK) {
        return false;
    }

    /* Trigger genuine hardware #UD via ud2 -> IDT -> isr.S -> jana_idt_dispatch -> HM */
    jana_idt_arm_ud_selftest(true);
    jana_cpu_trigger_ud2_test();
    if (!jana_idt_ud_selftest_caught()) {
        return false;
    }
    if ((g_hm_state.parts[0].state != JANA_HM_STATE_RESTARTING) ||
        (g_hm_state.parts[0].fault_count != 1U) ||
        (g_hm_state.parts[1].fault_count != 0U) ||
        (g_hm_state.parts[2].fault_count != 0U) ||
        (g_hm_state.trace.count != 1U)) {
        return false;
    }
    if ((jana_hm_trace_read(&g_hm_state.trace, 0U, &tr_e) != JANA_OK) ||
        (tr_e.fault_class != JANA_HM_FAULT_UD)) {
        return false;
    }
    if (jana_hm_recover_partition(&g_hm_state, 0U) != JANA_OK) {
        return false;
    }
    if ((g_hm_state.parts[0].state != JANA_HM_STATE_HEALTHY) ||
        (g_hm_state.parts[0].restart_count != 1U)) {
        return false;
    }

    /* Non-blocking Linux Service VM Heartbeat timeout: ONLINE -> LOST -> SAFE_DEGRADED */
    if (jana_hm_hb_init(&g_hm_hb, 2U, 2U) != JANA_OK) {
        return false;
    }
    if (jana_hm_hb_feed(&g_hm_hb, 1ULL) != JANA_OK) {
        return false;
    }
    if ((jana_hm_hb_tick(&g_hm_hb, &g_hm_state, 2U, 10ULL, &hb_st) != JANA_OK) ||
        (hb_st != JANA_HB_ONLINE) ||
        (jana_hm_hb_tick(&g_hm_hb, &g_hm_state, 2U, 11ULL, &hb_st) != JANA_OK) ||
        (hb_st != JANA_HB_LOST) ||
        (jana_hm_hb_feed(&g_hm_hb, 2ULL) != JANA_OK) ||
        (g_hm_hb.state != JANA_HB_ONLINE)) {
        return false;
    }
    for (p = 0U; p < 4U; p++) {
        if (jana_hm_hb_tick(&g_hm_hb, &g_hm_state, 2U, 20ULL + (uint64_t)p, &hb_st) != JANA_OK) {
            return false;
        }
    }
    if ((hb_st != JANA_HB_SAFE_DEGRADED) ||
        (g_hm_state.parts[2].state != JANA_HM_STATE_STOPPED) ||
        (g_hm_state.parts[0].state != JANA_HM_STATE_HEALTHY) ||
        (g_hm_state.parts[1].state != JANA_HM_STATE_HEALTHY)) {
        return false;
    }

    jana_kprint("[JANA] M4 idt_lidt=OK ud2_hm_contain=OK recover=OK linux_hb=SAFE_DEGRADED\n");
    return true;
}

static void jana_pic_pit_setup_irq0_1khz(void)
{
    /* Remap 8259 PIC to vectors 0x20..0x2F and unmask only IRQ0 */
    jana_outb(0x0020U, 0x11U);
    jana_outb(0x00A0U, 0x11U);
    jana_outb(0x0021U, 0x20U);
    jana_outb(0x00A1U, 0x28U);
    jana_outb(0x0021U, 0x04U);
    jana_outb(0x00A1U, 0x02U);
    jana_outb(0x0021U, 0x01U);
    jana_outb(0x00A1U, 0x01U);
    jana_outb(0x0021U, 0xFEU);
    jana_outb(0x00A1U, 0xFFU);

    /* PIT channel 0 square wave at ~1000 Hz (divisor 1193 = 0x04A9) */
    jana_outb(0x0043U, 0x36U);
    jana_outb(0x0040U, 0xA9U);
    jana_outb(0x0040U, 0x04U);
}

static bool jana_test_power_mgr_and_halt(void)
{
    uint32_t cstate = 0U;
    uint32_t ticks_before = 0U;
    uint32_t ticks_after = 0U;

    g_pwr_cfg.states[0].state_id = JANA_PWR_C0;
    g_pwr_cfg.states[0].entry_latency_ns = 0ULL;
    g_pwr_cfg.states[0].exit_latency_ns = 0ULL;
    g_pwr_cfg.states[0].supported = true;
    g_pwr_cfg.states[0].preserves_cache = true;
    g_pwr_cfg.states[0].allowed_in_operational = true;

    g_pwr_cfg.states[1].state_id = JANA_PWR_C1;
    g_pwr_cfg.states[1].entry_latency_ns = 100ULL;
    g_pwr_cfg.states[1].exit_latency_ns = 200ULL;
    g_pwr_cfg.states[1].supported = true;
    g_pwr_cfg.states[1].preserves_cache = true;
    g_pwr_cfg.states[1].allowed_in_operational = true;

    g_pwr_cfg.states[2].state_id = JANA_PWR_C1E;
    g_pwr_cfg.states[2].entry_latency_ns = 500ULL;
    g_pwr_cfg.states[2].exit_latency_ns = 500ULL;
    g_pwr_cfg.states[2].supported = true;
    g_pwr_cfg.states[2].preserves_cache = true;
    g_pwr_cfg.states[2].allowed_in_operational = true;

    g_pwr_cfg.states[3].state_id = JANA_PWR_C2;
    g_pwr_cfg.states[3].entry_latency_ns = 5000ULL;
    g_pwr_cfg.states[3].exit_latency_ns = 5000ULL;
    g_pwr_cfg.states[3].supported = true;
    g_pwr_cfg.states[3].preserves_cache = false;
    g_pwr_cfg.states[3].allowed_in_operational = false;

    g_pwr_cfg.guard_band_ns = 100ULL;
    g_pwr_cfg.num_cores = JANA_SELFTEST_CORES;
    g_pwr_cfg.max_allowed_cstate = JANA_PWR_C2;
    g_pwr_cfg.fixed_pstate_ratio = 20U;
    g_pwr_cfg.cat_active = true;
    g_pwr_cfg.fixed_pstate_locked = true;

    if (jana_pwr_init(&g_pwr_state, &g_pwr_cfg, JANA_MODE_OPERATIONAL) != JANA_OK) {
        return false;
    }
    if (jana_pwr_set_policy(&g_pwr_state, JANA_PWR_C2, 100ULL, false) != JANA_ERR_DENIED) {
        return false;
    }
    if ((jana_pwr_select_cstate(&g_pwr_state, 0U, 200ULL, &cstate) != JANA_OK) ||
        (cstate != JANA_PWR_C0)) {
        return false;
    }
    if ((jana_pwr_select_cstate(&g_pwr_state, 0U, 400ULL, &cstate) != JANA_OK) ||
        (cstate != JANA_PWR_C1)) {
        return false;
    }
    if ((jana_pwr_select_cstate(&g_pwr_state, 0U, 50000ULL, &cstate) != JANA_OK) ||
        (cstate != JANA_PWR_C1E)) {
        return false;
    }
    if (g_pwr_state.cores[1].current_cstate != JANA_PWR_C0) {
        return false;
    }

    jana_cpu_pause();
    jana_pic_pit_setup_irq0_1khz();
    ticks_before = jana_idt_get_irq0_count();
    jana_cpu_sti();
    jana_cpu_halt_once();
    jana_cpu_cli();
    jana_outb(0x0021U, 0xFFU);
    ticks_after = jana_idt_get_irq0_count();
    if (ticks_after <= ticks_before) {
        return false;
    }
    if (jana_pwr_exit_idle(&g_pwr_state, 0U) != JANA_OK) {
        return false;
    }

    jana_kprint("[JANA] M4 power_mgr=OK op_lock=OK hlt_wakeup=OK\n");
    return true;
}

static bool jana_test_m5_ring3_hw_and_vtd_drivers(void)
{
    uint32_t lapic_ver = 0U;
    uint64_t user_rip = 0ULL;
    uint64_t user_rsp = 0ULL;
    static const jana_eth_vtd_config_t eth_cfg = {
        .bar0_mmio_phys = 0xFEBC0000ULL,
        .bar0_mmio_size = 0x00010000ULL,
        .dma_region_base = 0x10000000ULL,
        .dma_region_size = 0x00040000ULL,
        .qbv_cycle_ns = 1000000ULL,
        .qbv_gate_open_ns = 100000ULL,
        .qbv_gate_close_ns = 600000ULL,
        .partition_id = 1U,
        .partition_ring = JANA_RING3_USER,
        .iommu_domain_id = 10U,
        .pci_bdf = 0x0200U,
        .vendor_id = 0x8086U,
        .device_id = 0x15F2U,
        .msix_enabled = true,
        .tsn_ptp_enabled = true
    };
    static const jana_vtd_io_config_t vtd_cfg = {
        .allowlist = {
            { .endpoint_mask = 0x0FU, .vendor_id = 0x1234U, .product_id = 0x5678U }
        },
        .mmio_base_phys = 0xFEBD0000ULL,
        .mmio_size = 0x00010000ULL,
        .dma_base_phys = 0x11000000ULL,
        .dma_size = 0x00020000ULL,
        .partition_id = 2U,
        .partition_ring = JANA_RING3_USER,
        .iommu_domain_id = 11U,
        .num_allowed = 1U,
        .reserved_u32 = 0U,
        .dynamic_hotplug_disabled = true,
        .reserved0 = 0U,
        .reserved1 = 0U,
        .reserved2 = 0U
    };
    static const jana_nvme_vtd_config_t nvme_cfg = {
        .bar0_mmio_phys = 0xFEBE0000ULL,
        .bar0_mmio_size = 0x00010000ULL,
        .dma_base_phys = 0x12000000ULL,
        .dma_size = 0x00020000ULL,
        .lba_window_start = 1024ULL,
        .lba_window_count = 16ULL,
        .partition_id = 2U,
        .partition_ring = JANA_RING3_USER,
        .iommu_domain_id = 12U,
        .pci_bdf = 0x0400U,
        .is_secondary_controller = true,
        .dynamic_fs_disabled = true
    };
    jana_eth_payload_t eth_pl = { .words = { 0x1122334455667788ULL, 0xCAFEBABE00000001ULL, 0ULL, 0ULL } };
    jana_eth_payload_t eth_rx_pl = { 0 };
    jana_eth_desc_t eth_desc = { 0 };
    uint32_t allow_slot = 0U;
    jana_vtd_xfer_req_t xreq = {
        .dma_offset = 0ULL,
        .length_bytes = 64U,
        .endpoint_mask = 0x03U,
        .vendor_id = 0x1234U,
        .product_id = 0x5678U,
        .direction = JANA_VTD_DIR_IN,
        .valid = false,
        .reserved0 = 0U,
        .reserved1 = 0U
    };
    jana_vtd_xfer_req_t xdone = { 0 };
    uint64_t nv_lba = 0ULL;
    uint64_t nv_seq = 0ULL;
    jana_nvme_cqe_t nv_cqe = { 0 };
    jana_nvme_log_record_t nv_rec = { 0 };

    if (jana_arch_map_lapic_mmio(g_protections.nxe_enabled, &lapic_ver) != JANA_OK) {
        return false;
    }
    if (lapic_ver == 0U) {
        return false;
    }

    if (jana_arch_map_user_selftest_pages(g_protections.nxe_enabled, &user_rip, &user_rsp) != JANA_OK) {
        return false;
    }
    jana_idt_arm_ring3_selftest(true);
    if (!jana_arch_enter_ring3_selftest(user_rip, user_rsp)) {
        return false;
    }
    if (!jana_idt_ring3_selftest_passed()) {
        return false;
    }

    /* HLR-IO-001: Ring 3 Dedicated Critical Ethernet (TSN/PTP + fail-operational when Linux down) */
    if (jana_eth_init(&g_eth_state, &eth_cfg) != JANA_OK) {
        return false;
    }
    if (jana_eth_tx_enqueue(&g_eth_state, 50000ULL, 0ULL, 128U, 5U, &eth_pl) != JANA_ERR_DENIED) {
        return false;
    }
    if (jana_eth_set_linux_status(&g_eth_state, false) != JANA_OK) {
        return false;
    }
    if ((jana_eth_tx_enqueue(&g_eth_state, 200000ULL, 0ULL, 128U, 5U, &eth_pl) != JANA_OK) ||
        (jana_eth_tx_complete(&g_eth_state, &eth_desc) != JANA_OK) ||
        (eth_desc.seq != 1U)) {
        return false;
    }
    if ((jana_eth_rx_push(&g_eth_state, 250000ULL, 4096ULL, 128U, 5U, &eth_pl) != JANA_OK) ||
        (jana_eth_rx_poll(&g_eth_state, &eth_desc, &eth_rx_pl) != JANA_OK) ||
        (eth_rx_pl.words[0] != eth_pl.words[0])) {
        return false;
    }

    /* HLR-IO-002 (Optional): Ring 3 Restricted xHCI / VT-d Allowlist */
    if (jana_vtd_io_init(&g_vtd_io_state, &vtd_cfg) != JANA_OK) {
        return false;
    }
    if (jana_vtd_io_authorize_device(&g_vtd_io_state, 0x9999U, 0x1111U, 0x01U, &allow_slot) != JANA_ERR_DENIED) {
        return false;
    }
    if ((jana_vtd_io_authorize_device(&g_vtd_io_state, 0x1234U, 0x5678U, 0x03U, &allow_slot) != JANA_OK) ||
        (allow_slot != 0U) ||
        (g_vtd_io_state.rejected_hotplug_count != 1U)) {
        return false;
    }
    if ((jana_vtd_io_submit_xfer(&g_vtd_io_state, &xreq) != JANA_OK) ||
        (jana_vtd_io_complete_xfer(&g_vtd_io_state, &xdone) != JANA_OK) ||
        (xdone.length_bytes != 64U)) {
        return false;
    }

    /* HLR-SYS-007 (Optional): Ring 3 Secondary NVMe Raw-LBA Circular Log */
    if (jana_nvme_init(&g_nvme_state, &nvme_cfg) != JANA_OK) {
        return false;
    }
    if ((jana_nvme_append_log(&g_nvme_state, 0xAAAABBBBCCCCDDDDULL, 0x1111222233334444ULL,
                              0ULL, &nv_lba, &nv_seq) != JANA_OK) ||
        (nv_lba != 1024ULL) ||
        (nv_seq != 1ULL)) {
        return false;
    }
    if ((jana_nvme_complete_io(&g_nvme_state, &nv_cqe) != JANA_OK) ||
        (nv_cqe.lba != nv_lba) ||
        (nv_cqe.seq_tag != nv_seq)) {
        return false;
    }
    if ((jana_nvme_read_log_by_lba(&g_nvme_state, nv_lba, 0ULL, &nv_rec) != JANA_OK) ||
        (nv_rec.w0 != 0xAAAABBBBCCCCDDDDULL)) {
        return false;
    }
    if (jana_nvme_read_log_by_lba(&g_nvme_state, 2000ULL, 0ULL, &nv_rec) != JANA_ERR_INVALID_ARG) {
        return false;
    }

    jana_kprint("[JANA] M5 lapic_mmio=OK ring3_iretq_int80=OK r3_eth=OK r3_vtd_io=OK r3_nvme=OK\n");
    return true;
}

static bool jana_run_selftest(void)
{
    struct timespec res = { .tv_sec = 0, .tv_nsec = 0 };
    struct timespec now = { .tv_sec = 0, .tv_nsec = 0 };
    int prio_min = 0;
    int prio_max = 0;
    int64_t online_cores = 0LL;
    uint32_t tick = 0U;

    if (!jana_test_hw_and_smp()) {
        return false;
    }

    if (jana_posix_set_core_count(JANA_SELFTEST_CORES) != 0) {
        return false;
    }

    online_cores = sysconf(_SC_NPROCESSORS_ONLN);
    if (online_cores != (int64_t)JANA_SELFTEST_CORES) {
        return false;
    }

    if (jana_posix_system_clock_init(JANA_DEFAULT_TICK_NS) != 0) {
        return false;
    }

    if (clock_getres(CLOCK_MONOTONIC, &res) != 0) {
        return false;
    }

    prio_min = sched_get_priority_min(SCHED_FIFO);
    prio_max = sched_get_priority_max(SCHED_FIFO);
    if ((prio_min != JANA_SCHED_PRIO_MIN) || (prio_max != JANA_SCHED_PRIO_MAX)) {
        return false;
    }

    jana_kprint("[JANA] POSIX cores=");
    (void)jana_vuart_put_u32((uint32_t)online_cores);
    jana_kprint(" SCHED_FIFO prio=");
    (void)jana_vuart_put_u32((uint32_t)prio_min);
    jana_kprint("..");
    (void)jana_vuart_put_u32((uint32_t)prio_max);
    jana_kprint(" tick_res_ns=");
    (void)jana_vuart_put_u32((uint32_t)res.tv_nsec);
    jana_kprint("\n");

    if (jana_mc_sched_init(&g_mc_sched, &g_mc_cfg) != JANA_OK) {
        return false;
    }

    for (tick = 0U; tick < JANA_SELFTEST_TICKS; tick++) {
        uint32_t part_c0 = 0U;
        uint32_t part_c1 = 0U;
        bool sw_c0 = false;
        bool sw_c1 = false;

        if (jana_mc_sched_tick_core(&g_mc_sched, 0U, &part_c0, &sw_c0) != JANA_OK) {
            return false;
        }
        if (jana_mc_sched_tick_core(&g_mc_sched, 1U, &part_c1, &sw_c1) != JANA_OK) {
            return false;
        }
        if (part_c0 == part_c1) {
            return false;
        }
        if (jana_posix_system_clock_tick() != 0) {
            return false;
        }
    }

    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return false;
    }

    if ((g_mc_sched.core_states[0].major_frame_count != JANA_EXPECTED_FRAMES) ||
        (g_mc_sched.core_states[1].major_frame_count != JANA_EXPECTED_FRAMES) ||
        (now.tv_sec != 0) ||
        (now.tv_nsec != JANA_EXPECTED_MONO_NS)) {
        return false;
    }

    if (!jana_test_space_and_spsc()) {
        return false;
    }
    if (!jana_test_posix_threads_and_sync()) {
        return false;
    }
    if (!jana_test_ivshmem_and_ipc()) {
        return false;
    }
    g_shell_telem.num_cores = g_mc_sched.num_cores;
    g_shell_telem.num_partitions = g_mc_sched.num_global_partitions;
    g_shell_telem.major_frame_ticks = g_mc_sched.major_frame_ticks;
    g_shell_telem.mono_sec = (int64_t)now.tv_sec;
    g_shell_telem.mono_nsec = now.tv_nsec;
    if (!jana_test_slot_loader_and_shell_m3()) {
        return false;
    }
    if (!jana_test_idt_hm_and_hb()) {
        return false;
    }
    if (!jana_test_power_mgr_and_halt()) {
        return false;
    }
    if (!jana_test_m5_ring3_hw_and_vtd_drivers()) {
        return false;
    }
    if (!jana_test_ring3_shell(&now)) {
        return false;
    }

    {
        uint32_t online = jana_smp_boot_aps(JANA_SELFTEST_CORES);
        if (online >= 2U) {
            uint32_t rtag = 0U;
            uint32_t rpl = 0U;
            if ((jana_smp_spsc_roundtrip(0x10U, 0x12345678U, &rtag, &rpl) != JANA_OK) ||
                (rtag != 0x11U) ||
                (rpl != (0x12345678U ^ 0xA5A5A5A5U))) {
                return false;
            }
            jana_kprint("[JANA] M8 smp_ap_live=OK online_cores=");
            (void)jana_vuart_put_u32(online);
            jana_kprint(" spsc_rt=OK\n");
        } else {
            jana_kprint("[JANA] M8 smp_ap_live=SINGLE_CPU online_cores=1\n");
        }
    }

    if (g_ivshmem_pci_dev.present) {
        uint64_t bar2_va = 0ULL;
        if (jana_arch_map_ivshmem_bar2(g_ivshmem_pci_dev.bars.bar2_phys,
                                       g_ivshmem_pci_dev.bars.bar2_size,
                                       g_protections.nxe_enabled,
                                       &bar2_va) != JANA_OK) {
            return false;
        }
        g_ivshmem_live_wire = (jana_ivshmem_wire_t *)(uintptr_t)bar2_va;
        g_ivshmem_live_mailbox =
            (jana_live_elf_mailbox_t *)(uintptr_t)(bar2_va + JANA_LIVE_ELF_MAILBOX_OFFSET);
        if (jana_ivshmem_wire_validate(g_ivshmem_live_wire) != JANA_OK) {
            if (jana_ivshmem_wire_init(g_ivshmem_live_wire) != JANA_OK) {
                return false;
            }
        }
        jana_kprint("[JANA] M8 ivshmem_bar2=OK\n");
    }

    return true;
}

#ifdef JANA_QEMU_LIVE_RUNTIME
static void jana_live_zero_slot_ctx(jana_slot_ctx_t *ctx)
{
    uint8_t *p = (uint8_t *)ctx;
    size_t i = 0U;

    for (i = 0U; i < sizeof(*ctx); i++) {
        p[i] = 0U;
    }
}

static void jana_live_print_hex64(uint64_t val)
{
    static const char hex_digits[16] = {
        '0', '1', '2', '3', '4', '5', '6', '7',
        '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'
    };
    char buf[19];
    uint32_t i = 0U;

    buf[0] = '0';
    buf[1] = 'x';
    for (i = 0U; i < 16U; i++) {
        uint32_t shift = (15U - i) * 4U;
        buf[2U + i] = hex_digits[(val >> shift) & 0xFULL];
    }
    buf[18] = '\0';
    jana_kprint(buf);
}

static void jana_live_reset_hm(void)
{
    uint32_t p = 0U;
    uint32_t f = 0U;

    g_hm_cfg.num_partitions = JANA_LIVE_SLOT_COUNT;
    for (p = 0U; p < JANA_LIVE_SLOT_COUNT; p++) {
        for (f = 0U; f < JANA_HM_MAX_FAULT_CLASSES; f++) {
            g_hm_cfg.policies[p].actions[f] = JANA_HM_ACT_IGNORE;
        }
        g_hm_cfg.policies[p].actions[JANA_HM_FAULT_DE] = JANA_HM_ACT_STOP_PART;
        g_hm_cfg.policies[p].actions[JANA_HM_FAULT_UD] = JANA_HM_ACT_STOP_PART;
        g_hm_cfg.policies[p].actions[JANA_HM_FAULT_GP] = JANA_HM_ACT_STOP_PART;
        g_hm_cfg.policies[p].actions[JANA_HM_FAULT_PF] = JANA_HM_ACT_STOP_PART;
        g_hm_cfg.policies[p].actions[JANA_HM_FAULT_DF] = JANA_HM_ACT_SAFE_MODE;
    }
    (void)jana_hm_init(&g_hm_state, &g_hm_cfg);
    (void)jana_idt_init(&g_hm_state, 0U);
}

static void jana_live_refresh_telemetry(void)
{
    static jana_hm_trace_entry_t tr_last;
    uint32_t s = 0U;
    uint32_t tr_cnt = 0U;
    struct timespec now = { .tv_sec = 0, .tv_nsec = 0 };

    if (clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
        g_shell_telem.mono_sec = (int64_t)now.tv_sec;
        g_shell_telem.mono_nsec = now.tv_nsec;
    }
    g_shell_telem.num_cores = jana_smp_get_online_count();
    g_shell_telem.num_partitions = JANA_LIVE_SLOT_COUNT;
    g_shell_telem.op_mode = g_slot_table.op_mode;
    g_shell_telem.hm_safe_mode = g_hm_state.safe_mode;
    for (s = 0U; s < JANA_LIVE_SLOT_COUNT; s++) {
        g_shell_telem.slot_states[s] = g_slot_table.slots[s].state;
        g_shell_telem.hm_part_states[s] = g_hm_state.parts[s].state;
        g_shell_telem.hm_part_faults[s] = g_hm_state.parts[s].fault_count;
    }
    g_shell_telem.trace_total = g_hm_state.trace.total_events;
    tr_cnt = g_hm_state.trace.count;
    if (tr_cnt > JANA_TRACE_SLOTS) {
        tr_cnt = JANA_TRACE_SLOTS;
    }
    g_shell_telem.trace_count = tr_cnt;
    if ((tr_cnt > 0U) &&
        (jana_hm_trace_read(&g_hm_state.trace, tr_cnt - 1U, &tr_last) == JANA_OK)) {
        g_shell_telem.trace_last_part = tr_last.partition_id;
        g_shell_telem.trace_last_fault = tr_last.fault_class;
        g_shell_telem.trace_last_action = tr_last.action;
        g_shell_telem.trace_last_tick = tr_last.tick;
    } else {
        g_shell_telem.trace_last_part = 0U;
        g_shell_telem.trace_last_fault = 0U;
        g_shell_telem.trace_last_action = 0U;
        g_shell_telem.trace_last_tick = 0ULL;
    }
    for (s = 0U; s < g_mc_sched.num_cores; s++) {
        g_shell_telem.core_major_frames[s] = g_mc_sched.core_states[s].major_frame_count;
        g_shell_telem.core_active_partition[s] = g_mc_sched.core_states[s].active_partition_id;
    }
    if (g_ivshmem_live_wire != NULL) {
        uint32_t c_r2l = 0U;
        uint32_t c_l2r = 0U;
        g_shell_telem.ivshmem_present = true;
        g_shell_telem.ivshmem_ipc_ready = (jana_ivshmem_wire_validate(g_ivshmem_live_wire) == JANA_OK);
        if (jana_ivshmem_ring_count(g_ivshmem_live_wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &c_r2l) == JANA_OK) {
            g_shell_telem.ipc_rtos_to_linux_cnt = c_r2l;
        }
        if (jana_ivshmem_ring_count(g_ivshmem_live_wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS, &c_l2r) == JANA_OK) {
            g_shell_telem.ipc_linux_to_rtos_cnt = c_l2r;
        }
    }
}

static void jana_live_print_status_ext(void)
{
    uint32_t s = 0U;

    jana_kprint("live: smp_online=");
    (void)jana_vuart_put_u32(jana_smp_get_online_count());
    jana_kprint(" ap1_ticks=");
    (void)jana_vuart_put_u32(jana_smp_get_ap_ticks(1U));
    jana_kprint(" ivshmem=");
    jana_kprint((g_ivshmem_live_wire != NULL) ? "LIVE" : "OFF");
    jana_kprint(" slot0_steps=");
    (void)jana_vuart_put_u32(g_slot_ctx[0].run_steps);
    jana_kprint(" slot0_preempts=");
    (void)jana_vuart_put_u32(g_slot_ctx[0].preempt_count);
    jana_kprint(" slot0_yields=");
    (void)jana_vuart_put_u32(g_slot_ctx[0].yield_count);
    jana_kprint(" slot0_faults=");
    (void)jana_vuart_put_u32(g_slot_ctx[0].fault_count);
    jana_kprint(" slot0_hb=");
    jana_live_print_hex64(g_slot_ctx[0].last_heartbeat_word);
    jana_kprint("\n");

    for (s = 0U; s < JANA_LIVE_SLOT_COUNT; s++) {
        if ((g_slot_table.slots[s].state != JANA_SLOT_EMPTY) ||
            g_slot_ctx[s].faulted ||
            (g_slot_ctx[s].run_steps > 0U)) {
            jana_kprint("slot_live: id=");
            (void)jana_vuart_put_u32(s);
            jana_kprint(" state=");
            (void)jana_vuart_put_u32(g_slot_table.slots[s].state);
            jana_kprint(" steps=");
            (void)jana_vuart_put_u32(g_slot_ctx[s].run_steps);
            jana_kprint(" yields=");
            (void)jana_vuart_put_u32(g_slot_ctx[s].yield_count);
            jana_kprint(" preempts=");
            (void)jana_vuart_put_u32(g_slot_ctx[s].preempt_count);
            jana_kprint(" faults=");
            (void)jana_vuart_put_u32(g_slot_ctx[s].fault_count);
            jana_kprint(" faulted=");
            (void)jana_vuart_put_u32(g_slot_ctx[s].faulted ? 1U : 0U);
            jana_kprint(" exited=");
            (void)jana_vuart_put_u32(g_slot_ctx[s].exited ? 1U : 0U);
            jana_kprint(" hb=");
            jana_live_print_hex64(g_slot_ctx[s].last_heartbeat_word);
            jana_kprint("\n");
        }
    }
}

static void jana_live_timeline_push(uint32_t slot_id,
                                    const jana_slot_ctx_t *ctx,
                                    uint64_t tsc_delta)
{
    uint32_t idx = g_live_timeline_write;

    if (idx >= JANA_LIVE_TIMELINE_SLOTS) {
        idx = 0U;
    }
    g_live_timeline[idx].tsc_delta = tsc_delta;
    g_live_timeline[idx].hb_word = ctx->last_heartbeat_word;
    g_live_timeline[idx].slot_id = slot_id;
    g_live_timeline[idx].steps = ctx->run_steps;
    g_live_timeline[idx].yields = ctx->yield_count;
    g_live_timeline[idx].preempts = ctx->preempt_count;

    g_live_timeline_write = idx + 1U;
    if (g_live_timeline_write >= JANA_LIVE_TIMELINE_SLOTS) {
        g_live_timeline_write = 0U;
    }
    if (g_live_timeline_count < JANA_LIVE_TIMELINE_SLOTS) {
        g_live_timeline_count += 1U;
    }
}

static void jana_live_print_timeline(void)
{
    uint32_t to_show = g_live_timeline_count;
    uint32_t i = 0U;

    if (to_show > JANA_LIVE_TIMELINE_SHOW) {
        to_show = JANA_LIVE_TIMELINE_SHOW;
    }
    for (i = 0U; i < to_show; i++) {
        uint32_t back = to_show - i;
        uint32_t idx = (g_live_timeline_write + JANA_LIVE_TIMELINE_SLOTS - back) % JANA_LIVE_TIMELINE_SLOTS;
        const jana_live_timeline_entry_t *e = &g_live_timeline[idx];

        jana_kprint("rt_timeline: slot=");
        (void)jana_vuart_put_u32(e->slot_id);
        jana_kprint(" steps=");
        (void)jana_vuart_put_u32(e->steps);
        jana_kprint(" yields=");
        (void)jana_vuart_put_u32(e->yields);
        jana_kprint(" preempts=");
        (void)jana_vuart_put_u32(e->preempts);
        jana_kprint(" tsc_delta=");
        (void)jana_vuart_put_u32((uint32_t)(e->tsc_delta & 0xFFFFFFFFULL));
        jana_kprint(" hb=");
        jana_live_print_hex64(e->hb_word);
        jana_kprint("\n");
    }
}

static void jana_live_echo_pack_ack(const jana_ivshmem_msg_t *in_msg, jana_ivshmem_msg_t *out_msg)
{
    uint8_t raw[JANA_IVSHMEM_IPC_MAX_BYTES];
    uint32_t i = 0U;
    uint32_t out_len = 0U;
    uint32_t in_len = in_msg->payload_bytes;

    if (in_len > JANA_IVSHMEM_IPC_MAX_BYTES) {
        in_len = JANA_IVSHMEM_IPC_MAX_BYTES;
    }
    raw[0] = (uint8_t)'A';
    raw[1] = (uint8_t)'C';
    raw[2] = (uint8_t)'K';
    raw[3] = (uint8_t)':';
    out_len = 4U;
    for (i = 0U; (i < in_len) && (out_len < JANA_IVSHMEM_IPC_MAX_BYTES); i++) {
        uint32_t w = i / 8U;
        uint32_t b = (i % 8U) * 8U;
        raw[out_len] = (uint8_t)((in_msg->words[w] >> b) & 0xFFULL);
        out_len += 1U;
    }
    for (i = 0U; i < JANA_IVSHMEM_IPC_WORDS; i++) {
        out_msg->words[i] = 0ULL;
    }
    out_msg->seq = in_msg->seq;
    out_msg->msg_type = in_msg->msg_type;
    out_msg->payload_bytes = out_len;
    for (i = 0U; i < out_len; i++) {
        uint32_t w = i / 8U;
        uint32_t b = (i % 8U) * 8U;
        out_msg->words[w] |= ((uint64_t)raw[i] << b);
    }
}

static void jana_live_poll_ivshmem(void)
{
    if (g_ivshmem_live_wire == NULL) {
        return;
    }
    if (jana_ivshmem_wire_validate(g_ivshmem_live_wire) != JANA_OK) {
        return;
    }
    (void)jana_ivshmem_pulse_heartbeat(g_ivshmem_live_wire);
    if (g_ivshmem_live_wire->linux_heartbeat > g_last_linux_hb_seen) {
        g_last_linux_hb_seen = g_ivshmem_live_wire->linux_heartbeat;
        (void)jana_hm_hb_feed(&g_hm_hb, g_last_linux_hb_seen);
    }
    while (jana_ivshmem_recv(g_ivshmem_live_wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS,
                             &g_live_ipc_in) == JANA_OK) {
        jana_live_echo_pack_ack(&g_live_ipc_in, &g_live_ipc_out);
        (void)jana_ivshmem_send(g_ivshmem_live_wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX,
                                &g_live_ipc_out);
    }
}

static void jana_live_handle_command(const char *line, size_t line_len)
{
    size_t out_len = 0U;
    const jana_elf64_image_t *img_ptr = NULL;
    uint32_t slot_id = 0U;
    bool is_install = false;
    bool is_uninstall = false;
    bool has_mbox_elf = false;
    uint32_t mbox_elf_sz = 0U;

    jana_live_refresh_telemetry();
    if (jana_shell_parse_line(line, line_len, &g_shell_parsed) != JANA_OK) {
        jana_kprint("err: parse failed\n");
        return;
    }

    is_install = (g_shell_parsed.cmd_id == JANA_SHELL_CMD_APP) &&
                 (g_shell_parsed.subcmd == JANA_SHELL_SUB_APP_INSTALL) &&
                 g_shell_parsed.has_slot_arg;
    is_uninstall = (g_shell_parsed.cmd_id == JANA_SHELL_CMD_APP) &&
                   (g_shell_parsed.subcmd == JANA_SHELL_SUB_APP_UNINSTALL) &&
                   g_shell_parsed.has_slot_arg;
    slot_id = g_shell_parsed.target_slot;

    if (is_install && (g_ivshmem_live_mailbox != NULL) &&
        (g_ivshmem_live_mailbox->magic == JANA_LIVE_ELF_MAILBOX_MAGIC) &&
        (g_ivshmem_live_mailbox->ready == 1U) &&
        (g_ivshmem_live_mailbox->slot_id == slot_id) &&
        (g_ivshmem_live_mailbox->elf_size >= JANA_ELF_EHDR_SIZE) &&
        (g_ivshmem_live_mailbox->elf_size <= JANA_LIVE_ELF_MAX_BYTES)) {
        size_t hdr_len = (size_t)g_ivshmem_live_mailbox->elf_size;
        if (hdr_len > JANA_ELF_HDR_BUF_MAX) {
            hdr_len = JANA_ELF_HDR_BUF_MAX;
        }
        if (jana_slot_parse_elf64(&g_ivshmem_live_mailbox->elf_bytes[0], hdr_len,
                                  g_ivshmem_live_mailbox->integrity_tag,
                                  &g_live_elf_img) == JANA_OK) {
            img_ptr = &g_live_elf_img;
            has_mbox_elf = true;
            mbox_elf_sz = g_ivshmem_live_mailbox->elf_size;
        }
    }

    (void)jana_shell_dispatch(&g_shell_parsed, &g_slot_table, img_ptr,
                              &g_shell_telem, g_shell_out, sizeof(g_shell_out), &out_len);
    jana_kprint(g_shell_out);

    if (is_install && has_mbox_elf && (slot_id < JANA_LIVE_SLOT_COUNT) &&
        (g_slot_table.slots[slot_id].state == JANA_SLOT_INSTALLED)) {
        uint64_t pml4_phys = 0ULL;
        uint64_t entry_rip = 0ULL;
        uint64_t user_rsp = 0ULL;
        jana_live_zero_slot_ctx(&g_slot_ctx[slot_id]);
        if (jana_arch_slot_load_elf(slot_id,
                                    &g_ivshmem_live_mailbox->elf_bytes[0],
                                    (size_t)mbox_elf_sz,
                                    &g_live_elf_img,
                                    g_protections.nxe_enabled,
                                    &pml4_phys, &entry_rip, &user_rsp) == JANA_OK) {
            g_slot_ctx[slot_id].pml4_phys = pml4_phys;
            g_slot_ctx[slot_id].rip = entry_rip;
            g_slot_ctx[slot_id].rsp = user_rsp;
            g_slot_ctx[slot_id].rflags = 0x0202ULL;
            g_slot_ctx[slot_id].active = true;
            g_ivshmem_live_mailbox->ready = 0U;
            jana_kprint("live: slot_pml4_loaded=OK\n");
        } else {
            jana_kprint("live: slot_pml4_loaded=FAIL\n");
        }
    }

    if (is_uninstall && (slot_id < JANA_LIVE_SLOT_COUNT) &&
        (g_slot_table.slots[slot_id].state == JANA_SLOT_EMPTY)) {
        uint32_t k = 0U;
        bool all_empty = true;
        (void)jana_arch_slot_scrub(slot_id);
        jana_live_zero_slot_ctx(&g_slot_ctx[slot_id]);
        for (k = 0U; k < JANA_LIVE_SLOT_COUNT; k++) {
            if (g_slot_table.slots[k].state != JANA_SLOT_EMPTY) {
                all_empty = false;
                break;
            }
        }
        if (all_empty) {
            jana_live_reset_hm();
        }
        jana_kprint("live: slot_hw_scrubbed=OK\n");
    }

    if ((g_shell_parsed.cmd_id == JANA_SHELL_CMD_STATUS) ||
        (g_shell_parsed.cmd_id == JANA_SHELL_CMD_PS) ||
        (g_shell_parsed.cmd_id == JANA_SHELL_CMD_CORES)) {
        jana_live_print_status_ext();
    }
    if (g_shell_parsed.cmd_id == JANA_SHELL_CMD_TRACE) {
        jana_live_print_timeline();
    }
}

static void jana_live_runtime_loop(void)
{
    size_t line_pos = 0U;
    uint32_t loop_iter = 0U;
    uint32_t s = 0U;

    for (s = 0U; s < JANA_LIVE_SLOT_COUNT; s++) {
        jana_live_zero_slot_ctx(&g_slot_ctx[s]);
    }
    jana_live_reset_hm();
    jana_pic_pit_setup_irq0_1khz();
    jana_kprint("[JANA-LIVE] READY\njana> ");

    for (;;) {
        char ch = '\0';
        uint32_t rx_budget = 0U;

        for (rx_budget = 0U; (rx_budget < 64U) && jana_vuart_try_getc(&ch); rx_budget++) {
            if ((ch == '\n') || (ch == '\r')) {
                if (line_pos > 0U) {
                    g_live_line[line_pos] = '\0';
                    jana_live_handle_command(g_live_line, line_pos);
                    line_pos = 0U;
                    jana_kprint("jana> ");
                }
            } else if ((ch == '\b') || ((uint8_t)ch == 0x7FU)) {
                if (line_pos > 0U) {
                    line_pos -= 1U;
                }
            } else if (line_pos < (JANA_SHELL_LINE_MAX - 1U)) {
                g_live_line[line_pos] = ch;
                line_pos += 1U;
            }
        }

        jana_live_poll_ivshmem();

        for (s = 0U; s < JANA_LIVE_SLOT_COUNT; s++) {
            if ((g_slot_table.slots[s].state == JANA_SLOT_RUNNING) &&
                g_slot_ctx[s].active &&
                !g_slot_ctx[s].exited &&
                !g_slot_ctx[s].faulted) {
                struct timespec now = { .tv_sec = 0, .tv_nsec = 0 };
                uint64_t mono_ns = 0ULL;
                uint64_t t0 = 0ULL;
                uint64_t t1 = 0ULL;

                if (clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
                    mono_ns = ((uint64_t)now.tv_sec * 1000000000ULL) + (uint64_t)now.tv_nsec;
                }
                jana_idt_set_mono_ns(mono_ns);
                jana_idt_set_active_partition(s);
                jana_idt_set_slot_ctx(&g_slot_ctx[s], JANA_SLOT_RUN_QUANTUM_TICKS);
                t0 = jana_cpu_rdtsc();
                jana_arch_run_slot_quantum(&g_slot_ctx[s]);
                t1 = jana_cpu_rdtsc();
                jana_live_timeline_push(s, &g_slot_ctx[s], (t1 >= t0) ? (t1 - t0) : 0ULL);
                (void)jana_posix_system_clock_tick();
            }
        }

        loop_iter += 1U;
        if ((loop_iter & 0x0FFFU) == 0U) {
            uint32_t part_c0 = 0U;
            bool sw_c0 = false;
            (void)jana_mc_sched_tick_core(&g_mc_sched, 0U, &part_c0, &sw_c0);
            if (jana_smp_get_online_count() >= 2U) {
                uint32_t rt_tag = 0U;
                uint32_t rt_pl = 0U;
                (void)jana_smp_spsc_roundtrip(loop_iter, loop_iter, &rt_tag, &rt_pl);
            }
        }

        jana_cpu_pause();
    }
}
#endif

void jana_kmain(void)
{
    bool ok = false;

    (void)jana_vuart_init();
    jana_kprint("\n=== JANA RTOS Workstation (x86_64 Long Mode / Milestone 5) ===\n");

    ok = jana_run_selftest();
    if (ok) {
        jana_kprint("[JANA] SELFTEST PASS\n");
    } else {
        jana_kprint("[JANA] SELFTEST FAIL\n");
    }

#ifdef JANA_QEMU_TEST_EXIT
    jana_outb(0x00F4U, (uint8_t)(ok ? 0x00U : 0x01U));
#endif
#ifdef JANA_QEMU_LIVE_RUNTIME
    if (ok) {
        jana_live_runtime_loop();
    }
#endif
}
