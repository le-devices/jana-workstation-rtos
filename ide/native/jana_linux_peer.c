/**
 * @file jana_linux_peer.c
 * @brief Linux Service VM /dev/uioX IVSHMEM peer compatible with include/jana/ivshmem_ipc.h.
 * @req HLR-IDE-004, HLR-IPC-002, HLR-IPC-003
 * @llr LLR-IDE-008
 * SPDX-License-Identifier: Apache-2.0
 */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <sched.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "jana/ivshmem_ipc.h"

#define JANA_PEER_MSG_TYPE_DEFAULT   1U
#define JANA_PEER_BYTE_SHIFT         8U
#define JANA_BENCH_MAX_SAMPLES       16384U
#define JANA_BENCH_DEFAULT_SAMPLES   100U
#define JANA_BENCH_DEFAULT_TIMEOUTMS 5000U
#define JANA_BENCH_MAX_TIMEOUTMS     600000U
#define JANA_BENCH_MAX_POLL_US       1000000U
#define JANA_BENCH_MAX_WARMUP        1024U
#define JANA_BENCH_MAX_DRAIN         64U
#define JANA_BENCH_SPIN_PAUSE_LIMIT  64U
#define JANA_BENCH_MAX_CONSEC_TO     JANA_IVSHMEM_IPC_CAPACITY
#define JANA_UIO_MAP_MAX             16U
#define JANA_NS_PER_US               1000.0
#define JANA_NS_PER_MS               1000000ULL
#define JANA_NS_PER_SEC              1000000000ULL

static jana_ivshmem_msg_t g_msg;
static jana_ivshmem_msg_t g_rx_msg;
static uint64_t g_bench_samples_ns[JANA_BENCH_MAX_SAMPLES];
static char g_bench_first_err[192];

typedef struct {
    uint32_t samples;
    uint32_t warmup;
    uint32_t timeout_ms;
    uint32_t poll_us;
    uint32_t msg_type;
    uint64_t seq_start;
    const char *phase_tag;
} jana_bench_cfg_t;

typedef struct {
    uint32_t count;
    uint64_t min_ns;
    uint64_t p50_ns;
    uint64_t p95_ns;
    uint64_t p99_ns;
    uint64_t max_ns;
    uint64_t jitter_ns;
    double mean_ns;
} jana_bench_stats_t;

static void print_json_escaped(const char *s, size_t len)
{
    size_t i = 0U;
    putchar('"');
    for (i = 0U; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == 0U) {
            break;
        }
        if (c == '"') {
            fputs("\\\"", stdout);
        } else if (c == '\\') {
            fputs("\\\\", stdout);
        } else if (c == '\n') {
            fputs("\\n", stdout);
        } else if (c == '\r') {
            fputs("\\r", stdout);
        } else if (c < 0x20U) {
            printf("\\u%04x", (unsigned int)c);
        } else {
            putchar((int)c);
        }
    }
    putchar('"');
}

static void pack_text_to_msg(const char *text, uint32_t msg_type, uint64_t seq, jana_ivshmem_msg_t *msg)
{
    size_t len = strlen(text);
    size_t i = 0U;

    (void)memset(msg, 0, sizeof(*msg));
    if (len > JANA_IVSHMEM_IPC_MAX_BYTES) {
        len = JANA_IVSHMEM_IPC_MAX_BYTES;
    }
    msg->seq = seq;
    msg->msg_type = msg_type;
    msg->payload_bytes = (uint32_t)len;

    for (i = 0U; i < len; i++) {
        size_t word_idx = i / 8U;
        size_t byte_idx = i % 8U;
        uint64_t b = (uint64_t)(unsigned char)text[i];
        msg->words[word_idx] |= (b << (byte_idx * JANA_PEER_BYTE_SHIFT));
    }
}

static void unpack_msg_to_text(const jana_ivshmem_msg_t *msg, char *out, size_t cap)
{
    uint32_t len = msg->payload_bytes;
    uint32_t i = 0U;

    if (len > JANA_IVSHMEM_IPC_MAX_BYTES) {
        len = JANA_IVSHMEM_IPC_MAX_BYTES;
    }
    if ((size_t)len >= cap) {
        len = (uint32_t)(cap - 1U);
    }
    for (i = 0U; i < len; i++) {
        uint32_t word_idx = i / 8U;
        uint32_t byte_idx = i % 8U;
        uint64_t b = (msg->words[word_idx] >> (byte_idx * JANA_PEER_BYTE_SHIFT)) & 0xFFULL;
        out[i] = (char)(unsigned char)b;
    }
    out[len] = '\0';
}

static jana_ivshmem_wire_t *map_ivshmem_region(const char *path,
                                               bool create_if_missing,
                                               uint32_t uio_map,
                                               int *out_fd)
{
    int flags = O_RDWR | (create_if_missing ? O_CREAT : 0);
    int fd = open(path, flags, 0600);
    struct stat sb;
    size_t map_len = sizeof(jana_ivshmem_wire_t);
    off_t map_offset = 0;
    void *addr = NULL;

    if (fd < 0) {
        fprintf(stderr, "open(%s) failed: %s\n", path, strerror(errno));
        return NULL;
    }

    if (uio_map > 0U) {
        long page_sz = sysconf(_SC_PAGESIZE);
        if (page_sz <= 0L) {
            fprintf(stderr, "sysconf(_SC_PAGESIZE) failed\n");
            (void)close(fd);
            return NULL;
        }
        map_offset = (off_t)uio_map * (off_t)page_sz;
    }

    if (fstat(fd, &sb) == 0) {
        size_t req_len = (size_t)map_offset + map_len;
        if (S_ISREG(sb.st_mode) && ((sb.st_size < 0) || ((size_t)sb.st_size < req_len))) {
            if (ftruncate(fd, (off_t)req_len) != 0) {
                fprintf(stderr, "ftruncate(%s) failed: %s\n", path, strerror(errno));
                (void)close(fd);
                return NULL;
            }
        }
    }

    addr = mmap(NULL, map_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, map_offset);
    if (addr == MAP_FAILED) {
        fprintf(stderr, "mmap(%s, offset=%lld) failed: %s\n", path, (long long)map_offset, strerror(errno));
        (void)close(fd);
        return NULL;
    }

    *out_fd = fd;
    return (jana_ivshmem_wire_t *)addr;
}

static void unmap_ivshmem_region(jana_ivshmem_wire_t *wire, int fd)
{
    if (wire != NULL) {
        (void)munmap(wire, sizeof(*wire));
    }
    if (fd >= 0) {
        (void)close(fd);
    }
}

static bool parse_u64_strict(const char *s, int base, uint64_t *out)
{
    char *endp = NULL;
    unsigned long long parsed = 0ULL;

    if ((s == NULL) || (s[0] == '\0') || (out == NULL)) {
        return false;
    }
    if ((s[0] == '-') || (s[0] == '+') || (s[0] == ' ') || (s[0] == '\t')) {
        return false;
    }
    errno = 0;
    parsed = strtoull(s, &endp, base);
    if ((errno != 0) || (endp == s) || (*endp != '\0')) {
        return false;
    }
    *out = (uint64_t)parsed;
    return true;
}

static bool parse_u32_strict(const char *s, int base, uint32_t min_val, uint32_t max_val, uint32_t *out)
{
    uint64_t val = 0ULL;
    if (!parse_u64_strict(s, base, &val)) {
        return false;
    }
    if ((val < (uint64_t)min_val) || (val > (uint64_t)max_val)) {
        return false;
    }
    *out = (uint32_t)val;
    return true;
}

static uint64_t wire_load_u64(const uint64_t *ptr)
{
    return __atomic_load_n(ptr, __ATOMIC_ACQUIRE);
}

static void wire_store_u32(uint32_t *ptr, uint32_t val)
{
    __atomic_store_n(ptr, val, __ATOMIC_RELEASE);
}

static void wire_inc_u64(uint64_t *ptr)
{
    uint64_t cur = __atomic_load_n(ptr, __ATOMIC_RELAXED);
    if (cur < UINT64_MAX) {
        __atomic_store_n(ptr, cur + 1ULL, __ATOMIC_RELEASE);
    }
}

static int bench_clock_now_ns(uint64_t *out_ns, const char **out_clock_name)
{
    struct timespec ts;
    int rc = -1;

#ifdef CLOCK_MONOTONIC_RAW
    rc = clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    if (rc == 0) {
        if (out_clock_name != NULL) {
            *out_clock_name = "CLOCK_MONOTONIC_RAW";
        }
    } else
#endif
    {
        rc = clock_gettime(CLOCK_MONOTONIC, &ts);
        if ((rc == 0) && (out_clock_name != NULL)) {
            *out_clock_name = "CLOCK_MONOTONIC";
        }
    }

    if ((rc != 0) || (ts.tv_sec < 0) || (ts.tv_nsec < 0)) {
        return -1;
    }

    *out_ns = ((uint64_t)ts.tv_sec * JANA_NS_PER_SEC) + (uint64_t)ts.tv_nsec;
    return 0;
}

static void bench_cpu_pause(void)
{
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#else
    (void)sched_yield();
#endif
}

static void bench_sleep_us(uint32_t us)
{
    struct timespec req;
    req.tv_sec = (time_t)(us / 1000000U);
    req.tv_nsec = (long)((us % 1000000U) * 1000U);
    (void)nanosleep(&req, NULL);
}

static void bench_wait_poll(uint32_t poll_us, uint32_t spin_iter)
{
    if (poll_us > 0U) {
        bench_sleep_us(poll_us);
    } else if (spin_iter < JANA_BENCH_SPIN_PAUSE_LIMIT) {
        bench_cpu_pause();
    } else {
        (void)sched_yield();
    }
}

static void bench_sift_down(uint64_t *arr, uint32_t start, uint32_t end)
{
    uint32_t root = start;

    while (root < end) {
        uint32_t left = (2U * root) + 1U;
        uint32_t swap_idx = root;

        if (left >= end) {
            break;
        }
        if (arr[swap_idx] < arr[left]) {
            swap_idx = left;
        }
        if (((left + 1U) < end) && (arr[swap_idx] < arr[left + 1U])) {
            swap_idx = left + 1U;
        }
        if (swap_idx == root) {
            break;
        }
        {
            uint64_t tmp = arr[root];
            arr[root] = arr[swap_idx];
            arr[swap_idx] = tmp;
        }
        root = swap_idx;
    }
}

static void bench_heapsort_u64(uint64_t *arr, uint32_t n)
{
    uint32_t i = 0U;

    if (n < 2U) {
        return;
    }

    i = n / 2U;
    while (i > 0U) {
        i -= 1U;
        bench_sift_down(arr, i, n);
    }

    i = n - 1U;
    while (i > 0U) {
        uint64_t tmp = arr[0];
        arr[0] = arr[i];
        arr[i] = tmp;
        bench_sift_down(arr, 0U, i);
        i -= 1U;
    }
}

static uint64_t bench_percentile_ns(const uint64_t *sorted, uint32_t n, uint32_t pct)
{
    uint64_t num = 0ULL;
    uint64_t rank = 0ULL;
    uint32_t idx = 0U;

    if (n == 0U) {
        return 0ULL;
    }
    num = ((uint64_t)pct * (uint64_t)n) + 99ULL;
    rank = num / 100ULL;
    if (rank == 0ULL) {
        idx = 0U;
    } else if (rank >= (uint64_t)n) {
        idx = n - 1U;
    } else {
        idx = (uint32_t)(rank - 1ULL);
    }
    return sorted[idx];
}

static double bench_mean_ns(const uint64_t *sorted, uint32_t n)
{
    uint64_t mean_q = 0ULL;
    uint64_t mean_r = 0ULL;
    uint32_t i = 0U;

    if (n == 0U) {
        return 0.0;
    }
    for (i = 0U; i < n; i++) {
        uint64_t v = sorted[i];
        mean_q += v / (uint64_t)n;
        mean_r += v % (uint64_t)n;
        if (mean_r >= (uint64_t)n) {
            mean_q += mean_r / (uint64_t)n;
            mean_r = mean_r % (uint64_t)n;
        }
    }
    return (double)mean_q + ((double)mean_r / (double)n);
}

static void bench_compute_stats(uint64_t *samples, uint32_t n, jana_bench_stats_t *out)
{
    (void)memset(out, 0, sizeof(*out));
    out->count = n;
    if (n == 0U) {
        return;
    }
    bench_heapsort_u64(samples, n);
    out->min_ns = samples[0];
    out->p50_ns = bench_percentile_ns(samples, n, 50U);
    out->p95_ns = bench_percentile_ns(samples, n, 95U);
    out->p99_ns = bench_percentile_ns(samples, n, 99U);
    out->max_ns = samples[n - 1U];
    out->jitter_ns = out->max_ns - out->min_ns;
    out->mean_ns = bench_mean_ns(samples, n);
}

static void bench_record_err(const char *msg)
{
    if (g_bench_first_err[0] == '\0') {
        (void)snprintf(g_bench_first_err, sizeof(g_bench_first_err), "%s", msg);
    }
}

static bool bench_roundtrip_one(jana_ivshmem_wire_t *wire,
                                uint64_t seq,
                                uint32_t msg_type,
                                const char *payload,
                                uint64_t timeout_ns,
                                uint32_t poll_us,
                                uint32_t *drained_stale,
                                uint32_t *timeouts,
                                uint64_t *out_lat_ns,
                                const char **out_clock_name)
{
    char expected[JANA_IVSHMEM_IPC_MAX_BYTES + 1U];
    char decoded[JANA_IVSHMEM_IPC_MAX_BYTES + 1U];
    uint64_t t0 = 0ULL;
    uint64_t t1 = 0ULL;
    uint64_t now_ns = 0ULL;
    uint32_t spin = 0U;

    (void)memset(expected, 0, sizeof(expected));
    (void)memset(decoded, 0, sizeof(decoded));
    (void)snprintf(expected, sizeof(expected), "ACK:%.28s", payload);
    pack_text_to_msg(payload, msg_type, seq, &g_msg);

    if (bench_clock_now_ns(&t0, out_clock_name) != 0) {
        bench_record_err("clock_gettime failed");
        return false;
    }

    spin = 0U;
    for (;;) {
        jana_status_t st = jana_ivshmem_send(wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS, &g_msg);
        if (st == JANA_OK) {
            break;
        }
        if (st != JANA_ERR_OVERFLOW) {
            if (g_bench_first_err[0] == '\0') {
                (void)snprintf(g_bench_first_err, sizeof(g_bench_first_err),
                               "send failed seq=%" PRIu64 " status=%u", seq, (unsigned int)st);
            }
            return false;
        }
        if ((bench_clock_now_ns(&now_ns, NULL) == 0) && (now_ns >= t0) && ((now_ns - t0) >= timeout_ns)) {
            *timeouts += 1U;
            if (g_bench_first_err[0] == '\0') {
                (void)snprintf(g_bench_first_err, sizeof(g_bench_first_err),
                               "send overflow timeout seq=%" PRIu64, seq);
            }
            return false;
        }
        bench_wait_poll(poll_us, spin);
        if (spin < UINT32_MAX) {
            spin += 1U;
        }
    }

    spin = 0U;
    for (;;) {
        jana_status_t st = jana_ivshmem_recv(wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &g_rx_msg);
        if (st == JANA_OK) {
            if (g_rx_msg.seq == seq) {
                if (bench_clock_now_ns(&t1, NULL) != 0) {
                    bench_record_err("clock_gettime failed after recv");
                    return false;
                }
                unpack_msg_to_text(&g_rx_msg, decoded, sizeof(decoded));
                if ((g_rx_msg.msg_type != msg_type) || (strcmp(decoded, expected) != 0)) {
                    if (g_bench_first_err[0] == '\0') {
                        (void)snprintf(g_bench_first_err, sizeof(g_bench_first_err),
                                       "mismatch seq=%" PRIu64 " type=%u expected=%s got=%s",
                                       seq, g_rx_msg.msg_type, expected, decoded);
                    }
                    return false;
                }
                *out_lat_ns = (t1 >= t0) ? (t1 - t0) : 0ULL;
                return true;
            }
            *drained_stale += 1U;
            spin = 0U;
            continue;
        }
        if (st != JANA_ERR_EMPTY) {
            if (g_bench_first_err[0] == '\0') {
                (void)snprintf(g_bench_first_err, sizeof(g_bench_first_err),
                               "recv failed seq=%" PRIu64 " status=%u", seq, (unsigned int)st);
            }
            return false;
        }
        if ((bench_clock_now_ns(&now_ns, NULL) == 0) && (now_ns >= t0) && ((now_ns - t0) >= timeout_ns)) {
            *timeouts += 1U;
            if (g_bench_first_err[0] == '\0') {
                (void)snprintf(g_bench_first_err, sizeof(g_bench_first_err),
                               "recv timeout seq=%" PRIu64 " expected=%s", seq, expected);
            }
            return false;
        }
        bench_wait_poll(poll_us, spin);
        if (spin < UINT32_MAX) {
            spin += 1U;
        }
    }
}

static int run_bench_mode(jana_ivshmem_wire_t *wire, const jana_bench_cfg_t *cfg)
{
    jana_status_t vst = jana_ivshmem_wire_validate(wire);
    const char *clock_name = "CLOCK_MONOTONIC";
    uint64_t rtos_hb_before = 0ULL;
    uint64_t rtos_hb_after = 0ULL;
    uint64_t timeout_ns = (uint64_t)cfg->timeout_ms * JANA_NS_PER_MS;
    uint32_t drained_stale = 0U;
    uint32_t errors = 0U;
    uint32_t timeouts = 0U;
    uint32_t succeeded = 0U;
    uint32_t idx = 0U;
    uint64_t warm_base = 0ULL;
    bool aborted_early = false;
    jana_bench_stats_t stats;

    (void)memset(g_bench_first_err, 0, sizeof(g_bench_first_err));
    (void)memset(&stats, 0, sizeof(stats));

    {
        uint64_t probe_ns = 0ULL;
        (void)bench_clock_now_ns(&probe_ns, &clock_name);
    }

    if (vst != JANA_OK) {
        bench_record_err("IVSHMEM wire not initialized or invalid");
        printf("{\"mode\": \"bench\", \"status\": %u, \"zero_fork_exec\": true, \"clock\": \"%s\", \"phase\": ",
               (unsigned int)vst, clock_name);
        print_json_escaped(cfg->phase_tag, strlen(cfg->phase_tag));
        printf(", \"samples_requested\": %" PRIu32 ", \"samples_succeeded\": 0, \"warmup_samples\": %" PRIu32
               ", \"poll_us\": %" PRIu32 ", \"timeout_ms\": %" PRIu32
               ", \"drained_stale\": 0, \"errors\": 1, \"timeouts\": 0, \"aborted_early\": false, \"first_error\": ",
               cfg->samples, cfg->warmup, cfg->poll_us, cfg->timeout_ms);
        print_json_escaped(g_bench_first_err, sizeof(g_bench_first_err));
        printf(", \"rtos_hb_before\": 0, \"rtos_hb_after\": 0, \"rtos_hb_advanced\": false, "
               "\"latency_ns\": {\"count\": 0, \"min\": 0, \"p50\": 0, \"p95\": 0, \"p99\": 0, \"max\": 0, \"mean\": 0.000, \"jitter\": 0}, "
               "\"latency_us\": {\"count\": 0, \"min\": 0.000, \"p50\": 0.000, \"p95\": 0.000, \"p99\": 0.000, \"max\": 0.000, \"mean\": 0.000, \"jitter\": 0.000}}\n");
        return 1;
    }

    rtos_hb_before = wire_load_u64(&wire->rtos_heartbeat);
    wire_store_u32(&wire->linux_ready, 1U);
    wire_inc_u64(&wire->linux_heartbeat);

    for (idx = 0U; idx < JANA_BENCH_MAX_DRAIN; idx++) {
        if (jana_ivshmem_recv(wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &g_rx_msg) != JANA_OK) {
            break;
        }
        drained_stale += 1U;
    }

    /* Modular offset guarantees warmup seqs [warm_base, warm_base + warmup - 1] are
       strictly disjoint from measured seqs [seq_start, seq_start + samples - 1] mod 2^64. */
    warm_base = cfg->seq_start - (uint64_t)cfg->warmup - 1ULL;
    for (idx = 0U; idx < cfg->warmup; idx++) {
        char payload[JANA_IVSHMEM_IPC_MAX_BYTES + 1U];
        uint64_t dummy_ns = 0ULL;
        (void)memset(payload, 0, sizeof(payload));
        (void)snprintf(payload, sizeof(payload), "WARM_%04" PRIu32, idx);
        if (!bench_roundtrip_one(wire, warm_base + (uint64_t)idx, cfg->msg_type, payload,
                                 timeout_ns, cfg->poll_us, &drained_stale, &timeouts, &dummy_ns, &clock_name)) {
            errors += 1U;
            break;
        }
    }

    if (errors == 0U) {
        uint32_t consec_timeouts = 0U;
        for (idx = 0U; idx < cfg->samples; idx++) {
            char payload[JANA_IVSHMEM_IPC_MAX_BYTES + 1U];
            uint64_t lat_ns = 0ULL;
            uint64_t seq = cfg->seq_start + (uint64_t)idx;
            uint32_t to_before = timeouts;

            (void)memset(payload, 0, sizeof(payload));
            (void)snprintf(payload, sizeof(payload), "%.20s_%03" PRIu32, cfg->phase_tag, idx);

            if (bench_roundtrip_one(wire, seq, cfg->msg_type, payload,
                                    timeout_ns, cfg->poll_us, &drained_stale, &timeouts, &lat_ns, &clock_name)) {
                consec_timeouts = 0U;
                if (succeeded < JANA_BENCH_MAX_SAMPLES) {
                    g_bench_samples_ns[succeeded] = lat_ns;
                    succeeded += 1U;
                }
            } else {
                errors += 1U;
                if (timeouts > to_before) {
                    consec_timeouts += 1U;
                    if ((consec_timeouts >= JANA_BENCH_MAX_CONSEC_TO) && ((idx + 1U) < cfg->samples)) {
                        aborted_early = true;
                        break;
                    }
                } else {
                    consec_timeouts = 0U;
                }
            }
        }
    }

    rtos_hb_after = wire_load_u64(&wire->rtos_heartbeat);
    bench_compute_stats(g_bench_samples_ns, succeeded, &stats);

    {
        bool ok_all = (errors == 0U) && (succeeded == cfg->samples);
        bool hb_adv = (rtos_hb_after > rtos_hb_before);
        printf("{\"mode\": \"bench\", \"status\": %u, \"zero_fork_exec\": true, \"clock\": \"%s\", \"phase\": ",
               ok_all ? 0U : 1U, clock_name);
        print_json_escaped(cfg->phase_tag, strlen(cfg->phase_tag));
        printf(", \"samples_requested\": %" PRIu32 ", \"samples_succeeded\": %" PRIu32
               ", \"warmup_samples\": %" PRIu32 ", \"poll_us\": %" PRIu32 ", \"timeout_ms\": %" PRIu32
               ", \"drained_stale\": %" PRIu32 ", \"errors\": %" PRIu32 ", \"timeouts\": %" PRIu32
               ", \"aborted_early\": %s, \"first_error\": ",
               cfg->samples, succeeded, cfg->warmup, cfg->poll_us, cfg->timeout_ms,
               drained_stale, errors, timeouts, aborted_early ? "true" : "false");
        print_json_escaped(g_bench_first_err, sizeof(g_bench_first_err));
        printf(", \"rtos_hb_before\": %" PRIu64 ", \"rtos_hb_after\": %" PRIu64
               ", \"rtos_hb_advanced\": %s, "
               "\"latency_ns\": {\"count\": %" PRIu32 ", \"min\": %" PRIu64 ", \"p50\": %" PRIu64
               ", \"p95\": %" PRIu64 ", \"p99\": %" PRIu64 ", \"max\": %" PRIu64
               ", \"mean\": %.3f, \"jitter\": %" PRIu64 "}, "
               "\"latency_us\": {\"count\": %" PRIu32 ", \"min\": %.3f, \"p50\": %.3f"
               ", \"p95\": %.3f, \"p99\": %.3f, \"max\": %.3f, \"mean\": %.3f, \"jitter\": %.3f}}\n",
               rtos_hb_before, rtos_hb_after, hb_adv ? "true" : "false",
               stats.count, stats.min_ns, stats.p50_ns, stats.p95_ns, stats.p99_ns, stats.max_ns,
               stats.mean_ns, stats.jitter_ns,
               stats.count,
               (double)stats.min_ns / JANA_NS_PER_US,
               (double)stats.p50_ns / JANA_NS_PER_US,
               (double)stats.p95_ns / JANA_NS_PER_US,
               (double)stats.p99_ns / JANA_NS_PER_US,
               (double)stats.max_ns / JANA_NS_PER_US,
               stats.mean_ns / JANA_NS_PER_US,
               (double)stats.jitter_ns / JANA_NS_PER_US);
        return ok_all ? 0 : 1;
    }
}

static int run_rtos_echo_loop_mode(jana_ivshmem_wire_t *wire, uint32_t samples, uint32_t timeout_ms, uint32_t poll_us)
{
    char in_text[JANA_IVSHMEM_IPC_MAX_BYTES + 1U];
    char out_text[JANA_IVSHMEM_IPC_MAX_BYTES + 1U];
    uint64_t timeout_ns = (uint64_t)timeout_ms * JANA_NS_PER_MS;
    uint64_t wait_start_ns = 0ULL;
    uint64_t now_ns = 0ULL;
    uint32_t echoed = 0U;
    uint32_t spin = 0U;
    jana_status_t vst = jana_ivshmem_wire_validate(wire);

    if (vst != JANA_OK) {
        printf("{\"mode\": \"rtos-echo-loop\", \"status\": %u, \"echoed\": 0, \"rtos_hb\": 0}\n",
               (unsigned int)vst);
        return 1;
    }

    (void)bench_clock_now_ns(&wait_start_ns, NULL);

    while (echoed < samples) {
        jana_status_t rx_st = jana_ivshmem_recv(wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS, &g_msg);
        if (rx_st == JANA_OK) {
            jana_status_t tx_st = JANA_OK;
            (void)memset(in_text, 0, sizeof(in_text));
            (void)memset(out_text, 0, sizeof(out_text));
            unpack_msg_to_text(&g_msg, in_text, sizeof(in_text));
            (void)snprintf(out_text, sizeof(out_text), "ACK:%.28s", in_text);
            pack_text_to_msg(out_text, g_msg.msg_type, g_msg.seq, &g_msg);
            (void)jana_ivshmem_pulse_heartbeat(wire);
            {
                uint32_t tx_spin = 0U;
                uint64_t tx_start_ns = 0ULL;
                (void)bench_clock_now_ns(&tx_start_ns, NULL);
                for (;;) {
                    tx_st = jana_ivshmem_send(wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &g_msg);
                    if (tx_st == JANA_OK) {
                        break;
                    }
                    if (tx_st != JANA_ERR_OVERFLOW) {
                        printf("{\"mode\": \"rtos-echo-loop\", \"status\": %u, \"echoed\": %" PRIu32
                               ", \"rtos_hb\": %" PRIu64 "}\n",
                               (unsigned int)tx_st, echoed, wire_load_u64(&wire->rtos_heartbeat));
                        return 1;
                    }
                    if ((bench_clock_now_ns(&now_ns, NULL) == 0) && (now_ns >= tx_start_ns) &&
                        ((now_ns - tx_start_ns) >= timeout_ns)) {
                        printf("{\"mode\": \"rtos-echo-loop\", \"status\": %u, \"echoed\": %" PRIu32
                               ", \"samples_requested\": %" PRIu32 ", \"timeout\": true, \"rtos_hb\": %" PRIu64 "}\n",
                               (unsigned int)tx_st, echoed, samples, wire_load_u64(&wire->rtos_heartbeat));
                        return 1;
                    }
                    bench_wait_poll(poll_us, tx_spin);
                    if (tx_spin < UINT32_MAX) {
                        tx_spin += 1U;
                    }
                }
            }
            echoed += 1U;
            spin = 0U;
            (void)bench_clock_now_ns(&wait_start_ns, NULL);
            continue;
        }
        if (rx_st != JANA_ERR_EMPTY) {
            printf("{\"mode\": \"rtos-echo-loop\", \"status\": %u, \"echoed\": %" PRIu32
                   ", \"rtos_hb\": %" PRIu64 "}\n",
                   (unsigned int)rx_st, echoed, wire_load_u64(&wire->rtos_heartbeat));
            return 1;
        }
        if ((bench_clock_now_ns(&now_ns, NULL) == 0) && (now_ns >= wait_start_ns) &&
            ((now_ns - wait_start_ns) >= timeout_ns)) {
            printf("{\"mode\": \"rtos-echo-loop\", \"status\": 1, \"echoed\": %" PRIu32
                   ", \"samples_requested\": %" PRIu32 ", \"timeout\": true, \"rtos_hb\": %" PRIu64 "}\n",
                   echoed, samples, wire_load_u64(&wire->rtos_heartbeat));
            return 1;
        }
        bench_wait_poll(poll_us, spin);
        if (spin < UINT32_MAX) {
            spin += 1U;
        }
    }

    printf("{\"mode\": \"rtos-echo-loop\", \"status\": 0, \"echoed\": %" PRIu32
           ", \"samples_requested\": %" PRIu32 ", \"timeout\": false, \"rtos_hb\": %" PRIu64 "}\n",
           echoed, samples, wire_load_u64(&wire->rtos_heartbeat));
    return 0;
}

int main(int argc, char **argv)
{
    const char *dev_path = NULL;
    const char *mode = NULL;
    const char *text = "PING_FROM_LINUX";
    bool text_explicit = false;
    uint32_t msg_type = JANA_PEER_MSG_TYPE_DEFAULT;
    uint64_t seq = 1ULL;
    uint32_t samples = JANA_BENCH_DEFAULT_SAMPLES;
    uint32_t warmup = 0U;
    uint32_t timeout_ms = JANA_BENCH_DEFAULT_TIMEOUTMS;
    uint32_t poll_us = 0U;
    uint32_t uio_map = 0U;
    bool create_file = false;
    int i = 1;
    int fd = -1;
    jana_ivshmem_wire_t *wire = NULL;

    while (i < argc) {
        if ((strcmp(argv[i], "--dev") == 0) && ((i + 1) < argc)) {
            dev_path = argv[i + 1];
            i += 2;
        } else if ((strcmp(argv[i], "--mode") == 0) && ((i + 1) < argc)) {
            mode = argv[i + 1];
            i += 2;
        } else if ((strcmp(argv[i], "--text") == 0) && ((i + 1) < argc)) {
            text = argv[i + 1];
            text_explicit = true;
            i += 2;
        } else if ((strcmp(argv[i], "--type") == 0) && ((i + 1) < argc)) {
            if (!parse_u32_strict(argv[i + 1], 0, 0U, UINT32_MAX, &msg_type)) {
                fprintf(stderr, "Invalid --type argument: %s\n", argv[i + 1]);
                return 2;
            }
            i += 2;
        } else if ((strcmp(argv[i], "--seq") == 0) && ((i + 1) < argc)) {
            if (!parse_u64_strict(argv[i + 1], 0, &seq)) {
                fprintf(stderr, "Invalid --seq argument: %s\n", argv[i + 1]);
                return 2;
            }
            i += 2;
        } else if ((strcmp(argv[i], "--samples") == 0) && ((i + 1) < argc)) {
            if (!parse_u32_strict(argv[i + 1], 10, 1U, UINT32_MAX, &samples)) {
                fprintf(stderr, "Invalid --samples argument (must be >= 1): %s\n", argv[i + 1]);
                return 2;
            }
            i += 2;
        } else if ((strcmp(argv[i], "--warmup") == 0) && ((i + 1) < argc)) {
            if (!parse_u32_strict(argv[i + 1], 10, 0U, JANA_BENCH_MAX_WARMUP, &warmup)) {
                fprintf(stderr, "Invalid --warmup argument (must be 0..%u): %s\n",
                        JANA_BENCH_MAX_WARMUP, argv[i + 1]);
                return 2;
            }
            i += 2;
        } else if ((strcmp(argv[i], "--timeout-ms") == 0) && ((i + 1) < argc)) {
            if (!parse_u32_strict(argv[i + 1], 10, 1U, JANA_BENCH_MAX_TIMEOUTMS, &timeout_ms)) {
                fprintf(stderr, "Invalid --timeout-ms argument (must be 1..%u): %s\n",
                        JANA_BENCH_MAX_TIMEOUTMS, argv[i + 1]);
                return 2;
            }
            i += 2;
        } else if ((strcmp(argv[i], "--poll-us") == 0) && ((i + 1) < argc)) {
            if (!parse_u32_strict(argv[i + 1], 10, 0U, JANA_BENCH_MAX_POLL_US, &poll_us)) {
                fprintf(stderr, "Invalid --poll-us argument (must be 0..%u): %s\n",
                        JANA_BENCH_MAX_POLL_US, argv[i + 1]);
                return 2;
            }
            i += 2;
        } else if ((strcmp(argv[i], "--uio-map") == 0) && ((i + 1) < argc)) {
            if (!parse_u32_strict(argv[i + 1], 10, 0U, JANA_UIO_MAP_MAX, &uio_map)) {
                fprintf(stderr, "Invalid --uio-map argument (must be 0..%u): %s\n",
                        JANA_UIO_MAP_MAX, argv[i + 1]);
                return 2;
            }
            i += 2;
        } else if (strcmp(argv[i], "--create") == 0) {
            create_file = true;
            i += 1;
        } else {
            fprintf(stderr, "Unknown arg: %s\n", argv[i]);
            return 2;
        }
    }

    if ((dev_path == NULL) || (mode == NULL)) {
        fprintf(stderr,
                "Usage: %s --dev <uio_or_shm_file> --mode <init|handshake|send-linux|recv-linux|rtos-echo|rtos-echo-loop|status|bench> "
                "[--samples N] [--warmup W] [--timeout-ms MS] [--poll-us US] [--uio-map M] [--seq S] [--type T] [--text TAG] [--create]\n",
                argv[0]);
        return 2;
    }

    if ((strcmp(mode, "bench") == 0) && (samples > JANA_BENCH_MAX_SAMPLES)) {
        fprintf(stderr, "Invalid --samples argument for bench (must be 1..%u): %" PRIu32 "\n",
                JANA_BENCH_MAX_SAMPLES, samples);
        return 2;
    }

    wire = map_ivshmem_region(dev_path, create_file || (strcmp(mode, "init") == 0), uio_map, &fd);
    if (wire == NULL) {
        return 1;
    }

    if (strcmp(mode, "bench") == 0) {
        jana_bench_cfg_t cfg;
        int rc = 0;
        cfg.samples = samples;
        cfg.warmup = warmup;
        cfg.timeout_ms = timeout_ms;
        cfg.poll_us = poll_us;
        cfg.msg_type = msg_type;
        cfg.seq_start = seq;
        cfg.phase_tag = text_explicit ? text : "BENCH";
        rc = run_bench_mode(wire, &cfg);
        unmap_ivshmem_region(wire, fd);
        return rc;
    }

    if (strcmp(mode, "rtos-echo-loop") == 0) {
        int rc = run_rtos_echo_loop_mode(wire, samples, timeout_ms, poll_us);
        unmap_ivshmem_region(wire, fd);
        return rc;
    }

    if (strcmp(mode, "init") == 0) {
        jana_status_t st = jana_ivshmem_wire_init(wire);
        printf("{\"mode\": \"init\", \"status\": %u, \"magic\": \"0x%08x\", \"rtos_ready\": %u}\n",
               (unsigned int)st, wire->magic, wire->rtos_ready);
        unmap_ivshmem_region(wire, fd);
        return (st == JANA_OK) ? 0 : 1;
    }

    if (strcmp(mode, "handshake") == 0) {
        jana_status_t st = jana_ivshmem_wire_validate(wire);
        if (st == JANA_OK) {
            wire_store_u32(&wire->linux_ready, 1U);
            wire_inc_u64(&wire->linux_heartbeat);
        }
        printf("{\"mode\": \"handshake\", \"status\": %u, \"rtos_ready\": %u, \"linux_ready\": %u, \"linux_hb\": %" PRIu64 "}\n",
               (unsigned int)st, wire->rtos_ready, wire->linux_ready, wire_load_u64(&wire->linux_heartbeat));
        unmap_ivshmem_region(wire, fd);
        return (st == JANA_OK) ? 0 : 1;
    }

    if (strcmp(mode, "send-linux") == 0) {
        jana_status_t st = JANA_OK;
        pack_text_to_msg(text, msg_type, seq, &g_msg);
        st = jana_ivshmem_send(wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS, &g_msg);
        printf("{\"mode\": \"send-linux\", \"status\": %u, \"seq\": %" PRIu64 ", \"bytes\": %u}\n",
               (unsigned int)st, g_msg.seq, g_msg.payload_bytes);
        unmap_ivshmem_region(wire, fd);
        return (st == JANA_OK) ? 0 : 1;
    }

    if (strcmp(mode, "recv-linux") == 0) {
        char decoded[JANA_IVSHMEM_IPC_MAX_BYTES + 1U];
        jana_status_t st = jana_ivshmem_recv(wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &g_msg);
        (void)memset(decoded, 0, sizeof(decoded));
        if (st == JANA_OK) {
            unpack_msg_to_text(&g_msg, decoded, sizeof(decoded));
        }
        printf("{\"mode\": \"recv-linux\", \"status\": %u, \"seq\": %" PRIu64 ", \"msg_type\": %u, \"bytes\": %u, \"text\": ",
               (unsigned int)st, g_msg.seq, g_msg.msg_type, g_msg.payload_bytes);
        print_json_escaped(decoded, sizeof(decoded));
        printf("}\n");
        unmap_ivshmem_region(wire, fd);
        return (st == JANA_OK) ? 0 : 1;
    }

    if (strcmp(mode, "rtos-echo") == 0) {
        char in_text[JANA_IVSHMEM_IPC_MAX_BYTES + 1U];
        char out_text[JANA_IVSHMEM_IPC_MAX_BYTES + 1U];
        jana_status_t rx_st = jana_ivshmem_recv(wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS, &g_msg);
        jana_status_t tx_st = JANA_OK;
        (void)memset(in_text, 0, sizeof(in_text));
        (void)memset(out_text, 0, sizeof(out_text));
        if (rx_st != JANA_OK) {
            printf("{\"mode\": \"rtos-echo\", \"status\": %u}\n", (unsigned int)rx_st);
            unmap_ivshmem_region(wire, fd);
            return 1;
        }
        unpack_msg_to_text(&g_msg, in_text, sizeof(in_text));
        (void)snprintf(out_text, sizeof(out_text), "ACK:%.28s", in_text);
        pack_text_to_msg(out_text, g_msg.msg_type, g_msg.seq, &g_msg);
        (void)jana_ivshmem_pulse_heartbeat(wire);
        tx_st = jana_ivshmem_send(wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &g_msg);
        printf("{\"mode\": \"rtos-echo\", \"status\": %u, \"rtos_hb\": %" PRIu64 ", \"echo_text\": ",
               (unsigned int)tx_st, wire_load_u64(&wire->rtos_heartbeat));
        print_json_escaped(out_text, sizeof(out_text));
        printf("}\n");
        unmap_ivshmem_region(wire, fd);
        return (tx_st == JANA_OK) ? 0 : 1;
    }

    if (strcmp(mode, "status") == 0) {
        uint32_t r2l = 0U;
        uint32_t l2r = 0U;
        jana_status_t vst = jana_ivshmem_wire_validate(wire);
        (void)jana_ivshmem_ring_count(wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &r2l);
        (void)jana_ivshmem_ring_count(wire, JANA_IVSHMEM_DIR_LINUX_TO_RTOS, &l2r);
        printf("{\"mode\": \"status\", \"valid\": %s, \"rtos_ready\": %u, \"linux_ready\": %u, "
               "\"rtos_hb\": %" PRIu64 ", \"linux_hb\": %" PRIu64 ", \"r2l_count\": %u, \"l2r_count\": %u}\n",
               (vst == JANA_OK) ? "true" : "false",
               wire->rtos_ready, wire->linux_ready,
               wire_load_u64(&wire->rtos_heartbeat), wire_load_u64(&wire->linux_heartbeat),
               r2l, l2r);
        unmap_ivshmem_region(wire, fd);
        return (vst == JANA_OK) ? 0 : 1;
    }

    fprintf(stderr, "Unsupported mode: %s\n", mode);
    unmap_ivshmem_region(wire, fd);
    return 2;
}
