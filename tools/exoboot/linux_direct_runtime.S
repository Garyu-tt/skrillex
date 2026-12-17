/* SPDX-License-Identifier: GPL-3.0-or-later */

.equ MAILBOX_OFFSET, 0x1000
#ifdef SKR_LINUX_DIRECT16_ABI2
/* Keep the relocatable receiver independent of GCC's temporary filename. */
.file "linux_direct_runtime.S"
.equ REPORT_WORDS, 128
.equ PROGRESS_PADDING_WORD, 128
.equ PROGRESS_CLEAR_WORDS, 32
.equ RUNTIME_STATE_WORD, 336
.equ RUNTIME_CURRENT_EL_WORD, 337
.equ RUNTIME_EXCEPTION_WORD, 338
.equ RUNTIME_ESR_WORD, 339
.equ RUNTIME_ELR_WORD, 341
.equ RUNTIME_FAR_WORD, 343
.equ STOP_WORD, 368
/* Clear all telemetry and the COM1 ring, preserving words 160..335. */
.equ CLEAR_TAIL_WORDS, 1024 - RUNTIME_STATE_WORD
#else
.equ REPORT_WORDS, 87
.equ PROGRESS_PADDING_WORD, 87
.equ PROGRESS_CLEAR_WORDS, 9
.equ RUNTIME_STATE_WORD, 120
.equ RUNTIME_CURRENT_EL_WORD, 121
.equ RUNTIME_EXCEPTION_WORD, 122
.equ RUNTIME_ESR_WORD, 123
.equ RUNTIME_ELR_WORD, 125
.equ RUNTIME_FAR_WORD, 127
.equ STOP_WORD, 136
.equ CLEAR_TAIL_WORDS, 17
#endif
.equ RUNTIME_STATE_ENTRY, 1
.equ RUNTIME_STATE_EXCEPTION, 0x101

.section .entry, "ax"
.global _start
.type _start, %function
_start:
    adr x19, _start
    add x20, x19, #MAILBOX_OFFSET
    msr daifset, #15

    /* A previous slot attempt must never be mistaken for this generation. */
    mov x0, x20
    mov w1, #REPORT_WORDS
1:
    str wzr, [x0], #4
    subs w1, w1, #1
    b.ne 1b
#ifdef SKR_LINUX_DIRECT_PROGRESS
    /* Clear padding and the diagnostic journal before EL/vector/stack setup,
     * so an early exception cannot expose a previous attempt's record. */
    add x0, x20, #(PROGRESS_PADDING_WORD * 4)
    mov w1, #PROGRESS_CLEAR_WORDS
9:
    str wzr, [x0], #4
    subs w1, w1, #1
    b.ne 9b
#endif
    add x0, x20, #(RUNTIME_STATE_WORD * 4)
    mov w1, #CLEAR_TAIL_WORDS
8:
    str wzr, [x0], #4
    subs w1, w1, #1
    b.ne 8b
    mov w0, #RUNTIME_STATE_ENTRY
    str w0, [x20, #(RUNTIME_STATE_WORD * 4)]

    mrs x21, CurrentEL
    str w21, [x20, #(RUNTIME_CURRENT_EL_WORD * 4)]
    adr x22, vectors
    cmp x21, #12
    b.eq 3f
    cmp x21, #8
    b.eq 2f
    cmp x21, #4
    b.ne unsupported_el
    msr vbar_el1, x22
    mrs x23, cpacr_el1
    orr x23, x23, #0x300000
    msr cpacr_el1, x23
    b 4f
2:
    msr vbar_el2, x22
    mrs x23, cptr_el2
    bic x23, x23, #0x400
    msr cptr_el2, x23
    b 4f
3:
    msr vbar_el3, x22
    mrs x23, cptr_el3
    bic x23, x23, #0x400
    msr cptr_el3, x23
4:
    isb

    /* The binary has no loader: clear its own NOLOAD state explicitly. */
    adrp x0, __bss_start
    add x0, x0, :lo12:__bss_start
    adrp x1, __bss_end
    add x1, x1, :lo12:__bss_end
5:
    cmp x0, x1
    b.hs 6f
    str xzr, [x0], #8
    b 5b

    /* Fill the 4 KiB guard plus usable lease before selecting this stack. */
6:
    add x0, x19, #0x100, lsl #12
    add x1, x19, #0x1f0, lsl #12
    movz x2, #0xa5a5
    movk x2, #0xa5a5, lsl #16
    movk x2, #0xa5a5, lsl #32
    movk x2, #0xa5a5, lsl #48
7:
    stp x2, x2, [x0], #16
    cmp x0, x1
    b.lo 7b

    mov sp, x1
    mov x0, x19
    bl linux_direct_runtime_main
    dsb sy
    b halt

unsupported_el:
    mov w25, #RUNTIME_STATE_EXCEPTION
    str w25, [x20, #(RUNTIME_STATE_WORD * 4)]
    mov w25, #2
    str w25, [x20, #(RUNTIME_EXCEPTION_WORD * 4)]
    b runtime_terminal_stop

halt:
    wfe
    b halt
.size _start, . - _start

.section .vectors, "ax"
.balign 2048
.global vectors
vectors:
.rept 16
    b runtime_exception
    .balign 128
.endr

.section .text.runtime_exception, "ax"
.type runtime_exception, %function
runtime_exception:
    adr x19, _start
    add x20, x19, #MAILBOX_OFFSET
    mrs x21, CurrentEL
    cmp x21, #12
    b.eq 3f
    cmp x21, #8
    b.eq 2f
    mrs x22, esr_el1
    mrs x23, elr_el1
    mrs x24, far_el1
    b 4f
2:
    mrs x22, esr_el2
    mrs x23, elr_el2
    mrs x24, far_el2
    b 4f
3:
    mrs x22, esr_el3
    mrs x23, elr_el3
    mrs x24, far_el3
4:
    sub x23, x23, x19
    mov w25, #RUNTIME_STATE_EXCEPTION
    str w25, [x20, #(RUNTIME_STATE_WORD * 4)]
    mov w25, #1
    str w25, [x20, #(RUNTIME_EXCEPTION_WORD * 4)]
    str w22, [x20, #(RUNTIME_ESR_WORD * 4)]
    lsr x25, x22, #32
    str w25, [x20, #((RUNTIME_ESR_WORD + 1) * 4)]
    str w23, [x20, #(RUNTIME_ELR_WORD * 4)]
    lsr x25, x23, #32
    str w25, [x20, #((RUNTIME_ELR_WORD + 1) * 4)]
    str w24, [x20, #(RUNTIME_FAR_WORD * 4)]
    lsr x25, x24, #32
    str w25, [x20, #((RUNTIME_FAR_WORD + 1) * 4)]
    b runtime_terminal_stop
.size runtime_exception, . - runtime_exception

.type runtime_terminal_stop, %function
runtime_terminal_stop:
    /* Publish terminal telemetry, then the fixed host-owned stop word. */
#ifdef SKR_LINUX_DIRECT_CACHE_MMU
    /* The whole mailbox/STOP page is Normal Non-cacheable once the v3 MMU is
     * live and stores are uncached before that.  DSB is sufficient in both
     * cases; applying DC CVAC to the NC mapping is deliberately avoided. */
#else
    add x26, x20, #0x1c0
    dc cvac, x26
    add x26, x20, #0x200
    dc cvac, x26
#endif
    dsb sy
    movz w25, #0x5453
    movk w25, #0x504f, lsl #16
    str w25, [x20, #(STOP_WORD * 4)]
#ifndef SKR_LINUX_DIRECT_CACHE_MMU
    dc cvac, x26
#endif
    dsb sy
    b halt
.size runtime_terminal_stop, . - runtime_terminal_stop

.section .note.GNU-stack, "", %progbits
/* End of the freestanding entry object. */
