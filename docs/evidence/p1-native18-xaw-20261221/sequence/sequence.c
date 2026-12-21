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

enum { START = 0x24c38, END = 0x24c68, LEN = END-START, SCALE = 0x230,
       TABLE = 0x380, OUT = 0x730, COPY = 0x890, INPUT = PAGE-7 };
#define BASE (CODE_VA - UINT64_C(0x24000))

/* Collect the window from the very same stream used to verify the ELF. */
static int read_window(const char *file, uint8_t window[LEN]) {
    const uint32_t file_digest[] = {0x18e0e839,0xeb69d2ab,0xe4f025c2,0x88582f88,
                                    0xe6cc8264,0xefd3d66a,0x9cd51e83,0x50833ac9};
    const uint32_t window_digest[] = {0x6037eae2,0x69d3954b,0x81fac982,0x34793281,
                                      0x4075eb65,0x11a59a96,0x97cd9116,0x38f84038};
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
        if (off > 479544) break;
    }
    int ok = feof(fd) && !ferror(fd) && off == 479544;
    if (fclose(fd) != 0 || !ok) return 0;
    sha256_finish(&digest, words);
    if (memcmp(words, file_digest, sizeof words)) return 0;
    sha256(window, LEN, words);
    return !memcmp(words, window_digest, sizeof words);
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
    else if (pc == 0x24c44 || budget > 1) assert(r.native_blocks);
    return r.instructions;
}

static void store16(uint8_t *p, uint16_t x) {
    p[0] = (uint8_t)x;
    p[1] = (uint8_t)(x >> 8);
}

static void replay(const uint8_t window[LEN], SkrX64RunMode mode) {
    static const int factors[] = {-32768,-1,0,1,2,32767};
    static const int values[] = {-1,-32768,32767,181,-182,2,3,0,1,-2,257,16384,-257};
    static const unsigned pc[] = {0x24c40,0x24c44,0x24c4a,0x24c4e,0x24c52,
                                  0x24c57,0x24c5b,0x24c5f,0x24c63,0x24c66};
    const unsigned n = sizeof values / sizeof values[0];
    size_t retired = 0, products = 0;
    for (size_t j = 0; j < sizeof factors / sizeof factors[0]; ++j) {
        Fixture f;
        init(&f);
        memcpy(f.code + (START & (PAGE-1)), window, LEN);
        const uint64_t scale = UINT64_C(0xbabedeadcafe0000) | (uint16_t)factors[j];
        put64(f.data+SCALE, scale);
        put64(f.data+TABLE+0x40, DATA_VA+OUT);
        put64(f.data+TABLE+0x48, DATA_VA+COPY);
        for (unsigned i = 0; i < n; ++i) store16(f.data+INPUT+2*i, (uint16_t)values[i]);
        uint8_t expected[sizeof f.data];
        memcpy(expected, f.data, sizeof expected);
        SkrX64SystemState s = initial();
        s.rip = BASE+START;
        s.registers[3] = DATA_VA+TABLE;
        s.registers[5] = DATA_VA+SCALE+0x30;
        s.registers[12] = DATA_VA+INPUT;
        s.registers[13] = UINT64_C(0xfaceb00b00000000) | n;
        Fixture batch;
        init(&batch);
        memcpy(batch.code, f.code, sizeof f.code);
        memcpy(batch.data, f.data, sizeof f.data);
        SkrX64SystemState start = s, want = s;
        const size_t count = 3 + 10*n;
        size_t steps = step(&f, &s, mode, START, pc[0], 3);
        assert(s.registers[0] == 0 && s.registers[6] == 2*n);
        for (unsigned i = 0; i < n; ++i) {
            const int32_t product = factors[j] * values[i];
            const unsigned ov = product < INT16_MIN || product > INT16_MAX;
            for (unsigned k = 0; k < 10; ++k) {
                unsigned next = k < 9 ? pc[k+1] : i+1 == n ? END : pc[0];
                steps += step(&f, &s, mode, pc[k], next, 1);
                if (k == 0) assert(s.registers[2] == scale);
                if (k == 1) {
                    assert(s.registers[2] == ((scale & ~UINT64_C(0xffff)) | (uint16_t)product));
                    assert((s.rflags & 0x801) == (ov ? 0x801u : 0u));
                    ++products;
                }
                if (k == 3) store16(expected+OUT+2*i, (uint16_t)product);
                if (k == 6) store16(expected+COPY+2*i, (uint16_t)values[i]);
                assert(!memcmp(expected, f.data, sizeof expected));
            }
        }
        assert(steps == count);
        want.registers[0] = want.registers[6] = 2*n;
        want.registers[1] = (uint16_t)values[n-1];
        want.registers[2] = DATA_VA+COPY;
        assert(!memcmp(s.registers, want.registers, sizeof s.registers));
        assert((s.rflags & 0x8d5) == 0x44);
        step(&batch, &start, mode, START, END, count);
        unchanged(&start, &s);
        assert(!memcmp(batch.data, expected, sizeof expected));
        retired += steps;
    }
    printf("libXaw7 [0x24c38,0x24c68) %s PASS bytes=%d products=%zu stepped=%zu continuous=%zu\n",
           mode == SKR_X64_RUN_NATIVE ? "AArch64" : "USIR", LEN, products, retired, retired);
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
