/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Standalone QEMU virt diagnostic. Never part of a Switch image. */
.section .text
.global _start
_start:
    adr x0, _start
    add x0, x0, #0x1000
    mrs x1, CurrentEL
    str x1, [x0]
    mrs x1, midr_el1
    str x1, [x0, #8]
    mrs x1, id_aa64mmfr0_el1
    str x1, [x0, #16]
    mrs x1, S3_1_C15_C2_1
    str x1, [x0, #24]
    orr x2, x1, #0x40
    str x2, [x0, #32]
    msr S3_1_C15_C2_1, x2
    isb
    mrs x3, S3_1_C15_C2_1
    str x3, [x0, #40]
    msr S3_1_C15_C2_1, x1
    isb
    mrs x3, S3_1_C15_C2_1
    str x3, [x0, #48]
    movz w1, #0x5453
    movk w1, #0x504f, lsl #16
    dsb sy
    str w1, [x0, #544]
    dsb sy
1:  wfe
    b 1b
