/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "x64_sync_ranges.h"
#include <assert.h>
int main(void)
{
    const uintptr_t base = 0x200000;
    const size_t end = SKR_X64_DENSE_OVERFLOW_OFFSET;
    const uintptr_t bad[][3] = {
        {0,0,16}, {base+4,base+4,16}, {base,base-4,16}, {base,base+4,16},
        {base,base,0}, {base,base,65}, {base,base,4100}, {base,base,SIZE_MAX},
        {base,base+end,4096}, {base,base+end,65540}, {base,base+end+4096,4096},
        {UINTPTR_MAX-4095,UINTPTR_MAX-4095,4},
    };
    for (unsigned i=0; i<sizeof bad/sizeof *bad; ++i) {
        SkrSyncRanges t = {0};
        skr_sync_observe(&t,bad[i][0],bad[i][1],bad[i][2]);
        assert(t.invalid && !t.calls && !t.bytes);
    }
    SkrSyncRanges r = {0};
    for (unsigned i=0; i<=1536; ++i) {
        size_t n = i == 1536 ? 65536 : 4096;
        skr_sync_observe(&r,base,base+i*4096,n);
        skr_sync_observe(&r,base,base+i*4096,i == 1536 ? 4100 : 4);
    }
    uint64_t slots,bytes,d,i;
    skr_sync_union(&r,&slots,&bytes,&d,&i);
    assert(!r.invalid && !r.saturated && r.calls == 3074 && slots == 1537);
    assert(bytes == end+65536 && d == bytes/SKR_SYNC_DLINE && i == bytes/SKR_SYNC_ILINE);
    assert(r.peak_words[1536] == 16384);
    r.calls = UINT64_MAX/65536;
    const uint64_t old = r.bytes;
    skr_sync_observe(&r,base,base,64);
    assert(r.saturated && r.bytes == old && r.calls == UINT64_MAX/65536);
    r = (SkrSyncRanges){0};
    skr_sync_repeat(&r,64);
    assert(r.invalid && !r.pe_calls);
    r = (SkrSyncRanges){0};
    skr_sync_observe(&r,base,base,64);
    skr_sync_repeat(&r,64);
    assert(r.pe_calls == 1 && r.pe_bytes == 64 && !r.invalid);
    skr_sync_repeat(&r,64);
    assert(r.invalid && r.pe_calls == 1);
    _Static_assert(sizeof r == 3152, "AMD64 observer footprint");
    return 0;
}
