/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#define SKR_ENABLE_TRANSLATION 1
#define main skrillex_runtime_main
#include "../source/main.c"
#undef main

#include "skrillex/native_code.h"

#include <assert.h>
#include <unistd.h>

enum { PE_BASE = 0x00400000, TEXT_RVA = 0x1000, RAW_OFFSET = 0x200 };

static void put32le(uint8_t *to, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) to[i] = (uint8_t)(value >> (i * 8));
}

static void create_fixture(const char *path) {
    uint8_t pe[RAW_OFFSET + 0x200] = {0};
    pe[0] = 'M';
    pe[1] = 'Z';
    put32le(pe + 0x3c, 0x80);
    uint8_t *coff = pe + 0x80;
    memcpy(coff, "PE\0\0", 4);
    coff[4] = 0x4c;
    coff[5] = 0x01;
    coff[6] = 1;
    coff[20] = 0xe0;
    coff[22] = 0x02;                    /* executable image */
    coff[23] = 0x01;                    /* 32-bit machine */
    uint8_t *optional = coff + 24;
    optional[0] = 0x0b;
    optional[1] = 0x01;
    put32le(optional + 4, 0x200);
    put32le(optional + 16, TEXT_RVA);
    put32le(optional + 20, TEXT_RVA);
    put32le(optional + 28, PE_BASE);
    put32le(optional + 32, 0x1000);
    put32le(optional + 36, 0x200);
    optional[40] = 4;
    optional[48] = 4;
    put32le(optional + 56, 0x2000);
    put32le(optional + 60, RAW_OFFSET);
    optional[68] = 3;                  /* console subsystem */
    put32le(optional + 72, 0x100000);
    put32le(optional + 76, 0x1000);
    put32le(optional + 80, 0x100000);
    put32le(optional + 84, 0x1000);
    put32le(optional + 92, 16);
    put32le(optional + 104, TEXT_RVA + 0x100);
    put32le(optional + 108, 40);
    uint8_t *section = optional + 0xe0;
    memcpy(section, ".text", 5);
    put32le(section + 8, 0x200);
    put32le(section + 12, TEXT_RVA);
    put32le(section + 16, 0x200);
    put32le(section + 20, RAW_OFFSET);
    put32le(section + 36, 0xe0000020);
    uint8_t *code = pe + RAW_OFFSET;
    static const uint8_t entry[] = {
        0xe8, 59, 0, 0, 0,             /* call 64 */
        0xe8, 54, 0, 0, 0,             /* call 64, unchanged bytes */
        0xc6, 0x05, 0, 0, 0, 0, 4,    /* mov byte [entry + 65],4 */
        0xe8, 42, 0, 0, 0,             /* call 64, modified bytes */
        0x50,                          /* push eax, the guest exit code */
        0xff, 0x15, 0, 0, 0, 0,       /* call [ExitProcess import] */
        0x0f, 0x0b                     /* unreachable after ExitProcess */
    };
    static const uint8_t routine[] = {
        0xb8, 1, 0, 0, 0,              /* mov eax,1 (then 4) */
        0x05, 2, 0, 0, 0,              /* add eax,2 */
        0x3d, 6, 0, 0, 0,              /* cmp eax,6 */
        0x74, 2,                       /* je 83 */
        0xc3, 0x90,                    /* ret, padding */
        0x89, 0xc1, 0xc3               /* mov ecx,eax; ret */
    };
    memcpy(code, entry, sizeof entry);
    put32le(code + 12, PE_BASE + TEXT_RVA + 65);
    put32le(code + 25, PE_BASE + TEXT_RVA + 0x158);
    memcpy(code + 64, routine, sizeof routine);
    put32le(code + 0x100, TEXT_RVA + 0x150);
    put32le(code + 0x10c, TEXT_RVA + 0x140);
    put32le(code + 0x110, TEXT_RVA + 0x158);
    memcpy(code + 0x140, "KERNEL32.dll", sizeof "KERNEL32.dll");
    put32le(code + 0x150, TEXT_RVA + 0x160);
    memcpy(code + 0x162, "ExitProcess", sizeof "ExitProcess");
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(pe, 1, sizeof pe, f) == sizeof pe && fclose(f) == 0);
}

typedef struct Snapshot {
    uint32_t registers[8];
    uint32_t pc;
    unsigned instructions;
    unsigned flags;
    uint8_t modified_byte;
    int exited;
    uint32_t exit_code;
    unsigned calls;
} Snapshot;

static Snapshot run_fixture(const char *path, SkrX86Translator *translator,
                            unsigned budget) {
    memset(r, 0, sizeof r);
    zflag=sflag=cflag=oflag=pflag=aflag=dflag=0;
    fault=0;
    guest_exited=0;
    guest_exit_code=0;
    import_count=api_calls=0;
    trace_count=steps=0;
    assert(load(path));
    if (translator) execute_guest_translated(translator, budget);
    else execute_guest_interpreted(budget);
    assert(!fault);
    Snapshot result = {{0}, ip, steps,
        cflag | pflag<<1 | aflag<<2 | zflag<<3 | sflag<<4 | oflag<<5 | dflag<<6,
        image[TEXT_RVA + 65], guest_exited, guest_exit_code, api_calls};
    memcpy(result.registers, r, sizeof r);
    free(image);
    free(stack);
    free(heap);
    image = stack = heap = NULL;
    return result;
}

static void assert_same(Snapshot a, Snapshot b) {
    assert(memcmp(a.registers, b.registers, sizeof a.registers) == 0);
    assert(a.pc == b.pc && a.flags == b.flags &&
           a.instructions == b.instructions && a.modified_byte == b.modified_byte);
    assert(a.exited == b.exited && a.exit_code == b.exit_code && a.calls == b.calls);
}

int main(int argc, char **argv) {
    if (argc != 1) {
        if (argc == 3 && !strcmp(argv[1], "--write-pe")) {
            create_fixture(argv[2]);
            return 0;
        }
        fprintf(stderr, "Usage: %s [--write-pe PATH]\n", argv[0]);
        return 2;
    }
    char path[] = "/tmp/skrillex-pe-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0 && close(fd) == 0);
    create_fixture(path);
    Snapshot reference = run_fixture(path, NULL, 100);
    assert(reference.registers[0] == 6 && reference.registers[1] == 6);
    assert(reference.instructions == 22 && reference.modified_byte == 4);
    assert(reference.exited && reference.exit_code == 6 && reference.calls == 1);
    assert(reference.pc == PE_BASE + TEXT_RVA + 29);
    Snapshot reference_limited = run_fixture(path, NULL, 3);

    SkrX86Translator translator = {0};
    if (skr_native_code_capability() == SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        assert(!skr_x86_translator_init(&translator));
        assert_same(reference, run_fixture(path, &translator, 100));
        puts("PE32 translation pipeline: host fallback PASS");
    } else {
        assert(skr_x86_translator_init(&translator));
        assert_same(reference, run_fixture(path, &translator, 100));
        assert(translator.native_blocks == 4 && translator.cache_hits == 1 &&
               translator.invalidated_blocks == 1);
        skr_x86_translator_destroy(&translator);
        assert(skr_x86_translator_init(&translator));
        assert_same(reference_limited, run_fixture(path, &translator, 3));
        puts("PE32 translation pipeline: native, fallback, cache and budget PASS");
    }
    skr_x86_translator_destroy(&translator);
    assert(unlink(path) == 0);
    return 0;
}
