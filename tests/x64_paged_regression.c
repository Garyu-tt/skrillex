/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_lift.h"
#include "skrillex/x64_mmu.h"
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { PAGE = 4096 };
#define TABLE_PA UINT64_C(0x110000000)
#define CODE_PA0 UINT64_C(0x120004000)
#define CODE_PA1 UINT64_C(0x230008000)
#define DATA_PA0 UINT64_C(0x340010000)
#define DATA_PA1 UINT64_C(0x450020000)
#define MMIO_PA UINT64_C(0x560040000)
#define UNMAPPED_PA UINT64_C(0x670080000)
#define REPLACEMENT_PA UINT64_C(0x780080000)
#define CODE_VA UINT64_C(0x50000000)
#define DATA_VA (CODE_VA + 2 * PAGE)
#define TABLE_ALIAS_VA (CODE_VA + 4 * PAGE)
#define PTE_PRESENT UINT64_C(1)
#define PTE_WRITE (UINT64_C(1) << 1)
#define PTE_USER (UINT64_C(1) << 2)
#define PTE_ACCESSED (UINT64_C(1) << 5)
#define PTE_DIRTY (UINT64_C(1) << 6)
#define PTE_NX (UINT64_C(1) << 63)

typedef struct Fixture {
    SkrMachine machine;
    SkrX64MmuConfig config;
    uint8_t tables[4 * PAGE];
    uint8_t code[2][PAGE];
    uint8_t data[2][PAGE];
} Fixture;

static size_t entry_offset(unsigned level, uint64_t address) {
    size_t index = (size_t)((address >> (39 - 9 * level)) & UINT64_C(0x1ff));
    return level * PAGE + index * 8;
}

static void put_entry(Fixture *fixture, unsigned level, uint64_t address,
                      uint64_t entry) {
    uint8_t *bytes = fixture->tables + entry_offset(level, address);
    for (unsigned byte = 0; byte < 8; ++byte)
        bytes[byte] = (uint8_t)(entry >> (byte * 8));
}

static uint64_t get_entry(const Fixture *fixture, unsigned level, uint64_t address) {
    uint64_t entry;
    assert(skr_machine_read_le(&fixture->machine, TABLE_PA + entry_offset(level, address),
                               8, &entry) == SKR_MACHINE_OK);
    return entry;
}

static uint64_t leaf_ad(const Fixture *fixture, uint64_t address) {
    return get_entry(fixture, 3, address) & (PTE_ACCESSED | PTE_DIRTY);
}

static void init_fixture_with_read_only_table_suffix(Fixture *fixture, size_t offset) {
    memset(fixture, 0, sizeof *fixture);
    memset(fixture->code, 0x90, sizeof fixture->code);
    memset(fixture->data[0], 0x5a, sizeof fixture->data[0]);
    memset(fixture->data[1], 0xa5, sizeof fixture->data[1]);
    fixture->config = (SkrX64MmuConfig){
        .cr3 = TABLE_PA, .physical_address_bits = 48,
        .write_protect = 1, .nx_enabled = 1
    };
    for (unsigned level = 0; level < 3; ++level)
        put_entry(fixture, level, CODE_VA,
                  (TABLE_PA + (level + 1) * PAGE) | PTE_PRESENT | PTE_WRITE | PTE_USER);
    put_entry(fixture, 3, CODE_VA, CODE_PA0 | PTE_PRESENT | PTE_USER);
    put_entry(fixture, 3, CODE_VA + PAGE, CODE_PA1 | PTE_PRESENT | PTE_USER);
    put_entry(fixture, 3, DATA_VA, DATA_PA0 | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);
    put_entry(fixture, 3, DATA_VA + PAGE,
              DATA_PA1 | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);

    assert(skr_machine_map_ram(&fixture->machine, TABLE_PA, fixture->tables,
                               offset, SKR_MACHINE_READ | SKR_MACHINE_WRITE) ==
           SKR_MACHINE_OK);
    if (offset < sizeof fixture->tables)
        assert(skr_machine_map_ram(&fixture->machine, TABLE_PA + offset,
                                   fixture->tables + offset, sizeof fixture->tables - offset,
                                   SKR_MACHINE_READ) == SKR_MACHINE_OK);
    const uint64_t code_frames[] = {CODE_PA0, CODE_PA1};
    const uint64_t data_frames[] = {DATA_PA0, DATA_PA1};
    for (size_t page = 0; page < 2; ++page) {
        assert(skr_machine_map_ram(&fixture->machine, code_frames[page],
                                   fixture->code[page], PAGE,
                                   SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) ==
               SKR_MACHINE_OK);
        assert(skr_machine_map_ram(&fixture->machine, data_frames[page],
                                   fixture->data[page], PAGE,
                                   SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    }
}

static void init_fixture(Fixture *fixture) {
    init_fixture_with_read_only_table_suffix(fixture, sizeof fixture->tables);
}

static SkrX64RunStatus run(const Fixture *fixture, uint64_t entry,
                          const uint64_t registers[16], SkrX64RunMode mode,
                          SkrX64RunResult *result) {
    return skr_x64_run_machine_paged(&fixture->machine, &fixture->config, 3,
                                     CODE_VA, 2 * PAGE, entry, registers,
                                     64, mode, result);
}

static void verify_cross_page_instruction(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t head[] = {0xb9, 0x37, 0xbe, 0xad, 0xde, 0xb8, 0x7b};
    const uint8_t tail[] = {0x56, 0x34, 0x12, 0xc3};
    memcpy(fixture.code[0] + PAGE - sizeof head, head, sizeof head);
    memcpy(fixture.code[1], tail, sizeof tail);
    const uint64_t entry = CODE_VA + PAGE - sizeof head;
    uint64_t registers[16] = {[0] = UINT64_C(0x1122334455667788)};
    SkrX64RunResult result;

    assert(run(&fixture, entry, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 3 && result.guest_pc == CODE_VA + PAGE + sizeof tail);
    assert(result.machine.registers[0] == UINT64_C(0x1234567b));
    assert(result.machine.registers[1] == UINT64_C(0xdeadbe37));
    assert(leaf_ad(&fixture, CODE_VA) == PTE_ACCESSED);
    assert(leaf_ad(&fixture, CODE_VA + PAGE) == PTE_ACCESSED);
    for (unsigned level = 0; level < 3; ++level)
        assert((get_entry(&fixture, level, CODE_VA) & (PTE_ACCESSED | PTE_DIRTY)) ==
               PTE_ACCESSED);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);

    for (unsigned present = 0; present <= 1; ++present) {
        put_entry(&fixture, 3, CODE_VA, CODE_PA0 | PTE_PRESENT | PTE_USER);
        put_entry(&fixture, 3, CODE_VA + PAGE,
                  present ? CODE_PA1 | PTE_PRESENT | PTE_USER | PTE_NX : 0);
        assert(run(&fixture, entry, registers, mode, &result) == SKR_X64_RUN_PAGE_FAULT);
        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
        assert(result.mmu.linear_address == CODE_VA + PAGE);
        assert(result.memory_address == CODE_VA + PAGE && result.memory_width == 1);
        assert(result.mmu.page_fault_error ==
               (SKR_X64_MMU_PF_USER | SKR_X64_MMU_PF_INSTRUCTION |
                (present ? SKR_X64_MMU_PF_PRESENT : 0u)));
        assert(result.guest_pc == CODE_VA + PAGE - 2 && result.instructions == 1);
        assert(result.machine.registers[0] == registers[0]);
        assert(result.machine.registers[1] == UINT64_C(0xdeadbe37));
        assert(leaf_ad(&fixture, CODE_VA) == PTE_ACCESSED);
        assert(leaf_ad(&fixture, CODE_VA + PAGE) == 0);
        assert(skr_x64_run_machine_paged(&fixture.machine, &fixture.config, 3,
                                        CODE_VA, 2 * PAGE, entry, registers,
                                        1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.guest_pc == CODE_VA + PAGE - 2 && result.instructions == 1);
        assert(result.machine.registers[1] == UINT64_C(0xdeadbe37));
        assert(result.mmu_status == SKR_X64_MMU_OK && result.memory_width == 0);
    }
}

static void verify_speculative_boundary(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t entry = CODE_VA + PAGE - 1;
    SkrX64RunResult result;

    /* A budget of one executes the first NOP of an otherwise complete block. */
    fixture.code[1][0] = 0xc3;
    assert(skr_x64_run_machine_paged(&fixture.machine, &fixture.config, 3,
                                    CODE_VA, 2 * PAGE, entry, NULL,
                                    1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.guest_pc == CODE_VA + PAGE);
    assert(result.mmu_status == SKR_X64_MMU_OK);
    assert(leaf_ad(&fixture, CODE_VA) == PTE_ACCESSED);
    assert(leaf_ad(&fixture, CODE_VA + PAGE) == 0);

    put_entry(&fixture, 3, CODE_VA, CODE_PA0 | PTE_PRESENT | PTE_USER);
    fixture.code[0][PAGE - 1] = 0xc3;
    assert(run(&fixture, entry, NULL, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 1 && result.guest_pc == CODE_VA + PAGE);
    assert(result.mmu_status == SKR_X64_MMU_OK);
    assert(leaf_ad(&fixture, CODE_VA) == PTE_ACCESSED);
    assert(leaf_ad(&fixture, CODE_VA + PAGE) == 0);

    put_entry(&fixture, 3, CODE_VA + PAGE, CODE_PA1 | PTE_PRESENT | PTE_USER | PTE_NX);
    assert(run(&fixture, entry, NULL, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 1 && result.guest_pc == CODE_VA + PAGE);
    assert(result.mmu_status == SKR_X64_MMU_OK);
    assert(leaf_ad(&fixture, CODE_VA + PAGE) == 0);

    fixture.code[0][PAGE - 1] = 0xcc; /* Reserved by this profile, with complete encoding. */
    assert(run(&fixture, entry, NULL, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(result.guest_pc == entry && !result.instructions && result.stop_opcode == 0xcc);
    assert(result.mmu_status == SKR_X64_MMU_OK);
    assert(leaf_ad(&fixture, CODE_VA + PAGE) == 0);
}

static void place_mov(Fixture *fixture, unsigned width, int store) {
    uint8_t *code = fixture->code[0];
    if (width == 8) *code++ = 0x48;
    *code++ = store ? 0x89 : 0x8b; /* MOV [rbx],(r|e)ax / MOV (r|e)ax,[rbx] */
    *code++ = 0x03;
    *code = 0xc3;
}

static size_t place_memory_alu(uint8_t *code, unsigned width, uint8_t opcode) {
    uint8_t *start = code;
    if (width == 8) *code++ = 0x48;
    *code++ = opcode;
    *code++ = 0x03;
    *code++ = 0xc3;
    return (size_t)(code - start);
}

static void verify_cross_page_store(SkrX64RunMode mode) {
    for (unsigned width = 4; width <= 8; width += 4) {
        Fixture fixture;
        init_fixture(&fixture);
        place_mov(&fixture, width, 1);
        size_t first = PAGE - width / 2;
        uint64_t registers[16] = {
            [0] = UINT64_C(0x8877665544332211), [3] = DATA_VA + first
        };
        uint8_t before[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        SkrX64RunResult result;

        for (unsigned present = 0; present <= 1; ++present) {
            put_entry(&fixture, 3, DATA_VA + PAGE,
                      present ? DATA_PA1 | PTE_PRESENT | PTE_USER | PTE_NX : 0);
            assert(run(&fixture, CODE_VA, registers, mode, &result) ==
                   SKR_X64_RUN_PAGE_FAULT);
            assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
            assert(result.mmu.linear_address == DATA_VA + PAGE);
            assert(result.mmu.page_fault_error ==
                   (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_USER |
                    (present ? SKR_X64_MMU_PF_PRESENT : 0u)));
            assert(result.guest_pc == CODE_VA && !result.instructions);
            assert(result.machine.registers[0] == registers[0]);
            assert(memcmp(before, fixture.data, sizeof before) == 0);
            assert(leaf_ad(&fixture, CODE_VA) == PTE_ACCESSED);
            assert(leaf_ad(&fixture, DATA_VA) == 0);
            assert(leaf_ad(&fixture, DATA_VA + PAGE) == 0);
        }

        put_entry(&fixture, 3, DATA_VA + PAGE,
                  UNMAPPED_PA | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);
        assert(run(&fixture, CODE_VA, registers, mode, &result) ==
               SKR_X64_RUN_MEMORY_FAULT);
        assert(result.mmu_status == SKR_X64_MMU_OK);
        assert(result.memory_status == SKR_MACHINE_UNMAPPED);
        assert(result.memory_address == DATA_VA + PAGE && !result.instructions);
        assert(result.guest_pc == CODE_VA);
        assert(memcmp(before, fixture.data, sizeof before) == 0);
        assert(leaf_ad(&fixture, DATA_VA) == 0);
        assert(leaf_ad(&fixture, DATA_VA + PAGE) == 0);

        put_entry(&fixture, 3, DATA_VA + PAGE,
                  DATA_PA1 | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);
        assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
        assert(result.instructions == 2 && result.machine.registers[0] == registers[0]);
        assert(leaf_ad(&fixture, DATA_VA) == (PTE_ACCESSED | PTE_DIRTY));
        assert(leaf_ad(&fixture, DATA_VA + PAGE) == (PTE_ACCESSED | PTE_DIRTY));
        for (unsigned level = 0; level < 3; ++level)
            assert((get_entry(&fixture, level, DATA_VA) & (PTE_ACCESSED | PTE_DIRTY)) ==
                   PTE_ACCESSED);
        for (unsigned byte = 0; byte < width; ++byte) {
            size_t index = first + byte;
            before[index / PAGE][index % PAGE] = (uint8_t)(registers[0] >> (byte * 8));
        }
        assert(memcmp(before, fixture.data, sizeof before) == 0);
    }
}

static void verify_cross_page_add_transaction(SkrX64RunMode mode) {
    const uint8_t prepare_flags[] = {0xfd, 0x01, 0xd1}; /* STD; ADD ecx,edx */
    const uint64_t common_flags = (UINT64_C(1) << USIR_FLAG_DIRECTION) |
                                  (UINT64_C(1) << USIR_FLAG_PARITY) |
                                  (UINT64_C(1) << USIR_FLAG_AUXILIARY);
    const uint64_t flags_before = common_flags | (UINT64_C(1) << USIR_FLAG_CARRY) |
                                  (UINT64_C(1) << USIR_FLAG_ZERO);
    const uint64_t flags_after = common_flags | (UINT64_C(1) << USIR_FLAG_SIGN) |
                                 (UINT64_C(1) << USIR_FLAG_OVERFLOW);
    for (unsigned width = 4; width <= 8; width += 4) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], prepare_flags, sizeof prepare_flags);
        size_t tail_size = place_memory_alu(fixture.code[0] + sizeof prepare_flags, width, 0x01);
        const size_t first = PAGE - width / 2;
        const uint64_t registers[16] = {
            [0] = width == 8 ? 1 : UINT64_C(0x8877665500000001),
            [1] = UINT32_MAX, [2] = 1, [3] = DATA_VA + first
        };
        /* Signed maximum in each width carries across the page boundary. */
        for (unsigned byte = 0; byte < width; ++byte) {
            size_t index = first + byte;
            fixture.data[index / PAGE][index % PAGE] = byte + 1 == width ? 0x7f : 0xff;
        }
        uint8_t expected[2][PAGE];
        memcpy(expected, fixture.data, sizeof expected);
        const uint64_t first_entry = get_entry(&fixture, 3, DATA_VA);
        const uint64_t second_ro = DATA_PA1 | PTE_PRESENT | PTE_USER | PTE_NX;
        SkrX64RunResult result;

        for (unsigned present = 0; present <= 1; ++present) {
            uint64_t second_entry = present ? second_ro : 0;
            put_entry(&fixture, 3, DATA_VA + PAGE, second_entry);
            assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_PAGE_FAULT);
            assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
            assert(result.mmu.linear_address == DATA_VA + PAGE);
            assert(result.memory_address == DATA_VA + PAGE && result.memory_width == width);
            assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_USER |
                                                   (present ? SKR_X64_MMU_PF_PRESENT : 0u)));
            assert(result.guest_pc == CODE_VA + sizeof prepare_flags && result.instructions == 2);
            assert(result.machine.registers[0] == registers[0] && result.machine.registers[1] == 0);
            assert(result.machine.registers[3] == registers[3]);
            assert(result.machine.flags == flags_before);
            assert(result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
            assert(!memcmp(expected, fixture.data, sizeof expected));
            assert(get_entry(&fixture, 3, DATA_VA) == first_entry);
            assert(get_entry(&fixture, 3, DATA_VA + PAGE) == second_entry);
        }

        put_entry(&fixture, 3, DATA_VA + PAGE, second_ro | PTE_WRITE);
        assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
        assert(result.instructions == 4 && result.guest_pc == CODE_VA + sizeof prepare_flags + tail_size);
        assert(result.machine.registers[0] == registers[0] && result.machine.registers[3] == registers[3]);
        assert(result.machine.flags == flags_after);
        assert(result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(get_entry(&fixture, 3, DATA_VA) == (first_entry | PTE_ACCESSED | PTE_DIRTY));
        assert(get_entry(&fixture, 3, DATA_VA + PAGE) == (second_ro | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
        for (unsigned byte = 0; byte < width; ++byte) {
            size_t index = first + byte;
            expected[index / PAGE][index % PAGE] = byte + 1 == width ? 0x80 : 0;
        }
        assert(!memcmp(expected, fixture.data, sizeof expected));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks >= 3);
    }
}

static void verify_qword_and_transaction(SkrX64RunMode mode) {
    enum {
        CF = 1u << USIR_FLAG_CARRY, PF = 1u << USIR_FLAG_PARITY, AF = 1u << USIR_FLAG_AUXILIARY,
        SF = 1u << USIR_FLAG_SIGN, OF = 1u << USIR_FLAG_OVERFLOW, DF = 1u << USIR_FLAG_DIRECTION
    };
    const uint8_t code[] = {
        0xfd, 0x01, 0xd1,                      /* std; add ecx,edx */
        0x4b, 0x83, 0x64, 0xd5, 0x00, 0xfe,   /* and qword [r13+r10*8],-2 */
        0xc3
    };
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code[0], code, sizeof code);
    const size_t first = PAGE - 4;
    const uint64_t registers[16] = {
        [0] = UINT64_C(0x8877665544332211), [1] = UINT32_C(0x8fffffff),
        [2] = UINT32_C(0x80000001), [10] = 3, [13] = DATA_VA + first - 24
    };
    const uint8_t low[] = {1, 0, 0, 0}, high[] = {0, 0, 0, 0x80};
    memcpy(fixture.data[0] + first, low, sizeof low);
    memcpy(fixture.data[1], high, sizeof high);
    uint8_t expected[2][PAGE];
    memcpy(expected, fixture.data, sizeof expected);
    uint64_t expected_registers[16];
    memcpy(expected_registers, registers, sizeof expected_registers);
    expected_registers[1] = UINT32_C(0x10000000);
    const uint64_t first_entry = get_entry(&fixture, 3, DATA_VA);
    const uint64_t second_entry = get_entry(&fixture, 3, DATA_VA + PAGE);
    SkrX64RunResult result;

    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second_entry & ~PTE_WRITE : 0;
        put_entry(&fixture, 3, DATA_VA + PAGE, denied);
        assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_PAGE_FAULT);
        assert(result.instructions == 2 && result.guest_pc == CODE_VA + 3);
        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
        assert(result.mmu.linear_address == DATA_VA + PAGE);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_USER |
                                               (present ? SKR_X64_MMU_PF_PRESENT : 0)));
        assert(result.memory_address == DATA_VA + PAGE && result.memory_width == 8);
        assert(result.machine.flags == (CF | PF | AF | OF | DF));
        assert(result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(result.machine.registers, expected_registers, sizeof expected_registers));
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(get_entry(&fixture, 3, DATA_VA) == first_entry);
        assert(get_entry(&fixture, 3, DATA_VA + PAGE) == denied);
    }

    put_entry(&fixture, 3, DATA_VA + PAGE, second_entry);
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 4 && result.guest_pc == CODE_VA + sizeof code);
    assert(!memcmp(result.machine.registers, expected_registers, sizeof expected_registers));
    assert(result.machine.flags == (PF | AF | SF | DF));
    assert(result.machine.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~AF));
    expected[0][first] = 0;
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert(get_entry(&fixture, 3, DATA_VA) == (first_entry | PTE_ACCESSED | PTE_DIRTY));
    assert(get_entry(&fixture, 3, DATA_VA + PAGE) == (second_entry | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks >= 3);
}

static void verify_cross_page_ad_failure(SkrX64RunMode mode, int subtract) {
    Fixture fixture;
    size_t read_only = entry_offset(3, DATA_VA + PAGE);
    init_fixture_with_read_only_table_suffix(&fixture, read_only);
    if (subtract) place_memory_alu(fixture.code[0], 4, 0x29);
    else place_mov(&fixture, 4, 1);
    const uint64_t second_entry =
        DATA_PA1 | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX | PTE_ACCESSED;
    put_entry(&fixture, 3, DATA_VA + PAGE, second_entry);
    uint64_t first_entry = get_entry(&fixture, 3, DATA_VA);
    uint64_t registers[16] = {[0] = UINT64_C(0x44332211), [3] = DATA_VA + PAGE - 2};
    uint8_t before[2][PAGE];
    memcpy(before, fixture.data, sizeof before);
    SkrX64RunResult result;

    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.mmu_status == SKR_X64_MMU_AD_UPDATE_FAILED);
    assert(result.mmu.table_address == TABLE_PA + read_only);
    assert(result.mmu.linear_address == DATA_VA + PAGE);
    assert(result.memory_address == DATA_VA + PAGE && result.memory_width == 4);
    assert(result.memory_status == SKR_MACHINE_PERMISSION);
    assert(!result.instructions && result.guest_pc == CODE_VA);
    assert(!memcmp(result.machine.registers, registers, sizeof registers));
    assert(!result.machine.flags && result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(memcmp(before, fixture.data, sizeof before) == 0);
    assert(get_entry(&fixture, 3, DATA_VA) == first_entry);
    assert(get_entry(&fixture, 3, DATA_VA + PAGE) == second_entry);
    assert(leaf_ad(&fixture, CODE_VA) == PTE_ACCESSED);

    /* A read-only table page needs no update if the required bits are set. */
    put_entry(&fixture, 3, DATA_VA + PAGE, second_entry | PTE_DIRTY);
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 2);
    assert(get_entry(&fixture, 3, DATA_VA) == (first_entry | PTE_ACCESSED | PTE_DIRTY));
    assert(get_entry(&fixture, 3, DATA_VA + PAGE) == (second_entry | PTE_DIRTY));
    const uint32_t value = subtract ? UINT32_C(0x61723849) : UINT32_C(0x44332211);
    before[0][PAGE - 2] = (uint8_t)value;
    before[0][PAGE - 1] = (uint8_t)(value >> 8);
    before[1][0] = (uint8_t)(value >> 16);
    before[1][1] = (uint8_t)(value >> 24);
    assert(memcmp(before, fixture.data, sizeof before) == 0);
}

static void verify_cross_page_load(SkrX64RunMode mode) {
    for (unsigned width = 4; width <= 8; width += 4) {
        Fixture fixture;
        init_fixture(&fixture);
        place_mov(&fixture, width, 0);
        size_t first = PAGE - width / 2;
        uint64_t registers[16] = {[0] = UINT64_MAX, [3] = DATA_VA + first};
        const uint64_t expect = UINT64_C(0x8877665544332211);
        for (unsigned byte = 0; byte < width; ++byte) {
            size_t index = first + byte;
            fixture.data[index / PAGE][index % PAGE] = (uint8_t)(expect >> (byte * 8));
        }
        SkrX64RunResult result;
        assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
        assert(result.instructions == 2);
        assert(result.machine.registers[0] ==
               (width == 8 ? expect : (expect & UINT64_C(0xffffffff))));
        assert(leaf_ad(&fixture, DATA_VA) == PTE_ACCESSED);
        assert(leaf_ad(&fixture, DATA_VA + PAGE) == PTE_ACCESSED);

        put_entry(&fixture, 3, DATA_VA, DATA_PA0 | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);
        put_entry(&fixture, 3, DATA_VA + PAGE, DATA_PA1 | PTE_PRESENT | PTE_NX);
        assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_PAGE_FAULT);
        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
        assert(result.mmu.linear_address == DATA_VA + PAGE);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_USER));
        assert(result.guest_pc == CODE_VA && !result.instructions);
        assert(result.machine.registers[0] == UINT64_MAX);
        assert(leaf_ad(&fixture, DATA_VA) == 0);
        assert(leaf_ad(&fixture, DATA_VA + PAGE) == 0);
    }
}

static void verify_narrow_register_moves(SkrX64RunMode mode) {
    const uint8_t bytes[] = {
        0xfd,                   /* std */
        0x88, 0xe1,             /* mov cl,ah */
        0x8a, 0xe2,             /* mov ah,dl */
        0x40, 0x88, 0xe2,       /* mov dl,spl */
        0x40, 0x8a, 0xe6,       /* mov spl,sil */
        0x41, 0x8a, 0xd8,       /* mov bl,r8b */
        0x44, 0x8a, 0xc1,       /* mov r8b,cl */
        0x66, 0x41, 0x89, 0xd1, /* mov r9w,dx */
        0x66, 0x45, 0x8b, 0xd1, /* mov r10w,r9w */
        0xc3
    };
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code[0], bytes, sizeof bytes);
    const uint64_t registers[16] = {
        [0] = UINT64_C(0x112233445566a17c), [1] = UINT64_C(0x456789abcdef3c5a),
        [2] = UINT64_C(0x867a4b0826c8d97e), [3] = UINT64_C(0xd639c53324b3b731),
        [4] = UINT64_C(0xfedcba987654e8b3), [6] = UINT64_C(0x57b8ccaa374f9655),
        [8] = UINT64_C(0x987615abcdef47e1), [9] = UINT64_C(0x5678900987658889),
        [10] = UINT64_C(0xcc3098adf11e2dfb)
    };
    const uint64_t expected[16] = {
        [0] = UINT64_C(0x1122334455667e7c), [1] = UINT64_C(0x456789abcdef3ca1),
        [2] = UINT64_C(0x867a4b0826c8d9b3), [3] = UINT64_C(0xd639c53324b3b7e1),
        [4] = UINT64_C(0xfedcba987654e855), [6] = UINT64_C(0x57b8ccaa374f9655),
        [8] = UINT64_C(0x987615abcdef47a1), [9] = UINT64_C(0x567890098765d9b3),
        [10] = UINT64_C(0xcc3098adf11ed9b3)
    };
    SkrX64RunResult result;
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 10 && result.guest_pc == CODE_VA + sizeof bytes);
    assert(!memcmp(result.machine.registers, expected, sizeof expected));
    assert(result.machine.flags == (UINT64_C(1) << USIR_FLAG_DIRECTION));
    assert(result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_narrow_memory_views(SkrX64RunMode mode) {
    const uint8_t bytes[] = {
        0xfd,                         /* std */
        0x88, 0x63, 1,                /* mov [rbx+1],ah */
        0x40, 0x88, 0x63, 2,          /* mov [rbx+2],spl */
        0x44, 0x88, 0x43, 3,          /* mov [rbx+3],r8b */
        0x8a, 0x63, 4,                /* mov ah,[rbx+4] */
        0x40, 0x8a, 0x63, 5,          /* mov spl,[rbx+5] */
        0x44, 0x8a, 0x43, 6,          /* mov r8b,[rbx+6] */
        0x66, 0x44, 0x89, 0x4b, 8,    /* mov [rbx+8],r9w */
        0x66, 0x44, 0x8b, 0x53, 10,   /* mov r10w,[rbx+10] */
        0xc3
    };
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code[0], bytes, sizeof bytes);
    const unsigned offset = 0x120;
    fixture.data[0][offset + 4] = 0x27;
    fixture.data[0][offset + 5] = 0xcc;
    fixture.data[0][offset + 6] = 0x97;
    fixture.data[0][offset + 10] = 0x26;
    fixture.data[0][offset + 11] = 0xe5;
    uint8_t expected[2][PAGE];
    memcpy(expected, fixture.data, sizeof expected);
    expected[0][offset + 1] = 0xa2;
    expected[0][offset + 2] = 0xbd;
    expected[0][offset + 3] = 0xe3;
    expected[0][offset + 8] = 0x89;
    expected[0][offset + 9] = 0x74;

    const uint64_t registers[16] = {
        [0] = UINT64_C(0x112233445566a2c2), [3] = DATA_VA + offset,
        [4] = UINT64_C(0xfedcba98765432bd), [8] = UINT64_C(0x987615abcdef12e3),
        [9] = UINT64_C(0x5678900987657489), [10] = UINT64_C(0xcc3098adf11e2dfb)
    };
    SkrX64RunResult result;
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 10 && result.guest_pc == CODE_VA + sizeof bytes);
    assert(result.machine.registers[0] == UINT64_C(0x11223344556627c2));
    assert(result.machine.registers[4] == UINT64_C(0xfedcba98765432cc));
    assert(result.machine.registers[8] == UINT64_C(0x987615abcdef1297));
    assert(result.machine.registers[10] == UINT64_C(0xcc3098adf11ee526));
    assert(result.machine.registers[3] == registers[3] && result.machine.registers[9] == registers[9]);
    assert(result.machine.flags == (UINT64_C(1) << USIR_FLAG_DIRECTION));
    assert(result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert(leaf_ad(&fixture, DATA_VA) == (PTE_ACCESSED | PTE_DIRTY));
    assert(leaf_ad(&fixture, DATA_VA + PAGE) == 0);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_cross_page_word_mov(SkrX64RunMode mode) {
    const uint64_t registers[16] = {[0] = UINT64_C(0x8877665544332211), [3] = DATA_VA + PAGE - 1};
    const uint64_t second_ro = DATA_PA1 | PTE_PRESENT | PTE_USER | PTE_NX;
    for (unsigned store = 0; store <= 1; ++store) {
        Fixture fixture;
        init_fixture(&fixture);
        const uint8_t bytes[] = {0x66, store ? 0x89 : 0x8b, 0x03, 0xc3}; /* MOV AX and [rbx] */
        memcpy(fixture.code[0], bytes, sizeof bytes);
        fixture.data[0][PAGE - 1] = 0x98;
        fixture.data[1][0] = 0xef;
        uint8_t expected[2][PAGE];
        memcpy(expected, fixture.data, sizeof expected);
        const uint64_t first_entry = get_entry(&fixture, 3, DATA_VA);
        SkrX64RunResult result;

        for (unsigned present = 0; present <= store; ++present) {
            const uint64_t second_entry = present ? second_ro : 0;
            put_entry(&fixture, 3, DATA_VA + PAGE, second_entry);
            assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_PAGE_FAULT);
            assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.linear_address == DATA_VA + PAGE);
            assert(result.memory_address == DATA_VA + PAGE && result.memory_width == 2);
            assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_USER |
                   (store ? SKR_X64_MMU_PF_WRITE : 0) | (present ? SKR_X64_MMU_PF_PRESENT : 0)));
            assert(!result.instructions && result.guest_pc == CODE_VA && result.machine.registers[0] == registers[0]);
            assert(get_entry(&fixture, 3, DATA_VA) == first_entry);
            assert(get_entry(&fixture, 3, DATA_VA + PAGE) == second_entry);
            assert(!memcmp(fixture.data, expected, sizeof expected));
        }

        const uint64_t second_entry = second_ro | (store ? PTE_WRITE : 0);
        put_entry(&fixture, 3, DATA_VA + PAGE, second_entry);
        assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
        assert(result.instructions == 2 && result.guest_pc == CODE_VA + sizeof bytes);
        assert(result.machine.registers[0] == (store ? registers[0] : UINT64_C(0x887766554433ef98)));
        const uint64_t ad = PTE_ACCESSED | (store ? PTE_DIRTY : 0);
        assert(get_entry(&fixture, 3, DATA_VA) == (first_entry | ad));
        assert(get_entry(&fixture, 3, DATA_VA + PAGE) == (second_entry | ad));
        if (store) {
            expected[0][PAGE - 1] = 0x11;
            expected[1][0] = 0x22;
        }
        assert(!memcmp(fixture.data, expected, sizeof expected));
    }
}

static void verify_last_page_byte_mov(SkrX64RunMode mode) {
    const uint8_t bytes[] = {0x8a, 0x23, 0x88, 0x03, 0xc3}; /* MOV AH,[rbx]; MOV [rbx],AL */
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code[0], bytes, sizeof bytes);
    put_entry(&fixture, 3, DATA_VA + PAGE, 0);
    fixture.data[0][PAGE - 1] = 0xd4;
    const uint64_t registers[16] = {[0] = UINT64_C(0x8877665544332211), [3] = DATA_VA + PAGE - 1};
    SkrX64RunResult result;

    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 3 && result.guest_pc == CODE_VA + sizeof bytes);
    assert(result.machine.registers[0] == UINT64_C(0x887766554433d411));
    assert(fixture.data[0][PAGE - 2] == 0x5a && fixture.data[0][PAGE - 1] == 0x11);
    assert(fixture.data[1][0] == 0xa5);
    assert(leaf_ad(&fixture, DATA_VA) == (PTE_ACCESSED | PTE_DIRTY));
    assert(get_entry(&fixture, 3, DATA_VA + PAGE) == 0);
}

static void verify_segmented_narrow_mov(SkrX64RunMode mode) {
    const uint8_t bytes[] = {
        0x64, 0x8a, 0x23,                 /* mov ah,fs:[rbx] */
        0x65, 0x66, 0x44, 0x89, 0x4b, 5,  /* mov gs:[rbx+5],r9w */
        0x66, 0x65, 0x44, 0x8b, 0x53, 5,  /* mov r10w,gs:[rbx+5] */
        0xf4
    };
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code[0], bytes, sizeof bytes);
    fixture.data[0][0xa0] = 0x27;
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig system = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    const uint64_t flags = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x401);
    SkrX64SystemState state = {
        .registers = {[0] = UINT64_C(0x112233445566a2c2), [3] = 0x70,
                      [9] = UINT64_C(0x5678900987657489), [10] = UINT64_C(0xcc3098adf11e2dfb)},
        .rip = CODE_VA, .rflags = flags, .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .segment_bases = {.fs = DATA_VA + 0x30, .gs = DATA_VA + PAGE + 0x50}
    };
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &system, CODE_VA, sizeof bytes,
                              &state, 8, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 4 && state.rip == CODE_VA + sizeof bytes);
    assert(state.registers[0] == UINT64_C(0x11223344556627c2) && state.registers[3] == 0x70);
    assert(state.registers[9] == UINT64_C(0x5678900987657489));
    assert(state.registers[10] == UINT64_C(0xcc3098adf11e7489));
    assert(fixture.data[1][0xc4] == 0xa5 && fixture.data[1][0xc5] == 0x89);
    assert(fixture.data[1][0xc6] == 0x74 && fixture.data[1][0xc7] == 0xa5);
    assert(state.rflags == flags && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(leaf_ad(&fixture, DATA_VA) == PTE_ACCESSED);
    assert(leaf_ad(&fixture, DATA_VA + PAGE) == (PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_leaf_alias(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t leaf_table = TABLE_PA + 3 * PAGE;
    const uint64_t alias_entry = leaf_table | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX;
    const size_t alias_offset = entry_offset(3, TABLE_ALIAS_VA) - 3 * PAGE;
    uint64_t registers[16] = {[3] = TABLE_ALIAS_VA + alias_offset};
    SkrX64RunResult result;
    put_entry(&fixture, 3, TABLE_ALIAS_VA, alias_entry);

    /* The data load sees the accessed bit set by its own address translation. */
    place_mov(&fixture, 8, 0);
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 2);
    assert(result.machine.registers[0] == (alias_entry | PTE_ACCESSED));
    assert(get_entry(&fixture, 3, TABLE_ALIAS_VA) == (alias_entry | PTE_ACCESSED));

    /* An explicit store to the leaf can then clear the implicit A/D bits. */
    place_mov(&fixture, 8, 1);
    registers[0] = alias_entry;
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 2);
    assert(get_entry(&fixture, 3, TABLE_ALIAS_VA) == alias_entry);
}

static void verify_add_leaf_alias(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t alias_entry = (TABLE_PA + 3 * PAGE) | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX;
    const size_t alias_offset = entry_offset(3, TABLE_ALIAS_VA) - 3 * PAGE;
    const uint64_t registers[16] = {
        [0] = UINT64_C(0) - (PTE_ACCESSED | PTE_DIRTY), [3] = TABLE_ALIAS_VA + alias_offset
    };
    put_entry(&fixture, 3, TABLE_ALIAS_VA, alias_entry);
    place_memory_alu(fixture.code[0], 8, 0x01);

    /* ADD sees A/D from its write translation and clears them in the explicit write. */
    SkrX64RunResult result;
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 2 && result.machine.registers[0] == registers[0]);
    assert(result.machine.flags == ((UINT64_C(1) << USIR_FLAG_CARRY) | (UINT64_C(1) << USIR_FLAG_SIGN)));
    assert(result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(get_entry(&fixture, 3, TABLE_ALIAS_VA) == alias_entry);
}

static void verify_qword_and_leaf_alias(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t code[] = {0x48, 0x83, 0x23, 0x40, 0xc3}; /* and qword [rbx],0x40; ret */
    memcpy(fixture.code[0], code, sizeof code);
    const uint64_t entry = (TABLE_PA + 3 * PAGE) | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX;
    const size_t offset = entry_offset(3, TABLE_ALIAS_VA) - 3 * PAGE;
    const uint64_t registers[16] = {[3] = TABLE_ALIAS_VA + offset};
    put_entry(&fixture, 3, TABLE_ALIAS_VA, entry);

    /* A/D are visible to the AND. Its result keeps only D and clears Present. */
    SkrX64RunResult result;
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 2 && result.guest_pc == CODE_VA + sizeof code);
    assert(get_entry(&fixture, 3, TABLE_ALIAS_VA) == PTE_DIRTY);
    assert(!result.machine.flags && result.machine.registers[3] == registers[3]);
    assert(result.machine.defined_flags ==
           (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(UINT64_C(1) << USIR_FLAG_AUXILIARY)));
}

static void verify_executable_leaf_alias(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t executable_table = TABLE_PA + sizeof fixture.tables;
    const uint64_t initial_entry = executable_table | UINT64_C(0xc3);
    assert(skr_machine_map_ram(&fixture.machine, executable_table, fixture.tables + 3 * PAGE,
                               PAGE, SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    put_entry(&fixture, 3, CODE_VA, initial_entry);

    /* Setting accessed changes the entry's low byte from RET to unsupported JRCXZ. */
    SkrX64RunResult result;
    assert(skr_x64_run_machine_paged(&fixture.machine, &fixture.config, 0,
                                    CODE_VA, 8, CODE_VA, NULL, 64, mode, &result) ==
           SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(!result.instructions && result.guest_pc == CODE_VA && result.stop_opcode == 0xe3);
    assert(result.mmu_status == SKR_X64_MMU_OK);
    assert(get_entry(&fixture, 3, CODE_VA) == (initial_entry | PTE_ACCESSED));
}

static int observed_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    unsigned *calls = context;
    (void)offset;
    ++*calls;
    memset(bytes, 0, size);
    return 1;
}

static int observed_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    unsigned *calls = context;
    (void)offset;
    (void)bytes;
    (void)size;
    ++*calls;
    return 1;
}

typedef struct NarrowMmio {
    uint8_t bytes[8];
    unsigned reads;
    unsigned writes;
} NarrowMmio;

static int narrow_mmio_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    NarrowMmio *device = context;
    assert((offset == 2 && size == 1) || (offset == 6 && size == 2));
    memcpy(bytes, device->bytes + offset, size);
    ++device->reads;
    return 1;
}

static int narrow_mmio_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    NarrowMmio *device = context;
    assert((offset == 1 && size == 1) || (offset == 4 && size == 2));
    memcpy(device->bytes + offset, bytes, size);
    ++device->writes;
    return 1;
}

static void verify_narrow_mmio(SkrX64RunMode mode) {
    const uint8_t bytes[] = {
        0x88, 0x63, 1,       /* mov [rbx+1],ah */
        0x66, 0x89, 0x4b, 4, /* mov [rbx+4],cx */
        0x8a, 0x63, 2,       /* mov ah,[rbx+2] */
        0x66, 0x8b, 0x53, 6, /* mov dx,[rbx+6] */
        0xc3
    };
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code[0], bytes, sizeof bytes);
    NarrowMmio device = {.bytes = {0x61, 0xb4, 0xa7, 0xba, 0xc3, 0x84, 0x95, 0xe6}};
    const uint8_t expected[] = {0x61, 0xa2, 0xa7, 0xba, 0xde, 0x67, 0x95, 0xe6};
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, sizeof device.bytes,
                                SKR_MACHINE_READ | SKR_MACHINE_WRITE, &device,
                                narrow_mmio_read, narrow_mmio_write) == SKR_MACHINE_OK);
    put_entry(&fixture, 3, DATA_VA, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);
    const uint64_t registers[16] = {
        [0] = UINT64_C(0x112233445566a2c2), [1] = UINT64_C(0x120934be78cc67de),
        [2] = UINT64_C(0x55faab298731d794), [3] = DATA_VA
    };
    SkrX64RunResult result;
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 5 && result.guest_pc == CODE_VA + sizeof bytes);
    assert(result.mmio_accesses == 4 && device.reads == 2 && device.writes == 2);
    assert(result.machine.registers[0] == UINT64_C(0x112233445566a7c2));
    assert(result.machine.registers[1] == registers[1]);
    assert(result.machine.registers[2] == UINT64_C(0x55faab298731e695));
    assert(!memcmp(device.bytes, expected, sizeof expected));
    assert(leaf_ad(&fixture, DATA_VA) == (PTE_ACCESSED | PTE_DIRTY));
    assert(leaf_ad(&fixture, DATA_VA + PAGE) == 0);
}

static void verify_immediate_stores(SkrX64RunMode mode) {
    const uint8_t ram_code[] = {
        0x48, 0xc7, 0x03, 0x78, 0x56, 0x34, 0x92, /* mov qword [rbx],signext(0x92345678) */
        0xc7, 0x42, 4, 0xc0, 0x03, 0x44, 0x80,   /* mov dword [rdx+4],0x804403c0 */
        0xc3
    };
    const uint8_t qword[] = {0x78, 0x56, 0x34, 0x92, 0xff, 0xff, 0xff, 0xff};
    const uint8_t dword[] = {0xc0, 0x03, 0x44, 0x80};
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code[0], ram_code, sizeof ram_code);
    uint8_t expected[2][PAGE];
    memcpy(expected, fixture.data, sizeof expected);
    uint64_t registers[16] = {
        [0] = UINT64_C(0xa1975482cf496318),
        [2] = DATA_VA + 0x100, [3] = DATA_VA + PAGE - 4
    };
    SkrX64RunResult result;
    uint64_t second_entry = get_entry(&fixture, 3, DATA_VA + PAGE);
    put_entry(&fixture, 3, DATA_VA + PAGE, second_entry & ~PTE_WRITE);
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_PAGE_FAULT);
    assert(!result.instructions && result.guest_pc == CODE_VA);
    assert(result.memory_address == DATA_VA + PAGE && result.memory_width == 8);
    assert(result.mmu.page_fault_error ==
           (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_USER));
    assert(!memcmp(expected, fixture.data, sizeof expected));
    assert(!leaf_ad(&fixture, DATA_VA) && !leaf_ad(&fixture, DATA_VA + PAGE));

    put_entry(&fixture, 3, DATA_VA + PAGE, second_entry);
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 3 && result.guest_pc == CODE_VA + sizeof ram_code);
    assert(!result.mmio_accesses && !memcmp(result.machine.registers, registers, sizeof registers));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
    memcpy(expected[0] + PAGE - 4, qword, 4);
    memcpy(expected[1], qword + 4, 4);
    memcpy(expected[0] + 0x104, dword, sizeof dword);
    assert(!memcmp(expected, fixture.data, sizeof expected));
    assert(leaf_ad(&fixture, DATA_VA) == (PTE_ACCESSED | PTE_DIRTY));
    assert(leaf_ad(&fixture, DATA_VA + PAGE) == (PTE_ACCESSED | PTE_DIRTY));

    const uint8_t mmio_code[] = {
        0xc6, 0x43, 1, 0xe7,           /* mov byte [rbx+1],0xe7 */
        0x66, 0xc7, 0x43, 4, 0x21, 0x84, /* mov word [rbx+4],0x8421 */
        0xc3
    };
    const uint8_t expected_mmio[] = {0x61, 0xe7, 0xa7, 0xba, 0x21, 0x84, 0x95, 0xe6};
    NarrowMmio device = {.bytes = {0x61, 0xb4, 0xa7, 0xba, 0xc3, 0x19, 0x95, 0xe6}};
    init_fixture(&fixture);
    memcpy(fixture.code[0], mmio_code, sizeof mmio_code);
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, sizeof device.bytes,
                                SKR_MACHINE_READ | SKR_MACHINE_WRITE, &device,
                                narrow_mmio_read, narrow_mmio_write) == SKR_MACHINE_OK);
    put_entry(&fixture, 3, DATA_VA, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);
    registers[3] = DATA_VA;
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 3 && result.guest_pc == CODE_VA + sizeof mmio_code);
    assert(result.mmio_accesses == 2 && device.writes == 2 && device.reads == 0);
    assert(!memcmp(device.bytes, expected_mmio, sizeof expected_mmio));
    assert(!memcmp(result.machine.registers, registers, sizeof registers));
    assert(leaf_ad(&fixture, DATA_VA) == (PTE_ACCESSED | PTE_DIRTY));
    assert(!leaf_ad(&fixture, DATA_VA + PAGE));
}

enum {
    CMP_CF = 1u << USIR_FLAG_CARRY,
    CMP_PF = 1u << USIR_FLAG_PARITY,
    CMP_AF = 1u << USIR_FLAG_AUXILIARY,
    CMP_ZF = 1u << USIR_FLAG_ZERO,
    CMP_SF = 1u << USIR_FLAG_SIGN,
    CMP_OF = 1u << USIR_FLAG_OVERFLOW,
    CMP_DF = 1u << USIR_FLAG_DIRECTION
};

static const uint8_t cmp_test_prepare_flags[] = {0xfd, 0x01, 0xd1}; /* STD; ADD ecx,edx */

static void verify_paged_memory_or_immediate(SkrX64RunMode mode) {
    const uint64_t before_flags = CMP_CF | CMP_PF | CMP_AF | CMP_OF | CMP_DF;
    const size_t op = sizeof cmp_test_prepare_flags;
    const struct {
        uint8_t code[5];
        unsigned length, width, base, displacement;
        size_t first;
        uint64_t operand, value, flags;
    } cases[] = {
        {{0x80, 0x48, 0x13, 0x02}, 4, 1, 0, 0x13, PAGE - 1, 0xc0, 0xc2, CMP_SF}, /* Linux printk. */
        {{0x80, 0x4b, 0x00, 0x00}, 4, 1, 3, 0, 0x50, 0, 0, CMP_PF | CMP_ZF},
        {{0x80, 0x4b, 0x00, 0x80}, 4, 1, 3, 0, 0x80, 1, 0x81, CMP_PF | CMP_SF},
        {{0x83, 0x4b, 0x4c, 0x02}, 4, 4, 3, 0x4c, 0x4c, 0, 2, 0}, /* Linux OR DWORD [RBX+0x4c],2 */
        {{0x83, 0x0b, 0x00}, 3, 4, 3, 0, 0x80, 0, 0, CMP_PF | CMP_ZF},
        {{0x83, 0x0b, 0x80}, 3, 4, 3, 0, PAGE - 2, 1, UINT32_C(0xffffff81), CMP_PF | CMP_SF},
        {{0x49, 0x83, 0x4d, 0x00, 0xff}, 5, 8, 13, 0, PAGE - 4,
         UINT64_C(0x1020304050607080), UINT64_MAX, CMP_PF | CMP_SF}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], cmp_test_prepare_flags, op);
        memcpy(fixture.code[0] + op, cases[sample].code, cases[sample].length);
        fixture.code[0][op + cases[sample].length] = 0xc3;
        const unsigned width = cases[sample].width;
        const size_t first = cases[sample].first;
        const int split = first + width > PAGE;
        uint64_t registers[16] = {[0] = UINT64_C(0x8877665544332211),
                                  [1] = UINT32_C(0x8fffffff), [2] = UINT32_C(0x80000001)};
        registers[cases[sample].base] = DATA_VA + first - cases[sample].displacement;
        uint64_t after_registers[16];
        memcpy(after_registers, registers, sizeof after_registers);
        after_registers[1] = UINT32_C(0x10000000);
        for (unsigned byte = 0; byte < width; ++byte) {
            size_t index = first + byte;
            fixture.data[index / PAGE][index % PAGE] = (uint8_t)(cases[sample].operand >> (8u * byte));
        }
        uint8_t expected[2][PAGE];
        memcpy(expected, fixture.data, sizeof expected);
        const uint64_t first_entry = get_entry(&fixture, 3, DATA_VA);
        const uint64_t second_entry = get_entry(&fixture, 3, DATA_VA + PAGE);
        SkrX64RunResult result;
        unsigned calls = 0;
        if (split || width == 1) {
            const uint64_t fault_address = split ? DATA_VA + PAGE : DATA_VA + first;
            const uint64_t fault_leaf = split ? DATA_VA + PAGE : DATA_VA;
            const uint64_t original_leaf = split ? second_entry : first_entry;
            assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                                        SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                                        observed_read, observed_write) == SKR_MACHINE_OK);
            const uint64_t mmio = MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX;
            const uint64_t denied[] = {0, original_leaf & ~PTE_WRITE, mmio};
            for (size_t fault = 0; fault < sizeof denied / sizeof denied[0]; ++fault) {
                put_entry(&fixture, 3, fault_leaf, denied[fault]);
                const int device = denied[fault] == mmio;
                assert(run(&fixture, CODE_VA, registers, mode, &result) ==
                       (device ? SKR_X64_RUN_MEMORY_FAULT : SKR_X64_RUN_PAGE_FAULT));
                assert(result.memory_address == fault_address && result.memory_width == width);
                if (device) {
                    assert(result.mmu_status == SKR_X64_MMU_OK);
                    assert(result.memory_status == SKR_MACHINE_NOT_RAM && !result.mmio_accesses);
                } else {
                    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
                    assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_USER |
                                                           (denied[fault] ? SKR_X64_MMU_PF_PRESENT : 0)));
                }
                assert(!calls && result.instructions == 2 && result.guest_pc == CODE_VA + op);
                assert(result.machine.flags == before_flags);
                assert(result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
                assert(!memcmp(result.machine.registers, after_registers, sizeof after_registers));
                assert(!memcmp(expected, fixture.data, sizeof expected));
                assert(get_entry(&fixture, 3, DATA_VA) == (split ? first_entry : denied[fault]));
                assert(get_entry(&fixture, 3, DATA_VA + PAGE) == (split ? denied[fault] : second_entry));
            }
            put_entry(&fixture, 3, fault_leaf, original_leaf);
        }
        assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
        assert(!calls && !result.mmio_accesses);
        assert(result.instructions == 4 && result.guest_pc == CODE_VA + op + cases[sample].length + 1);
        assert(!memcmp(result.machine.registers, after_registers, sizeof after_registers));
        assert((result.machine.flags & ~(uint64_t)CMP_AF) == (cases[sample].flags | CMP_DF));
        assert(result.machine.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        assert(get_entry(&fixture, 3, DATA_VA) == (first_entry | PTE_ACCESSED | PTE_DIRTY));
        assert(get_entry(&fixture, 3, DATA_VA + PAGE) ==
               (split ? second_entry | PTE_ACCESSED | PTE_DIRTY : second_entry));
        for (unsigned byte = 0; byte < width; ++byte) {
            size_t index = first + byte;
            expected[index / PAGE][index % PAGE] = (uint8_t)(cases[sample].value >> (8u * byte));
        }
        assert(!memcmp(expected, fixture.data, sizeof expected));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks >= 3);
    }

    const uint8_t register_or[] = {0x66, 0x83, 0xc8, 0x02}; /* OR AX,sign-extended imm8. */
    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    assert(skr_x64_lift_block(register_or, sizeof register_or, CODE_VA, &program, &lift) ==
           USIR_STATUS_UNSUPPORTED);
    assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    usir_program_free(&program);
}

static void verify_system_memory_and_dword_imm32(SkrX64RunMode mode) {
    const uint8_t code[] = {0x41, 0x81, 0x66, 0x30, 0x7f, 0xff, 0xff, 0xff};
    const uint64_t leaf = DATA_PA0 | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                           UINT64_C(0x400);
    const size_t slot = 0x30;
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code[0], code, sizeof code);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    const SkrX64SystemState initial = {
        .registers = {[0] = 0x1234, [6] = DATA_VA + 0x100, [14] = DATA_VA, [4] = DATA_VA + PAGE},
        .rip = CODE_VA, .rflags = fixed | UINT64_C(0x8d5), .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    memset(fixture.data[0], 0x5a, PAGE);
    const uint8_t cases[][4] = {{0x80, 0, 0, 0x80}, {0x80, 0, 0, 0}, {0x81, 0x80, 0x12, 0x34},
                                {0xff, 0xaa, 0x81, 0xff}, {0x01, 0, 0, 0x80}, {0xef, 0xcd, 0xab, 0x89}};
    const uint64_t flags[] = {0x84, 0x44, 0, 0x04, 0x80, 0x44};
    const size_t count = sizeof cases / sizeof cases[0];
    for (size_t trial = 0; trial < 2 * count; ++trial) {
        const size_t i = trial % count;
        uint8_t expected[PAGE];
        /* Restore the original mask before the second flag-seed pass. */
        memcpy(fixture.code[0], code, sizeof code);
        if (i >= 3) {
            /* Nonuniform, identity and zero masks. Even identity requires a write. */
            const uint8_t masks[][4] = {{0xff, 0x00, 0xff, 0x00}, {0xff, 0xff, 0xff, 0xff}, {0, 0, 0, 0}};
            memcpy(fixture.code[0] + 4, masks[i - 3], sizeof masks[0]);
        }
        memcpy(fixture.data[0] + slot, cases[i], sizeof cases[i]);
        memcpy(expected, fixture.data[0], sizeof expected);
        SkrX64SystemState state = initial;
        /* Complement the incoming arithmetic flags and DF; keep IF fixed. */
        if (trial >= count) state.rflags = fixed & ~UINT64_C(0x400);
        const uint64_t incoming_flags = state.rflags;
        const uint64_t expected_fixed = incoming_flags & fixed;
        SkrX64RunResult result;
        put_entry(&fixture, 3, DATA_VA, leaf & ~PTE_WRITE);
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA && state.cr2 == DATA_VA + slot);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == incoming_flags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data[0], expected, sizeof expected));

        put_entry(&fixture, 3, DATA_VA, leaf);
        if (i == 3) {
            const uint8_t masked[] = {0xff, 0x00, 0x81, 0x00};
            memcpy(expected + slot, masked, sizeof masked);
        } else if (i == 5) {
            memset(expected + slot, 0, sizeof cases[i]);
        } else if (i < 3) {
            expected[slot] &= 0x7f;
        } /* Identity mask (i == 4) leaves the complete page unchanged. */
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(result.memory_address == DATA_VA + slot && result.memory_width == 4);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert((state.rflags & ~UINT64_C(0x10)) == (expected_fixed | flags[i]));
        assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        assert(!memcmp(fixture.data[0], expected, sizeof expected));
        assert(get_entry(&fixture, 3, DATA_VA) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    assert(skr_x64_lift_block(code, sizeof code, CODE_VA, &program, &lift) == USIR_STATUS_UNSUPPORTED);
    assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    usir_program_free(&program);
}

static void verify_system_memory_or_dword_imm32(SkrX64RunMode mode) {
    const uint8_t code[] = {0x41,0x81,0x49,0x28,0x80,0,0,0};
    const uint64_t target=DATA_VA+0x28;
    const struct { uint32_t old, mask, value; uint64_t flags; } cases[] = {
        {0,0x80,0x80,0}, {0x80,0x80,0x80,0},
        {0x80000000,0x80,0x80000080,0x80}, {1,0x80,0x81,4},
        {0x12345678,0x80,0x123456f8,0}, {0xffffffff,0x80,0xffffffff,0x84},
        {0x01020304,0x80402010,0x81422314,0x84},
        {0,0,0,0x44}
    };
    for (size_t trial=0;trial<2*sizeof cases/sizeof cases[0];++trial) {
        const size_t i=trial%(sizeof cases/sizeof cases[0]);
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0],code,sizeof code);
        for (unsigned j=0;j<4;++j) {
            fixture.code[0][4+j]=(uint8_t)(cases[i].mask>>(8*j));
            fixture.data[0][0x28+j]=(uint8_t)(cases[i].old>>(8*j));
        }
        uint8_t before[2][PAGE], expected[2][PAGE];
        memcpy(before,fixture.data,sizeof before);
        memcpy(expected,before,sizeof expected);
        for (unsigned j=0;j<4;++j) expected[0][0x28+j]=(uint8_t)(cases[i].value>>(8*j));
        SkrX64Lapic lapic={0};
        assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
        const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
        const uint64_t fixed=SKR_X64_INTERRUPT_RFLAGS_FIXED |
            (trial<sizeof cases/sizeof cases[0] ? UINT64_C(0x400) : 0);
        const SkrX64SystemState initial={
            .registers={[9]=DATA_VA}, .rip=CODE_VA,
            .rflags=fixed | (trial<sizeof cases/sizeof cases[0] ? UINT64_C(0x8d5) : 0),
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        const uint64_t leaf=get_entry(&fixture,3,target);
        put_entry(&fixture,3,target,leaf & ~PTE_WRITE);
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
               sizeof code,&state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip==CODE_VA && state.cr2==target);
        assert(result.mmu.page_fault_error==(SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(state.rflags==initial.rflags && state.defined_flags==initial.defined_flags);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(!memcmp(fixture.data,before,sizeof before));
        assert(get_entry(&fixture,3,target)==(leaf & ~PTE_WRITE));
        put_entry(&fixture,3,target,leaf);
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
               sizeof code,&state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+sizeof code);
        assert(result.memory_address==target && result.memory_width==4);
        assert((state.rflags & ~UINT64_C(0x10))==(fixed | cases[i].flags));
        assert(state.defined_flags==(SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(!memcmp(fixture.data,expected,sizeof expected));
        assert(get_entry(&fixture,3,target)==(leaf | PTE_ACCESSED | PTE_DIRTY));
        assert(!leaf_ad(&fixture,DATA_VA+PAGE));
        if (mode==SKR_X64_RUN_NATIVE) assert(result.native_blocks==1);
    }
    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    assert(skr_x64_lift_block(code,sizeof code,CODE_VA,&program,&lift)==USIR_STATUS_UNSUPPORTED);
    assert(!lift.instruction_count && !program.instruction_count);
    usir_program_free(&program);
}

static void verify_system_memory_or_dword_negative_disp8(SkrX64RunMode mode) {
    /* A zero-extended disp8 or a missing REX.B selects other writable bytes. */
    const uint8_t code[] = {0x41,0x81,0x49,0xd8,0x01,0x02,0x04,0x08};
    const size_t target = 0x58;
    Fixture fixture;
    init_fixture(&fixture);
    memset(fixture.data[0],0x40,PAGE);
    uint8_t expected[PAGE];
    memcpy(expected,fixture.data[0],sizeof expected);
    expected[target]=0x41;
    expected[target+1]=0x42;
    expected[target+2]=0x44;
    expected[target+3]=0x48;
    memcpy(fixture.code[0],code,sizeof code);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={
        .registers={[1]=DATA_VA+0xc0,[9]=DATA_VA+0x80},
        .rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED
    };
    SkrX64SystemState state=initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
                          sizeof code,&state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions==1 && state.rip==CODE_VA+sizeof code);
    assert(result.memory_address==DATA_VA+target && result.memory_width==4);
    assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
    assert(!memcmp(fixture.data[0],expected,sizeof expected));
    if(mode==SKR_X64_RUN_NATIVE)assert(result.native_blocks==1);
}

static void verify_system_locked_qword_add_imm32(SkrX64RunMode mode) {
    const uint8_t code[] = {0xf0,0x49,0x81,0x84,0x24,0xa0,0,0,0,0,0x10,0,0};
    const uint64_t target = DATA_VA + 0xa0;
    const struct { uint64_t old, value; uint32_t imm; uint64_t flags; } cases[] = {
        {0,0x1000,0x1000,4},
        {UINT64_C(0xfffffffffffff000),0,0x1000,0x45},
        {UINT64_C(0x7ffffffffffff000),UINT64_C(0x8000000000000000),0x1000,0x884},
        {1,0,UINT32_MAX,0x55},
        {0,UINT64_C(0xffffffff80000000),0x80000000u,0x84},
        {1,1,0,0}
    };
    const size_t count=sizeof cases/sizeof cases[0];
    for (size_t trial=0;trial<2*count;++trial) {
        const size_t i=trial%count;
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0],code,sizeof code);
        for (unsigned j=0;j<4;++j) fixture.code[0][9+j]=(uint8_t)(cases[i].imm>>(8*j));
        for (unsigned j=0;j<8;++j) fixture.data[0][0xa0+j]=(uint8_t)(cases[i].old>>(8*j));
        uint8_t before[2][PAGE], expected[2][PAGE];
        memcpy(before,fixture.data,sizeof before);
        memcpy(expected,before,sizeof expected);
        for (unsigned j=0;j<8;++j) expected[0][0xa0+j]=(uint8_t)(cases[i].value>>(8*j));
        unsigned calls=0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
               SKR_MACHINE_READ | SKR_MACHINE_WRITE,&calls,observed_read,observed_write)==SKR_MACHINE_OK);
        SkrX64Lapic lapic={0};
        assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
        const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
        const uint64_t fixed=SKR_X64_INTERRUPT_RFLAGS_FIXED | (trial<count ? UINT64_C(0x400):0);
        const SkrX64SystemState initial={
            .registers={[12]=DATA_VA,[4]=DATA_VA+PAGE}, .rip=CODE_VA,
            .rflags=fixed | (trial<count ? UINT64_C(0x8d5):0),
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        const uint64_t leaf=get_entry(&fixture,3,target);
        const uint64_t denied[]={0,leaf & ~PTE_WRITE,MMIO_PA|PTE_PRESENT|PTE_WRITE|PTE_NX};
        for (size_t fault=0;fault<sizeof denied/sizeof denied[0];++fault) {
            SkrX64SystemState state=initial;
            SkrX64RunResult result;
            put_entry(&fixture,3,target,denied[fault]);
            assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
                   sizeof code,&state,1,mode,&result)==
                   (fault==2 ? SKR_X64_RUN_MEMORY_FAULT : SKR_X64_RUN_INTERRUPT_FAULT));
            assert(!result.instructions && state.rip==CODE_VA && result.memory_width==8);
            if (fault==2) assert(result.memory_status==SKR_MACHINE_NOT_RAM);
            else {
                assert(state.cr2==target);
                assert(result.mmu.page_fault_error==(SKR_X64_MMU_PF_WRITE |
                       (fault==1 ? SKR_X64_MMU_PF_PRESENT:0)));
            }
            assert(state.rflags==initial.rflags && state.defined_flags==initial.defined_flags);
            assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
            assert(!memcmp(fixture.data,before,sizeof before));
            assert(get_entry(&fixture,3,target)==denied[fault]);
            assert(!calls && !result.mmio_accesses);
            if (fault==2) {
                put_entry(&fixture,3,target,leaf);
                assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
                       sizeof code,&state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions==1 && state.rip==CODE_VA+sizeof code);
                assert(result.memory_address==target && result.memory_width==8);
                assert(state.rflags==(fixed | cases[i].flags));
                assert(state.defined_flags==SKR_X64_SYSTEM_DEFINED_FLAGS);
                assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
                assert(!memcmp(fixture.data,expected,sizeof expected));
                assert(get_entry(&fixture,3,target)==(leaf|PTE_ACCESSED|PTE_DIRTY));
                assert(!leaf_ad(&fixture,DATA_VA+PAGE));
                assert(!calls && !result.mmio_accesses);
                if (mode==SKR_X64_RUN_NATIVE) assert(result.native_blocks==1);
            }
        }
    }
}

static void verify_system_group1_immediate_matrix(SkrX64RunMode mode) {
    /* Native x86 register arithmetic oracle cross-checked for all 112 vectors.
       Register and memory immediate forms use the same architectural semantics. */
    const struct { unsigned width, short_imm, group, carry; uint64_t value, flags; } cases[] = {
        {8,0,0,0,UINT64_C(0x7f),0x801},
        {8,0,0,1,UINT64_C(0x7f),0x801},
        {8,0,1,0,UINT64_C(0xff),0x84},
        {8,0,1,1,UINT64_C(0xff),0x84},
        {8,0,2,0,UINT64_C(0x7f),0x801},
        {8,0,2,1,UINT64_C(0x80),0x91},
        {8,0,3,0,UINT64_C(0x7f),0x0},
        {8,0,3,1,UINT64_C(0x7e),0x4},
        {8,0,4,0,UINT64_C(0x80),0x80},
        {8,0,4,1,UINT64_C(0x80),0x80},
        {8,0,5,0,UINT64_C(0x7f),0x0},
        {8,0,5,1,UINT64_C(0x7f),0x0},
        {8,0,6,0,UINT64_C(0x7f),0x0},
        {8,0,6,1,UINT64_C(0x7f),0x0},
        {8,0,7,0,UINT64_C(0xff),0x0},
        {8,0,7,1,UINT64_C(0xff),0x0},
        {16,0,0,0,UINT64_C(0x80ff),0x84},
        {16,0,0,1,UINT64_C(0x80ff),0x84},
        {16,0,1,0,UINT64_C(0x80ff),0x84},
        {16,0,1,1,UINT64_C(0x80ff),0x84},
        {16,0,2,0,UINT64_C(0x80ff),0x84},
        {16,0,2,1,UINT64_C(0x8100),0x94},
        {16,0,3,0,UINT64_C(0x7fff),0x804},
        {16,0,3,1,UINT64_C(0x7ffe),0x800},
        {16,0,4,0,UINT64_C(0x0),0x44},
        {16,0,4,1,UINT64_C(0x0),0x44},
        {16,0,5,0,UINT64_C(0x7fff),0x804},
        {16,0,5,1,UINT64_C(0x7fff),0x804},
        {16,0,6,0,UINT64_C(0x80ff),0x84},
        {16,0,6,1,UINT64_C(0x80ff),0x84},
        {16,0,7,0,UINT64_C(0x807f),0x804},
        {16,0,7,1,UINT64_C(0x807f),0x804},
        {16,1,0,0,UINT64_C(0x7fff),0x805},
        {16,1,0,1,UINT64_C(0x7fff),0x805},
        {16,1,1,0,UINT64_C(0xffff),0x84},
        {16,1,1,1,UINT64_C(0xffff),0x84},
        {16,1,2,0,UINT64_C(0x7fff),0x805},
        {16,1,2,1,UINT64_C(0x8000),0x95},
        {16,1,3,0,UINT64_C(0x80ff),0x85},
        {16,1,3,1,UINT64_C(0x80fe),0x81},
        {16,1,4,0,UINT64_C(0x8000),0x84},
        {16,1,4,1,UINT64_C(0x8000),0x84},
        {16,1,5,0,UINT64_C(0x80ff),0x85},
        {16,1,5,1,UINT64_C(0x80ff),0x85},
        {16,1,6,0,UINT64_C(0x7fff),0x4},
        {16,1,6,1,UINT64_C(0x7fff),0x4},
        {16,1,7,0,UINT64_C(0x807f),0x85},
        {16,1,7,1,UINT64_C(0x807f),0x85},
        {32,0,0,0,UINT64_C(0x800000ff),0x84},
        {32,0,0,1,UINT64_C(0x800000ff),0x84},
        {32,0,1,0,UINT64_C(0x800000ff),0x84},
        {32,0,1,1,UINT64_C(0x800000ff),0x84},
        {32,0,2,0,UINT64_C(0x800000ff),0x84},
        {32,0,2,1,UINT64_C(0x80000100),0x94},
        {32,0,3,0,UINT64_C(0x7fffffff),0x804},
        {32,0,3,1,UINT64_C(0x7ffffffe),0x800},
        {32,0,4,0,UINT64_C(0x0),0x44},
        {32,0,4,1,UINT64_C(0x0),0x44},
        {32,0,5,0,UINT64_C(0x7fffffff),0x804},
        {32,0,5,1,UINT64_C(0x7fffffff),0x804},
        {32,0,6,0,UINT64_C(0x800000ff),0x84},
        {32,0,6,1,UINT64_C(0x800000ff),0x84},
        {32,0,7,0,UINT64_C(0x8000007f),0x804},
        {32,0,7,1,UINT64_C(0x8000007f),0x804},
        {32,1,0,0,UINT64_C(0x7fffffff),0x805},
        {32,1,0,1,UINT64_C(0x7fffffff),0x805},
        {32,1,1,0,UINT64_C(0xffffffff),0x84},
        {32,1,1,1,UINT64_C(0xffffffff),0x84},
        {32,1,2,0,UINT64_C(0x7fffffff),0x805},
        {32,1,2,1,UINT64_C(0x80000000),0x95},
        {32,1,3,0,UINT64_C(0x800000ff),0x85},
        {32,1,3,1,UINT64_C(0x800000fe),0x81},
        {32,1,4,0,UINT64_C(0x80000000),0x84},
        {32,1,4,1,UINT64_C(0x80000000),0x84},
        {32,1,5,0,UINT64_C(0x800000ff),0x85},
        {32,1,5,1,UINT64_C(0x800000ff),0x85},
        {32,1,6,0,UINT64_C(0x7fffffff),0x4},
        {32,1,6,1,UINT64_C(0x7fffffff),0x4},
        {32,1,7,0,UINT64_C(0x8000007f),0x85},
        {32,1,7,1,UINT64_C(0x8000007f),0x85},
        {64,0,0,0,UINT64_C(0x80000000000000ff),0x84},
        {64,0,0,1,UINT64_C(0x80000000000000ff),0x84},
        {64,0,1,0,UINT64_C(0x80000000000000ff),0x84},
        {64,0,1,1,UINT64_C(0x80000000000000ff),0x84},
        {64,0,2,0,UINT64_C(0x80000000000000ff),0x84},
        {64,0,2,1,UINT64_C(0x8000000000000100),0x94},
        {64,0,3,0,UINT64_C(0x7fffffffffffffff),0x804},
        {64,0,3,1,UINT64_C(0x7ffffffffffffffe),0x800},
        {64,0,4,0,UINT64_C(0x0),0x44},
        {64,0,4,1,UINT64_C(0x0),0x44},
        {64,0,5,0,UINT64_C(0x7fffffffffffffff),0x804},
        {64,0,5,1,UINT64_C(0x7fffffffffffffff),0x804},
        {64,0,6,0,UINT64_C(0x80000000000000ff),0x84},
        {64,0,6,1,UINT64_C(0x80000000000000ff),0x84},
        {64,0,7,0,UINT64_C(0x800000000000007f),0x804},
        {64,0,7,1,UINT64_C(0x800000000000007f),0x804},
        {64,1,0,0,UINT64_C(0x7fffffffffffffff),0x805},
        {64,1,0,1,UINT64_C(0x7fffffffffffffff),0x805},
        {64,1,1,0,UINT64_C(0xffffffffffffffff),0x84},
        {64,1,1,1,UINT64_C(0xffffffffffffffff),0x84},
        {64,1,2,0,UINT64_C(0x7fffffffffffffff),0x805},
        {64,1,2,1,UINT64_C(0x8000000000000000),0x95},
        {64,1,3,0,UINT64_C(0x80000000000000ff),0x85},
        {64,1,3,1,UINT64_C(0x80000000000000fe),0x81},
        {64,1,4,0,UINT64_C(0x8000000000000000),0x84},
        {64,1,4,1,UINT64_C(0x8000000000000000),0x84},
        {64,1,5,0,UINT64_C(0x80000000000000ff),0x85},
        {64,1,5,1,UINT64_C(0x80000000000000ff),0x85},
        {64,1,6,0,UINT64_C(0x7fffffffffffffff),0x4},
        {64,1,6,1,UINT64_C(0x7fffffffffffffff),0x4},
        {64,1,7,0,UINT64_C(0x800000000000007f),0x85},
        {64,1,7,1,UINT64_C(0x800000000000007f),0x85},
    };
    for (size_t i=0;i<sizeof cases/sizeof cases[0];++i) {
        const unsigned w=cases[i].width, bytes=w/8, g=cases[i].group;
        const uint64_t mask=UINT64_MAX>>(64-w);
        const uint64_t old=(UINT64_C(1)<<(w-1))|127;
        const unsigned logical=g==1||g==4||g==6;
        const uint64_t fixed=SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
        const uint64_t expected_flags=fixed | cases[i].flags;
        const uint64_t flag_mask=logical ? ~UINT64_C(0x10) : UINT64_MAX;
        for (unsigned form=0;form<3;++form) {
            const unsigned memory=form==1, accumulator=form==2;
            if (accumulator && cases[i].short_imm) continue;
            const unsigned reg=accumulator ? 0 : 9;
            Fixture fixture;
            init_fixture(&fixture);
            uint8_t code[10];
            size_t n=0;
            if (w==16) code[n++]=0x66;
            if (accumulator) {
                if (w==64) code[n++]=0x48;
                code[n++]=(uint8_t)((g<<3)|(w==8?4u:5u));
            } else {
                code[n++]=w==64 ? 0x49 : 0x41; /* REX.B: R9 or [R9+disp8]. */
                code[n++]=w==8 ? 0x80 : cases[i].short_imm ? 0x83 : 0x81;
                code[n++]=(uint8_t)((memory?0x41:0xc1)|(g<<3));
                if (memory) code[n++]=0x28;
            }
            code[n++]=0x80;
            if (w!=8 && !cases[i].short_imm)
                for (unsigned j=1;j<(w==16?2u:4u);++j) code[n++]=0;
            memcpy(fixture.code[0],code,n);
            for (unsigned j=0;j<bytes;++j)
                fixture.data[0][0x28+j]=(uint8_t)(old>>(8*j));
            uint8_t before[2][PAGE], expected[2][PAGE];
            memcpy(before,fixture.data,sizeof before);
            memcpy(expected,before,sizeof expected);
            SkrX64Lapic lapic={0};
            assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
            const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
            const uint64_t seed=UINT64_C(0x123456789abcdef0);
            const uint64_t initial_register=(seed & ~mask)|old;
            SkrX64SystemState state={
                .rip=CODE_VA,
                .rflags=fixed | (cases[i].carry?1:0) | UINT64_C(0x8d4),
                .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS
            };
            state.registers[reg]=memory?DATA_VA:initial_register;
            SkrX64SystemState initial=state;
            SkrX64RunResult result;
            const uint64_t leaf=get_entry(&fixture,3,DATA_VA);
            if (memory && g!=7) {
                put_entry(&fixture,3,DATA_VA,leaf & ~PTE_WRITE);
                assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
                       n,&state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
                assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA+0x28);
                assert(state.rflags==initial.rflags && state.defined_flags==initial.defined_flags);
                assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
                assert(!memcmp(fixture.data,before,sizeof before));
                assert(get_entry(&fixture,3,DATA_VA)==(leaf & ~PTE_WRITE));
                put_entry(&fixture,3,DATA_VA,leaf);
                for (unsigned j=0;j<bytes;++j)
                    expected[0][0x28+j]=(uint8_t)(cases[i].value>>(8*j));
            } else if (memory) {
                /* CMP must not require write permission. */
                put_entry(&fixture,3,DATA_VA,leaf & ~PTE_WRITE);
            }
            assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
                   n,&state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions==1 && state.rip==CODE_VA+n);
            assert((state.rflags & flag_mask)==expected_flags);
            assert(state.defined_flags==(SKR_X64_SYSTEM_DEFINED_FLAGS &
                  ~(logical?(uint64_t)CMP_AF:UINT64_C(0))));
            if (!memory && g!=7)
                initial.registers[reg]=(w==32?0:(initial_register & ~mask))|cases[i].value;
            assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
            assert(!memcmp(fixture.data,expected,sizeof expected));
            if (memory) {
                assert(result.memory_width==bytes && result.memory_address==DATA_VA+0x28);
                assert(leaf_ad(&fixture,DATA_VA)==(PTE_ACCESSED|(g==7?0:PTE_DIRTY)));
            } else assert(!result.memory_width && !leaf_ad(&fixture,DATA_VA));
            assert(!leaf_ad(&fixture,DATA_VA+PAGE));
            if (mode==SKR_X64_RUN_NATIVE) assert(result.native_blocks==1);
        }
    }
}

static void verify_system_unary_group3_matrix(SkrX64RunMode mode) {
    for (unsigned w=8;w<=64;w*=2) {
        const unsigned bytes=w/8;
        const uint64_t mask=UINT64_MAX>>(64-w), sign=UINT64_C(1)<<(w-1);
        const uint64_t inputs[]={0,1,mask,sign,sign-1};
        const uint64_t neg_flags[]={0x44,0x95,0x11,0x885,0x11};
        for (unsigned neg=0;neg<2;++neg) for (unsigned mem=0;mem<2;++mem)
        for (size_t i=0;i<sizeof inputs/sizeof inputs[0];++i) {
            Fixture fixture;
            init_fixture(&fixture);
            uint8_t code[6];
            size_t n=0;
            if (w==16) code[n++]=0x66;
            code[n++]=w==64?0x49:0x41;
            code[n++]=w==8?0xf6:0xf7;
            code[n++]=(uint8_t)((mem?0x41:0xc1)|((neg?3u:2u)<<3));
            if (mem) code[n++]=0x28;
            memcpy(fixture.code[0],code,n);
            const uint64_t old=inputs[i], value=(neg?(UINT64_C(0)-old):~old)&mask;
            for (unsigned j=0;j<bytes;++j) fixture.data[0][0x28+j]=(uint8_t)(old>>(8*j));
            uint8_t before[2][PAGE], expected[2][PAGE];
            memcpy(before,fixture.data,sizeof before);
            memcpy(expected,before,sizeof expected);
            if (mem) for (unsigned j=0;j<bytes;++j) expected[0][0x28+j]=(uint8_t)(value>>(8*j));
            SkrX64Lapic lapic={0};
            assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
            const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
            const uint64_t fixed=SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
            const uint64_t initial_reg=(UINT64_C(0x123456789abcdef0)&~mask)|old;
            SkrX64SystemState state={.registers={[9]=mem?DATA_VA:initial_reg},
                .rip=CODE_VA,.rflags=fixed|UINT64_C(0x8d5),
                .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS};
            SkrX64SystemState initial=state;
            SkrX64RunResult result;
            const uint64_t leaf=get_entry(&fixture,3,DATA_VA);
            if (mem) {
                put_entry(&fixture,3,DATA_VA,leaf & ~PTE_WRITE);
                assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
                       n,&state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
                assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA+0x28);
                assert(state.rflags==initial.rflags && state.defined_flags==initial.defined_flags);
                assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
                assert(!memcmp(fixture.data,before,sizeof before));
                assert(get_entry(&fixture,3,DATA_VA)==(leaf & ~PTE_WRITE));
                put_entry(&fixture,3,DATA_VA,leaf);
            }
            assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
                   n,&state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions==1 && state.rip==CODE_VA+n);
            uint64_t flags=neg_flags[i];
            if (neg && w==8 && i==3) flags=0x881; /* 0x80 has odd parity. */
            if (neg && w>8 && i==1) flags=0x95;
            if (neg && i==2) flags=0x11;
            if (neg && i==4) flags=w==8?0x95:0x91;
            assert(state.rflags==(neg?(fixed|flags):initial.rflags));
            assert(state.defined_flags==initial.defined_flags);
            if (!mem) initial.registers[9]=(w==32?0:(initial_reg&~mask))|value;
            assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
            assert(!memcmp(fixture.data,expected,sizeof expected));
            if (mem) {
                assert(result.memory_address==DATA_VA+0x28 && result.memory_width==bytes);
                assert(leaf_ad(&fixture,DATA_VA)==(PTE_ACCESSED|PTE_DIRTY));
            } else assert(!result.memory_width && !leaf_ad(&fixture,DATA_VA));
            if (mode==SKR_X64_RUN_NATIVE) assert(result.native_blocks==1);
        }
    }
}

static void verify_system_locked_memory_and_byte(SkrX64RunMode mode) {
    const uint64_t linux_rip = UINT64_C(0xffffffff837e83c2);
    const uint64_t first = UINT64_C(0xffffffff83782a80);
    const uint64_t second = UINT64_C(0xffffffff83782a00);
    const uint8_t bytes[] = {
        0xf0, 0x80, 0x25, 0xb6, 0xa6, 0xf9, 0xff, 0xfe,
        0xf0, 0x80, 0x25, 0x2e, 0xa6, 0xf9, 0xff, 0xfe
    };
    const uint64_t leaf = DATA_PA0 | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                           UINT64_C(0x400);
    const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF;
    Fixture fixture;
    init_fixture(&fixture);
    for (unsigned level = 0; level < 3; ++level)
        put_entry(&fixture, level, linux_rip, (TABLE_PA + (level + 1) * PAGE) | PTE_PRESENT | PTE_WRITE);
    put_entry(&fixture, 3, linux_rip, CODE_PA0 | PTE_PRESENT);
    uint8_t *code = fixture.code[0] + (linux_rip & (PAGE - 1));
    memcpy(code, bytes, sizeof bytes);
    fixture.data[0][first & (PAGE - 1)] = 0;
    fixture.data[0][second & (PAGE - 1)] = 0;
    uint8_t expected[PAGE];
    memcpy(expected, fixture.data[0], sizeof expected);

    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    const SkrX64SystemState initial = {
        .registers = {[0] = UINT64_C(0x1122334455667788), [4] = DATA_VA + PAGE},
        .rip = linux_rip, .rflags = fixed | UINT64_C(0x8d5), .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    const struct { unsigned instruction; uint64_t address; uint8_t input, output; unsigned flags; } cases[] = {
        {0, first, 0, 0, 0x44}, {8, second, 0, 0, 0x44}, {0, first, 0x83, 0x82, 0x84}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const uint64_t addr = cases[sample].address;
        const size_t slot = addr & (PAGE - 1);
        fixture.data[0][slot] = cases[sample].input;
        expected[slot] = cases[sample].output;
        put_entry(&fixture, 3, addr, leaf);
        SkrX64SystemState state = initial;
        state.rip += cases[sample].instruction;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, linux_rip,
                                  sizeof bytes, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == linux_rip + cases[sample].instruction + 8);
        assert(result.memory_address == addr && result.memory_width == 1);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert((state.rflags & ~UINT64_C(0x10)) == (fixed | cases[sample].flags));
        assert(state.defined_flags == defined);
        assert(!memcmp(fixture.data[0], expected, sizeof expected));
        assert(get_entry(&fixture, 3, addr) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                               &calls, observed_read, observed_write) == SKR_MACHINE_OK);
    const uint64_t mmio_leaf = MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t denied[] = {0, leaf & ~PTE_WRITE, mmio_leaf};
    for (size_t fault = 0; fault < sizeof denied / sizeof denied[0]; ++fault) {
        put_entry(&fixture, 3, first, denied[fault]);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        const int device = denied[fault] == mmio_leaf;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, linux_rip,
                                  sizeof bytes, &state, 1, mode, &result) ==
               (device ? SKR_X64_RUN_MEMORY_FAULT : SKR_X64_RUN_INTERRUPT_FAULT));
        assert(!result.instructions && !result.exception_entries && state.rip == linux_rip);
        assert(result.memory_address == first && result.memory_width == 1);
        if (device) {
            assert(result.memory_status == SKR_MACHINE_NOT_RAM);
        } else {
            assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && state.cr2 == first);
            assert(result.mmu.page_fault_error ==
                   (SKR_X64_MMU_PF_WRITE | (denied[fault] ? SKR_X64_MMU_PF_PRESENT : 0)));
        }
        assert(!calls && !result.mmio_accesses);
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(!memcmp(fixture.data[0], expected, sizeof expected));
        assert(get_entry(&fixture, 3, first) == denied[fault]);
    }

    const uint8_t rejected[][5] = {
        {0xf0, 0x80, 0xe0, 0xfe},       /* Register destination. */
        {0xf0, 0x64, 0x80, 0x20, 0xfe}, /* FS prefix. */
        {0xf0, 0x66, 0x80, 0x20, 0xfe}, /* Operand-size prefix. */
        {0xf0, 0x83, 0x20, 0xfe},       /* Dword memory AND. */
        {0xf0, 0x80, 0x30, 0xfe}        /* Other locked byte group. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(code, rejected[sample], sizeof rejected[sample]);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, linux_rip,
                                  sizeof bytes, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == 0xf0 && state.rip == linux_rip);
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(!memcmp(fixture.data[0], expected, sizeof expected));
        assert(!calls && !result.mmio_accesses && get_entry(&fixture, 3, first) == mmio_leaf);
    }
}

static void verify_paged_word_register_or(SkrX64RunMode mode) {
    const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF;
    const uint64_t linux_rip = UINT64_C(0xffffffff837f93ad);
    const uint64_t linux_target = UINT64_C(0xffffffff8378186e);
    const uint8_t linux_code[] = {0x66, 0x09, 0x05, 0xba, 0x84, 0xf8, 0xff};
    {
        Fixture fixture;
        init_fixture(&fixture);
        /* The two addresses share their first three page-table indices. */
        for (unsigned level = 0; level < 3; ++level)
            put_entry(&fixture, level, linux_rip,
                      (TABLE_PA + (level + 1) * PAGE) | PTE_PRESENT | PTE_WRITE);
        put_entry(&fixture, 3, linux_rip, CODE_PA0 | PTE_PRESENT);
        put_entry(&fixture, 3, linux_target, DATA_PA0 | PTE_PRESENT | PTE_WRITE | PTE_NX);
        memcpy(fixture.code[0] + (linux_rip & (PAGE - 1)), linux_code, sizeof linux_code);
        const size_t first = linux_target & (PAGE - 1);
        fixture.data[0][first] = fixture.data[0][first + 1] = 0;
        uint8_t expected[PAGE];
        memcpy(expected, fixture.data[0], sizeof expected);
        expected[first] = 1;

        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | (UINT64_C(1) << 10);
        SkrX64SystemState state = {
            .registers = {[0] = UINT64_C(0xfedcba9876540001), [4] = DATA_VA + PAGE},
            .rip = linux_rip, .rflags = fixed | UINT64_C(0x8d5),
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        uint64_t registers[16];
        memcpy(registers, state.registers, sizeof registers);
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, linux_rip,
                                  sizeof linux_code, &state, 1, mode, &result) ==
               SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == linux_rip + sizeof linux_code);
        assert(result.memory_address == linux_target && result.memory_width == 2);
        assert(!memcmp(state.registers, registers, sizeof registers));
        assert((state.rflags & ~(UINT64_C(1) << 4)) == fixed && state.defined_flags == defined);
        assert(!memcmp(fixture.data[0], expected, sizeof expected));
        assert(leaf_ad(&fixture, linux_target) == (PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    const uint8_t split_code[] = {0x66, 0x45, 0x09, 0x5d, 0x00, 0xc3}; /* OR WORD [R13],R11W; RET */
    const size_t op = sizeof cmp_test_prepare_flags;
    for (unsigned zero = 0; zero <= 1; ++zero) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], cmp_test_prepare_flags, op);
        memcpy(fixture.code[0] + op, split_code, sizeof split_code);
        fixture.data[0][PAGE - 1] = zero ? 0 : 1;
        fixture.data[1][0] = zero ? 0 : 2;
        uint8_t expected[2][PAGE];
        memcpy(expected, fixture.data, sizeof expected);
        const uint64_t first_entry = get_entry(&fixture, 3, DATA_VA);
        const uint64_t second_entry = get_entry(&fixture, 3, DATA_VA + PAGE);
        const uint64_t registers[16] = {
            [1] = UINT32_C(0x8fffffff), [2] = UINT32_C(0x80000001),
            [3] = UINT64_C(0xffff), [5] = DATA_VA,
            [11] = UINT64_C(0x1122334455660000) | (zero ? 0 : 0x8002),
            [13] = DATA_VA + PAGE - 1
        };
        uint64_t after_registers[16];
        memcpy(after_registers, registers, sizeof after_registers);
        after_registers[1] = UINT32_C(0x10000000);
        SkrX64RunResult result;
        for (unsigned present = 0; present <= 1; ++present) {
            const uint64_t denied = present ? second_entry & ~PTE_WRITE : 0;
            put_entry(&fixture, 3, DATA_VA + PAGE, denied);
            assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_PAGE_FAULT);
            assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
            assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_USER |
                                                   (present ? SKR_X64_MMU_PF_PRESENT : 0)));
            assert(result.memory_address == DATA_VA + PAGE && result.memory_width == 2);
            assert(result.instructions == 2 && result.guest_pc == CODE_VA + op);
            assert(result.machine.flags == (CMP_CF | CMP_PF | CMP_AF | CMP_OF | CMP_DF));
            assert(result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
            assert(!memcmp(result.machine.registers, after_registers, sizeof after_registers));
            assert(!memcmp(fixture.data, expected, sizeof expected));
            assert(get_entry(&fixture, 3, DATA_VA) == first_entry);
            assert(get_entry(&fixture, 3, DATA_VA + PAGE) == denied);
        }
        put_entry(&fixture, 3, DATA_VA + PAGE, second_entry);
        assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
        assert(result.instructions == 4 && result.guest_pc == CODE_VA + op + sizeof split_code);
        assert(!memcmp(result.machine.registers, after_registers, sizeof after_registers));
        assert((result.machine.flags & ~(uint64_t)CMP_AF) ==
               (CMP_DF | CMP_PF | (zero ? CMP_ZF : CMP_SF)));
        assert(result.machine.defined_flags == defined);
        assert(get_entry(&fixture, 3, DATA_VA) == (first_entry | PTE_ACCESSED | PTE_DIRTY));
        assert(get_entry(&fixture, 3, DATA_VA + PAGE) == (second_entry | PTE_ACCESSED | PTE_DIRTY));
        expected[0][PAGE - 1] = zero ? 0 : 3;
        expected[1][0] = zero ? 0 : 0x82;
        assert(!memcmp(fixture.data, expected, sizeof expected));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks >= 3);
    }

    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    for (size_t length = 1; length < sizeof linux_code; ++length) {
        assert(skr_x64_lift_block(linux_code, length, linux_rip, &program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    const struct { uint8_t code[4]; unsigned length; } rejected[] = {
        {{0x09, 0x03}, 2},             /* Dword memory OR. */
        {{0xf0, 0x48, 0x09, 0x03}, 4}, /* Locked qword memory OR. */
        {{0xf0, 0x66, 0x09, 0x03}, 4}  /* Locked word memory OR. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        assert(skr_x64_lift_block(rejected[sample].code, rejected[sample].length,
                                  CODE_VA, &program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    usir_program_free(&program);
}

static void verify_paged_locked_bts_register(SkrX64RunMode mode) {
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    const uint64_t undefined = UINT64_C(0x894); /* PF/AF/SF/OF */
    const uint64_t zf_df = UINT64_C(0x440);
    const uint64_t defined = CMP_CF | CMP_ZF | CMP_DF;
    const uint64_t linux_rip = UINT64_C(0xffffffff837ef007);
    const uint64_t linux_target = UINT64_C(0xffffffff8377f260);
    const uint8_t linux_code[] = {0xf0, 0x48, 0x0f, 0xab, 0x05, 0x50, 0x02, 0xf9, 0xff};
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (unsigned level = 0; level < 3; ++level)
        put_entry(&fixture, level, linux_rip,
                  (TABLE_PA + (level + 1) * PAGE) | PTE_PRESENT | PTE_WRITE);
    put_entry(&fixture, 3, linux_rip, CODE_PA0 | PTE_PRESENT);
    put_entry(&fixture, 3, linux_target, DATA_PA0 | PTE_PRESENT | PTE_WRITE | PTE_NX);
    memcpy(fixture.code[0] + (linux_rip & (PAGE - 1)), linux_code, sizeof linux_code);
    const size_t linux_offset = linux_target & (PAGE - 1);
    memset(fixture.data[0] + linux_offset, 0, 8);
    uint8_t expected[2][PAGE];
    memcpy(expected, fixture.data, sizeof expected);
    expected[0][linux_offset] = 1;
    SkrX64RunResult result;
    for (unsigned old_bit = 0; old_bit <= 1; ++old_bit) {
        SkrX64SystemState state = {
            .registers = {[4] = DATA_VA + PAGE},
            .rip = linux_rip, .rflags = fixed | zf_df | undefined | !old_bit,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, linux_rip,
                                  sizeof linux_code, &state, 1, mode, &result) ==
               SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == linux_rip + sizeof linux_code);
        assert(result.memory_address == linux_target && result.memory_width == 8);
        assert(!state.registers[0] && state.registers[4] == DATA_VA + PAGE);
        assert((state.rflags & ~undefined) == (fixed | zf_df | old_bit));
        assert(state.defined_flags == defined);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(leaf_ad(&fixture, linux_target) == (PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    const uint8_t base_code[] = {0xf0, 0x4d, 0x0f, 0xab, 0x5d, 0x00}; /* LOCK BTS [R13],R11 */
    const uint8_t alias_code[] = {0xf0, 0x4f, 0x0f, 0xab, 0x5c, 0x9d, 0x00}; /* [R13+R11*4],R11 */
    const struct { uint64_t index, base_delta; unsigned bit, alias; } positions[] = {
        {64, UINT64_C(0) - 8, 0, 0},
        {130, UINT64_C(0) - 16, 2, 0},
        {UINT64_MAX, 8, 63, 0},
        {UINT64_MAX - 63, 8, 0, 0},
        {UINT64_MAX - 64, 16, 63, 0},
        {UINT64_MAX, 12, 63, 1}, /* SIB index -1 selects base-4 before the bit offset. */
        {UINT64_C(0x8000000000000000), UINT64_C(0x1000000000000000), 0, 0},
        {UINT64_C(0x7fffffffffffffff), UINT64_C(0xf000000000000008), 63, 0}
    };
    const size_t offset = 0x180;
    for (size_t sample = 0; sample < sizeof positions / sizeof positions[0]; ++sample) {
        const uint8_t *code = positions[sample].alias ? alias_code : base_code;
        const size_t length = positions[sample].alias ? sizeof alias_code : sizeof base_code;
        memcpy(fixture.code[0], code, length);
        memset(fixture.data[0] + offset, 0, 8);
        memcpy(expected, fixture.data, sizeof expected);
        const unsigned bit = positions[sample].bit;
        expected[0][offset + bit / 8] = (uint8_t)(1u << (bit % 8));
        SkrX64SystemState state = {
            .registers = {[0] = 17, [3] = 18, [4] = DATA_VA + PAGE, [5] = DATA_VA,
                          [11] = positions[sample].index,
                          [13] = DATA_VA + offset + positions[sample].base_delta},
            .rip = CODE_VA, .rflags = fixed | undefined | 1,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)(CMP_ZF | CMP_DF)
        };
        uint64_t registers[16];
        memcpy(registers, state.registers, sizeof registers);
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  length, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + length);
        assert(result.memory_address == DATA_VA + offset && result.memory_width == 8);
        assert(!memcmp(registers, state.registers, sizeof registers));
        assert((state.rflags & ~undefined) == fixed && state.defined_flags == CMP_CF);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    memcpy(fixture.code[0], base_code, sizeof base_code);
    fixture.data[1][3] = 0x12;
    memcpy(expected, fixture.data, sizeof expected);
    const uint64_t first_entry = get_entry(&fixture, 3, DATA_VA);
    const uint64_t second_entry = get_entry(&fixture, 3, DATA_VA + PAGE);
    const uint64_t next_page = DATA_VA + PAGE;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                                SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                                observed_read, observed_write) == SKR_MACHINE_OK);
    const uint64_t mmio = MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t denied[] = {0, second_entry & ~PTE_WRITE, mmio};
    const SkrX64SystemState initial = {
        .registers = {[4] = DATA_VA + 2 * PAGE, [11] = UINT64_MAX, [13] = next_page + 4},
        .rip = CODE_VA, .rflags = fixed | zf_df | undefined | 1,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    for (size_t fault = 0; fault < sizeof denied / sizeof denied[0]; ++fault) {
        put_entry(&fixture, 3, next_page, denied[fault]);
        SkrX64SystemState state = initial;
        const int device = denied[fault] == mmio;
        /* There is no guest #PF gate in this fixture, so the fault does not change RIP. */
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof base_code, &state, 1, mode, &result) ==
               (device ? SKR_X64_RUN_MEMORY_FAULT : SKR_X64_RUN_INTERRUPT_FAULT));
        assert(result.memory_address == next_page && result.memory_width == 8);
        if (device) {
            assert(result.mmu_status == SKR_X64_MMU_OK && result.memory_status == SKR_MACHINE_NOT_RAM);
        } else {
            assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && state.cr2 == next_page);
            assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE |
                                                   (denied[fault] ? SKR_X64_MMU_PF_PRESENT : 0)));
        }
        assert(!calls && !result.mmio_accesses && !result.instructions);
        assert(state.rip == initial.rip && state.rflags == initial.rflags);
        assert(state.defined_flags == initial.defined_flags);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(get_entry(&fixture, 3, DATA_VA) == first_entry);
        assert(get_entry(&fixture, 3, next_page) == denied[fault]);
    }
    put_entry(&fixture, 3, next_page, second_entry);
    SkrX64SystemState state = initial;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                              sizeof base_code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + sizeof base_code);
    assert(result.memory_address == next_page - 4 && result.memory_width == 8);
    assert((state.rflags & ~undefined) == (fixed | zf_df) && state.defined_flags == defined);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    expected[1][3] = 0x92;
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert(get_entry(&fixture, 3, DATA_VA) == (first_entry | PTE_ACCESSED | PTE_DIRTY));
    assert(get_entry(&fixture, 3, next_page) == (second_entry | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

    const struct { uint8_t bytes[5]; unsigned length; } rejected[] = {
        {{0xf0, 0x48, 0x0f, 0xab, 0xc0}, 5}, /* Register destination. */
        {{0xf0, 0x0f, 0xab, 0x00}, 4},       /* Dword destination. */
        {{0x66, 0x0f, 0xab, 0x00}, 4}        /* Word destination. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.code[0], rejected[sample].bytes, rejected[sample].length);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  rejected[sample].length, &state, 1, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == CODE_VA && !memcmp(fixture.data, expected, sizeof expected));
    }
}

/* Linux __free_pages_core: BTR qword [RAX], imm8. */
static void verify_paged_btr_immediate(SkrX64RunMode mode) {
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const uint64_t undefined = UINT64_C(0x894);
    const uint64_t first_entry = DATA_PA0 | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t second_entry = DATA_PA1 | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t next_page = DATA_VA + PAGE;
    const uint8_t immediates[] = {13, 77, 0, 63, 255};
    for (unsigned split = 0; split < 2; ++split) {
        for (size_t sample = 0; sample < sizeof immediates; ++sample) {
            for (unsigned old_bit = 0; old_bit < 2; ++old_bit) {
                Fixture fixture;
                init_fixture(&fixture);
                const uint64_t target = split ? next_page - 4 : DATA_VA + 32;
                const uint8_t code[] = {0x48, 0x0f, 0xba, 0x30, immediates[sample]};
                memcpy(fixture.code[0], code, sizeof code);
                put_entry(&fixture, 3, DATA_VA, first_entry);
                put_entry(&fixture, 3, next_page, second_entry);
                const unsigned bit = immediates[sample] & 63u;
                const size_t pos = (size_t)(target - DATA_VA) + bit / 8;
                const uint8_t mask = (uint8_t)(1u << (bit % 8));
                fixture.data[pos / PAGE][pos % PAGE] =
                    (uint8_t)((fixture.data[pos / PAGE][pos % PAGE] & ~mask) | (old_bit ? mask : 0));
                uint8_t before[2][PAGE], expected[2][PAGE];
                memcpy(before, fixture.data, sizeof before);
                memcpy(expected, before, sizeof expected);
                expected[pos / PAGE][pos % PAGE] &= (uint8_t)~mask;
                SkrX64Lapic lapic = {0};
                assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
                const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
                const SkrX64SystemState initial = {
                    .registers = {[0] = target, [4] = next_page},
                    .rip = CODE_VA, .rflags = fixed | undefined | UINT64_C(0x40) | !old_bit,
                    .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
                };
                SkrX64RunResult result;
                SkrX64SystemState state;
                /* The RMW path must reject a device before any callback or commit. */
                unsigned calls = 0;
                assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                           SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                           observed_read, observed_write) == SKR_MACHINE_OK);
                const uint64_t mmio_leaf = MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX;
                const uint64_t device_page = split ? next_page : DATA_VA;
                put_entry(&fixture, 3, device_page, mmio_leaf);
                state = initial;
                assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config,
                                          CODE_VA, sizeof code, &state, 1, mode, &result) ==
                       SKR_X64_RUN_MEMORY_FAULT);
                assert(result.memory_status == SKR_MACHINE_NOT_RAM);
                assert(result.mmu_status == SKR_X64_MMU_OK);
                assert(result.memory_address == (split ? next_page : target));
                assert(result.memory_width == 8 && !result.instructions &&
                       !result.mmio_accesses && !calls);
                assert(state.rip == initial.rip && state.rflags == initial.rflags);
                assert(state.defined_flags == initial.defined_flags);
                assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
                assert(!memcmp(fixture.data, before, sizeof before));
                assert(get_entry(&fixture, 3, DATA_VA) == (split ? first_entry : mmio_leaf));
                assert(get_entry(&fixture, 3, next_page) == (split ? mmio_leaf : second_entry));
                put_entry(&fixture, 3, device_page, split ? second_entry : first_entry);
                if (split) {
                    const uint64_t denied[] = {0, second_entry & ~PTE_WRITE};
                    for (unsigned f = 0; f < 2; ++f) {
                        put_entry(&fixture, 3, next_page, denied[f]);
                        state = initial;
                        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config,
                                                  CODE_VA, sizeof code, &state, 1, mode, &result) ==
                               SKR_X64_RUN_INTERRUPT_FAULT);
                        assert(!result.instructions && state.rip == initial.rip);
                        assert(result.memory_address == next_page && result.memory_width == 8);
                        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && state.cr2 == next_page);
                        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE |
                               (f ? SKR_X64_MMU_PF_PRESENT : 0)));
                        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
                        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
                        assert(!memcmp(fixture.data, before, sizeof before));
                        assert(get_entry(&fixture, 3, DATA_VA) == first_entry);
                        assert(get_entry(&fixture, 3, next_page) == denied[f]);
                    }
                    put_entry(&fixture, 3, next_page, second_entry);
                }
                state = initial;
                assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config,
                                          CODE_VA, sizeof code, &state, 1, mode, &result) ==
                       SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
                assert(result.memory_address == target && result.memory_width == 8);
                assert(state.rflags == (fixed | UINT64_C(0x40) | old_bit));
                assert(state.defined_flags == (CMP_CF | CMP_ZF | CMP_DF));
                assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
                assert(!memcmp(fixture.data, expected, sizeof expected));
                assert(get_entry(&fixture, 3, DATA_VA) == (first_entry | PTE_ACCESSED | PTE_DIRTY));
                assert(get_entry(&fixture, 3, next_page) ==
                       (second_entry | (split ? PTE_ACCESSED | PTE_DIRTY : 0)));
                if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
            }
        }
    }
}

/* Locked qword BTS reuses staged RAM-only RMW in the single-vCPU runner. */
/* Only the immediate byte crosses into the unavailable instruction page. */
static void verify_locked_bts_split_fetch(SkrX64RunMode mode) {
    const uint8_t code[] = {0xf0, 0x48, 0x0f, 0xba, 0x28, 0x0d};
    const size_t head = sizeof code - 1;
    const uint64_t entry = CODE_VA + PAGE - head;
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code[0] + PAGE - head, code, head);
    fixture.code[1][0] = code[head];
    memset(fixture.data[0], 0, 8);
    const uint64_t next_code = get_entry(&fixture, 3, CODE_VA + PAGE);
    const uint64_t data_leaf = get_entry(&fixture, 3, DATA_VA);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    const SkrX64SystemState initial = {
        .registers = {[0] = DATA_VA, [4] = DATA_VA + PAGE}, .rip = entry,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x441),
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    const uint64_t unavailable[] = {0, next_code | PTE_NX};
    SkrX64RunResult result;
    SkrX64SystemState state;
    for (size_t f = 0; f < sizeof unavailable / sizeof unavailable[0]; ++f) {
        put_entry(&fixture, 3, CODE_VA + PAGE, unavailable[f]);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config,
               CODE_VA, PAGE + 1, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == entry && state.cr2 == CODE_VA + PAGE);
        assert(result.mmu.linear_address == CODE_VA + PAGE);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_INSTRUCTION |
               (f ? SKR_X64_MMU_PF_PRESENT : 0u)));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(!memcmp(fixture.data[0], (const uint8_t[8]){0}, 8));
        assert(get_entry(&fixture, 3, DATA_VA) == data_leaf);
    }
    put_entry(&fixture, 3, CODE_VA + PAGE, next_code);
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config,
           CODE_VA, PAGE + 1, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == entry + sizeof code);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(!memcmp(fixture.data[0], (const uint8_t[8]){0, 0x20}, 8));
    assert(!(state.rflags & 1) && (state.defined_flags & CMP_CF));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
}

static void verify_paged_locked_bts_immediate(SkrX64RunMode mode) {
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const uint64_t undefined = UINT64_C(0x894);
    const uint64_t first_entry = DATA_PA0 | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t second_entry = DATA_PA1 | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t next_page = DATA_VA + PAGE;
    const uint8_t immediates[] = {13, 77, 0, 63, 255};
    for (unsigned split = 0; split < 2; ++split) {
        for (size_t sample = 0; sample < sizeof immediates; ++sample) {
            for (unsigned old_bit = 0; old_bit < 2; ++old_bit) {
                Fixture fixture;
                init_fixture(&fixture);
                const uint64_t target = split ? next_page - 4 : DATA_VA + 32;
                const uint8_t code[] = {0xf0, 0x48, 0x0f, 0xba, 0x28, immediates[sample]};
                memcpy(fixture.code[0], code, sizeof code);
                put_entry(&fixture, 3, DATA_VA, first_entry);
                put_entry(&fixture, 3, next_page, second_entry);
                const unsigned bit = immediates[sample] & 63u;
                const size_t pos = (size_t)(target - DATA_VA) + bit / 8;
                const uint8_t mask = (uint8_t)(1u << (bit % 8));
                fixture.data[pos / PAGE][pos % PAGE] =
                    (uint8_t)((fixture.data[pos / PAGE][pos % PAGE] & ~mask) | (old_bit ? mask : 0));
                uint8_t before[2][PAGE], expected[2][PAGE];
                memcpy(before, fixture.data, sizeof before);
                memcpy(expected, before, sizeof expected);
                expected[pos / PAGE][pos % PAGE] |= mask;
                SkrX64Lapic lapic = {0};
                assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
                const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
                const SkrX64SystemState initial = {
                    .registers = {[0] = target, [4] = next_page},
                    .rip = CODE_VA, .rflags = fixed | undefined | UINT64_C(0x40) | !old_bit,
                    .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
                };
                SkrX64RunResult result;
                SkrX64SystemState state;
                /* The RMW path must reject a device before any callback or commit. */
                unsigned calls = 0;
                assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                           SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                           observed_read, observed_write) == SKR_MACHINE_OK);
                const uint64_t mmio_leaf = MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX;
                const uint64_t device_page = split ? next_page : DATA_VA;
                put_entry(&fixture, 3, device_page, mmio_leaf);
                state = initial;
                assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config,
                                          CODE_VA, sizeof code, &state, 1, mode, &result) ==
                       SKR_X64_RUN_MEMORY_FAULT);
                assert(result.memory_status == SKR_MACHINE_NOT_RAM);
                assert(result.mmu_status == SKR_X64_MMU_OK);
                assert(result.memory_address == (split ? next_page : target));
                assert(result.memory_width == 8 && !result.instructions &&
                       !result.mmio_accesses && !calls);
                assert(state.rip == initial.rip && state.rflags == initial.rflags);
                assert(state.defined_flags == initial.defined_flags);
                assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
                assert(!memcmp(fixture.data, before, sizeof before));
                assert(get_entry(&fixture, 3, DATA_VA) == (split ? first_entry : mmio_leaf));
                assert(get_entry(&fixture, 3, next_page) == (split ? mmio_leaf : second_entry));
                put_entry(&fixture, 3, device_page, split ? second_entry : first_entry);
                if (split) {
                    const uint64_t denied[] = {0, second_entry & ~PTE_WRITE};
                    for (unsigned f = 0; f < 2; ++f) {
                        put_entry(&fixture, 3, next_page, denied[f]);
                        state = initial;
                        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config,
                                                  CODE_VA, sizeof code, &state, 1, mode, &result) ==
                               SKR_X64_RUN_INTERRUPT_FAULT);
                        assert(!result.instructions && state.rip == initial.rip);
                        assert(result.memory_address == next_page && result.memory_width == 8);
                        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && state.cr2 == next_page);
                        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE |
                               (f ? SKR_X64_MMU_PF_PRESENT : 0)));
                        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
                        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
                        assert(!memcmp(fixture.data, before, sizeof before));
                        assert(get_entry(&fixture, 3, DATA_VA) == first_entry);
                        assert(get_entry(&fixture, 3, next_page) == denied[f]);
                    }
                    put_entry(&fixture, 3, next_page, second_entry);
                }
                state = initial;
                assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config,
                                          CODE_VA, sizeof code, &state, 1, mode, &result) ==
                       SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
                assert(result.memory_address == target && result.memory_width == 8);
                assert(state.rflags == (fixed | UINT64_C(0x40) | old_bit));
                assert(state.defined_flags == (CMP_CF | CMP_ZF | CMP_DF));
                assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
                assert(!memcmp(fixture.data, expected, sizeof expected));
                assert(get_entry(&fixture, 3, DATA_VA) == (first_entry | PTE_ACCESSED | PTE_DIRTY));
                assert(get_entry(&fixture, 3, next_page) ==
                       (second_entry | (split ? PTE_ACCESSED | PTE_DIRTY : 0)));
                if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
            }
        }
    }
}

static void verify_locked_bts_rip_relative(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    const uint64_t rip = UINT64_C(0xffffffff83ae1b6a);
    const uint64_t target = rip + 10 - UINT64_C(0x978d4);
    const uint8_t code[] = {0xf0,0x48,0x0f,0xba,0x2d,0x2c,0x87,0xf6,0xff,0x00};
    for (unsigned level = 0; level < 3; ++level)
        put_entry(&fixture, level, rip, (TABLE_PA + (level + 1) * PAGE) | PTE_PRESENT | PTE_WRITE);
    for (unsigned level = 0; level < 3; ++level)
        put_entry(&fixture, level, target, (TABLE_PA + (level + 1) * PAGE) | PTE_PRESENT | PTE_WRITE);
    put_entry(&fixture, 3, rip, CODE_PA0 | PTE_PRESENT);
    put_entry(&fixture, 3, target, DATA_PA0 | PTE_PRESENT | PTE_WRITE | PTE_NX);
    memcpy(fixture.code[0] + (rip & (PAGE - 1)), code, sizeof code);
    memset(fixture.data[0] + (target & (PAGE - 1)), 0, 8);
    SkrX64SystemState state = {.rip = rip, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS, .registers = {[4] = DATA_VA + PAGE}};
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, rip,
         sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof code);
    assert(result.memory_address == target && result.memory_width == 8);
    assert(fixture.data[0][target & (PAGE - 1)] == 1 && !(state.rflags & CMP_CF));
    const uint8_t rejected[][6] = {
        {0xf0,0x48,0x0f,0xba,0xe8,0}, /* register BTS */
        {0xf0,0x48,0x0f,0xba,0x20,0}, /* LOCK BT */
        {0xf0,0x48,0x0f,0xba,0x30,0}, /* immediate LOCK BTR remains unsupported */
        {0xf0,0x48,0x0f,0xba,0x38,0}  /* LOCK BTC */
    };
    for (unsigned i = 0; i < sizeof rejected / sizeof rejected[0]; ++i) {
        memcpy(fixture.code[0] + (rip & (PAGE - 1)), rejected[i], 6);
        state.rip = rip;
        const SkrX64SystemState before = state;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, rip,
               6, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == before.rip && state.rflags == before.rflags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    }
}

static void verify_paged_locked_btr_register(SkrX64RunMode mode) {
    const uint64_t rip = UINT64_C(0xffffffff812737aa);
    const uint64_t target = UINT64_C(0xffffffff8377c7e0);
    const uint64_t data_page = target & ~(uint64_t)(PAGE - 1);
    const uint64_t next_page = data_page + PAGE;
    const size_t offset = target & (PAGE - 1);
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                           UINT64_C(0x400);
    const uint64_t undefined = UINT64_C(0x894); /* PF/AF/SF/OF */
    const uint64_t first_entry = DATA_PA0 | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t second_entry = DATA_PA1 | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint8_t exact[] = {0xf0, 0x49, 0x0f, 0xb3, 0x5d, 0x30}; /* LOCK BTR [R13+0x30],RBX */
    const struct { uint64_t index; unsigned base_distance, bit; } positions[] = {
        {0x191, 0x60, 17}, /* real Linux index and R13=0xffffffff8377c780 */
        {130, 0x40, 2},
        {UINT64_MAX, 0x28, 63},
        {UINT64_MAX - 63, 0x28, 0},
        {UINT64_MAX - 64, 0x20, 63}
    };
    Fixture fixture;
    init_fixture(&fixture);
    for (unsigned level = 0; level < 3; ++level)
        put_entry(&fixture, level, rip, (TABLE_PA + (level + 1) * PAGE) | PTE_PRESENT | PTE_WRITE);
    put_entry(&fixture, 2, data_page, (TABLE_PA + 3 * PAGE) | PTE_PRESENT | PTE_WRITE);
    put_entry(&fixture, 3, rip, CODE_PA0 | PTE_PRESENT);
    uint8_t *code = fixture.code[0] + (rip & (PAGE - 1));
    memcpy(code, exact, sizeof exact);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};

    uint8_t expected[2][PAGE];
    SkrX64RunResult result;
    for (size_t sample = 0; sample < sizeof positions / sizeof positions[0]; ++sample) {
        const uint64_t mask = UINT64_C(1) << positions[sample].bit;
        const uint64_t cleared = UINT64_C(0xa51ed54876139a2f) & ~mask;
        const uint64_t preserved_zf = (sample & 1u) ? CMP_ZF : 0;
        for (unsigned old_bit = 0; old_bit <= 1; ++old_bit) {
            put_entry(&fixture, 3, data_page, first_entry);
            assert(skr_machine_write_le(&fixture.machine, DATA_PA0 + offset, 8,
                                       cleared | (old_bit ? mask : 0)) == SKR_MACHINE_OK);
            memcpy(expected, fixture.data, sizeof expected);
            expected[0][offset + positions[sample].bit / 8] &=
                (uint8_t)~(1u << (positions[sample].bit % 8));
            const SkrX64SystemState initial = {
                .registers = {[3] = positions[sample].index, [4] = next_page,
                              [13] = target - positions[sample].base_distance},
                .rip = rip, .rflags = fixed | undefined | UINT64_C(0x40) | !old_bit,
                .defined_flags = (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_ZF) | preserved_zf
            };
            SkrX64SystemState state = initial;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, rip,
                                      sizeof exact, &state, 1, mode, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == rip + sizeof exact);
            assert(result.memory_address == target && result.memory_width == 8);
            assert(state.rflags == (fixed | (preserved_zf ? UINT64_C(0x40) : 0) | old_bit));
            assert(state.defined_flags == (CMP_CF | CMP_DF | preserved_zf));
            assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
            assert(!memcmp(fixture.data, expected, sizeof expected));
            assert(leaf_ad(&fixture, data_page) == (PTE_ACCESSED | PTE_DIRTY));
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
        }
    }

    put_entry(&fixture, 3, data_page, first_entry);
    fixture.data[1][3] = 0x12; /* Bit 63 is already clear in the split qword. */
    memcpy(expected, fixture.data, sizeof expected);
    const uint64_t split = next_page - 4;
    const SkrX64SystemState initial = {
        .registers = {[3] = UINT64_MAX, [4] = next_page, [13] = split - 0x28},
        .rip = rip, .rflags = fixed | undefined | UINT64_C(0x41),
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                &calls, observed_read, observed_write) == SKR_MACHINE_OK);
    const uint64_t mmio_leaf = MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t denied[] = {0, second_entry & ~PTE_WRITE, mmio_leaf};
    SkrX64SystemState state = initial;
    for (size_t sample = 0; sample < sizeof denied / sizeof denied[0]; ++sample) {
        put_entry(&fixture, 3, next_page, denied[sample]);
        const int device = denied[sample] == mmio_leaf;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, rip,
                                  sizeof exact, &state, 1, mode, &result) ==
               (device ? SKR_X64_RUN_MEMORY_FAULT : SKR_X64_RUN_INTERRUPT_FAULT));
        assert(!result.instructions && !result.mmio_accesses && !calls && !result.exception_entries);
        assert(result.memory_address == next_page && result.memory_width == 8);
        if (device) {
            assert(result.mmu_status == SKR_X64_MMU_OK && result.memory_status == SKR_MACHINE_NOT_RAM);
        } else {
            assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && state.cr2 == next_page);
            assert(result.mmu.page_fault_error ==
                   (SKR_X64_MMU_PF_WRITE | (denied[sample] ? SKR_X64_MMU_PF_PRESENT : 0)));
        }
        assert(state.rip == initial.rip && state.rflags == initial.rflags);
        assert(state.defined_flags == initial.defined_flags);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(get_entry(&fixture, 3, data_page) == first_entry);
        assert(get_entry(&fixture, 3, next_page) == denied[sample]);
    }
    put_entry(&fixture, 3, next_page, second_entry);
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, rip,
                              sizeof exact, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof exact);
    assert(result.memory_address == split && result.memory_width == 8);
    assert(state.rflags == (fixed | UINT64_C(0x40)) && state.defined_flags == (CMP_CF | CMP_ZF | CMP_DF));
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert(get_entry(&fixture, 3, data_page) == (first_entry | PTE_ACCESSED | PTE_DIRTY));
    assert(get_entry(&fixture, 3, next_page) == (second_entry | PTE_ACCESSED | PTE_DIRTY));

    static const struct { uint8_t bytes[6]; unsigned length; } rejected[] = {
        {{0xf0, 0x49, 0x0f, 0xb3, 0xdd}, 5},       /* Register BTR. */
        {{0xf0, 0x0f, 0xb3, 0x5d, 0x30}, 5},       /* Dword BTR. */
        {{0x49, 0x0f, 0xb3, 0x5d, 0x30}, 5},       /* Unlocked BTR. */
        {{0xf0, 0x49, 0x0f, 0xa3, 0x5d, 0x30}, 6}  /* LOCK BT. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        const unsigned length = rejected[sample].length;
        memcpy(code, rejected[sample].bytes, length);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, rip,
                                  length, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == rip && state.rflags == initial.rflags);
        assert(state.defined_flags == initial.defined_flags);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(!memcmp(fixture.data, expected, sizeof expected));
    }
}

static void verify_paged_memory_source_imul(SkrX64RunMode mode) {
    const uint64_t sign64 = UINT64_C(0x8000000000000000);
    const uint64_t linux_rip = UINT64_C(0xffffffff82399771);
    const uint64_t linux_target = UINT64_C(0xffffffff834099c0);
    const uint8_t linux_code[] = {0x48, 0x69, 0x05, 0x44, 0x02, 0x07, 0x01, 0x00, 0x09, 0x3d, 0x00};
    {
        Fixture fixture;
        init_fixture(&fixture);
        for (unsigned level = 0; level < 3; ++level) {
            const uint64_t entry = (TABLE_PA + (level + 1) * PAGE) | PTE_PRESENT | PTE_WRITE;
            put_entry(&fixture, level, linux_rip, entry);
            put_entry(&fixture, level, linux_target, entry);
        }
        put_entry(&fixture, 3, linux_rip, CODE_PA0 | PTE_PRESENT);
        put_entry(&fixture, 3, linux_target, DATA_PA0 | PTE_PRESENT | PTE_NX);
        memcpy(fixture.code[0] + (linux_rip & (PAGE - 1)), linux_code, sizeof linux_code);
        assert(skr_machine_write_le(&fixture.machine, DATA_PA0 + (linux_target & (PAGE - 1)),
                                    8, UINT64_C(0x00000000fffedb08)) == SKR_MACHINE_OK);
        uint8_t expected[PAGE];
        memcpy(expected, fixture.data[0], sizeof expected);

        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | (UINT64_C(1) << 10);
        SkrX64SystemState state = {
            .registers = {[0] = 1, [4] = DATA_VA + PAGE},
            .rip = linux_rip, .rflags = fixed | UINT64_C(0x8d5),
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, linux_rip,
                                  sizeof linux_code, &state, 1, mode, &result) ==
               SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == linux_rip + sizeof linux_code);
        assert(result.memory_address == linux_target && result.memory_width == 8);
        assert(state.registers[0] == UINT64_C(0x003d08ba269b4800) && state.registers[4] == DATA_VA + PAGE);
        assert((state.rflags & ~UINT64_C(0xd4)) == fixed);
        assert(state.defined_flags == (CMP_CF | CMP_OF | CMP_DF));
        assert(!memcmp(fixture.data[0], expected, sizeof expected));
        assert(leaf_ad(&fixture, linux_target) == PTE_ACCESSED);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

        const uint8_t gs_code[] = {0x65, 0x48, 0x6b, 0x05, 0x77, 0, 0, 0, 0xfd};
        memcpy(fixture.code[0], gs_code, sizeof gs_code);
        assert(skr_machine_write_le(&fixture.machine, DATA_PA0 + 0x80, 8, 7) == SKR_MACHINE_OK);
        state.rip = CODE_VA;
        state.segment_bases.gs = DATA_VA - CODE_VA;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof gs_code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof gs_code);
        assert(result.memory_address == DATA_VA + 0x80 && result.memory_width == 8);
        assert(state.registers[0] == UINT64_MAX - 20);
        assert((state.rflags & ~UINT64_C(0xd4)) == fixed);
        assert(state.defined_flags == (CMP_CF | CMP_OF | CMP_DF));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

        const uint8_t locked[] = {0xf0, 0x48, 0x69, 0x03, 1, 0, 0, 0};
        memcpy(fixture.code[0], locked, sizeof locked);
        state.rip = CODE_VA;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof locked, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == CODE_VA);
    }

    const struct {
        uint8_t code[7];
        unsigned length, width, destination, base, overflow;
        uint64_t old_destination, operand, product;
    } cases[] = {
        {{0x45, 0x6b, 0x0b, 0xfd}, 4, 4, 9, 11, 0, UINT64_MAX, 7, UINT32_C(0xffffffeb)},
        {{0x4d, 0x6b, 0x55, 0, 0xff}, 5, 8, 10, 13, 1, 3, sign64, sign64},
        {{0x41, 0x69, 0x03, 0xff, 0xff, 0xff, 0xff}, 7, 4, 0, 11, 0,
         UINT64_MAX, INT32_MAX, UINT32_C(0x80000001)},
        {{0x49, 0x69, 0x03, 0xff, 0xff, 0xff, 0xff}, 7, 8, 0, 11, 0,
         UINT64_MAX, 3, UINT64_MAX - 2},
        {{0x45, 0x0f, 0xaf, 0x03}, 4, 4, 8, 11, 1,
         UINT64_C(0x1122334480000000), UINT32_MAX, UINT32_C(0x80000000)},
        {{0x4d, 0x0f, 0xaf, 0x03}, 4, 8, 8, 11, 0,
         UINT64_C(0xfffffffe), UINT64_C(0xffffffff80000000), UINT64_C(0x8000000100000000)},
        {{0x45, 0x0f, 0xaf, 0x00}, 4, 4, 8, 8, 0, 0, UINT32_MAX, UINT32_C(0xafffd002)} /* R8 holds the address. */
    };
    const size_t op = sizeof cmp_test_prepare_flags;
    const uint64_t old_flags = CMP_CF | CMP_PF | CMP_AF | CMP_OF | CMP_DF;
    const uint64_t defined = CMP_CF | CMP_OF | CMP_DF;
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], cmp_test_prepare_flags, op);
        memcpy(fixture.code[0] + op, cases[sample].code, cases[sample].length);
        fixture.code[0][op + cases[sample].length] = 0xc3;
        const unsigned width = cases[sample].width;
        const size_t first = PAGE - width / 2;
        const uint64_t next_page = DATA_VA + PAGE;
        uint64_t registers[16] = {[1] = UINT32_C(0x8fffffff), [2] = UINT32_C(0x80000001)};
        registers[cases[sample].destination] = cases[sample].old_destination;
        registers[cases[sample].base] = DATA_VA + first;
        uint64_t after_registers[16];
        memcpy(after_registers, registers, sizeof after_registers);
        after_registers[1] = UINT32_C(0x10000000);
        for (unsigned byte = 0; byte < width; ++byte) {
            size_t index = first + byte;
            fixture.data[index / PAGE][index % PAGE] = (uint8_t)(cases[sample].operand >> (8u * byte));
        }
        uint8_t expected[2][PAGE];
        memcpy(expected, fixture.data, sizeof expected);
        const uint64_t first_entry = get_entry(&fixture, 3, DATA_VA) & ~PTE_WRITE;
        const uint64_t second_entry = get_entry(&fixture, 3, next_page) & ~PTE_WRITE;
        put_entry(&fixture, 3, DATA_VA, first_entry);
        put_entry(&fixture, 3, next_page, 0);
        SkrX64RunResult result;
        assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_PAGE_FAULT);
        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.page_fault_error == SKR_X64_MMU_PF_USER);
        assert(result.memory_address == next_page && result.memory_width == width);
        assert(result.instructions == 2 && result.guest_pc == CODE_VA + op);
        assert(!memcmp(result.machine.registers, after_registers, sizeof after_registers));
        assert(result.machine.flags == old_flags && result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(get_entry(&fixture, 3, DATA_VA) == first_entry && get_entry(&fixture, 3, next_page) == 0);

        unsigned calls = 0;
        if (sample == 0) {
            assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE, SKR_MACHINE_READ,
                                        &calls, observed_read, NULL) == SKR_MACHINE_OK);
            const uint64_t mmio = MMIO_PA | PTE_PRESENT | PTE_USER | PTE_NX;
            put_entry(&fixture, 3, next_page, mmio);
            uint64_t device_registers[16];
            memcpy(device_registers, registers, sizeof device_registers);
            device_registers[cases[sample].base] = next_page;
            assert(run(&fixture, CODE_VA, device_registers, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
            assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_address == next_page);
            assert(result.memory_width == width && !calls && !result.mmio_accesses);
            assert(result.instructions == 2 && result.guest_pc == CODE_VA + op);
            assert(result.machine.flags == old_flags && result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
            assert(result.machine.registers[cases[sample].destination] == cases[sample].old_destination);
            assert(get_entry(&fixture, 3, next_page) == mmio);
        }

        put_entry(&fixture, 3, next_page, second_entry);
        assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
        assert(!calls && !result.mmio_accesses);
        assert(result.instructions == 4 && result.guest_pc == CODE_VA + op + cases[sample].length + 1);
        after_registers[cases[sample].destination] = cases[sample].product;
        assert(!memcmp(result.machine.registers, after_registers, sizeof after_registers));
        assert((result.machine.flags & defined) == (CMP_DF | (cases[sample].overflow ? CMP_CF | CMP_OF : 0)));
        assert(result.machine.defined_flags == defined);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(get_entry(&fixture, 3, DATA_VA) == (first_entry | PTE_ACCESSED));
        assert(get_entry(&fixture, 3, next_page) == (second_entry | PTE_ACCESSED));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks >= 3);
    }

    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    for (size_t length = 1; length < sizeof linux_code; ++length) {
        assert(skr_x64_lift_block(linux_code, length, linux_rip, &program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    usir_program_free(&program);
}

static void verify_paged_memory_sub_transaction(SkrX64RunMode mode) {
    const uint64_t narrow_rax = UINT64_C(0x8877665500000304);
    const struct {
        uint8_t code[4];
        unsigned length, width, flags, stack_sib;
        uint64_t rax, operand, difference;
    } cases[] = {
        {{0x28, 0x23}, 2, 1, CMP_CF | CMP_PF | CMP_AF | CMP_SF, 0,
         narrow_rax, 2, 0xff}, /* sub byte [rbx],ah */
        {{0x40, 0x28, 0x23}, 3, 1, CMP_CF | CMP_AF | CMP_SF, 0,
         narrow_rax, 2, 0xfe}, /* sub byte [rbx],spl */
        {{0x66, 0x29, 0x03}, 3, 2, CMP_PF | CMP_AF | CMP_OF, 0,
         UINT64_C(0x8877665500000001), 0x8000, 0x7fff}, /* sub word [rbx],ax */
        {{0x29, 0x5c, 0x24, 0x08}, 4, 4, CMP_CF | CMP_PF | CMP_AF | CMP_SF, 1,
         narrow_rax, 0, UINT32_MAX}, /* sub dword [rsp+8],ebx */
        {{0x48, 0x29, 0x03}, 3, 8, CMP_CF | CMP_PF | CMP_AF | CMP_SF, 0,
         UINT64_C(0x100000001), UINT64_C(0x100000000), UINT64_MAX} /* sub qword [rbx],rax */
    };
    const uint64_t before_flags = CMP_CF | CMP_PF | CMP_AF | CMP_ZF | CMP_DF;
    const size_t op = sizeof cmp_test_prepare_flags;
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], cmp_test_prepare_flags, op);
        memcpy(fixture.code[0] + op, cases[sample].code, cases[sample].length);
        fixture.code[0][op + cases[sample].length] = 0xc3;
        unsigned width = cases[sample].width;
        size_t first = PAGE - (width == 1 ? 1 : width / 2);
        uint64_t address = DATA_VA + first;
        uint64_t registers[16] = {
            [0] = cases[sample].rax, [1] = UINT32_MAX, [2] = 1,
            [3] = cases[sample].stack_sib ? UINT64_C(0x8877665500000001) : address,
            [4] = cases[sample].stack_sib ? address - 8 : UINT64_C(0x1122334455667704)
        };
        uint64_t after_registers[16];
        memcpy(after_registers, registers, sizeof after_registers);
        after_registers[1] = 0;
        for (unsigned byte = 0; byte < width; ++byte) {
            size_t index = first + byte;
            fixture.data[index / PAGE][index % PAGE] =
                (uint8_t)(cases[sample].operand >> (byte * 8));
        }
        uint8_t expected[2][PAGE];
        memcpy(expected, fixture.data, sizeof expected);

        const uint64_t first_entry = get_entry(&fixture, 3, DATA_VA);
        const uint64_t second_entry = get_entry(&fixture, 3, DATA_VA + PAGE);
        const uint64_t fault_address = width == 1 ? address : DATA_VA + PAGE;
        const uint64_t fault_leaf = width == 1 ? DATA_VA : DATA_VA + PAGE;
        const uint64_t saved_entry = width == 1 ? first_entry : second_entry;
        SkrX64RunResult result;
        for (unsigned present = 0; present <= 1; ++present) {
            uint64_t entry = present ? saved_entry & ~PTE_WRITE : 0;
            put_entry(&fixture, 3, fault_leaf, entry);
            assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_PAGE_FAULT);
            assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
            assert(result.mmu.linear_address == fault_address);
            assert(result.memory_address == fault_address && result.memory_width == width);
            assert(result.mmu.page_fault_error ==
                   (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_USER |
                    (present ? SKR_X64_MMU_PF_PRESENT : 0u)));
            assert(result.guest_pc == CODE_VA + op && result.instructions == 2);
            assert(!memcmp(result.machine.registers, after_registers, sizeof after_registers));
            assert(result.machine.flags == before_flags);
            assert(result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
            assert(!memcmp(expected, fixture.data, sizeof expected));
            assert(get_entry(&fixture, 3, DATA_VA) == (width == 1 ? entry : first_entry));
            assert(get_entry(&fixture, 3, DATA_VA + PAGE) == (width == 1 ? second_entry : entry));
        }

        put_entry(&fixture, 3, fault_leaf, saved_entry);
        assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
        assert(result.instructions == 4 && result.guest_pc == CODE_VA + op + cases[sample].length + 1);
        assert(!memcmp(result.machine.registers, after_registers, sizeof after_registers));
        assert(result.machine.flags == (cases[sample].flags | CMP_DF));
        assert(result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(get_entry(&fixture, 3, DATA_VA) == (first_entry | PTE_ACCESSED | PTE_DIRTY));
        assert(get_entry(&fixture, 3, DATA_VA + PAGE) ==
               (width == 1 ? second_entry : second_entry | PTE_ACCESSED | PTE_DIRTY));
        for (unsigned byte = 0; byte < width; ++byte) {
            size_t index = first + byte;
            expected[index / PAGE][index % PAGE] =
                (uint8_t)(cases[sample].difference >> (byte * 8));
        }
        assert(!memcmp(expected, fixture.data, sizeof expected));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks >= 3);
    }
}

static const uint8_t byte_memory_sub[] = {0x41, 0x80, 0x6d, 0x00, 0x01}; /* sub byte [r13],1 */

static void verify_paged_memory_sub_immediate_byte(SkrX64RunMode mode) {
    const uint64_t address = DATA_VA + PAGE - 1;
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                           (UINT64_C(1) << 10);
    static const uint8_t flag_consumers[] = {
        0x0f, 0x92, 0xc0,       /* setb al */
        0x40, 0x0f, 0x90, 0xc6, /* seto sil */
        0x41, 0x0f, 0x94, 0xc0  /* sete r8b */
    };
    const struct { uint8_t prior, immediate, stored; uint64_t flags; } cases[] = {
        {0x00, 0x01, 0xff, 0x095}, /* CF, PF, AF, SF */
        {0x80, 0x01, 0x7f, 0x810}, /* OF, AF */
        {0x01, 0x01, 0x00, 0x044}, /* ZF, PF */
        {0x02, 0x01, 0x01, 0x000},
        {0x7f, 0x80, 0xff, 0x885}  /* CF, OF, PF, SF */
    };
    Fixture fixture;
    init_fixture(&fixture);
    put_entry(&fixture, 3, DATA_VA + PAGE, 0);
    const uint64_t leaf = get_entry(&fixture, 3, DATA_VA);
    memcpy(fixture.code[0], byte_memory_sub, sizeof byte_memory_sub);
    memcpy(fixture.code[0] + sizeof byte_memory_sub, flag_consumers, sizeof flag_consumers);
    const size_t code_size = sizeof byte_memory_sub + sizeof flag_consumers;
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};

    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        put_entry(&fixture, 3, DATA_VA, leaf);
        fixture.code[0][sizeof byte_memory_sub - 1] = cases[sample].immediate;
        fixture.data[0][PAGE - 1] = cases[sample].prior;
        SkrX64SystemState state = {
            .registers = {[0] = UINT64_C(0x0123456789abcdef), [4] = DATA_VA + PAGE,
                          [6] = UINT64_C(0xfedcba9876543210), [8] = UINT64_C(0x123456789abcdef0),
                          [13] = address},
            .rip = CODE_VA, .rflags = fixed | UINT64_C(0x8d5),
            .defined_flags = (sample & 1u) ? SKR_X64_SYSTEM_DEFINED_FLAGS : CMP_DF
        };
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  code_size, &state, 1, mode, &result) ==
               SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof byte_memory_sub);
        assert(result.memory_address == address && result.memory_width == 1 && !result.mmio_accesses);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert(state.rflags == (fixed | cases[sample].flags));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(fixture.data[0][PAGE - 1] == cases[sample].stored);
        assert(fixture.data[0][PAGE - 2] == 0x5a && fixture.data[1][0] == 0xa5);
        assert(get_entry(&fixture, 3, DATA_VA) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        assert(!get_entry(&fixture, 3, DATA_VA + PAGE));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  code_size, &state, 3, mode, &result) ==
               SKR_X64_RUN_BUDGET_EXHAUSTED);
        expected[0] = (expected[0] & ~UINT64_C(0xff)) | (cases[sample].flags & 1);
        expected[6] = (expected[6] & ~UINT64_C(0xff)) | ((cases[sample].flags >> 11) & 1);
        expected[8] = (expected[8] & ~UINT64_C(0xff)) | ((cases[sample].flags >> 6) & 1);
        assert(result.instructions == 3 && state.rip == CODE_VA + code_size);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert(state.rflags == (fixed | cases[sample].flags));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    }
}

static void verify_paged_memory_sub_immediate_byte_faults(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code[0], byte_memory_sub, sizeof byte_memory_sub);
    const uint64_t address = DATA_VA + 16;
    const uint64_t leaf = get_entry(&fixture, 3, DATA_VA);
    fixture.data[0][16] = 0;
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    /* No #PF gate is installed so the original faulting state can be checked. */
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    const SkrX64SystemState before = {
        .registers = {[4] = DATA_VA + PAGE, [13] = address},
        .rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x451),
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    SkrX64SystemState state = before;
    SkrX64RunResult result;
    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? leaf & ~PTE_WRITE : 0;
        put_entry(&fixture, 3, DATA_VA, denied);
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof byte_memory_sub, &state, 1, mode, &result) ==
               SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && !result.exception_entries && state.rip == before.rip);
        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && state.cr2 == address);
        assert(result.memory_address == address && result.memory_width == 1);
        assert(result.mmu.page_fault_error ==
               (SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0u)));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(fixture.data[0][16] == 0 && get_entry(&fixture, 3, DATA_VA) == denied);
    }
    put_entry(&fixture, 3, DATA_VA, leaf);
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                              sizeof byte_memory_sub, &state, 1, mode, &result) ==
           SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + sizeof byte_memory_sub);
    assert(fixture.data[0][16] == 0xff && get_entry(&fixture, 3, DATA_VA) ==
           (leaf | PTE_ACCESSED | PTE_DIRTY));

    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                &calls, observed_read, observed_write) == SKR_MACHINE_OK);
    const uint64_t mmio_leaf = MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX;
    put_entry(&fixture, 3, DATA_VA, mmio_leaf);
    state = before;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                              sizeof byte_memory_sub, &state, 1, mode, &result) ==
           SKR_X64_RUN_MEMORY_FAULT);
    assert(!result.instructions && !calls && !result.mmio_accesses);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == 1);
    assert(result.memory_address == address && state.rip == before.rip);
    assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(get_entry(&fixture, 3, DATA_VA) == mmio_leaf);
}

static void verify_system_word_xor(SkrX64RunMode mode) {
    const uint64_t upper_a = UINT64_C(0x1122334455660000);
    const uint64_t upper_b = UINT64_C(0xfedcba9876540000);
    const uint64_t parity = UINT64_C(1) << 2;
    const uint64_t auxiliary = UINT64_C(1) << 4;
    const uint64_t zero = UINT64_C(1) << 6;
    const uint64_t sign = UINT64_C(1) << 7;
    const uint64_t direction = UINT64_C(1) << 10;
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | direction;
    const uint64_t initial_flags = fixed | UINT64_C(0x8d5); /* CF/PF/AF/ZF/SF/OF */
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    const struct {
        uint8_t code[4];
        unsigned length, destination, source;
        uint64_t left, right, value, flags;
    } cases[] = {
        {{0x66, 0x31, 0xff}, 3, 7, 7,
         upper_a | 0xabcd, upper_a | 0xabcd, upper_a, parity | zero}, /* Linux XOR DI,DI */
        {{0x66, 0x45, 0x31, 0xea}, 4, 10, 13,
         upper_a | 0x8200, upper_b | 3, upper_a | 0x8203, sign | parity},
        {{0x66, 0x45, 0x33, 0xea}, 4, 13, 10,
         upper_b | 3, upper_a | 0x8200, upper_b | 0x8203, sign | parity},
        {{0x66, 0x44, 0x31, 0xfa}, 4, 2, 15,
         upper_a | 0x8200, upper_b | 1, upper_a | 0x8201, sign}, /* REX.R only */
        {{0x66, 0x41, 0x33, 0xd2}, 4, 2, 10,
         upper_a | 0x8200, upper_b | 1, upper_a | 0x8201, sign}, /* REX.B only */
        {{0x66, 0x48, 0x31, 0xff}, 4, 7, 7, upper_a, upper_a, 0, parity | zero}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned length = cases[sample].length;
        memcpy(fixture.code[0], cases[sample].code, length);
        fixture.code[0][length] = 0xf4; /* HLT */
        SkrX64SystemState state = {
            .registers = {[4] = DATA_VA + PAGE},
            .rip = CODE_VA, .rflags = initial_flags,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        state.registers[cases[sample].destination] = cases[sample].left;
        state.registers[cases[sample].source] = cases[sample].right;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[cases[sample].destination] = cases[sample].value;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  length + 1, &state, 8, mode, &result) == SKR_X64_RUN_HALTED);
        assert(result.instructions == 2 && state.rip == CODE_VA + length + 1);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert((state.rflags & ~auxiliary) == (fixed | cases[sample].flags));
        assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
    }

    for (unsigned opcode = 0x31; opcode <= 0x33; opcode += 2) {
        const uint8_t code[] = {0x66, (uint8_t)opcode, 0x07}; /* word memory forms */
        memcpy(fixture.code[0], code, sizeof code);
        SkrX64SystemState state = {
            .registers = {[0] = 42, [4] = DATA_VA + PAGE, [7] = DATA_VA},
            .rip = CODE_VA, .rflags = initial_flags,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 8, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == CODE_VA && state.rflags == initial_flags);
        assert(state.registers[0] == 42 && state.registers[7] == DATA_VA);
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!leaf_ad(&fixture, DATA_VA));
    }
}

static void verify_system_register_or_immediate_byte(SkrX64RunMode mode) {
    const uint64_t upper = UINT64_C(0xffeeddcc45670000);
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                           UINT64_C(0x400);
    const struct {
        uint8_t bytes[4];
        unsigned length, destination;
        uint64_t input, initial_flags, output, flags;
    } cases[] = {
        {{0x80, 0xcc, 1}, 3, 0, UINT64_C(0x7ffffffffffffeff), 0x46,
         UINT64_C(0x7fffffffffffffff), 0x86}, /* Linux OR AH,1. */
        {{0x80, 0xcf, 0x04}, 3, 3, upper | 0x5169, fixed | 0x8d5,
         upper | 0x5569, fixed | 0x04}, /* OR BH,4. */
        {{0x80, 0xc8, 0}, 3, 0, upper | 0x3300, fixed | 0x8d5,
         upper | 0x3300, fixed | 0x44}, /* OR AL,0 uses byte flags. */
        {{0x44, 0x80, 0xcc, 1}, 4, 4, DATA_VA | 0x382, fixed | 0x8d5,
         DATA_VA | 0x383, fixed | 0x80}, /* REX.R leaves /1 and selects SPL. */
        {{0x41, 0x80, 0xcc, 0x80}, 4, 12, upper | 0x1201, fixed | 0x8d5,
         upper | 0x1281, fixed | 0x84} /* REX.B selects R12B. */
    };
    const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF;
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned length = cases[sample].length;
        memcpy(fixture.code[0], cases[sample].bytes, length);
        SkrX64SystemState state = {
            .registers = {[0] = upper | 0x2233, [4] = DATA_VA + PAGE,
                          [12] = UINT64_C(0x1234567890abcdef)},
            .rip = CODE_VA, .rflags = cases[sample].initial_flags,
            .defined_flags = (sample & 1u) ? SKR_X64_SYSTEM_DEFINED_FLAGS : CMP_DF
        };
        const unsigned destination = cases[sample].destination;
        state.registers[destination] = cases[sample].input;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[destination] = cases[sample].output;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  length, &state, 1, mode, &result) ==
               SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + length && !result.memory_width);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert((state.rflags & ~UINT64_C(0x10)) == cases[sample].flags);
        assert(state.defined_flags == defined);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    for (size_t length = 1; length < cases[0].length; ++length) {
        assert(skr_x64_lift_block(cases[0].bytes, length, CODE_VA, &program, &lift) ==
               USIR_STATUS_UNSUPPORTED);
        assert(lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    const uint8_t rejected[][4] = {
        {0xf0, 0x80, 0xcc, 1}, /* LOCK on a register. */
        {0x64, 0x80, 0xcc, 1}  /* FS prefix on a register. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        assert(skr_x64_lift_block(rejected[sample], sizeof rejected[sample], CODE_VA, &program, &lift) ==
               USIR_STATUS_UNSUPPORTED);
        assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    usir_program_free(&program);
}

static void verify_system_register_xor_immediate_byte(SkrX64RunMode mode) {
    const uint64_t upper = UINT64_C(0x9a8b7c6d5e4f0000);
    const uint64_t parity = UINT64_C(1) << 2;
    const uint64_t auxiliary = UINT64_C(1) << 4;
    const uint64_t zero = UINT64_C(1) << 6;
    const uint64_t sign = UINT64_C(1) << 7;
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    const uint64_t computed = CMP_CF | CMP_PF | CMP_ZF | CMP_SF | CMP_OF;
    const struct {
        uint8_t code[5];
        unsigned length, destination;
        uint64_t initial, expected, flags;
    } cases[] = {
        {{0x40, 0x80, 0xf7, 0x80}, 4, 7, upper | 0x44b0, upper | 0x4430, parity}, /* Linux XOR DIL,0x80 */
        {{0x80, 0xf0, 0x7f}, 3, 0, upper | 0x44a0, upper | 0x44df, sign},         /* AL */
        {{0x80, 0xf4, 0x02}, 3, 0, upper | 0x2344, upper | 0x2144, parity},       /* AH */
        {{0x40, 0x80, 0xf4, 0xb4}, 4, 4, DATA_VA | 0x3b4, DATA_VA | 0x300, parity | zero}, /* SPL */
        {{0x80, 0xf7, 0xff}, 3, 3, upper | 0x03b4, upper | 0xfcb4, parity | sign},         /* BH */
        {{0x41, 0x80, 0xf0, 0xff}, 4, 8, upper | 0x66b4, upper | 0x664b, parity},   /* R8B */
        {{0x45, 0x80, 0xf7, 0x80}, 4, 15, upper | 0x6603, upper | 0x6683, sign},    /* R15B, REX.R ignored */
        {{0x66, 0x4a, 0x80, 0xf6, 0x80}, 5, 6, upper | 0x4420, upper | 0x44a0, parity | sign} /* SIL */
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned length = cases[sample].length;
        const unsigned destination = cases[sample].destination;
        memcpy(fixture.code[0], cases[sample].code, length);
        for (unsigned seed = 0; seed < 3; ++seed) {
            const uint64_t direction = seed == 1 ? UINT64_C(1) << 10 : 0;
            const uint64_t direction_defined = seed != 2 ? CMP_DF : 0;
            const uint64_t initial_flags = UINT64_C(0x8d5) ^ cases[sample].flags;
            SkrX64SystemState state = {
                .registers = {[0] = upper | 0x2233, [4] = DATA_VA + PAGE, [7] = upper | 0x4455},
                .rip = CODE_VA,
                .rflags = fixed | direction | initial_flags,
                .defined_flags = CMP_AF | direction_defined | (seed != 2 ? computed : 0)
            };
            state.registers[destination] = cases[sample].initial;
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[destination] = cases[sample].expected;
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                      length, &state, 1, mode, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == CODE_VA + length);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert((state.rflags & ~auxiliary) == (fixed | direction | cases[sample].flags));
            assert(state.defined_flags == (computed | direction_defined));
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
        }
    }

    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    for (size_t length = 1; length < cases[0].length; ++length) {
        assert(skr_x64_lift_block(cases[0].code, length, CODE_VA, &program, &lift) ==
               USIR_STATUS_UNSUPPORTED);
        assert(lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    const struct { uint8_t code[5]; unsigned length; } rejected[] = {
        {{0x66, 0x80, 0x37, 0x80}, 4},       /* Prefixed memory destination. */
        {{0xf0, 0x40, 0x80, 0xf7, 0x80}, 5}  /* LOCK on a register destination. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        assert(skr_x64_lift_block(rejected[sample].code, rejected[sample].length,
                                  CODE_VA, &program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    usir_program_free(&program);
}

static void verify_system_cs_long_nop(SkrX64RunMode mode) {
    static const uint8_t tail[] = {0x2e, 0x0f, 0x1f, 0x84, 0, 0, 0, 0, 0};
    for (unsigned prefixes = 1; prefixes <= 6; ++prefixes) {
    uint8_t bytes[15];
    memset(bytes, 0x66, prefixes);
    memcpy(bytes + prefixes, tail, sizeof tail);
    const size_t length = prefixes + sizeof tail;
    for (unsigned split = 1; split < length; ++split) {
        Fixture fixture;
        init_fixture(&fixture);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        const uint64_t entry = CODE_VA + PAGE - split;
        const SkrX64SystemState initial = {
            .registers = {[0] = UINT64_C(0x0000800000000000), [4] = DATA_VA + PAGE},
            .rip = entry, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0xc51),
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        memcpy(fixture.code[0] + PAGE - split, bytes, split);
        memcpy(fixture.code[1], bytes + split, length - split);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                  PAGE + length - split, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == entry + length);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!result.memory_width && !result.mmio_accesses && !leaf_ad(&fixture, DATA_VA));
        assert(leaf_ad(&fixture, CODE_VA) == PTE_ACCESSED);
        assert(leaf_ad(&fixture, CODE_VA + PAGE) == PTE_ACCESSED);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }
    }
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    const uint8_t rejected[][16] = {
        {0x66, 0x2e, 0x0f, 0x1f, 0xc8}, /* nonzero opcode extension */
        {0x66, 0x2e, 0x8b, 0x00, 0x90}, /* not NOP */
        {0x66, 0x2e, 0x0f, 0xa3, 0xc0}, /* not NOP */
        {0x66, 0x66, 0x90}, /* repeated prefix is still rejected outside CS long NOP */
        {0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x2e,
         0x0f, 0x1f, 0x84, 0, 0, 0, 0, 0} /* 16-byte instruction */
    };
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; ++i) {
        memcpy(fixture.code[0], rejected[i], sizeof rejected[i]);
        SkrX64SystemState state = {.rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
                                   .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS};
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                  sizeof rejected[i], &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == CODE_VA);
    }
}

/* Prefixes + ModR/M/SIB already prove this instruction cannot fit in 15 bytes. */
static void verify_cs_nop_overlength_truncated(SkrX64RunMode mode) {
    const uint8_t bytes[] = {0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x2e,
                             0x0f,0x1f,0x84,0x00,0,0,0,0};
    for (unsigned available = 11; available <= 15; ++available) {
        Fixture fixture;
        init_fixture(&fixture);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        const uint64_t entry = CODE_VA + PAGE - available;
        memcpy(fixture.code[0] + PAGE - available, bytes, available);
        SkrX64SystemState state = {.rip = entry, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
                                   .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS};
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                 PAGE, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == entry && !result.memory_width);
    }
}

static void verify_system_operand_size_nop(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    const uint64_t entry = CODE_VA + PAGE - 1;
    const uint64_t flags = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | UINT64_C(0xc11);
    const SkrX64SystemState initial = {
        .registers = {[0] = UINT64_C(0xffeeddcc456789ab), [4] = DATA_VA + PAGE,
                      [8] = UINT64_C(0x1020304050607080)},
        .rip = entry, .rflags = flags, .defined_flags = CMP_CF | CMP_AF | CMP_OF | CMP_DF
    };

    fixture.code[0][PAGE - 1] = 0x66;
    fixture.code[1][0] = 0x90;
    fixture.code[1][1] = 0xf4;
    SkrX64SystemState state = initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                              PAGE + 2, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == entry + 2 && !state.halted);
    assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(!result.memory_width && !result.mmio_accesses);
    assert(leaf_ad(&fixture, CODE_VA) == PTE_ACCESSED);
    assert(leaf_ad(&fixture, CODE_VA + PAGE) == PTE_ACCESSED);
    assert(!leaf_ad(&fixture, DATA_VA));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                              PAGE + 2, &state, 1, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 1 && state.rip == entry + 3 && state.halted);

    static const struct { uint8_t bytes[3]; unsigned length; } rejected[] = {
        {{0x41, 0x90}, 2},       /* XCHG EAX,R8D */
        {{0x66, 0x41, 0x90}, 3}, /* XCHG AX,R8W */
        {{0x66, 0x48, 0x90}, 3}, /* REX.W is outside this prefix profile. */
        {{0x66, 0x64, 0x90}, 3}, /* FS override */
        {{0xf0, 0x66, 0x90}, 3}, /* LOCK */
        {{0x66, 0x66, 0x90}, 3}  /* Repeated operand-size prefix */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        const unsigned length = rejected[sample].length;
        memcpy(fixture.code[0], rejected[sample].bytes, length);
        state = initial;
        state.rip = CODE_VA;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  length, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == rejected[sample].bytes[0]);
        assert(state.rip == CODE_VA && state.rflags == initial.rflags);
        assert(state.defined_flags == initial.defined_flags);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    }
}

/* Linux decompressor: 48 83 d1 00, ADC RCX,0. */
static void verify_system_adc_qword_immediate(SkrX64RunMode mode) {
    static const uint64_t inputs[] = {
        0, 1, 15, 16, 127, 128, 255, 256,
        UINT64_MAX, UINT64_MAX-1, UINT64_C(0x7fffffffffffffff),
        UINT64_C(0x8000000000000000), UINT64_C(0x8000000000000001),
        UINT64_C(0x0123456789abcdef), UINT64_C(0xfedcba9876543210)
    };
    static const uint8_t immediates[] = {0, 1, 0x7f, 0x80, 0xff, 0x0f, 0xf0};
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x600);
    for (unsigned extended = 0; extended < 2; ++extended)
    for (unsigned i = 0; i < sizeof inputs / sizeof inputs[0]; ++i)
    for (unsigned j = 0; j < sizeof immediates / sizeof immediates[0]; ++j)
    for (unsigned carry = 0; carry < 2; ++carry) {
        const unsigned reg = extended ? 9 : 1;
        const uint8_t code[] = {extended ? 0x49 : 0x48, 0x83, 0xd1, immediates[j]};
        memcpy(fixture.code[0], code, sizeof code);
        const uint64_t x = inputs[i];
        const uint64_t y = immediates[j] < 128 ? immediates[j] :
                           UINT64_MAX - (255u - immediates[j]);
        const uint64_t sum = x + y, v = sum + carry;
        const unsigned cf = sum < x || v < sum;
        const unsigned of = ((~(x ^ y) & (x ^ v)) >> 63) != 0;
        const unsigned af = ((x & 15) + (y & 15) + carry) > 15;
        unsigned ones = 0;
        for (unsigned bit = 0; bit < 8; ++bit) ones += (unsigned)((v >> bit) & 1);
        const uint64_t flags = fixed | cf | ((uint64_t)(!(ones & 1)) << 2) |
            ((uint64_t)af << 4) | ((uint64_t)(v == 0) << 6) |
            ((v >> 63) << 7) | ((uint64_t)of << 11);
        SkrX64SystemState state = {
            .registers = {[4] = DATA_VA + PAGE}, .rip = CODE_VA,
            .rflags = fixed | UINT64_C(0x8d4) | carry,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        state.registers[reg] = x;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[reg] = v;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) ==
               SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(!memcmp(expected, state.registers, sizeof expected));
        assert(state.rflags == flags && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!result.memory_width && !result.mmio_accesses);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }
}

static void verify_system_register_or_byte(SkrX64RunMode mode) {
    const uint64_t upper_a = UINT64_C(0x9a8b7c6d5e4f0000);
    const uint64_t upper_b = UINT64_C(0x123456789abc0000);
    const uint64_t linux_r14 = UINT64_C(0xffffffff815e6200);
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                           UINT64_C(0x400);
    const struct {
        uint8_t bytes[3];
        unsigned length, destination, source;
        uint64_t left, right, value, flags;
    } cases[] = {
        {{0x41, 0x08, 0xce}, 3, 14, 1, linux_r14, 0, linux_r14, 0x44}, /* Linux OR R14B,CL. */
        {{0x08, 0xe0}, 2, 0, 0,
         upper_a | 0x8182, upper_a | 0x8182, upper_a | 0x8183, 0x80}, /* OR AL,AH. */
        {{0x0a, 0xe0}, 2, 0, 0,
         upper_a | 0x8182, upper_a | 0x8182, upper_a | 0x8382, 0x80}, /* OR AH,AL. */
        {{0x44, 0x08, 0xe0}, 3, 0, 12,
         upper_a | 0x3101, upper_b | 0x2180, upper_a | 0x3181, 0x84}, /* OR AL,R12B. */
        {{0x41, 0x0a, 0xe0}, 3, 4, 8,
         DATA_VA | 0x308, upper_b | 0x2201, DATA_VA | 0x309, 0x04}, /* OR SPL,R8B. */
        {{0x40, 0x08, 0xec}, 3, 4, 5,
         DATA_VA | 0x380, upper_b | 0x2201, DATA_VA | 0x381, 0x84}, /* OR SPL,BPL. */
        {{0x4d, 0x0a, 0xe3}, 3, 12, 11,
         upper_a | 0x2402, upper_b | 0x2280, upper_a | 0x2482, 0x84} /* REX.W still byte-sized. */
    };
    const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF;
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned length = cases[sample].length;
        memcpy(fixture.code[0], cases[sample].bytes, length);
        const uint64_t preserved = sample ? fixed : SKR_X64_INTERRUPT_RFLAGS_FIXED;
        SkrX64SystemState state = {
            .registers = {[0] = upper_a | 0x2233, [4] = DATA_VA + PAGE},
            .rip = CODE_VA, .rflags = sample ? preserved | UINT64_C(0x8d5) : UINT64_C(0x87),
            .defined_flags = (sample & 1u) ? CMP_DF : SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        state.registers[cases[sample].destination] = cases[sample].left;
        state.registers[cases[sample].source] = cases[sample].right;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[cases[sample].destination] = cases[sample].value;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  length, &state, 1, mode, &result) ==
               SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + length && !result.memory_width);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert((state.rflags & ~UINT64_C(0x10)) == (preserved | cases[sample].flags));
        assert(state.defined_flags == defined);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }
    const uint8_t rejected[][3] = {
        {0x0a, 0x07},       /* Memory source still outside the profile. */
        {0xf0, 0x08, 0xc1}, /* LOCK on a register. */
        {0xf0, 0x08, 0x07}, /* LOCK on a byte memory OR. */
        {0x64, 0x0a, 0xe0}  /* FS on a register. */
    };
    const SkrX64SystemState initial = {
        .registers = {[0] = upper_a | 0x0102, [4] = DATA_VA + PAGE, [7] = DATA_VA},
        .rip = CODE_VA, .rflags = fixed | UINT64_C(0x8d5), .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    const uint64_t data_entry = get_entry(&fixture, 3, DATA_VA);
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.code[0], rejected[sample], sizeof rejected[sample]);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof rejected[sample], &state, 1, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && !result.mmio_accesses &&
               result.stop_opcode == rejected[sample][0] && state.rip == CODE_VA);
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(get_entry(&fixture, 3, DATA_VA) == data_entry && fixture.data[0][0] == 0x5a);
    }
}

static void verify_system_register_and_byte(SkrX64RunMode mode) {
    const uint64_t upper_a = UINT64_C(0x9a8b7c6d5e4f0000);
    const uint64_t upper_b = UINT64_C(0x123456789abc0000);
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                           UINT64_C(0x400);
    const struct {
        uint8_t bytes[3];
        unsigned length, destination, source;
        uint64_t left, right, value, flags;
    } cases[] = {
        {{0x20, 0xd0}, 2, 0, 2, 1, UINT32_C(0xffffff00), 0, 0x44}, /* Linux AND AL,DL. */
        {{0x20, 0xe0}, 2, 0, 0,
         upper_a | 0x83a1, upper_a | 0x83a1, upper_a | 0x8381, 0x84}, /* AND AL,AH. */
        {{0x22, 0xe0}, 2, 0, 0,
         upper_a | 0x83a1, upper_a | 0x83a1, upper_a | 0x81a1, 0x84}, /* AND AH,AL. */
        {{0x44, 0x20, 0xe0}, 3, 0, 12,
         upper_a | 0x11fe, upper_b | 0x2280, upper_a | 0x1180, 0x80}, /* AND AL,R12B. */
        {{0x41, 0x22, 0xe0}, 3, 4, 8,
         DATA_VA | 0x3f3, upper_b | 0x2291, DATA_VA | 0x391, 0x80}, /* AND SPL,R8B. */
        {{0x40, 0x20, 0xec}, 3, 4, 5,
         DATA_VA | 0x382, upper_b | 0x2283, DATA_VA | 0x382, 0x84}, /* AND SPL,BPL. */
        {{0x4d, 0x22, 0xe3}, 3, 12, 11,
         upper_a | 0x2483, upper_b | 0x2288, upper_a | 0x2480, 0x80} /* REX.W still byte-sized. */
    };
    const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF;
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned length = cases[sample].length;
        memcpy(fixture.code[0], cases[sample].bytes, length);
        SkrX64SystemState state = {
            .registers = {[0] = upper_a | 0x2233, [4] = DATA_VA + PAGE},
            .rip = CODE_VA, .rflags = fixed | UINT64_C(0x8d5),
            .defined_flags = (sample & 1u) ? SKR_X64_SYSTEM_DEFINED_FLAGS : CMP_DF
        };
        state.registers[cases[sample].destination] = cases[sample].left;
        state.registers[cases[sample].source] = cases[sample].right;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[cases[sample].destination] = cases[sample].value;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  length, &state, 1, mode, &result) ==
               SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + length && !result.memory_width);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert((state.rflags & ~UINT64_C(0x10)) == (fixed | cases[sample].flags));
        assert(state.defined_flags == defined);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    unsigned calls = 0;
    const uint64_t mmio_leaf = MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX;
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                               &calls, observed_read, observed_write) == SKR_MACHINE_OK);
    put_entry(&fixture, 3, DATA_VA, mmio_leaf);
    const struct { uint8_t bytes[3]; size_t length; } rejected[] = {
        {{0x20, 0x07}, 2},       /* Memory destination. */
        {{0xf0, 0x22, 0x07}, 3}, /* LOCK on a register-destination AND. */
        {{0xf0, 0x20, 0x07}, 3}, /* Locked memory destination. */
        {{0xf0, 0x20, 0xd0}, 3}, /* LOCK on a register. */
        {{0x64, 0x20, 0xd0}, 3}, /* FS prefix. */
        {{0x66, 0x20, 0xd0}, 3}  /* Operand-size prefix outside this profile. */
    };
    const SkrX64SystemState initial = {
        .registers = {[0] = upper_a | 0x2233, [2] = 0xff, [4] = DATA_VA + PAGE, [7] = DATA_VA},
        .rip = CODE_VA, .rflags = fixed | UINT64_C(0x8d5), .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        const size_t length = rejected[sample].length;
        memcpy(fixture.code[0], rejected[sample].bytes, length);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  length, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == rejected[sample].bytes[0]);
        assert(!result.mmio_accesses && !calls && get_entry(&fixture, 3, DATA_VA) == mmio_leaf);
        assert(state.rip == initial.rip && state.rflags == initial.rflags);
        assert(state.defined_flags == initial.defined_flags);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    }
}

static void verify_system_register_xor_byte(SkrX64RunMode mode) {
    const uint64_t upper_a = UINT64_C(0x9a8b7c6d5e4f0000);
    const uint64_t upper_b = UINT64_C(0x123456789abc0000);
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                               (UINT64_C(1) << 10);
    const uint64_t initial_flags = preserved | UINT64_C(0x8d5);
    const uint64_t computed = CMP_CF | CMP_PF | CMP_ZF | CMP_SF | CMP_OF;
    const struct {
        uint8_t code[3];
        unsigned length, destination, source;
        uint64_t left, right, value, flags;
    } cases[] = {
        {{0x45, 0x30, 0xe4}, 3, 12, 12,
         upper_a | 0x44b0, upper_a | 0x44b0, upper_a | 0x4400, 0x44}, /* Linux XOR R12B,R12B */
        {{0x30, 0xe0}, 2, 0, 0,
         upper_a | 0x4181, upper_a | 0x4181, upper_a | 0x41c0, 0x84}, /* XOR AL,AH */
        {{0x32, 0xe0}, 2, 0, 0,
         upper_a | 0x4181, upper_a | 0x4181, upper_a | 0xc081, 0x84}, /* XOR AH,AL */
        {{0x30, 0xfe}, 2, 2, 3,
         upper_a | 0x1122, upper_b | 0x0133, upper_a | 0x1022, 0}, /* XOR DH,BH */
        {{0x32, 0xef}, 2, 1, 3,
         upper_a | 0x1255, upper_b | 0x3433, upper_a | 0x2655, 0}, /* XOR CH,BH */
        {{0x44, 0x30, 0xe0}, 3, 0, 12,
         upper_a | 0x11b0, upper_b | 0x2201, upper_a | 0x11b1, 0x84}, /* REX.R only */
        {{0x41, 0x32, 0xe0}, 3, 4, 8,
         DATA_VA | 0x380, upper_b | 0x2201, DATA_VA | 0x381, 0x84}, /* REX.B only, XOR SPL,R8B */
        {{0x40, 0x30, 0xec}, 3, 4, 5,
         DATA_VA | 0x382, upper_b | 0x2201, DATA_VA | 0x383, 0x80}, /* bare REX selects SPL/BPL */
        {{0x4d, 0x32, 0xe3}, 3, 12, 11,
         upper_a | 0x2483, upper_b | 0x2280, upper_a | 0x2403, 0x04} /* REX.W leaves it byte-sized */
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned length = cases[sample].length;
        memcpy(fixture.code[0], cases[sample].code, length);
        SkrX64SystemState state = {
            .registers = {[0] = upper_a | 0x2233, [4] = DATA_VA + PAGE},
            .rip = CODE_VA, .rflags = initial_flags,
            .defined_flags = (sample & 1u) ? SKR_X64_SYSTEM_DEFINED_FLAGS : (CMP_DF | CMP_AF)
        };
        state.registers[cases[sample].destination] = cases[sample].left;
        state.registers[cases[sample].source] = cases[sample].right;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[cases[sample].destination] = cases[sample].value;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  length, &state, 1, mode, &result) ==
               SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + length);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert(state.rflags == (preserved | cases[sample].flags));
        assert(state.defined_flags == (computed | CMP_DF));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    static const struct { uint8_t code[3]; unsigned length; } rejected[] = {
        {{0x30, 0x07}, 2},       /* Memory destination. */
        {{0x32, 0x07}, 2},       /* Memory source. */
        {{0xf0, 0x30, 0xe0}, 3} /* LOCK with a register destination. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        const unsigned length = rejected[sample].length;
        memcpy(fixture.code[0], rejected[sample].code, length);
        SkrX64SystemState state = {
            .registers = {[0] = upper_a | 0x2233, [4] = DATA_VA + PAGE, [7] = DATA_VA},
            .rip = CODE_VA, .rflags = initial_flags, .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  length, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == rejected[sample].code[0] && state.rip == CODE_VA);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(!leaf_ad(&fixture, DATA_VA));
    }
}

static void verify_system_rotate_qword_one(SkrX64RunMode mode) {
    const uint64_t values[] = {0, 1, 2, UINT64_MAX, UINT64_C(0x8000000000000000),
        UINT64_C(0x4000000000000000), UINT64_C(0x8000000000000001),
        UINT64_C(0x0123456789abcdef), UINT64_C(0xfedcba9876543210)};
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (unsigned reg = 0; reg < 16; ++reg)
    for (unsigned right = 0; right < 2; ++right)
    for (unsigned i = 0; i < sizeof values / sizeof values[0]; ++i)
    for (unsigned seed = 0; seed < 4; ++seed)
    for (unsigned redundant = 0; redundant < 2; ++redundant) {
        /* Avoid changing stack pointer to a noncanonical value in the fixture. */
        if (reg == 4) continue;
        const uint8_t code[] = {0x66, reg < 8 ? 0x48 : 0x49, 0xd1,
                                (uint8_t)(0xc0 | (right << 3) | (reg & 7))};
        const unsigned length = redundant ? 4 : 3;
        memcpy(fixture.code[0], code + !redundant, length);
        const uint64_t x = values[i];
        const uint64_t v = right ? ((x >> 1) | (x << 63)) : ((x << 1) | (x >> 63));
        const unsigned cf = right ? (unsigned)(x & 1) : (unsigned)(x >> 63);
        const unsigned of = right ? (unsigned)(((v >> 63) ^ (v >> 62)) & 1) :
                                   (unsigned)((v >> 63) ^ cf);
        const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x6d4);
        SkrX64SystemState state = {.rip = CODE_VA,
            .rflags = fixed | (seed & 1) | ((uint64_t)(seed >> 1) << 11),
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)(CMP_CF | CMP_OF)};
        state.registers[4] = DATA_VA + PAGE;
        state.registers[reg] = x;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[reg] = v;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
            length, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + length);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert(state.rflags == (fixed | cf | ((uint64_t)of << 11)));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!result.memory_width && !result.mmio_accesses);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }
}

static void verify_system_rotate_carry_family(SkrX64RunMode mode) {
    const struct { unsigned width,right,count,carry; uint64_t old,value,flags; } cases[] = {
        {8,0,0,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,0,1,UINT64_C(0x0),UINT64_C(0x0),2049},
        {8,0,1,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,1,1,UINT64_C(0x0),UINT64_C(0x1),0},
        {8,0,7,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,7,1,UINT64_C(0x0),UINT64_C(0x40),0},
        {8,0,8,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,8,1,UINT64_C(0x0),UINT64_C(0x80),2048},
        {8,0,9,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,9,1,UINT64_C(0x0),UINT64_C(0x0),2049},
        {8,0,10,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,10,1,UINT64_C(0x0),UINT64_C(0x1),0},
        {8,0,31,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,31,1,UINT64_C(0x0),UINT64_C(0x8),0},
        {8,0,32,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,32,1,UINT64_C(0x0),UINT64_C(0x0),2049},
        {8,0,33,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,33,1,UINT64_C(0x0),UINT64_C(0x1),0},
        {8,0,63,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,63,1,UINT64_C(0x0),UINT64_C(0x8),0},
        {8,0,64,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,64,1,UINT64_C(0x0),UINT64_C(0x0),2049},
        {8,0,65,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,65,1,UINT64_C(0x0),UINT64_C(0x1),0},
        {8,0,255,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,255,1,UINT64_C(0x0),UINT64_C(0x8),0},
        {8,0,0,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {8,0,0,1,UINT64_C(0x1),UINT64_C(0x1),2049},
        {8,0,1,0,UINT64_C(0x1),UINT64_C(0x2),0},
        {8,0,1,1,UINT64_C(0x1),UINT64_C(0x3),0},
        {8,0,7,0,UINT64_C(0x1),UINT64_C(0x80),2048},
        {8,0,7,1,UINT64_C(0x1),UINT64_C(0xc0),2048},
        {8,0,8,0,UINT64_C(0x1),UINT64_C(0x0),2049},
        {8,0,8,1,UINT64_C(0x1),UINT64_C(0x80),1},
        {8,0,9,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {8,0,9,1,UINT64_C(0x1),UINT64_C(0x1),2049},
        {8,0,10,0,UINT64_C(0x1),UINT64_C(0x2),0},
        {8,0,10,1,UINT64_C(0x1),UINT64_C(0x3),0},
        {8,0,31,0,UINT64_C(0x1),UINT64_C(0x10),0},
        {8,0,31,1,UINT64_C(0x1),UINT64_C(0x18),0},
        {8,0,32,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {8,0,32,1,UINT64_C(0x1),UINT64_C(0x1),2049},
        {8,0,33,0,UINT64_C(0x1),UINT64_C(0x2),0},
        {8,0,33,1,UINT64_C(0x1),UINT64_C(0x3),0},
        {8,0,63,0,UINT64_C(0x1),UINT64_C(0x10),0},
        {8,0,63,1,UINT64_C(0x1),UINT64_C(0x18),0},
        {8,0,64,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {8,0,64,1,UINT64_C(0x1),UINT64_C(0x1),2049},
        {8,0,65,0,UINT64_C(0x1),UINT64_C(0x2),0},
        {8,0,65,1,UINT64_C(0x1),UINT64_C(0x3),0},
        {8,0,255,0,UINT64_C(0x1),UINT64_C(0x10),0},
        {8,0,255,1,UINT64_C(0x1),UINT64_C(0x18),0},
        {8,0,0,0,UINT64_C(0x81),UINT64_C(0x81),2048},
        {8,0,0,1,UINT64_C(0x81),UINT64_C(0x81),1},
        {8,0,1,0,UINT64_C(0x81),UINT64_C(0x2),2049},
        {8,0,1,1,UINT64_C(0x81),UINT64_C(0x3),2049},
        {8,0,7,0,UINT64_C(0x81),UINT64_C(0xa0),2048},
        {8,0,7,1,UINT64_C(0x81),UINT64_C(0xe0),2048},
        {8,0,8,0,UINT64_C(0x81),UINT64_C(0x40),2049},
        {8,0,8,1,UINT64_C(0x81),UINT64_C(0xc0),1},
        {8,0,9,0,UINT64_C(0x81),UINT64_C(0x81),2048},
        {8,0,9,1,UINT64_C(0x81),UINT64_C(0x81),1},
        {8,0,10,0,UINT64_C(0x81),UINT64_C(0x2),2049},
        {8,0,10,1,UINT64_C(0x81),UINT64_C(0x3),2049},
        {8,0,31,0,UINT64_C(0x81),UINT64_C(0x14),0},
        {8,0,31,1,UINT64_C(0x81),UINT64_C(0x1c),0},
        {8,0,32,0,UINT64_C(0x81),UINT64_C(0x81),2048},
        {8,0,32,1,UINT64_C(0x81),UINT64_C(0x81),1},
        {8,0,33,0,UINT64_C(0x81),UINT64_C(0x2),2049},
        {8,0,33,1,UINT64_C(0x81),UINT64_C(0x3),2049},
        {8,0,63,0,UINT64_C(0x81),UINT64_C(0x14),0},
        {8,0,63,1,UINT64_C(0x81),UINT64_C(0x1c),0},
        {8,0,64,0,UINT64_C(0x81),UINT64_C(0x81),2048},
        {8,0,64,1,UINT64_C(0x81),UINT64_C(0x81),1},
        {8,0,65,0,UINT64_C(0x81),UINT64_C(0x2),2049},
        {8,0,65,1,UINT64_C(0x81),UINT64_C(0x3),2049},
        {8,0,255,0,UINT64_C(0x81),UINT64_C(0x14),0},
        {8,0,255,1,UINT64_C(0x81),UINT64_C(0x1c),0},
        {8,0,0,0,UINT64_C(0xff),UINT64_C(0xff),2048},
        {8,0,0,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,1,0,UINT64_C(0xff),UINT64_C(0xfe),1},
        {8,0,1,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,7,0,UINT64_C(0xff),UINT64_C(0xbf),1},
        {8,0,7,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,8,0,UINT64_C(0xff),UINT64_C(0x7f),2049},
        {8,0,8,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,9,0,UINT64_C(0xff),UINT64_C(0xff),2048},
        {8,0,9,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,10,0,UINT64_C(0xff),UINT64_C(0xfe),1},
        {8,0,10,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,31,0,UINT64_C(0xff),UINT64_C(0xf7),1},
        {8,0,31,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,32,0,UINT64_C(0xff),UINT64_C(0xff),2048},
        {8,0,32,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,33,0,UINT64_C(0xff),UINT64_C(0xfe),1},
        {8,0,33,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,63,0,UINT64_C(0xff),UINT64_C(0xf7),1},
        {8,0,63,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,64,0,UINT64_C(0xff),UINT64_C(0xff),2048},
        {8,0,64,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,65,0,UINT64_C(0xff),UINT64_C(0xfe),1},
        {8,0,65,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,255,0,UINT64_C(0xff),UINT64_C(0xf7),1},
        {8,0,255,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,0,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,0,1,UINT64_C(0x0),UINT64_C(0x0),1},
        {8,1,1,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,1,1,UINT64_C(0x0),UINT64_C(0x80),2048},
        {8,1,7,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,7,1,UINT64_C(0x0),UINT64_C(0x2),0},
        {8,1,8,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,8,1,UINT64_C(0x0),UINT64_C(0x1),0},
        {8,1,9,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,9,1,UINT64_C(0x0),UINT64_C(0x0),1},
        {8,1,10,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,10,1,UINT64_C(0x0),UINT64_C(0x80),2048},
        {8,1,31,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,31,1,UINT64_C(0x0),UINT64_C(0x10),0},
        {8,1,32,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,32,1,UINT64_C(0x0),UINT64_C(0x0),1},
        {8,1,33,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,33,1,UINT64_C(0x0),UINT64_C(0x80),2048},
        {8,1,63,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,63,1,UINT64_C(0x0),UINT64_C(0x10),0},
        {8,1,64,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,64,1,UINT64_C(0x0),UINT64_C(0x0),1},
        {8,1,65,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,65,1,UINT64_C(0x0),UINT64_C(0x80),2048},
        {8,1,255,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,255,1,UINT64_C(0x0),UINT64_C(0x10),0},
        {8,1,0,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {8,1,0,1,UINT64_C(0x1),UINT64_C(0x1),1},
        {8,1,1,0,UINT64_C(0x1),UINT64_C(0x0),1},
        {8,1,1,1,UINT64_C(0x1),UINT64_C(0x80),2049},
        {8,1,7,0,UINT64_C(0x1),UINT64_C(0x4),0},
        {8,1,7,1,UINT64_C(0x1),UINT64_C(0x6),0},
        {8,1,8,0,UINT64_C(0x1),UINT64_C(0x2),0},
        {8,1,8,1,UINT64_C(0x1),UINT64_C(0x3),0},
        {8,1,9,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {8,1,9,1,UINT64_C(0x1),UINT64_C(0x1),1},
        {8,1,10,0,UINT64_C(0x1),UINT64_C(0x0),1},
        {8,1,10,1,UINT64_C(0x1),UINT64_C(0x80),2049},
        {8,1,31,0,UINT64_C(0x1),UINT64_C(0x20),0},
        {8,1,31,1,UINT64_C(0x1),UINT64_C(0x30),0},
        {8,1,32,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {8,1,32,1,UINT64_C(0x1),UINT64_C(0x1),1},
        {8,1,33,0,UINT64_C(0x1),UINT64_C(0x0),1},
        {8,1,33,1,UINT64_C(0x1),UINT64_C(0x80),2049},
        {8,1,63,0,UINT64_C(0x1),UINT64_C(0x20),0},
        {8,1,63,1,UINT64_C(0x1),UINT64_C(0x30),0},
        {8,1,64,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {8,1,64,1,UINT64_C(0x1),UINT64_C(0x1),1},
        {8,1,65,0,UINT64_C(0x1),UINT64_C(0x0),1},
        {8,1,65,1,UINT64_C(0x1),UINT64_C(0x80),2049},
        {8,1,255,0,UINT64_C(0x1),UINT64_C(0x20),0},
        {8,1,255,1,UINT64_C(0x1),UINT64_C(0x30),0},
        {8,1,0,0,UINT64_C(0x81),UINT64_C(0x81),2048},
        {8,1,0,1,UINT64_C(0x81),UINT64_C(0x81),2049},
        {8,1,1,0,UINT64_C(0x81),UINT64_C(0x40),2049},
        {8,1,1,1,UINT64_C(0x81),UINT64_C(0xc0),1},
        {8,1,7,0,UINT64_C(0x81),UINT64_C(0x5),0},
        {8,1,7,1,UINT64_C(0x81),UINT64_C(0x7),0},
        {8,1,8,0,UINT64_C(0x81),UINT64_C(0x2),1},
        {8,1,8,1,UINT64_C(0x81),UINT64_C(0x3),1},
        {8,1,9,0,UINT64_C(0x81),UINT64_C(0x81),2048},
        {8,1,9,1,UINT64_C(0x81),UINT64_C(0x81),2049},
        {8,1,10,0,UINT64_C(0x81),UINT64_C(0x40),2049},
        {8,1,10,1,UINT64_C(0x81),UINT64_C(0xc0),1},
        {8,1,31,0,UINT64_C(0x81),UINT64_C(0x28),0},
        {8,1,31,1,UINT64_C(0x81),UINT64_C(0x38),0},
        {8,1,32,0,UINT64_C(0x81),UINT64_C(0x81),2048},
        {8,1,32,1,UINT64_C(0x81),UINT64_C(0x81),2049},
        {8,1,33,0,UINT64_C(0x81),UINT64_C(0x40),2049},
        {8,1,33,1,UINT64_C(0x81),UINT64_C(0xc0),1},
        {8,1,63,0,UINT64_C(0x81),UINT64_C(0x28),0},
        {8,1,63,1,UINT64_C(0x81),UINT64_C(0x38),0},
        {8,1,64,0,UINT64_C(0x81),UINT64_C(0x81),2048},
        {8,1,64,1,UINT64_C(0x81),UINT64_C(0x81),2049},
        {8,1,65,0,UINT64_C(0x81),UINT64_C(0x40),2049},
        {8,1,65,1,UINT64_C(0x81),UINT64_C(0xc0),1},
        {8,1,255,0,UINT64_C(0x81),UINT64_C(0x28),0},
        {8,1,255,1,UINT64_C(0x81),UINT64_C(0x38),0},
        {8,1,0,0,UINT64_C(0xff),UINT64_C(0xff),0},
        {8,1,0,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,1,0,UINT64_C(0xff),UINT64_C(0x7f),2049},
        {8,1,1,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,7,0,UINT64_C(0xff),UINT64_C(0xfd),1},
        {8,1,7,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,8,0,UINT64_C(0xff),UINT64_C(0xfe),1},
        {8,1,8,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,9,0,UINT64_C(0xff),UINT64_C(0xff),0},
        {8,1,9,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,10,0,UINT64_C(0xff),UINT64_C(0x7f),2049},
        {8,1,10,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,31,0,UINT64_C(0xff),UINT64_C(0xef),1},
        {8,1,31,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,32,0,UINT64_C(0xff),UINT64_C(0xff),0},
        {8,1,32,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,33,0,UINT64_C(0xff),UINT64_C(0x7f),2049},
        {8,1,33,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,63,0,UINT64_C(0xff),UINT64_C(0xef),1},
        {8,1,63,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,64,0,UINT64_C(0xff),UINT64_C(0xff),0},
        {8,1,64,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,65,0,UINT64_C(0xff),UINT64_C(0x7f),2049},
        {8,1,65,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,255,0,UINT64_C(0xff),UINT64_C(0xef),1},
        {8,1,255,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {16,0,0,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,0,1,UINT64_C(0x0),UINT64_C(0x0),2049},
        {16,0,1,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,1,1,UINT64_C(0x0),UINT64_C(0x1),0},
        {16,0,15,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,15,1,UINT64_C(0x0),UINT64_C(0x4000),0},
        {16,0,16,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,16,1,UINT64_C(0x0),UINT64_C(0x8000),2048},
        {16,0,17,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,17,1,UINT64_C(0x0),UINT64_C(0x0),2049},
        {16,0,18,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,18,1,UINT64_C(0x0),UINT64_C(0x1),0},
        {16,0,31,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,31,1,UINT64_C(0x0),UINT64_C(0x2000),0},
        {16,0,32,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,32,1,UINT64_C(0x0),UINT64_C(0x0),2049},
        {16,0,33,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,33,1,UINT64_C(0x0),UINT64_C(0x1),0},
        {16,0,63,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,63,1,UINT64_C(0x0),UINT64_C(0x2000),0},
        {16,0,64,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,64,1,UINT64_C(0x0),UINT64_C(0x0),2049},
        {16,0,65,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,65,1,UINT64_C(0x0),UINT64_C(0x1),0},
        {16,0,255,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,255,1,UINT64_C(0x0),UINT64_C(0x2000),0},
        {16,0,0,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {16,0,0,1,UINT64_C(0x1),UINT64_C(0x1),2049},
        {16,0,1,0,UINT64_C(0x1),UINT64_C(0x2),0},
        {16,0,1,1,UINT64_C(0x1),UINT64_C(0x3),0},
        {16,0,15,0,UINT64_C(0x1),UINT64_C(0x8000),2048},
        {16,0,15,1,UINT64_C(0x1),UINT64_C(0xc000),2048},
        {16,0,16,0,UINT64_C(0x1),UINT64_C(0x0),2049},
        {16,0,16,1,UINT64_C(0x1),UINT64_C(0x8000),1},
        {16,0,17,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {16,0,17,1,UINT64_C(0x1),UINT64_C(0x1),2049},
        {16,0,18,0,UINT64_C(0x1),UINT64_C(0x2),0},
        {16,0,18,1,UINT64_C(0x1),UINT64_C(0x3),0},
        {16,0,31,0,UINT64_C(0x1),UINT64_C(0x4000),0},
        {16,0,31,1,UINT64_C(0x1),UINT64_C(0x6000),0},
        {16,0,32,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {16,0,32,1,UINT64_C(0x1),UINT64_C(0x1),2049},
        {16,0,33,0,UINT64_C(0x1),UINT64_C(0x2),0},
        {16,0,33,1,UINT64_C(0x1),UINT64_C(0x3),0},
        {16,0,63,0,UINT64_C(0x1),UINT64_C(0x4000),0},
        {16,0,63,1,UINT64_C(0x1),UINT64_C(0x6000),0},
        {16,0,64,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {16,0,64,1,UINT64_C(0x1),UINT64_C(0x1),2049},
        {16,0,65,0,UINT64_C(0x1),UINT64_C(0x2),0},
        {16,0,65,1,UINT64_C(0x1),UINT64_C(0x3),0},
        {16,0,255,0,UINT64_C(0x1),UINT64_C(0x4000),0},
        {16,0,255,1,UINT64_C(0x1),UINT64_C(0x6000),0},
        {16,0,0,0,UINT64_C(0x8001),UINT64_C(0x8001),2048},
        {16,0,0,1,UINT64_C(0x8001),UINT64_C(0x8001),1},
        {16,0,1,0,UINT64_C(0x8001),UINT64_C(0x2),2049},
        {16,0,1,1,UINT64_C(0x8001),UINT64_C(0x3),2049},
        {16,0,15,0,UINT64_C(0x8001),UINT64_C(0xa000),2048},
        {16,0,15,1,UINT64_C(0x8001),UINT64_C(0xe000),2048},
        {16,0,16,0,UINT64_C(0x8001),UINT64_C(0x4000),2049},
        {16,0,16,1,UINT64_C(0x8001),UINT64_C(0xc000),1},
        {16,0,17,0,UINT64_C(0x8001),UINT64_C(0x8001),2048},
        {16,0,17,1,UINT64_C(0x8001),UINT64_C(0x8001),1},
        {16,0,18,0,UINT64_C(0x8001),UINT64_C(0x2),2049},
        {16,0,18,1,UINT64_C(0x8001),UINT64_C(0x3),2049},
        {16,0,31,0,UINT64_C(0x8001),UINT64_C(0x5000),0},
        {16,0,31,1,UINT64_C(0x8001),UINT64_C(0x7000),0},
        {16,0,32,0,UINT64_C(0x8001),UINT64_C(0x8001),2048},
        {16,0,32,1,UINT64_C(0x8001),UINT64_C(0x8001),1},
        {16,0,33,0,UINT64_C(0x8001),UINT64_C(0x2),2049},
        {16,0,33,1,UINT64_C(0x8001),UINT64_C(0x3),2049},
        {16,0,63,0,UINT64_C(0x8001),UINT64_C(0x5000),0},
        {16,0,63,1,UINT64_C(0x8001),UINT64_C(0x7000),0},
        {16,0,64,0,UINT64_C(0x8001),UINT64_C(0x8001),2048},
        {16,0,64,1,UINT64_C(0x8001),UINT64_C(0x8001),1},
        {16,0,65,0,UINT64_C(0x8001),UINT64_C(0x2),2049},
        {16,0,65,1,UINT64_C(0x8001),UINT64_C(0x3),2049},
        {16,0,255,0,UINT64_C(0x8001),UINT64_C(0x5000),0},
        {16,0,255,1,UINT64_C(0x8001),UINT64_C(0x7000),0},
        {16,0,0,0,UINT64_C(0xffff),UINT64_C(0xffff),2048},
        {16,0,0,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,1,0,UINT64_C(0xffff),UINT64_C(0xfffe),1},
        {16,0,1,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,15,0,UINT64_C(0xffff),UINT64_C(0xbfff),1},
        {16,0,15,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,16,0,UINT64_C(0xffff),UINT64_C(0x7fff),2049},
        {16,0,16,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,17,0,UINT64_C(0xffff),UINT64_C(0xffff),2048},
        {16,0,17,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,18,0,UINT64_C(0xffff),UINT64_C(0xfffe),1},
        {16,0,18,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,31,0,UINT64_C(0xffff),UINT64_C(0xdfff),1},
        {16,0,31,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,32,0,UINT64_C(0xffff),UINT64_C(0xffff),2048},
        {16,0,32,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,33,0,UINT64_C(0xffff),UINT64_C(0xfffe),1},
        {16,0,33,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,63,0,UINT64_C(0xffff),UINT64_C(0xdfff),1},
        {16,0,63,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,64,0,UINT64_C(0xffff),UINT64_C(0xffff),2048},
        {16,0,64,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,65,0,UINT64_C(0xffff),UINT64_C(0xfffe),1},
        {16,0,65,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,255,0,UINT64_C(0xffff),UINT64_C(0xdfff),1},
        {16,0,255,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,0,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,0,1,UINT64_C(0x0),UINT64_C(0x0),1},
        {16,1,1,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,1,1,UINT64_C(0x0),UINT64_C(0x8000),2048},
        {16,1,15,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,15,1,UINT64_C(0x0),UINT64_C(0x2),0},
        {16,1,16,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,16,1,UINT64_C(0x0),UINT64_C(0x1),0},
        {16,1,17,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,17,1,UINT64_C(0x0),UINT64_C(0x0),1},
        {16,1,18,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,18,1,UINT64_C(0x0),UINT64_C(0x8000),2048},
        {16,1,31,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,31,1,UINT64_C(0x0),UINT64_C(0x4),0},
        {16,1,32,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,32,1,UINT64_C(0x0),UINT64_C(0x0),1},
        {16,1,33,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,33,1,UINT64_C(0x0),UINT64_C(0x8000),2048},
        {16,1,63,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,63,1,UINT64_C(0x0),UINT64_C(0x4),0},
        {16,1,64,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,64,1,UINT64_C(0x0),UINT64_C(0x0),1},
        {16,1,65,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,65,1,UINT64_C(0x0),UINT64_C(0x8000),2048},
        {16,1,255,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,255,1,UINT64_C(0x0),UINT64_C(0x4),0},
        {16,1,0,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {16,1,0,1,UINT64_C(0x1),UINT64_C(0x1),1},
        {16,1,1,0,UINT64_C(0x1),UINT64_C(0x0),1},
        {16,1,1,1,UINT64_C(0x1),UINT64_C(0x8000),2049},
        {16,1,15,0,UINT64_C(0x1),UINT64_C(0x4),0},
        {16,1,15,1,UINT64_C(0x1),UINT64_C(0x6),0},
        {16,1,16,0,UINT64_C(0x1),UINT64_C(0x2),0},
        {16,1,16,1,UINT64_C(0x1),UINT64_C(0x3),0},
        {16,1,17,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {16,1,17,1,UINT64_C(0x1),UINT64_C(0x1),1},
        {16,1,18,0,UINT64_C(0x1),UINT64_C(0x0),1},
        {16,1,18,1,UINT64_C(0x1),UINT64_C(0x8000),2049},
        {16,1,31,0,UINT64_C(0x1),UINT64_C(0x8),0},
        {16,1,31,1,UINT64_C(0x1),UINT64_C(0xc),0},
        {16,1,32,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {16,1,32,1,UINT64_C(0x1),UINT64_C(0x1),1},
        {16,1,33,0,UINT64_C(0x1),UINT64_C(0x0),1},
        {16,1,33,1,UINT64_C(0x1),UINT64_C(0x8000),2049},
        {16,1,63,0,UINT64_C(0x1),UINT64_C(0x8),0},
        {16,1,63,1,UINT64_C(0x1),UINT64_C(0xc),0},
        {16,1,64,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {16,1,64,1,UINT64_C(0x1),UINT64_C(0x1),1},
        {16,1,65,0,UINT64_C(0x1),UINT64_C(0x0),1},
        {16,1,65,1,UINT64_C(0x1),UINT64_C(0x8000),2049},
        {16,1,255,0,UINT64_C(0x1),UINT64_C(0x8),0},
        {16,1,255,1,UINT64_C(0x1),UINT64_C(0xc),0},
        {16,1,0,0,UINT64_C(0x8001),UINT64_C(0x8001),2048},
        {16,1,0,1,UINT64_C(0x8001),UINT64_C(0x8001),2049},
        {16,1,1,0,UINT64_C(0x8001),UINT64_C(0x4000),2049},
        {16,1,1,1,UINT64_C(0x8001),UINT64_C(0xc000),1},
        {16,1,15,0,UINT64_C(0x8001),UINT64_C(0x5),0},
        {16,1,15,1,UINT64_C(0x8001),UINT64_C(0x7),0},
        {16,1,16,0,UINT64_C(0x8001),UINT64_C(0x2),1},
        {16,1,16,1,UINT64_C(0x8001),UINT64_C(0x3),1},
        {16,1,17,0,UINT64_C(0x8001),UINT64_C(0x8001),2048},
        {16,1,17,1,UINT64_C(0x8001),UINT64_C(0x8001),2049},
        {16,1,18,0,UINT64_C(0x8001),UINT64_C(0x4000),2049},
        {16,1,18,1,UINT64_C(0x8001),UINT64_C(0xc000),1},
        {16,1,31,0,UINT64_C(0x8001),UINT64_C(0xa),0},
        {16,1,31,1,UINT64_C(0x8001),UINT64_C(0xe),0},
        {16,1,32,0,UINT64_C(0x8001),UINT64_C(0x8001),2048},
        {16,1,32,1,UINT64_C(0x8001),UINT64_C(0x8001),2049},
        {16,1,33,0,UINT64_C(0x8001),UINT64_C(0x4000),2049},
        {16,1,33,1,UINT64_C(0x8001),UINT64_C(0xc000),1},
        {16,1,63,0,UINT64_C(0x8001),UINT64_C(0xa),0},
        {16,1,63,1,UINT64_C(0x8001),UINT64_C(0xe),0},
        {16,1,64,0,UINT64_C(0x8001),UINT64_C(0x8001),2048},
        {16,1,64,1,UINT64_C(0x8001),UINT64_C(0x8001),2049},
        {16,1,65,0,UINT64_C(0x8001),UINT64_C(0x4000),2049},
        {16,1,65,1,UINT64_C(0x8001),UINT64_C(0xc000),1},
        {16,1,255,0,UINT64_C(0x8001),UINT64_C(0xa),0},
        {16,1,255,1,UINT64_C(0x8001),UINT64_C(0xe),0},
        {16,1,0,0,UINT64_C(0xffff),UINT64_C(0xffff),0},
        {16,1,0,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,1,0,UINT64_C(0xffff),UINT64_C(0x7fff),2049},
        {16,1,1,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,15,0,UINT64_C(0xffff),UINT64_C(0xfffd),1},
        {16,1,15,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,16,0,UINT64_C(0xffff),UINT64_C(0xfffe),1},
        {16,1,16,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,17,0,UINT64_C(0xffff),UINT64_C(0xffff),0},
        {16,1,17,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,18,0,UINT64_C(0xffff),UINT64_C(0x7fff),2049},
        {16,1,18,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,31,0,UINT64_C(0xffff),UINT64_C(0xfffb),1},
        {16,1,31,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,32,0,UINT64_C(0xffff),UINT64_C(0xffff),0},
        {16,1,32,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,33,0,UINT64_C(0xffff),UINT64_C(0x7fff),2049},
        {16,1,33,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,63,0,UINT64_C(0xffff),UINT64_C(0xfffb),1},
        {16,1,63,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,64,0,UINT64_C(0xffff),UINT64_C(0xffff),0},
        {16,1,64,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,65,0,UINT64_C(0xffff),UINT64_C(0x7fff),2049},
        {16,1,65,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,255,0,UINT64_C(0xffff),UINT64_C(0xfffb),1},
        {16,1,255,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {32,0,0,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,0,1,UINT64_C(0x0),UINT64_C(0x0),2049},
        {32,0,1,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,1,1,UINT64_C(0x0),UINT64_C(0x1),0},
        {32,0,31,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,31,1,UINT64_C(0x0),UINT64_C(0x40000000),0},
        {32,0,32,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,32,1,UINT64_C(0x0),UINT64_C(0x0),2049},
        {32,0,33,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,33,1,UINT64_C(0x0),UINT64_C(0x1),0},
        {32,0,34,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,34,1,UINT64_C(0x0),UINT64_C(0x2),0},
        {32,0,63,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,63,1,UINT64_C(0x0),UINT64_C(0x40000000),0},
        {32,0,64,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,64,1,UINT64_C(0x0),UINT64_C(0x0),2049},
        {32,0,65,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,65,1,UINT64_C(0x0),UINT64_C(0x1),0},
        {32,0,255,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,255,1,UINT64_C(0x0),UINT64_C(0x40000000),0},
        {32,0,0,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {32,0,0,1,UINT64_C(0x1),UINT64_C(0x1),2049},
        {32,0,1,0,UINT64_C(0x1),UINT64_C(0x2),0},
        {32,0,1,1,UINT64_C(0x1),UINT64_C(0x3),0},
        {32,0,31,0,UINT64_C(0x1),UINT64_C(0x80000000),2048},
        {32,0,31,1,UINT64_C(0x1),UINT64_C(0xc0000000),2048},
        {32,0,32,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {32,0,32,1,UINT64_C(0x1),UINT64_C(0x1),2049},
        {32,0,33,0,UINT64_C(0x1),UINT64_C(0x2),0},
        {32,0,33,1,UINT64_C(0x1),UINT64_C(0x3),0},
        {32,0,34,0,UINT64_C(0x1),UINT64_C(0x4),0},
        {32,0,34,1,UINT64_C(0x1),UINT64_C(0x6),0},
        {32,0,63,0,UINT64_C(0x1),UINT64_C(0x80000000),2048},
        {32,0,63,1,UINT64_C(0x1),UINT64_C(0xc0000000),2048},
        {32,0,64,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {32,0,64,1,UINT64_C(0x1),UINT64_C(0x1),2049},
        {32,0,65,0,UINT64_C(0x1),UINT64_C(0x2),0},
        {32,0,65,1,UINT64_C(0x1),UINT64_C(0x3),0},
        {32,0,255,0,UINT64_C(0x1),UINT64_C(0x80000000),2048},
        {32,0,255,1,UINT64_C(0x1),UINT64_C(0xc0000000),2048},
        {32,0,0,0,UINT64_C(0x80000001),UINT64_C(0x80000001),2048},
        {32,0,0,1,UINT64_C(0x80000001),UINT64_C(0x80000001),1},
        {32,0,1,0,UINT64_C(0x80000001),UINT64_C(0x2),2049},
        {32,0,1,1,UINT64_C(0x80000001),UINT64_C(0x3),2049},
        {32,0,31,0,UINT64_C(0x80000001),UINT64_C(0xa0000000),2048},
        {32,0,31,1,UINT64_C(0x80000001),UINT64_C(0xe0000000),2048},
        {32,0,32,0,UINT64_C(0x80000001),UINT64_C(0x80000001),2048},
        {32,0,32,1,UINT64_C(0x80000001),UINT64_C(0x80000001),1},
        {32,0,33,0,UINT64_C(0x80000001),UINT64_C(0x2),2049},
        {32,0,33,1,UINT64_C(0x80000001),UINT64_C(0x3),2049},
        {32,0,34,0,UINT64_C(0x80000001),UINT64_C(0x5),0},
        {32,0,34,1,UINT64_C(0x80000001),UINT64_C(0x7),0},
        {32,0,63,0,UINT64_C(0x80000001),UINT64_C(0xa0000000),2048},
        {32,0,63,1,UINT64_C(0x80000001),UINT64_C(0xe0000000),2048},
        {32,0,64,0,UINT64_C(0x80000001),UINT64_C(0x80000001),2048},
        {32,0,64,1,UINT64_C(0x80000001),UINT64_C(0x80000001),1},
        {32,0,65,0,UINT64_C(0x80000001),UINT64_C(0x2),2049},
        {32,0,65,1,UINT64_C(0x80000001),UINT64_C(0x3),2049},
        {32,0,255,0,UINT64_C(0x80000001),UINT64_C(0xa0000000),2048},
        {32,0,255,1,UINT64_C(0x80000001),UINT64_C(0xe0000000),2048},
        {32,0,0,0,UINT64_C(0xffffffff),UINT64_C(0xffffffff),2048},
        {32,0,0,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,1,0,UINT64_C(0xffffffff),UINT64_C(0xfffffffe),1},
        {32,0,1,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,31,0,UINT64_C(0xffffffff),UINT64_C(0xbfffffff),1},
        {32,0,31,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,32,0,UINT64_C(0xffffffff),UINT64_C(0xffffffff),2048},
        {32,0,32,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,33,0,UINT64_C(0xffffffff),UINT64_C(0xfffffffe),1},
        {32,0,33,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,34,0,UINT64_C(0xffffffff),UINT64_C(0xfffffffd),1},
        {32,0,34,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,63,0,UINT64_C(0xffffffff),UINT64_C(0xbfffffff),1},
        {32,0,63,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,64,0,UINT64_C(0xffffffff),UINT64_C(0xffffffff),2048},
        {32,0,64,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,65,0,UINT64_C(0xffffffff),UINT64_C(0xfffffffe),1},
        {32,0,65,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,255,0,UINT64_C(0xffffffff),UINT64_C(0xbfffffff),1},
        {32,0,255,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,0,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,0,1,UINT64_C(0x0),UINT64_C(0x0),1},
        {32,1,1,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,1,1,UINT64_C(0x0),UINT64_C(0x80000000),2048},
        {32,1,31,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,31,1,UINT64_C(0x0),UINT64_C(0x2),0},
        {32,1,32,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,32,1,UINT64_C(0x0),UINT64_C(0x0),1},
        {32,1,33,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,33,1,UINT64_C(0x0),UINT64_C(0x80000000),2048},
        {32,1,34,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,34,1,UINT64_C(0x0),UINT64_C(0x40000000),2048},
        {32,1,63,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,63,1,UINT64_C(0x0),UINT64_C(0x2),0},
        {32,1,64,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,64,1,UINT64_C(0x0),UINT64_C(0x0),1},
        {32,1,65,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,65,1,UINT64_C(0x0),UINT64_C(0x80000000),2048},
        {32,1,255,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,255,1,UINT64_C(0x0),UINT64_C(0x2),0},
        {32,1,0,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {32,1,0,1,UINT64_C(0x1),UINT64_C(0x1),1},
        {32,1,1,0,UINT64_C(0x1),UINT64_C(0x0),1},
        {32,1,1,1,UINT64_C(0x1),UINT64_C(0x80000000),2049},
        {32,1,31,0,UINT64_C(0x1),UINT64_C(0x4),0},
        {32,1,31,1,UINT64_C(0x1),UINT64_C(0x6),0},
        {32,1,32,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {32,1,32,1,UINT64_C(0x1),UINT64_C(0x1),1},
        {32,1,33,0,UINT64_C(0x1),UINT64_C(0x0),1},
        {32,1,33,1,UINT64_C(0x1),UINT64_C(0x80000000),2049},
        {32,1,34,0,UINT64_C(0x1),UINT64_C(0x80000000),2048},
        {32,1,34,1,UINT64_C(0x1),UINT64_C(0xc0000000),0},
        {32,1,63,0,UINT64_C(0x1),UINT64_C(0x4),0},
        {32,1,63,1,UINT64_C(0x1),UINT64_C(0x6),0},
        {32,1,64,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {32,1,64,1,UINT64_C(0x1),UINT64_C(0x1),1},
        {32,1,65,0,UINT64_C(0x1),UINT64_C(0x0),1},
        {32,1,65,1,UINT64_C(0x1),UINT64_C(0x80000000),2049},
        {32,1,255,0,UINT64_C(0x1),UINT64_C(0x4),0},
        {32,1,255,1,UINT64_C(0x1),UINT64_C(0x6),0},
        {32,1,0,0,UINT64_C(0x80000001),UINT64_C(0x80000001),2048},
        {32,1,0,1,UINT64_C(0x80000001),UINT64_C(0x80000001),2049},
        {32,1,1,0,UINT64_C(0x80000001),UINT64_C(0x40000000),2049},
        {32,1,1,1,UINT64_C(0x80000001),UINT64_C(0xc0000000),1},
        {32,1,31,0,UINT64_C(0x80000001),UINT64_C(0x5),0},
        {32,1,31,1,UINT64_C(0x80000001),UINT64_C(0x7),0},
        {32,1,32,0,UINT64_C(0x80000001),UINT64_C(0x80000001),2048},
        {32,1,32,1,UINT64_C(0x80000001),UINT64_C(0x80000001),2049},
        {32,1,33,0,UINT64_C(0x80000001),UINT64_C(0x40000000),2049},
        {32,1,33,1,UINT64_C(0x80000001),UINT64_C(0xc0000000),1},
        {32,1,34,0,UINT64_C(0x80000001),UINT64_C(0xa0000000),2048},
        {32,1,34,1,UINT64_C(0x80000001),UINT64_C(0xe0000000),0},
        {32,1,63,0,UINT64_C(0x80000001),UINT64_C(0x5),0},
        {32,1,63,1,UINT64_C(0x80000001),UINT64_C(0x7),0},
        {32,1,64,0,UINT64_C(0x80000001),UINT64_C(0x80000001),2048},
        {32,1,64,1,UINT64_C(0x80000001),UINT64_C(0x80000001),2049},
        {32,1,65,0,UINT64_C(0x80000001),UINT64_C(0x40000000),2049},
        {32,1,65,1,UINT64_C(0x80000001),UINT64_C(0xc0000000),1},
        {32,1,255,0,UINT64_C(0x80000001),UINT64_C(0x5),0},
        {32,1,255,1,UINT64_C(0x80000001),UINT64_C(0x7),0},
        {32,1,0,0,UINT64_C(0xffffffff),UINT64_C(0xffffffff),0},
        {32,1,0,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,1,0,UINT64_C(0xffffffff),UINT64_C(0x7fffffff),2049},
        {32,1,1,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,31,0,UINT64_C(0xffffffff),UINT64_C(0xfffffffd),1},
        {32,1,31,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,32,0,UINT64_C(0xffffffff),UINT64_C(0xffffffff),0},
        {32,1,32,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,33,0,UINT64_C(0xffffffff),UINT64_C(0x7fffffff),2049},
        {32,1,33,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,34,0,UINT64_C(0xffffffff),UINT64_C(0xbfffffff),2049},
        {32,1,34,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,63,0,UINT64_C(0xffffffff),UINT64_C(0xfffffffd),1},
        {32,1,63,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,64,0,UINT64_C(0xffffffff),UINT64_C(0xffffffff),0},
        {32,1,64,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,65,0,UINT64_C(0xffffffff),UINT64_C(0x7fffffff),2049},
        {32,1,65,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,255,0,UINT64_C(0xffffffff),UINT64_C(0xfffffffd),1},
        {32,1,255,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {64,0,0,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,0,1,UINT64_C(0x0),UINT64_C(0x0),2049},
        {64,0,1,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,1,1,UINT64_C(0x0),UINT64_C(0x1),0},
        {64,0,63,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,63,1,UINT64_C(0x0),UINT64_C(0x4000000000000000),0},
        {64,0,64,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,64,1,UINT64_C(0x0),UINT64_C(0x0),2049},
        {64,0,65,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,65,1,UINT64_C(0x0),UINT64_C(0x1),0},
        {64,0,66,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,66,1,UINT64_C(0x0),UINT64_C(0x2),0},
        {64,0,31,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,31,1,UINT64_C(0x0),UINT64_C(0x40000000),0},
        {64,0,32,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,32,1,UINT64_C(0x0),UINT64_C(0x80000000),0},
        {64,0,33,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,33,1,UINT64_C(0x0),UINT64_C(0x100000000),0},
        {64,0,255,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,255,1,UINT64_C(0x0),UINT64_C(0x4000000000000000),0},
        {64,0,0,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {64,0,0,1,UINT64_C(0x1),UINT64_C(0x1),2049},
        {64,0,1,0,UINT64_C(0x1),UINT64_C(0x2),0},
        {64,0,1,1,UINT64_C(0x1),UINT64_C(0x3),0},
        {64,0,63,0,UINT64_C(0x1),UINT64_C(0x8000000000000000),2048},
        {64,0,63,1,UINT64_C(0x1),UINT64_C(0xc000000000000000),2048},
        {64,0,64,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {64,0,64,1,UINT64_C(0x1),UINT64_C(0x1),2049},
        {64,0,65,0,UINT64_C(0x1),UINT64_C(0x2),0},
        {64,0,65,1,UINT64_C(0x1),UINT64_C(0x3),0},
        {64,0,66,0,UINT64_C(0x1),UINT64_C(0x4),0},
        {64,0,66,1,UINT64_C(0x1),UINT64_C(0x6),0},
        {64,0,31,0,UINT64_C(0x1),UINT64_C(0x80000000),0},
        {64,0,31,1,UINT64_C(0x1),UINT64_C(0xc0000000),0},
        {64,0,32,0,UINT64_C(0x1),UINT64_C(0x100000000),0},
        {64,0,32,1,UINT64_C(0x1),UINT64_C(0x180000000),0},
        {64,0,33,0,UINT64_C(0x1),UINT64_C(0x200000000),0},
        {64,0,33,1,UINT64_C(0x1),UINT64_C(0x300000000),0},
        {64,0,255,0,UINT64_C(0x1),UINT64_C(0x8000000000000000),2048},
        {64,0,255,1,UINT64_C(0x1),UINT64_C(0xc000000000000000),2048},
        {64,0,0,0,UINT64_C(0x8000000000000001),UINT64_C(0x8000000000000001),2048},
        {64,0,0,1,UINT64_C(0x8000000000000001),UINT64_C(0x8000000000000001),1},
        {64,0,1,0,UINT64_C(0x8000000000000001),UINT64_C(0x2),2049},
        {64,0,1,1,UINT64_C(0x8000000000000001),UINT64_C(0x3),2049},
        {64,0,63,0,UINT64_C(0x8000000000000001),UINT64_C(0xa000000000000000),2048},
        {64,0,63,1,UINT64_C(0x8000000000000001),UINT64_C(0xe000000000000000),2048},
        {64,0,64,0,UINT64_C(0x8000000000000001),UINT64_C(0x8000000000000001),2048},
        {64,0,64,1,UINT64_C(0x8000000000000001),UINT64_C(0x8000000000000001),1},
        {64,0,65,0,UINT64_C(0x8000000000000001),UINT64_C(0x2),2049},
        {64,0,65,1,UINT64_C(0x8000000000000001),UINT64_C(0x3),2049},
        {64,0,66,0,UINT64_C(0x8000000000000001),UINT64_C(0x5),0},
        {64,0,66,1,UINT64_C(0x8000000000000001),UINT64_C(0x7),0},
        {64,0,31,0,UINT64_C(0x8000000000000001),UINT64_C(0xa0000000),0},
        {64,0,31,1,UINT64_C(0x8000000000000001),UINT64_C(0xe0000000),0},
        {64,0,32,0,UINT64_C(0x8000000000000001),UINT64_C(0x140000000),0},
        {64,0,32,1,UINT64_C(0x8000000000000001),UINT64_C(0x1c0000000),0},
        {64,0,33,0,UINT64_C(0x8000000000000001),UINT64_C(0x280000000),0},
        {64,0,33,1,UINT64_C(0x8000000000000001),UINT64_C(0x380000000),0},
        {64,0,255,0,UINT64_C(0x8000000000000001),UINT64_C(0xa000000000000000),2048},
        {64,0,255,1,UINT64_C(0x8000000000000001),UINT64_C(0xe000000000000000),2048},
        {64,0,0,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),2048},
        {64,0,0,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,1,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xfffffffffffffffe),1},
        {64,0,1,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,63,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xbfffffffffffffff),1},
        {64,0,63,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,64,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),2048},
        {64,0,64,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,65,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xfffffffffffffffe),1},
        {64,0,65,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,66,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xfffffffffffffffd),1},
        {64,0,66,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,31,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffbfffffff),1},
        {64,0,31,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,32,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffff7fffffff),1},
        {64,0,32,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,33,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xfffffffeffffffff),1},
        {64,0,33,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,255,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xbfffffffffffffff),1},
        {64,0,255,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,0,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,0,1,UINT64_C(0x0),UINT64_C(0x0),1},
        {64,1,1,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,1,1,UINT64_C(0x0),UINT64_C(0x8000000000000000),2048},
        {64,1,63,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,63,1,UINT64_C(0x0),UINT64_C(0x2),0},
        {64,1,64,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,64,1,UINT64_C(0x0),UINT64_C(0x0),1},
        {64,1,65,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,65,1,UINT64_C(0x0),UINT64_C(0x8000000000000000),2048},
        {64,1,66,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,66,1,UINT64_C(0x0),UINT64_C(0x4000000000000000),2048},
        {64,1,31,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,31,1,UINT64_C(0x0),UINT64_C(0x200000000),0},
        {64,1,32,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,32,1,UINT64_C(0x0),UINT64_C(0x100000000),0},
        {64,1,33,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,33,1,UINT64_C(0x0),UINT64_C(0x80000000),0},
        {64,1,255,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,255,1,UINT64_C(0x0),UINT64_C(0x2),0},
        {64,1,0,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {64,1,0,1,UINT64_C(0x1),UINT64_C(0x1),1},
        {64,1,1,0,UINT64_C(0x1),UINT64_C(0x0),1},
        {64,1,1,1,UINT64_C(0x1),UINT64_C(0x8000000000000000),2049},
        {64,1,63,0,UINT64_C(0x1),UINT64_C(0x4),0},
        {64,1,63,1,UINT64_C(0x1),UINT64_C(0x6),0},
        {64,1,64,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {64,1,64,1,UINT64_C(0x1),UINT64_C(0x1),1},
        {64,1,65,0,UINT64_C(0x1),UINT64_C(0x0),1},
        {64,1,65,1,UINT64_C(0x1),UINT64_C(0x8000000000000000),2049},
        {64,1,66,0,UINT64_C(0x1),UINT64_C(0x8000000000000000),2048},
        {64,1,66,1,UINT64_C(0x1),UINT64_C(0xc000000000000000),0},
        {64,1,31,0,UINT64_C(0x1),UINT64_C(0x400000000),0},
        {64,1,31,1,UINT64_C(0x1),UINT64_C(0x600000000),0},
        {64,1,32,0,UINT64_C(0x1),UINT64_C(0x200000000),0},
        {64,1,32,1,UINT64_C(0x1),UINT64_C(0x300000000),0},
        {64,1,33,0,UINT64_C(0x1),UINT64_C(0x100000000),0},
        {64,1,33,1,UINT64_C(0x1),UINT64_C(0x180000000),0},
        {64,1,255,0,UINT64_C(0x1),UINT64_C(0x4),0},
        {64,1,255,1,UINT64_C(0x1),UINT64_C(0x6),0},
        {64,1,0,0,UINT64_C(0x8000000000000001),UINT64_C(0x8000000000000001),2048},
        {64,1,0,1,UINT64_C(0x8000000000000001),UINT64_C(0x8000000000000001),2049},
        {64,1,1,0,UINT64_C(0x8000000000000001),UINT64_C(0x4000000000000000),2049},
        {64,1,1,1,UINT64_C(0x8000000000000001),UINT64_C(0xc000000000000000),1},
        {64,1,63,0,UINT64_C(0x8000000000000001),UINT64_C(0x5),0},
        {64,1,63,1,UINT64_C(0x8000000000000001),UINT64_C(0x7),0},
        {64,1,64,0,UINT64_C(0x8000000000000001),UINT64_C(0x8000000000000001),2048},
        {64,1,64,1,UINT64_C(0x8000000000000001),UINT64_C(0x8000000000000001),2049},
        {64,1,65,0,UINT64_C(0x8000000000000001),UINT64_C(0x4000000000000000),2049},
        {64,1,65,1,UINT64_C(0x8000000000000001),UINT64_C(0xc000000000000000),1},
        {64,1,66,0,UINT64_C(0x8000000000000001),UINT64_C(0xa000000000000000),2048},
        {64,1,66,1,UINT64_C(0x8000000000000001),UINT64_C(0xe000000000000000),0},
        {64,1,31,0,UINT64_C(0x8000000000000001),UINT64_C(0x500000000),0},
        {64,1,31,1,UINT64_C(0x8000000000000001),UINT64_C(0x700000000),0},
        {64,1,32,0,UINT64_C(0x8000000000000001),UINT64_C(0x280000000),0},
        {64,1,32,1,UINT64_C(0x8000000000000001),UINT64_C(0x380000000),0},
        {64,1,33,0,UINT64_C(0x8000000000000001),UINT64_C(0x140000000),0},
        {64,1,33,1,UINT64_C(0x8000000000000001),UINT64_C(0x1c0000000),0},
        {64,1,255,0,UINT64_C(0x8000000000000001),UINT64_C(0x5),0},
        {64,1,255,1,UINT64_C(0x8000000000000001),UINT64_C(0x7),0},
        {64,1,0,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),0},
        {64,1,0,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,1,0,UINT64_C(0xffffffffffffffff),UINT64_C(0x7fffffffffffffff),2049},
        {64,1,1,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,63,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xfffffffffffffffd),1},
        {64,1,63,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,64,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),0},
        {64,1,64,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,65,0,UINT64_C(0xffffffffffffffff),UINT64_C(0x7fffffffffffffff),2049},
        {64,1,65,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,66,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xbfffffffffffffff),2049},
        {64,1,66,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,31,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xfffffffdffffffff),1},
        {64,1,31,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,32,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xfffffffeffffffff),1},
        {64,1,32,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,33,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffff7fffffff),1},
        {64,1,33,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,255,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xfffffffffffffffd),1},
        {64,1,255,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
    };
    for (size_t i=0;i<sizeof cases/sizeof cases[0];++i) for (unsigned form=0;form<3;++form)
    for (unsigned high=0;high<(cases[i].width==8?2u:1u);++high) {
        if (form==1 && cases[i].count!=1) continue;
        const unsigned w=cases[i].width,lane=high?8:0,reg=high?0:9;
        const unsigned count=cases[i].count&(w==64?63:31), effective=count%(w+1);
        const uint64_t mask=(UINT64_MAX>>(64-w))<<lane;
        const uint64_t upper=UINT64_C(0x123456789abcdef0)&~mask;
        Fixture fixture;
        init_fixture(&fixture);
        uint8_t code[6]; size_t n=0;
        if (w==16) code[n++]=0x66;
        if (!high) code[n++]=w==64?0x49:0x41;
        code[n++]=(uint8_t)((form==0?0xc0:form==1?0xd0:0xd2)+(w!=8));
        code[n++]=(uint8_t)(0xc0|((cases[i].right+2)<<3)|(high?4u:1u));
        if (form==0) code[n++]=(uint8_t)cases[i].count;
        memcpy(fixture.code[0],code,n);
        SkrX64Lapic lapic={0};
        assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
        const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
        const uint64_t fixed=SKR_X64_INTERRUPT_RFLAGS_FIXED|UINT64_C(0x4d4);
        /* Include undefined CF on zero effective count, without reading it. */
        const uint64_t incoming_defined=(!effective && !cases[i].carry)?
            SKR_X64_SYSTEM_DEFINED_FLAGS&~CMP_CF:SKR_X64_SYSTEM_DEFINED_FLAGS;
        SkrX64SystemState state={.rip=CODE_VA,.rflags=fixed|UINT64_C(0x800)|cases[i].carry,
             .defined_flags=incoming_defined};
        state.registers[1]=UINT64_C(0xabcdef1234567800)|cases[i].count;
        state.registers[reg]=upper|(cases[i].old<<lane);
        SkrX64SystemState initial=state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
               n,&state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+n && !result.memory_width);
        initial.registers[reg]=(w>=32?0:upper)|(cases[i].value<<lane);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        const uint64_t flags=!effective?(UINT64_C(0x800)|cases[i].carry):
            cases[i].flags&(count==1?UINT64_C(0x801):1);
        const uint64_t defined=!effective?incoming_defined:count>1?
            SKR_X64_SYSTEM_DEFINED_FLAGS&~CMP_OF:SKR_X64_SYSTEM_DEFINED_FLAGS;
        assert(state.rflags==(fixed|flags) && state.defined_flags==defined);
        assert(!leaf_ad(&fixture,DATA_VA) && !result.mmio_accesses);
        if (mode==SKR_X64_RUN_NATIVE) assert(result.native_blocks==1);
    }
}

static void verify_system_rotate_family(SkrX64RunMode mode) {
    const struct { unsigned width, right, count; uint64_t old, value, flags; } cases[] = {
        {8,0,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,1,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,7,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,8,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,9,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,31,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,32,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,33,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,63,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,64,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,65,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,255,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,0,UINT64_C(0x1),UINT64_C(0x1),2049},
        {8,0,1,UINT64_C(0x1),UINT64_C(0x2),0},
        {8,0,7,UINT64_C(0x1),UINT64_C(0x80),2048},
        {8,0,8,UINT64_C(0x1),UINT64_C(0x1),2049},
        {8,0,9,UINT64_C(0x1),UINT64_C(0x2),0},
        {8,0,31,UINT64_C(0x1),UINT64_C(0x80),2048},
        {8,0,32,UINT64_C(0x1),UINT64_C(0x1),2049},
        {8,0,33,UINT64_C(0x1),UINT64_C(0x2),0},
        {8,0,63,UINT64_C(0x1),UINT64_C(0x80),2048},
        {8,0,64,UINT64_C(0x1),UINT64_C(0x1),2049},
        {8,0,65,UINT64_C(0x1),UINT64_C(0x2),0},
        {8,0,255,UINT64_C(0x1),UINT64_C(0x80),2048},
        {8,0,0,UINT64_C(0x81),UINT64_C(0x81),1},
        {8,0,1,UINT64_C(0x81),UINT64_C(0x3),2049},
        {8,0,7,UINT64_C(0x81),UINT64_C(0xc0),2048},
        {8,0,8,UINT64_C(0x81),UINT64_C(0x81),1},
        {8,0,9,UINT64_C(0x81),UINT64_C(0x3),2049},
        {8,0,31,UINT64_C(0x81),UINT64_C(0xc0),2048},
        {8,0,32,UINT64_C(0x81),UINT64_C(0x81),1},
        {8,0,33,UINT64_C(0x81),UINT64_C(0x3),2049},
        {8,0,63,UINT64_C(0x81),UINT64_C(0xc0),2048},
        {8,0,64,UINT64_C(0x81),UINT64_C(0x81),1},
        {8,0,65,UINT64_C(0x81),UINT64_C(0x3),2049},
        {8,0,255,UINT64_C(0x81),UINT64_C(0xc0),2048},
        {8,0,0,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,7,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,8,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,9,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,31,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,32,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,33,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,63,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,64,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,65,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,0,255,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,1,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,7,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,8,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,9,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,31,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,32,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,33,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,63,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,64,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,65,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,255,UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {8,1,1,UINT64_C(0x1),UINT64_C(0x80),2049},
        {8,1,7,UINT64_C(0x1),UINT64_C(0x2),0},
        {8,1,8,UINT64_C(0x1),UINT64_C(0x1),0},
        {8,1,9,UINT64_C(0x1),UINT64_C(0x80),2049},
        {8,1,31,UINT64_C(0x1),UINT64_C(0x2),0},
        {8,1,32,UINT64_C(0x1),UINT64_C(0x1),0},
        {8,1,33,UINT64_C(0x1),UINT64_C(0x80),2049},
        {8,1,63,UINT64_C(0x1),UINT64_C(0x2),0},
        {8,1,64,UINT64_C(0x1),UINT64_C(0x1),0},
        {8,1,65,UINT64_C(0x1),UINT64_C(0x80),2049},
        {8,1,255,UINT64_C(0x1),UINT64_C(0x2),0},
        {8,1,0,UINT64_C(0x81),UINT64_C(0x81),2049},
        {8,1,1,UINT64_C(0x81),UINT64_C(0xc0),1},
        {8,1,7,UINT64_C(0x81),UINT64_C(0x3),0},
        {8,1,8,UINT64_C(0x81),UINT64_C(0x81),2049},
        {8,1,9,UINT64_C(0x81),UINT64_C(0xc0),1},
        {8,1,31,UINT64_C(0x81),UINT64_C(0x3),0},
        {8,1,32,UINT64_C(0x81),UINT64_C(0x81),2049},
        {8,1,33,UINT64_C(0x81),UINT64_C(0xc0),1},
        {8,1,63,UINT64_C(0x81),UINT64_C(0x3),0},
        {8,1,64,UINT64_C(0x81),UINT64_C(0x81),2049},
        {8,1,65,UINT64_C(0x81),UINT64_C(0xc0),1},
        {8,1,255,UINT64_C(0x81),UINT64_C(0x3),0},
        {8,1,0,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,1,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,7,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,8,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,9,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,31,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,32,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,33,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,63,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,64,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,65,UINT64_C(0xff),UINT64_C(0xff),1},
        {8,1,255,UINT64_C(0xff),UINT64_C(0xff),1},
        {16,0,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,1,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,15,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,16,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,17,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,31,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,32,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,33,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,63,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,64,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,65,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,255,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,0,UINT64_C(0x1),UINT64_C(0x1),2049},
        {16,0,1,UINT64_C(0x1),UINT64_C(0x2),0},
        {16,0,15,UINT64_C(0x1),UINT64_C(0x8000),2048},
        {16,0,16,UINT64_C(0x1),UINT64_C(0x1),2049},
        {16,0,17,UINT64_C(0x1),UINT64_C(0x2),0},
        {16,0,31,UINT64_C(0x1),UINT64_C(0x8000),2048},
        {16,0,32,UINT64_C(0x1),UINT64_C(0x1),2049},
        {16,0,33,UINT64_C(0x1),UINT64_C(0x2),0},
        {16,0,63,UINT64_C(0x1),UINT64_C(0x8000),2048},
        {16,0,64,UINT64_C(0x1),UINT64_C(0x1),2049},
        {16,0,65,UINT64_C(0x1),UINT64_C(0x2),0},
        {16,0,255,UINT64_C(0x1),UINT64_C(0x8000),2048},
        {16,0,0,UINT64_C(0x8001),UINT64_C(0x8001),1},
        {16,0,1,UINT64_C(0x8001),UINT64_C(0x3),2049},
        {16,0,15,UINT64_C(0x8001),UINT64_C(0xc000),2048},
        {16,0,16,UINT64_C(0x8001),UINT64_C(0x8001),1},
        {16,0,17,UINT64_C(0x8001),UINT64_C(0x3),2049},
        {16,0,31,UINT64_C(0x8001),UINT64_C(0xc000),2048},
        {16,0,32,UINT64_C(0x8001),UINT64_C(0x8001),1},
        {16,0,33,UINT64_C(0x8001),UINT64_C(0x3),2049},
        {16,0,63,UINT64_C(0x8001),UINT64_C(0xc000),2048},
        {16,0,64,UINT64_C(0x8001),UINT64_C(0x8001),1},
        {16,0,65,UINT64_C(0x8001),UINT64_C(0x3),2049},
        {16,0,255,UINT64_C(0x8001),UINT64_C(0xc000),2048},
        {16,0,0,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,15,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,16,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,17,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,31,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,32,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,33,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,63,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,64,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,65,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,0,255,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,1,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,15,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,16,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,17,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,31,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,32,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,33,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,63,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,64,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,65,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,255,UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {16,1,1,UINT64_C(0x1),UINT64_C(0x8000),2049},
        {16,1,15,UINT64_C(0x1),UINT64_C(0x2),0},
        {16,1,16,UINT64_C(0x1),UINT64_C(0x1),0},
        {16,1,17,UINT64_C(0x1),UINT64_C(0x8000),2049},
        {16,1,31,UINT64_C(0x1),UINT64_C(0x2),0},
        {16,1,32,UINT64_C(0x1),UINT64_C(0x1),0},
        {16,1,33,UINT64_C(0x1),UINT64_C(0x8000),2049},
        {16,1,63,UINT64_C(0x1),UINT64_C(0x2),0},
        {16,1,64,UINT64_C(0x1),UINT64_C(0x1),0},
        {16,1,65,UINT64_C(0x1),UINT64_C(0x8000),2049},
        {16,1,255,UINT64_C(0x1),UINT64_C(0x2),0},
        {16,1,0,UINT64_C(0x8001),UINT64_C(0x8001),2049},
        {16,1,1,UINT64_C(0x8001),UINT64_C(0xc000),1},
        {16,1,15,UINT64_C(0x8001),UINT64_C(0x3),0},
        {16,1,16,UINT64_C(0x8001),UINT64_C(0x8001),2049},
        {16,1,17,UINT64_C(0x8001),UINT64_C(0xc000),1},
        {16,1,31,UINT64_C(0x8001),UINT64_C(0x3),0},
        {16,1,32,UINT64_C(0x8001),UINT64_C(0x8001),2049},
        {16,1,33,UINT64_C(0x8001),UINT64_C(0xc000),1},
        {16,1,63,UINT64_C(0x8001),UINT64_C(0x3),0},
        {16,1,64,UINT64_C(0x8001),UINT64_C(0x8001),2049},
        {16,1,65,UINT64_C(0x8001),UINT64_C(0xc000),1},
        {16,1,255,UINT64_C(0x8001),UINT64_C(0x3),0},
        {16,1,0,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,1,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,15,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,16,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,17,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,31,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,32,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,33,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,63,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,64,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,65,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {16,1,255,UINT64_C(0xffff),UINT64_C(0xffff),1},
        {32,0,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,1,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,31,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,32,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,33,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,63,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,64,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,65,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,255,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,0,UINT64_C(0x1),UINT64_C(0x1),2049},
        {32,0,1,UINT64_C(0x1),UINT64_C(0x2),0},
        {32,0,31,UINT64_C(0x1),UINT64_C(0x80000000),2048},
        {32,0,32,UINT64_C(0x1),UINT64_C(0x1),2049},
        {32,0,33,UINT64_C(0x1),UINT64_C(0x2),0},
        {32,0,63,UINT64_C(0x1),UINT64_C(0x80000000),2048},
        {32,0,64,UINT64_C(0x1),UINT64_C(0x1),2049},
        {32,0,65,UINT64_C(0x1),UINT64_C(0x2),0},
        {32,0,255,UINT64_C(0x1),UINT64_C(0x80000000),2048},
        {32,0,0,UINT64_C(0x80000001),UINT64_C(0x80000001),1},
        {32,0,1,UINT64_C(0x80000001),UINT64_C(0x3),2049},
        {32,0,31,UINT64_C(0x80000001),UINT64_C(0xc0000000),2048},
        {32,0,32,UINT64_C(0x80000001),UINT64_C(0x80000001),1},
        {32,0,33,UINT64_C(0x80000001),UINT64_C(0x3),2049},
        {32,0,63,UINT64_C(0x80000001),UINT64_C(0xc0000000),2048},
        {32,0,64,UINT64_C(0x80000001),UINT64_C(0x80000001),1},
        {32,0,65,UINT64_C(0x80000001),UINT64_C(0x3),2049},
        {32,0,255,UINT64_C(0x80000001),UINT64_C(0xc0000000),2048},
        {32,0,0,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,31,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,32,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,33,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,63,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,64,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,65,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,0,255,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,1,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,31,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,32,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,33,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,63,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,64,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,65,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,255,UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {32,1,1,UINT64_C(0x1),UINT64_C(0x80000000),2049},
        {32,1,31,UINT64_C(0x1),UINT64_C(0x2),0},
        {32,1,32,UINT64_C(0x1),UINT64_C(0x1),0},
        {32,1,33,UINT64_C(0x1),UINT64_C(0x80000000),2049},
        {32,1,63,UINT64_C(0x1),UINT64_C(0x2),0},
        {32,1,64,UINT64_C(0x1),UINT64_C(0x1),0},
        {32,1,65,UINT64_C(0x1),UINT64_C(0x80000000),2049},
        {32,1,255,UINT64_C(0x1),UINT64_C(0x2),0},
        {32,1,0,UINT64_C(0x80000001),UINT64_C(0x80000001),2049},
        {32,1,1,UINT64_C(0x80000001),UINT64_C(0xc0000000),1},
        {32,1,31,UINT64_C(0x80000001),UINT64_C(0x3),0},
        {32,1,32,UINT64_C(0x80000001),UINT64_C(0x80000001),2049},
        {32,1,33,UINT64_C(0x80000001),UINT64_C(0xc0000000),1},
        {32,1,63,UINT64_C(0x80000001),UINT64_C(0x3),0},
        {32,1,64,UINT64_C(0x80000001),UINT64_C(0x80000001),2049},
        {32,1,65,UINT64_C(0x80000001),UINT64_C(0xc0000000),1},
        {32,1,255,UINT64_C(0x80000001),UINT64_C(0x3),0},
        {32,1,0,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,31,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,32,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,33,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,63,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,64,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,65,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {32,1,255,UINT64_C(0xffffffff),UINT64_C(0xffffffff),1},
        {64,0,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,1,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,63,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,64,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,65,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,31,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,32,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,33,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,255,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,0,UINT64_C(0x1),UINT64_C(0x1),2049},
        {64,0,1,UINT64_C(0x1),UINT64_C(0x2),0},
        {64,0,63,UINT64_C(0x1),UINT64_C(0x8000000000000000),2048},
        {64,0,64,UINT64_C(0x1),UINT64_C(0x1),2049},
        {64,0,65,UINT64_C(0x1),UINT64_C(0x2),0},
        {64,0,31,UINT64_C(0x1),UINT64_C(0x80000000),0},
        {64,0,32,UINT64_C(0x1),UINT64_C(0x100000000),0},
        {64,0,33,UINT64_C(0x1),UINT64_C(0x200000000),0},
        {64,0,255,UINT64_C(0x1),UINT64_C(0x8000000000000000),2048},
        {64,0,0,UINT64_C(0x8000000000000001),UINT64_C(0x8000000000000001),1},
        {64,0,1,UINT64_C(0x8000000000000001),UINT64_C(0x3),2049},
        {64,0,63,UINT64_C(0x8000000000000001),UINT64_C(0xc000000000000000),2048},
        {64,0,64,UINT64_C(0x8000000000000001),UINT64_C(0x8000000000000001),1},
        {64,0,65,UINT64_C(0x8000000000000001),UINT64_C(0x3),2049},
        {64,0,31,UINT64_C(0x8000000000000001),UINT64_C(0xc0000000),0},
        {64,0,32,UINT64_C(0x8000000000000001),UINT64_C(0x180000000),0},
        {64,0,33,UINT64_C(0x8000000000000001),UINT64_C(0x300000000),0},
        {64,0,255,UINT64_C(0x8000000000000001),UINT64_C(0xc000000000000000),2048},
        {64,0,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,63,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,64,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,65,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,31,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,32,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,33,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,0,255,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,0,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,1,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,63,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,64,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,65,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,31,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,32,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,33,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,255,UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,0,UINT64_C(0x1),UINT64_C(0x1),0},
        {64,1,1,UINT64_C(0x1),UINT64_C(0x8000000000000000),2049},
        {64,1,63,UINT64_C(0x1),UINT64_C(0x2),0},
        {64,1,64,UINT64_C(0x1),UINT64_C(0x1),0},
        {64,1,65,UINT64_C(0x1),UINT64_C(0x8000000000000000),2049},
        {64,1,31,UINT64_C(0x1),UINT64_C(0x200000000),0},
        {64,1,32,UINT64_C(0x1),UINT64_C(0x100000000),0},
        {64,1,33,UINT64_C(0x1),UINT64_C(0x80000000),0},
        {64,1,255,UINT64_C(0x1),UINT64_C(0x2),0},
        {64,1,0,UINT64_C(0x8000000000000001),UINT64_C(0x8000000000000001),2049},
        {64,1,1,UINT64_C(0x8000000000000001),UINT64_C(0xc000000000000000),1},
        {64,1,63,UINT64_C(0x8000000000000001),UINT64_C(0x3),0},
        {64,1,64,UINT64_C(0x8000000000000001),UINT64_C(0x8000000000000001),2049},
        {64,1,65,UINT64_C(0x8000000000000001),UINT64_C(0xc000000000000000),1},
        {64,1,31,UINT64_C(0x8000000000000001),UINT64_C(0x300000000),0},
        {64,1,32,UINT64_C(0x8000000000000001),UINT64_C(0x180000000),0},
        {64,1,33,UINT64_C(0x8000000000000001),UINT64_C(0xc0000000),0},
        {64,1,255,UINT64_C(0x8000000000000001),UINT64_C(0x3),0},
        {64,1,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,63,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,64,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,65,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,31,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,32,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,33,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
        {64,1,255,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),1},
    };
    for (size_t i=0;i<sizeof cases/sizeof cases[0];++i) for (unsigned form=0;form<3;++form)
    for (unsigned high=0;high<(cases[i].width==8?2u:1u);++high) {
        if (form==1 && cases[i].count!=1) continue;
        const unsigned w=cases[i].width,lane=high?8:0,reg=high?0:9;
        const unsigned count=cases[i].count&(w==64?63:31);
        const uint64_t mask=(UINT64_MAX>>(64-w))<<lane;
        const uint64_t upper=UINT64_C(0x123456789abcdef0)&~mask;
        Fixture fixture;
        init_fixture(&fixture);
        uint8_t code[6]; size_t n=0;
        if (w==16) code[n++]=0x66;
        if (!high) code[n++]=w==64?0x49:0x41;
        code[n++]=(uint8_t)((form==0?0xc0:form==1?0xd0:0xd2)+(w!=8));
        code[n++]=(uint8_t)(0xc0|(cases[i].right<<3)|(high?4u:1u));
        if (form==0) code[n++]=(uint8_t)cases[i].count;
        memcpy(fixture.code[0],code,n);
        SkrX64Lapic lapic={0};
        assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
        const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
        const uint64_t fixed=SKR_X64_INTERRUPT_RFLAGS_FIXED|UINT64_C(0x4d4);
        SkrX64SystemState state={.rip=CODE_VA,.rflags=fixed|UINT64_C(0x801),
             .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS};
        state.registers[1]=UINT64_C(0xabcdef1234567800)|cases[i].count;
        state.registers[reg]=upper|(cases[i].old<<lane);
        SkrX64SystemState initial=state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
               n,&state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+n && !result.memory_width);
        initial.registers[reg]=(w>=32?0:upper)|(cases[i].value<<lane);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        const uint64_t flags=!count?UINT64_C(0x801):cases[i].flags&(count==1?UINT64_C(0x801):1);
        const uint64_t defined=count>1?SKR_X64_SYSTEM_DEFINED_FLAGS&~CMP_OF:SKR_X64_SYSTEM_DEFINED_FLAGS;
        assert(state.rflags==(fixed|flags) && state.defined_flags==defined);
        assert(!leaf_ad(&fixture,DATA_VA) && !result.mmio_accesses);
        if (mode==SKR_X64_RUN_NATIVE) assert(result.native_blocks==1);
    }
}

static void verify_system_register_rotate_immediate(SkrX64RunMode mode) {
    const uint64_t upper = UINT64_C(0xffeeddcc45670000);
    const uint64_t wide = UINT64_C(0xffeeddcc80000001);
    const uint64_t sign64 = UINT64_C(0x8000000000000001);
    const uint64_t preserved_flags = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                                     UINT64_C(0x4d4);
    const uint64_t defined_rotate = CMP_CF | CMP_OF;
    const uint64_t preserved_defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~defined_rotate;
    const struct {
        uint8_t bytes[5];
        unsigned length, dest;
        uint64_t prior, value, flags, defined;
    } cases[] = {
        {{0x66, 0xc1, 0xc0, 0x08}, 4, 0, upper | 0x3030, upper | 0x3030, 0x000, CMP_CF}, /* Linux */
        {{0x66, 0x41, 0xc1, 0xc0, 0x08}, 5, 8, upper | 0x01a5, upper | 0xa501, 0x001, CMP_CF},
        {{0x66, 0xc1, 0xc0, 0x00}, 4, 0, upper | 0x8001, upper | 0x8001, 0x801, 0},
        {{0x66, 0xc1, 0xc0, 0x01}, 4, 0, upper | 0x8001, upper | 0x0003, 0x801, defined_rotate},
        {{0x66, 0xc1, 0xc0, 0x01}, 4, 0, upper | 0xc001, upper | 0x8003, 0x001, defined_rotate},
        {{0x66, 0xc1, 0xc0, 0x10}, 4, 0, upper | 0x8001, upper | 0x8001, 0x001, CMP_CF},
        {{0x66, 0xc1, 0xc0, 0x10}, 4, 0, upper | 0x8000, upper | 0x8000, 0x000, CMP_CF},
        {{0x66, 0xc1, 0xc0, 0x11}, 4, 0, upper | 0x8001, upper | 0x0003, 0x001, CMP_CF},
        {{0x66, 0xc1, 0xc0, 0x20}, 4, 0, upper | 0x8001, upper | 0x8001, 0x801, 0},
        {{0x66, 0xc1, 0xc0, 0x21}, 4, 0, upper | 0x8001, upper | 0x0003, 0x801, defined_rotate},
        {{0x66, 0xc1, 0xc0, 0xff}, 4, 0, upper | 0x8001, upper | 0xc000, 0x000, CMP_CF},
        {{0xc1, 0xc0, 0x00}, 3, 0, wide, UINT64_C(0x80000001), 0x801, 0},
        {{0xc1, 0xc0, 0x01}, 3, 0, wide, 3, 0x801, defined_rotate},
        {{0xc1, 0xc0, 0x20}, 3, 0, wide, UINT64_C(0x80000001), 0x801, 0},
        {{0x41, 0xc1, 0xc0, 0x1f}, 4, 8, wide, UINT64_C(0xc0000000), 0x000, CMP_CF},
        {{0x48, 0xc1, 0xc0, 0x01}, 4, 0, sign64, 3, 0x801, defined_rotate},
        {{0x48, 0xc1, 0xc0, 0x3f}, 4, 0, sign64, UINT64_C(0xc000000000000000), 0x000, CMP_CF},
        {{0x48, 0xc1, 0xc0, 0x40}, 4, 0, sign64, sign64, 0x801, 0},
        {{0x66, 0x49, 0xc1, 0xc0, 0x41}, 5, 8, sign64, 3, 0x801, defined_rotate},
        {{0xc1, 0xce, 0x0c}, 3, 6, UINT64_C(0x000000000b39148d), UINT64_C(0x0000000048d0b391), 0x000, CMP_CF},
        {{0x41, 0xc1, 0xc8, 0x08}, 4, 8, UINT64_C(0x00000000f02d608b), UINT64_C(0x000000008bf02d60), 0x001, CMP_CF},
        {{0xc1, 0xc8, 0x01}, 3, 0, UINT64_C(0xffeeddcc80000001), UINT64_C(0x00000000c0000000), 0x001, defined_rotate},
        {{0xc1, 0xc8, 0x01}, 3, 0, UINT64_C(0xffeeddcc00000001), UINT64_C(0x0000000080000000), 0x801, defined_rotate},
        {{0xc1, 0xc8, 0x20}, 3, 0, UINT64_C(0xffeeddcc80000001), UINT64_C(0x0000000080000001), 0x801, 0},
        {{0x48, 0xc1, 0xc8, 0x01}, 4, 0, UINT64_C(0x8000000000000001), UINT64_C(0xc000000000000000), 0x001, defined_rotate},
        {{0x48, 0xc1, 0xc8, 0x01}, 4, 0, UINT64_C(0x0000000000000001), UINT64_C(0x8000000000000000), 0x801, defined_rotate},
        {{0x48, 0xc1, 0xc8, 0x3f}, 4, 0, UINT64_C(0x8000000000000001), UINT64_C(0x0000000000000003), 0x000, CMP_CF},
        {{0x66, 0xc1, 0xc8, 0x10}, 4, 0, UINT64_C(0xffeeddcc45678000), UINT64_C(0xffeeddcc45678000), 0x001, CMP_CF},
        {{0x66, 0xc1, 0xc8, 0x11}, 4, 0, UINT64_C(0xffeeddcc45678001), UINT64_C(0xffeeddcc4567c000), 0x001, CMP_CF},
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned length = cases[sample].length;
        const unsigned dest = cases[sample].dest;
        memcpy(fixture.code[0], cases[sample].bytes, length);
        for (unsigned seeded = 0; seeded <= 1; ++seeded) {
            const uint64_t incoming_flags = seeded ? UINT64_C(0x801) : 0;
            const uint64_t incoming_defined = seeded ? defined_rotate : 0;
            SkrX64SystemState state = {
                .registers = {[0] = UINT64_C(0x123456789abcdef0), [4] = DATA_VA + PAGE},
                .rip = CODE_VA, .rflags = preserved_flags | incoming_flags,
                .defined_flags = preserved_defined | incoming_defined
            };
            state.registers[dest] = cases[sample].prior;
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[dest] = cases[sample].value;
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                      length, &state, 1, mode, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == CODE_VA + length && !result.memory_width);
            assert(!memcmp(state.registers, expected, sizeof expected));
            const uint64_t rotate_flags = cases[sample].defined ? cases[sample].flags : incoming_flags;
            const uint64_t defined = cases[sample].defined ? cases[sample].defined : incoming_defined;
            assert(state.rflags == (preserved_flags | rotate_flags));
            assert(state.defined_flags == (preserved_defined | defined));
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
        }
    }

    static const struct { uint8_t bytes[5]; unsigned length; } rejected[] = {
        {{0x66, 0xc1, 0x00, 0x08}, 4},       /* Memory ROL. */
        {{0x66, 0xc1, 0x08, 0x08}, 4},       /* Memory ROR. */
        {{0x48, 0xd1, 0x00}, 3},             /* Memory implicit ROL. */
        {{0x48, 0xd1, 0x08}, 3},             /* Memory implicit ROR. */
        {{0x66, 0x48, 0xd1, 0x04, 0x24}, 5}, /* Prefixed memory SIB ROL. */
        {{0x66, 0x48, 0xd1, 0x48, 0x04}, 5}, /* Prefixed memory disp8 ROR. */
        {{0xf0, 0x66, 0xc1, 0xc0, 0x08}, 5} /* LOCK with register destination. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        const unsigned length = rejected[sample].length;
        memcpy(fixture.code[0], rejected[sample].bytes, length);
        SkrX64SystemState state = {
            .registers = {[0] = DATA_VA, [4] = DATA_VA + PAGE},
            .rip = CODE_VA, .rflags = preserved_flags | UINT64_C(0x801),
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  length, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == rejected[sample].bytes[0] && state.rip == CODE_VA);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(!leaf_ad(&fixture, DATA_VA));
    }
}

/* PREFETCHh is a cache hint, not an architectural data access. */
static void verify_system_prefetch_hint(SkrX64RunMode mode) {
    const struct { uint8_t bytes[9]; unsigned length; } forms[] = {
        {{0x0f,0x18,0x0a},3}, /* PREFETCHT0 [RDX] */
        {{0x0f,0x18,0x4a,0x40},4},
        {{0x0f,0x18,0x02},3},
        {{0x0f,0x18,0x12},3},
        {{0x0f,0x18,0x1a},3},
        {{0x43,0x0f,0x18,0x8c,0x8a,0,0,0,0},9},
        {{0x0f,0x18,0x0d,0,0,0,0},7},
        {{0x64,0x0f,0x18,0x0a},4},
        {{0x65,0x0f,0x18,0x4a,0x40},5},
        {{0x67,0x0f,0x18,0x0d,0,0,0,0},8},
        {{0x65,0x67,0x43,0x0f,0x18,0x0c,0x8a},7},
        {{0x67,0x64,0x0f,0x18,0x0a},5}
    };
    for (unsigned form = 0; form < sizeof forms / sizeof forms[0]; ++form) {
        const unsigned length = forms[form].length;
        for (unsigned split = 0; split < length; ++split) {
            Fixture fixture;
            init_fixture(&fixture);
            SkrX64Lapic lapic = {0};
            assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
            const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
            const uint64_t entry = split ? CODE_VA + PAGE - split : CODE_VA;
            if (split) {
                memcpy(fixture.code[0] + PAGE - split, forms[form].bytes, split);
                memcpy(fixture.code[1], forms[form].bytes + split, length - split);
            } else memcpy(fixture.code[0], forms[form].bytes, length);
            for (unsigned sample = 0; sample < 3; ++sample) {
                SkrX64SystemState state = {
                    .rip = entry, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x8d5),
                    .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
                };
                state.registers[2] = sample == 0 ? DATA_VA : sample == 1 ?
                                     UINT64_C(0x0000800000000000) : UINT64_C(0xfee00000);
                state.registers[4] = DATA_VA + PAGE;
                state.registers[10] = state.registers[2];
                const SkrX64SystemState before = state;
                SkrX64RunResult result;
                assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                     split ? PAGE + length - split : length, &state, 1, mode, &result) ==
                     SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions == 1 && state.rip == entry + length);
                assert(!memcmp(state.registers, before.registers, sizeof state.registers));
                assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
                assert(!result.memory_width && !result.mmio_accesses && !leaf_ad(&fixture, DATA_VA));
                if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
            }
        }
    }
    const struct { uint8_t bytes[4]; unsigned length; } rejected[] = {
        {{0x0f,0x18,0xc8},3}, /* Register operand */
        {{0x0f,0x18,0x22},3}, /* Reserved extension */
        {{0xf0,0x0f,0x18,0x0a},4}, /* LOCK */
        {{0x66,0x0f,0x18,0x0a},4}, /* Outside this prefix profile */
        {{0x67,0x48,0x89,0xd0},4}, /* Address override on unrelated MOV stays unsupported. */
        {{0x64,0x0f,0x18,0xc8},4} /* Segment prefix cannot legalize register form. */
    };
    for (unsigned i = 0; i < sizeof rejected / sizeof rejected[0]; ++i) {
        Fixture fixture;
        init_fixture(&fixture);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        memcpy(fixture.code[0], rejected[i].bytes, rejected[i].length);
        SkrX64SystemState state = {.rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
                                   .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS};
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
               rejected[i].length, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == CODE_VA);
    }
}

static void verify_system_narrow_shift_family(SkrX64RunMode mode) {
    const struct { unsigned width, group, count, old, value; uint64_t flags; } cases[] = {
        {8,4,0,0x0,0x0,0x44},
        {8,4,1,0x0,0x0,0x44},
        {8,4,7,0x0,0x0,0x44},
        {8,4,8,0x0,0x0,0x44},
        {8,4,15,0x0,0x0,0x44},
        {8,4,16,0x0,0x0,0x44},
        {8,4,31,0x0,0x0,0x44},
        {8,4,32,0x0,0x0,0x44},
        {8,4,33,0x0,0x0,0x44},
        {8,4,255,0x0,0x0,0x44},
        {8,4,0,0x1,0x1,0x0},
        {8,4,1,0x1,0x2,0x0},
        {8,4,7,0x1,0x80,0x80},
        {8,4,8,0x1,0x0,0x44},
        {8,4,15,0x1,0x0,0x44},
        {8,4,16,0x1,0x0,0x44},
        {8,4,31,0x1,0x0,0x44},
        {8,4,32,0x1,0x1,0x0},
        {8,4,33,0x1,0x2,0x0},
        {8,4,255,0x1,0x0,0x44},
        {8,4,0,0x81,0x81,0x84},
        {8,4,1,0x81,0x2,0x801},
        {8,4,7,0x81,0x80,0x80},
        {8,4,8,0x81,0x0,0x44},
        {8,4,15,0x81,0x0,0x44},
        {8,4,16,0x81,0x0,0x44},
        {8,4,31,0x81,0x0,0x44},
        {8,4,32,0x81,0x81,0x84},
        {8,4,33,0x81,0x2,0x801},
        {8,4,255,0x81,0x0,0x44},
        {8,4,0,0xff,0xff,0x84},
        {8,4,1,0xff,0xfe,0x81},
        {8,4,7,0xff,0x80,0x81},
        {8,4,8,0xff,0x0,0x44},
        {8,4,15,0xff,0x0,0x44},
        {8,4,16,0xff,0x0,0x44},
        {8,4,31,0xff,0x0,0x44},
        {8,4,32,0xff,0xff,0x84},
        {8,4,33,0xff,0xfe,0x81},
        {8,4,255,0xff,0x0,0x44},
        {8,5,0,0x0,0x0,0x44},
        {8,5,1,0x0,0x0,0x44},
        {8,5,7,0x0,0x0,0x44},
        {8,5,8,0x0,0x0,0x44},
        {8,5,15,0x0,0x0,0x44},
        {8,5,16,0x0,0x0,0x44},
        {8,5,31,0x0,0x0,0x44},
        {8,5,32,0x0,0x0,0x44},
        {8,5,33,0x0,0x0,0x44},
        {8,5,255,0x0,0x0,0x44},
        {8,5,0,0x1,0x1,0x0},
        {8,5,1,0x1,0x0,0x45},
        {8,5,7,0x1,0x0,0x44},
        {8,5,8,0x1,0x0,0x44},
        {8,5,15,0x1,0x0,0x44},
        {8,5,16,0x1,0x0,0x44},
        {8,5,31,0x1,0x0,0x44},
        {8,5,32,0x1,0x1,0x0},
        {8,5,33,0x1,0x0,0x45},
        {8,5,255,0x1,0x0,0x44},
        {8,5,0,0x81,0x81,0x84},
        {8,5,1,0x81,0x40,0x801},
        {8,5,7,0x81,0x1,0x0},
        {8,5,8,0x81,0x0,0x44},
        {8,5,15,0x81,0x0,0x44},
        {8,5,16,0x81,0x0,0x44},
        {8,5,31,0x81,0x0,0x44},
        {8,5,32,0x81,0x81,0x84},
        {8,5,33,0x81,0x40,0x801},
        {8,5,255,0x81,0x0,0x44},
        {8,5,0,0xff,0xff,0x84},
        {8,5,1,0xff,0x7f,0x801},
        {8,5,7,0xff,0x1,0x1},
        {8,5,8,0xff,0x0,0x44},
        {8,5,15,0xff,0x0,0x44},
        {8,5,16,0xff,0x0,0x44},
        {8,5,31,0xff,0x0,0x44},
        {8,5,32,0xff,0xff,0x84},
        {8,5,33,0xff,0x7f,0x801},
        {8,5,255,0xff,0x0,0x44},
        {8,7,0,0x0,0x0,0x44},
        {8,7,1,0x0,0x0,0x44},
        {8,7,7,0x0,0x0,0x44},
        {8,7,8,0x0,0x0,0x44},
        {8,7,15,0x0,0x0,0x44},
        {8,7,16,0x0,0x0,0x44},
        {8,7,31,0x0,0x0,0x44},
        {8,7,32,0x0,0x0,0x44},
        {8,7,33,0x0,0x0,0x44},
        {8,7,255,0x0,0x0,0x44},
        {8,7,0,0x1,0x1,0x0},
        {8,7,1,0x1,0x0,0x45},
        {8,7,7,0x1,0x0,0x44},
        {8,7,8,0x1,0x0,0x44},
        {8,7,15,0x1,0x0,0x44},
        {8,7,16,0x1,0x0,0x44},
        {8,7,31,0x1,0x0,0x44},
        {8,7,32,0x1,0x1,0x0},
        {8,7,33,0x1,0x0,0x45},
        {8,7,255,0x1,0x0,0x44},
        {8,7,0,0x81,0x81,0x84},
        {8,7,1,0x81,0xc0,0x85},
        {8,7,7,0x81,0xff,0x84},
        {8,7,8,0x81,0xff,0x85},
        {8,7,15,0x81,0xff,0x85},
        {8,7,16,0x81,0xff,0x85},
        {8,7,31,0x81,0xff,0x85},
        {8,7,32,0x81,0x81,0x84},
        {8,7,33,0x81,0xc0,0x85},
        {8,7,255,0x81,0xff,0x85},
        {8,7,0,0xff,0xff,0x84},
        {8,7,1,0xff,0xff,0x85},
        {8,7,7,0xff,0xff,0x85},
        {8,7,8,0xff,0xff,0x85},
        {8,7,15,0xff,0xff,0x85},
        {8,7,16,0xff,0xff,0x85},
        {8,7,31,0xff,0xff,0x85},
        {8,7,32,0xff,0xff,0x84},
        {8,7,33,0xff,0xff,0x85},
        {8,7,255,0xff,0xff,0x85},
        {16,4,0,0x0,0x0,0x44},
        {16,4,1,0x0,0x0,0x44},
        {16,4,7,0x0,0x0,0x44},
        {16,4,8,0x0,0x0,0x44},
        {16,4,15,0x0,0x0,0x44},
        {16,4,16,0x0,0x0,0x44},
        {16,4,31,0x0,0x0,0x44},
        {16,4,32,0x0,0x0,0x44},
        {16,4,33,0x0,0x0,0x44},
        {16,4,255,0x0,0x0,0x44},
        {16,4,0,0x1,0x1,0x0},
        {16,4,1,0x1,0x2,0x0},
        {16,4,7,0x1,0x80,0x0},
        {16,4,8,0x1,0x100,0x4},
        {16,4,15,0x1,0x8000,0x84},
        {16,4,16,0x1,0x0,0x44},
        {16,4,31,0x1,0x0,0x44},
        {16,4,32,0x1,0x1,0x0},
        {16,4,33,0x1,0x2,0x0},
        {16,4,255,0x1,0x0,0x44},
        {16,4,0,0x8001,0x8001,0x80},
        {16,4,1,0x8001,0x2,0x801},
        {16,4,7,0x8001,0x80,0x0},
        {16,4,8,0x8001,0x100,0x4},
        {16,4,15,0x8001,0x8000,0x84},
        {16,4,16,0x8001,0x0,0x44},
        {16,4,31,0x8001,0x0,0x44},
        {16,4,32,0x8001,0x8001,0x80},
        {16,4,33,0x8001,0x2,0x801},
        {16,4,255,0x8001,0x0,0x44},
        {16,4,0,0xffff,0xffff,0x84},
        {16,4,1,0xffff,0xfffe,0x81},
        {16,4,7,0xffff,0xff80,0x81},
        {16,4,8,0xffff,0xff00,0x85},
        {16,4,15,0xffff,0x8000,0x85},
        {16,4,16,0xffff,0x0,0x44},
        {16,4,31,0xffff,0x0,0x44},
        {16,4,32,0xffff,0xffff,0x84},
        {16,4,33,0xffff,0xfffe,0x81},
        {16,4,255,0xffff,0x0,0x44},
        {16,5,0,0x0,0x0,0x44},
        {16,5,1,0x0,0x0,0x44},
        {16,5,7,0x0,0x0,0x44},
        {16,5,8,0x0,0x0,0x44},
        {16,5,15,0x0,0x0,0x44},
        {16,5,16,0x0,0x0,0x44},
        {16,5,31,0x0,0x0,0x44},
        {16,5,32,0x0,0x0,0x44},
        {16,5,33,0x0,0x0,0x44},
        {16,5,255,0x0,0x0,0x44},
        {16,5,0,0x1,0x1,0x0},
        {16,5,1,0x1,0x0,0x45},
        {16,5,7,0x1,0x0,0x44},
        {16,5,8,0x1,0x0,0x44},
        {16,5,15,0x1,0x0,0x44},
        {16,5,16,0x1,0x0,0x44},
        {16,5,31,0x1,0x0,0x44},
        {16,5,32,0x1,0x1,0x0},
        {16,5,33,0x1,0x0,0x45},
        {16,5,255,0x1,0x0,0x44},
        {16,5,0,0x8001,0x8001,0x80},
        {16,5,1,0x8001,0x4000,0x805},
        {16,5,7,0x8001,0x100,0x4},
        {16,5,8,0x8001,0x80,0x0},
        {16,5,15,0x8001,0x1,0x0},
        {16,5,16,0x8001,0x0,0x44},
        {16,5,31,0x8001,0x0,0x44},
        {16,5,32,0x8001,0x8001,0x80},
        {16,5,33,0x8001,0x4000,0x805},
        {16,5,255,0x8001,0x0,0x44},
        {16,5,0,0xffff,0xffff,0x84},
        {16,5,1,0xffff,0x7fff,0x805},
        {16,5,7,0xffff,0x1ff,0x5},
        {16,5,8,0xffff,0xff,0x5},
        {16,5,15,0xffff,0x1,0x1},
        {16,5,16,0xffff,0x0,0x44},
        {16,5,31,0xffff,0x0,0x44},
        {16,5,32,0xffff,0xffff,0x84},
        {16,5,33,0xffff,0x7fff,0x805},
        {16,5,255,0xffff,0x0,0x44},
        {16,7,0,0x0,0x0,0x44},
        {16,7,1,0x0,0x0,0x44},
        {16,7,7,0x0,0x0,0x44},
        {16,7,8,0x0,0x0,0x44},
        {16,7,15,0x0,0x0,0x44},
        {16,7,16,0x0,0x0,0x44},
        {16,7,31,0x0,0x0,0x44},
        {16,7,32,0x0,0x0,0x44},
        {16,7,33,0x0,0x0,0x44},
        {16,7,255,0x0,0x0,0x44},
        {16,7,0,0x1,0x1,0x0},
        {16,7,1,0x1,0x0,0x45},
        {16,7,7,0x1,0x0,0x44},
        {16,7,8,0x1,0x0,0x44},
        {16,7,15,0x1,0x0,0x44},
        {16,7,16,0x1,0x0,0x44},
        {16,7,31,0x1,0x0,0x44},
        {16,7,32,0x1,0x1,0x0},
        {16,7,33,0x1,0x0,0x45},
        {16,7,255,0x1,0x0,0x44},
        {16,7,0,0x8001,0x8001,0x80},
        {16,7,1,0x8001,0xc000,0x85},
        {16,7,7,0x8001,0xff00,0x84},
        {16,7,8,0x8001,0xff80,0x80},
        {16,7,15,0x8001,0xffff,0x84},
        {16,7,16,0x8001,0xffff,0x85},
        {16,7,31,0x8001,0xffff,0x85},
        {16,7,32,0x8001,0x8001,0x80},
        {16,7,33,0x8001,0xc000,0x85},
        {16,7,255,0x8001,0xffff,0x85},
        {16,7,0,0xffff,0xffff,0x84},
        {16,7,1,0xffff,0xffff,0x85},
        {16,7,7,0xffff,0xffff,0x85},
        {16,7,8,0xffff,0xffff,0x85},
        {16,7,15,0xffff,0xffff,0x85},
        {16,7,16,0xffff,0xffff,0x85},
        {16,7,31,0xffff,0xffff,0x85},
        {16,7,32,0xffff,0xffff,0x84},
        {16,7,33,0xffff,0xffff,0x85},
        {16,7,255,0xffff,0xffff,0x85},
    };
    for (size_t i=0;i<sizeof cases/sizeof cases[0];++i) for (unsigned form=0;form<3;++form)
    for (unsigned high=0;high<(cases[i].width==8?2u:1u);++high) {
        if (form==1 && cases[i].count!=1) continue;
        const unsigned w=cases[i].width, lane=high?8:0, reg=high?0:9;
        const unsigned count=cases[i].count&31;
        const uint64_t mask=(UINT64_MAX>>(64-w))<<lane;
        const uint64_t upper=UINT64_C(0x123456789abcdef0)&~mask;
        Fixture fixture;
        init_fixture(&fixture);
        uint8_t code[6];
        size_t n=0;
        if (w==16) code[n++]=0x66;
        if (!high) code[n++]=0x41;
        code[n++]=(uint8_t)((form==0?0xc0:form==1?0xd0:0xd2)+(w==16));
        code[n++]=(uint8_t)(0xc0|(cases[i].group<<3)|(high?4u:1u));
        if (form==0) code[n++]=(uint8_t)cases[i].count;
        memcpy(fixture.code[0],code,n);
        SkrX64Lapic lapic={0};
        assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
        const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
        const uint64_t fixed=SKR_X64_INTERRUPT_RFLAGS_FIXED|UINT64_C(0x400);
        SkrX64SystemState state={.rip=CODE_VA,.rflags=fixed|UINT64_C(0x8d5),
             .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS};
        state.registers[1]=UINT64_C(0xabcdef1234567800)|cases[i].count;
        state.registers[reg]=upper|((uint64_t)cases[i].old<<lane);
        SkrX64SystemState initial=state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
               n,&state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+n && !result.memory_width);
        initial.registers[reg]=upper|((uint64_t)cases[i].value<<lane);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        uint64_t defined=SKR_X64_SYSTEM_DEFINED_FLAGS, flags=UINT64_C(0x8d5);
        if (count) {
            defined=CMP_DF|CMP_PF|CMP_ZF|CMP_SF;
            if (count<w || cases[i].group==7) defined|=CMP_CF;
            if (count==1) defined|=CMP_OF;
            flags=cases[i].flags;
        }
        assert(state.rflags==(fixed|flags) && state.defined_flags==defined);
        assert(!leaf_ad(&fixture,DATA_VA) && !result.mmio_accesses);
        if (mode==SKR_X64_RUN_NATIVE) assert(result.native_blocks==1);
    }
}

static void verify_system_register_shr_word_immediate(SkrX64RunMode mode) {
    const uint16_t inputs[] = {0, 1, 0x10, 0xff, 0x100, 0x7fff, 0x8000, 0x8001, 0xffff};
    const uint64_t upper = UINT64_C(0xfedcba9876540000);
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x600);
    for (unsigned extended = 0; extended <= 1; ++extended) {
        Fixture fixture;
        init_fixture(&fixture);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        for (unsigned i = 0; i < sizeof inputs / sizeof inputs[0]; ++i)
        for (unsigned imm = 0; imm < 256; ++imm)
        for (unsigned seed = 0; seed < 2; ++seed) {
            uint8_t code[5] = {0x66, 0x41, 0xc1, 0xeb, (uint8_t)imm};
            unsigned length = 5, reg = extended ? 11 : 3;
            if (!extended) { memmove(code + 1, code + 2, 3); length = 4; }
            memcpy(fixture.code[0], code, length);
            const unsigned count = imm & 31;
            const uint16_t x = inputs[i], v = (uint16_t)((uint32_t)x >> count);
            const uint64_t incoming = seed ? UINT64_C(0x8d5) : 0;
            const uint64_t incoming_defined = seed ? SKR_X64_SYSTEM_DEFINED_FLAGS : CMP_DF;
            SkrX64SystemState state = {
                .registers = {[4] = DATA_VA + PAGE}, .rip = CODE_VA,
                .rflags = fixed | incoming, .defined_flags = incoming_defined
            };
            state.registers[reg] = upper | x;
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[reg] = upper | v;
            uint64_t flags = incoming, defined = incoming_defined;
            if (count) {
                unsigned ones = 0;
                for (unsigned bit = 0; bit < 8; ++bit) ones += (v >> bit) & 1;
                flags = ((uint64_t)(!(ones & 1)) << 2) | ((uint64_t)(v == 0) << 6);
                defined = CMP_DF | CMP_PF | CMP_ZF | CMP_SF;
                if (count < 16) {
                    flags |= (x >> (count - 1)) & 1;
                    defined |= CMP_CF;
                }
                if (count == 1) {
                    flags |= (uint64_t)(x >> 15) << 11;
                    defined |= CMP_OF;
                }
            }
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                       length, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == CODE_VA + length);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert(state.rflags == (fixed | flags) && state.defined_flags == defined);
            assert(!result.memory_width && !result.mmio_accesses);
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
        }
    }
}

/* Memory word SHR is not yet implemented; reject all memory ModR/M forms. */
static void verify_system_shr_word_memory_rejected(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (unsigned mod = 0; mod < 3; ++mod)
    for (unsigned rm = 0; rm < 8; ++rm)
    for (unsigned rex = 0; rex < 2; ++rex) {
        uint8_t code[12] = {0x66};
        unsigned length = 1;
        if (rex) code[length++] = 0x41;
        code[length++] = 0xc1;
        code[length++] = (uint8_t)((mod << 6) | 0x28 | rm);
        if (rm == 4) code[length++] = 0x24;
        if (mod == 1) code[length++] = 0;
        if (mod == 2 || (mod == 0 && rm == 5)) length += 4;
        code[length++] = 4;
        memcpy(fixture.code[0], code, length);
        SkrX64SystemState state = {.rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x8d5),
                                   .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS};
        for (unsigned i = 0; i < 16; ++i) state.registers[i] = DATA_VA + 0x30 + 16 * i;
        state.registers[4] = DATA_VA + PAGE;
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                    length, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == before.rip);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!result.memory_width && !result.mmio_accesses && !leaf_ad(&fixture, DATA_VA));
    }
}

static void verify_system_register_shr_byte_immediate(SkrX64RunMode mode) {
    const uint64_t upper = UINT64_C(0xffeeddcc45670000);
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                               UINT64_C(0x400);
    const uint64_t result_defined = CMP_PF | CMP_ZF | CMP_SF;
    const uint64_t with_carry = result_defined | CMP_CF;
    const uint64_t single = with_carry | CMP_OF;
    const struct {
        uint8_t bytes[4];
        unsigned length, dest;
        uint64_t prior, value, flags, defined;
    } cases[] = {
        {{0xd0, 0xe8}, 2, 0, upper | 0x15c3, upper | 0x1561, 0x801, single}, /* Linux SHR AL,1. */
        {{0xd0, 0xec}, 2, 0, upper | 0x8193, upper | 0x4093, 0x801, single}, /* AH. */
        {{0x49, 0xd0, 0xef}, 3, 15, upper | 0x1183, upper | 0x1141, 0x805, single}, /* R15B. */
        {{0x41, 0xc0, 0xe8, 0x06}, 4, 8, 0xffff0a01, 0xffff0a00, 0x044, with_carry}, /* Linux SHR R8B,6. */
        {{0xc0, 0xe8, 0x00}, 3, 0, upper | 0x15c3, upper | 0x15c3, 0x000, 0},
        {{0xc0, 0xe8, 0x01}, 3, 0, upper | 0x15c3, upper | 0x1561, 0x801, single},
        {{0xc0, 0xe8, 0x07}, 3, 0, upper | 0x15c3, upper | 0x1501, 0x001, with_carry},
        {{0xc0, 0xe8, 0x08}, 3, 0, upper | 0x15c3, upper | 0x1500, 0x044, result_defined},
        {{0xc0, 0xe8, 0x09}, 3, 0, upper | 0x15c3, upper | 0x1500, 0x044, result_defined},
        {{0xc0, 0xe8, 0xff}, 3, 0, upper | 0x15c3, upper | 0x1500, 0x044, result_defined},
        {{0xc0, 0xe8, 0x20}, 3, 0, upper | 0x15c3, upper | 0x15c3, 0x000, 0},
        {{0xc0, 0xe8, 0x21}, 3, 0, upper | 0x15c3, upper | 0x1561, 0x801, single},
        {{0xc0, 0xec, 0x01}, 3, 0, upper | 0x8193, upper | 0x4093, 0x801, single}, /* AH. */
        {{0xc0, 0xec, 0x08}, 3, 0, upper | 0x8193, upper | 0x0093, 0x044, result_defined},
        {{0xc0, 0xed, 0x01}, 3, 1, upper | 0x8c55, upper | 0x4655, 0x800, single}, /* CH. */
        {{0xc0, 0xee, 0x01}, 3, 2, upper | 0x0355, upper | 0x0155, 0x001, single}, /* DH. */
        {{0xc0, 0xef, 0x06}, 3, 3, upper | 0x4075, upper | 0x0175, 0x000, with_carry}, /* BH. */
        {{0x44, 0xc0, 0xec, 0x01}, 4, 4, DATA_VA | 0x381, DATA_VA | 0x340, 0x801, single}, /* SPL. */
        {{0x49, 0xc0, 0xef, 0x01}, 4, 15, upper | 0x1183, upper | 0x1141, 0x805, single} /* R15B. */
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned length = cases[sample].length;
        const unsigned dest = cases[sample].dest;
        memcpy(fixture.code[0], cases[sample].bytes, length);
        for (unsigned seeded = 0; seeded <= 1; ++seeded) {
            const uint64_t incoming_flags = seeded ? UINT64_C(0x8d5) : 0;
            const uint64_t incoming_defined = seeded ? SKR_X64_SYSTEM_DEFINED_FLAGS : CMP_DF;
            SkrX64SystemState state = {
                .registers = {[0] = UINT64_C(0x123456789abcdef0), [4] = DATA_VA + PAGE},
                .rip = CODE_VA, .rflags = preserved | incoming_flags, .defined_flags = incoming_defined
            };
            state.registers[dest] = cases[sample].prior;
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[dest] = cases[sample].value;
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                      length, &state, 1, mode, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == CODE_VA + length && !result.memory_width);
            assert(!memcmp(state.registers, expected, sizeof expected));
            const uint64_t flags = cases[sample].defined ? cases[sample].flags : incoming_flags;
            const uint64_t defined = cases[sample].defined ? CMP_DF | cases[sample].defined : incoming_defined;
            assert(state.rflags == (preserved | flags) && state.defined_flags == defined);
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
        }
    }

    static const struct { uint8_t bytes[4]; unsigned length; } rejected[] = {
        {{0xc0, 0x2b, 0x06}, 3},       /* Memory SHR. */
        {{0xd0, 0x2b}, 2},             /* Memory SHR by one. */
        {{0x66, 0xd0, 0xe8}, 3},       /* Operand-size prefix. */
        {{0xf0, 0xd0, 0xe8}, 3},       /* LOCK on register. */
        {{0xf0, 0xc0, 0xe8, 0x06}, 4}  /* LOCK. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        const unsigned length = rejected[sample].length;
        memcpy(fixture.code[0], rejected[sample].bytes, length);
        SkrX64SystemState state = {
            .registers = {[0] = UINT64_C(0x123456789abcdef0), [3] = DATA_VA, [4] = DATA_VA + PAGE},
            .rip = CODE_VA, .rflags = preserved | UINT64_C(0x8d5),
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  length, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == rejected[sample].bytes[0] && state.rip == CODE_VA);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(!leaf_ad(&fixture, DATA_VA));
    }
}

static void verify_system_register_bt_immediate(SkrX64RunMode mode) {
    const uint64_t zero = UINT64_C(1) << 6;
    const uint64_t direction = UINT64_C(1) << 10;
    const uint64_t undefined = UINT64_C(0x894); /* PF/AF/SF/OF */
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    const struct {
        uint8_t code[6];
        unsigned length, source, bit;
        uint64_t value;
    } cases[] = {
        {{0x0f, 0xba, 0xe2, 0x0c}, 4, 2, 1, UINT64_C(0x1122334400001000)}, /* Linux BT EDX,12 */
        {{0x0f, 0xba, 0xe2, 0x0c}, 4, 2, 0, UINT64_C(0x1122334400000800)},
        {{0x66, 0x41, 0x0f, 0xba, 0xe0, 0xff}, 6, 8, 1, UINT64_C(0x1122334400008000)},
        {{0x41, 0x0f, 0xba, 0xe7, 0xff}, 5, 15, 1, UINT64_C(0x1122334480000000)},
        {{0x49, 0x0f, 0xba, 0xe2, 0xff}, 5, 10, 1, UINT64_C(0x8000000000000000)},
        {{0x66, 0x4d, 0x0f, 0xba, 0xe2, 0x20}, 6, 10, 1, UINT64_C(0x0000000100000000)}
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned length = cases[sample].length;
        memcpy(fixture.code[0], cases[sample].code, length);
        for (unsigned seed = 0; seed <= 1; ++seed) {
            const uint64_t preserved = seed ? direction : zero;
            const uint64_t defined = seed ? CMP_DF : CMP_ZF;
            const uint64_t incoming_carry = !cases[sample].bit;
            SkrX64SystemState state = {
                .registers = {[4] = DATA_VA + PAGE},
                .rip = CODE_VA,
                .rflags = fixed | preserved | undefined | incoming_carry,
                .defined_flags = defined | CMP_PF | CMP_AF | CMP_SF | CMP_OF
            };
            state.registers[cases[sample].source] = cases[sample].value;
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                      length, &state, 1, mode, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == CODE_VA + length);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert((state.rflags & ~undefined) == (fixed | preserved | cases[sample].bit));
            assert(state.defined_flags == (CMP_CF | defined));
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
        }
    }

    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    for (size_t length = 1; length < cases[0].length; ++length) {
        assert(skr_x64_lift_block(cases[0].code, length, CODE_VA, &program, &lift) ==
               USIR_STATUS_UNSUPPORTED);
        assert(lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    const struct { uint8_t code[4]; unsigned length; } rejected[] = {
        {{0x0f, 0xba, 0x22, 0x0c}, 4}, /* memory BT */
        {{0x0f, 0xba, 0xf0, 0x0c}, 4}, /* BTR */
        {{0x0f, 0xba, 0xf8, 0x0c}, 4}, /* BTC */
        {{0x0f, 0xa3, 0xd2}, 3}        /* register bit index */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        assert(skr_x64_lift_block(rejected[sample].code, rejected[sample].length,
                                  CODE_VA, &program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    usir_program_free(&program);
}

/* Real Ubuntu decompressor 49 0f a3 f1: BT R9,RSI. */
static void verify_system_register_bt_register(SkrX64RunMode mode) {
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    const uint64_t undefined = UINT64_C(0x894);
    const struct {
        uint8_t code[4];
        unsigned value_reg, index_reg;
    } forms[] = {
        {{0x49, 0x0f, 0xa3, 0xf1}, 9, 6},
        {{0x4c, 0x0f, 0xa3, 0xd8}, 0, 11},
        {{0x4d, 0x0f, 0xa3, 0xff}, 15, 15}
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (size_t form = 0; form < sizeof forms / sizeof forms[0]; ++form) {
        memcpy(fixture.code[0], forms[form].code, 4);
        for (unsigned i = 0; i < 128; ++i) for (unsigned seed = 0; seed < 2; ++seed) {
            const uint64_t index = i < 64 ? i : UINT64_MAX - (i - 64);
            const uint64_t mask = UINT64_C(1) << (index & 63);
            SkrX64SystemState state = {
                .registers = {[4] = DATA_VA + PAGE},
                .rip = CODE_VA,
                .rflags = fixed | undefined | (seed ? UINT64_C(0x400) : UINT64_C(0x40)),
                .defined_flags = CMP_PF | CMP_AF | CMP_SF | CMP_OF | (seed ? CMP_DF : CMP_ZF)
            };
            state.registers[forms[form].value_reg] = seed ? mask : ~mask;
            state.registers[forms[form].index_reg] = index;
            const uint64_t expected_bit = (state.registers[forms[form].value_reg] >> (index & 63)) & 1;
            state.rflags |= !expected_bit;
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                      4, &state, 1, mode, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == CODE_VA + 4);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert((state.rflags & ~undefined) ==
                   (fixed | (seed ? UINT64_C(0x400) : UINT64_C(0x40)) | expected_bit));
            assert(state.defined_flags == (CMP_CF | (seed ? CMP_DF : CMP_ZF)));
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
        }
    }
}

static void verify_system_register_bts_immediate(SkrX64RunMode mode) {
    const uint64_t base = UINT64_C(0x1122334455667788);
    const uint64_t undefined = UINT64_C(0x894); /* PF/AF/SF/OF */
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    const struct {
        uint8_t code[6];
        unsigned length, reg, width, bit_index;
    } cases[] = {
        {{0x0f, 0xba, 0xe9, 0x04}, 4, 1, 32, 4}, /* Linux BTS ECX,4 */
        {{0x66, 0x41, 0x0f, 0xba, 0xe8, 0xff}, 6, 8, 16, 15},
        {{0x45, 0x0f, 0xba, 0xef, 0xff}, 5, 15, 32, 31},
        {{0x49, 0x0f, 0xba, 0xea, 0xff}, 5, 10, 64, 63},
        {{0x66, 0x4d, 0x0f, 0xba, 0xea, 0x20}, 6, 10, 64, 32},
        {{0x48, 0x0f, 0xba, 0xe9, 0x40}, 5, 1, 64, 0}
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned length = cases[sample].length;
        const unsigned reg = cases[sample].reg;
        const uint64_t mask = UINT64_C(1) << cases[sample].bit_index;
        memcpy(fixture.code[0], cases[sample].code, length);
        for (unsigned old_bit = 0; old_bit <= 1; ++old_bit) {
            const uint64_t preserved = UINT64_C(1) << (old_bit ? 10 : 6);
            const uint64_t defined = old_bit ? CMP_DF : CMP_ZF | CMP_CF;
            SkrX64SystemState state = {
                .registers = {[0] = base, [4] = DATA_VA + PAGE},
                .rip = CODE_VA,
                .rflags = fixed | preserved | undefined | !old_bit,
                .defined_flags = defined | CMP_PF | CMP_AF | CMP_SF | CMP_OF
            };
            state.registers[reg] = base | (old_bit ? mask : 0);
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[reg] = cases[sample].width == 32 ? (uint32_t)(base | mask) : base | mask;
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                      length, &state, 1, mode, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == CODE_VA + length);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert((state.rflags & ~undefined) == (fixed | preserved | old_bit));
            assert(state.defined_flags == (CMP_CF | defined));
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
        }
        for (size_t prefix = 1; prefix < length; ++prefix) {
            assert(skr_x64_lift_block(cases[sample].code, prefix, CODE_VA, &program, &lift) ==
                   USIR_STATUS_UNSUPPORTED);
            assert(lift.needs_more && !lift.instruction_count && !program.instruction_count);
        }
    }
    const struct { uint8_t code[5]; unsigned length; } rejected[] = {
        {{0x0f, 0xba, 0x29, 0x04}, 4},       /* Memory destination. */
        {{0xf0, 0x0f, 0xba, 0xe9, 0x04}, 5}, /* LOCK on a register destination. */
        {{0x0f, 0xab, 0xca}, 3}              /* Register bit index. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        assert(skr_x64_lift_block(rejected[sample].code, rejected[sample].length,
                                  CODE_VA, &program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    usir_program_free(&program);
}

static void verify_system_wide_multiply_matrix(SkrX64RunMode mode) {
    const struct { unsigned width, sign; uint64_t a,b,low,high; unsigned overflow; } cases[] = {
        {8,0,UINT64_C(0x0),UINT64_C(0xff),UINT64_C(0x0),UINT64_C(0x0),0},
        {8,0,UINT64_C(0x1),UINT64_C(0xff),UINT64_C(0xff),UINT64_C(0x0),0},
        {8,0,UINT64_C(0xff),UINT64_C(0xff),UINT64_C(0x1),UINT64_C(0xfe),1},
        {8,0,UINT64_C(0x80),UINT64_C(0xff),UINT64_C(0x80),UINT64_C(0x7f),1},
        {8,0,UINT64_C(0x80),UINT64_C(0x1),UINT64_C(0x80),UINT64_C(0x0),0},
        {8,0,UINT64_C(0x7f),UINT64_C(0x2),UINT64_C(0xfe),UINT64_C(0x0),0},
        {8,0,UINT64_C(0x80),UINT64_C(0x80),UINT64_C(0x0),UINT64_C(0x40),1},
        {8,0,UINT64_C(0x35),UINT64_C(0x27),UINT64_C(0x13),UINT64_C(0x8),1},
        {8,1,UINT64_C(0x0),UINT64_C(0xff),UINT64_C(0x0),UINT64_C(0x0),0},
        {8,1,UINT64_C(0x1),UINT64_C(0xff),UINT64_C(0xff),UINT64_C(0xff),0},
        {8,1,UINT64_C(0xff),UINT64_C(0xff),UINT64_C(0x1),UINT64_C(0x0),0},
        {8,1,UINT64_C(0x80),UINT64_C(0xff),UINT64_C(0x80),UINT64_C(0x0),1},
        {8,1,UINT64_C(0x80),UINT64_C(0x1),UINT64_C(0x80),UINT64_C(0xff),0},
        {8,1,UINT64_C(0x7f),UINT64_C(0x2),UINT64_C(0xfe),UINT64_C(0x0),1},
        {8,1,UINT64_C(0x80),UINT64_C(0x80),UINT64_C(0x0),UINT64_C(0x40),1},
        {8,1,UINT64_C(0x35),UINT64_C(0x27),UINT64_C(0x13),UINT64_C(0x8),1},
        {16,0,UINT64_C(0x0),UINT64_C(0xffff),UINT64_C(0x0),UINT64_C(0x0),0},
        {16,0,UINT64_C(0x1),UINT64_C(0xffff),UINT64_C(0xffff),UINT64_C(0x0),0},
        {16,0,UINT64_C(0xffff),UINT64_C(0xffff),UINT64_C(0x1),UINT64_C(0xfffe),1},
        {16,0,UINT64_C(0x8000),UINT64_C(0xffff),UINT64_C(0x8000),UINT64_C(0x7fff),1},
        {16,0,UINT64_C(0x8000),UINT64_C(0x1),UINT64_C(0x8000),UINT64_C(0x0),0},
        {16,0,UINT64_C(0x7fff),UINT64_C(0x2),UINT64_C(0xfffe),UINT64_C(0x0),0},
        {16,0,UINT64_C(0x8000),UINT64_C(0x8000),UINT64_C(0x0),UINT64_C(0x4000),1},
        {16,0,UINT64_C(0x35),UINT64_C(0x27),UINT64_C(0x813),UINT64_C(0x0),0},
        {16,1,UINT64_C(0x0),UINT64_C(0xffff),UINT64_C(0x0),UINT64_C(0x0),0},
        {16,1,UINT64_C(0x1),UINT64_C(0xffff),UINT64_C(0xffff),UINT64_C(0xffff),0},
        {16,1,UINT64_C(0xffff),UINT64_C(0xffff),UINT64_C(0x1),UINT64_C(0x0),0},
        {16,1,UINT64_C(0x8000),UINT64_C(0xffff),UINT64_C(0x8000),UINT64_C(0x0),1},
        {16,1,UINT64_C(0x8000),UINT64_C(0x1),UINT64_C(0x8000),UINT64_C(0xffff),0},
        {16,1,UINT64_C(0x7fff),UINT64_C(0x2),UINT64_C(0xfffe),UINT64_C(0x0),1},
        {16,1,UINT64_C(0x8000),UINT64_C(0x8000),UINT64_C(0x0),UINT64_C(0x4000),1},
        {16,1,UINT64_C(0x35),UINT64_C(0x27),UINT64_C(0x813),UINT64_C(0x0),0},
        {32,0,UINT64_C(0x0),UINT64_C(0xffffffff),UINT64_C(0x0),UINT64_C(0x0),0},
        {32,0,UINT64_C(0x1),UINT64_C(0xffffffff),UINT64_C(0xffffffff),UINT64_C(0x0),0},
        {32,0,UINT64_C(0xffffffff),UINT64_C(0xffffffff),UINT64_C(0x1),UINT64_C(0xfffffffe),1},
        {32,0,UINT64_C(0x80000000),UINT64_C(0xffffffff),UINT64_C(0x80000000),UINT64_C(0x7fffffff),1},
        {32,0,UINT64_C(0x80000000),UINT64_C(0x1),UINT64_C(0x80000000),UINT64_C(0x0),0},
        {32,0,UINT64_C(0x7fffffff),UINT64_C(0x2),UINT64_C(0xfffffffe),UINT64_C(0x0),0},
        {32,0,UINT64_C(0x80000000),UINT64_C(0x80000000),UINT64_C(0x0),UINT64_C(0x40000000),1},
        {32,0,UINT64_C(0x35),UINT64_C(0x27),UINT64_C(0x813),UINT64_C(0x0),0},
        {32,1,UINT64_C(0x0),UINT64_C(0xffffffff),UINT64_C(0x0),UINT64_C(0x0),0},
        {32,1,UINT64_C(0x1),UINT64_C(0xffffffff),UINT64_C(0xffffffff),UINT64_C(0xffffffff),0},
        {32,1,UINT64_C(0xffffffff),UINT64_C(0xffffffff),UINT64_C(0x1),UINT64_C(0x0),0},
        {32,1,UINT64_C(0x80000000),UINT64_C(0xffffffff),UINT64_C(0x80000000),UINT64_C(0x0),1},
        {32,1,UINT64_C(0x80000000),UINT64_C(0x1),UINT64_C(0x80000000),UINT64_C(0xffffffff),0},
        {32,1,UINT64_C(0x7fffffff),UINT64_C(0x2),UINT64_C(0xfffffffe),UINT64_C(0x0),1},
        {32,1,UINT64_C(0x80000000),UINT64_C(0x80000000),UINT64_C(0x0),UINT64_C(0x40000000),1},
        {32,1,UINT64_C(0x35),UINT64_C(0x27),UINT64_C(0x813),UINT64_C(0x0),0},
        {64,0,UINT64_C(0x0),UINT64_C(0xffffffffffffffff),UINT64_C(0x0),UINT64_C(0x0),0},
        {64,0,UINT64_C(0x1),UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),UINT64_C(0x0),0},
        {64,0,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),UINT64_C(0x1),UINT64_C(0xfffffffffffffffe),1},
        {64,0,UINT64_C(0x8000000000000000),UINT64_C(0xffffffffffffffff),UINT64_C(0x8000000000000000),UINT64_C(0x7fffffffffffffff),1},
        {64,0,UINT64_C(0x8000000000000000),UINT64_C(0x1),UINT64_C(0x8000000000000000),UINT64_C(0x0),0},
        {64,0,UINT64_C(0x7fffffffffffffff),UINT64_C(0x2),UINT64_C(0xfffffffffffffffe),UINT64_C(0x0),0},
        {64,0,UINT64_C(0x8000000000000000),UINT64_C(0x8000000000000000),UINT64_C(0x0),UINT64_C(0x4000000000000000),1},
        {64,0,UINT64_C(0x35),UINT64_C(0x27),UINT64_C(0x813),UINT64_C(0x0),0},
        {64,1,UINT64_C(0x0),UINT64_C(0xffffffffffffffff),UINT64_C(0x0),UINT64_C(0x0),0},
        {64,1,UINT64_C(0x1),UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),0},
        {64,1,UINT64_C(0xffffffffffffffff),UINT64_C(0xffffffffffffffff),UINT64_C(0x1),UINT64_C(0x0),0},
        {64,1,UINT64_C(0x8000000000000000),UINT64_C(0xffffffffffffffff),UINT64_C(0x8000000000000000),UINT64_C(0x0),1},
        {64,1,UINT64_C(0x8000000000000000),UINT64_C(0x1),UINT64_C(0x8000000000000000),UINT64_C(0xffffffffffffffff),0},
        {64,1,UINT64_C(0x7fffffffffffffff),UINT64_C(0x2),UINT64_C(0xfffffffffffffffe),UINT64_C(0x0),1},
        {64,1,UINT64_C(0x8000000000000000),UINT64_C(0x8000000000000000),UINT64_C(0x0),UINT64_C(0x4000000000000000),1},
        {64,1,UINT64_C(0x35),UINT64_C(0x27),UINT64_C(0x813),UINT64_C(0x0),0},
    };
    for (size_t i=0;i<sizeof cases/sizeof cases[0];++i) for (unsigned mem=0;mem<2;++mem) {
        const unsigned w=cases[i].width, bytes=w/8;
        const uint64_t mask=UINT64_MAX>>(64-w);
        const uint64_t upper=UINT64_C(0x123456789abcdef0);
        Fixture fixture;
        init_fixture(&fixture);
        uint8_t code[6];
        size_t n=0;
        if (w==16) code[n++]=0x66;
        code[n++]=w==64?0x49:0x41;
        code[n++]=w==8?0xf6:0xf7;
        code[n++]=(uint8_t)((mem?0x41:0xc1)|((cases[i].sign?5u:4u)<<3));
        if (mem) code[n++]=0x28;
        memcpy(fixture.code[0],code,n);
        for (unsigned j=0;j<bytes;++j) fixture.data[0][0x28+j]=(uint8_t)(cases[i].b>>(8*j));
        uint8_t before[2][PAGE];
        memcpy(before,fixture.data,sizeof before);
        SkrX64Lapic lapic={0};
        assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
        const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
        const uint64_t fixed=SKR_X64_INTERRUPT_RFLAGS_FIXED|UINT64_C(0x400);
        const uint64_t flags=cases[i].overflow?UINT64_C(0x801):0;
        SkrX64SystemState state={.registers={[0]=(upper&~mask)|cases[i].a,
             [2]=UINT64_C(0xfedcba9876543210),[9]=mem?DATA_VA:(upper&~mask)|cases[i].b},
             .rip=CODE_VA,.rflags=fixed|UINT64_C(0xd4)|(flags^UINT64_C(0x801)),
             .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS};
        SkrX64SystemState initial=state;
        SkrX64RunResult result;
        const uint64_t leaf=get_entry(&fixture,3,DATA_VA);
        if (mem) {
            put_entry(&fixture,3,DATA_VA,0);
            assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
                   n,&state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
            assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA+0x28);
            assert(state.rflags==initial.rflags && state.defined_flags==initial.defined_flags);
            assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
            assert(!memcmp(fixture.data,before,sizeof before));
            assert(!get_entry(&fixture,3,DATA_VA));
            put_entry(&fixture,3,DATA_VA,leaf&~PTE_WRITE);
        }
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
               n,&state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+n);
        assert((state.rflags&~UINT64_C(0xd4))==(fixed|flags));
        assert(state.defined_flags==(CMP_CF|CMP_OF|CMP_DF));
        if (w==8) initial.registers[0]=(initial.registers[0]&~UINT64_C(0xffff)) |
                   (cases[i].high<<8)|cases[i].low;
        else {
            initial.registers[0]=(w==16?initial.registers[0]&~mask:0)|cases[i].low;
            initial.registers[2]=(w==16?initial.registers[2]&~mask:0)|cases[i].high;
        }
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(!memcmp(fixture.data,before,sizeof before));
        if (mem) {
            assert(result.memory_address==DATA_VA+0x28 && result.memory_width==bytes);
            assert(get_entry(&fixture,3,DATA_VA)==((leaf&~PTE_WRITE)|PTE_ACCESSED));
        } else assert(!result.memory_width && !leaf_ad(&fixture,DATA_VA));
        if (mode==SKR_X64_RUN_NATIVE) assert(result.native_blocks==1);
    }
}

static void verify_system_imul_word_family(SkrX64RunMode mode) {
    const struct { int32_t source, factor; } cases[] = {
        {0,-128},{32767,2},{-32768,-1},{-32768,1},{-129,127},{-7,-7},
        {4660,-128},{3,32767},{-2,-32768}
    };
    for (unsigned form=0;form<3;++form) for (unsigned mem=0;mem<2;++mem)
    for (size_t i=0;i<sizeof cases/sizeof cases[0];++i) {
        const int32_t a=cases[i].source,b=cases[i].factor;
        if (form==2 && (b < -128 || b > 127)) continue;
        const int32_t full=a*b;
        const uint16_t low=(uint16_t)full;
        const uint64_t flags=(full < -32768 || full > 32767)?UINT64_C(0x801):0;
        Fixture fixture;
        init_fixture(&fixture);
        uint8_t code[9];
        size_t n=0;
        code[n++]=0x66;
        code[n++]=0x45; /* R8W destination, R9W or [R9+disp8] source. */
        if (form==0) { code[n++]=0x0f; code[n++]=0xaf; }
        else code[n++]=form==1?0x69:0x6b;
        code[n++]=mem?0x41:0xc1;
        if (mem) code[n++]=0x28;
        if (form) code[n++]=(uint8_t)b;
        if (form==1) code[n++]=(uint8_t)((uint16_t)b>>8);
        memcpy(fixture.code[0],code,n);
        fixture.data[0][0x28]=(uint8_t)a;
        fixture.data[0][0x29]=(uint8_t)((uint16_t)a>>8);
        uint8_t before[2][PAGE];
        memcpy(before,fixture.data,sizeof before);
        SkrX64Lapic lapic={0};
        assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
        const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
        const uint64_t upper=UINT64_C(0x123456789abc0000);
        const uint64_t fixed=SKR_X64_INTERRUPT_RFLAGS_FIXED|UINT64_C(0x400);
        SkrX64SystemState state={.registers={[8]=upper|(uint16_t)b,
            [9]=mem?DATA_VA:upper|(uint16_t)a},.rip=CODE_VA,
            .rflags=fixed|UINT64_C(0xd4)|(flags^UINT64_C(0x801)),
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS};
        SkrX64SystemState initial=state;
        SkrX64RunResult result;
        const uint64_t leaf=get_entry(&fixture,3,DATA_VA);
        if (mem) {
            put_entry(&fixture,3,DATA_VA,0);
            assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
                   n,&state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
            assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA+0x28);
            assert(state.rflags==initial.rflags && state.defined_flags==initial.defined_flags);
            assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
            assert(!memcmp(fixture.data,before,sizeof before));
            assert(!get_entry(&fixture,3,DATA_VA));
            put_entry(&fixture,3,DATA_VA,leaf & ~PTE_WRITE);
        }
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
               n,&state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+n);
        assert((state.rflags & ~UINT64_C(0xd4))==(fixed|flags));
        assert(state.defined_flags==(CMP_CF|CMP_OF|CMP_DF));
        initial.registers[8]=upper|low;
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(!memcmp(fixture.data,before,sizeof before));
        if (mem) {
            assert(result.memory_address==DATA_VA+0x28 && result.memory_width==2);
            assert(get_entry(&fixture,3,DATA_VA)==((leaf & ~PTE_WRITE)|PTE_ACCESSED));
        } else assert(!result.memory_width && !leaf_ad(&fixture,DATA_VA));
        if (mode==SKR_X64_RUN_NATIVE) assert(result.native_blocks==1);
    }
}

static void verify_system_register_imul(SkrX64RunMode mode) {
    const uint64_t sign64 = UINT64_C(0x8000000000000000);
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    const uint64_t carry_overflow = UINT64_C(0x801);
    const uint64_t undefined = UINT64_C(0xd4); /* PF/AF/ZF/SF */
    const struct {
        uint8_t code[5];
        unsigned length, destination, source, overflow;
        uint64_t old_destination, old_source, product;
    } cases[] = {
        {{0x48, 0x0f, 0xaf, 0xc1}, 4, 0, 1, 0, /* Linux memset IMUL RAX,RCX */
         UINT64_C(0x0101010101010101), 0, 0},
        {{0x48, 0x0f, 0xaf, 0xc1}, 4, 0, 1, 0,
         UINT64_C(0x0101010101010101), 0x7f, UINT64_C(0x7f7f7f7f7f7f7f7f)},
        {{0x48, 0x0f, 0xaf, 0xc1}, 4, 0, 1, 1,
         UINT64_C(0x0101010101010101), 0x80, UINT64_C(0x8080808080808080)},
        {{0x48, 0x0f, 0xaf, 0xc1}, 4, 0, 1, 1, sign64, UINT64_MAX, sign64},
        {{0x48, 0x0f, 0xaf, 0xc1}, 4, 0, 1, 0, sign64, 1, sign64},
        {{0x48, 0x0f, 0xaf, 0xc1}, 4, 0, 1, 0, sign64 - 1, UINT64_MAX, sign64 + 1},
        {{0x48, 0x0f, 0xaf, 0xc1}, 4, 0, 1, 1,
         UINT32_MAX, UINT32_MAX, UINT64_C(0xfffffffe00000001)},
        {{0x48, 0x0f, 0xaf, 0xc1}, 4, 0, 1, 1,
         UINT64_C(0xffffffff00000001), UINT64_C(0xffffffff00000001), UINT64_C(0xfffffffe00000001)},
        {{0x48, 0x0f, 0xaf, 0xc1}, 4, 0, 1, 0,
         UINT64_C(0xfffffffe), UINT64_C(0xffffffff80000000), UINT64_C(0x8000000100000000)},
        {{0x44, 0x0f, 0xaf, 0xd1}, 4, 10, 1, 1, /* REX.R */
         UINT64_C(0x112233447fffffff), UINT64_C(0xaabbccdd00000002), UINT64_C(0xfffffffe)},
        {{0x41, 0x0f, 0xaf, 0xc9}, 4, 1, 9, 1, /* REX.B */
         UINT64_C(0x1122334480000000), UINT64_C(0xaabbccddffffffff), UINT64_C(0x80000000)},
        {{0x41, 0x0f, 0xaf, 0xc9}, 4, 1, 9, 0,
         UINT64_C(0x1122334480000000), UINT64_C(0xaabbccdd00000001), UINT64_C(0x80000000)},
        {{0x45, 0x0f, 0xaf, 0xc0}, 4, 8, 8, 0, /* R8D squares its original low 32 bits. */
         UINT64_C(0x11223344fffffff9), UINT64_C(0x11223344fffffff9), 49},
        {{0x4d, 0x0f, 0xaf, 0xdb}, 4, 11, 11, 1, sign64, sign64, 0},
        {{0x66, 0x4d, 0x0f, 0xaf, 0xc1}, 5, 8, 9, 0, /* REX.W wins. */
         UINT64_C(0x100000001), UINT64_C(0x100), UINT64_C(0x10000000100)}
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned length = cases[sample].length;
        const unsigned destination = cases[sample].destination;
        memcpy(fixture.code[0], cases[sample].code, length);
        for (unsigned seed = 0; seed < 3; ++seed) {
            const uint64_t direction_flag = seed == 1 ? UINT64_C(1) << 10 : 0;
            const uint64_t direction_defined = seed != 2 ? CMP_DF : 0;
            const uint64_t expected_status = cases[sample].overflow ? carry_overflow : 0;
            SkrX64SystemState state = {
                .registers = {[4] = DATA_VA + PAGE},
                .rip = CODE_VA,
                .rflags = fixed | direction_flag | undefined | (expected_status ^ carry_overflow),
                .defined_flags = direction_defined | CMP_PF | CMP_AF | CMP_ZF | CMP_SF |
                                 (seed == 2 ? 0 : CMP_CF | CMP_OF)
            };
            state.registers[destination] = cases[sample].old_destination;
            state.registers[cases[sample].source] = cases[sample].old_source;
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[destination] = cases[sample].product;
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                      length, &state, 1, mode, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == CODE_VA + length);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert((state.rflags & ~undefined) == (fixed | direction_flag | expected_status));
            assert(state.defined_flags == (CMP_CF | CMP_OF | direction_defined));
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
        }
    }

    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    for (size_t length = 1; length < cases[0].length; ++length) {
        assert(skr_x64_lift_block(cases[0].code, length, CODE_VA, &program, &lift) ==
               USIR_STATUS_UNSUPPORTED);
        assert(lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    const struct { uint8_t code[5]; unsigned length; } rejected[] = {
        {{0x66, 0x0f, 0xaf, 0xc1}, 4},       /* Word operand. */
        {{0x66, 0x0f, 0xaf, 0x01}, 4},       /* Word memory operand. */
        {{0xf0, 0x48, 0x0f, 0xaf, 0xc1}, 5}  /* LOCK on a register destination. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        assert(skr_x64_lift_block(rejected[sample].code, rejected[sample].length,
                                  CODE_VA, &program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    usir_program_free(&program);
}

static void verify_system_accumulator_pair_sign_extension(SkrX64RunMode mode) {
    const uint64_t old_rdx = UINT64_C(0x7654321089abcdef);
    const uint64_t flags = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0xc91);
    const uint64_t modeled_flags = CMP_CF | CMP_AF | CMP_SF | CMP_OF | CMP_DF;
    const struct { uint8_t bytes[3]; unsigned length, width; } cases[] = {
        {{0x66, 0x99}, 2, 16},        /* CWD */
        {{0x99}, 1, 32},              /* Linux CDQ */
        {{0x48, 0x99}, 2, 64},        /* CQO */
        {{0x66, 0x4f, 0x99}, 3, 64}  /* REX.W wins and REX.R/X/B have no operands to extend. */
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned width = cases[sample].width;
        const unsigned length = cases[sample].length;
        const uint64_t sign = UINT64_C(1) << (width - 1);
        const uint64_t mask = UINT64_MAX >> (64 - width);
        const uint64_t input[] = {
            0, (UINT64_C(0xfedcba9876543210) & ~mask) | (sign - 1),
            (UINT64_C(0x123456789abcdef0) & ~mask) | sign
        };
        memcpy(fixture.code[0], cases[sample].bytes, length);
        for (size_t value = 0; value < sizeof input / sizeof input[0]; ++value) {
            const uint64_t defined = value == 0 ? SKR_X64_SYSTEM_DEFINED_FLAGS
                                                : CMP_AF | CMP_ZF | CMP_DF;
            SkrX64SystemState state = {
                .registers = {[0] = input[value], [2] = old_rdx, [4] = DATA_VA + PAGE,
                              [8] = UINT64_C(0x0123456789abcdef), [10] = UINT64_C(0x89abcdef01234567)},
                .rip = CODE_VA, .rflags = flags, .defined_flags = defined
            };
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[2] = (width == 16 ? old_rdx & ~mask : 0) | (value == 2 ? mask : 0);
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                      length, &state, 1, mode, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == CODE_VA + length);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert(result.machine.flags == modeled_flags && state.defined_flags == defined);
            /* System Mode serializes undefined status bits as zero. */
            const uint64_t visible_flags = value == 0 ? flags
                : SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x410);
            assert(state.rflags == visible_flags);
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
        }
    }
}

static void verify_system_accumulator_widening(SkrX64RunMode mode) {
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    const uint64_t initial_flags = fixed | UINT64_C(0x454);
    const uint64_t modeled_flags = CMP_PF | CMP_AF | CMP_ZF | CMP_DF;
    const struct { uint8_t bytes[3]; unsigned length, width; } cases[] = {
        {{0x66, 0x98}, 2, 16},        /* CBW */
        {{0x98}, 1, 32},              /* CWDE */
        {{0x41, 0x98}, 2, 32},        /* REX.B does not change the accumulator. */
        {{0x48, 0x98}, 2, 64},        /* Linux CDQE */
        {{0x66, 0x4f, 0x98}, 3, 64}  /* REX.W wins over 66. */
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned width = cases[sample].width;
        const unsigned length = cases[sample].length;
        const uint64_t source_mask = UINT64_MAX >> (64 - width / 2);
        const uint64_t dest_mask = UINT64_MAX >> (64 - width);
        const uint64_t sign = (source_mask >> 1) + 1;
        const uint64_t input[] = {0, sign - 1, sign};
        const uint64_t output[] = {0, sign - 1, dest_mask ^ (sign - 1)};
        memcpy(fixture.code[0], cases[sample].bytes, length);
        for (size_t value = 0; value < sizeof input / sizeof input[0]; ++value) {
            const uint64_t upper = value == 2 ? UINT64_C(0x123456789abcdef0)
                                              : UINT64_C(0xfedcba9876543210);
            const uint64_t rax = (upper & ~source_mask) | input[value];
            const uint64_t defined = value == 0 ? SKR_X64_SYSTEM_DEFINED_FLAGS
                                                : CMP_CF | CMP_AF | CMP_DF;
            SkrX64SystemState state = {
                .registers = {[0] = rax, [2] = UINT64_C(0x7654321089abcdef),
                              [4] = DATA_VA + PAGE, [8] = UINT64_C(0x0123456789abcdef)},
                .rip = CODE_VA, .rflags = initial_flags, .defined_flags = defined
            };
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[0] = (width == 16 ? rax & ~dest_mask : 0) | output[value];
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                      length, &state, 1, mode, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == CODE_VA + length);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert(result.machine.flags == modeled_flags && state.defined_flags == defined);
            /* Undefined status bits are zero when System Mode exports RFLAGS. */
            const uint64_t visible_flags = value == 0 ? initial_flags : fixed | UINT64_C(0x410);
            assert(state.rflags == visible_flags);
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
        }
    }
}

static void verify_system_register_inc(SkrX64RunMode mode) {
    const uint64_t parity = UINT64_C(1) << 2;
    const uint64_t auxiliary = UINT64_C(1) << 4;
    const uint64_t zero = UINT64_C(1) << 6;
    const uint64_t negative = UINT64_C(1) << 7;
    const uint64_t overflow = UINT64_C(1) << 11;
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | (UINT64_C(1) << 10);
    const uint64_t seed_flags = parity | auxiliary | zero | negative | overflow;
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (unsigned wide = 0; wide <= 1; ++wide) {
        const unsigned reg = wide ? 11 : 8;
        const uint64_t sign = UINT64_C(1) << (wide ? 63 : 31);
        const uint64_t mask = wide ? UINT64_MAX : UINT32_MAX;
        const uint64_t upper = wide ? 0 : UINT64_C(0xfedcba9800000000);
        const struct { unsigned decrement; uint64_t before, after, flags; } cases[] = {
            {0, 0, 1, 0}, /* 41 FF C0 is the Linux INC R8D. */
            {0, 0x0f, 0x10, auxiliary},
            {0, sign - 1, sign, parity | auxiliary | negative | overflow},
            {0, mask, 0, parity | auxiliary | zero},
            {1, sign, sign - 1, parity | auxiliary | overflow} /* DEC remains /1. */
        };
        for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
            const uint8_t bytes[] = {
                wide ? 0x49 : 0x41, 0xff,
                (uint8_t)(0xc0 | (cases[sample].decrement << 3) | (reg & 7u))
            };
            memcpy(fixture.code[0], bytes, sizeof bytes);
            for (unsigned carry = 0; carry <= 1; ++carry) {
                for (unsigned defined = 0; defined <= 1; ++defined) {
                    SkrX64SystemState state = {
                        .registers = {[0] = UINT64_C(0x1122334455667788), [4] = DATA_VA + PAGE},
                        .rip = CODE_VA, .rflags = fixed | seed_flags | carry,
                        .defined_flags = CMP_DF | defined * CMP_CF
                    };
                    state.registers[reg] = upper | cases[sample].before;
                    uint64_t expected[16];
                    memcpy(expected, state.registers, sizeof expected);
                    expected[reg] = cases[sample].after;
                    SkrX64RunResult result;
                    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                              sizeof bytes, &state, 1, mode, &result) ==
                           SKR_X64_RUN_BUDGET_EXHAUSTED);
                    assert(result.instructions == 1 && state.rip == CODE_VA + sizeof bytes);
                    assert(!memcmp(state.registers, expected, sizeof expected));
                    assert(state.rflags == (fixed | cases[sample].flags | (carry & defined)));
                    assert((result.machine.flags & CMP_CF) == carry);
                    assert(state.defined_flags ==
                           ((SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_CF) | defined * CMP_CF));
                    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
                }
            }
        }
    }

    const struct { uint8_t bytes[3]; unsigned length; } rejected[] = {
        {{0x66, 0xff, 0xc0}, 3}, /* Word INC. */
        {{0x66, 0xff, 0x00}, 3}, /* Word memory INC. */
        {{0xfe, 0xc0}, 2}        /* Byte INC. */
    };
    UsirProgram program;
    usir_program_init(&program);
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        SkrX64LiftResult lift;
        assert(skr_x64_lift_block(rejected[sample].bytes, rejected[sample].length,
                                  CODE_VA, &program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    usir_program_free(&program);
}

static void verify_system_register_cmp_ax_immediate(SkrX64RunMode mode) {
    const uint64_t upper = UINT64_C(0xffeeddcc45670000);
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                               UINT64_C(0x400);
    const struct {
        uint8_t bytes[7];
        size_t length;
        uint64_t accumulator, flags;
    } cases[] = {
        {{0x66, 0x3d, 0x86, 0x80}, 4, UINT64_C(0x8000ffff), 0x000}, /* Linux absent PCI vendor. */
        {{0x66, 0x3d, 0x86, 0x80}, 4, upper | 0x8086, 0x044},
        {{0x66, 0x3d, 0x86, 0x80}, 4, upper | 0x0000, 0x011},
        {{0x66, 0x3d, 0x86, 0x80}, 4, upper | 0x0085, 0x015},
        {{0x66, 0x3d, 0x86, 0x80}, 4, upper | 0x0086, 0x885},
        {{0x66, 0x3d, 0x86, 0x80}, 4, upper | 0x8000, 0x091},
        {{0x3c, 0x86}, 2, upper | 0xab86, 0x044},                   /* Existing AL form. */
        {{0x3d, 0x86, 0x80, 0, 0}, 5, UINT64_C(0xffeeddcc00008086), 0x044}, /* EAX. */
        {{0x48, 0x3d, 0x86, 0x80, 0xff, 0xff}, 6, UINT64_C(0xffffffffffff8086), 0x044},
        {{0x66, 0x48, 0x3d, 0x86, 0x80, 0xff, 0xff}, 7, UINT64_C(0xffffffffffff8086), 0x044}
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const size_t length = cases[sample].length;
        memcpy(fixture.code[0], cases[sample].bytes, length);
        SkrX64SystemState state = {
            .registers = {[0] = cases[sample].accumulator, [4] = DATA_VA + PAGE,
                          [8] = UINT64_C(0x1234567890abcdef)},
            .rip = CODE_VA, .rflags = preserved | UINT64_C(0x8d5),
            .defined_flags = (sample & 1u) ? SKR_X64_SYSTEM_DEFINED_FLAGS : CMP_DF
        };
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  length, &state, 1, mode, &result) ==
               SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + length && !result.memory_width);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == (preserved | cases[sample].flags));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    for (size_t length = 1; length < cases[0].length; ++length) {
        assert(skr_x64_lift_block(cases[0].bytes, length, CODE_VA, &program, &lift) ==
               USIR_STATUS_UNSUPPORTED);
        assert(lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    const uint8_t unrelated_word_accumulator[] = {0x66, 0x05, 0x86, 0x80}; /* ADD AX,imm16. */
    assert(skr_x64_lift_block(unrelated_word_accumulator, sizeof unrelated_word_accumulator,
                              CODE_VA, &program, &lift) == USIR_STATUS_UNSUPPORTED);
    assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    usir_program_free(&program);
}

static void verify_system_register_and_word_immediate(SkrX64RunMode mode) {
    const uint64_t upper = UINT64_C(0xffeeddcc45670000);
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                           UINT64_C(0x400);
    const struct {
        uint8_t bytes[6];
        size_t length;
        unsigned destination;
        uint64_t input, output, flags;
    } cases[] = {
        {{0x66, 0x81, 0xe2, 0x80, 0}, 5, 2, 0xe0, 0x80, 0}, /* Linux AND DX,0x80. */
        {{0x66, 0x81, 0xe2, 0x80, 0}, 5, 2, upper | 0x007f, upper, 0x44},
        {{0x66, 0x81, 0xe2, 0x80, 0}, 5, 2, upper | 0xff81, upper | 0x0080, 0},
        {{0x66, 0x45, 0x81, 0xe2, 0, 0x80}, 6, 10, upper | 0x8123, upper | 0x8000, 0x84}
    };
    const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF;
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const size_t length = cases[sample].length;
        memcpy(fixture.code[0], cases[sample].bytes, length);
        SkrX64SystemState state = {
            .registers = {[0] = 0x18, [2] = UINT64_C(0xabcdef0123456789), [4] = DATA_VA + PAGE,
                          [10] = UINT64_C(0x1234567890abcdef)},
            .rip = CODE_VA, .rflags = fixed | UINT64_C(0x8d5),
            .defined_flags = (sample & 1u) ? SKR_X64_SYSTEM_DEFINED_FLAGS : CMP_DF
        };
        const unsigned destination = cases[sample].destination;
        state.registers[destination] = cases[sample].input;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[destination] = cases[sample].output;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  length, &state, 1, mode, &result) ==
               SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + length && !result.memory_width);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert((state.rflags & ~UINT64_C(0x10)) == (fixed | cases[sample].flags));
        assert(state.defined_flags == defined);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    for (size_t length = 1; length < cases[0].length; ++length) {
        assert(skr_x64_lift_block(cases[0].bytes, length, CODE_VA, &program, &lift) ==
               USIR_STATUS_UNSUPPORTED);
        assert(lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    const struct { uint8_t bytes[6]; size_t length; } rejected[] = {
        {{0x66, 0x81, 0x20, 0x80, 0}, 5},        /* AND word [RAX],imm16. */
        {{0x66, 0x83, 0xe2, 0x80}, 4},           /* AND DX,sign-extended imm8. */
        {{0xf0, 0x66, 0x81, 0xe2, 0x80, 0}, 6},  /* LOCK on a register. */
        {{0x64, 0x66, 0x81, 0xe2, 0x80, 0}, 6}   /* FS prefix on a register. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        assert(skr_x64_lift_block(rejected[sample].bytes, rejected[sample].length,
                                  CODE_VA, &program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    usir_program_free(&program);
}

static void verify_test_immediate_registers(SkrX64RunMode mode) {
    const struct { uint8_t code[7]; size_t length; unsigned flags; } cases[] = {
        {{0xf6, 0xc4, 0x80}, 3, CMP_SF},                       /* test ah,0x80 */
        {{0x40, 0xf6, 0xc4, 0x80}, 4, CMP_PF | CMP_ZF},        /* test spl,0x80 */
        {{0x41, 0xf6, 0xc0, 1}, 4, 0},                         /* test r8b,1 */
        {{0x66, 0x41, 0xf7, 0xc1, 0, 0x80}, 6, CMP_PF | CMP_SF}, /* test r9w,0x8000 */
        {{0xf7, 0xc0, 0, 0, 0, 0x80}, 6, CMP_PF | CMP_SF},    /* test eax,0x80000000 */
        {{0x49, 0xf7, 0xc2, 0, 0, 0, 0x80}, 7, CMP_PF},      /* sign extension reaches bit 62 */
        {{0x49, 0xf7, 0xc2, 0, 0, 0, 0x7f}, 7, CMP_PF | CMP_ZF}
    };
    const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF;
    Fixture fixture;
    init_fixture(&fixture);
    const size_t op = sizeof cmp_test_prepare_flags;
    memcpy(fixture.code[0], cmp_test_prepare_flags, op);
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        memcpy(fixture.code[0] + op, cases[sample].code, cases[sample].length);
        fixture.code[0][op + cases[sample].length] = 0xc3;
        const uint32_t carry_or_overflow[] = {UINT32_MAX, INT32_MAX};
        for (size_t seed = 0; seed < sizeof carry_or_overflow / sizeof carry_or_overflow[0]; ++seed) {
            uint64_t registers[16] = {
                [0] = UINT64_C(0x8000010080008040), [1] = carry_or_overflow[seed], [2] = 1,
                [4] = UINT64_C(0x1234567887654301), [8] = UINT64_C(0x3456890341998201),
                [9] = UINT64_C(0x9816271654328000), [10] = UINT64_C(0x4000000000000000)
            };
            SkrX64RunResult result;
            assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
            assert(result.instructions == 4 && result.guest_pc == CODE_VA + op + cases[sample].length + 1);
            registers[1] = (uint32_t)(carry_or_overflow[seed] + 1);
            assert(!memcmp(result.machine.registers, registers, sizeof registers));
            assert(result.machine.defined_flags == defined);
            assert((result.machine.flags & defined) == (cases[sample].flags | CMP_DF));
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
        }
    }
}

static void verify_paged_cmp_test_reads(SkrX64RunMode mode) {
    const struct {
        uint8_t code[7];
        unsigned length, width, flags;
        uint64_t memory;
        int is_test;
    } cases[] = {
        {{0x38, 0x23}, 2, 1, CMP_CF | CMP_PF | CMP_SF | CMP_OF, 1, 0}, /* cmp [rbx],ah */
        {{0x3a, 0x23}, 2, 1, CMP_AF | CMP_OF, 1, 0},                  /* cmp ah,[rbx] */
        {{0x40, 0x3a, 0x23}, 3, 1, CMP_PF | CMP_ZF, 1, 0},            /* cmp spl,[rbx] */
        {{0x48, 0x39, 3}, 3, 8, 0, UINT64_C(0xa1975482cf4980c3), 0},  /* cmp [rbx],rax */
        {{0x48, 0x3b, 3}, 3, 8, CMP_CF | CMP_PF | CMP_AF | CMP_SF,
         UINT64_C(0xa1975482cf4980c3), 0},                            /* cmp rax,[rbx] */
        {{0x80, 0x3b, 0xff}, 3, 1, CMP_PF | CMP_ZF, 0xff, 0},
        {{0x66, 0x81, 0x3b, 0x34, 0x92}, 5, 2, CMP_PF | CMP_ZF, 0x9234, 0},
        {{0x81, 0x3b, 0x78, 0x56, 0x34, 0x92}, 6, 4, CMP_PF | CMP_ZF, UINT32_C(0x92345678), 0},
        {{0x48, 0x81, 0x3b, 0x78, 0x56, 0x34, 0x92}, 7, 8, CMP_PF | CMP_ZF,
         UINT64_C(0xffffffff92345678), 0},
        {{0x48, 0x83, 0x3b, 0x80}, 4, 8, CMP_PF | CMP_ZF, UINT64_C(0xffffffffffffff80), 0},
        {{0x84, 0x23}, 2, 1, CMP_PF | CMP_ZF, 1, 1},                 /* test [rbx],ah */
        {{0x40, 0x84, 0x23}, 3, 1, 0, 1, 1},                         /* test [rbx],spl */
        {{0x66, 0x85, 3}, 3, 2, CMP_PF | CMP_SF, 0x8000, 1},
        {{0x85, 3}, 2, 4, CMP_PF | CMP_SF, UINT32_C(0x80000000), 1},
        {{0x48, 0x85, 3}, 3, 8, CMP_PF | CMP_SF, UINT64_C(0x8000000000000000), 1},
        {{0xf6, 3, 0x80}, 3, 1, CMP_SF, 0x80, 1},
        {{0x66, 0xf7, 3, 0, 0x80}, 5, 2, CMP_PF | CMP_SF, 0x8000, 1},
        {{0xf7, 3, 1, 0, 0, 0}, 6, 4, 0, UINT32_C(0x80000001), 1},
        {{0x48, 0xf7, 3, 0, 0, 0, 0x80}, 7, 8, CMP_PF | CMP_SF,
         UINT64_C(0x8000000000000000), 1}
    };

    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        const unsigned width = cases[sample].width;
        const size_t first = PAGE - (width == 1 ? 1 : width / 2);
        const size_t op = sizeof cmp_test_prepare_flags;
        memcpy(fixture.code[0], cmp_test_prepare_flags, op);
        memcpy(fixture.code[0] + op, cases[sample].code, cases[sample].length);
        fixture.code[0][op + cases[sample].length] = 0xc3;
        for (unsigned byte = 0; byte < width; ++byte) {
            size_t index = first + byte;
            fixture.data[index / PAGE][index % PAGE] = (uint8_t)(cases[sample].memory >> (byte * 8));
        }
        uint8_t before[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        put_entry(&fixture, 3, DATA_VA, get_entry(&fixture, 3, DATA_VA) & ~PTE_WRITE);
        put_entry(&fixture, 3, DATA_VA + PAGE, get_entry(&fixture, 3, DATA_VA + PAGE) & ~PTE_WRITE);
        uint64_t registers[16] = {
            [0] = UINT64_C(0xa1975482cf4980c2), [1] = UINT32_MAX,
            [2] = 1, [3] = DATA_VA + first, [4] = UINT64_C(0x1234567887654301)
        };
        SkrX64RunResult result;
        assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
        assert(result.instructions == 4 && result.guest_pc == CODE_VA + op + cases[sample].length + 1);
        registers[1] = 0; /* The ADD used to seed flags is the sole register write. */
        assert(!memcmp(result.machine.registers, registers, sizeof registers));
        const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS &
                                 ~(cases[sample].is_test ? (uint64_t)CMP_AF : 0);
        assert(result.machine.defined_flags == defined);
        assert((result.machine.flags & defined) == (cases[sample].flags | CMP_DF));
        assert(!memcmp(before, fixture.data, sizeof before));
        assert(leaf_ad(&fixture, DATA_VA) == PTE_ACCESSED);
        assert(leaf_ad(&fixture, DATA_VA + PAGE) == (width == 1 ? 0 : PTE_ACCESSED));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks >= 3);
    }
}

static void verify_paged_register_alu_memory_source(SkrX64RunMode mode) {
    const uint64_t and_input = UINT64_C(0xbcde567881cd8767);
    const struct {
        uint8_t code[7];
        unsigned length, width, destination, flags, undefined;
        uint64_t original, operand, value;
    } cases[] = {
        {{0x66, 0x44, 0x23, 0x0b}, 4, 2, 9, CMP_SF, CMP_AF, /* and r9w,[rbx] */
         and_input, UINT64_C(0x80f2), UINT64_C(0xbcde567881cd8062)},
        {{0x23, 3}, 2, 4, 0, CMP_SF, CMP_AF, /* and eax,[rbx] */
         and_input, UINT64_C(0x80000081), UINT64_C(0x80000001)},
        {{0x23, 3}, 2, 4, 0, CMP_PF | CMP_ZF, CMP_AF,
         and_input, UINT64_C(0x40000000), 0},
        {{0x4c, 0x23, 0x13}, 3, 8, 10, CMP_PF | CMP_SF, CMP_AF, /* and r10,[rbx] */
         and_input, UINT64_C(0x8000000800000003), UINT64_C(0x8000000800000003)},
        {{0x66, 0x44, 0x0b, 0x0b}, 4, 2, 9, CMP_SF, CMP_AF, /* or r9w,[rbx] */
         UINT64_C(0x1122334455668000), 0x0102, UINT64_C(0x1122334455668102)},
        {{0x0b, 3}, 2, 4, 0, CMP_PF | CMP_SF, CMP_AF, /* or eax,[rbx] */
         UINT64_C(0x1122334401020304), UINT64_C(0x80000001), UINT64_C(0x81020305)},
        {{0x4c, 0x0b, 0x13}, 3, 8, 10, CMP_PF | CMP_SF, CMP_AF, /* or r10,[rbx] */
         UINT64_C(0x8000000000000000), UINT64_C(0x1000000000000003), UINT64_C(0x9000000000000003)},
        {{0x66, 0x44, 0x03, 0x0b}, 4, 2, 9, CMP_CF | CMP_PF | CMP_AF | CMP_ZF, 0, /* add r9w,[rbx] */
         UINT64_C(0x112233445566feff), 0x101, UINT64_C(0x1122334455660000)},
        {{0x66, 0x03, 3}, 3, 2, 0, CMP_PF | CMP_AF | CMP_SF | CMP_OF, 0, /* add ax,[rbx] */
         UINT64_C(0xfedcba9876547eff), 0x101, UINT64_C(0xfedcba9876548000)},
        {{0x2a, 0x23}, 2, 1, 0, CMP_CF | CMP_PF | CMP_AF | CMP_SF, 0, /* sub ah,[rbx] */
         UINT64_C(0x1122334455660305), 4, UINT64_C(0x112233445566ff05)},
        {{0x40, 0x2a, 0x23}, 3, 1, 4, CMP_CF | CMP_AF | CMP_SF, 0, /* sub spl,[rbx] */
         UINT64_C(0x8877665544332202), 4, UINT64_C(0x88776655443322fe)},
        {{0x66, 0x44, 0x2b, 0x0b}, 4, 2, 9, CMP_CF | CMP_PF | CMP_AF | CMP_SF, 0, /* sub r9w,[rbx] */
         UINT64_C(0x1122334455660000), 1, UINT64_C(0x112233445566ffff)},
        {{0x66, 0x2b, 3}, 3, 2, 0, CMP_PF | CMP_AF | CMP_OF, 0, /* sub ax,[rbx] */
         UINT64_C(0xfedcba9876548000), 1, UINT64_C(0xfedcba9876547fff)},
        {{0x03, 3}, 2, 4, 0, CMP_CF | CMP_AF, 0, /* add eax,[rbx] */
         UINT64_C(0xa1975482fffeffff), 0x10002, 1},
        {{0x2b, 3}, 2, 4, 0, CMP_PF | CMP_AF | CMP_OF, 0, /* sub eax,[rbx] */
         UINT64_C(0xa197548280000000), 1, UINT64_C(0x7fffffff)},
        {{0x4c, 0x03, 0x13}, 3, 8, 10, CMP_PF | CMP_AF | CMP_SF | CMP_OF, 0, /* add r10,[rbx] */
         UINT64_C(0x7fffffffffffffff), 1, UINT64_C(0x8000000000000000)},
        {{0x4c, 0x2b, 0x15, 0xf2, 0x2f, 0, 0}, 7, 8, 10, CMP_CF | CMP_PF | CMP_AF | CMP_SF, 0,
         UINT64_C(0x100000000), UINT64_C(0x100000001), UINT64_MAX} /* sub r10,[rip+0x2ff2] */
    };
    const size_t op = sizeof cmp_test_prepare_flags;
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], cmp_test_prepare_flags, op);
        memcpy(fixture.code[0] + op, cases[sample].code, cases[sample].length);
        fixture.code[0][op + cases[sample].length] = 0xc3;
        const unsigned width = cases[sample].width;
        const size_t first = PAGE - (width == 1 ? 1 : width / 2);
        for (unsigned byte = 0; byte < width; ++byte) {
            size_t index = first + byte;
            fixture.data[index / PAGE][index % PAGE] = (uint8_t)(cases[sample].operand >> (byte * 8));
        }
        uint8_t before[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        put_entry(&fixture, 3, DATA_VA, get_entry(&fixture, 3, DATA_VA) & ~PTE_WRITE);
        put_entry(&fixture, 3, DATA_VA + PAGE, get_entry(&fixture, 3, DATA_VA + PAGE) & ~PTE_WRITE);
        uint64_t registers[16] = {
            [1] = sample % 2 ? INT32_MAX : UINT32_MAX, [2] = 1, [3] = DATA_VA + first
        };
        registers[cases[sample].destination] = cases[sample].original;
        SkrX64RunResult result;
        assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
        assert(result.instructions == 4 && result.guest_pc == CODE_VA + op + cases[sample].length + 1);
        registers[1] = (uint32_t)(registers[1] + 1);
        registers[cases[sample].destination] = cases[sample].value;
        assert(!memcmp(result.machine.registers, registers, sizeof registers));
        const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)cases[sample].undefined;
        assert(result.machine.defined_flags == defined);
        assert((result.machine.flags & defined) == (cases[sample].flags | CMP_DF));
        assert(!memcmp(before, fixture.data, sizeof before));
        assert(leaf_ad(&fixture, DATA_VA) == PTE_ACCESSED);
        assert(leaf_ad(&fixture, DATA_VA + PAGE) == (width == 1 ? 0 : PTE_ACCESSED));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks >= 3);
    }
}

static void verify_paged_read_alu_faults(SkrX64RunMode mode) {
    const struct { uint8_t code[5]; size_t length; unsigned width; } cases[] = {
        {{0x48, 0x3b, 3}, 3, 8},            /* cmp rax,[rbx] */
        {{0x48, 0x85, 3}, 3, 8},            /* test [rbx],rax */
        {{0x66, 0xf7, 3, 0, 0x80}, 5, 2},   /* test word [rbx],0x8000 */
        {{0x66, 0x23, 3}, 3, 2},            /* and ax,[rbx] */
        {{0x48, 0x0b, 3}, 3, 8},            /* or rax,[rbx] */
        {{0x66, 0x03, 3}, 3, 2},            /* add ax,[rbx] */
        {{0x48, 0x2b, 3}, 3, 8}             /* sub rax,[rbx] */
    };
    const uint64_t before_flags = CMP_CF | CMP_PF | CMP_AF | CMP_ZF | CMP_DF;
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        const size_t op = sizeof cmp_test_prepare_flags;
        memcpy(fixture.code[0], cmp_test_prepare_flags, op);
        memcpy(fixture.code[0] + op, cases[sample].code, cases[sample].length);
        fixture.code[0][op + cases[sample].length] = 0xc3;
        uint8_t before[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        unsigned calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                                    SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                                    observed_read, observed_write) == SKR_MACHINE_OK);
        const uint64_t first_entry = get_entry(&fixture, 3, DATA_VA);
        const uint64_t fault_address = DATA_VA + PAGE;
        for (unsigned mmio = 0; mmio <= 1; ++mmio) {
            uint64_t entry = mmio ? MMIO_PA | PTE_PRESENT | PTE_USER | PTE_NX : 0;
            put_entry(&fixture, 3, fault_address, entry);
            uint64_t registers[16] = {
                [0] = UINT64_C(0x8877665544332211), [1] = UINT32_MAX,
                [2] = 1, [3] = fault_address - (mmio ? 0 : cases[sample].width / 2)
            };
            SkrX64RunResult result;
            const SkrX64RunStatus expected = mmio ? SKR_X64_RUN_MEMORY_FAULT : SKR_X64_RUN_PAGE_FAULT;
            assert(run(&fixture, CODE_VA, registers, mode, &result) == expected);
            assert(result.instructions == 2 && result.guest_pc == CODE_VA + op);
            assert(result.memory_address == fault_address && result.memory_width == cases[sample].width);
            if (mmio) {
                assert(result.mmu_status == SKR_X64_MMU_OK && result.memory_status == SKR_MACHINE_NOT_RAM);
            } else {
                assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.linear_address == fault_address);
                assert(result.mmu.page_fault_error == SKR_X64_MMU_PF_USER);
            }
            registers[1] = 0;
            assert(!memcmp(result.machine.registers, registers, sizeof registers));
            assert(result.machine.flags == before_flags);
            assert(result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
            assert(!memcmp(before, fixture.data, sizeof before) && !calls && !result.mmio_accesses);
            assert(get_entry(&fixture, 3, DATA_VA) == first_entry);
            assert(get_entry(&fixture, 3, fault_address) == entry);
        }
    }
}

static void verify_test_immediate_rip_fetch(SkrX64RunMode mode) {
    /* The displacement is relative to the byte after the four-byte immediate. */
    uint8_t bytes[] = {0x48, 0xf7, 0x05, 0, 0, 0, 0, 0, 0, 0, 0x80};
    const size_t first = PAGE - 8;
    const unsigned offset = 0x11a;
    const uint64_t rip = CODE_VA + first;
    const uint64_t operand = DATA_VA + offset;
    const uint32_t disp = (uint32_t)(operand - (rip + sizeof bytes));
    for (unsigned byte = 0; byte < 4; ++byte) bytes[3 + byte] = (uint8_t)(disp >> (byte * 8));
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code[0] + first, bytes, 8);
    memcpy(fixture.code[1], bytes + 8, sizeof bytes - 8);
    fixture.code[1][sizeof bytes - 8] = 0xc3;
    memset(fixture.data[0] + offset - 4, 0, 12);
    fixture.data[0][offset + 7] = 0x80;
    const uint64_t data_leaf = get_entry(&fixture, 3, DATA_VA) & ~PTE_WRITE;
    put_entry(&fixture, 3, DATA_VA, data_leaf);
    const uint64_t code_leaf = get_entry(&fixture, 3, CODE_VA + PAGE);
    put_entry(&fixture, 3, CODE_VA + PAGE, 0);
    const uint64_t registers[16] = {[0] = UINT64_C(0x123456789abcdef0)};
    SkrX64RunResult result;

    assert(run(&fixture, rip, registers, mode, &result) == SKR_X64_RUN_PAGE_FAULT);
    assert(!result.instructions && result.guest_pc == rip);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.linear_address == CODE_VA + PAGE);
    assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_USER | SKR_X64_MMU_PF_INSTRUCTION));
    assert(!result.machine.flags && result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(!memcmp(result.machine.registers, registers, sizeof registers));
    assert(get_entry(&fixture, 3, DATA_VA) == data_leaf);

    put_entry(&fixture, 3, CODE_VA + PAGE, code_leaf);
    assert(run(&fixture, rip, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 2 && result.guest_pc == rip + sizeof bytes + 1);
    const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF;
    assert(result.machine.defined_flags == defined && (result.machine.flags & defined) == (CMP_PF | CMP_SF));
    assert(!memcmp(result.machine.registers, registers, sizeof registers));
    assert(get_entry(&fixture, 3, DATA_VA) == (data_leaf | PTE_ACCESSED));
    assert(!leaf_ad(&fixture, DATA_VA + PAGE));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_segmented_dword_or(SkrX64RunMode mode) {
    /* GS offset 0x2020 from code start, base shifts it to the second page. */
    const uint8_t code[] = {0x65, 0x09, 0x3d, 0x19, 0x20, 0, 0};
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code[0], code, sizeof code);
    uint8_t *word = fixture.data[1] + 0x20;
    memcpy(word, (const uint8_t[]){1, 0, 0, 0x80}, 4);
    uint8_t expected[2][PAGE];
    memcpy(expected, fixture.data, sizeof expected);
    expected[1][0x20] = 3;
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig system = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    SkrX64SystemState state = {
        .registers = {[7] = UINT64_C(0xdeadbeef00000002)}, .rip = CODE_VA,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0xc51),
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .segment_bases = {.gs = PAGE}
    };
    const SkrX64SystemState initial = state;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &system, CODE_VA, sizeof code,
                              &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert((state.rflags & ~UINT64_C(0x10)) == (SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x484)));
    assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
    assert(!leaf_ad(&fixture, DATA_VA));
    assert(leaf_ad(&fixture, DATA_VA + PAGE) == (PTE_ACCESSED | PTE_DIRTY));
}

static void verify_segmented_qword_add(SkrX64RunMode mode) {
    /* GS:RIP+0x2018 is shifted onto the second data page. REX.R selects R15. */
    const uint8_t code[] = {0x65, 0x4c, 0x01, 0x3d, 0x18, 0x20, 0, 0};
    const uint64_t target = DATA_VA + PAGE + 0x20;
    const struct { uint64_t old, add, sum, flags; } cases[] = {
        /* state.rflags uses architectural x86 bit positions, not USIR CMP_* bits. */
        {UINT64_MAX, 1, 0, UINT64_C(0x055)},
        {UINT64_C(0x7fffffffffffffff), 1, UINT64_C(0x8000000000000000),
         UINT64_C(0x894)},
        {UINT64_C(0x100000000), 2, UINT64_C(0x100000002), 0},
        /* Complementary flags checked against native x86-64 ADDQ. */
        {UINT64_C(0xf), 1, UINT64_C(0x10), UINT64_C(0x010)},
        {UINT64_MAX, 2, 1, UINT64_C(0x011)},
        {UINT64_C(0x8000000000000000), UINT64_C(0x8000000000000000), 0,
         UINT64_C(0x845)},
        {UINT64_C(0x7ffffffffffffffe), 1, UINT64_C(0x7fffffffffffffff),
         UINT64_C(0x004)}
    };
    for (size_t i=0;i<sizeof cases/sizeof cases[0];++i) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0],code,sizeof code);
        for (unsigned b=0;b<8;++b)
            fixture.data[1][0x20+b]=(uint8_t)(cases[i].old>>(8*b));
        uint8_t before[2][PAGE], expected[2][PAGE];
        memcpy(before,fixture.data,sizeof before);
        memcpy(expected,before,sizeof expected);
        for (unsigned b=0;b<8;++b)
            expected[1][0x20+b]=(uint8_t)(cases[i].sum>>(8*b));
        SkrX64Lapic lapic={0};
        assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
        const SkrX64SystemConfig system={.idt={.cs=8,.ss=16},.lapic=&lapic};
        const uint64_t fixed=SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
        const SkrX64SystemState initial={
            .registers={[15]=cases[i].add}, .rip=CODE_VA,
            .rflags=fixed | UINT64_C(0x8d5),
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS, .segment_bases={.gs=PAGE}
        };
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        const uint64_t leaf=get_entry(&fixture,3,target);
        put_entry(&fixture,3,target,leaf & ~PTE_WRITE);
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&system,CODE_VA,sizeof code,
              &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip==CODE_VA && state.cr2==target);
        assert(result.mmu.page_fault_error==(SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(state.rflags==initial.rflags && state.defined_flags==initial.defined_flags);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(!memcmp(fixture.data,before,sizeof before));
        assert(get_entry(&fixture,3,target)==(leaf & ~PTE_WRITE));
        put_entry(&fixture,3,target,leaf);
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&system,CODE_VA,sizeof code,
              &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+sizeof code);
        assert(result.memory_address==target && result.memory_width==8);
        assert(state.rflags==(fixed | cases[i].flags));
        assert(state.defined_flags==SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(!memcmp(fixture.data,expected,sizeof expected));
        assert(!leaf_ad(&fixture,DATA_VA));
        assert(leaf_ad(&fixture,target)==(PTE_ACCESSED | PTE_DIRTY));
        if (mode==SKR_X64_RUN_NATIVE) assert(result.native_blocks==1);
    }
}

static void verify_word_memory_sar_one(SkrX64RunMode mode) {
    const uint8_t code[] = {0x66, 0x41, 0xd1, 0x7c, 0x24, 0x1c};
    const struct { uint16_t old, shifted; uint64_t flags; } cases[] = {
        {0x0000, 0x0000, 0x044}, {0x0001, 0x0000, 0x045},
        {0x8001, 0xc000, 0x085}, {0x8000, 0xc000, 0x084},
        {0xffff, 0xffff, 0x085}, {0x7fff, 0x3fff, 0x005},
        {0x0002, 0x0001, 0x000}
    };
    const uint64_t target = DATA_VA + 0x1c;
    for (size_t i=0; i<sizeof cases/sizeof cases[0]; ++i) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], code, sizeof code);
        fixture.data[0][0x1c] = (uint8_t)cases[i].old;
        fixture.data[0][0x1d] = (uint8_t)(cases[i].old >> 8);
        uint8_t before[2][PAGE], expected[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        memcpy(expected, before, sizeof expected);
        expected[0][0x1c] = (uint8_t)cases[i].shifted;
        expected[0][0x1d] = (uint8_t)(cases[i].shifted >> 8);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
        const SkrX64SystemConfig system = {.idt={.cs=8,.ss=16},.lapic=&lapic};
        const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
        const SkrX64SystemState initial = {
            .registers={[12]=DATA_VA}, .rip=CODE_VA,
            .rflags=fixed | UINT64_C(0x8d5),
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        const uint64_t leaf=get_entry(&fixture,3,target);
        put_entry(&fixture,3,target,leaf & ~PTE_WRITE);
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&system,CODE_VA,sizeof code,
                  &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip==CODE_VA && state.cr2==target);
        assert(result.mmu.page_fault_error==(SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(state.rflags==initial.rflags && state.defined_flags==initial.defined_flags);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(!memcmp(fixture.data,before,sizeof before));
        assert(get_entry(&fixture,3,target)==(leaf & ~PTE_WRITE));
        put_entry(&fixture,3,target,leaf);
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&system,CODE_VA,sizeof code,
                  &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+sizeof code);
        assert(result.memory_address==target && result.memory_width==2);
        assert(state.rflags==(fixed | cases[i].flags));
        assert(state.defined_flags==(SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(!memcmp(fixture.data,expected,sizeof expected));
        assert(leaf_ad(&fixture,target)==(PTE_ACCESSED | PTE_DIRTY));
        assert(!leaf_ad(&fixture,DATA_VA+PAGE));
        if (mode==SKR_X64_RUN_NATIVE) assert(result.native_blocks==1);
    }
}

static void verify_word_memory_sar_split(SkrX64RunMode mode) {
    const uint8_t code[] = {0x66, 0x41, 0xd1, 0x7c, 0x24, 0x1c};
    const uint64_t target = DATA_VA + PAGE - 1;
    for (unsigned scenario = 0; scenario < 4; ++scenario) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], code, sizeof code);
        fixture.data[0][PAGE-1] = 1;
        fixture.data[1][0] = 0x80;
        uint8_t before[2][PAGE], expected[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        memcpy(expected, before, sizeof expected);
        expected[0][PAGE-1] = 0;
        expected[1][0] = 0xc0;
        unsigned calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
               observed_read, observed_write) == SKR_MACHINE_OK);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt={.cs=8,.ss=16},.lapic=&lapic};
        const uint64_t fixed=SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
        const SkrX64SystemState initial = {
            .registers={[12]=target-0x1c}, .rip=CODE_VA,
            .rflags=fixed | UINT64_C(0x8d5), .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        const uint64_t first=get_entry(&fixture,3,DATA_VA);
        const uint64_t second=get_entry(&fixture,3,DATA_VA+PAGE);
        const uint64_t mmio=MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX;
        const uint64_t bad_first = scenario==3 ? mmio : first;
        const uint64_t bad_second = scenario==0 ? 0 : scenario==1 ? second & ~PTE_WRITE :
                                    scenario==2 ? mmio : second;
        put_entry(&fixture,3,DATA_VA,bad_first);
        put_entry(&fixture,3,DATA_VA+PAGE,bad_second);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
               sizeof code,&state,1,mode,&result)==
               (scenario>=2 ? SKR_X64_RUN_MEMORY_FAULT : SKR_X64_RUN_INTERRUPT_FAULT));
        assert(!result.instructions && state.rip==CODE_VA);
        assert(result.memory_width==2);
        if (scenario>=2) {
            assert(result.memory_status==SKR_MACHINE_NOT_RAM);
        } else {
            assert(state.cr2==DATA_VA+PAGE && result.mmu_status==SKR_X64_MMU_PAGE_FAULT);
            assert(result.mmu.page_fault_error==(SKR_X64_MMU_PF_WRITE |
                   (scenario==1 ? SKR_X64_MMU_PF_PRESENT : 0)));
        }
        assert(!calls && !result.mmio_accesses);
        assert(state.rflags==initial.rflags && state.defined_flags==initial.defined_flags);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(!memcmp(fixture.data,before,sizeof before));
        assert(get_entry(&fixture,3,DATA_VA)==bad_first);
        assert(get_entry(&fixture,3,DATA_VA+PAGE)==bad_second);
        put_entry(&fixture,3,DATA_VA,first);
        put_entry(&fixture,3,DATA_VA+PAGE,second);
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
               sizeof code,&state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+sizeof code);
        assert(result.memory_address==target && result.memory_width==2);
        assert(state.rflags==(fixed | UINT64_C(0x085)));
        assert(state.defined_flags==(SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(!memcmp(fixture.data,expected,sizeof expected));
        assert(get_entry(&fixture,3,DATA_VA)==(first | PTE_ACCESSED | PTE_DIRTY));
        assert(get_entry(&fixture,3,DATA_VA+PAGE)==(second | PTE_ACCESSED | PTE_DIRTY));
        assert(!calls && !result.mmio_accesses);
        if (mode==SKR_X64_RUN_NATIVE) assert(result.native_blocks==1);
    }
}

static void verify_word_memory_sar_scope(SkrX64RunMode mode) {
    const struct { uint8_t code[8]; size_t size; } rejected[] = {
        {{0x66,0x41,0xd1,0x6c,0x24,0x1c},6}, /* SHR word. */
        {{0x41,0xd1,0x7c,0x24,0x1c},5},        /* SAR dword. */
        {{0x49,0xd1,0x7c,0x24,0x1c},5},        /* SAR qword. */
        {{0x65,0x66,0x41,0xd1,0x7c,0x24,0x1c},7}, /* GS. */
        {{0xf0,0x66,0x41,0xd1,0x7c,0x24,0x1c},7}, /* LOCK. */
        {{0x66,0x41,0xc1,0x7c,0x24,0x1c,1},7} /* Immediate-count form. */
    };
    Fixture fixture;
    init_fixture(&fixture);
    uint8_t before[2][PAGE];
    memcpy(before,fixture.data,sizeof before);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={
        .registers={[12]=DATA_VA}, .rip=CODE_VA,
        .rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0xcd5),
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS, .segment_bases={.gs=PAGE}
    };
    for (size_t i=0;i<sizeof rejected/sizeof rejected[0];++i) {
        memcpy(fixture.code[0],rejected[i].code,rejected[i].size);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
               rejected[i].size,&state,1,mode,&result)==SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && !result.memory_width && state.rip==CODE_VA);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(state.rflags==initial.rflags && state.defined_flags==initial.defined_flags);
        assert(!memcmp(fixture.data,before,sizeof before));
        assert(!leaf_ad(&fixture,DATA_VA) && !leaf_ad(&fixture,DATA_VA+PAGE));
    }
}

static void verify_segmented_add_decode_scope(SkrX64RunMode mode) {
    const struct { uint8_t code[10]; size_t size; } rejected[] = {
        {{0x65, 0x4c, 0x01, 0x38}, 4},                      /* GS:[RAX], not RIP-relative. */
        {{0x65, 0x4c, 0x01, 0x3c, 0x20}, 5},                /* GS:[RAX] through SIB. */
        {{0x64, 0x4c, 0x01, 0x3d, 0x18, 0x20, 0, 0}, 8},   /* FS RIP-relative. */
        {{0x65, 0x44, 0x01, 0x3d, 0x18, 0x20, 0, 0}, 8},   /* GS dword memory ADD. */
        {{0x65, 0x4c, 0x01, 0xf8}, 4},                      /* GS on register ADD. */
        {{0xf0, 0x65, 0x4c, 0x01, 0x3d, 0x17, 0x20, 0, 0}, 9} /* LOCK with GS. */
    };
    Fixture fixture;
    init_fixture(&fixture);
    memset(fixture.data[0], 0x51, PAGE);
    memset(fixture.data[1], 0xc7, PAGE);
    uint8_t before[2][PAGE];
    memcpy(before, fixture.data, sizeof before);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    const SkrX64SystemState initial = {
        .registers = {[0] = DATA_VA + 0x20, [4] = DATA_VA + PAGE, [15] = 3},
        .rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x8d5),
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .segment_bases = {.gs = PAGE, .fs = PAGE}
    };
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; ++i) {
        memcpy(fixture.code[0], rejected[i].code, rejected[i].size);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  rejected[i].size, &state, 1, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && !result.memory_width && state.rip == CODE_VA);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data, before, sizeof before));
        assert(!leaf_ad(&fixture, DATA_VA) && !leaf_ad(&fixture, DATA_VA + PAGE));
    }
}

static void verify_gs_indexed_qword_add(SkrX64RunMode mode) {
    const uint8_t code[] = {0x65,0x48,0x01,0x04,0xd5,0x40,0x05,0x03,0x00};
    const size_t offset=0x18;
    const uint64_t target=DATA_VA+PAGE+offset;
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code[0],code,sizeof code);
    memset(fixture.data[0],0x2a,PAGE);
    memset(fixture.data[1],0x40,PAGE);
    const uint8_t seeds[]={0x04,0x40,0x40,0x40,0x11,0x40,0x40,0x40};
    memcpy(fixture.data[1]+offset,seeds,sizeof seeds);
    uint8_t before[2][PAGE],expected[2][PAGE];
    memcpy(before,fixture.data,sizeof before);
    memcpy(expected,before,sizeof expected);
    expected[1][offset]=0x06;
    expected[1][offset+4]=0x12;
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={
        .registers={[0]=UINT64_C(0x100000002),[2]=3,[5]=DATA_VA+0x180},
        .rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0xcd5),
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .segment_bases={.gs=DATA_VA+PAGE-0x30540}
    };
    SkrX64SystemState state=initial;
    SkrX64RunResult result;
    const uint64_t leaf=get_entry(&fixture,3,target);
    put_entry(&fixture,3,target,leaf & ~PTE_WRITE);
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
                           sizeof code,&state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.cr2==target);
    assert(result.mmu.page_fault_error==(SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
    assert(!memcmp(fixture.data,before,sizeof before));
    assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
    assert(state.rflags==initial.rflags && state.defined_flags==initial.defined_flags);
    put_entry(&fixture,3,target,leaf);
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,
                           sizeof code,&state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions==1 && state.rip==CODE_VA+sizeof code);
    assert(result.memory_address==target && result.memory_width==8);
    assert(!memcmp(fixture.data,expected,sizeof expected));
    assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
    assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x404)));
    assert(state.defined_flags==SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(!leaf_ad(&fixture,DATA_VA));
    assert(leaf_ad(&fixture,target)==(PTE_ACCESSED | PTE_DIRTY));
    if(mode==SKR_X64_RUN_NATIVE)assert(result.native_blocks==1);
}

static void verify_segmented_read_alu(SkrX64RunMode mode) {
    const uint8_t code[] = {
        0x64, 0x3a, 0x23,                          /* cmp ah,fs:[rbx] */
        0x65, 0x40, 0x84, 0x23,                    /* test gs:[rbx],spl */
        0x65, 0x48, 0xf7, 0x43, 8, 0, 0, 0, 0x80, /* test qword gs:[rbx+8],0x80000000 */
        0x64, 0x66, 0x23, 0x43, 1,                 /* and ax,fs:[rbx+1] */
        0x64, 0x66, 0x44, 0x03, 0x43, 4,           /* add r8w,fs:[rbx+4] */
        0x65, 0x4c, 0x2b, 0x53, 0x10,             /* sub r10,gs:[rbx+0x10] */
        0xf4
    };
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code[0], code, sizeof code);
    fixture.data[0][0xa0] = 0x80;
    fixture.data[0][0xa1] = 0x82;
    fixture.data[0][0xa2] = 0;
    fixture.data[0][0xa4] = 1;
    fixture.data[0][0xa5] = 0;
    fixture.data[1][0xc0] = 1;
    fixture.data[1][0xcf] = 0x80;
    memset(fixture.data[1] + 0xd0, 0, 8);
    fixture.data[1][0xd0] = 2;
    fixture.data[1][0xd4] = 1;
    uint8_t before[2][PAGE];
    memcpy(before, fixture.data, sizeof before);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig system = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    SkrX64SystemState state = {
        .registers = {[0] = UINT64_C(0x11223344556680c2), [3] = 0x70,
                      [4] = UINT64_C(0x1234567887654301), [8] = UINT64_C(0x2233445566777fff),
                      [10] = UINT64_C(0x100000001)},
        .rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x411),
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .segment_bases = {.fs = DATA_VA + 0x30, .gs = DATA_VA + PAGE + 0x50}
    };
    const SkrX64SystemState initial = state;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &system, CODE_VA, sizeof code,
                              &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + 3);
    assert(state.rflags == (SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x444)));
    assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(leaf_ad(&fixture, DATA_VA) == PTE_ACCESSED && !leaf_ad(&fixture, DATA_VA + PAGE));

    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &system, CODE_VA, sizeof code,
                              &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + 7);
    assert((state.rflags & ~UINT64_C(0x10)) == (SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400)));
    assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));

    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &system, CODE_VA, sizeof code,
                              &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + 16);
    assert((state.rflags & ~UINT64_C(0x10)) == (SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x484)));
    assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));

    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &system, CODE_VA, sizeof code,
                              &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + 21);
    assert((state.rflags & ~UINT64_C(0x10)) == (SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x404)));
    assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
    uint64_t expected[16];
    memcpy(expected, initial.registers, sizeof expected);
    expected[0] = UINT64_C(0x1122334455660082);
    assert(!memcmp(state.registers, expected, sizeof expected));

    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &system, CODE_VA, sizeof code,
                              &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + 27);
    assert(state.rflags == (SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0xc94)));
    assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    expected[8] = UINT64_C(0x2233445566778000);
    assert(!memcmp(state.registers, expected, sizeof expected));

    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &system, CODE_VA, sizeof code,
                              &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code - 1);
    assert(state.rflags == (SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x495)));
    assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    expected[10] = UINT64_MAX;
    assert(!memcmp(state.registers, expected, sizeof expected));
    assert(!memcmp(before, fixture.data, sizeof before));
    assert(leaf_ad(&fixture, DATA_VA) == PTE_ACCESSED && leaf_ad(&fixture, DATA_VA + PAGE) == PTE_ACCESSED);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_paged_cmov_conditions(SkrX64RunMode mode) {
    /* Each bitmap records the independently expected 0F 40..4F predicates after ADD ECX,1. */
    const struct { uint32_t ecx; uint64_t flags; unsigned taken; } seeds[] = {
        {UINT32_MAX, CMP_CF | CMP_PF | CMP_AF | CMP_ZF, 0x6656}, /* NO B E BE NS P GE LE */
        {INT32_MAX, CMP_PF | CMP_AF | CMP_SF | CMP_OF, 0xa5a9}, /* O AE NE A S P GE G */
        {UINT32_C(0x80000000), CMP_SF, 0x59aa}                  /* NO AE NE A S NP L LE */
    };
    const uint64_t original = UINT64_C(0xabcdef0123456789);
    const uint64_t source = UINT64_C(0x8877665544332211);
    for (unsigned width = 2; width <= 8; width *= 2) {
        const uint64_t mask = UINT64_MAX >> (64 - width * 8);
        const uint64_t retained = width == 2 ? original & ~mask : 0;
        const size_t first = PAGE - width / 2;
        for (size_t seed = 0; seed < sizeof seeds / sizeof seeds[0]; ++seed) {
            for (unsigned condition = 0; condition < 16; ++condition) {
                for (unsigned memory = 0; memory <= 1; ++memory) {
                    Fixture fixture;
                    init_fixture(&fixture);
                    size_t end = sizeof cmp_test_prepare_flags;
                    memcpy(fixture.code[0], cmp_test_prepare_flags, end);
                    if (width != 4) fixture.code[0][end++] = width == 2 ? 0x66 : 0x48;
                    fixture.code[0][end++] = 0x0f;
                    fixture.code[0][end++] = (uint8_t)(0x40 + condition);
                    fixture.code[0][end++] = memory ? 0x03 : 0xc6; /* [rbx] or rsi */
                    fixture.code[0][end++] = 0xc3;
                    for (unsigned byte = 0; byte < width; ++byte) {
                        size_t index = first + byte;
                        fixture.data[index / PAGE][index % PAGE] = (uint8_t)(source >> (byte * 8));
                    }
                    put_entry(&fixture, 3, DATA_VA, get_entry(&fixture, 3, DATA_VA) & ~PTE_WRITE);
                    put_entry(&fixture, 3, DATA_VA + PAGE, get_entry(&fixture, 3, DATA_VA + PAGE) & ~PTE_WRITE);
                    uint8_t expected_memory[2][PAGE];
                    memcpy(expected_memory, fixture.data, sizeof expected_memory);
                    uint64_t registers[16] = {
                        [0] = original, [1] = seeds[seed].ecx, [2] = 1,
                        [3] = DATA_VA + first, [6] = source
                    };
                    SkrX64RunResult result;
                    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
                    assert(result.instructions == 4 && result.guest_pc == CODE_VA + end);
                    const int take = (seeds[seed].taken >> condition) & 1;
                    registers[0] = retained | ((take ? source : original) & mask);
                    registers[1] = seeds[seed].ecx + UINT32_C(1);
                    assert(!memcmp(result.machine.registers, registers, sizeof registers));
                    assert(result.machine.flags == (seeds[seed].flags | CMP_DF));
                    assert(result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
                    assert(!memcmp(fixture.data, expected_memory, sizeof expected_memory));
                    assert(leaf_ad(&fixture, DATA_VA) == (memory ? PTE_ACCESSED : 0));
                    assert(leaf_ad(&fixture, DATA_VA + PAGE) == (memory ? PTE_ACCESSED : 0));
                    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
                }
            }
        }
    }
}

static void verify_paged_cmov_false_read_fault(SkrX64RunMode mode) {
    const uint8_t code[] = {0x0f, 0x44, 0x03, 0xc3}; /* cmove eax,[rbx]; ret */
    const uint64_t flags = CMP_DF | CMP_SF;
    Fixture fixture;
    init_fixture(&fixture);
    const size_t op = sizeof cmp_test_prepare_flags;
    memcpy(fixture.code[0], cmp_test_prepare_flags, op);
    memcpy(fixture.code[0] + op, code, sizeof code);
    const uint64_t second_entry = get_entry(&fixture, 3, DATA_VA + PAGE) & ~PTE_WRITE;
    put_entry(&fixture, 3, DATA_VA + PAGE, 0);
    uint8_t before[2][PAGE];
    memcpy(before, fixture.data, sizeof before);
    const uint64_t registers[16] = {
        [0] = UINT64_C(0xabcdef0123456789), [1] = UINT32_C(0x80000000),
        [2] = 1, [3] = DATA_VA + PAGE - 2
    };
    uint64_t expected[16];
    memcpy(expected, registers, sizeof expected);
    expected[1] = UINT32_C(0x80000001);
    SkrX64RunResult result;

    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_PAGE_FAULT);
    assert(result.instructions == 2 && result.guest_pc == CODE_VA + op);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.page_fault_error == SKR_X64_MMU_PF_USER);
    assert(result.mmu.linear_address == DATA_VA + PAGE);
    assert(result.memory_address == DATA_VA + PAGE && result.memory_width == 4);
    assert(!memcmp(result.machine.registers, expected, sizeof expected));
    assert(result.machine.flags == flags && result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(!memcmp(fixture.data, before, sizeof before));
    assert(!leaf_ad(&fixture, DATA_VA) && !leaf_ad(&fixture, DATA_VA + PAGE));

    put_entry(&fixture, 3, DATA_VA + PAGE, second_entry);
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 4 && result.guest_pc == CODE_VA + op + sizeof code);
    expected[0] = (uint32_t)expected[0];
    assert(!memcmp(result.machine.registers, expected, sizeof expected));
    assert(result.machine.flags == flags && result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(!memcmp(fixture.data, before, sizeof before));
    assert(leaf_ad(&fixture, DATA_VA) == PTE_ACCESSED && leaf_ad(&fixture, DATA_VA + PAGE) == PTE_ACCESSED);
}

static void verify_segmented_cmov(SkrX64RunMode mode) {
    const uint8_t code[] = {0x65, 0x48, 0x0f, 0x44, 0x03}; /* cmove rax,gs:[rbx] */
    const uint64_t value = UINT64_C(0x8877665544332211);
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code[0], code, sizeof code);
    for (unsigned byte = 0; byte < 8; ++byte)
        fixture.data[1][0xc0 + byte] = (uint8_t)(value >> (byte * 8));
    put_entry(&fixture, 3, DATA_VA + PAGE, get_entry(&fixture, 3, DATA_VA + PAGE) & ~PTE_WRITE);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    SkrX64SystemState state = {
        .registers = {[0] = UINT64_C(0xabcdef0123456789), [3] = 0x70},
        .rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x441),
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .segment_bases = {.gs = DATA_VA + PAGE + 0x50}
    };
    SkrX64SystemState expected = state;
    expected.registers[0] = value;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA, sizeof code,
                              &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
    assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
    assert(state.rflags == expected.rflags && state.defined_flags == expected.defined_flags);
    assert(!leaf_ad(&fixture, DATA_VA) && leaf_ad(&fixture, DATA_VA + PAGE) == PTE_ACCESSED);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
}

static void verify_paged_move_extension_widths(SkrX64RunMode mode) {
    const uint64_t address = DATA_VA + PAGE - 1;
    const struct { uint8_t bytes[8]; unsigned length, memory_width, reg; uint64_t value; } cases[] = {
        {{0x66, 0x0f, 0xb6, 0xc4}, 4, 0, 0, UINT64_C(0x11223344556600a2)}, /* movzx ax,ah */
        {{0x0f, 0xb6, 0xc4}, 3, 0, 0, 0xa2},                             /* movzx eax,ah */
        {{0x40, 0x0f, 0xb6, 0xc4}, 4, 0, 0, 0xdc},                       /* movzx eax,spl */
        {{0x4d, 0x0f, 0xb6, 0xc1}, 4, 0, 8, 0xb3},                       /* movzx r8,r9b */
        {{0x0f, 0xb7, 0xc4}, 3, 0, 0, 0x71dc},                           /* movzx eax,sp */
        {{0x4d, 0x0f, 0xb7, 0xc1}, 4, 0, 8, 0x91b3},                     /* movzx r8,r9w */
        {{0x66, 0x0f, 0xb6, 3}, 4, 1, 0, UINT64_C(0x11223344556600ed)},   /* movzx ax,byte [rbx] */
        {{0x0f, 0xb6, 3}, 3, 1, 0, 0xed},                                 /* movzx eax,byte [rbx] */
        {{0x4c, 0x0f, 0xb6, 3}, 4, 1, 8, 0xed},                          /* movzx r8,byte [rbx] */
        {{0x0f, 0xb7, 3}, 3, 2, 0, 0xf4ed},                               /* movzx eax,word [rbx] */
        {{0x4c, 0x0f, 0xb7, 3}, 4, 2, 8, 0xf4ed},                        /* movzx r8,word [rbx] */
        {{0x0f, 0xb7, 0x04, 0x25, (uint8_t)address, (uint8_t)(address >> 8),
          (uint8_t)(address >> 16), (uint8_t)(address >> 24)}, 8, 2, 0, 0xf4ed}, /* movzx eax,word [disp32] */
        {{0x66, 0x0f, 0xbe, 0xc4}, 4, 0, 0, UINT64_C(0x112233445566ffa2)}, /* movsx ax,ah */
        {{0x0f, 0xbe, 0xc4}, 3, 0, 0, UINT32_C(0xffffffa2)},                 /* movsx eax,ah */
        {{0x40, 0x0f, 0xbe, 0xc4}, 4, 0, 0, UINT32_C(0xffffffdc)},           /* movsx eax,spl */
        {{0x4d, 0x0f, 0xbe, 0xc1}, 4, 0, 8, UINT64_C(0xffffffffffffffb3)},   /* movsx r8,r9b */
        {{0x4c, 0x0f, 0xbe, 0xc0}, 4, 0, 8, 0x78},                          /* movsx r8,al */
        {{0x0f, 0xbf, 0xc4}, 3, 0, 0, 0x71dc},                              /* movsx eax,sp */
        {{0x4d, 0x0f, 0xbf, 0xc1}, 4, 0, 8, UINT64_C(0xffffffffffff91b3)},   /* movsx r8,r9w */
        {{0x4d, 0x63, 0xc0}, 3, 0, 8, UINT64_C(0xffffffffcf496318)},         /* movsxd r8,r8d */
        {{0x4d, 0x63, 0xc1}, 3, 0, 8, 0x456791b3},                          /* movsxd r8,r9d */
        {{0x66, 0x0f, 0xbe, 3}, 4, 1, 0, UINT64_C(0x112233445566ffed)},      /* movsx ax,byte [rbx] */
        {{0x0f, 0xbe, 3}, 3, 1, 0, UINT32_C(0xffffffed)},                    /* movsx eax,byte [rbx] */
        {{0x4c, 0x0f, 0xbe, 3}, 4, 1, 8, UINT64_C(0xffffffffffffffed)},      /* movsx r8,byte [rbx] */
        {{0x0f, 0xbf, 3}, 3, 2, 0, UINT32_C(0xfffff4ed)},                    /* movsx eax,word [rbx] */
        {{0x4c, 0x0f, 0xbf, 3}, 4, 2, 8, UINT64_C(0xfffffffffffff4ed)},      /* movsx r8,word [rbx] */
        {{0x4c, 0x63, 3}, 3, 4, 8, UINT64_C(0xffffffffd582f4ed)},            /* movsxd r8,dword [rbx] */
        {{0x66, 0x63, 0xc4}, 3, 0, 0, UINT64_C(0x11223344556671dc)},         /* movsxd ax,sp */
        {{0x63, 3}, 2, 4, 0, UINT32_C(0xd582f4ed)}                           /* movsxd eax,dword [rbx] */
    };
    const uint64_t flags = CMP_CF | CMP_PF | CMP_AF | CMP_ZF | CMP_DF;
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        const size_t op = sizeof cmp_test_prepare_flags;
        memcpy(fixture.code[0], cmp_test_prepare_flags, op);
        memcpy(fixture.code[0] + op, cases[sample].bytes, cases[sample].length);
        fixture.code[0][op + cases[sample].length] = 0xc3;
        fixture.data[0][PAGE - 1] = 0xed;
        fixture.data[1][0] = 0xf4;
        fixture.data[1][1] = 0x82;
        fixture.data[1][2] = 0xd5;
        uint8_t before[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        put_entry(&fixture, 3, DATA_VA, get_entry(&fixture, 3, DATA_VA) & ~PTE_WRITE);
        put_entry(&fixture, 3, DATA_VA + PAGE, cases[sample].memory_width > 1
                      ? get_entry(&fixture, 3, DATA_VA + PAGE) & ~PTE_WRITE : 0);
        uint64_t registers[16] = {
            [0] = UINT64_C(0x112233445566a278), [1] = UINT32_MAX, [2] = 1,
            [3] = address, [4] = UINT64_C(0x12345678876571dc),
            [8] = UINT64_C(0xa1975482cf496318), [9] = UINT64_C(0xabcd0123456791b3)
        };
        SkrX64RunResult result;
        assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
        assert(result.instructions == 4 && result.guest_pc == CODE_VA + op + cases[sample].length + 1);
        registers[1] = 0;
        registers[cases[sample].reg] = cases[sample].value;
        assert(!memcmp(result.machine.registers, registers, sizeof registers));
        assert(result.machine.flags == flags && result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(fixture.data, before, sizeof before));
        assert(leaf_ad(&fixture, DATA_VA) == (cases[sample].memory_width ? PTE_ACCESSED : 0));
        assert(leaf_ad(&fixture, DATA_VA + PAGE) == (cases[sample].memory_width > 1 ? PTE_ACCESSED : 0));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
    }
}

static void verify_paged_move_extension_split_faults(SkrX64RunMode mode) {
    const struct { uint8_t code[4]; unsigned length, width; uint64_t value; } cases[] = {
        {{0x48, 0x0f, 0xb7, 3}, 4, 2, 0xa9fd},                    /* movzx rax,word [rbx] */
        {{0x48, 0x0f, 0xbf, 3}, 4, 2, UINT64_C(0xffffffffffffa9fd)}, /* movsx rax,word [rbx] */
        {{0x48, 0x63, 3}, 3, 4, UINT64_C(0xffffffffd582a9fd)}        /* movsxd rax,dword [rbx] */
    };
    const uint64_t flags = CMP_CF | CMP_PF | CMP_AF | CMP_ZF | CMP_DF;
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        const size_t op = sizeof cmp_test_prepare_flags;
        const size_t end = op + cases[sample].length;
        memcpy(fixture.code[0], cmp_test_prepare_flags, op);
        memcpy(fixture.code[0] + op, cases[sample].code, cases[sample].length);
        fixture.code[0][end] = 0xc3;
        fixture.data[0][PAGE - 1] = 0xfd;
        const uint8_t second_bytes[] = {0xa9, 0x82, 0xd5};
        memcpy(fixture.data[1], second_bytes, sizeof second_bytes);
        const uint64_t second_entry = get_entry(&fixture, 3, DATA_VA + PAGE) & ~PTE_WRITE;
        put_entry(&fixture, 3, DATA_VA, get_entry(&fixture, 3, DATA_VA) & ~PTE_WRITE);
        put_entry(&fixture, 3, DATA_VA + PAGE, 0);
        const uint64_t registers[16] = {
            [0] = UINT64_C(0x8877665544332211), [1] = UINT32_MAX, [2] = 1, [3] = DATA_VA + PAGE - 1
        };
        uint64_t expected[16];
        memcpy(expected, registers, sizeof expected);
        expected[1] = 0;
        SkrX64RunResult result;
        assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_PAGE_FAULT);
        assert(result.instructions == 2 && result.guest_pc == CODE_VA + op);
        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.page_fault_error == SKR_X64_MMU_PF_USER);
        assert(result.memory_address == DATA_VA + PAGE && result.memory_width == cases[sample].width);
        assert(!memcmp(result.machine.registers, expected, sizeof expected));
        assert(result.machine.flags == flags && result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!leaf_ad(&fixture, DATA_VA) && !leaf_ad(&fixture, DATA_VA + PAGE));

        put_entry(&fixture, 3, DATA_VA + PAGE, second_entry);
        assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
        assert(result.instructions == 4 && result.guest_pc == CODE_VA + end + 1);
        expected[0] = cases[sample].value;
        assert(!memcmp(result.machine.registers, expected, sizeof expected));
        assert(result.machine.flags == flags && result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(fixture.data[0][PAGE - 1] == 0xfd && !memcmp(fixture.data[1], second_bytes, sizeof second_bytes));
        assert(leaf_ad(&fixture, DATA_VA) == PTE_ACCESSED && leaf_ad(&fixture, DATA_VA + PAGE) == PTE_ACCESSED);
    }
}

static void verify_segmented_movzx(SkrX64RunMode mode) {
    const uint8_t code[] = {0x65, 0x44, 0x0f, 0xb6, 0x0b, /* movzx r9d,byte gs:[rbx] */
                            0x64, 0x4c, 0x0f, 0xb7, 0x13}; /* movzx r10,word fs:[rbx] */
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code[0], code, sizeof code);
    fixture.data[0][0x90] = 0xfe;
    fixture.data[1][0xc0] = 0xb4;
    fixture.data[1][0xc1] = 0xe7;
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    SkrX64SystemState state = {
        .registers = {[3] = 0x70, [9] = UINT64_MAX, [10] = UINT64_MAX},
        .rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x891),
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .segment_bases = {.gs = DATA_VA + 0x20, .fs = DATA_VA + PAGE + 0x50}
    };
    SkrX64SystemState expected = state;
    expected.registers[9] = 0xfe;
    expected.registers[10] = 0xe7b4;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA, sizeof code,
                              &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && state.rip == CODE_VA + sizeof code);
    assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
    assert(state.rflags == expected.rflags && state.defined_flags == expected.defined_flags);
    assert(leaf_ad(&fixture, DATA_VA) == PTE_ACCESSED && leaf_ad(&fixture, DATA_VA + PAGE) == PTE_ACCESSED);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 2);
}

static void verify_move_extension_mmio(SkrX64RunMode mode) {
    const uint8_t code[] = {0x66, 0x0f, 0xb6, 0x43, 2, /* movzx ax,byte [rbx+2] */
                            0x4c, 0x0f, 0xb7, 0x4b, 6, /* movzx r9,word [rbx+6] */
                            0x66, 0x44, 0x0f, 0xbe, 0x53, 2, /* movsx r10w,byte [rbx+2] */
                            0x4c, 0x0f, 0xbf, 0x5b, 6, /* movsx r11,word [rbx+6] */
                            0xc3};
    Fixture fixture;
    init_fixture(&fixture);
    const size_t op = sizeof cmp_test_prepare_flags;
    memcpy(fixture.code[0], cmp_test_prepare_flags, op);
    memcpy(fixture.code[0] + op, code, sizeof code);
    NarrowMmio device = {.bytes = {0x61, 0xb4, 0xa7, 0xba, 0xc3, 0x84, 0x95, 0xe6}};
    uint8_t before[sizeof device.bytes];
    memcpy(before, device.bytes, sizeof before);
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, sizeof device.bytes,
                                SKR_MACHINE_READ | SKR_MACHINE_WRITE, &device,
                                narrow_mmio_read, narrow_mmio_write) == SKR_MACHINE_OK);
    put_entry(&fixture, 3, DATA_VA, MMIO_PA | PTE_PRESENT | PTE_USER | PTE_NX);
    uint64_t registers[16] = {
        [0] = UINT64_C(0xa1975482cf496318), [1] = UINT32_MAX,
        [2] = 1, [3] = DATA_VA, [9] = UINT64_MAX,
        [10] = UINT64_C(0xfedcba9876543210), [11] = 1
    };
    SkrX64RunResult result;
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 7 && result.guest_pc == CODE_VA + op + sizeof code);
    assert(result.mmio_accesses == 4 && device.reads == 4 && !device.writes);
    registers[0] = UINT64_C(0xa1975482cf4900a7);
    registers[1] = 0;
    registers[9] = 0xe695;
    registers[10] = UINT64_C(0xfedcba987654ffa7);
    registers[11] = UINT64_C(0xffffffffffffe695);
    assert(!memcmp(result.machine.registers, registers, sizeof registers));
    assert(result.machine.flags == (CMP_CF | CMP_PF | CMP_AF | CMP_ZF | CMP_DF));
    assert(result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(!memcmp(device.bytes, before, sizeof before));
    assert(leaf_ad(&fixture, DATA_VA) == PTE_ACCESSED && !leaf_ad(&fixture, DATA_VA + PAGE));
}

static void verify_memory_alu_mmio_stops(SkrX64RunMode mode, uint8_t opcode) {
    Fixture fixture;
    init_fixture(&fixture);
    size_t code_size = place_memory_alu(fixture.code[0], 8, opcode);
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                                SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                                observed_read, observed_write) == SKR_MACHINE_OK);
    const uint64_t entry = MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX;
    put_entry(&fixture, 3, DATA_VA, entry);

    uint64_t registers[16] = {[0] = 1, [3] = DATA_VA + 16};
    SkrX64RunResult result;
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.mmu_status == SKR_X64_MMU_OK && result.memory_status == SKR_MACHINE_NOT_RAM);
    assert(result.memory_address == registers[3] && result.memory_width == 8);
    assert(result.guest_pc == CODE_VA && !result.instructions && !result.mmio_accesses && !calls);
    assert(result.machine.registers[0] == registers[0] && !result.machine.flags);
    assert(get_entry(&fixture, 3, DATA_VA) == entry);

    registers[3] = MMIO_PA + 16;
    assert(skr_x64_run_machine_io(&fixture.machine, CODE_PA0, code_size, CODE_PA0,
                                  registers, 64, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM);
    assert(result.memory_address == registers[3] && result.memory_width == 8);
    assert(result.guest_pc == CODE_PA0 && !result.instructions && !result.mmio_accesses && !calls);
    assert(result.machine.registers[0] == registers[0] && !result.machine.flags);
}

static void verify_qword_and_mmio_stops(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t code[] = {0x48, 0x83, 0x23, 0xfe, 0xc3}; /* and qword [rbx],-2; ret */
    memcpy(fixture.code[0], code, sizeof code);
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                                SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                                observed_read, observed_write) == SKR_MACHINE_OK);
    const uint64_t entry = MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX;
    put_entry(&fixture, 3, DATA_VA, entry);

    const uint64_t registers[16] = {[3] = DATA_VA + 16};
    SkrX64RunResult result;
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.mmu_status == SKR_X64_MMU_OK && result.memory_status == SKR_MACHINE_NOT_RAM);
    assert(result.memory_address == registers[3] && result.memory_width == 8);
    assert(result.guest_pc == CODE_VA && !result.instructions && !result.mmio_accesses && !calls);
    assert(result.machine.registers[3] == registers[3] && !result.machine.flags);
    assert(result.machine.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(get_entry(&fixture, 3, DATA_VA) == entry);
}

static void verify_split_mmio_stops(SkrX64RunMode mode) {
    for (unsigned device_page = 0; device_page < 2; ++device_page) {
        Fixture fixture;
        init_fixture(&fixture);
        unsigned calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                                    SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                                    observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, DATA_VA + device_page * PAGE,
                  MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);
        uint8_t before[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        uint64_t registers[16] = {[0] = UINT64_MAX, [3] = DATA_VA + PAGE - 2};
        for (int store = 0; store <= 1; ++store) {
            place_mov(&fixture, 4, store);
            SkrX64RunResult result;
            assert(run(&fixture, CODE_VA, registers, mode, &result) ==
                   SKR_X64_RUN_MEMORY_FAULT);
            assert(result.mmu_status == SKR_X64_MMU_OK);
            assert(!result.instructions && !result.mmio_accesses && !calls);
            assert(result.guest_pc == CODE_VA && result.machine.registers[0] == UINT64_MAX);
            assert(memcmp(before, fixture.data, sizeof before) == 0);
        }
    }
}

static void jump_to(uint8_t *bytes, uint64_t address, uint64_t target) {
    uint32_t displacement = (uint32_t)(target - (address + 5));
    bytes[0] = 0xe9;
    for (unsigned byte = 0; byte < 4; ++byte)
        bytes[byte + 1] = (uint8_t)(displacement >> (byte * 8));
}

static void verify_budget_after_cached_block(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    uint64_t entry = CODE_VA + PAGE - 1;
    jump_to(fixture.code[1], entry + 1, entry);
    SkrX64RunResult result;

    /* NOP and JMP fit on the first pass, only the NOP fits on the second. */
    assert(skr_x64_run_machine_paged(&fixture.machine, &fixture.config, 3,
                                    CODE_VA, 2 * PAGE, entry, NULL,
                                    3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 3 && result.guest_pc == entry + 1);
    assert(result.mmu_status == SKR_X64_MMU_OK);
    assert(result.cache_hits == 0);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 2);

    /* A third pass exhausts the budget after the NOP, even after a full-block hit. */
    assert(skr_x64_run_machine_paged(&fixture.machine, &fixture.config, 3,
                                    CODE_VA, 2 * PAGE, entry, NULL,
                                    5, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 5 && result.guest_pc == entry + 1);
    assert(result.mmu_status == SKR_X64_MMU_OK && result.cache_hits > 0);
}

static void verify_ram_store_preserves_cache(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t loop[] = {
        0x48, 0x89, 0x03,       /* mov [rbx],rax */
        0x48, 0x83, 0xc0, 0x01, /* add rax,1 */
        0x83, 0xe9, 0x01,       /* sub ecx,1 */
        0x75, 0xf4,             /* jnz to the store */
        0xc3
    };
    memcpy(fixture.code[0], loop, sizeof loop);
    const uint64_t initial_value = UINT64_C(0x0123456789abcdef);
    uint64_t registers[16] = {[0] = initial_value, [1] = 8, [3] = DATA_VA + 16};
    SkrX64RunResult result;

    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 8 * 4 + 1 && result.guest_pc == CODE_VA + sizeof loop);
    assert(result.machine.registers[0] == initial_value + 8 && result.machine.registers[1] == 0);
    uint64_t stored;
    assert(skr_machine_read_le(&fixture.machine, DATA_PA0 + 16, 8, &stored) == SKR_MACHINE_OK);
    assert(stored == initial_value + 7);
    assert(leaf_ad(&fixture, DATA_VA) == (PTE_ACCESSED | PTE_DIRTY));
    assert(result.cache_hits > 0 && result.invalidated_blocks == 0);
}

static void verify_code_write_alias_refetch(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t target = CODE_VA + PAGE;
    const uint64_t control = CODE_VA + 16;
    const uint64_t patch = CODE_VA + 32;
    uint8_t executable[PAGE] = {0xb9, 0x44, 0x33, 0x22, 0x11}; /* mov ecx,0x11223344 */
    jump_to(executable + 5, target + 5, control);
    assert(skr_machine_map_ram(&fixture.machine, REPLACEMENT_PA, executable, sizeof executable,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) ==
           SKR_MACHINE_OK);
    put_entry(&fixture, 3, target, REPLACEMENT_PA | PTE_PRESENT | PTE_USER);
    put_entry(&fixture, 3, TABLE_ALIAS_VA,
              REPLACEMENT_PA | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);

    jump_to(fixture.code[0], CODE_VA, target);
    const uint8_t control_code[] = {
        0x83, 0xea, 0x01, /* sub edx,1 */
        0x74, 0x0b,       /* jz to the patch */
        0x78, 0x05        /* js to the return */
    };
    memcpy(fixture.code[0] + 16, control_code, sizeof control_code);
    jump_to(fixture.code[0] + 16 + sizeof control_code, control + sizeof control_code, target);
    fixture.code[0][28] = 0xc3;
    const uint8_t patch_code[] = {0x89, 0xce, 0x89, 0x03}; /* mov esi,ecx; mov [rbx],eax */
    memcpy(fixture.code[0] + 32, patch_code, sizeof patch_code);
    jump_to(fixture.code[0] + 32 + sizeof patch_code, patch + sizeof patch_code, target);

    /* Execute the original twice, patch only its immediate via the other VA, then revisit it. */
    const uint64_t updated = UINT64_C(0x55667788);
    uint64_t registers[16] = {[0] = updated, [2] = 2, [3] = TABLE_ALIAS_VA + 1};
    SkrX64RunResult result;
    assert(run(&fixture, CODE_VA, registers, mode, &result) == SKR_X64_RUN_OK);
    assert(result.guest_pc == CODE_VA + 29 && result.machine.registers[2] == UINT32_MAX);
    assert(result.machine.registers[6] == UINT64_C(0x11223344));
    assert(result.machine.registers[1] == updated);
    uint64_t stored;
    assert(skr_machine_read_le(&fixture.machine, REPLACEMENT_PA + 1, 4, &stored) == SKR_MACHINE_OK);
    assert(stored == updated && executable[0] == 0xb9 && executable[5] == 0xe9);
    assert(leaf_ad(&fixture, target) == PTE_ACCESSED);
    assert(leaf_ad(&fixture, TABLE_ALIAS_VA) == (PTE_ACCESSED | PTE_DIRTY));
    assert(result.cache_hits > 0 && result.invalidated_blocks == 0);
}

typedef enum PteRewrite {
    PTE_REPLACE_FRAME,
    PTE_RESET_ACCESSED,
    PTE_DISABLE_EXECUTE
} PteRewrite;

static void verify_pte_remap(SkrX64RunMode mode, PteRewrite rewrite) {
    Fixture fixture;
    init_fixture(&fixture);
    uint64_t target = CODE_VA + PAGE;
    uint64_t stub = CODE_VA + 16;
    uint64_t leaf_offset = ((target >> 12) & UINT64_C(0x1ff)) * 8;
    uint64_t leaf_table = TABLE_PA + 3 * PAGE;
    uint64_t replacement_entry = PTE_PRESENT | PTE_USER |
                                 (rewrite == PTE_REPLACE_FRAME ? REPLACEMENT_PA : CODE_PA1);
    if (rewrite == PTE_DISABLE_EXECUTE) replacement_entry |= PTE_NX;
    put_entry(&fixture, 3, TABLE_ALIAS_VA,
              leaf_table | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);

    jump_to(fixture.code[0], CODE_VA, target);
    const uint8_t stub_code[] = {
        0x48, 0x89, 0x03,        /* mov [rbx],rax */
        0xba, 0x01, 0, 0, 0      /* mov edx,1 */
    };
    memcpy(fixture.code[0] + 16, stub_code, sizeof stub_code);
    jump_to(fixture.code[0] + 16 + sizeof stub_code, stub + sizeof stub_code, target);

    /* Populate the cache on the first visit and return on a second visit to this frame. */
    const uint8_t original[] = {
        0xb9, 0x44, 0x33, 0x22, 0x11, /* mov ecx,0x11223344 */
        0x85, 0xd2,                   /* test edx,edx */
        0x75, 0x05                    /* jnz over the JMP to the return */
    };
    memcpy(fixture.code[1], original, sizeof original);
    jump_to(fixture.code[1] + sizeof original, target + sizeof original, stub);
    fixture.code[1][sizeof original + 5] = 0xc3;
    uint8_t replacement[PAGE] = {0xb8, 0x88, 0x77, 0x66, 0x55, 0xc3};
    assert(skr_machine_map_ram(&fixture.machine, REPLACEMENT_PA, replacement,
                               sizeof replacement, SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) ==
           SKR_MACHINE_OK);

    uint64_t registers[16] = {[0] = replacement_entry, [3] = TABLE_ALIAS_VA + leaf_offset};
    SkrX64RunResult result;
    SkrX64RunStatus status = run(&fixture, CODE_VA, registers, mode, &result);
    if (rewrite == PTE_REPLACE_FRAME) {
        assert(status == SKR_X64_RUN_OK);
        assert(result.instructions == 10 && result.guest_pc == target + 6);
        assert(result.machine.registers[0] == UINT64_C(0x55667788));
    } else if (rewrite == PTE_RESET_ACCESSED) {
        assert(status == SKR_X64_RUN_OK && result.cache_hits > 0);
        assert(result.instructions == 12 && result.guest_pc == target + sizeof original + 6);
        assert(result.machine.registers[0] == replacement_entry);
    } else {
        /* Revoke execute on the original physical frame without modifying its code bytes. */
        assert(status == SKR_X64_RUN_PAGE_FAULT && result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
        assert(result.instructions == 8 && result.guest_pc == target);
        assert(result.mmu.linear_address == target);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_USER |
                                               SKR_X64_MMU_PF_INSTRUCTION));
        assert(result.machine.registers[0] == replacement_entry);
    }
    assert(result.machine.registers[1] == UINT64_C(0x11223344));
    assert(result.invalidated_blocks == 0);
    uint64_t entry;
    assert(skr_machine_read_le(&fixture.machine, leaf_table + leaf_offset, 8, &entry) ==
           SKR_MACHINE_OK);
    assert(entry == (replacement_entry | (rewrite == PTE_DISABLE_EXECUTE ? 0 : PTE_ACCESSED)));
}

static void verify_halt_and_wake(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t main_code[] = {0xfb, 0xf4, 0xfa, 0xf4}; /* STI; HLT; CLI; HLT */
    const uint8_t handler[] = {0x48, 0xcf};
    const uint64_t target = CODE_VA + 16;
    const uint64_t initial_rsp = DATA_VA + 2 * PAGE - 3;
    const uint64_t initial_rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | 1 | (UINT64_C(1) << 10);
    const unsigned vector = 0x51;
    memcpy(fixture.code[0], main_code, sizeof main_code);
    memcpy(fixture.code[0] + 16, handler, sizeof handler);

    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(&fixture.machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_SVR, 4,
                                SKR_X64_LAPIC_SOFTWARE_ENABLE | 0xff) == SKR_MACHINE_OK);
    const uint64_t gate = DATA_PA0 + 16 * vector;
    const uint64_t low = (target & 0xffff) | (UINT64_C(8) << 16) |
                         (UINT64_C(0x8e) << 40) | (((target >> 16) & 0xffff) << 48);
    assert(skr_machine_write_le(&fixture.machine, gate, 8, low) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(&fixture.machine, gate + 8, 8, target >> 32) == SKR_MACHINE_OK);

    const SkrX64SystemConfig system = {.idt = { .idtr_base = DATA_VA,
                                               .limit = PAGE - 1, .cs = 8, .ss = 16 },
                                        .lapic = &lapic};
    SkrX64SystemState state = {.registers = {[4] = initial_rsp}, .rip = CODE_VA,
                               .rflags = initial_rflags,
                               .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS};
    SkrX64RunResult result;
    assert(skr_x64_run_machine_paged(&fixture.machine, &fixture.config, 0, CODE_VA, PAGE,
                                     CODE_VA, NULL, 16, mode, &result) ==
           SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &system, CODE_VA, PAGE,
                              &state, 16, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 2 && !result.interrupt_entries && state.halted);
    assert(state.rip == CODE_VA + 2 && !state.interrupt_shadow);
    assert(state.rflags & SKR_X64_INTERRUPT_RFLAGS_IF);
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &system, CODE_VA, PAGE,
                              &state, 16, mode, &result) == SKR_X64_RUN_HALTED);
    assert(!result.instructions && state.rip == CODE_VA + 2);

    assert(skr_x64_lapic_raise(&lapic, vector));
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &system, CODE_VA, PAGE,
                              &state, 16, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 3 && result.interrupt_entries == 1 &&
           result.interrupt_returns == 1 && result.interrupt_vector == vector);
    assert(state.rip == CODE_VA + sizeof main_code && state.halted);
    assert(state.rflags == initial_rflags);
    assert(state.registers[4] == initial_rsp);
    uint64_t isr;
    const unsigned bank = (vector / 32) * SKR_X64_LAPIC_REGISTER_STRIDE;
    assert(skr_machine_read_le(&fixture.machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_ISR + bank,
                               4, &isr) == SKR_MACHINE_OK);
    assert(isr == (UINT64_C(1) << (vector % 32))); /* IRETQ does not acknowledge the APIC. */
}

static void verify_all(SkrX64RunMode mode) {
    verify_cross_page_instruction(mode);
    verify_speculative_boundary(mode);
    verify_cross_page_store(mode);
    verify_cross_page_add_transaction(mode);
    verify_qword_and_transaction(mode);
    verify_paged_memory_or_immediate(mode);
    verify_paged_word_register_or(mode);
    verify_system_memory_and_dword_imm32(mode);
    verify_system_memory_or_dword_imm32(mode);
    verify_system_group1_immediate_matrix(mode);
    verify_system_unary_group3_matrix(mode);
    verify_system_locked_qword_add_imm32(mode);
    verify_system_memory_or_dword_negative_disp8(mode);
    verify_system_locked_memory_and_byte(mode);
    verify_paged_locked_bts_register(mode);
    verify_paged_locked_btr_register(mode);
    verify_paged_btr_immediate(mode);
    verify_paged_locked_bts_immediate(mode);
    verify_locked_bts_split_fetch(mode);
    verify_locked_bts_rip_relative(mode);
    verify_paged_memory_source_imul(mode);
    verify_paged_memory_sub_transaction(mode);
    verify_paged_memory_sub_immediate_byte(mode);
    verify_paged_memory_sub_immediate_byte_faults(mode);
    verify_cross_page_ad_failure(mode, 0);
    verify_cross_page_ad_failure(mode, 1);
    verify_cross_page_load(mode);
    verify_narrow_register_moves(mode);
    verify_narrow_memory_views(mode);
    verify_cross_page_word_mov(mode);
    verify_last_page_byte_mov(mode);
    verify_segmented_narrow_mov(mode);
    verify_leaf_alias(mode);
    verify_add_leaf_alias(mode);
    verify_qword_and_leaf_alias(mode);
    verify_executable_leaf_alias(mode);
    verify_memory_alu_mmio_stops(mode, 0x01);
    verify_memory_alu_mmio_stops(mode, 0x29);
    verify_qword_and_mmio_stops(mode);
    verify_narrow_mmio(mode);
    verify_immediate_stores(mode);
    verify_system_word_xor(mode);
    verify_system_register_xor_immediate_byte(mode);
    verify_system_register_or_immediate_byte(mode);
    verify_system_register_xor_byte(mode);
    verify_system_register_and_byte(mode);
    verify_system_register_or_byte(mode);
    verify_system_adc_qword_immediate(mode);
    verify_system_operand_size_nop(mode);
    verify_system_cs_long_nop(mode);
    verify_cs_nop_overlength_truncated(mode);
    verify_system_register_rotate_immediate(mode);
    verify_system_rotate_family(mode);
    verify_system_rotate_carry_family(mode);
    verify_system_rotate_qword_one(mode);
    verify_system_register_shr_byte_immediate(mode);
    verify_system_register_shr_word_immediate(mode);
    verify_system_narrow_shift_family(mode);
    verify_system_prefetch_hint(mode);
    verify_system_shr_word_memory_rejected(mode);
    verify_system_register_bt_immediate(mode);
    verify_system_register_bt_register(mode);
    verify_system_register_bts_immediate(mode);
    verify_system_register_imul(mode);
    verify_system_imul_word_family(mode);
    verify_system_wide_multiply_matrix(mode);
    verify_system_accumulator_pair_sign_extension(mode);
    verify_system_accumulator_widening(mode);
    verify_system_register_inc(mode);
    verify_system_register_cmp_ax_immediate(mode);
    verify_system_register_and_word_immediate(mode);
    verify_test_immediate_registers(mode);
    verify_paged_cmp_test_reads(mode);
    verify_paged_register_alu_memory_source(mode);
    verify_paged_read_alu_faults(mode);
    verify_test_immediate_rip_fetch(mode);
    verify_segmented_read_alu(mode);
    verify_segmented_dword_or(mode);
    verify_segmented_qword_add(mode);
    verify_word_memory_sar_one(mode);
    verify_word_memory_sar_split(mode);
    verify_word_memory_sar_scope(mode);
    verify_segmented_add_decode_scope(mode);
    verify_gs_indexed_qword_add(mode);
    verify_paged_cmov_conditions(mode);
    verify_paged_cmov_false_read_fault(mode);
    verify_segmented_cmov(mode);
    verify_paged_move_extension_widths(mode);
    verify_paged_move_extension_split_faults(mode);
    verify_segmented_movzx(mode);
    verify_move_extension_mmio(mode);
    verify_split_mmio_stops(mode);
    verify_budget_after_cached_block(mode);
    verify_ram_store_preserves_cache(mode);
    verify_code_write_alias_refetch(mode);
    verify_pte_remap(mode, PTE_REPLACE_FRAME);
    verify_pte_remap(mode, PTE_RESET_ACCESSED);
    verify_pte_remap(mode, PTE_DISABLE_EXECUTE);
    verify_halt_and_wake(mode);
}

int main(void) {
    verify_all(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_all(SKR_X64_RUN_NATIVE);
        puts("AMD64 paged execution, cross-page transactions and precise faults: PASS (AArch64)");
        puts("AMD64 paged cache reuse, executable alias refetch and PTE changes: PASS (AArch64)");
        puts("AMD64 byte and word MOV, partial registers, paged RAM and MMIO: PASS (AArch64)");
        puts("AMD64 C6/C7 immediate stores to checked paged RAM and MMIO: PASS (AArch64)");
        puts("AMD64 CMP/TEST checked memory reads and flags: PASS (AArch64)");
        puts("AMD64 accumulator CMP imm16, operand widths and flags: PASS (AArch64)");
        puts("AMD64 register AND imm16, partial registers and logical flags: PASS (AArch64)");
        puts("AMD64 CMOVcc widths, predicates and checked reads: PASS (AArch64)");
        puts("AMD64 MOVZX register lanes and exact-width paged reads: PASS (AArch64)");
        puts("AMD64 MOVSX/MOVSXD signed lanes and checked reads: PASS (AArch64)");
        puts("AMD64 F6/F7 immediate TEST registers, checked reads and exact fetch: PASS (AArch64)");
        puts("AMD64 register-destination AND with checked memory source: PASS (AArch64)");
        puts("AMD64 register-destination ADD/SUB with checked memory source: PASS (AArch64)");
        puts("AMD64 checked RAM ADD/SUB, precise write faults and MMIO rejection: PASS (AArch64)");
        puts("AMD64 byte memory immediate SUB, flags and precise write faults: PASS (AArch64)");
        puts("AMD64 qword immediate AND, split writes, PTE aliases and MMIO rejection: PASS (AArch64)");
        puts("AMD64 checked RAM immediate OR, signed immediates and flags: PASS (AArch64)");
        puts("AMD64 checked RAM word register OR, split writes and flags: PASS (AArch64)");
        puts("AMD64 serialized LOCK AND byte immediate, exact RAM write and flags: PASS (AArch64)");
        puts("AMD64 locked qword BTS, signed bit offsets and checked writes: PASS (AArch64)");
        puts("AMD64 locked qword BTR, old bit and precise checked writes: PASS (AArch64)");
        puts("AMD64 memory-source IMUL, split reads and overflow: PASS (AArch64)");
        puts("AMD64 byte register immediate XOR lanes and flag effects: PASS (AArch64)");
        puts("AMD64 byte register immediate OR lanes and logical flags: PASS (AArch64)");
        puts("AMD64 byte register XOR, REX lanes and flags: PASS (AArch64)");
        puts("AMD64 byte register AND, REX lanes and logical flags: PASS (AArch64)");
        puts("AMD64 byte register OR, REX lanes and logical flags: PASS (AArch64)");
        puts("AMD64 operand-size NOP, exact fetch and state preservation: PASS (AArch64)");
        puts("AMD64 immediate register ROL/ROR widths, count masks and flags: PASS (AArch64)");
        puts("AMD64 byte register immediate SHR, lanes, count masks and flags: PASS (AArch64)");
        puts("AMD64 register-immediate BT widths, flags and decode limits: PASS (AArch64)");
        puts("AMD64 register-immediate BTS bit insertion, widths and flag effects: PASS (AArch64)");
        puts("AMD64 two-operand register IMUL widths, signed overflow and flags: PASS (AArch64)");
        puts("AMD64 CWD/CDQ/CQO register widths and flag preservation: PASS (AArch64)");
        puts("AMD64 CBW/CWDE/CDQE accumulator widths and flag preservation: PASS (AArch64)");
        puts("AMD64 register INC/DEC, overflow and carry preservation: PASS (AArch64)");
        puts("AMD64 STI/HLT, IRQ wake and IRETQ: PASS (AArch64)");
    } else {
        puts("AMD64 paged execution, cross-page transactions and precise faults: PASS (USIR)");
        puts("AMD64 paged cache reuse, executable alias refetch and PTE changes: PASS (USIR)");
        puts("AMD64 byte and word MOV, partial registers, paged RAM and MMIO: PASS (USIR)");
        puts("AMD64 C6/C7 immediate stores to checked paged RAM and MMIO: PASS (USIR)");
        puts("AMD64 CMP/TEST checked memory reads and flags: PASS (USIR)");
        puts("AMD64 accumulator CMP imm16, operand widths and flags: PASS (USIR)");
        puts("AMD64 register AND imm16, partial registers and logical flags: PASS (USIR)");
        puts("AMD64 CMOVcc widths, predicates and checked reads: PASS (USIR)");
        puts("AMD64 MOVZX register lanes and exact-width paged reads: PASS (USIR)");
        puts("AMD64 MOVSX/MOVSXD signed lanes and checked reads: PASS (USIR)");
        puts("AMD64 F6/F7 immediate TEST registers, checked reads and exact fetch: PASS (USIR)");
        puts("AMD64 register-destination AND with checked memory source: PASS (USIR)");
        puts("AMD64 register-destination ADD/SUB with checked memory source: PASS (USIR)");
        puts("AMD64 checked RAM ADD/SUB, precise write faults and MMIO rejection: PASS (USIR)");
        puts("AMD64 byte memory immediate SUB, flags and precise write faults: PASS (USIR)");
        puts("AMD64 qword immediate AND, split writes, PTE aliases and MMIO rejection: PASS (USIR)");
        puts("AMD64 checked RAM immediate OR, signed immediates and flags: PASS (USIR)");
        puts("AMD64 checked RAM word register OR, split writes and flags: PASS (USIR)");
        puts("AMD64 serialized LOCK AND byte immediate, exact RAM write and flags: PASS (USIR)");
        puts("AMD64 locked qword BTS, signed bit offsets and checked writes: PASS (USIR)");
        puts("AMD64 locked qword BTR, old bit and precise checked writes: PASS (USIR)");
        puts("AMD64 memory-source IMUL, split reads and overflow: PASS (USIR)");
        puts("AMD64 byte register immediate XOR lanes and flag effects: PASS (USIR)");
        puts("AMD64 byte register immediate OR lanes and logical flags: PASS (USIR)");
        puts("AMD64 byte register XOR, REX lanes and flags: PASS (USIR)");
        puts("AMD64 byte register AND, REX lanes and logical flags: PASS (USIR)");
        puts("AMD64 byte register OR, REX lanes and logical flags: PASS (USIR)");
        puts("AMD64 operand-size NOP, exact fetch and state preservation: PASS (USIR)");
        puts("AMD64 immediate register ROL/ROR widths, count masks and flags: PASS (USIR)");
        puts("AMD64 byte register immediate SHR, lanes, count masks and flags: PASS (USIR)");
        puts("AMD64 register-immediate BT widths, flags and decode limits: PASS (USIR)");
        puts("AMD64 register-immediate BTS bit insertion, widths and flag effects: PASS (USIR)");
        puts("AMD64 two-operand register IMUL widths, signed overflow and flags: PASS (USIR)");
        puts("AMD64 CWD/CDQ/CQO register widths and flag preservation: PASS (USIR)");
        puts("AMD64 CBW/CWDE/CDQE accumulator widths and flag preservation: PASS (USIR)");
        puts("AMD64 register INC/DEC, overflow and carry preservation: PASS (USIR)");
        puts("AMD64 STI/HLT, IRQ wake and IRETQ: PASS (USIR)");
    }
    return 0;
}
