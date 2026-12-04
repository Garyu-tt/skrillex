/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Private diagnostic; caller has already verified the observed CALL site. */
static void reference_indirect_operand(FILE *stream, const SkrMachine *map,
                                       const SkrX64MmuConfig *paging,
                                       const SkrX64SystemState *state) {
    const uint64_t base=state->registers[15];
    uint8_t target[8];
    fprintf(stream,"Entry indirect call: R15=0x%" PRIx64 " offset=0x48",base);
    if ((!state->cr3_loaded || state->cr3==paging->cr3) &&
        base && base<=UINT64_MAX-0x48 &&
        observe_span(map,paging,base+0x48,sizeof target,target))
        fprintf(stream," target=0x%" PRIx64,observed_le(target,sizeof target));
    else fputs(" target unavailable",stream);
    fputc('\n',stream);
}
