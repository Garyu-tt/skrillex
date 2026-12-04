/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "skrillex/x64_run.h"

/* Deterministic stand-in for the read-only observer, not a paging test. */
static unsigned reads;
static int observe_span(const SkrMachine *map, const SkrX64MmuConfig *paging,
                        uint64_t linear, size_t size, uint8_t *out) {
    (void)map; (void)paging;
    ++reads;
    assert(size==8 && out);
    if (linear!=0x1248) return 0;
    const uint8_t bytes[]={0x78,0x56,0x34,0x12,0xef,0xcd,0xab,0x90};
    memcpy(out,bytes,sizeof bytes);
    return 1;
}
static uint64_t observed_le(const uint8_t *bytes, unsigned size) {
    uint64_t value=0;
    for (unsigned i=0;i<size;++i) value|=(uint64_t)bytes[i]<<(8*i);
    return value;
}
#include "reference_indirect_operand.inc"

static void check(uint64_t base, uint64_t cr3, const char *expected, unsigned count) {
    const SkrX64MmuConfig paging={.cr3=0x1000};
    const SkrX64SystemState state={.cr3_loaded=1,.cr3=cr3,.registers={[15]=base}};
    FILE *stream=tmpfile();
    assert(stream);
    reads=0;
    reference_indirect_operand(stream,NULL,&paging,&state);
    assert(reads==count);
    assert(fflush(stream)==0);
    rewind(stream);
    char line[160];
    assert(fgets(line,sizeof line,stream));
    assert(strcmp(line,expected)==0);
    assert(fgetc(stream)==EOF && !ferror(stream));
    assert(fclose(stream)==0);
}
int main(void) {
    check(0,0x1000,"Entry indirect call: R15=0x0 offset=0x48 target unavailable\n",0);
    check(0x1200,0x1000,"Entry indirect call: R15=0x1200 offset=0x48 target=0x90abcdef12345678\n",1);
    check(0x1300,0x1000,"Entry indirect call: R15=0x1300 offset=0x48 target unavailable\n",1);
    check(0x1200,0x2000,"Entry indirect call: R15=0x1200 offset=0x48 target unavailable\n",0);
    check(UINT64_MAX,0x1000,"Entry indirect call: R15=0xffffffffffffffff offset=0x48 target unavailable\n",0);
    return 0;
}
