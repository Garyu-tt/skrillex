/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Use only the paged user-mode fixture from the existing Skrillex tests. */
#define main unused_sse_regression
#include "x64_system_sse_move_regression.c"
#undef main
#include "linux_direct_sha256.h"
#include <stdlib.h>

#if defined(NDEBUG) || !defined(SKR_DIAGNOSTIC_TRACK_OS_XMM)
#error "This test needs assertions and the diagnostic paged fixture"
#endif

enum { START = 0x71c0, END = 0x71ec, LEN = END-START, ROW = 0x260,
       LOOKUP = 0x460, OUT = 0x730, IMAGE = 0x890, WIDTH = 22 };
#define BASE (CODE_VA - UINT64_C(0x7000))

/* Collect the window from the very same stream used to verify the ELF. */
static int read_window(const char *file, uint8_t window[LEN]) {
    const uint32_t file_digest[] = {0x09bd5941,0xa53ee7fb,0x06898fa0,0x66709cf0,
                                    0x98df8e33,0xa45042e0,0x65d2f846,0x1d92672c};
    const uint32_t window_digest[] = {0x9a59d998,0x0826db12,0x30786fa6,0xa18997da,
                                      0x3b465dd3,0xccb949dc,0x164b25af,0xad59df55};
    FILE *fd = fopen(file, "rb");
    if (!fd) return 0;
    Sha256 digest;
    sha256_init(&digest);
    uint32_t words[8];
    uint8_t buf[4096];
    size_t off = 0, n;
    while ((n = fread(buf, 1, sizeof buf, fd)) != 0) {
        sha256_update(&digest, buf, n);
        for (size_t j = 0; j < n; ++j)
            if (off+j >= START && off+j < END) window[off+j-START] = buf[j];
        off += n;
        if (off > 43464) break;
    }
    int ok = feof(fd) && !ferror(fd) && off == 43464;
    if (fclose(fd) != 0 || !ok) return 0;
    sha256_finish(&digest, words);
    if (memcmp(words, file_digest, sizeof words)) return 0;
    sha256(window, LEN, words);
    return !memcmp(words, window_digest, sizeof words);
}

static unsigned reverse_bits(unsigned x) {
    unsigned y = 0;
    for (unsigned i = 0; i < 8; ++i) {
        y = 2*y + (x & 1);
        x >>= 1;
    }
    return y;
}

static size_t step(Fixture *f, SkrX64SystemState *s, SkrX64RunMode mode,
                   unsigned pc, unsigned next, size_t budget) {
    assert(s->rip == BASE+pc);
    SkrX64SystemConfig c = config(f, 0);
    SkrX64RunResult r = {0};
    SkrX64RunStatus status = skr_x64_run_system(&f->machine, &f->paging, &c,
        CODE_VA, sizeof f->code, s, budget, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED || r.instructions != budget ||
        s->rip != BASE+next || r.mmio_accesses || f->mmio_calls || r.exception_entries ||
        r.interrupt_entries || r.port_io_accesses) {
        fprintf(stderr, "start=%#x stopped=%#" PRIx64 " expected=%#x status=%s "
                "retired=%zu/%zu mode=%d\n", pc, s->rip-BASE, next,
                skr_x64_run_status_name(status), r.instructions, budget, (int)mode);
        exit(1);
    }
    if (mode == SKR_X64_RUN_REFERENCE) assert(!r.native_blocks);
    else if (pc == 0x71d4 || budget > 1) assert(r.native_blocks);
    return r.instructions;
}

static void replay(const uint8_t window[LEN], SkrX64RunMode mode) {
    size_t retired = 0, rotates = 0, skipped = 0;
    for (unsigned rev = 0; rev < 2; ++rev)
    for (unsigned shift = 0; shift < 8; ++shift) {
        Fixture f;
        init(&f);
        memcpy(f.code + (START & (PAGE-1)), window, LEN);
        for (unsigned i = 0; i < WIDTH; ++i)
            f.data[ROW+i] = i % 7 == 0 ? 0 : (uint8_t)(i*13 + 19);
        for (unsigned i = 0; i < 256; ++i) f.data[LOOKUP+i] = (uint8_t)reverse_bits(i);
        put64(f.data+IMAGE+0x2c, WIDTH);
        for (unsigned i = 0; i < 16; ++i) f.data[OUT+i] = (uint8_t)(7*i + shift);
        uint8_t expected[sizeof f.data];
        memcpy(expected, f.data, sizeof expected);
        SkrX64SystemState s = initial();
        s.rip = BASE+START;
        s.rflags = 0x202;
        s.registers[1] = shift;
        s.registers[2] = 0;
        s.registers[3] = DATA_VA+LOOKUP;
        s.registers[6] = WIDTH;
        s.registers[7] = 15;
        s.registers[8] = DATA_VA+ROW;
        s.registers[9] = DATA_VA+OUT;
        s.registers[10] = rev;
        s.registers[11] = DATA_VA+IMAGE;
        s.registers[12] = shift+8;
        SkrX64SystemState start = s, want = s;
        Fixture batch;
        init(&batch);
        memcpy(batch.data, f.data, sizeof batch.data);
        memcpy(batch.code, f.code, sizeof batch.code);
        size_t count = 0;
        unsigned cursor = 15;
        for (unsigned j = 0; j < WIDTH; ++j) {
            unsigned x = expected[ROW+j];
#define NEXT(pc, target) count += step(&f, &s, mode, pc, target, 1)
            NEXT(0x71c0, 0x71c5);
            assert(s.registers[0] == x);
            NEXT(0x71c5, 0x71c8);
            NEXT(0x71c8, rev ? 0x71ca : 0x71ce);
            if (rev) {
                NEXT(0x71ca, 0x71ce);
                x = reverse_bits(x);
                assert(s.registers[0] == x);
            }
            NEXT(0x71ce, 0x71d0);
            NEXT(0x71d0, x ? 0x71d2 : 0x71e4);
            if (x) {
                NEXT(0x71d2, 0x71d4);
                assert(s.registers[6] == cursor);
                const uint64_t flags = s.rflags, defined = s.defined_flags;
                NEXT(0x71d4, 0x71d6);
                x = ((x << shift) | (x >> (8-shift))) & 255;
                assert(s.registers[0] == x && s.registers[1] == shift);
                assert(!((flags ^ s.rflags) & 0x2c4));
                assert((s.rflags & 1) == (shift ? (x & 1) : (flags & 1)));
                const uint64_t of = UINT64_C(1) << USIR_FLAG_OVERFLOW;
                assert(s.defined_flags == (shift > 1 ? defined & ~of : defined));
                if (!shift) assert(s.rflags == flags);
                if (shift == 1) assert(((s.rflags >> 11) & 1) == ((x >> 7) ^ (x & 1)));
                NEXT(0x71d6, 0x71d9);
                NEXT(0x71d9, 0x71dc);
                assert(s.registers[6] == (cursor & 15));
                NEXT(0x71dc, 0x71e0);
                expected[OUT+(cursor & 15)] ^= (uint8_t)x;
                ++cursor;
                NEXT(0x71e0, 0x71e4);
                ++rotates;
            } else ++skipped;
            NEXT(0x71e4, 0x71e8);
            NEXT(0x71e8, 0x71ea);
            NEXT(0x71ea, j+1 < WIDTH ? START : END);
#undef NEXT
            want.registers[0] = x;
            want.registers[2] = j+1;
            want.registers[7] = cursor;
            assert(!memcmp(want.registers, s.registers, sizeof s.registers));
            assert(!memcmp(expected, f.data, sizeof expected));
        }
        assert((s.rflags & 0x8d5) == 0x44 && s.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        step(&batch, &start, mode, START, END, count);
        assert(!memcmp(want.registers, start.registers, sizeof start.registers));
        assert(start.rflags == s.rflags && start.defined_flags == s.defined_flags);
        assert(!memcmp(expected, batch.data, sizeof expected));
        retired += count;
    }
    printf("XcursorImageHash [0x71c0,0x71ec) %s PASS bytes=%d rows=16 "
           "rotates=%zu skips=%zu stepped=%zu continuous=%zu\n",
           mode == SKR_X64_RUN_NATIVE ? "AArch64" : "USIR",
           LEN, rotates, skipped, retired, retired);
}

int main(int argc, char **argv) {
    uint8_t window[LEN] = {0};
    if (argc != 2 || !read_window(argv[1], window)) {
        fputs("REFUSED original library identity or window\n", stderr);
        return 2;
    }
    replay(window, SKR_X64_RUN_REFERENCE);
#ifdef __aarch64__
    assert(skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE);
    replay(window, SKR_X64_RUN_NATIVE);
#endif
    return 0;
}
