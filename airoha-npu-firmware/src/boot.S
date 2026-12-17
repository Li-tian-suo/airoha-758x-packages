/* SPDX-License-Identifier: MIT OR GPL-2.0-only */
/*
 * Multi-Hart RV32IMAC Startup Vector for Airoha OpenNPU (Hart 0..7)
 */
    .section .text.boot, "ax", @progbits
    .global _npu_boot_entry
    .type   _npu_boot_entry, @function

_npu_boot_entry:
    /* Disable M-mode interrupts during early setup */
    csrci   mstatus, 0x8

    /* Setup global pointer */
    .option push
    .option norelax
    la      gp, __global_pointer$
    .option pop

    /* Read hardware thread ID (mhartid: 0..7) and assign dedicated 4KB stack */
    csrr    a0, mhartid
    la      t0, __stacks_top
    slli    t1, a0, 12              /* hart_id * 4096 */
    sub     sp, t0, t1

    /* Only Hart 0 zeroes .bss on cold boot */
    bnez    a0, .Ljump_main
    la      t0, __bss_start
    la      t1, __bss_end
.Lbss_loop:
    bgeu    t0, t1, .Ljump_main
    sw      zero, 0(t0)
    addi    t0, t0, 4
    j       .Lbss_loop

.Ljump_main:
    fence   rw, rw
    tail    npu_hart_main
    .size   _npu_boot_entry, . - _npu_boot_entry
