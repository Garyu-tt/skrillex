/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#define SKR_ENABLE_TRANSLATION 1
#define main skrillex_runtime_main
#include "../source/main.c"
#undef main

#include "skrillex/native_code.h"

#include <assert.h>
#include <unistd.h>

enum {
    PE_BASE = 0x00400000, TEXT_RVA = 0x1000, RAW_OFFSET = 0x200,
    PE_SIZE = RAW_OFFSET + 0x200
};

static void put32le(uint8_t *to, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) to[i] = (uint8_t)(value >> (i * 8));
}

static uint8_t *initialize_pe(uint8_t *pe) {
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
    put32le(code + 0x100, TEXT_RVA + 0x150);
    put32le(code + 0x10c, TEXT_RVA + 0x140);
    put32le(code + 0x110, TEXT_RVA + 0x158);
    memcpy(code + 0x140, "KERNEL32.dll", sizeof "KERNEL32.dll");
    put32le(code + 0x150, TEXT_RVA + 0x160);
    memcpy(code + 0x162, "ExitProcess", sizeof "ExitProcess");
    return code;
}

static void write_fixture(const char *path, const uint8_t *pe) {
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(pe, 1, PE_SIZE, f) == PE_SIZE && fclose(f) == 0);
}

static void create_fixture(const char *path, int native_store) {
    uint8_t pe[PE_SIZE] = {0};
    uint8_t *code = initialize_pe(pe);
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
    static const uint8_t entry_native_store[] = {
        0xe8, 59, 0, 0, 0,
        0xe8, 54, 0, 0, 0,
        0xc7, 0x05, 0, 0, 0, 0, 4, 0, 0, 0, /* native word-sized code write */
        0xe8, 39, 0, 0, 0,
        0x50, 0xff, 0x15, 0, 0, 0, 0, 0x0f, 0x0b
    };
    if (native_store) memcpy(code, entry_native_store, sizeof entry_native_store);
    else memcpy(code, entry, sizeof entry);
    put32le(code + 12, PE_BASE + TEXT_RVA + 65);
    put32le(code + (native_store ? 28 : 25), PE_BASE + TEXT_RVA + 0x158);
    memcpy(code + 64, routine, sizeof routine);
    write_fixture(path, pe);
}

static void create_memory_fixture(const char *path, int invalid_address) {
    uint8_t pe[PE_SIZE] = {0};
    uint8_t *code = initialize_pe(pe);
    static const uint8_t entry[] = {
        0xb8, 0x78, 0x56, 0x34, 0x12,         /* mov eax,12345678h */
        0x89, 0x44, 0x24, 0xf9,               /* mov [esp-7],eax */
        0x8d, 0x4c, 0x24, 0xf9,               /* lea ecx,[esp-7] */
        0x8b, 0x11,                           /* mov edx,[ecx] */
        0xa3, 0, 0, 0, 0,                     /* mov [heap+1001h],eax */
        0x8b, 0x1d, 0, 0, 0, 0,               /* mov ebx,[heap+1001h] */
        0xa3, 0, 0, 0, 0,                     /* mov [teb+103h],eax */
        0xa1, 0, 0, 0, 0,                     /* mov eax,[teb+103h] */
        0x6a, 6, 0xff, 0x15, 0, 0, 0, 0       /* ExitProcess(6) */
    };
    memcpy(code, entry, sizeof entry);
    put32le(code + 16, HEAPBASE + 0x1001);
    put32le(code + 22, HEAPBASE + 0x1001);
    put32le(code + 27, TEBBASE + 0x103);
    put32le(code + 32, invalid_address ? PE_BASE + 0x1ffe : TEBBASE + 0x103);
    put32le(code + 40, PE_BASE + TEXT_RVA + 0x158);
    write_fixture(path, pe);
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
    int memory_fault;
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
    Snapshot result = {{0}, ip, steps,
        cflag | pflag<<1 | aflag<<2 | zflag<<3 | sflag<<4 | oflag<<5 | dflag<<6,
        image[TEXT_RVA + 65], guest_exited, guest_exit_code, api_calls, fault};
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
    assert(a.exited == b.exited && a.exit_code == b.exit_code &&
           a.calls == b.calls && a.memory_fault == b.memory_fault);
}

static void memory_pipeline(const char *path, SkrX86Translator *translator) {
    create_fixture(path, 1);
    Snapshot reference = run_fixture(path, NULL, 100);
    assert(!reference.memory_fault && reference.exited && reference.exit_code == 6);
    assert(reference.modified_byte == 4 && reference.instructions == 22);
    if (translator) {
        assert_same(reference, run_fixture(path, translator, 100));
        assert(translator->native_blocks == 5 && translator->cache_hits == 1 &&
               translator->invalidated_blocks == 1 && translator->memory_blocks == 1);
        skr_x86_translator_destroy(translator);
        assert(skr_x86_translator_init(translator));
    }

    create_memory_fixture(path, 0);
    reference = run_fixture(path, NULL, 100);
    assert(!reference.memory_fault && reference.exited && reference.exit_code == 6);
    assert(reference.registers[0] == 0x12345678 && reference.registers[2] == 0x12345678 &&
           reference.registers[3] == 0x12345678);
    if (translator) {
        assert_same(reference, run_fixture(path, translator, 100));
        assert(translator->memory_blocks == 6 && !translator->memory_fallbacks);
        skr_x86_translator_destroy(translator);
        assert(skr_x86_translator_init(translator));
    }

    create_memory_fixture(path, 1);
    reference = run_fixture(path, NULL, 100);
    assert(reference.memory_fault && !reference.exited && reference.instructions == 7);
    assert(reference.registers[0] == 0x12345678 && reference.pc == PE_BASE + TEXT_RVA + 31);
    if (translator) {
        assert_same(reference, run_fixture(path, translator, 100));
        assert(translator->memory_blocks == 5 && translator->memory_fallbacks == 1 &&
               translator->last_memory_address == PE_BASE + 0x1ffe &&
               translator->last_memory_width == 4);
        puts("PE32 native memory, source invalidation and precise fault: PASS");
    } else {
        puts("PE32 reference memory and precise fault: PASS");
    }
}

int main(int argc, char **argv) {
    if (argc != 1) {
        if (argc == 3 && (!strcmp(argv[1], "--write-pe") ||
                          !strcmp(argv[1], "--write-memory-pe"))) {
            create_fixture(argv[2], !strcmp(argv[1], "--write-memory-pe"));
            return 0;
        }
        if (argc == 3 && !strcmp(argv[1], "--write-memory-fault-pe")) {
            create_memory_fixture(argv[2], 1);
            return 0;
        }
        fprintf(stderr, "Usage: %s [--write-pe PATH | --write-memory-pe PATH | "
                        "--write-memory-fault-pe PATH]\n", argv[0]);
        return 2;
    }
    char path[] = "/tmp/skrillex-pe-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0 && close(fd) == 0);
    create_fixture(path, 0);
    Snapshot reference = run_fixture(path, NULL, 100);
    assert(reference.registers[0] == 6 && reference.registers[1] == 6);
    assert(reference.instructions == 22 && reference.modified_byte == 4);
    assert(reference.exited && !reference.memory_fault &&
           reference.exit_code == 6 && reference.calls == 1);
    assert(reference.pc == PE_BASE + TEXT_RVA + 29);
    Snapshot reference_limited = run_fixture(path, NULL, 3);

    SkrX86Translator translator = {0};
    if (skr_native_code_capability() == SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        assert(!skr_x86_translator_init(&translator));
        assert_same(reference, run_fixture(path, &translator, 100));
        puts("PE32 translation pipeline: host fallback PASS");
        memory_pipeline(path, NULL);
    } else {
        assert(skr_x86_translator_init(&translator));
        assert_same(reference, run_fixture(path, &translator, 100));
        assert(translator.native_blocks == 4 && translator.cache_hits == 1 &&
               translator.invalidated_blocks == 1);
        skr_x86_translator_destroy(&translator);
        assert(skr_x86_translator_init(&translator));
        assert_same(reference_limited, run_fixture(path, &translator, 3));
        puts("PE32 translation pipeline: native, fallback, cache and budget PASS");
        skr_x86_translator_destroy(&translator);
        assert(skr_x86_translator_init(&translator));
        memory_pipeline(path, &translator);
    }
    skr_x86_translator_destroy(&translator);
    assert(unlink(path) == 0);
    return 0;
}
