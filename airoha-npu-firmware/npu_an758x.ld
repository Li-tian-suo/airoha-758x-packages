/* SPDX-License-Identifier: MIT OR GPL-2.0-only */
/*
 * Deterministic Bare-Metal Linker Script for Airoha 6/8-Hart RV32IMAC OpenNPU
 */
OUTPUT_ARCH("riscv")
ENTRY(_npu_boot_entry)

MEMORY
{
    L2_ISRAM     (rwx) : ORIGIN = 0x1e800000, LENGTH = 384K
    SHARED_DSRAM (rw)  : ORIGIN = 0x1e900000, LENGTH = 64K
}

__stack_size_per_hart = 4096;
__max_harts = 8;

SECTIONS
{
    .text.boot 0x1e800000 : {
        KEEP(*(.text.boot))
    } > L2_ISRAM

    .text.hot : ALIGN(64) {
        *(.text.hot .text.hot.*)
    } > L2_ISRAM

    .text : ALIGN(16) {
        *(.text .text.*)
    } > L2_ISRAM

    .rodata : ALIGN(16) {
        *(.rodata .rodata.* .srodata .srodata.*)
    } > L2_ISRAM

    .data : ALIGN(64) {
        __global_pointer$ = . + 0x800;
        *(.sdata .sdata.* .data .data.*)
    } > L2_ISRAM

    .bss (NOLOAD) : ALIGN(64) {
        __bss_start = .;
        *(.sbss .sbss.* .bss .bss.* COMMON)
        . = ALIGN(64);
        __bss_end = .;
    } > L2_ISRAM

    .stacks (NOLOAD) : ALIGN(64) {
        __stacks_bottom = .;
        . = . + (__stack_size_per_hart * __max_harts);
        __stacks_top = .;
    } > L2_ISRAM

    .shared_dsram (NOLOAD) : ALIGN(64) {
        __shared_dsram_start = .;
        KEEP(*(.shared_dsram .shared_dsram.*))
        __shared_dsram_end = .;
    } > SHARED_DSRAM
}
