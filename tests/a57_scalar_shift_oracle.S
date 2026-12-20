/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Assemble architectural aliases independently of the emitter's bitfield
 * arithmetic. Order follows width, opcode, then count in scalar_literal_shifts. */
.cpu cortex-a57
.section .rodata
.global skr_a57_shift_words
.hidden skr_a57_shift_words
.type skr_a57_shift_words, %object
skr_a57_shift_words:
.macro shifts op, dst, src, width
    .set count, 0
    .rept \width
        \op \dst, \src, #count
        .set count, count + 1
    .endr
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
.global skr_a57_shift_high_words
.hidden skr_a57_shift_high_words
.type skr_a57_shift_high_words, %object
skr_a57_shift_high_words:
shifts lsl, w17, w15, 32
shifts lsr, w17, w15, 32
shifts asr, w17, w15, 32
shifts lsl, x17, x15, 64
shifts lsr, x17, x15, 64
shifts asr, x17, x15, 64
.size skr_a57_shift_high_words, .-skr_a57_shift_high_words
.if (. - skr_a57_shift_high_words) != 288 * 4
.error "incomplete high-register scalar shift oracle"
.endif
.section .note.GNU-stack,"",%progbits
