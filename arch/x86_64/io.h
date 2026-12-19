/**
 * @file io.h
 * @brief Primitivas isoladas de I/O em portas x86_64.
 * @req HLR-SYS-004, HLR-SAFE-001, HLR-IPC-002
 * @llr LLR-VUART-001, LLR-IVSHMEM-001
 *
 * Desvio MISRA DEV-001: Uso isolado de __asm__ volatile para instruções inb/outb/inl/outl
 * sem equivalente em C11 padrão.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_ARCH_X86_64_IO_H
#define JANA_ARCH_X86_64_IO_H

#include <stdint.h>

static inline void jana_outb(uint16_t port, uint8_t value)
{
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t jana_inb(uint16_t port)
{
    uint8_t value = 0U;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void jana_outl(uint16_t port, uint32_t value)
{
    __asm__ volatile("outl %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint32_t jana_inl(uint16_t port)
{
    uint32_t value = 0U;
    __asm__ volatile("inl %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline uint32_t jana_mmio_read32(uint64_t phys_addr)
{
    uint32_t value = 0U;
    __asm__ volatile("movl (%1), %0" : "=r"(value) : "r"(phys_addr) : "memory");
    return value;
}

static inline void jana_mmio_write32(uint64_t phys_addr, uint32_t value)
{
    __asm__ volatile("movl %0, (%1)" : : "r"(value), "r"(phys_addr) : "memory");
}

static inline void jana_mmio_write64(uint64_t phys_addr, uint64_t value)
{
    __asm__ volatile("movq %0, (%1)" : : "r"(value), "r"(phys_addr) : "memory");
}

static inline void jana_mmio_write8(uint64_t phys_addr, uint8_t value)
{
    __asm__ volatile("movb %0, (%1)" : : "q"(value), "r"(phys_addr) : "memory");
}

#endif /* JANA_ARCH_X86_64_IO_H */
