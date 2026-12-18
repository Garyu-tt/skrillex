/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../tools/linux/replay_code_fingerprint.h"

#include <assert.h>
#include <string.h>

#define P UINT64_C(1)
#define W UINT64_C(2)
#define U UINT64_C(4)
#define NX (UINT64_C(1) << 63)
#define PAGE 4096u
#define TABLE_PA UINT64_C(0x100000)
#define CODE_PA UINT64_C(0x200000)
#define SECOND_PA UINT64_C(0x600000)
#define MMIO_PA UINT64_C(0x700000)
#define CODE_VA UINT64_C(0x4a8000)

/* Original Ubuntu loader bytes at file/VA 0x1e2d0; independent hashes below
 * were computed with Python hashlib, not the implementation under test. */
static const uint8_t code[15] = {
    0x66,0x0f,0xc6,0xca,0x01,0x48,0x8b,0x85,0xc0,0xfe,0xff,0xff,0x48,0x8b,0x9d
};
static const char full_hash[] = "e86eb17de7b1be2978753c5a54ce733d9bd9bd2f93c50107c44baea349321b8b";
static const char partial_hash[] = "9cf946dac42b06c687efa87dbb9833a5f64c8b0d90248811da7245724a2728ad";
/* Original Ubuntu __put_user_8+0xd at ffffffff821f2f9d, before boot alternatives.
 * The instruction is MOV [RCX],RAX; the rest is a bounded code window. */
static const uint8_t put_user[15] = {
    0x48,0x89,0x01,0x31,0xc9,0x90,0x90,0x90,0xe9,0x06,0xec,0x08,0x00,0x66,0x0f
};
static const char put_user_hash[] = "755ab15a5002be49efe68d0d024a1279eab0fb802410b9b0bcf0702955103505";

typedef struct Fixture {
    SkrMachine machine;
    SkrX64MmuConfig paging;
    uint8_t tables[4 * PAGE], bytes[2 * PAGE];
    unsigned mmio_reads;
} Fixture;

static void entry(Fixture *f, unsigned level, uint64_t va, uint64_t value) {
    uint8_t *p = f->tables + level * PAGE + ((va >> (39 - 9 * level)) & 511) * 8;
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(value >> (8 * i));
}
static void map(Fixture *f, uint64_t va, uint64_t pa) {
    for (unsigned i = 0; i < 3; ++i)
        entry(f, i, va, (TABLE_PA + (i + 1) * PAGE) | P | W | U);
    entry(f, 3, va, pa | P | W | U);
}
static int mmio(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    Fixture *f = context;
    (void)offset; (void)bytes; (void)size;
    ++f->mmio_reads;
    return 0;
}
static void init(Fixture *f, SkrX64SystemState *s) {
    memset(f, 0, sizeof *f); memset(s, 0, sizeof *s);
    assert(skr_machine_map_ram(&f->machine, TABLE_PA, f->tables, sizeof f->tables,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, CODE_PA, f->bytes, PAGE,
        SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, SECOND_PA, f->bytes + PAGE, PAGE,
        SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_mmio(&f->machine, MMIO_PA, 4 * PAGE, SKR_MACHINE_READ,
        f, mmio, NULL) == SKR_MACHINE_OK);
    f->paging = (SkrX64MmuConfig){.cr3 = TABLE_PA, .cr4 = SKR_X64_CR4_PAE,
        .physical_address_bits = 48, .write_protect = 1, .nx_enabled = 1};
    map(f, CODE_VA, CODE_PA); map(f, CODE_VA + PAGE, SECOND_PA);
    s->rip = CODE_VA + 0x2d0; s->cs = 0x33; s->segments_loaded = 1;
    memcpy(f->bytes + 0x2d0, code, sizeof code);
    memset(s->registers, 0xa5, sizeof s->registers);
}

static size_t capture(Fixture *f, SkrX64SystemState *s, SkrX64RunStatus status,
                      char text[512]) {
    const Fixture before = *f;
    const SkrX64SystemState state_before = *s;
    FILE *out = tmpfile(); assert(out);
    replay_report_code_fingerprint(out, status, &f->machine, &f->paging, s);
    assert(!fflush(out) && !fseek(out, 0, SEEK_END));
    const long length = ftell(out); assert(length >= 0 && length < 512);
    assert(!fseek(out, 0, SEEK_SET));
    assert(fread(text, 1, (size_t)length, out) == (size_t)length);
    text[length] = 0; assert(!fclose(out));
    /* This includes all table bytes, A/D bits, RAM, mappings and callbacks. */
    assert(!memcmp(f, &before, sizeof *f));
    assert(!memcmp(s, &state_before, sizeof *s));
    assert(!f->mmio_reads);
    return (size_t)length;
}
static void expect(Fixture *f, SkrX64SystemState *s, unsigned length, const char *hash) {
    char text[512], expected[256];
    assert(capture(f, s, SKR_X64_RUN_UNSUPPORTED_GUEST, text));
    snprintf(expected, sizeof expected,
        "guest-code-fingerprint version=1 rip=%016" PRIx64
        " window=15 length=%u complete=%u sha256=%s\n", s->rip, length, length == 15, hash);
    assert(!strcmp(text, expected));
}

static void expect_fault(Fixture *f, SkrX64SystemState *s, SkrX64RunStatus status,
                         unsigned length, const char *hash, const char *hex) {
    char text[512], expected[512];
    assert(capture(f, s, status, text));
    snprintf(expected, sizeof expected,
        "guest-code-fingerprint version=1 rip=%016" PRIx64
        " window=15 length=%u complete=%u sha256=%s\n"
        "fault-code version=1 rip=%016" PRIx64
        " window=15 length=%u complete=%u bytes=%s\n",
        s->rip, length, length == 15, hash, s->rip, length, length == 15, hex);
    assert(!strcmp(text, expected));
}

int main(void) {
    Fixture f; SkrX64SystemState s; char text[512];
    init(&f, &s); expect(&f, &s, 15, full_hash);
    /* Unhashed following bytes and operand register values do not affect it. */
    f.bytes[0x2df] ^= 0x55; memset(s.registers, 0x5a, sizeof s.registers);
    expect(&f, &s, 15, full_hash);
    f.bytes[0x2de] ^= 1;
    assert(capture(&f, &s, SKR_X64_RUN_UNSUPPORTED_GUEST, text));
    assert(!strstr(text, full_hash));

    /* The window crosses two executable pages at nonadjacent physical frames. */
    for (unsigned failure = 0; failure < 6; ++failure) {
        init(&f, &s); s.rip = CODE_VA + PAGE - 7;
        memcpy(f.bytes + PAGE - 7, code, sizeof code);
        if (failure == 1) entry(&f, 3, CODE_VA + PAGE, 0);
        if (failure == 2) entry(&f, 3, CODE_VA + PAGE, SECOND_PA | P | U | NX);
        if (failure == 3) entry(&f, 3, CODE_VA + PAGE, SECOND_PA | P);
        if (failure == 4) entry(&f, 3, CODE_VA + PAGE, MMIO_PA | P | U);
        if (failure == 5) entry(&f, 3, CODE_VA + PAGE, UINT64_C(0x900000) | P | U);
        expect(&f, &s, failure ? 7 : 15, failure ? partial_hash : full_hash);
        expect_fault(&f, &s, SKR_X64_RUN_PAGE_FAULT, failure ? 7 : 15,
                     failure ? partial_hash : full_hash,
                     failure ? "660fc6ca01488b" : "660fc6ca01488b85c0feffff488b9d");
    }
    /* Both final control state and CPL determine availability. Unknown CR4
     * bits (including currently unsupported SMEP) refuse, not guess semantics. */
    init(&f, &s); f.paging.cr3 = MMIO_PA;
    expect(&f, &s, 0, "unavailable");
    s.cr3_loaded = 1; s.cr3 = TABLE_PA; expect(&f, &s, 15, full_hash);
    s.cr3 = UINT64_C(0x900000); expect(&f, &s, 0, "unavailable");
    init(&f, &s); f.paging.cr4 |= UINT64_C(1) << 20;
    expect(&f, &s, 0, "unavailable");
    s.cr4_loaded = 1; s.cr4 = SKR_X64_CR4_PAE; expect(&f, &s, 15, full_hash);
    s.cr4 |= UINT64_C(1) << 20; expect(&f, &s, 0, "unavailable");
    init(&f, &s); f.paging.cr0_extra_flags = UINT64_MAX;
    expect(&f, &s, 0, "unavailable");
    s.mmu_controls_loaded = 1; s.nx_enabled = 1; s.write_protect = 1;
    expect(&f, &s, 15, full_hash);
    init(&f, &s); entry(&f, 3, CODE_VA, CODE_PA | P);
    expect(&f, &s, 0, "unavailable");
    s.segments_loaded = 0; expect(&f, &s, 15, full_hash);
    init(&f, &s); entry(&f, 3, CODE_VA, CODE_PA | P | U | NX);
    expect(&f, &s, 0, "unavailable");
    init(&f, &s); f.machine.regions[1].permissions = SKR_MACHINE_READ;
    expect(&f, &s, 0, "unavailable");

    /* Never wrap to zero or skip over a noncanonical/unavailable byte. */
    const uint64_t ends[] = {UINT64_MAX, UINT64_C(0x00007fffffffffff)};
    for (unsigned i = 0; i < sizeof ends / sizeof ends[0]; ++i) {
        init(&f, &s); s.rip = ends[i] - 6;
        map(&f, s.rip, CODE_PA); memcpy(f.bytes + PAGE - 7, code, 7);
        expect(&f, &s, 7, partial_hash);
    }
    init(&f, &s); s.rip = UINT64_C(0x0000800000000000);
    expect(&f, &s, 0, "unavailable");
    expect_fault(&f, &s, SKR_X64_RUN_PAGE_FAULT, 0, "unavailable", "unavailable");
    const SkrX64RunStatus faults[] = {
        SKR_X64_RUN_PAGE_FAULT, SKR_X64_RUN_INTERRUPT_FAULT, SKR_X64_RUN_MEMORY_FAULT
    };
    for (unsigned i = 0; i < sizeof faults / sizeof faults[0]; ++i) {
        init(&f, &s);
        expect_fault(&f, &s, faults[i], 15, full_hash, "660fc6ca01488b85c0feffff488b9d");
    }
    init(&f, &s); s.rip = UINT64_C(0xffffffff821f2f9d); s.cs = 16;
    s.page_fault_active = 1; s.page_fault_return_rsp = UINT64_C(0xffffc9000000bc08);
    map(&f, s.rip, CODE_PA); memcpy(f.bytes + (s.rip & (PAGE - 1)), put_user, sizeof put_user);
    expect_fault(&f, &s, SKR_X64_RUN_PAGE_FAULT, 15, put_user_hash, "48890131c9909090e906ec0800660f");
    for (unsigned status = SKR_X64_RUN_OK; status <= SKR_X64_RUN_CLOCK_FAULT; ++status) {
        if (status != SKR_X64_RUN_UNSUPPORTED_GUEST && status != SKR_X64_RUN_PAGE_FAULT &&
            status != SKR_X64_RUN_INTERRUPT_FAULT && status != SKR_X64_RUN_MEMORY_FAULT)
            assert(!capture(&f, &s, (SkrX64RunStatus)status, text));
    }
    puts("Code fingerprint: original ELF bytes, bounded executable window, no MMIO/A-D/state changes PASS");
    return 0;
}
