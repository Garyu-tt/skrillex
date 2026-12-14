/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Assemble architectural aliases independently of the emitter's bitfield
 * arithmetic. Order follows width, opcode, then count in scalar_literal_shifts. */
.cpu cortex-a57
.section .rodata
.p2align 2
.global skr_a57_shift_words
.hidden skr_a57_shift_words
.type skr_a57_shift_words, %object
skr_a57_shift_words:
.macro shifts op, dst, src, width
    .Lshift_group\@:
    .set count, 0
    .rept \width
        \op \dst, \src, #count
        .set count, count + 1
    .endr
    .if (. - .Lshift_group\@) != \width * 4
    .error "incomplete scalar shift oracle group"
    .endif
.endm
shifts lsl, w3, w1, 32
shifts lsr, w3, w1, 32
shifts asr, w3, w1, 32
shifts lsl, x3, x1, 64
shifts lsr, x3, x1, 64
shifts asr, x3, x1, 64
.size skr_a57_shift_words, .-skr_a57_shift_words
.if (. - skr_a57_shift_words) != 288 * 4
.error "incomplete scalar shift oracle"
.endif
.section .note.GNU-stack,"",%progbits
