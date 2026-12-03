/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/aarch64_emit.h"
#include "skrillex/elf64_image.h"
#include "skrillex/pe64_image.h"
#include "skrillex/x64_lift.h"
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define GUEST_BASE UINT64_C(0x140000000)
#define CODE_ADDRESS (GUEST_BASE + UINT64_C(0x1000))
#define EXPECTED_RAX UINT64_C(0x0100000000000005)

static const uint8_t guest_code[] = {
    0x49, 0xb8, 2, 0, 0, 0, 0, 0, 0, 1, /* movabs r8,0x0100000000000002 */
    0xeb, 2,                            /* jmp past the unsupported opcode */
    0x0f, 0x0b,                         /* ud2, unreachable */
    0x48, 0xb8, 3, 0, 0, 0, 0, 0, 0, 0, /* movabs rax,3 */
    0x4c, 0x01, 0xc0,                   /* add rax,r8 */
    0xc3                                /* return from the entry routine */
};

static const uint8_t memory_code[] = {
    0x48, 0x8b, 0x05, 0x0e, 0, 0, 0, /* mov rax,[rip+14] */
    0x48, 0x89, 0x44, 0x24, 0xf8,     /* mov [rsp-8],rax */
    0x48, 0x8b, 0x4c, 0x24, 0xf8,     /* mov rcx,[rsp-8] */
    0x48, 0x89, 0xc8,                 /* mov rax,rcx */
    0xc3,
    0xbc, 0x2a, 0x31, 0x40, 0x52, 0x6a, 0x78, 0xe1
};

static void put(uint8_t *destination, size_t width, uint64_t value) {
    for (size_t byte = 0; byte < width; ++byte) {
        destination[byte] = (uint8_t)value;
        value >>= 8;
    }
}

static void make_pe(uint8_t image[1024], const uint8_t *code, size_t code_size) {
    memset(image, 0, 1024);
    memcpy(image, "MZ", 2);
    put(image + 60, 4, 0x80);
    memcpy(image + 0x80, "PE\0\0", 4);
    uint8_t *coff = image + 0x84;
    put(coff, 2, 0x8664);
    put(coff + 2, 2, 1);
    put(coff + 16, 2, 240);
    put(coff + 18, 2, 0x23);

    uint8_t *opt = coff + 20;
    put(opt, 2, 0x20b);
    put(opt + 4, 4, 0x200);
    put(opt + 16, 4, 0x1000);
    put(opt + 20, 4, 0x1000);
    put(opt + 24, 8, GUEST_BASE);
    put(opt + 32, 4, 0x1000);
    put(opt + 36, 4, 0x200);
    put(opt + 40, 2, 6);
    put(opt + 48, 2, 6);
    put(opt + 56, 4, 0x2000);
    put(opt + 60, 4, 0x200);
    put(opt + 68, 2, 3);
    put(opt + 70, 2, 0x0100);
    put(opt + 72, 8, 0x100000);
    put(opt + 80, 8, 0x1000);
    put(opt + 88, 8, 0x100000);
    put(opt + 96, 8, 0x1000);
    put(opt + 108, 4, 16);

    uint8_t *section = opt + 240;
    memcpy(section, ".text", 5);
    put(section + 8, 4, code_size);
    put(section + 12, 4, 0x1000);
    put(section + 16, 4, 0x200);
    put(section + 20, 4, 0x200);
    put(section + 36, 4, 0x60000020);
    memcpy(image + 0x200, code, code_size);
}

static void check_efi_entry(void) {
    static const uint8_t code[] = {
        0x48, 0x8b, 0x02,             /* mov rax,[rdx]: Signature */
        0x48, 0x89, 0x44, 0x24, 8,    /* mov [rsp+8],rax */
        0x48, 0x8b, 0x42, 8,          /* mov rax,[rdx+8]: Revision, HeaderSize */
        0x48, 0x89, 0x44, 0x24, 16,   /* mov [rsp+16],rax */
        0x48, 0x8b, 0x42, 16,         /* mov rax,[rdx+16]: CRC32, Reserved */
        0x48, 0x89, 0x44, 0x24, 24,   /* mov [rsp+24],rax */
        0x48, 0xb8, 0, 0, 1, 0, 0, 0, 0, 0, /* mov rax,expected handle */
        0x48, 0x29, 0xc8,             /* sub rax,rcx: zero iff handle matches */
        0xc3
    };
    uint8_t file[1024], stack[64] = {0}, system_table[120] = {0};
    const uint64_t stack_base = 0x30000, table = 0x20000, handle = 0x10000;
    const uint64_t magic = UINT64_C(0x5453595320494249);
    make_pe(file, code, sizeof code);
    SkrPe64Image image = {0};
    assert(skr_pe64_load_efi_fixed(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    put(file + 0x98 + 68, 2, 10); /* EFI application */
    assert(skr_pe64_load_efi_fixed(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    put(file + 0x98 + 70, 2, 0); /* Fixed-base EFI fixture requires zero DLL characteristics. */
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    assert(skr_pe64_load_efi_fixed(file, sizeof file, &image) == SKR_PE64_OK);
    SkrMachine machine = {0};
    /* UEFI 2.10 sections 4.2 and 4.3.1. Only Hdr is populated. */
    put(system_table, 8, magic);
    put(system_table + 8, 4, 0x00020064);
    put(system_table + 12, 4, sizeof system_table);
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < sizeof system_table; ++i) {
        crc ^= system_table[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xedb88320) : 0);
    }
    crc = ~crc;
    assert(crc == UINT32_C(0x628dbdab)); /* Independent zlib.crc32 vector. */
    put(system_table + 16, 4, crc);
    assert(skr_machine_map_ram(&machine, image.code_start, image.sections[0].bytes,
                               image.code_size, SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine, table, system_table, sizeof system_table, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine, stack_base, stack, sizeof stack,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    uint64_t registers[16] = {[1] = handle, [2] = table, [4] = stack_base + 24};
    SkrX64RunResult result;
    for (unsigned mismatch = 0; mismatch <= 1; ++mismatch) {
        registers[1] = handle - mismatch;
        memset(stack, 0, sizeof stack);
        assert(skr_x64_run_machine(&machine, image.code_start, image.code_size, image.entry,
                                   registers, 16, SKR_X64_RUN_REFERENCE, &result) == SKR_X64_RUN_OK);
        assert(result.machine.registers[0] == mismatch);
        assert(!memcmp(stack + 32, system_table, 24));
    }
    skr_pe64_free(&image);
    puts("AMD64 EFI application: image handle and system table header: PASS");
}

static void make_elf(uint8_t image[4096 + sizeof guest_code]) {
    memset(image, 0, 4096 + sizeof guest_code);
    memcpy(image, "\x7f""ELF\x02\x01\x01", 7);
    put(image + 16, 2, 2);
    put(image + 18, 2, 62);
    put(image + 20, 4, 1);
    put(image + 24, 8, CODE_ADDRESS);
    put(image + 32, 8, 64);
    put(image + 52, 2, 64);
    put(image + 54, 2, 56);
    put(image + 56, 2, 1);
    put(image + 64, 4, 1);
    put(image + 68, 4, 5);
    put(image + 72, 8, 0x1000);
    put(image + 80, 8, CODE_ADDRESS);
    put(image + 88, 8, CODE_ADDRESS);
    put(image + 96, 8, sizeof guest_code);
    put(image + 104, 8, sizeof guest_code);
    put(image + 112, 8, 0x1000);
    memcpy(image + 4096, guest_code, sizeof guest_code);
}

static void put_elf_segment(uint8_t *header, unsigned flags, uint64_t address,
                            size_t offset, size_t file_size, size_t memory_size) {
    put(header, 4, 1); /* PT_LOAD */
    put(header + 4, 4, flags);
    put(header + 8, 8, offset);
    put(header + 16, 8, address);
    put(header + 24, 8, address);
    put(header + 32, 8, file_size);
    put(header + 40, 8, memory_size);
    put(header + 48, 8, 4096);
}

enum { SECTION_CODE_SIZE = 29 };

static void make_section_code(uint8_t out[SECTION_CODE_SIZE], uint64_t readonly,
                               uint64_t bss, uint64_t destination) {
    static const uint8_t bytes[SECTION_CODE_SIZE] = {
        0x48, 0x8b, 0x15, 0, 0, 0, 0, /* mov rdx,[bss] */
        0x48, 0x8b, 0x05, 0, 0, 0, 0, /* mov rax,[rodata] */
        0x48, 0x89, 0x05, 0, 0, 0, 0, /* mov [bss],rax */
        0x48, 0x8b, 0x05, 0, 0, 0, 0, /* mov rax,[bss] */
        0xc3
    };
    memcpy(out, bytes, sizeof bytes);
    put(out + 3, 4, bss - (CODE_ADDRESS + 7));
    put(out + 10, 4, readonly - (CODE_ADDRESS + 14));
    put(out + 17, 4, destination - (CODE_ADDRESS + 21));
    put(out + 24, 4, bss - (CODE_ADDRESS + 28));
}

static void make_segmented_elf(uint8_t image[0x3008], int deny_store) {
    memset(image, 0, 0x3008);
    make_elf(image);
    put(image + 56, 2, 3);
    const uint64_t readonly = CODE_ADDRESS + 0x1000;
    const uint64_t writable = CODE_ADDRESS + 0x2000;
    make_section_code(image + 0x1000, readonly, writable + 8,
                       deny_store ? readonly : writable + 8);
    put_elf_segment(image + 64, 5, CODE_ADDRESS, 0x1000,
                    SECTION_CODE_SIZE, SECTION_CODE_SIZE);
    put_elf_segment(image + 120, 4, readonly, 0x2000, 8, 8);
    put_elf_segment(image + 176, 6, writable, 0x3000, 8, 32);
    put(image + 0x2000, 8, UINT64_C(0x8877665544332211));
    put(image + 0x3000, 8, UINT64_MAX);
}

static void put_pe_section(uint8_t *header, const char *name, uint32_t rva,
                            uint32_t size, uint32_t raw, uint32_t flags) {
    memcpy(header, name, strlen(name));
    put(header + 8, 4, size);
    put(header + 12, 4, rva);
    put(header + 16, 4, raw ? 0x200 : 0);
    put(header + 20, 4, raw);
    put(header + 36, 4, flags);
}

static void make_sectioned_pe(uint8_t image[0xa00]) {
    memset(image, 0, 0xa00);
    make_pe(image, guest_code, sizeof guest_code);
    uint8_t *coff = image + 0x84;
    uint8_t *opt = coff + 20;
    uint8_t *sections = opt + 240;
    put(coff + 2, 2, 4);
    put(opt + 8, 4, 0x400);
    put(opt + 12, 4, 0x20);
    put(opt + 56, 4, 0x5000);
    put(opt + 60, 4, 0x400);
    memset(sections, 0, 4 * 40);
    put_pe_section(sections, ".text", 0x1000, SECTION_CODE_SIZE, 0x400, 0x60000020);
    put_pe_section(sections + 40, ".rdata", 0x2000, 8, 0x600, 0x40000040);
    put_pe_section(sections + 80, ".data", 0x3000, 8, 0x800, 0xc0000040);
    put_pe_section(sections + 120, ".bss", 0x4000, 0x20, 0, 0xc0000080);
    make_section_code(image + 0x400, GUEST_BASE + 0x2000,
                       GUEST_BASE + 0x4000, GUEST_BASE + 0x4000);
    put(image + 0x600, 8, UINT64_C(0x1020304050607080));
    put(image + 0x800, 8, UINT64_MAX);
}

static void verify_loaded(const uint8_t *code, size_t code_size,
                          uint64_t code_start, uint64_t entry) {
    SkrX64RunResult reference;
    assert(skr_x64_run_code(code, code_size, code_start, entry, 100,
                            SKR_X64_RUN_REFERENCE, &reference) == SKR_X64_RUN_OK);
    assert(reference.machine.registers[0] == EXPECTED_RAX);
    assert(reference.machine.registers[8] == UINT64_C(0x0100000000000002));
    assert(reference.instructions == 5 && reference.native_blocks == 0);
    assert(reference.guest_pc == CODE_ADDRESS + sizeof guest_code);
    assert(reference.machine.flags == (UINT64_C(1) << USIR_FLAG_PARITY));
    assert(reference.machine.defined_flags == (UINT64_C(1) << USIR_FLAG_COUNT) - 1);

    if (skr_native_code_capability() == SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        return;
    SkrX64RunResult native;
    assert(skr_x64_run_code(code, code_size, code_start, entry, 100,
                            SKR_X64_RUN_NATIVE, &native) == SKR_X64_RUN_OK);
    assert(native.instructions == reference.instructions &&
           native.native_blocks == 2 && native.cache_hits == 0);
    assert(native.guest_pc == reference.guest_pc);
    assert(native.machine.flags == reference.machine.flags &&
           native.machine.defined_flags == reference.machine.defined_flags);
    assert(!memcmp(native.machine.registers, reference.machine.registers,
                   sizeof native.machine.registers));
}

static void verify_stops(SkrX64RunMode mode) {
    const uint8_t loop[] = {0xeb, 0xfe};
    const uint8_t escape[] = {0xeb, 0x7f};
    const uint8_t unsupported[] = {0xb8, 7, 0, 0, 0, 0x0f, 0x0b};
    SkrX64RunResult result;
    assert(skr_x64_run_code(loop, sizeof loop, CODE_ADDRESS, CODE_ADDRESS, 5,
                            mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 5 && result.guest_pc == CODE_ADDRESS);
    if (mode == SKR_X64_RUN_NATIVE)
        assert(result.native_blocks == 5 && result.cache_hits == 4);
    assert(skr_x64_run_code(escape, sizeof escape, CODE_ADDRESS, CODE_ADDRESS, 5,
                            mode, &result) == SKR_X64_RUN_INVALID_PC);
    assert(result.instructions == 1 && result.guest_pc == CODE_ADDRESS + 129);
    assert(skr_x64_run_code(unsupported, sizeof unsupported, CODE_ADDRESS,
                            CODE_ADDRESS, 5, mode, &result) ==
           SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(result.instructions == 1 && result.guest_pc == CODE_ADDRESS + 5);
    assert(result.machine.registers[0] == 7);
}

static void verify_machine_memory(SkrX64RunMode mode) {
    uint8_t code[sizeof memory_code];
    memcpy(code, memory_code, sizeof code);
    const uint64_t stack_base = UINT64_C(0x700000000);
    const uint64_t value = UINT64_C(0xe1786a5240312abc);
    uint64_t registers[16] = {[4] = stack_base + 23};
    for (unsigned writable = 0; writable <= 1; ++writable) {
        SkrMachine machine = {0};
        uint8_t stack_bytes[32];
        memset(stack_bytes, 0xa5, sizeof stack_bytes);
        unsigned rights = SKR_MACHINE_READ | (writable ? SKR_MACHINE_WRITE : 0);
        assert(skr_machine_map_ram(&machine, CODE_ADDRESS, code, sizeof code,
                                   SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
        assert(skr_machine_map_ram(&machine, stack_base, stack_bytes,
                                   sizeof stack_bytes, rights) == SKR_MACHINE_OK);
        SkrX64RunResult result;
        SkrX64RunStatus status = skr_x64_run_machine(
            &machine, CODE_ADDRESS, sizeof code, CODE_ADDRESS, registers, 20, mode, &result);
        assert(!result.machine.memory && !result.machine.memory_size);
        assert(result.machine.registers[0] == value);
        if (writable) {
            assert(status == SKR_X64_RUN_OK && result.instructions == 5);
            assert(result.machine.registers[1] == value);
            assert(!memcmp(stack_bytes + 15, memory_code + 21, 8));
            assert(stack_bytes[14] == 0xa5 && stack_bytes[23] == 0xa5);
            if (mode == SKR_X64_RUN_NATIVE)
                assert(result.native_blocks == 4);
        } else {
            assert(status == SKR_X64_RUN_MEMORY_FAULT && result.instructions == 1);
            assert(result.guest_pc == CODE_ADDRESS + 7);
            assert(result.memory_status == SKR_MACHINE_PERMISSION);
            assert(result.memory_address == stack_base + 15 && result.memory_width == 8);
            for (size_t byte = 0; byte < sizeof stack_bytes; ++byte)
                assert(stack_bytes[byte] == 0xa5);
        }
    }
    SkrMachine non_executable = {0};
    SkrX64RunResult result;
    assert(skr_machine_map_ram(&non_executable, CODE_ADDRESS, code, sizeof code,
                               SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_x64_run_machine(&non_executable, CODE_ADDRESS, sizeof code,
                               CODE_ADDRESS, NULL, 20, mode, &result) ==
           SKR_X64_RUN_INVALID_PC);
    assert(result.memory_status == SKR_MACHINE_PERMISSION && result.instructions == 0);
}

static void verify_loop(SkrX64RunMode mode) {
    const uint8_t bytes[] = {
        0x41, 0xb8, 3, 0, 0, 0, /* mov r8d,3 */
        0x41, 0xb9, 1, 0, 0, 0, /* mov r9d,1 */
        0xeb, 0,                /* end the setup block */
        0x4d, 0x29, 0xc8,       /* sub r8,r9 */
        0x75, 0xfb,             /* jne to the subtraction */
        0x4c, 0x89, 0xc0,       /* mov rax,r8 */
        0xc3
    };
    SkrX64RunResult result;
    assert(skr_x64_run_code(bytes, sizeof bytes, CODE_ADDRESS, CODE_ADDRESS, 100,
                            mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 11 && result.guest_pc == CODE_ADDRESS + sizeof bytes);
    assert(result.machine.registers[0] == 0 && result.machine.registers[8] == 0);
    assert(result.machine.flags == ((UINT64_C(1) << USIR_FLAG_ZERO) |
                                     (UINT64_C(1) << USIR_FLAG_PARITY)));
    if (mode == SKR_X64_RUN_NATIVE)
        assert(result.native_blocks == 5 && result.cache_hits == 2);
}

static void verify_native_arithmetic(void) {
    const uint8_t opcodes[][2] = {{0x01, 0x03}, {0x29, 0x2b}, {0x21, 0x23},
                                  {0x09, 0x0b}, {0x31, 0x33}};
    const uint64_t cases[][2] = {
        {0, 1}, {UINT64_MAX, 1}, {UINT64_C(0x7fffffffffffffff), 1},
        {UINT64_C(0x8000000000000000), 1}, {0x0f, 1}, {0x10, 1},
        {UINT64_C(0x1020304050607080), UINT64_C(0x9a8b7c6d5e4f3021)}
    };
    uint8_t bytes[24] = {0x48, 0xb8};
    bytes[10] = 0x49;
    bytes[11] = 0xb8;
    bytes[22] = 0xc0;
    bytes[23] = 0xc3;
    for (size_t op = 0; op < sizeof opcodes / sizeof opcodes[0]; ++op) {
        for (size_t direction = 0; direction < 2; ++direction) {
            bytes[20] = direction ? 0x49 : 0x4c;
            bytes[21] = opcodes[op][direction];
            for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
                put(bytes + 2, 8, cases[sample][0]);
                put(bytes + 12, 8, cases[sample][1]);
                SkrX64RunResult reference, native;
                assert(skr_x64_run_code(bytes, sizeof bytes, CODE_ADDRESS, CODE_ADDRESS,
                                        16, SKR_X64_RUN_REFERENCE, &reference) ==
                       SKR_X64_RUN_OK);
                assert(skr_x64_run_code(bytes, sizeof bytes, CODE_ADDRESS, CODE_ADDRESS,
                                        16, SKR_X64_RUN_NATIVE, &native) == SKR_X64_RUN_OK);
                assert(native.machine.registers[0] == reference.machine.registers[0]);
                assert(native.machine.flags == reference.machine.flags);
                assert(native.machine.defined_flags == reference.machine.defined_flags);
                assert(native.instructions == 4 && native.native_blocks == 1);
            }
        }
    }
}

static void verify_native_conditions(void) {
    const uint8_t tails[] = {0xb8, 1, 0, 0, 0, 0xc3, 0xb8, 2, 0, 0, 0, 0xc3};
    for (unsigned near = 0; near <= 1; ++near) {
        size_t branch_size = near ? 6 : 2;
        uint8_t bytes[6 + sizeof tails];
        memcpy(bytes + branch_size, tails, sizeof tails);
        for (unsigned condition = 0; condition < 16; ++condition) {
            if (near) {
                bytes[0] = 0x0f;
                bytes[1] = (uint8_t)(0x80 + condition);
                put(bytes + 2, 4, 6);
            } else {
                bytes[0] = (uint8_t)(0x70 + condition);
                bytes[1] = 6;
            }
            SkrX64RunResult reference, native;
            assert(skr_x64_run_code(bytes, branch_size + sizeof tails, CODE_ADDRESS,
                                    CODE_ADDRESS, 16, SKR_X64_RUN_REFERENCE,
                                    &reference) == SKR_X64_RUN_OK);
            assert(skr_x64_run_code(bytes, branch_size + sizeof tails, CODE_ADDRESS,
                                    CODE_ADDRESS, 16, SKR_X64_RUN_NATIVE,
                                    &native) == SKR_X64_RUN_OK);
            assert(native.machine.registers[0] == reference.machine.registers[0]);
            assert(native.guest_pc == reference.guest_pc);
            assert(native.instructions == 3 && native.native_blocks == 2);
        }
    }
}

static void verify_wide_dispatch(void) {
    UsirProgram program;
    usir_program_init(&program);
    UsirType i1 = usir_type_integer(1);
    UsirType i64 = usir_type_integer(64);
    UsirValue cond = usir_emit_value(&program, USIR_OP_GET_FLAG, i1, NULL, 0, 0,
                                     USIR_FLAG_ZERO);
    UsirValue target = usir_emit_value(&program, USIR_OP_CONSTANT, i64, NULL, 0,
                                       UINT64_C(0x1122334455667788), 0);
    UsirValue other = usir_emit_value(&program, USIR_OP_CONSTANT, i64, NULL, 0,
                                      UINT64_C(0x8877665544332211), 0);
    const UsirValue dispatch[] = {cond, target, other};
    assert(cond && target && other);
    assert(usir_emit_effect(&program, USIR_OP_DISPATCH_IF, dispatch, 3, 0, 0) ==
           USIR_STATUS_OK);
    uint8_t code[256];
    SkrAarch64EmitResult emission;
    assert(skr_aarch64_emit_machine(&program, code, sizeof code, &emission) ==
           SKR_AARCH64_EMIT_OK);
    for (unsigned taken = 0; taken <= 1; ++taken) {
        UsirMachine reference = {0};
        reference.defined_flags = UINT64_C(1) << USIR_FLAG_ZERO;
        reference.flags = (uint64_t)taken << USIR_FLAG_ZERO;
        UsirMachine native = reference;
        assert(usir_execute(&program, &reference, NULL) == USIR_STATUS_OK);
        assert(reference.next_pc == (taken ? UINT64_C(0x1122334455667788)
                                            : UINT64_C(0x8877665544332211)));
        if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
            SkrNativeCodeResult execution;
            assert(skr_native_code_execute_machine(code, emission.code_size, &native,
                                                    &execution) == SKR_NATIVE_CODE_OK);
            assert(execution.machine_status == USIR_STATUS_OK && native.exited);
            assert(native.next_pc == reference.next_pc);
        }
    }
    usir_program_free(&program);
}

static void verify_direction_flag(SkrX64RunMode mode) {
    const uint64_t direction = UINT64_C(1) << USIR_FLAG_DIRECTION;
    const uint64_t arithmetic = (UINT64_C(1) << USIR_FLAG_PARITY) |
                                (UINT64_C(1) << USIR_FLAG_AUXILIARY) |
                                (UINT64_C(1) << USIR_FLAG_SIGN) |
                                (UINT64_C(1) << USIR_FLAG_OVERFLOW);
    for (unsigned set = 0; set <= 1; ++set) {
        uint8_t bytes[] = {
            0xb8, 0xff, 0xff, 0xff, 0x7f, /* mov eax,0x7fffffff */
            0xb9, 1, 0, 0, 0,           /* mov ecx,1 */
            0x01, 0xc8,                  /* add eax,ecx */
            0xfd, 0xfc, 0xc3            /* std; cld; ret */
        };
        if (set) bytes[sizeof bytes - 2] = 0xc3;
        const size_t size = sizeof bytes - set;
        SkrX64RunResult result;
        assert(skr_x64_run_code(bytes, size, CODE_ADDRESS, CODE_ADDRESS, 8, mode, &result) ==
               SKR_X64_RUN_OK);
        assert(result.instructions == 6 - set && result.guest_pc == CODE_ADDRESS + size);
        assert(result.machine.registers[0] == UINT64_C(0x80000000));
        assert(result.machine.flags == (arithmetic | (set ? direction : 0)));
        assert(result.machine.defined_flags == (UINT64_C(1) << USIR_FLAG_COUNT) - 1);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
    }
}

static void execute_flag_test_status(const uint8_t *bytes, size_t size, SkrX64RunMode mode,
                                     UsirStatus status, UsirMachine *machine) {
    UsirProgram program;
    SkrX64LiftResult lift;
    usir_program_init(&program);
    assert(skr_x64_lift_block(bytes, size, CODE_ADDRESS, &program, &lift) == USIR_STATUS_OK);
    assert(lift.instruction_count == 2 && lift.bytes_consumed == size);
    if (mode == SKR_X64_RUN_NATIVE) {
        uint8_t native_code[1024];
        SkrAarch64EmitResult emission;
        SkrNativeCodeResult execution;
        assert(skr_aarch64_emit_machine(&program, native_code, sizeof native_code, &emission) ==
               SKR_AARCH64_EMIT_OK);
        assert(skr_native_code_execute_machine(native_code, emission.code_size, machine,
                                                &execution) == SKR_NATIVE_CODE_OK);
        assert(execution.machine_status == status);
    } else {
        assert(usir_execute(&program, machine, NULL) == status);
    }
    if (status == USIR_STATUS_OK) assert(machine->exited && machine->next_pc == CODE_ADDRESS + size);
    else assert(!machine->exited);
    usir_program_free(&program);
}

static void execute_flag_test(const uint8_t *bytes, size_t size, SkrX64RunMode mode,
                              UsirMachine *machine) {
    execute_flag_test_status(bytes, size, mode, USIR_STATUS_OK, machine);
}

static void verify_direction_defined(SkrX64RunMode mode) {
    const uint64_t direction = UINT64_C(1) << USIR_FLAG_DIRECTION;
    const uint64_t other_values = (UINT64_C(1) << USIR_FLAG_CARRY) |
                                  (UINT64_C(1) << USIR_FLAG_ZERO) |
                                  (UINT64_C(1) << USIR_FLAG_OVERFLOW);
    const uint64_t other_defined = (UINT64_C(1) << USIR_FLAG_CARRY) |
                                   (UINT64_C(1) << USIR_FLAG_ZERO) |
                                   (UINT64_C(1) << USIR_FLAG_SIGN);
    for (unsigned set = 0; set <= 1; ++set) {
        const uint8_t bytes[] = {(uint8_t)(0xfc + set), 0xc3};
        UsirMachine machine = {
            .registers = {[0] = EXPECTED_RAX},
            .flags = other_values | (set ? 0 : direction),
            .defined_flags = other_defined
        };
        execute_flag_test(bytes, sizeof bytes, mode, &machine);
        assert(machine.flags == (other_values | (set ? direction : 0)));
        assert(machine.defined_flags == (other_defined | direction));
        assert(machine.registers[0] == EXPECTED_RAX);
    }
}

enum {
    TEST_CF = 1u << USIR_FLAG_CARRY,
    TEST_PF = 1u << USIR_FLAG_PARITY,
    TEST_AF = 1u << USIR_FLAG_AUXILIARY,
    TEST_ZF = 1u << USIR_FLAG_ZERO,
    TEST_SF = 1u << USIR_FLAG_SIGN,
    TEST_OF = 1u << USIR_FLAG_OVERFLOW,
    TEST_DF = 1u << USIR_FLAG_DIRECTION
};

static void verify_register_setcc(SkrX64RunMode mode) {
    const uint64_t required[] = {TEST_OF, TEST_CF, TEST_ZF, TEST_CF | TEST_ZF, TEST_SF,
                                 TEST_PF, TEST_SF | TEST_OF, TEST_ZF | TEST_SF | TEST_OF};
    const uint64_t predicates = TEST_CF | TEST_PF | TEST_ZF | TEST_SF | TEST_OF;
    const uint64_t rax = UINT64_C(0x112233445566a278);
    for (uint64_t values = 0; values <= predicates; ++values) {
        if (values & ~predicates) continue;
        const int carry = (values & TEST_CF) != 0;
        const int parity = (values & TEST_PF) != 0;
        const int zero = (values & TEST_ZF) != 0;
        const int sign = (values & TEST_SF) != 0;
        const int overflow = (values & TEST_OF) != 0;
        const int expected[] = {
            overflow, !overflow, carry, !carry, zero, !zero, carry || zero, !(carry || zero),
            sign, !sign, parity, !parity, sign != overflow, sign == overflow,
            zero || sign != overflow, !zero && sign == overflow
        };
        for (unsigned condition = 0; condition < 16; ++condition) {
            const uint8_t bytes[] = {0x0f, (uint8_t)(0x90 + condition), 0xc0, 0xc3};
            const uint64_t flags = values | TEST_AF | TEST_DF;
            const uint64_t defined = required[condition >> 1] | TEST_DF;
            UsirMachine machine = {
                .registers = {[0] = rax, [4] = UINT64_C(0xcb5691de7052489c)},
                .flags = flags, .defined_flags = defined
            };
            const uint64_t rsp = machine.registers[4];
            execute_flag_test(bytes, sizeof bytes, mode, &machine);
            assert(machine.registers[0] == ((rax & ~UINT64_C(0xff)) | (uint64_t)expected[condition]));
            assert(machine.registers[4] == rsp);
            assert(machine.flags == flags && machine.defined_flags == defined);
        }
    }

    const struct { uint8_t code[5]; unsigned length, reg, shift; } lanes[] = {
        {{0x0f, 0x94, 0xc4, 0xc3}, 4, 0, 8},       /* sete ah */
        {{0x0f, 0x94, 0xff, 0xc3}, 4, 3, 8},       /* sete bh, ignored ModR/M.reg */
        {{0x44, 0x0f, 0x94, 0xc4, 0xc3}, 5, 4, 0}, /* sete spl, ignored REX.R */
        {{0x41, 0x0f, 0x94, 0xc0, 0xc3}, 5, 8, 0}, /* sete r8b */
        {{0x41, 0x0f, 0x94, 0xc4, 0xc3}, 5, 12, 0} /* sete r12b */
    };
    for (size_t sample = 0; sample < sizeof lanes / sizeof lanes[0]; ++sample) {
        for (unsigned zero = 0; zero <= 1; ++zero) {
            const uint64_t flags = TEST_AF | TEST_CF | (zero ? TEST_ZF : 0);
            UsirMachine machine = {
                .registers = {[0] = rax, [3] = UINT64_C(0x5152535455565758),
                              [4] = UINT64_C(0xa1975482cf496318), [8] = UINT64_C(0x8877665544332211),
                              [12] = UINT64_C(0x12348765abcdef68)},
                .flags = flags, .defined_flags = TEST_ZF | TEST_AF
            };
            UsirMachine expected = machine;
            unsigned reg = lanes[sample].reg, shift = lanes[sample].shift;
            expected.registers[reg] &= ~(UINT64_C(0xff) << shift);
            expected.registers[reg] |= (uint64_t)zero << shift;
            execute_flag_test(lanes[sample].code, lanes[sample].length, mode, &machine);
            assert(!memcmp(machine.registers, expected.registers, sizeof machine.registers));
            assert(machine.flags == expected.flags && machine.defined_flags == expected.defined_flags);
        }
    }

    const uint8_t sete[] = {0x0f, 0x94, 0xc0, 0xc3};
    UsirMachine machine = {.registers = {[0] = rax}, .flags = TEST_ZF | TEST_DF, .defined_flags = TEST_DF};
    const UsirMachine before = machine;
    execute_flag_test_status(sete, sizeof sete, mode, USIR_STATUS_UNDEFINED_VALUE, &machine);
    assert(!memcmp(machine.registers, before.registers, sizeof machine.registers));
    assert(machine.flags == before.flags && machine.defined_flags == before.defined_flags);
}

static void verify_single_bit_shifts(SkrX64RunMode mode) {
    const uint8_t shl[] = {0xd1, 0xe0, 0xc3};       /* shl eax,1; ret */
    const uint8_t shr[] = {0x48, 0xd1, 0xe8, 0xc3}; /* shr rax,1; ret */
    const uint64_t all = (UINT64_C(1) << USIR_FLAG_COUNT) - 1;
    UsirMachine left = {
        .registers = {UINT64_C(0x456789ab81234567)},
        .flags = all,
        .defined_flags = all
    };
    execute_flag_test(shl, sizeof shl, mode, &left);
    assert(left.registers[0] == UINT64_C(0x02468ace));
    assert(left.defined_flags == (all & ~TEST_AF));
    assert((left.flags & left.defined_flags) == (TEST_CF | TEST_OF | TEST_DF));

    UsirMachine right = {
        .registers = {UINT64_C(0x8000000000000001)},
        .flags = TEST_DF,
        .defined_flags = TEST_DF
    };
    execute_flag_test(shr, sizeof shr, mode, &right);
    assert(right.registers[0] == UINT64_C(0x4000000000000000));
    assert(right.defined_flags == (all & ~TEST_AF));
    assert((right.flags & right.defined_flags) == (TEST_CF | TEST_PF | TEST_OF | TEST_DF));
}

static void verify_sbb_flags_and_widths(SkrX64RunMode mode) {
    const struct {
        uint8_t code[7];
        size_t length;
        unsigned destination;
        uint64_t original, rcx, output[2], flags[2];
    } cases[] = {
        {{0x19, 0xc0, 0xc3}, 3, 0, UINT64_C(0x456789ab00001210), 0,         /* sbb eax,eax */
         {0, UINT32_MAX}, {TEST_PF | TEST_ZF, TEST_CF | TEST_PF | TEST_AF | TEST_SF}},
        {{0x83, 0xd8, 0xff, 0xc3}, 4, 0, UINT64_C(0x456789ab00000000), 0,   /* sbb eax,-1 */
         {1, 0}, {TEST_CF | TEST_AF, TEST_CF | TEST_PF | TEST_AF | TEST_ZF}},
        {{0x66, 0x81, 0xd8, 1, 0, 0xc3}, 6, 0, UINT64_C(0x1122334455668000), 0, /* sbb ax,1 */
         {UINT64_C(0x1122334455667fff), UINT64_C(0x1122334455667ffe)},
         {TEST_PF | TEST_AF | TEST_OF, TEST_AF | TEST_OF}},
        {{0x80, 0xd8, 1, 0xc3}, 4, 0, UINT64_C(0x1122334455667710), 0,      /* sbb al,1 */
         {UINT64_C(0x112233445566770f), UINT64_C(0x112233445566770e)}, {TEST_PF | TEST_AF, TEST_AF}},
        {{0x18, 0xcc, 0xc3}, 3, 0, UINT64_C(0x123456789abc8055), 1,         /* sbb ah,cl */
         {UINT64_C(0x123456789abc7f55), UINT64_C(0x123456789abc7e55)},
         {TEST_AF | TEST_OF, TEST_PF | TEST_AF | TEST_OF}},
        {{0x40, 0x1a, 0xe1, 0xc3}, 4, 4, UINT64_C(0x0000306600103410), 1,   /* sbb spl,cl */
         {UINT64_C(0x000030660010340f), UINT64_C(0x000030660010340e)}, {TEST_PF | TEST_AF, TEST_AF}},
        {{0x4c, 0x1b, 0xd1, 0xc3}, 4, 10, UINT64_C(0x8000000000000000), UINT64_C(0x7fffffffffffffff),
         {1, 0}, {TEST_AF | TEST_OF, TEST_PF | TEST_AF | TEST_ZF | TEST_OF}},  /* sbb r10,rcx */
        {{0x1c, 0, 0xc3}, 3, 0, UINT64_C(0x1122334455667700), 0,            /* sbb al,0 */
         {UINT64_C(0x1122334455667700), UINT64_C(0x11223344556677ff)},
         {TEST_PF | TEST_ZF, TEST_CF | TEST_PF | TEST_AF | TEST_SF}},
        {{0x48, 0x1d, 0, 0, 0, 0x80, 0xc3}, 7, 0, UINT64_C(0x80000000), 0,  /* sbb rax,signext(imm32) */
         {UINT64_C(0x100000000), UINT32_MAX}, {TEST_CF | TEST_PF, TEST_CF | TEST_PF | TEST_AF}}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        for (unsigned carry = 0; carry <= 1; ++carry) {
            UsirMachine machine = {
                .registers = {[1] = cases[sample].rcx, [3] = EXPECTED_RAX},
                .flags = (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)TEST_CF) | carry * TEST_CF,
                .defined_flags = TEST_CF | TEST_DF
            };
            machine.registers[cases[sample].destination] = cases[sample].original;
            uint64_t expected[32];
            memcpy(expected, machine.registers, sizeof expected);
            expected[cases[sample].destination] = cases[sample].output[carry];
            execute_flag_test(cases[sample].code, cases[sample].length, mode, &machine);
            assert(!memcmp(machine.registers, expected, sizeof expected));
            assert(machine.flags == (cases[sample].flags[carry] | TEST_DF));
            assert(machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        }
    }

    const uint8_t bytes[] = {0x83, 0xd8, 0xff, 0xc3};
    UsirMachine machine = {.registers = {[0] = EXPECTED_RAX}, .next_pc = UINT64_C(0x12345),
                           .flags = TEST_CF | TEST_SF | TEST_DF, .defined_flags = TEST_SF | TEST_DF};
    const UsirMachine before = machine;
    execute_flag_test_status(bytes, sizeof bytes, mode, USIR_STATUS_UNDEFINED_VALUE, &machine);
    assert(!memcmp(machine.registers, before.registers, sizeof machine.registers));
    assert(machine.flags == before.flags && machine.defined_flags == before.defined_flags);
    assert(machine.next_pc == before.next_pc);
}

static void verify_register_dec_not(SkrX64RunMode mode) {
    for (unsigned wide = 0; wide <= 1; ++wide) {
        const uint8_t dec[] = {0x49, 0xff, wide ? 0xcb : 0xc8, 0xc3};
        const size_t start = wide ? 0 : 1;
        const unsigned dec_register = wide ? 11 : 0;
        const uint64_t sign = wide ? UINT64_C(0x8000000000000000) : UINT64_C(0x80000000);
        const uint64_t initial = wide ? sign : sign | UINT64_C(0x1234567800000000);
        for (unsigned carry = 0; carry <= 1; ++carry) {
            for (unsigned defined = 0; defined <= 1; ++defined) {
                UsirMachine machine = {
                    .flags = TEST_DF | TEST_SF | TEST_ZF | carry * TEST_CF,
                    .defined_flags = TEST_DF | defined * TEST_CF
                };
                machine.registers[dec_register] = initial;
                execute_flag_test(dec + start, sizeof dec - start, mode, &machine);
                assert(machine.registers[dec_register] == sign - 1);
                assert(machine.flags == (TEST_DF | TEST_OF | TEST_PF | TEST_AF | carry * TEST_CF));
                assert(machine.defined_flags ==
                       ((SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)TEST_CF) | defined * TEST_CF));
            }
        }

        const uint8_t not[] = {wide ? 0x49 : 0x41, 0xf7, 0xd3, 0xc3};
        const uint64_t operand = UINT64_C(0x0102030405060708);
        const uint64_t flags = TEST_CF | TEST_AF | TEST_SF | TEST_DF;
        const uint64_t defined = TEST_PF | TEST_AF | TEST_ZF | TEST_OF;
        UsirMachine machine = {.registers = {[11] = operand}, .flags = flags,
                               .defined_flags = defined};
        execute_flag_test(not, sizeof not, mode, &machine);
        assert(machine.registers[11] == (wide ? ~operand : (uint32_t)~operand));
        assert(machine.flags == flags && machine.defined_flags == defined);
    }
}

static void verify_register_immediate_groups(SkrX64RunMode mode) {
    for (unsigned wide = 0; wide <= 1; ++wide) {
        const size_t start = wide ? 0 : 1;
        const unsigned reg = wide ? 11 : 0;
        const uint64_t sign = wide ? UINT64_C(0x8000000000000000) : UINT64_C(0x80000000);
        const uint64_t mask = wide ? UINT64_MAX : UINT32_MAX;
        const uint64_t upper = wide ? 0 : UINT64_C(0x1234567800000000);
        const struct {
            unsigned group;
            int immediate;
            uint64_t input, output, flags, undefined;
        } vectors[] = {
            {0, -1, 1, 0, TEST_CF | TEST_PF | TEST_AF | TEST_ZF, 0}, /* add */
            {1, -1, 0, mask, TEST_PF | TEST_SF, TEST_AF},             /* or */
            {4, -2, sign | 7, sign | 6, TEST_PF | TEST_SF, TEST_AF}, /* and */
            {5, -1, 0, 1, TEST_CF | TEST_AF, 0},                     /* sub */
            {6, -1, mask, 0, TEST_PF | TEST_ZF, TEST_AF},             /* xor */
            {7, -1, mask, upper | mask, TEST_PF | TEST_ZF, 0}        /* cmp */
        };
        for (unsigned short_imm = 0; short_imm <= 1; ++short_imm) {
            const size_t immediate_size = short_imm ? 1 : 4;
            for (size_t sample = 0; sample < sizeof vectors / sizeof vectors[0]; ++sample) {
                uint8_t bytes[8] = {0x49, short_imm ? 0x83 : 0x81, 0};
                bytes[2] = (uint8_t)(0xc0 | (vectors[sample].group << 3) | (reg & 7));
                put(bytes + 3, immediate_size, (uint64_t)vectors[sample].immediate);
                bytes[3 + immediate_size] = 0xc3;
                UsirMachine machine = {.flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
                                       .defined_flags = TEST_DF};
                machine.registers[reg] = upper | vectors[sample].input;
                execute_flag_test(bytes + start, 4 + immediate_size - start, mode, &machine);
                assert(machine.registers[reg] == vectors[sample].output);
                assert(machine.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~vectors[sample].undefined));
                assert((machine.flags & machine.defined_flags) == (vectors[sample].flags | TEST_DF));
            }
        }
    }

    const uint8_t wide_immediate[] = {0x49, 0x81, 0xc3, 0, 0, 0, 0x80, 0xc3};
    UsirMachine machine = {.registers = {[11] = UINT64_C(0x80000000)},
                           .defined_flags = TEST_DF};
    execute_flag_test(wide_immediate, sizeof wide_immediate, mode, &machine);
    assert(machine.registers[11] == 0);
    assert(machine.flags == (TEST_CF | TEST_PF | TEST_ZF));
    assert(machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
}

static void verify_cmp_al_immediate(SkrX64RunMode mode) {
    const uint64_t upper_rax = UINT64_C(0xa123456789abde00);
    const struct { uint8_t al, immediate; unsigned flags; } cases[] = {
        {0x10, 0x0f, TEST_AF},                         /* Linux CMP, difference 0x01 */
        {0x0e, 0x0f, TEST_CF | TEST_PF | TEST_AF | TEST_SF}, /* unsigned borrow, 0xff */
        {0x0f, 0x0f, TEST_PF | TEST_ZF},               /* equality, even parity */
        {0x80, 0x01, TEST_AF | TEST_OF},               /* signed underflow, 0x7f */
        {0x7f, 0xff, TEST_CF | TEST_SF | TEST_OF}       /* signed overflow, 0x80 */
    };
    const size_t lengths[] = {3, 4, 4, 5};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const uint8_t immediate = cases[sample].immediate;
        const uint8_t encodings[][5] = {
            {0x3c, immediate, 0xc3},
            {0x66, 0x3c, immediate, 0xc3},
            {0x49, 0x3c, immediate, 0xc3},
            {0x66, 0x49, 0x3c, immediate, 0xc3}
        };
        const uint64_t rax = upper_rax | cases[sample].al;
        for (size_t encoding = 0; encoding < sizeof lengths / sizeof lengths[0]; ++encoding) {
            UsirMachine machine = {
                .registers = {[0] = rax, [8] = EXPECTED_RAX},
                .flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
                .defined_flags = TEST_DF
            };
            execute_flag_test(encodings[encoding], lengths[encoding], mode, &machine);
            assert(machine.registers[0] == rax && machine.registers[8] == EXPECTED_RAX);
            assert(machine.flags == (cases[sample].flags | TEST_DF));
            assert(machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        }
    }
}

static void verify_imul_immediate(SkrX64RunMode mode) {
    const uint64_t overflow = TEST_CF | TEST_OF;
    const uint64_t sign64 = UINT64_C(0x8000000000000000);
    const struct {
        uint8_t bytes[8];
        size_t length;
        unsigned destination, source;
        uint64_t input, product, flags;
    } cases[] = {
        {{0x6b, 0xff, 0x38, 0xc3}, 4, 7, 7,
         UINT64_C(0xfedcba9800000003), 168, 0}, /* Linux: imul edi,edi,56 */
        {{0x45, 0x6b, 0xd4, 0xfd, 0xc3}, 5, 10, 12,
         UINT64_C(0xabcdef0100000007), UINT64_C(0xffffffeb), 0}, /* imul r10d,r12d,-3 */
        {{0x69, 0xc2, 0xff, 0xff, 0xff, 0xff, 0xc3}, 7, 0, 2,
         UINT64_C(0xfedcba9880000000), UINT64_C(0x80000000), overflow},
        {{0x69, 0xc2, 0xff, 0xff, 0xff, 0xff, 0xc3}, 7, 0, 2,
         UINT64_C(0xfedcba987fffffff), UINT64_C(0x80000001), 0},
        {{0x4d, 0x6b, 0xcc, 0xff, 0xc3}, 5, 9, 12, sign64, sign64, overflow},
        {{0x4d, 0x6b, 0xcc, 0xff, 0xc3}, 5, 9, 12, sign64 - 1, sign64 + 1, 0},
        {{0x4d, 0x69, 0xc1, 0, 0, 0, 0x80, 0xc3}, 8, 8, 9,
         3, UINT64_C(0xfffffffe80000000), 0}, /* imul r8,r9,-2147483648 */
        {{0x4d, 0x6b, 0xcc, 0x00, 0xc3}, 5, 9, 12, sign64, 0, 0},
        {{0x4d, 0x6b, 0xcc, 0x02, 0xc3}, 5, 9, 12, sign64, 0, overflow}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned destination = cases[sample].destination;
        for (unsigned set = 0; set <= 1; ++set) {
            const uint64_t direction = set ? TEST_DF : 0;
            UsirMachine machine = {
                .flags = set ? SKR_X64_SYSTEM_DEFINED_FLAGS : 0,
                .defined_flags = set ? SKR_X64_SYSTEM_DEFINED_FLAGS
                                     : SKR_X64_SYSTEM_DEFINED_FLAGS & ~(overflow | TEST_DF)
            };
            machine.registers[destination] = UINT64_MAX;
            machine.registers[cases[sample].source] = cases[sample].input;
            UsirMachine expected = machine;
            expected.registers[destination] = cases[sample].product;
            execute_flag_test(cases[sample].bytes, cases[sample].length, mode, &machine);
            assert(!memcmp(machine.registers, expected.registers, sizeof machine.registers));
            assert(machine.defined_flags == (overflow | direction));
            assert((machine.flags & machine.defined_flags) == (cases[sample].flags | direction));
        }
    }

    const struct { uint8_t bytes[6]; size_t length; unsigned needs_more; } rejected[] = {
        {{0x66, 0x6b, 0xff, 0x38}, 4, 0}, /* 16-bit operand */
        {{0x66, 0x69, 0xff, 0x38, 0}, 5, 0},
        {{0x6b, 0x3f}, 2, 1},             /* memory operand with missing imm8 */
        {{0x69, 0x3f, 0x38, 0, 0}, 5, 1}, /* memory operand with truncated imm32 */
        {{0x6b, 0xff}, 2, 1},             /* missing imm8 */
        {{0x48, 0x69, 0xff, 0x38, 0, 0}, 6, 1} /* truncated imm32 */
    };
    UsirProgram program;
    usir_program_init(&program);
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        SkrX64LiftResult lift;
        assert(skr_x64_lift_block(rejected[sample].bytes, rejected[sample].length,
                                  CODE_ADDRESS, &program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(lift.end == SKR_X64_LIFT_UNSUPPORTED && lift.needs_more == rejected[sample].needs_more);
        assert(!lift.bytes_consumed && !program.instruction_count);
    }
    usir_program_free(&program);
}

static void verify_accumulator_and_shift(SkrX64RunMode mode) {
    const uint64_t imm32 = UINT64_C(0x80000000);
    const uint64_t old_flags = TEST_CF | TEST_AF | TEST_SF | TEST_OF | TEST_DF;
    const uint64_t old_defined = TEST_PF | TEST_AF | TEST_ZF | TEST_SF | TEST_DF;
    const uint64_t shift_defined = TEST_CF | TEST_PF | TEST_ZF | TEST_SF | TEST_DF;
    for (unsigned wide = 0; wide <= 1; ++wide) {
        const size_t start = wide ? 0 : 1;
        const uint64_t sign = wide ? UINT64_C(0x8000000000000000) : imm32;
        const uint64_t immediate = wide ? UINT64_C(0xffffffff80000000) : imm32;
        const uint64_t upper = wide ? 0 : UINT64_C(0x1234567800000000);
        const uint64_t narrow_overflow = wide ? 0 : TEST_OF;
        const struct {
            uint8_t opcode;
            uint64_t input, output, flags, undefined;
        } arithmetic[] = {
            {0x05, imm32, 0, TEST_CF | TEST_PF | TEST_ZF | narrow_overflow, 0}, /* ADD */
            {0x0d, 7, immediate | 7, TEST_SF, TEST_AF},                        /* OR */
            {0x25, sign | imm32 | 0x37, sign | imm32, TEST_PF | TEST_SF, TEST_AF}, /* AND */
            {0x2d, 0, imm32, TEST_CF | TEST_PF | (wide ? 0 : TEST_SF | TEST_OF), 0}, /* SUB */
            {0x35, imm32, immediate ^ imm32, TEST_PF | (wide ? TEST_SF : TEST_ZF), TEST_AF}, /* XOR */
            {0x3d, immediate, upper | immediate, TEST_PF | TEST_ZF, 0}          /* CMP */
        };
        for (size_t sample = 0; sample < sizeof arithmetic / sizeof arithmetic[0]; ++sample) {
            const uint8_t bytes[] = {0x48, arithmetic[sample].opcode, 0, 0, 0, 0x80, 0xc3};
            UsirMachine machine = {
                .registers = {[0] = upper | arithmetic[sample].input, [3] = EXPECTED_RAX},
                .flags = old_flags, .defined_flags = old_defined
            };
            execute_flag_test(bytes + start, sizeof bytes - start, mode, &machine);
            assert(machine.registers[0] == arithmetic[sample].output);
            assert(machine.registers[3] == EXPECTED_RAX);
            assert(machine.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~arithmetic[sample].undefined));
            assert((machine.flags & machine.defined_flags) == (arithmetic[sample].flags | TEST_DF));
        }

        const unsigned reg = wide ? 11 : 0;
        const struct {
            unsigned count;
            uint64_t input, output, flags, defined;
        } shifts[] = {
            {0, sign | 3, sign | 3, old_flags, old_defined},
            {wide ? 64u : 32u, sign | 3, sign | 3, old_flags, old_defined},
            {wide ? 65u : 33u, sign | 3, (sign >> 1) | 1, TEST_DF | TEST_CF | TEST_OF, shift_defined | TEST_OF},
            {1, 1, 0, TEST_DF | TEST_CF | TEST_PF | TEST_ZF, shift_defined | TEST_OF},
            {2, 4, 1, TEST_DF, shift_defined},
            {4, 8, 0, TEST_DF | TEST_CF | TEST_PF | TEST_ZF, shift_defined},
            {255, sign | (sign >> 1), 1, TEST_DF | TEST_CF, shift_defined},
            {32, wide ? UINT64_C(0x1234567880000000) : imm32,
                 wide ? UINT64_C(0x12345678) : imm32,
                 wide ? TEST_DF | TEST_CF | TEST_PF : old_flags,
                 wide ? shift_defined : old_defined}
        };
        for (size_t sample = 0; sample < sizeof shifts / sizeof shifts[0]; ++sample) {
            const uint8_t bytes[] = {0x49, 0xc1, wide ? 0xeb : 0xe8, (uint8_t)shifts[sample].count, 0xc3};
            UsirMachine machine = {.registers = {[3] = EXPECTED_RAX},
                                   .flags = old_flags, .defined_flags = old_defined};
            machine.registers[reg] = upper | shifts[sample].input;
            execute_flag_test(bytes + start, sizeof bytes - start, mode, &machine);
            assert(machine.registers[reg] == shifts[sample].output);
            assert(machine.registers[3] == EXPECTED_RAX);
            assert(machine.defined_flags == shifts[sample].defined);
            if (!(shifts[sample].count & (wide ? 63u : 31u)))
                assert(machine.flags == shifts[sample].flags);
            else
                assert((machine.flags & machine.defined_flags) == shifts[sample].flags);
        }
    }
}

static void verify_left_shift(SkrX64RunMode mode) {
    const uint64_t old_flags = TEST_CF | TEST_AF | TEST_OF | TEST_DF;
    const uint64_t defined = TEST_CF | TEST_PF | TEST_ZF | TEST_SF | TEST_DF;
    for (unsigned wide = 0; wide <= 1; ++wide) {
        const unsigned width = wide ? 64 : 32;
        const size_t start = wide ? 0 : 1;
        const unsigned reg = wide ? 11 : 0;
        const uint64_t sign = UINT64_C(1) << (width - 1);
        const uint64_t upper = wide ? 0 : UINT64_C(0x8756432100000000);
        const struct { unsigned count; uint64_t input, output, flags; } cases[] = {
            {0, sign | 3, sign | 3, old_flags},
            {width, sign | 3, sign | 3, old_flags},
            {width + 1, sign | 1, 2, TEST_DF | TEST_CF | TEST_OF},
            {1, sign >> 1, sign, TEST_DF | TEST_PF | TEST_SF | TEST_OF},
            {1, sign | (sign >> 1), sign, TEST_DF | TEST_CF | TEST_PF | TEST_SF},
            {2, sign >> 1, 0, TEST_DF | TEST_CF | TEST_PF | TEST_ZF},
            {255, 3, sign, TEST_DF | TEST_CF | TEST_PF | TEST_SF}
        };
        for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
            const uint8_t bytes[] = {0x49, 0xc1, wide ? 0xe3 : 0xe0, (uint8_t)cases[sample].count, 0xc3};
            UsirMachine machine = {.flags = old_flags, .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS};
            machine.registers[reg] = upper | cases[sample].input;
            execute_flag_test(bytes + start, sizeof bytes - start, mode, &machine);
            unsigned count = cases[sample].count & (width - 1);
            uint64_t expected_defined = count == 0 ? SKR_X64_SYSTEM_DEFINED_FLAGS
                                                  : defined | (count == 1 ? TEST_OF : 0);
            assert(machine.registers[reg] == cases[sample].output);
            assert(machine.defined_flags == expected_defined);
            assert((machine.flags & expected_defined) == cases[sample].flags);
        }
    }
}

static void verify_cl_shifts(SkrX64RunMode mode) {
    const uint64_t flags = TEST_CF | TEST_PF | TEST_AF | TEST_OF | TEST_DF;
    for (unsigned wide = 0; wide <= 1; ++wide) {
        const unsigned width = wide ? 64 : 32;
        const size_t start = !wide;
        const unsigned counts[] = {0, 1, 2, width - 1, width, width + 1, 255};
        for (unsigned left = 0; left <= 1; ++left) {
            const uint8_t modrm = left ? 0xe0 : 0xe8;
            const uint8_t dynamic[] = {0x48, 0xd3, modrm, 0xc3};
            for (size_t sample = 0; sample < sizeof counts / sizeof counts[0]; ++sample) {
                uint8_t literal[] = {0x48, 0xc1, modrm, (uint8_t)counts[sample], 0xc3};
                UsirMachine expected = {
                    .registers = {[0] = UINT64_C(0xd9157205fb803517),
                                  [1] = UINT64_C(0xbadc0ffee1d2c300) | counts[sample]},
                    .flags = flags,
                    .defined_flags = TEST_PF | TEST_AF | TEST_DF
                };
                UsirMachine observed = expected;
                execute_flag_test(literal + start, sizeof literal - start,
                                  SKR_X64_RUN_REFERENCE, &expected);
                execute_flag_test(dynamic + start, sizeof dynamic - start, mode, &observed);
                assert(!memcmp(expected.registers, observed.registers, sizeof observed.registers));
                assert(expected.flags == observed.flags);
                assert(expected.defined_flags == observed.defined_flags);
            }
        }
    }

    const uint8_t alias[] = {0x48, 0xd3, 0xe1, 0xc3}; /* shl rcx,cl */
    UsirMachine machine = {.registers = {[1] = UINT64_C(0x1000000000000001)}};
    execute_flag_test(alias, sizeof alias, mode, &machine);
    assert(machine.registers[1] == UINT64_C(0x2000000000000002));
}

static void verify_arithmetic_right_shift(SkrX64RunMode mode) {
    const uint64_t old_flags = TEST_CF | TEST_AF | TEST_OF | TEST_DF;
    const uint64_t old_defined = TEST_PF | TEST_OF | TEST_DF;
    const uint64_t shift_defined = TEST_CF | TEST_PF | TEST_ZF | TEST_SF | TEST_DF;
    for (unsigned wide = 0; wide <= 1; ++wide) {
        const unsigned width = wide ? 64 : 32;
        const size_t start = !wide;
        const uint64_t sign = UINT64_C(1) << (width - 1);
        const uint64_t top_two = sign | (sign >> 1);
        const uint64_t top_three = top_two | (sign >> 2);
        const uint64_t mask = wide ? UINT64_MAX : UINT32_MAX;
        const uint64_t upper = wide ? 0 : UINT64_C(0x8756432100000000);
        const struct { unsigned count; uint64_t input, output, flags; } cases[] = {
            {0, sign | 0x25, sign | 0x25, 0},
            {width, sign | 0x25, sign | 0x25, 0},
            {1, sign | 1, top_two, TEST_CF | TEST_PF | TEST_SF},
            {1, 3, 1, TEST_CF},
            {width + 1, sign | 1, top_two, TEST_CF | TEST_PF | TEST_SF},
            {2, sign | 2, top_three, TEST_CF | TEST_PF | TEST_SF},
            {2, sign | 1, top_three, TEST_PF | TEST_SF},
            {2, 2, 0, TEST_CF | TEST_PF | TEST_ZF},
            {255, top_two | 1, mask, TEST_CF | TEST_PF | TEST_SF}
        };
        for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
            const uint8_t literal[] = {0x48, 0xc1, 0xf9, (uint8_t)cases[sample].count, 0xc3}; /* SAR (R|E)CX,imm8 */
            const uint8_t dynamic[] = {0x48, 0xd3, 0xf8, 0xc3}; /* SAR (R|E)AX,CL */
            const uint8_t single[] = {0x48, 0xd1, 0xf9, 0xc3};  /* SAR (R|E)CX,1 */
            const uint8_t *forms[] = {literal, dynamic, single};
            const size_t lengths[] = {sizeof literal, sizeof dynamic, sizeof single};
            const size_t form_count = cases[sample].count == 1 ? 3 : 2;
            for (size_t form = 0; form < form_count; ++form) {
                const unsigned destination = forms[form] == dynamic ? 0 : 1;
                UsirMachine machine = {
                    .registers = {[0] = EXPECTED_RAX,
                                  [1] = UINT64_C(0xbadc0ffee1d2c300) | cases[sample].count},
                    .flags = old_flags, .defined_flags = old_defined
                };
                machine.registers[destination] = upper | cases[sample].input;
                uint64_t expected[32];
                memcpy(expected, machine.registers, sizeof expected);
                expected[destination] = cases[sample].output;
                execute_flag_test(forms[form] + start, lengths[form] - start, mode, &machine);
                assert(!memcmp(expected, machine.registers, sizeof expected));
                const unsigned count = cases[sample].count & (width - 1);
                if (!count) {
                    assert(machine.flags == old_flags && machine.defined_flags == old_defined);
                } else {
                    assert(machine.defined_flags == (shift_defined | (count == 1 ? TEST_OF : 0)));
                    assert((machine.flags & machine.defined_flags) == (cases[sample].flags | TEST_DF));
                }
            }
        }
    }

    const uint8_t alias[] = {0x48, 0xd3, 0xf9, 0xc3}; /* SAR RCX,CL */
    UsirMachine machine = {.registers = {[1] = UINT64_C(0x8000000000000002)},
                           .flags = TEST_DF, .defined_flags = TEST_DF};
    execute_flag_test(alias, sizeof alias, mode, &machine);
    assert(machine.registers[1] == UINT64_C(0xe000000000000000));
    assert(machine.defined_flags == shift_defined);
    assert((machine.flags & shift_defined) == (TEST_CF | TEST_PF | TEST_SF | TEST_DF));
}

static void verify_negate_accumulator_test_nop(SkrX64RunMode mode) {
    static const struct {
        uint8_t code[10];
        size_t length;
        uint64_t initial, result, flags, undefined;
    } cases[] = {
        {{0x48, 0xf7, 0xd8, 0xc3}, 4,
         UINT64_C(0x8000000000000000), UINT64_C(0x8000000000000000), TEST_CF | TEST_PF | TEST_SF | TEST_OF, 0},
        {{0x66, 0xf7, 0xd8, 0xc3}, 4,
         UINT64_C(0x9988776655440001), UINT64_C(0x998877665544ffff), TEST_CF | TEST_PF | TEST_AF | TEST_SF, 0},
        {{0xa8, 0x80, 0xc3}, 3,
         UINT64_C(0x9988776655440080), UINT64_C(0x9988776655440080), TEST_SF, TEST_AF},
        {{0x48, 0xa9, 0, 0, 0, 0x80, 0xc3}, 7,
         UINT64_C(0x8000000000000000), UINT64_C(0x8000000000000000), TEST_PF | TEST_SF, TEST_AF},
        {{0x66, 0x0f, 0x1f, 0x84, 0, 0, 0, 0, 0, 0xc3}, 10,
         UINT64_C(0x0000800000000000), UINT64_C(0x0000800000000000), TEST_CF | TEST_OF, 0}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        UsirMachine machine = {.registers = {[0] = cases[sample].initial},
                               .flags = TEST_CF | TEST_OF | TEST_DF,
                               .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS};
        execute_flag_test(cases[sample].code, cases[sample].length, mode, &machine);
        assert(machine.registers[0] == cases[sample].result);
        assert(machine.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~cases[sample].undefined));
        assert((machine.flags & machine.defined_flags) == (cases[sample].flags | TEST_DF));
    }
}

static void verify_narrow_register_compares(SkrX64RunMode mode) {
    const uint8_t cmp[] = {0x40, 0x38, 0xc4, 0xc3};
    const uint8_t test[] = {0x40, 0x84, 0xc4, 0xc3};
    for (unsigned rex = 0; rex <= 1; ++rex) {
        const size_t start = !rex;
        UsirMachine machine = {
            .registers = {[0] = UINT64_C(0x8899aabbccdd8001), [4] = UINT64_C(0x12345001)},
            .flags = TEST_DF,
        };
        execute_flag_test(cmp + start, sizeof cmp - start, mode, &machine);
        assert(machine.registers[0] == UINT64_C(0x8899aabbccdd8001));
        assert(machine.registers[4] == UINT64_C(0x12345001));
        const uint64_t flags = rex ? TEST_PF | TEST_ZF : TEST_AF | TEST_OF;
        assert((machine.flags & (SKR_X64_SYSTEM_DEFINED_FLAGS & ~TEST_DF)) == flags);

        execute_flag_test(test + start, sizeof test - start, mode, &machine);
        assert(machine.registers[0] == UINT64_C(0x8899aabbccdd8001));
        assert(machine.registers[4] == UINT64_C(0x12345001));
        assert((machine.defined_flags & (SKR_X64_SYSTEM_DEFINED_FLAGS & ~TEST_DF)) ==
               (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(TEST_DF | TEST_AF)));
        assert((machine.flags & machine.defined_flags & ~TEST_DF) ==
               (rex ? 0 : TEST_PF | TEST_ZF));
    }
    const uint8_t test_word[] = {0x66, 0x85, 0xc8, 0xc3};
    UsirMachine machine = {
        .registers = {[0] = UINT64_C(0xaabbccddee128000), [1] = UINT64_C(0x1122334455668000)}
    };
    execute_flag_test(test_word, sizeof test_word, mode, &machine);
    assert(machine.registers[0] == UINT64_C(0xaabbccddee128000));
    assert(machine.registers[1] == UINT64_C(0x1122334455668000));
    assert((machine.flags & machine.defined_flags) == (TEST_PF | TEST_SF));
}

static void verify_register_test_compare(SkrX64RunMode mode) {
    for (unsigned wide = 0; wide <= 1; ++wide) {
        const uint64_t sign = wide ? UINT64_C(0x8000000000000000) : UINT64_C(0x80000000);
        const uint64_t upper_rm = wide ? 0 : UINT64_C(0xabcdef0100000000);
        const uint64_t upper_reg = wide ? 0 : UINT64_C(0xfedcba9800000000);
        const unsigned rm = wide ? 8 : 0;
        const unsigned reg = wide ? 9 : 1;
        const size_t start = wide ? 0 : 1;
        const struct {
            uint8_t opcode;
            uint64_t rm_value, reg_value, flags;
        } vectors[] = {
            {0x85, sign, 1, TEST_PF | TEST_ZF},             /* TEST: zero */
            {0x85, sign | 3, sign | 1, TEST_SF},           /* TEST: negative, odd parity */
            {0x39, sign, 1, TEST_OF | TEST_PF | TEST_AF},  /* CMP r/m, reg: signed underflow */
            {0x3b, sign, 1, TEST_CF | TEST_OF | TEST_SF},  /* CMP reg, r/m: opposite order */
            {0x3b, 7, 7, TEST_PF | TEST_ZF}                /* CMP: equal at operand width */
        };
        for (size_t sample = 0; sample < sizeof vectors / sizeof vectors[0]; ++sample) {
            const uint8_t bytes[] = {0x4d, vectors[sample].opcode, 0xc8, 0xc3};
            const uint64_t left = upper_rm | vectors[sample].rm_value;
            const uint64_t right = upper_reg | vectors[sample].reg_value;
            const uint64_t undefined = vectors[sample].opcode == 0x85 ? TEST_AF : 0;
            for (unsigned auxiliary = 0; auxiliary <= 1; ++auxiliary) {
                const uint64_t old_flags = TEST_CF | TEST_PF | TEST_ZF | TEST_SF | TEST_OF |
                                           TEST_DF | auxiliary * TEST_AF;
                const uint64_t direction_defined = auxiliary ? TEST_DF : 0;
                UsirMachine machine = {
                    .flags = old_flags, .defined_flags = TEST_AF | direction_defined
                };
                machine.registers[rm] = left;
                machine.registers[reg] = right;
                execute_flag_test(bytes + start, sizeof bytes - start, mode, &machine);
                assert(machine.registers[rm] == left && machine.registers[reg] == right);
                assert(machine.flags == (vectors[sample].flags | TEST_DF | (old_flags & undefined)));
                assert(machine.defined_flags ==
                       ((SKR_X64_SYSTEM_DEFINED_FLAGS & ~((uint64_t)TEST_DF | undefined)) |
                        direction_defined));
            }
        }
    }
}

static void verify_effective_address(SkrX64RunMode mode) {
    static const uint8_t code[] = {
        0xfd,                                            /* std */
        0x49, 0xbc, 0xf0, 0xff, 0xff, 0xff, 0, 0, 0x34, 0x12, /* mov r12,imm64 */
        0x41, 0xbd, 9, 0, 0, 0,                          /* mov r13d,9 */
        0x47, 0x8d, 0x5c, 0xac, 0xf0,                    /* lea r11d,[r12+r13*4-16] */
        0x4b, 0x8d, 0x44, 0xac, 0xf0,                    /* lea rax,[r12+r13*4-16] */
        0x48, 0x8d, 0x15, 0xc0, 0xff, 0xff, 0xff,        /* lea rdx,[rip-0x40] */
        0xc3                                             /* ret */
    };
    SkrX64RunResult result;
    assert(skr_x64_run_code(code, sizeof code, CODE_ADDRESS, CODE_ADDRESS, 7, mode,
                            &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 7);
    assert(result.machine.registers[11] == 4);
    /* A noncanonical effective address is still a valid LEA result. */
    assert(result.machine.registers[0] == UINT64_C(0x1234000100000004));
    assert(result.machine.registers[2] == CODE_ADDRESS + sizeof code - 1 - 0x40);
    assert(result.machine.flags == (UINT64_C(1) << USIR_FLAG_DIRECTION));
    assert(result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

    static const uint8_t register_form[] = {0x48, 0x8d, 0xc0};
    assert(skr_x64_run_code(register_form, sizeof register_form, CODE_ADDRESS, CODE_ADDRESS,
                            1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(!result.instructions && result.guest_pc == CODE_ADDRESS);
}

int main(int argc, char **argv) {
    uint8_t pe[1024];
    uint8_t elf[4096 + sizeof guest_code];
    if (argc != 1) {
        if (argc != 3) return 2;
        uint8_t segmented[0x3008];
        const uint8_t *data = pe;
        size_t length = sizeof pe;
        if (!strcmp(argv[1], "--write-pe"))
            make_pe(pe, guest_code, sizeof guest_code);
        else if (!strcmp(argv[1], "--write-memory-pe"))
            make_pe(pe, memory_code, sizeof memory_code);
        else if (!strcmp(argv[1], "--write-sectioned-pe")) {
            make_sectioned_pe(segmented);
            data = segmented;
            length = 0xa00;
        }
        else if (!strcmp(argv[1], "--write-elf")) {
            make_elf(elf);
            data = elf;
            length = sizeof elf;
        } else if (!strcmp(argv[1], "--write-segmented-elf") ||
                   !strcmp(argv[1], "--write-segmented-fault-elf")) {
            make_segmented_elf(segmented, !strcmp(argv[1], "--write-segmented-fault-elf"));
            data = segmented;
            length = sizeof segmented;
        } else {
            return 2;
        }
        FILE *file = fopen(argv[2], "wb");
        if (!file) return 2;
        size_t written = fwrite(data, 1, length, file);
        return fclose(file) || written != length ? 2 : 0;
    }
    check_efi_entry();
    make_pe(pe, guest_code, sizeof guest_code);
    make_elf(elf);
    SkrPe64Image pe_image = {0};
    assert(skr_pe64_load(pe, sizeof pe, &pe_image) == SKR_PE64_OK);
    verify_loaded(pe_image.bytes + (size_t)(pe_image.code_start - pe_image.base),
                  pe_image.code_size, pe_image.code_start, pe_image.entry);
    skr_pe64_free(&pe_image);
    SkrElf64Image elf_image = {0};
    assert(skr_elf64_load(elf, sizeof elf, &elf_image) == SKR_ELF64_OK);
    verify_loaded(elf_image.bytes + (size_t)(elf_image.code_start - elf_image.base),
                  elf_image.code_size, elf_image.code_start, elf_image.entry);
    skr_elf64_free(&elf_image);
    verify_stops(SKR_X64_RUN_REFERENCE);
    verify_machine_memory(SKR_X64_RUN_REFERENCE);
    verify_loop(SKR_X64_RUN_REFERENCE);
    verify_wide_dispatch();
    verify_direction_flag(SKR_X64_RUN_REFERENCE);
    verify_direction_defined(SKR_X64_RUN_REFERENCE);
    verify_effective_address(SKR_X64_RUN_REFERENCE);
    verify_register_dec_not(SKR_X64_RUN_REFERENCE);
    verify_sbb_flags_and_widths(SKR_X64_RUN_REFERENCE);
    verify_register_setcc(SKR_X64_RUN_REFERENCE);
    verify_single_bit_shifts(SKR_X64_RUN_REFERENCE);
    verify_register_immediate_groups(SKR_X64_RUN_REFERENCE);
    verify_cmp_al_immediate(SKR_X64_RUN_REFERENCE);
    verify_imul_immediate(SKR_X64_RUN_REFERENCE);
    verify_accumulator_and_shift(SKR_X64_RUN_REFERENCE);
    verify_left_shift(SKR_X64_RUN_REFERENCE);
    verify_cl_shifts(SKR_X64_RUN_REFERENCE);
    verify_arithmetic_right_shift(SKR_X64_RUN_REFERENCE);
    verify_negate_accumulator_test_nop(SKR_X64_RUN_REFERENCE);
    verify_narrow_register_compares(SKR_X64_RUN_REFERENCE);
    verify_register_test_compare(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_stops(SKR_X64_RUN_NATIVE);
        verify_machine_memory(SKR_X64_RUN_NATIVE);
        verify_loop(SKR_X64_RUN_NATIVE);
        verify_native_arithmetic();
        verify_native_conditions();
        verify_direction_flag(SKR_X64_RUN_NATIVE);
        verify_direction_defined(SKR_X64_RUN_NATIVE);
        verify_effective_address(SKR_X64_RUN_NATIVE);
        verify_register_dec_not(SKR_X64_RUN_NATIVE);
        verify_sbb_flags_and_widths(SKR_X64_RUN_NATIVE);
        verify_register_setcc(SKR_X64_RUN_NATIVE);
        verify_single_bit_shifts(SKR_X64_RUN_NATIVE);
        verify_register_immediate_groups(SKR_X64_RUN_NATIVE);
        verify_cmp_al_immediate(SKR_X64_RUN_NATIVE);
        verify_imul_immediate(SKR_X64_RUN_NATIVE);
        verify_accumulator_and_shift(SKR_X64_RUN_NATIVE);
        verify_left_shift(SKR_X64_RUN_NATIVE);
        verify_cl_shifts(SKR_X64_RUN_NATIVE);
        verify_arithmetic_right_shift(SKR_X64_RUN_NATIVE);
        verify_negate_accumulator_test_nop(SKR_X64_RUN_NATIVE);
        verify_narrow_register_compares(SKR_X64_RUN_NATIVE);
        verify_register_test_compare(SKR_X64_RUN_NATIVE);
        puts("PE32+ and static ELF64 AMD64 path: native AArch64 PASS");
    } else {
        puts("PE32+ and static ELF64 AMD64 path: USIR reference PASS");
    }
    puts("AMD64 SBB borrows, register widths and undefined carry: PASS");
    puts("AMD64 SETcc predicates, byte lanes and flags: PASS");
    puts("AMD64 arithmetic right shifts, masked counts and flags: PASS");
    return 0;
}
