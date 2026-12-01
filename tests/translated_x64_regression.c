/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/aarch64_emit.h"
#include "skrillex/elf64_image.h"
#include "skrillex/pe64_image.h"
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

static void make_segmented_elf(uint8_t image[0x3008], int deny_store) {
    memset(image, 0, 0x3008);
    make_elf(image);
    put(image + 56, 2, 3);
    const uint64_t readonly = CODE_ADDRESS + 0x1000;
    const uint64_t writable = CODE_ADDRESS + 0x2000;
    uint8_t bytes[] = {
        0x48, 0x8b, 0x15, 0, 0, 0, 0, /* mov rdx,[bss] */
        0x48, 0x8b, 0x05, 0, 0, 0, 0, /* mov rax,[rodata] */
        0x48, 0x89, 0x05, 0, 0, 0, 0, /* mov [bss],rax */
        0x48, 0x8b, 0x05, 0, 0, 0, 0, /* mov rax,[bss] */
        0xc3
    };
    put(bytes + 3, 4, writable + 8 - (CODE_ADDRESS + 7));
    put(bytes + 10, 4, readonly - (CODE_ADDRESS + 14));
    uint64_t destination = deny_store ? readonly : writable + 8;
    put(bytes + 17, 4, destination - (CODE_ADDRESS + 21));
    put(bytes + 24, 4, writable + 8 - (CODE_ADDRESS + 28));
    put_elf_segment(image + 64, 5, CODE_ADDRESS, 0x1000, sizeof bytes, sizeof bytes);
    put_elf_segment(image + 120, 4, readonly, 0x2000, 8, 8);
    put_elf_segment(image + 176, 6, writable, 0x3000, 8, 32);
    memcpy(image + 0x1000, bytes, sizeof bytes);
    put(image + 0x2000, 8, UINT64_C(0x8877665544332211));
    put(image + 0x3000, 8, UINT64_MAX);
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
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_stops(SKR_X64_RUN_NATIVE);
        verify_machine_memory(SKR_X64_RUN_NATIVE);
        verify_loop(SKR_X64_RUN_NATIVE);
        verify_native_arithmetic();
        verify_native_conditions();
        puts("PE32+ and static ELF64 AMD64 path: native AArch64 PASS");
    } else {
        puts("PE32+ and static ELF64 AMD64 path: USIR reference PASS");
    }
    return 0;
}
