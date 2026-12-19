/**
 * @file live_elf_mailbox.h
 * @brief Mailbox estático sobre IVSHMEM BAR2 (offset 0x2000) para carga ao vivo de ELF64 em slots Ring 3 (M8).
 * @req HLR-SHELL-003, HLR-SHELL-005, HLR-IPC-002, HLR-IPC-003, HLR-IDE-004
 * @llr LLR-SLOT-001, LLR-IVSHMEM-003, LLR-IDE-007
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_LIVE_ELF_MAILBOX_H
#define JANA_LIVE_ELF_MAILBOX_H

#include <stdint.h>

#define JANA_LIVE_ELF_MAILBOX_OFFSET 0x2000U
#define JANA_LIVE_ELF_MAILBOX_MAGIC  0x4A454C46U
#define JANA_LIVE_ELF_MAX_BYTES      16384U

typedef struct {
    uint64_t integrity_tag;
    uint32_t magic;
    uint32_t slot_id;
    uint32_t elf_size;
    uint32_t ready;
    uint8_t elf_bytes[JANA_LIVE_ELF_MAX_BYTES];
} jana_live_elf_mailbox_t;

#endif /* JANA_LIVE_ELF_MAILBOX_H */
