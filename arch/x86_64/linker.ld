/*
 * JANA RTOS - Linker Script ELF64 x86_64 com separação estrita W^X
 * Rastreabilidade: HLR-SYS-001, HLR-SYS-003, HLR-TSP-SPACE-002, LLR-BOOT-002, LLR-BOOT-003
 * SPDX-License-Identifier: Apache-2.0
 */
OUTPUT_FORMAT(elf64-x86-64)
OUTPUT_ARCH(i386:x86-64)
ENTRY(_start32)

PHDRS
{
    text   PT_LOAD FLAGS(5); /* PF_R | PF_X */
    rodata PT_LOAD FLAGS(4); /* PF_R */
    data   PT_LOAD FLAGS(6); /* PF_R | PF_W */
    note   PT_NOTE FLAGS(4); /* PF_R */
}

SECTIONS
{
    . = 0x00100000;

    .text ALIGN(0x1000) : {
        KEEP(*(.multiboot))
        KEEP(*(.text.boot))
        *(.text .text.*)
    } :text

    .rodata ALIGN(0x1000) : {
        *(.rodata.boot)
        *(.rodata .rodata.*)
    } :rodata

    .note.pvh ALIGN(4) : {
        KEEP(*(.note.pvh))
    } :rodata :note

    .data ALIGN(0x1000) : {
        *(.data .data.*)
    } :data

    .boot_tables ALIGN(0x1000) (NOLOAD) : {
        *(.boot_tables)
    } :data

    .bss ALIGN(0x1000) (NOLOAD) : {
        __bss_start = .;
        *(COMMON)
        *(.bss .bss.*)
        __bss_end = .;
    } :data

    /DISCARD/ : {
        *(.eh_frame*)
        *(.comment)
    }
}
