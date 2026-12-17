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
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "jana/ivshmem_ipc.h"

#define JANA_PEER_MSG_TYPE_DEFAULT 1U
#define JANA_PEER_BYTE_SHIFT       8U

static jana_ivshmem_msg_t g_msg;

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

static jana_ivshmem_wire_t *map_ivshmem_region(const char *path, bool create_if_missing, int *out_fd)
{
    int flags = O_RDWR | (create_if_missing ? O_CREAT : 0);
    int fd = open(path, flags, 0600);
    struct stat sb;
    size_t map_len = sizeof(jana_ivshmem_wire_t);
    void *addr = NULL;

    if (fd < 0) {
        fprintf(stderr, "open(%s) failed: %s\n", path, strerror(errno));
        return NULL;
    }

    if (fstat(fd, &sb) == 0) {
        if (S_ISREG(sb.st_mode) && ((size_t)sb.st_size < map_len)) {
            if (ftruncate(fd, (off_t)map_len) != 0) {
                fprintf(stderr, "ftruncate(%s) failed: %s\n", path, strerror(errno));
                (void)close(fd);
                return NULL;
            }
        }
    }

    addr = mmap(NULL, map_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (addr == MAP_FAILED) {
        fprintf(stderr, "mmap(%s) failed: %s\n", path, strerror(errno));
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

int main(int argc, char **argv)
{
    const char *dev_path = NULL;
    const char *mode = NULL;
    const char *text = "PING_FROM_LINUX";
    uint32_t msg_type = JANA_PEER_MSG_TYPE_DEFAULT;
    uint64_t seq = 1ULL;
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
            i += 2;
        } else if ((strcmp(argv[i], "--type") == 0) && ((i + 1) < argc)) {
            char *endp = NULL;
            unsigned long parsed_type = 0UL;
            errno = 0;
            parsed_type = strtoul(argv[i + 1], &endp, 0);
            if ((errno != 0) || (endp == argv[i + 1]) || (*endp != '\0') || (parsed_type > (unsigned long)UINT32_MAX)) {
                fprintf(stderr, "Invalid --type argument: %s\n", argv[i + 1]);
                return 2;
            }
            msg_type = (uint32_t)parsed_type;
            i += 2;
        } else if ((strcmp(argv[i], "--seq") == 0) && ((i + 1) < argc)) {
            char *endp = NULL;
            errno = 0;
            seq = strtoull(argv[i + 1], &endp, 0);
            if ((errno != 0) || (endp == argv[i + 1]) || (*endp != '\0')) {
                fprintf(stderr, "Invalid --seq argument: %s\n", argv[i + 1]);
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
                "Usage: %s --dev <uio_or_shm_file> --mode <init|handshake|send-linux|recv-linux|rtos-echo|status> [--create]\n",
                argv[0]);
        return 2;
    }

    wire = map_ivshmem_region(dev_path, create_file || (strcmp(mode, "init") == 0), &fd);
    if (wire == NULL) {
        return 1;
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
            wire->linux_ready = 1U;
            if (wire->linux_heartbeat < UINT64_MAX) {
                wire->linux_heartbeat += 1ULL;
            }
        }
        printf("{\"mode\": \"handshake\", \"status\": %u, \"rtos_ready\": %u, \"linux_ready\": %u, \"linux_hb\": %" PRIu64 "}\n",
               (unsigned int)st, wire->rtos_ready, wire->linux_ready, wire->linux_heartbeat);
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
        (void)snprintf(out_text, sizeof(out_text), "ACK:%s", in_text);
        pack_text_to_msg(out_text, g_msg.msg_type, g_msg.seq, &g_msg);
        (void)jana_ivshmem_pulse_heartbeat(wire);
        tx_st = jana_ivshmem_send(wire, JANA_IVSHMEM_DIR_RTOS_TO_LINUX, &g_msg);
        printf("{\"mode\": \"rtos-echo\", \"status\": %u, \"rtos_hb\": %" PRIu64 ", \"echo_text\": ",
               (unsigned int)tx_st, wire->rtos_heartbeat);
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
               wire->rtos_heartbeat, wire->linux_heartbeat,
               r2l, l2r);
        unmap_ivshmem_region(wire, fd);
        return (vst == JANA_OK) ? 0 : 1;
    }

    fprintf(stderr, "Unsupported mode: %s\n", mode);
    unmap_ivshmem_region(wire, fd);
    return 2;
}
