/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Linux host test only; the caller supplies an aligned, process-owned stack. */
.text
.p2align 2
.global skr_test_v2_on_stack
.type skr_test_v2_on_stack, %function
skr_test_v2_on_stack:
    stp x19, x30, [sp, #-16]!
    mov x19, sp
    mov sp, x0
    mov x0, x1
    mov x1, x2
    mov x2, x3
    mov x3, x4
    bl skr_exoboot_p0_witness_v2
    mov sp, x19
    ldp x19, x30, [sp], #16
    ret
.size skr_test_v2_on_stack, .-skr_test_v2_on_stack
.section .note.GNU-stack,"",%progbits
