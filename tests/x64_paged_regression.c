/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#include "skrillex/x87_fx64_image.h"
#endif
#include "skrillex/x64_lift.h"
#include "skrillex/x64_mmu.h"
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "skrillex/x87_legacy_state.h"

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
    const uint8_t cases[][4] = {{0x80, 0, 0, 0x80}, {0x80, 0, 0, 0}, {0x81, 0x80, 0x12, 0x34}};
    const uint64_t flags[] = {0x84, 0x44, 0};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        uint8_t expected[PAGE];
        memcpy(fixture.data[0] + slot, cases[i], sizeof cases[i]);
        memcpy(expected, fixture.data[0], sizeof expected);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        put_entry(&fixture, 3, DATA_VA, leaf & ~PTE_WRITE);
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA && state.cr2 == DATA_VA + slot);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data[0], expected, sizeof expected));

        put_entry(&fixture, 3, DATA_VA, leaf);
        expected[slot] &= 0x7f;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(result.memory_address == DATA_VA + slot && result.memory_width == 4);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert((state.rflags & ~UINT64_C(0x10)) == (fixed | flags[i]));
        assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        assert(!memcmp(fixture.data[0], expected, sizeof expected));
        assert(get_entry(&fixture, 3, DATA_VA) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    unsigned device_calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &device_calls,
               observed_read, observed_write) == SKR_MACHINE_OK);
    put_entry(&fixture, 3, DATA_VA, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    uint8_t page_before[PAGE];
    memcpy(page_before, fixture.data[0], sizeof page_before);
    SkrX64SystemState state = initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
            sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && !device_calls &&
           !result.mmio_accesses && !result.instructions);
    assert(state.rip == initial.rip && state.rflags == initial.rflags &&
           state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(!memcmp(fixture.data[0], page_before, sizeof page_before));

    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    assert(skr_x64_lift_block(code, sizeof code, CODE_VA, &program, &lift) == USIR_STATUS_UNSUPPORTED);
    assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    usir_program_free(&program);
}

static void verify_system_memory_xor_dword_imm8(SkrX64RunMode mode) {
    const uint8_t code[] = {0x83, 0x75, 0xb8, 0x01};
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
        .registers = {[0] = 0x1234, [5] = DATA_VA + slot + 0x48, [4] = DATA_VA + PAGE},
        .rip = CODE_VA, .rflags = fixed | UINT64_C(0x8d5), .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    memset(fixture.data[0], 0x5a, PAGE);
    const uint8_t cases[][4] = {{0x80, 0, 0, 0x80}, {0x01, 0, 0, 0}, {0x81, 0x80, 0x12, 0x34}};
    const uint64_t flags[] = {0x84, 0x44, 0};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        uint8_t expected[PAGE];
        memcpy(fixture.data[0] + slot, cases[i], sizeof cases[i]);
        memcpy(expected, fixture.data[0], sizeof expected);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        put_entry(&fixture, 3, DATA_VA, leaf & ~PTE_WRITE);
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA && state.cr2 == DATA_VA + slot);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data[0], expected, sizeof expected));

        put_entry(&fixture, 3, DATA_VA, leaf);
        expected[slot] ^= 1u;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(result.memory_address == DATA_VA + slot && result.memory_width == 4);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert((state.rflags & ~UINT64_C(0x10)) == (fixed | flags[i]));
        assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        assert(!memcmp(fixture.data[0], expected, sizeof expected));
        assert(get_entry(&fixture, 3, DATA_VA) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    unsigned device_calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &device_calls,
               observed_read, observed_write) == SKR_MACHINE_OK);
    put_entry(&fixture, 3, DATA_VA, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    uint8_t page_before[PAGE];
    memcpy(page_before, fixture.data[0], sizeof page_before);
    SkrX64SystemState state = initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
            sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && !device_calls &&
           !result.mmio_accesses && !result.instructions);
    assert(state.rip == initial.rip && state.rflags == initial.rflags &&
           state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(!memcmp(fixture.data[0], page_before, sizeof page_before));

    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    assert(skr_x64_lift_block(code, sizeof code, CODE_VA, &program, &lift) == USIR_STATUS_UNSUPPORTED);
    assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    usir_program_free(&program);
}

static void verify_system_memory_and_byte_register(SkrX64RunMode mode) {
    const uint8_t code[] = {0x20, 0x54, 0x24, 0x10};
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
        .registers = {[2] = UINT64_C(0xa5a5a5a5ffffff7f), [4] = DATA_VA + slot - 0x10},
        .rip = CODE_VA, .rflags = fixed | UINT64_C(0x8d5), .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    memset(fixture.data[0], 0x5a, PAGE);
    const uint8_t cases[][1] = {{0x80}, {0x81}, {0x83}};
    const uint64_t flags[] = {0x44, 0, 0x04};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        uint8_t expected[PAGE];
        memcpy(fixture.data[0] + slot, cases[i], sizeof cases[i]);
        memcpy(expected, fixture.data[0], sizeof expected);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        put_entry(&fixture, 3, DATA_VA, leaf & ~PTE_WRITE);
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA && state.cr2 == DATA_VA + slot);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data[0], expected, sizeof expected));

        put_entry(&fixture, 3, DATA_VA, leaf);
        expected[slot] &= 0x7f;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(result.memory_address == DATA_VA + slot && result.memory_width == 1);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert((state.rflags & ~UINT64_C(0x10)) == (fixed | flags[i]));
        assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        assert(!memcmp(fixture.data[0], expected, sizeof expected));
        assert(get_entry(&fixture, 3, DATA_VA) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    unsigned device_calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &device_calls,
               observed_read, observed_write) == SKR_MACHINE_OK);
    put_entry(&fixture, 3, DATA_VA, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    uint8_t page_before[PAGE];
    memcpy(page_before, fixture.data[0], sizeof page_before);
    SkrX64SystemState state = initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
            sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && !device_calls &&
           !result.mmio_accesses && !result.instructions);
    assert(state.rip == initial.rip && state.rflags == initial.rflags &&
           state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(!memcmp(fixture.data[0], page_before, sizeof page_before));

    puts("AND byte [RSP+disp8],DL: checked RAM, flags, write fault and MMIO denial PASS");
}

static void verify_system_memory_and_dword_register(SkrX64RunMode mode) {
    const uint8_t code[] = {0x21, 0x05, 0x2a, 0x20, 0x00, 0x00};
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
        .registers = {[0] = UINT64_C(0xa5a5a5a5ffffff7f), [4] = DATA_VA + PAGE},
        .rip = CODE_VA, .rflags = fixed | UINT64_C(0x8d5), .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    memset(fixture.data[0], 0x5a, PAGE);
    const uint8_t cases[][4] = {{0x80, 0, 0, 0x80}, {0x80, 0, 0, 0}, {0x81, 0x80, 0x12, 0x34}};
    const uint64_t flags[] = {0x84, 0x44, 0};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        uint8_t expected[PAGE];
        memcpy(fixture.data[0] + slot, cases[i], sizeof cases[i]);
        memcpy(expected, fixture.data[0], sizeof expected);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        put_entry(&fixture, 3, DATA_VA, leaf & ~PTE_WRITE);
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA && state.cr2 == DATA_VA + slot);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data[0], expected, sizeof expected));

        put_entry(&fixture, 3, DATA_VA, leaf);
        expected[slot] &= 0x7f;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(result.memory_address == DATA_VA + slot && result.memory_width == 4);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert((state.rflags & ~UINT64_C(0x10)) == (fixed | flags[i]));
        assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        assert(!memcmp(fixture.data[0], expected, sizeof expected));
        assert(get_entry(&fixture, 3, DATA_VA) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    unsigned device_calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &device_calls,
               observed_read, observed_write) == SKR_MACHINE_OK);
    put_entry(&fixture, 3, DATA_VA, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    uint8_t page_before[PAGE];
    memcpy(page_before, fixture.data[0], sizeof page_before);
    SkrX64SystemState state = initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
            sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && !device_calls &&
           !result.mmio_accesses && !result.instructions);
    assert(state.rip == initial.rip && state.rflags == initial.rflags &&
           state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(!memcmp(fixture.data[0], page_before, sizeof page_before));

    /* Same instruction crossing into a read-only second page. Neither
       half, nor any architectural flag, may commit before the fault. */
    init_fixture(&fixture);
    const uint8_t crossing[] = {0x21, 0x05, 0xf8, 0x2f, 0x00, 0x00};
    memcpy(fixture.code[0], crossing, sizeof crossing);
    put_entry(&fixture, 3, DATA_VA + PAGE, DATA_PA1 | PTE_PRESENT | PTE_NX);
    state = initial;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
            sizeof crossing, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip == CODE_VA && state.cr2 == DATA_VA + PAGE);
    assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(fixture.data[0][PAGE-2] == 0x5a && fixture.data[0][PAGE-1] == 0x5a &&
           fixture.data[1][0] == 0xa5 && fixture.data[1][1] == 0xa5);
    assert(!leaf_ad(&fixture, DATA_VA) && !leaf_ad(&fixture, DATA_VA + PAGE));
    puts("AND r/m32,r32: 3 results, 3 precise faults/retries, MMIO and split denial PASS");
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
        unsigned device_calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                   SKR_MACHINE_READ | SKR_MACHINE_WRITE, &device_calls,
                   observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, target, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                   sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && !device_calls);
        assert(!result.mmio_accesses && !result.instructions && state.rip == CODE_VA);
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(!memcmp(fixture.data, expected, sizeof expected));
    }
    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    assert(skr_x64_lift_block(code,sizeof code,CODE_VA,&program,&lift)==USIR_STATUS_UNSUPPORTED);
    assert(!lift.instruction_count && !program.instruction_count);
    usir_program_free(&program);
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


static void verify_system_locked_memory_and_byte(SkrX64RunMode mode, unsigned ds) {
    const uint64_t linux_rip = UINT64_C(0xffffffff837e83c2);
    const uint64_t first = UINT64_C(0xffffffff83782a80);
    const uint64_t second = UINT64_C(0xffffffff83782a00);
    const uint8_t bytes[] = {
        ds ? 0x3e : 0xf0, 0x80, 0x25, 0xb6, 0xa6, 0xf9, 0xff, 0xfe,
        ds ? 0x3e : 0xf0, 0x80, 0x25, 0x2e, 0xa6, 0xf9, 0xff, 0xfe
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
        {0xf0, 0x80, 0x28, 0xfe}        /* Byte SUB remains unsupported here. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(code, rejected[sample], sizeof rejected[sample]);
        if (ds) code[0] = 0x3e;
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, linux_rip,
                                  sizeof bytes, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == (ds ? 0x3e : 0xf0) && state.rip == linux_rip);
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(!memcmp(fixture.data[0], expected, sizeof expected));
        assert(!calls && !result.mmio_accesses && get_entry(&fixture, 3, first) == mmio_leaf);
    }
    if (ds) puts("DS AND byte: flags, unchanged neighbors, precise fault cases and five decode refusals PASS");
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
        {{0xf0, 0x66, 0x0f, 0xab, 0x00}, 5}  /* LOCK word destination remains unsupported. */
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

/* Locked qword BTS reuses staged RAM-only RMW in the single-vCPU runner. */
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
        {0xf0,0x48,0x0f,0xba,0x30,0}, /* no-displacement LOCK BTR stays unadmitted */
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

static void verify_paged_locked_btr_register(SkrX64RunMode mode, unsigned ds) {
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
    const uint8_t ds_exact[] = {0x3e,0x49,0x0f,0xb3,0x94,0x24,0x40,0x05,0x00,0x00};
    const uint8_t *bytes = ds ? ds_exact : exact;
    const size_t length_exact = ds ? sizeof ds_exact : sizeof exact;
    const unsigned delta = ds ? 0x510u : 0;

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
    memcpy(code, bytes, length_exact);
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
                .registers = {[2] = ds ? positions[sample].index : 0, [3] = ds ? 0 : positions[sample].index, [4] = next_page,
                              [12] = ds ? target - positions[sample].base_distance - delta : 0,
                              [13] = ds ? 0 : target - positions[sample].base_distance},
                .rip = rip, .rflags = fixed | undefined | UINT64_C(0x40) | !old_bit,
                .defined_flags = (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_ZF) | preserved_zf
            };
            SkrX64SystemState state = initial;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, rip,
                                      length_exact, &state, 1, mode, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == rip + length_exact);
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
        .registers = {[2] = ds ? UINT64_MAX : 0, [3] = ds ? 0 : UINT64_MAX, [4] = next_page,
                      [12] = ds ? split - 0x28 - delta : 0, [13] = ds ? 0 : split - 0x28},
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
                                  length_exact, &state, 1, mode, &result) ==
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
                              length_exact, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + length_exact);
    assert(result.memory_address == split && result.memory_width == 8);
    assert(state.rflags == (fixed | UINT64_C(0x40)) && state.defined_flags == (CMP_CF | CMP_ZF | CMP_DF));
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert(get_entry(&fixture, 3, data_page) == (first_entry | PTE_ACCESSED | PTE_DIRTY));
    assert(get_entry(&fixture, 3, next_page) == (second_entry | PTE_ACCESSED | PTE_DIRTY));

    static const struct { uint8_t bytes[6]; unsigned length; } rejected[] = {
        {{0xf0, 0x49, 0x0f, 0xb3, 0xdd}, 5},       /* Register BTR. */
        {{0xf0, 0x0f, 0xb3, 0x5d, 0x30}, 5},       /* Dword BTR. */
        {{0xf0, 0x49, 0x0f, 0xa3, 0x5d, 0x30}, 6}  /* LOCK BT. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        const unsigned length = rejected[sample].length;
        memcpy(code, rejected[sample].bytes, length);
        if (ds) code[0] = 0x3e;
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, rip,
                                  length, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == rip && state.rflags == initial.rflags);
        assert(state.defined_flags == initial.defined_flags);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(!memcmp(fixture.data, expected, sizeof expected));
    }
    if (ds) puts("DS BTR: 10 bit cases, split retry, three precise faults and three decode refusals PASS");
}

static void verify_paged_ds_bts_register(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[] = {0x3e,0x4c,0x0f,0xab,0x38};
    memcpy(fixture.code[0], bytes, sizeof bytes);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (unsigned old = 0; old != 2; ++old) {
        fixture.data[0][8] = (uint8_t)old;
        SkrX64SystemState state = {.rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
            .registers = {[0]=DATA_VA, [4]=DATA_VA+PAGE, [15]=64}};
        const SkrX64SystemState initial = state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                sizeof bytes, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof bytes);
        assert(result.memory_address == DATA_VA+8 && result.memory_width == 8);
        assert(fixture.data[0][8] == 1 && fixture.data[0][7] == 0x5a && fixture.data[0][9] == 0x5a);
        assert((state.rflags & CMP_CF) == old && !memcmp(state.registers, initial.registers, sizeof state.registers));
    }
    fixture.code[0][4] = 0xf8; /* DS-prefixed register BTS remains out of scope. */
    SkrX64SystemState state = {.rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED};
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
            sizeof bytes, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(!result.instructions && state.rip == CODE_VA);
    puts("DS BTS: R15 selects both old-bit states; register encoding refused");
}

static void verify_paged_xadd_register(SkrX64RunMode mode, unsigned ds) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[] = {0x3e,0x49,0x0f,0xc1,0x86,0xf0,0x03,0,0};
    const uint8_t plain[]={0x48,0x0f,0xc1,0x10};
    const unsigned length=ds ? sizeof bytes : sizeof plain;
    memcpy(fixture.code[0],ds ? bytes : plain,length);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    const struct { uint64_t mem, reg, sum, flags; } cases[] = {
        {UINT64_MAX,1,0,0x55},
        {UINT64_C(0x7fffffffffffffff),1,UINT64_C(0x8000000000000000),0x894},
        {0,0,0,0x44},
        {5,4,9,4}
    };
    for (unsigned i = 0; i != sizeof cases/sizeof cases[0]; ++i) {
        assert(skr_machine_write_le(&fixture.machine, DATA_PA0+0x3f0, 8, cases[i].mem) == SKR_MACHINE_OK);
        SkrX64SystemState state = {.rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | 0x400,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
            .registers = {[0]=ds ? cases[i].reg : DATA_VA+0x3f0, [2]=ds ? 0 : cases[i].reg, [4]=DATA_VA+PAGE, [14]=DATA_VA}};
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                length, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        uint64_t saved;
        assert(skr_machine_read_le(&fixture.machine, DATA_PA0+0x3f0, 8, &saved)==SKR_MACHINE_OK);
        assert(result.instructions == 1 && state.rip == CODE_VA + length &&
               state.registers[ds ? 0 : 2] == cases[i].mem && saved == cases[i].sum);
        assert(result.memory_address == DATA_VA+0x3f0 && result.memory_width == 8);
        assert(state.rflags == (SKR_X64_INTERRUPT_RFLAGS_FIXED | 0x400 | cases[i].flags));
    }
    uint8_t before[2][PAGE];
    memcpy(before,fixture.data,sizeof before);
    const uint64_t boundary = DATA_VA+PAGE;
    unsigned device_calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE, &device_calls, observed_read, observed_write) == SKR_MACHINE_OK);
    for (unsigned mmio=0; mmio<2; ++mmio) {
        put_entry(&fixture, 3, boundary, (mmio ? MMIO_PA | PTE_WRITE : DATA_PA1) |
                                        PTE_PRESENT | PTE_NX);
        SkrX64SystemState state = {.rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | 1,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
            .registers = {[0]=ds ? 7 : boundary-4, [2]=ds ? 0 : 7, [4]=boundary, [14]=boundary-4-0x3f0}};
        const SkrX64SystemState initial = state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                length, &state, 1, mode, &result) ==
                (mmio ? SKR_X64_RUN_MEMORY_FAULT : SKR_X64_RUN_INTERRUPT_FAULT));
        assert(!result.instructions && !device_calls && !result.mmio_accesses &&
               state.rip == CODE_VA && state.rflags == initial.rflags);
        assert(!memcmp(fixture.data,before,sizeof before) &&
               !memcmp(state.registers,initial.registers,sizeof state.registers));
    }
    printf("%s XADD: four results and flags, split read-only and MMIO refusals PASS\n",ds ? "DS" : "plain");
}

static void verify_paged_ds_cmpxchg_register(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[] = {0x3e,0x49,0x0f,0xb1,0x55,0x00};
    memcpy(fixture.code[0], bytes, sizeof bytes);
    const uint64_t original = UINT64_C(0x8877665544332211);
    const uint64_t replacement = UINT64_C(0x1020304050607080);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (unsigned equal = 0; equal < 2; ++equal) {
        assert(skr_machine_write_le(&fixture.machine, DATA_PA0, 8, original) == SKR_MACHINE_OK);
        SkrX64SystemState state = {.rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | 0x400,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
            .registers = {[0]=equal ? original : original-1, [2]=replacement,
                          [4]=DATA_VA+PAGE, [13]=DATA_VA}};
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                sizeof bytes, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        uint64_t saved;
        assert(skr_machine_read_le(&fixture.machine, DATA_PA0, 8, &saved)==SKR_MACHINE_OK);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof bytes &&
               state.registers[0] == original && state.registers[2] == replacement &&
               saved == (equal ? replacement : original));
        assert(result.memory_address == DATA_VA && result.memory_width == 8);
        assert(!!(state.rflags & 0x40u) == equal && !!(state.rflags & 1u) == !equal);
    }
    uint8_t before[2][PAGE];
    memcpy(before,fixture.data,sizeof before);
    const uint64_t boundary = DATA_VA+PAGE;
    unsigned device_calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE, &device_calls, observed_read, observed_write) == SKR_MACHINE_OK);
    for (unsigned mmio=0; mmio<2; ++mmio) {
        put_entry(&fixture, 3, boundary, (mmio ? MMIO_PA | PTE_WRITE : DATA_PA1) |
                                        PTE_PRESENT | PTE_NX);
        SkrX64SystemState state = {.rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | 0x40,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
            .registers = {[0]=7, [2]=replacement, [4]=boundary, [13]=boundary-4}};
        const SkrX64SystemState initial = state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                sizeof bytes, &state, 1, mode, &result) ==
                (mmio ? SKR_X64_RUN_MEMORY_FAULT : SKR_X64_RUN_INTERRUPT_FAULT));
        assert(!result.instructions && !device_calls && !result.mmio_accesses &&
               state.rip == CODE_VA && state.rflags == initial.rflags);
        assert(!memcmp(fixture.data,before,sizeof before) &&
               !memcmp(state.registers,initial.registers,sizeof state.registers));
    }
    puts("DS CMPXCHG: success, mismatch, split read-only and MMIO denial PASS");
}

static void verify_paged_ds_cmpxchg_dword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[] = {0x3e,0x0f,0xb1,0x13};
    memcpy(fixture.code[0], bytes, sizeof bytes);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs=8,.ss=16}, .lapic=&lapic};
    const uint64_t high = UINT64_C(0xaabbccdd00000000);
    for (unsigned equal=0; equal<2; ++equal) {
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0,8,UINT64_C(0xfeedbeef87654321))==SKR_MACHINE_OK);
        SkrX64SystemState state = {.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
            .registers={[0]=high | (equal ? 0x87654321u : 0x87654320u),
                        [2]=high | 0x99887766u, [3]=DATA_VA, [4]=DATA_VA+PAGE}};
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
            &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==4 && state.rip==CODE_VA+sizeof bytes);
        uint64_t after;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&after)==SKR_MACHINE_OK);
        assert(after==(equal ? UINT64_C(0xfeedbeef99887766) : UINT64_C(0xfeedbeef87654321)));
        assert(state.registers[0]==((equal ? high : 0)|0x87654321u));
        assert(!!(state.rflags&0x40u)==equal && !!(state.rflags&1u)==!equal);
    }
    puts("DS CMPXCHG dword: preserve RAX on match; zero extend on mismatch PASS");
}

static void verify_paged_ds_dec_dword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[] = {0x3e,0x41,0xff,0x4d,0x34};
    memcpy(fixture.code[0], bytes, sizeof bytes);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct { uint32_t old, result; uint64_t flags; } cases[] = {
        {1,0,0x44},{0,UINT32_MAX,0x94},{0x80000000u,0x7fffffffu,0x814}
    };
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        for (unsigned cf=0; cf<2; ++cf) {
            assert(skr_machine_write_le(&fixture.machine,DATA_PA0+0x34,8,
                       UINT64_C(0xaaaabbbb00000000) | cases[i].old)==SKR_MACHINE_OK);
            SkrX64SystemState state = {.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED | cf,
                .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
                .registers={[4]=DATA_VA+PAGE,[13]=DATA_VA}};
            const SkrX64SystemState initial = state;
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                       &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
            uint64_t saved;
            assert(skr_machine_read_le(&fixture.machine,DATA_PA0+0x34,8,&saved)==SKR_MACHINE_OK);
            assert(result.instructions==1 && result.memory_width==4 && state.rip==CODE_VA+sizeof bytes);
            assert(saved==(UINT64_C(0xaaaabbbb00000000)|cases[i].result));
            assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags|cf));
            assert(!memcmp(initial.registers,state.registers,sizeof state.registers));
        }
    }
    unsigned device_calls=0;
    assert(skr_machine_map_mmio(&fixture.machine,MMIO_PA,PAGE,SKR_MACHINE_READ|SKR_MACHINE_WRITE,
                               &device_calls,observed_read,observed_write)==SKR_MACHINE_OK);
    put_entry(&fixture,3,DATA_VA,MMIO_PA|PTE_PRESENT|PTE_WRITE|PTE_NX);
    SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|1,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[4]=DATA_VA+PAGE,[13]=DATA_VA}};
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
               &state,1,mode,&result)==SKR_X64_RUN_MEMORY_FAULT);
    assert(!device_calls && !result.instructions && state.rip==CODE_VA);
    puts("DS DEC dword: 6 results and flag preservation; MMIO refusal PASS");
}

static void verify_paged_ds_add_qword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t indexed[] = {0x3e,0x4d,0x01,0xa4,0x05,0x90,0,0,0};
    const uint8_t relative[] = {0x3e,0x4c,0x01,0x25,0xf8,0x1f,0,0};
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt={.cs=8,.ss=16},.lapic=&lapic};
    for (unsigned rip=0; rip<2; ++rip) {
        const size_t n = rip ? sizeof relative : sizeof indexed;
        memcpy(fixture.code[0],rip ? relative : indexed,n);
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0,8,UINT64_MAX)==SKR_MACHINE_OK);
        SkrX64SystemState state = {.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
            .registers={[0]=0x10,[4]=DATA_VA+PAGE,[12]=1,[13]=DATA_VA-0xa0}};
        const SkrX64SystemState initial=state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,n,
            &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        uint64_t saved;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&saved)==SKR_MACHINE_OK);
        assert(saved==0 && fixture.data[0][8]==0x5a && state.rflags==0x57);
        assert(result.instructions==1 && result.memory_width==8 && result.memory_address==DATA_VA &&
               state.rip==CODE_VA+n && !memcmp(state.registers,initial.registers,sizeof state.registers));
    }
    memcpy(fixture.code[0],indexed,sizeof indexed);
    const uint64_t boundary=DATA_VA+PAGE;
    put_entry(&fixture,3,boundary,DATA_PA1|PTE_PRESENT|PTE_NX);
    uint8_t before[2][PAGE];
    memcpy(before,fixture.data,sizeof before);
    SkrX64SystemState state = {.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|1,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[0]=0x10,[4]=boundary,[12]=1,[13]=boundary-4-0xa0}};
    const SkrX64SystemState initial=state;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof indexed,
           &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.cr2==boundary &&
           state.rflags==initial.rflags && !memcmp(fixture.data,before,sizeof before) &&
           !memcmp(state.registers,initial.registers,sizeof state.registers));
    puts("DS ADD qword: indexed and RIP-relative operands, flags and split refusal PASS");
}

static void verify_paged_ds_inc_qword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x3e,0x48,0xff,0x40,0x20};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct { uint64_t old, next, flags; } cases[] = {
        {0,1,0},{UINT64_MAX,0,0x54},
        {UINT64_C(0x7fffffffffffffff),UINT64_C(0x8000000000000000),0x894}
    };
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i)
        for (unsigned cf=0;cf<2;++cf) {
            assert(skr_machine_write_le(&fixture.machine,DATA_PA0+0x20,8,cases[i].old)==SKR_MACHINE_OK);
            SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|cf,
                .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
                .registers={[0]=DATA_VA,[4]=DATA_VA+PAGE}};
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                       &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
            uint64_t actual;
            assert(skr_machine_read_le(&fixture.machine,DATA_PA0+0x20,8,&actual)==SKR_MACHINE_OK);
            assert(actual==cases[i].next && result.memory_width==8 &&
                   state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags|cf));
            assert(state.rip==CODE_VA+sizeof bytes && state.registers[0]==DATA_VA && result.instructions==1);
        }
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    uint64_t before, after;
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0+0x20,8,&before)==SKR_MACHINE_OK);
    SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|1,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[0]=DATA_VA,[4]=DATA_VA+PAGE}};
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
             &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0+0x20,8,&after)==SKR_MACHINE_OK);
    assert(before==after && !result.instructions && state.rip==CODE_VA &&
           state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|1));
    puts("DS INC qword: six results with CF preserved and denied write without mutation PASS");
}

static void verify_paged_ds_dec_qword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x3e,0x48,0xff,0x4f,0x18};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct { uint64_t old, next, flags; } cases[] = {
        {1,0,0x44},{0,UINT64_MAX,0x94},
        {UINT64_C(0x8000000000000000),UINT64_C(0x7fffffffffffffff),0x814}
    };
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i)
        for (unsigned cf=0;cf<2;++cf) {
            assert(skr_machine_write_le(&fixture.machine,DATA_PA0+0x18,8,cases[i].old)==SKR_MACHINE_OK);
            SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|cf,
                .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
                .registers={[7]=DATA_VA,[4]=DATA_VA+PAGE}};
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                       &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
            uint64_t actual;
            assert(skr_machine_read_le(&fixture.machine,DATA_PA0+0x18,8,&actual)==SKR_MACHINE_OK);
            assert(actual==cases[i].next && result.memory_width==8 &&
                   state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags|cf));
            assert(state.rip==CODE_VA+sizeof bytes && state.registers[7]==DATA_VA && result.instructions==1);
        }
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    uint64_t before, after;
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0+0x18,8,&before)==SKR_MACHINE_OK);
    SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|1,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[7]=DATA_VA,[4]=DATA_VA+PAGE}};
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
             &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0+0x18,8,&after)==SKR_MACHINE_OK);
    assert(before==after && !result.instructions && state.rip==CODE_VA &&
           state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|1));
    puts("DS DEC qword: six results with CF preserved and denied write without mutation PASS");
}
static void verify_paged_ds_inc_dword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x3e,0xff,0x03};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct { uint64_t old, next, flags; } cases[] = {
        {0,1,0},{UINT32_MAX,0,0x54},
        {UINT32_C(0x7fffffff),UINT32_C(0x80000000),0x894}
    };
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i)
        for (unsigned cf=0;cf<2;++cf) {
            assert(skr_machine_write_le(&fixture.machine,DATA_PA0,8,UINT64_C(0xaabbccdd00000000)|cases[i].old)==SKR_MACHINE_OK);
            SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|cf,
                .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
                .registers={[3]=DATA_VA,[4]=DATA_VA+PAGE}};
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                       &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
            uint64_t actual;
            assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&actual)==SKR_MACHINE_OK);
            assert(actual==(UINT64_C(0xaabbccdd00000000)|cases[i].next) && result.memory_width==4 &&
                   state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags|cf));
            assert(state.rip==CODE_VA+sizeof bytes && state.registers[3]==DATA_VA && result.instructions==1);
        }
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    uint64_t before, after;
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&before)==SKR_MACHINE_OK);
    SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|1,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[3]=DATA_VA,[4]=DATA_VA+PAGE}};
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
             &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&after)==SKR_MACHINE_OK);
    assert(before==after && !result.instructions && state.rip==CODE_VA &&
           state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|1));
    puts("DS INC dword: six results with CF preserved and denied write without mutation PASS");
}


static void verify_paged_ds_and_r12(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x3e,0x41,0x80,0x24,0x24,0xfe};
    const uint8_t rejected[]={0x3e,0x41,0x80,0xe4,0xfe}; /* not a memory operand */
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|1u,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[4]=DATA_VA+0x100,[12]=DATA_VA}};
    for (unsigned old=1;old<=3;old+=2) {
        fixture.data[0][0]=(uint8_t)old;
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==1 && result.memory_address==DATA_VA);
        assert(state.rip==CODE_VA+sizeof bytes && fixture.data[0][0]==(old&0xfe) &&
               fixture.data[0][0x100]==0x5a && fixture.data[0][1]==0x5a);
        assert((state.rflags&0x45u)==(old==1 ? 0x44u : 0u));
        assert(!memcmp(initial.registers,state.registers,sizeof initial.registers));
    }
    memcpy(fixture.code[0],rejected,sizeof rejected);
    SkrX64SystemState state=initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof rejected,
           &state,1,mode,&result)==SKR_X64_RUN_UNSUPPORTED_GUEST && !result.instructions);
    puts("DS AND R12: REX.B selects R12, not RSP; flags and refusal PASS");
}

static void verify_paged_ds_xadd_dword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x3e,0x0f,0xc1,0x13};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint32_t old, add, next, flags;} cases[]={
        {UINT32_MAX,1,0,0x55},{0x7fffffffu,1,0x80000000u,0x894}
    };
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0,8,
            UINT64_C(0xcafefeed00000000)|cases[i].old)==SKR_MACHINE_OK);
        SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
            .registers={[2]=UINT64_C(0xdeadbeef00000000)|cases[i].add,[3]=DATA_VA,[4]=DATA_VA+PAGE}};
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==4 && state.registers[2]==cases[i].old);
        assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags));
        uint64_t after;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&after)==SKR_MACHINE_OK);
        assert(after==(UINT64_C(0xcafefeed00000000)|cases[i].next));
    }
    puts("DS XADD dword: two arithmetic cases, source zero-extension and memory width PASS");
}

static void verify_paged_gs_xadd_dword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x65,0x0f,0xc1,0x02};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint32_t old, add, next, flags;} cases[]={
        {UINT32_MAX,1,0,0x55},{0x7fffffffu,1,0x80000000u,0x894}
    };
    const uint64_t leaf=get_entry(&fixture,3,DATA_VA);
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0,8,
            UINT64_C(0xcafefeed00000000)|cases[i].old)==SKR_MACHINE_OK);
        SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
            .registers={[0]=UINT64_C(0xdeadbeef00000000)|cases[i].add,[2]=0x20,[4]=DATA_VA+PAGE},
            .segment_bases={.gs=DATA_VA-0x20}};
        SkrX64RunResult result;
        const SkrX64SystemState before=state;
        put_entry(&fixture,3,DATA_VA,leaf&~PTE_WRITE);
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA);
        assert(!memcmp(state.registers,before.registers,sizeof state.registers) && state.rflags==before.rflags);
        put_entry(&fixture,3,DATA_VA,leaf);
        state=before;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==4 && result.memory_address==DATA_VA && state.registers[0]==cases[i].old);
        assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags));
        uint64_t after;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&after)==SKR_MACHINE_OK);
        assert(after==(UINT64_C(0xcafefeed00000000)|cases[i].next));
    }
    puts("GS XADD dword: two arithmetic cases, source zero-extension and memory width PASS");
}

static void verify_paged_qword_or_imm32(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x48,0x81,0x8b,0x70,1,0,0,0,2,0,0};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint64_t old, next, flags; uint32_t imm;} cases[]={
        {0,0x200,4,0x200}, {1,UINT64_C(0xffffffff80000001),0x80,0x80000000u}, {0,0,0x44,0}
    };
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0+0x170,8,cases[i].old)==SKR_MACHINE_OK);
        for (unsigned j=0;j<4;++j) fixture.code[0][7+j]=(uint8_t)(cases[i].imm>>(8*j));
        SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|0x801,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[3]=DATA_VA,[4]=DATA_VA+PAGE}};
        const SkrX64SystemState initial=state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==8 &&
               result.memory_address==DATA_VA+0x170 && state.rip==CODE_VA+sizeof bytes);
        assert((state.rflags&~UINT64_C(0x10))==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags));
        assert(!memcmp(initial.registers,state.registers,sizeof state.registers));
        uint64_t after;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0+0x170,8,&after)==SKR_MACHINE_OK);
        assert(after==cases[i].next && fixture.data[0][0x178]==0x5a);
    }
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|1,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[3]=DATA_VA,[4]=DATA_VA+PAGE}};
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
             &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA+0x170 &&
           state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|1));
    puts("OR qword,imm32: sign extension, flags, memory width and denied write PASS");
}

static void verify_paged_ds_sub_dword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x3e,0x81,0x6f,0x04,0x01,0x00,0x00,0x80};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint32_t old, next, flags;} cases[]={
        {0x80000001u,0,0x44u},{0x80000000u,UINT32_MAX,0x95u},{0,0x7fffffffu,0x15u}
    };
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0+4,8,
                    UINT64_C(0xbabecafe00000000)|cases[i].old)==SKR_MACHINE_OK);
        SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[7]=DATA_VA,[4]=DATA_VA+PAGE}};
        const SkrX64SystemState initial=state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==4 && result.memory_address==DATA_VA+4);
        assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags));
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        uint64_t after;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0+4,8,&after)==SKR_MACHINE_OK);
        assert(after==(UINT64_C(0xbabecafe00000000)|cases[i].next));
    }
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|1,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[7]=DATA_VA,[4]=DATA_VA+PAGE}};
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA+4 &&
           state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|1));
    puts("DS SUB dword: three results and flags, precise protection fault PASS");
}

static void verify_paged_ds_sub_qword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x3e,0x48,0x29,0x05,0xfc,0x1f,0x00,0x00};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint64_t old, next, flags;} cases[]={
        {1,0,0x44u},{0,UINT64_MAX,0x95u},{UINT64_C(1)<<63,INT64_MAX,0x814u}
    };
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0+4,8,
                    cases[i].old)==SKR_MACHINE_OK);
        SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[0]=1,[4]=DATA_VA+PAGE}};
        const SkrX64SystemState initial=state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==8 && result.memory_address==DATA_VA+4);
        assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags));
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        uint64_t after;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0+4,8,&after)==SKR_MACHINE_OK);
        assert(after==(cases[i].next));
    }
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|1,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[0]=1,[4]=DATA_VA+PAGE}};
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA+4 &&
           state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|1));
    puts("DS SUB qword RIP-relative: three results and flags, precise protection fault PASS");
}

static void verify_paged_ds_sub_qword_disp8(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x3e,0x48,0x29,0x42,0x28};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint64_t old, next, flags;} cases[]={
        {1,0,0x44u},{0,UINT64_MAX,0x95u},{UINT64_C(1)<<63,INT64_MAX,0x814u}
    };
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0+4,8,
                    cases[i].old)==SKR_MACHINE_OK);
        SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[0]=1,[2]=DATA_VA+4-0x28,[4]=DATA_VA+PAGE}};
        const SkrX64SystemState initial=state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==8 && result.memory_address==DATA_VA+4);
        assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags));
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        uint64_t after;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0+4,8,&after)==SKR_MACHINE_OK);
        assert(after==(cases[i].next));
    }
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|1,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[0]=1,[2]=DATA_VA+4-0x28,[4]=DATA_VA+PAGE}};
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA+4 &&
           state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|1));
    puts("DS SUB qword base+disp8: three results and flags, precise protection fault PASS");
}

static void verify_paged_ds_add_qword_imm32(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    uint8_t bytes[]={0x3e,0x49,0x81,0x84,0x24,0xa0,0,0,0,0,0x10,0,0};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint64_t old, next, flags; uint32_t imm;} cases[]={
        {UINT64_C(0xfffffffffffff000),0,0x45u,0x1000u},
        {INT64_MAX-0xfff,UINT64_C(1)<<63,0x884u,0x1000u},
        {0,UINT64_MAX,0x84u,UINT32_MAX}
    };
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0+4,8,
                    cases[i].old)==SKR_MACHINE_OK);
        for (unsigned j=0;j<4;++j) fixture.code[0][9+j]=(uint8_t)(cases[i].imm>>(8*j));
        SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[0]=1,[12]=DATA_VA+4-0xa0,[4]=DATA_VA+PAGE}};
        const SkrX64SystemState initial=state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==8 && result.memory_address==DATA_VA+4);
        assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags));
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        uint64_t after;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0+4,8,&after)==SKR_MACHINE_OK);
        assert(after==(cases[i].next));
    }
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|1,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[0]=1,[12]=DATA_VA+4-0xa0,[4]=DATA_VA+PAGE}};
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA+4 &&
           state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|1));
    puts("DS ADD qword imm32: three results and flags, precise protection fault PASS");
}

static void verify_paged_ds_sub_qword_imm32(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    uint8_t bytes[]={0x3e,0x48,0x81,0xa8,0xa0,0,0,0,0,0x10,0,0};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint64_t old, next, flags; uint32_t imm;} cases[]={
        {0x1000u,0,0x44u,0x1000u},
        {UINT64_C(1)<<63,UINT64_C(0x7ffffffffffff000),0x804u,0x1000u},
        {0,1,0x11u,UINT32_MAX}
    };
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0+4,8,
                    cases[i].old)==SKR_MACHINE_OK);
        for (unsigned j=0;j<4;++j) fixture.code[0][8+j]=(uint8_t)(cases[i].imm>>(8*j));
        SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[0]=DATA_VA+4-0xa0,[4]=DATA_VA+PAGE}};
        const SkrX64SystemState initial=state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==8 && result.memory_address==DATA_VA+4);
        assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags));
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        uint64_t after;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0+4,8,&after)==SKR_MACHINE_OK);
        assert(after==(cases[i].next));
    }
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|1,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[0]=DATA_VA+4-0xa0,[4]=DATA_VA+PAGE}};
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA+4 &&
           state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|1));
    puts("DS SUB qword imm32: three results and flags, precise protection fault PASS");
}

static void verify_paged_ds_add_dword_imm32(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x3e,0x81,0x43,0x04,0x01,0x00,0x00,0x80};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint32_t old, next, flags;} cases[]={
        {0x7fffffffu,0,0x55u},{0x80000000u,1,0x801u},{0,0x80000001u,0x80u}
    };
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0+4,8,
                    UINT64_C(0xbabecafe00000000)|cases[i].old)==SKR_MACHINE_OK);
        SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[3]=DATA_VA,[4]=DATA_VA+PAGE}};
        const SkrX64SystemState initial=state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==4 && result.memory_address==DATA_VA+4);
        assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags));
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        uint64_t after;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0+4,8,&after)==SKR_MACHINE_OK);
        assert(after==(UINT64_C(0xbabecafe00000000)|cases[i].next));
    }
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    SkrX64SystemState state={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|1,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[3]=DATA_VA,[4]=DATA_VA+PAGE}};
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA+4 &&
           state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|1));
    puts("DS ADD imm32 dword: three results and flags, precise protection fault PASS");
}

static void verify_paged_ds_add_imm8_qword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x3e,0x48,0x83,0x00,0x01};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint64_t old, next, flags; uint8_t imm;} cases[]={
        {UINT64_MAX,0,0x55,1},{0,UINT64_MAX,0x84,0xff},{1,0,0x55,0xff}
    };
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[0]=DATA_VA,[4]=DATA_VA+PAGE}};
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        fixture.code[0][4]=cases[i].imm;
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0,8,cases[i].old)==SKR_MACHINE_OK);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==8 &&
               result.memory_address==DATA_VA && !memcmp(initial.registers,state.registers,sizeof state.registers));
        uint64_t actual;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&actual)==SKR_MACHINE_OK);
        assert(actual==cases[i].next && state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags));
    }
    fixture.code[0][3]=0xc0;
    SkrX64SystemState state=initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
              &state,1,mode,&result)==SKR_X64_RUN_UNSUPPORTED_GUEST && !result.instructions);
    puts("DS ADD qword,imm8: sign extension, flags and register-form refusal PASS");
}
static void verify_paged_ds_sub_imm8_qword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x3e,0x48,0x83,0x2f,0x01};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint64_t old, next, flags; uint8_t imm;} cases[]={
        {1,0,0x44,1},{0,1,0x11,0xff},{0,UINT64_MAX,0x95,1}
    };
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[7]=DATA_VA,[4]=DATA_VA+PAGE}};
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        fixture.code[0][4]=cases[i].imm;
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0,8,cases[i].old)==SKR_MACHINE_OK);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==8 &&
               result.memory_address==DATA_VA && !memcmp(initial.registers,state.registers,sizeof state.registers));
        uint64_t actual;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&actual)==SKR_MACHINE_OK);
        assert(actual==cases[i].next && state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags));
    }
    fixture.code[0][3]=0xe8;
    SkrX64SystemState state=initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
              &state,1,mode,&result)==SKR_X64_RUN_UNSUPPORTED_GUEST && !result.instructions);
    puts("DS SUB qword,imm8: sign extension, flags and register-form refusal PASS");
}


static void verify_paged_word_or_imm(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint8_t code[6]; unsigned len; uint16_t old, next; unsigned flags;} cases[]={
        {{0x66,0x83,0x4b,0x70,0x40},5,0x1201,0x1241,4},
        {{0x66,0x83,0x4b,0x70,0x80},5,0x0010,0xff90,0x84},
        {{0x66,0x81,0x4b,0x70,0x00,0x80},6,1,0x8001,0x80}
    };
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|0x801,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[3]=DATA_VA,[4]=DATA_VA+PAGE}};
    for (size_t i=0;i<sizeof cases/sizeof cases[0];++i) {
        memcpy(fixture.code[0],cases[i].code,cases[i].len);
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0+0x70,4,0xa5a50000u|cases[i].old)==SKR_MACHINE_OK);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,cases[i].len,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==2 &&
               result.memory_address==DATA_VA+0x70 && state.rip==CODE_VA+cases[i].len);
        assert((state.rflags&~UINT64_C(0x10))==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags));
        uint64_t actual;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0+0x70,4,&actual)==SKR_MACHINE_OK);
        assert(actual==(0xa5a50000u|cases[i].next) &&
               !memcmp(initial.registers,state.registers,sizeof state.registers));
    }
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    SkrX64SystemState state=initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,6,
               &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA+0x70 &&
           state.rflags==initial.rflags);
    puts("OR word immediate: three encodings, sign extension, adjacent bytes and protection fault PASS");
}

static void verify_paged_gs_dword_add_register(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x65,0x01,0x35,0x10,0,0,0};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[6]=UINT64_C(0xdeadbeef00000001),[4]=DATA_VA+PAGE},
        .segment_bases={.gs=DATA_VA-CODE_VA-sizeof bytes-0x10}};
    const uint32_t old[]={UINT32_MAX,0x7fffffffu,0};
    const uint64_t flags[]={0x55,0x894,0};
    for (size_t i=0;i<sizeof old/sizeof old[0];++i) {
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0,8,UINT64_C(0xaabbccdd00000000)|old[i])==SKR_MACHINE_OK);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==4 && result.memory_address==DATA_VA &&
                 state.rip==CODE_VA+sizeof bytes && !memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|flags[i]));
        uint64_t actual;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&actual)==SKR_MACHINE_OK);
        assert(actual==(UINT64_C(0xaabbccdd00000000)|(uint32_t)(old[i]+1u)));
    }
    uint64_t before, after;
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&before)==SKR_MACHINE_OK);
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    SkrX64SystemState state=initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
              &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA && state.rflags==initial.rflags);
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&after)==SKR_MACHINE_OK && after==before);
    puts("GS ADD dword register: correct segment, three sums and flags, write protection PASS");
}

static void verify_paged_gs_dword_add_base(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x65,0x44,0x01,0x0a};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[9]=UINT64_C(0xdeadbeef00000001),[2]=0x20,[4]=DATA_VA+PAGE},
        .segment_bases={.gs=DATA_VA-0x20}};
    const uint32_t old[]={UINT32_MAX,0x7fffffffu,0};
    const uint64_t flags[]={0x55,0x894,0};
    for (size_t i=0;i<sizeof old/sizeof old[0];++i) {
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0,8,UINT64_C(0xaabbccdd00000000)|old[i])==SKR_MACHINE_OK);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==4 && result.memory_address==DATA_VA &&
                 state.rip==CODE_VA+sizeof bytes && !memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|flags[i]));
        uint64_t actual;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&actual)==SKR_MACHINE_OK);
        assert(actual==(UINT64_C(0xaabbccdd00000000)|(uint32_t)(old[i]+1u)));
    }
    uint64_t before, after;
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&before)==SKR_MACHINE_OK);
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    SkrX64SystemState state=initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
              &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA && state.rflags==initial.rflags);
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&after)==SKR_MACHINE_OK && after==before);
    puts("GS ADD dword [RDX],R9D: correct segment, three sums and flags, write protection PASS");
}

static void verify_paged_ds_dword_add_base(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x3e,0x44,0x01,0x7b,0x34};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[15]=UINT64_C(0xdeadbeef00000001),[3]=DATA_VA-0x34,[4]=DATA_VA+PAGE}};
    const uint32_t old[]={UINT32_MAX,0x7fffffffu,0};
    const uint64_t flags[]={0x55,0x894,0};
    for (size_t i=0;i<sizeof old/sizeof old[0];++i) {
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0,8,UINT64_C(0xaabbccdd00000000)|old[i])==SKR_MACHINE_OK);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==4 && result.memory_address==DATA_VA &&
                 state.rip==CODE_VA+sizeof bytes && !memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|flags[i]));
        uint64_t actual;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&actual)==SKR_MACHINE_OK);
        assert(actual==(UINT64_C(0xaabbccdd00000000)|(uint32_t)(old[i]+1u)));
    }
    uint64_t before, after;
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&before)==SKR_MACHINE_OK);
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    SkrX64SystemState state=initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
              &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA && state.rflags==initial.rflags);
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&after)==SKR_MACHINE_OK && after==before);
    puts("DS ADD dword [RBX+0x34],R15D: correct segment, three sums and flags, write protection PASS");
}

static void verify_paged_ds_dword_sub_base(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x3e,0x41,0x29,0x39};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[7]=UINT64_C(0xdeadbeef00000001),[9]=DATA_VA,[4]=DATA_VA+PAGE}};
    const uint32_t old[]={0,0x80000000u,1};
    const uint64_t flags[]={0x95,0x814,0x44};
    for (size_t i=0;i<sizeof old/sizeof old[0];++i) {
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0,8,UINT64_C(0xaabbccdd00000000)|old[i])==SKR_MACHINE_OK);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==4 && result.memory_address==DATA_VA &&
                 state.rip==CODE_VA+sizeof bytes && !memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|flags[i]));
        uint64_t actual;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&actual)==SKR_MACHINE_OK);
        assert(actual==(UINT64_C(0xaabbccdd00000000)|(uint32_t)(old[i]-1u)));
    }
    uint64_t before, after;
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&before)==SKR_MACHINE_OK);
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    SkrX64SystemState state=initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
              &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA && state.rflags==initial.rflags);
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&after)==SKR_MACHINE_OK && after==before);
    puts("DS SUB dword [R9],EDI: correct segment, three sums and flags, write protection PASS");
}

static void verify_paged_pause(SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const uint8_t code[]={0xf3,0x90,0x31,0xc0};
    memcpy(f.code[0],code,sizeof code);
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=0xcd7,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[4]=DATA_VA+PAGE,[0]=UINT64_MAX,[1]=0x12345678}};
    SkrX64SystemState state=initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,sizeof code,&state,1,mode,&result)
        ==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(state.rip==CODE_VA+2 && result.instructions==1 && !result.memory_width);
    assert(state.rflags==initial.rflags && state.defined_flags==initial.defined_flags);
    assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
    assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,sizeof code,&state,1,mode,&result)
        ==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(state.rip==CODE_VA+4 && state.registers[0]==0);
    const uint8_t forbidden[]={0xf0,0x90};
    memcpy(f.code[0],forbidden,sizeof forbidden);
    state=initial;
    assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,sizeof forbidden,&state,1,mode,&result)
        ==SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(state.rip==CODE_VA && !result.instructions);
    puts("PAUSE: exact two-byte retirement and preserved flags/registers PASS");
}

static void verify_paged_mfence_profile(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=0x8d7,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[0]=UINT64_MAX,[4]=DATA_VA+PAGE}};
    const uint8_t code[][4]={{0x0f,0xae,0xf0,0},{0x0f,0xae,0xf0,0},
        {0xf0,0x0f,0xae,0xf0},{0x66,0x0f,0xae,0xf0}};
    const size_t n[]={3,2,4,4};
    for (unsigned i=0;i<4;++i) {
        memcpy(fixture.code[0],code[i],n[i]);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        const SkrX64RunStatus status=skr_x64_run_system(&fixture.machine,&fixture.config,&config,
                 CODE_VA,n[i],&state,1,mode,&result);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
        if (!i) {
            assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions==1 && state.rip==CODE_VA+3);
        } else
#endif
        {
            assert(status!=SKR_X64_RUN_BUDGET_EXHAUSTED && !result.instructions && state.rip==CODE_VA);
        }
        assert(state.defined_flags==initial.defined_flags && state.rflags==initial.rflags);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
    }
    puts("MFENCE profile gate, precise retirement, flags and registers PASS");
}

static void verify_paged_sfence_profile(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=0x8d7,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[0]=UINT64_MAX,[4]=DATA_VA+PAGE}};
    const uint8_t code[][4]={{0x0f,0xae,0xf8,0},{0x0f,0xae,0xf8,0},
        {0xf0,0x0f,0xae,0xf8},{0x66,0x0f,0xae,0xf8}};
    const size_t n[]={3,2,4,4};
    for (unsigned i=0;i<4;++i) {
        memcpy(fixture.code[0],code[i],n[i]);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        const SkrX64RunStatus status=skr_x64_run_system(&fixture.machine,&fixture.config,&config,
                 CODE_VA,n[i],&state,1,mode,&result);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
        if (!i) {
            assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions==1 && state.rip==CODE_VA+3);
        } else
#endif
        {
            assert(status!=SKR_X64_RUN_BUDGET_EXHAUSTED && !result.instructions && state.rip==CODE_VA);
        }
        assert(state.defined_flags==initial.defined_flags && state.rflags==initial.rflags);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
    }
    puts("SFENCE profile gate, precise retirement, flags and registers PASS");
}

static void verify_paged_shrd_qword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const uint64_t min=UINT64_C(1)<<63;
    const struct {uint64_t dst,src,value,flags; unsigned count;} cases[]={
        {1,1,1,0x8d5,0}, {7,0,7,0x8d5,64},
        {1,1,min,0x885,1}, {min,0,min>>1,0x804,65},
        {1,0,0,0x45,1}, {0,0,0,0x44,63},
        {UINT64_C(0x0123456789abcdef),UINT64_C(0xdeadbeef76543211),UINT64_C(0x7654321101234567),0x01,32},
        {min>>1,1,2,0x01,255}
    };
    for (unsigned cl=0;cl<2;++cl) for (unsigned ext=0;ext<2;++ext) for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        const uint8_t bytes[]={ext?0x4d:0x48,0x0f,cl?0xad:0xac,0xd0,(uint8_t)cases[i].count};
        const unsigned dst=ext?8:0, src=ext?10:2, count=cases[i].count&63u;
        const size_t length=sizeof bytes-cl;
        memcpy(fixture.code[0],bytes,length);
        SkrX64SystemState state={.rip=CODE_VA,.rflags=0xcd7,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[4]=DATA_VA+PAGE}};
        state.registers[1]=UINT64_C(0xfedcba9876543200)|cases[i].count;
        const uint64_t rcx=state.registers[1];
        state.registers[dst]=cases[i].dst;
        state.registers[src]=cases[i].src;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,length,
               &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        const uint64_t mask=!count?0x8d5:count==1?0x8c5:0xc5;
        const uint64_t undefined=!count?0:(1u<<USIR_FLAG_AUXILIARY)|(count==1?0:1u<<USIR_FLAG_OVERFLOW);
        assert(result.instructions==1 && state.rip==CODE_VA+length);
        assert(state.registers[dst]==cases[i].value && state.registers[src]==cases[i].src);
        assert((state.rflags&(mask|0x400))==(cases[i].flags|0x400));
        assert(state.registers[1]==rcx);
        assert(state.defined_flags==(SKR_X64_SYSTEM_DEFINED_FLAGS&~undefined));
    }
    const uint8_t alias[]={0x48,0x0f,0xad,0xd1}; /* SHRD RCX,RDX,CL */
    memcpy(fixture.code[0],alias,sizeof alias);
    SkrX64SystemState state={.rip=CODE_VA,.rflags=0x402,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[1]=1,[2]=1,[4]=DATA_VA+PAGE}};
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof alias,
        &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions==1 && state.rip==CODE_VA+sizeof alias &&
           state.registers[1]==min && state.registers[2]==1 && (state.rflags&0xcc5)==0xc85);
    puts("Qword SHRD: 33 immediate and CL cases including aliased destination PASS");
}

static void verify_paged_div_memory_dword(SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const uint8_t bytes[]={0xf7,0x75,0xdc};
    memcpy(f.code[0],bytes,sizeof bytes);
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=0x403,.defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[0]=UINT64_C(0xabcdef0000000007),[2]=UINT64_C(0xdeadbeef00000001),
                    [4]=DATA_VA+PAGE,[5]=DATA_VA+0x24}};
    const uint64_t leaf=get_entry(&f,3,DATA_VA);
    const uint32_t divisors[]={0,1,3,0};
    for (unsigned i=0;i<4;++i) {
        put_entry(&f,3,DATA_VA,i==3?0:leaf&~PTE_WRITE);
        assert(skr_machine_write_le(&f.machine,DATA_PA0,4,divisors[i])==SKR_MACHINE_OK);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        SkrX64RunStatus rc=skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,sizeof bytes,&state,1,mode,&result);
        if (i==2) {
            assert(rc==SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions==1 && state.rip==CODE_VA+3);
            assert(state.registers[0]==UINT64_C(1431655767) && state.registers[2]==2);
            assert(state.defined_flags==(1u<<USIR_FLAG_DIRECTION));
        } else {
            assert(rc==SKR_X64_RUN_INTERRUPT_FAULT && result.instructions==0 && state.rip==CODE_VA);
            assert(result.interrupt_vector==(i==3?14:0));
            assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
            assert(state.rflags==initial.rflags);
        }
    }
    puts("DIV dword memory: exact quotient, zero and overflow #DE, #PF priority PASS");
}

static void verify_paged_shr_qword_cl(SkrX64RunMode mode) {
    const uint8_t code[]={0x48,0xd3,0x6b,0x38};
    const uint64_t word=UINT64_C(0xa00055010102ff05);
    Fixture f;
    init_fixture(&f);
    memcpy(f.code[0],code,sizeof code);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig cfg={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const uint64_t leaf=get_entry(&f,3,DATA_VA);
    for (unsigned i=0;i<256;++i) {
        assert(skr_machine_write_le(&f.machine,DATA_PA0,8,word)==SKR_MACHINE_OK);
        const unsigned n=i&63u;
        const SkrX64SystemState initial={.rip=CODE_VA,.rflags=0xcd7,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
            .registers={[1]=i,[3]=DATA_VA-0x38,[4]=DATA_VA+PAGE}};
        SkrX64SystemState st=initial;
        SkrX64RunResult r;
        if (i<2) {
            put_entry(&f,3,DATA_VA,leaf&~PTE_WRITE);
            assert(skr_x64_run_system(&f.machine,&f.config,&cfg,CODE_VA,sizeof code,&st,1,mode,&r)
                   ==SKR_X64_RUN_INTERRUPT_FAULT);
            assert(!r.instructions && st.rip==CODE_VA && st.cr2==DATA_VA && st.rflags==initial.rflags);
            assert(st.defined_flags==initial.defined_flags);
            uint64_t untouched;
            assert(skr_machine_read_le(&f.machine,DATA_PA0,8,&untouched)==SKR_MACHINE_OK && untouched==word);
            put_entry(&f,3,DATA_VA,leaf);
            st=initial;
        }
        assert(skr_x64_run_system(&f.machine,&f.config,&cfg,CODE_VA,sizeof code,&st,1,mode,&r)
               ==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1 && st.rip==CODE_VA+sizeof code &&
               r.memory_address==DATA_VA && r.memory_width==8);
        assert(!memcmp(initial.registers,st.registers,sizeof st.registers));
        uint64_t actual;
        const uint64_t expected=word>>n;
        assert(skr_machine_read_le(&f.machine,DATA_PA0,8,&actual)==SKR_MACHINE_OK && actual==expected);
        if (!n) {
            assert(st.rflags==initial.rflags && st.defined_flags==initial.defined_flags);
        } else {
            unsigned parity=1;
            for (unsigned b=0;b<8;++b) parity^=(expected>>b)&1u;
            const uint64_t cf=(word>>(n-1))&1u;
            assert((st.rflags&0x4c5)==(0x400u|(!expected?0x40u:0)|(parity?4u:0)|cf));
            assert(st.defined_flags==(CMP_DF|CMP_CF|CMP_SF|CMP_ZF|CMP_PF|(n==1?CMP_OF:0)));
            if (n==1) assert(st.rflags&0x800);
        }
    }
    puts("SHR qword [base+disp8],CL: 256 counts, exact flags and write faults PASS");
}

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static void verify_paged_fxrstor64(SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    f.config.cr4=skr_x64_mmu_read_cr4(&f.config)|SKR_X64_CR4_OSFXSR;
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig cfg={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const uint8_t restore[]={0x48,0x0f,0xae,0x4b,0x40};
    const uint8_t save[]={0x48,0x0f,0xae,0x43,0x40};
    const size_t at=PAGE-432; /* All defined bytes are mapped, reserved tail crosses a page. */
    const uint64_t source=DATA_VA+at, dest=DATA_VA+0x400;
    uint8_t image[512]={0};
    SkrX87Fx64Image original={.control=0x037f,.status=0x2800,.tag=0xf3fe,.opcode=0x321,
        .ip=UINT64_C(0x1234567890),.operand=UINT64_C(0x5678912340),.mxcsr=0x5f80};
    original.st[0][0]=1; original.st[5][7]=0x80;
    original.st[5][8]=0xff; original.st[5][9]=0x3f;
    for(unsigned i=0;i<16;++i)
    for(unsigned j=0;j<16;++j)original.xmm[i][j]=(uint8_t)(i*17+j);
    skr_fx64_encode(image,&original,0xffbf);
    for(unsigned i=0;i<512;++i) f.data[(at+i)/PAGE][(at+i)%PAGE]=image[i];
    memcpy(f.code[0],restore,sizeof restore);
    const SkrX64SystemState init={.rip=CODE_VA,.rflags=0x403,.defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[3]=source-0x40,[4]=DATA_VA+PAGE}};
    SkrX64RunResult r;
    SkrX64SystemState st=init;
    const uint64_t leaf0=get_entry(&f,3,source),leaf1=get_entry(&f,3,DATA_VA+PAGE);
    put_entry(&f,3,DATA_VA+PAGE,0);
    assert(skr_x64_run_system(&f.machine,&f.config,&cfg,CODE_VA,sizeof restore,&st,1,mode,&r)
           ==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(r.interrupt_vector==14 && !r.instructions && st.cr2==DATA_VA+PAGE &&
           st.rip==CODE_VA && st.fx.mxcsr==0x1f80u);
    put_entry(&f,3,DATA_VA+PAGE,leaf1&~PTE_WRITE);
    put_entry(&f,3,source,leaf0&~PTE_WRITE);
    for(unsigned fault=0;fault<2;++fault) {
        st=init;
        if(!fault) ++st.registers[3];
        else f.data[0][at+27]=0x80;
        assert(skr_x64_run_system(&f.machine,&f.config,&cfg,CODE_VA,sizeof restore,&st,1,mode,&r)
               ==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(r.interrupt_vector==13 && !r.instructions && st.rip==CODE_VA &&
               st.x87.tag==0xffffu && st.fx.mxcsr==0x1f80u);
        f.data[0][at+27]=0;
    }
    st=init;
    assert(skr_x64_run_system(&f.machine,&f.config,&cfg,CODE_VA,sizeof restore,&st,1,mode,&r)
           ==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions==1 && st.rip==CODE_VA+sizeof restore && st.rflags==init.rflags &&
           st.fx.mxcsr==original.mxcsr && !memcmp(st.fx.xmm,original.xmm,sizeof original.xmm));
    assert(st.fx.ip_high==(uint32_t)(original.ip>>32) && st.x87.ip_offset==(uint32_t)original.ip);
    put_entry(&f,3,source,leaf0);
    memset(f.data[0]+0x400,0xa5,512);
    st.rip=CODE_VA;st.registers[3]=dest-0x40;
    memcpy(f.code[0],save,sizeof save);
    assert(skr_x64_run_system(&f.machine,&f.config,&cfg,CODE_VA,sizeof save,&st,1,mode,&r)
           ==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(!memcmp(f.data[0]+0x400,image,SKR_X87_FX64_DEFINED));
    for(unsigned i=SKR_X87_FX64_DEFINED;i<512;++i) assert(f.data[0][0x400+i]==0xa5);
    puts("FXRSTOR64 + FXSAVE64: live x87/XMM state, split read, protection and malformed inputs PASS");
}
#endif

static void verify_paged_verw_memory(SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    const uint64_t operand=DATA_VA+0x100, gdtr=DATA_VA+0x200;
    const uint8_t code[]={0x0f,0x00,0x2d,0xf9,0x20,0,0};
    memcpy(f.code[0],code,sizeof code);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig cfg={.idt={.cs=8,.ss=16,.gdtr_base=gdtr,.gdtr_limit=31,.gdtr_loaded=1},.lapic=&lapic};
    const struct {unsigned selector, access, zf;} cases[]={
        {0,0x92,0},{0x10,0x92,1},{0x10,0x12,1},{0x10,0x90,0},{0x10,0x9a,0},
        {0x10,0x82,0},{0x13,0x92,0},{0x13,0xf2,1},{0x20,0x92,0}
    };
    for(unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        assert(skr_machine_write_le(&f.machine,DATA_PA0+0x100,2,cases[i].selector)==SKR_MACHINE_OK);
        assert(skr_machine_write_le(&f.machine,DATA_PA0+0x215,1,cases[i].access)==SKR_MACHINE_OK);
        const uint64_t leaf=get_entry(&f,3,DATA_VA);
        put_entry(&f,3,DATA_VA,leaf&~PTE_WRITE);
        SkrX64SystemState st={.rip=CODE_VA,.rflags=0xc97,.defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS&~CMP_ZF,
            .registers={[4]=DATA_VA+PAGE}};
        SkrX64RunResult r;
        assert(skr_x64_run_system(&f.machine,&f.config,&cfg,CODE_VA,sizeof code,&st,1,mode,&r)
               ==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1 && r.memory_address==operand && st.rip==CODE_VA+sizeof code);
        assert(st.rflags==(0xc97u|(cases[i].zf?0x40u:0u)) && st.defined_flags==SKR_X64_SYSTEM_DEFINED_FLAGS);
        uint64_t access;
        assert(skr_machine_read_le(&f.machine,DATA_PA0+0x215,1,&access)==SKR_MACHINE_OK && access==cases[i].access);
    }
    puts("VERW [RIP+disp32]: 9 GDT permission cases, flags and read-only descriptor PASS");
}

static void verify_paged_div_memory_qword(SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const uint8_t bytes[]={0x48,0xf7,0x75,0x98};
    memcpy(f.code[0],bytes,sizeof bytes);
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=0x403,.defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[0]=UINT64_C(7),[2]=UINT64_C(1),
                    [4]=DATA_VA+PAGE,[5]=DATA_VA+0x68}};
    const uint64_t leaf=get_entry(&f,3,DATA_VA);
    const uint64_t divisors[]={0,1,3,0};
    for (unsigned i=0;i<4;++i) {
        put_entry(&f,3,DATA_VA,i==3?0:leaf&~PTE_WRITE);
        assert(skr_machine_write_le(&f.machine,DATA_PA0,8,divisors[i])==SKR_MACHINE_OK);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        SkrX64RunStatus rc=skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,sizeof bytes,&state,1,mode,&result);
        if (i==2) {
            assert(rc==SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions==1 && state.rip==CODE_VA+sizeof bytes);
            assert(state.registers[0]==UINT64_C(6148914691236517207) && state.registers[2]==2);
            assert(state.defined_flags==(1u<<USIR_FLAG_DIRECTION));
        } else {
            assert(rc==SKR_X64_RUN_INTERRUPT_FAULT && result.instructions==0 && state.rip==CODE_VA);
            assert(result.interrupt_vector==(i==3?14:0));
            assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
            assert(state.rflags==initial.rflags);
        }
    }
    puts("DIV qword memory: exact quotient, zero and overflow #DE, #PF priority PASS");
}

static void verify_paged_qword_divide(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const uint64_t m=UINT64_MAX, min=UINT64_C(1)<<63;
    const struct {uint64_t hi,lo,d,q,r; int sign,fault;} cases[]={
        {0,7,3,2,1,1,0}, {m,m-6,3,m-1,m,1,0},
        {0,7,m-2,m-1,1,1,0}, {m,m-6,m-2,2,m,1,0},
        {m,min,1,min,0,1,0}, {m,min,m,0,0,1,1},
        {0,min,1,0,0,1,1}, {0,min,m,min,0,1,0},
        {1,3,4,(min>>1),3,1,0}, {m,0,4,UINT64_C(0xc000000000000000),0,1,0},
        {min,0,min,0,0,1,1}, {0,7,0,0,0,1,1},
        {1,0,2,min,0,0,0}, {m-1,m,m,m,m-1,0,0}, {1,0,1,0,0,0,1}
    };
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        const uint8_t bytes[]={0x49,0xf7,cases[i].sign?0xf9:0xf1};
        memcpy(fixture.code[0],bytes,sizeof bytes);
        const SkrX64SystemState initial={.rip=CODE_VA,.rflags=0x403,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={
            [0]=cases[i].lo,[2]=cases[i].hi,[4]=DATA_VA+PAGE,[9]=cases[i].d}};
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        const SkrX64RunStatus status=skr_x64_run_system(&fixture.machine,&fixture.config,&config,
              CODE_VA,sizeof bytes,&state,1,mode,&result);
        if (cases[i].fault) {
            assert(status==SKR_X64_RUN_INTERRUPT_FAULT && result.instructions==0 && state.rip==CODE_VA);
            assert(state.rflags==initial.rflags && state.defined_flags==initial.defined_flags);
            assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        } else {
            assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions==1 && state.rip==CODE_VA+sizeof bytes);
            assert(state.registers[0]==cases[i].q && state.registers[2]==cases[i].r);
            assert(state.defined_flags==(UINT64_C(1)<<USIR_FLAG_DIRECTION) && (state.rflags&0x400));
            state.registers[0]=initial.registers[0];
            state.registers[2]=initial.registers[2];
            assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        }
    }
    puts("Qword IDIV/DIV: 15 signed and unsigned quotient, remainder and fault cases PASS");
}

static void verify_paged_gs_dword_and_immediate(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x65,0x81,0x25,0x10,0,0,0,0xff,0xff,0xff,0x7f};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|0x801,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[6]=UINT64_C(0xdeadbeef00000001),[4]=DATA_VA+PAGE},
        .segment_bases={.gs=DATA_VA-CODE_VA-sizeof bytes-0x10}};
    const uint32_t old[]={UINT32_MAX,0x80000000u,1};
    const uint64_t flags[]={0x04,0x44,0};
    for (size_t i=0;i<sizeof old/sizeof old[0];++i) {
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0,8,UINT64_C(0xaabbccdd00000000)|old[i])==SKR_MACHINE_OK);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==4 && result.memory_address==DATA_VA &&
                 state.rip==CODE_VA+sizeof bytes && !memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|flags[i]));
        uint64_t actual;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&actual)==SKR_MACHINE_OK);
        assert(actual==(UINT64_C(0xaabbccdd00000000)|(old[i]&UINT32_C(0x7fffffff))));
    }
    uint64_t before, after;
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&before)==SKR_MACHINE_OK);
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    SkrX64SystemState state=initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
              &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA && state.rflags==initial.rflags);
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&after)==SKR_MACHINE_OK && after==before);
    puts("GS AND dword immediate: translated address, three masks and flags, write protection PASS");
}

static void verify_paged_gs_dword_or_immediate(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[]={0x65,0x81,0x0d,0x10,0,0,0,0,0,0,0x80};
    memcpy(fixture.code[0],bytes,sizeof bytes);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|0x801,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[6]=UINT64_C(0xdeadbeef00000001),[4]=DATA_VA+PAGE},
        .segment_bases={.gs=DATA_VA-CODE_VA-sizeof bytes-0x10}};
    const uint32_t old[]={0,1,0xff};
    const uint64_t flags[]={0x84,0x80,0x84};
    for (size_t i=0;i<sizeof old/sizeof old[0];++i) {
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0,8,UINT64_C(0xaabbccdd00000000)|old[i])==SKR_MACHINE_OK);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==4 && result.memory_address==DATA_VA &&
                 state.rip==CODE_VA+sizeof bytes && !memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|flags[i]));
        uint64_t actual;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&actual)==SKR_MACHINE_OK);
        assert(actual==(UINT64_C(0xaabbccdd00000000)|(old[i]|UINT32_C(0x80000000))));
    }
    uint64_t before, after;
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&before)==SKR_MACHINE_OK);
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    SkrX64SystemState state=initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof bytes,
              &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA && state.rflags==initial.rflags);
    assert(skr_machine_read_le(&fixture.machine,DATA_PA0,8,&after)==SKR_MACHINE_OK && after==before);
    puts("GS OR dword immediate: translated address, three masks and flags, write protection PASS");
}

static void verify_paged_ds_dword_imm8_arithmetic(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint32_t old,next,flags; unsigned op,imm;} cases[]={
        {UINT32_MAX,0,0x55,0,1},{0,UINT32_MAX,0x84,0,0xff},
        {0,UINT32_MAX,0x95,5,1},{0,1,0x11,5,0xff}
    };
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[7]=DATA_VA,[4]=DATA_VA+PAGE}};
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        const uint8_t code[]={0x3e,0x83,(uint8_t)(0x47|(cases[i].op<<3)),0x1c,(uint8_t)cases[i].imm};
        memcpy(fixture.code[0],code,sizeof code);
        assert(skr_machine_write_le(&fixture.machine,DATA_PA0+0x1c,8,
                                   UINT64_C(0xaabbccdd00000000)|cases[i].old)==SKR_MACHINE_OK);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        const uint64_t leaf=get_entry(&fixture,3,DATA_VA);
        put_entry(&fixture,3,DATA_VA,leaf & ~PTE_WRITE);
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof code,
               &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA+0x1c &&
               state.rflags==initial.rflags);
        put_entry(&fixture,3,DATA_VA,leaf);
        state=initial;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof code,
               &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==4 && result.memory_address==DATA_VA+0x1c);
        assert(state.rflags==(SKR_X64_INTERRUPT_RFLAGS_FIXED|cases[i].flags));
        uint64_t actual;
        assert(skr_machine_read_le(&fixture.machine,DATA_PA0+0x1c,8,&actual)==SKR_MACHINE_OK);
        assert(actual==(UINT64_C(0xaabbccdd00000000)|cases[i].next));
    }
    puts("DS ADD/SUB dword,imm8: four results and flags, four protection faults PASS");
}

static void verify_system_or_ax_immediate(SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint16_t start,mask,value; unsigned flags;} cases[]={
        {0,0x8000,0x8000,0x84}, {1,0x8000,0x8001,0x80}, {0,0,0,0x44}, {0x4000,3,0x4003,4}
    };
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        const uint8_t code[]={0x66,0x0d,(uint8_t)cases[i].mask,(uint8_t)(cases[i].mask>>8)};
        memcpy(f.code[0],code,sizeof code);
        const uint64_t upper=UINT64_C(0xabcdef0187650000);
        SkrX64SystemState state={.rip=CODE_VA,.rflags=0xcd7,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
            .registers={[0]=upper|cases[i].start,[4]=DATA_VA+PAGE}};
        SkrX64RunResult result;
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,sizeof code,
                  &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+sizeof code && !result.memory_width);
        assert(state.registers[0]==(upper|cases[i].value));
        assert((state.rflags&0xcc5)==(0x400|cases[i].flags));
        assert(state.defined_flags==(SKR_X64_SYSTEM_DEFINED_FLAGS&~(1u<<USIR_FLAG_AUXILIARY)));
    }
    puts("OR AX,imm16: upper RAX, width and architectural flags PASS");
}
static void verify_system_sub_ax_immediate(SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint16_t start,mask,value; unsigned flags;} cases[]={
        {0,0x400,0xfc00,0x85}, {0x8000,1,0x7fff,0x814}, {0,0,0,0x44}, {0x400,1,0x3ff,0x14}
    };
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        const uint8_t code[]={0x66,0x2d,(uint8_t)cases[i].mask,(uint8_t)(cases[i].mask>>8)};
        memcpy(f.code[0],code,sizeof code);
        const uint64_t upper=UINT64_C(0xabcdef0187650000);
        SkrX64SystemState state={.rip=CODE_VA,.rflags=0xcd7,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
            .registers={[0]=upper|cases[i].start,[4]=DATA_VA+PAGE}};
        SkrX64RunResult result;
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,sizeof code,
                  &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+sizeof code && !result.memory_width);
        assert(state.registers[0]==(upper|cases[i].value));
        assert((state.rflags&0xcd5)==(0x400|cases[i].flags));
        assert(state.defined_flags==SKR_X64_SYSTEM_DEFINED_FLAGS);
    }
    puts("SUB AX,imm16: upper RAX, width and architectural flags PASS");
}


static void verify_paged_or_byte_memory_source(SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint8_t bytes[4]; size_t n; unsigned reg; uint64_t value;} cases[]={
        {{0x0a,0x45,0xa4},3,0,UINT64_C(0x1122334455667780)},
        {{0x0a,0x65,0xa4},3,0,UINT64_C(0x112233445566f700)},
        {{0x44,0x0a,0x45,0xa4},4,8,UINT64_C(0x2233445566778890)}
    };
    assert(skr_machine_write_le(&f.machine,DATA_PA0,1,0x80)==SKR_MACHINE_OK);
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=0x803,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[0]=UINT64_C(0x1122334455667700),[4]=DATA_VA+PAGE,
                    [5]=DATA_VA+0x5c,[8]=UINT64_C(0x2233445566778810)}};
    const uint64_t leaf=get_entry(&f,3,DATA_VA);
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        memcpy(f.code[0],cases[i].bytes,cases[i].n);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        put_entry(&f,3,DATA_VA,0);
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,cases[i].n,
           &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA && state.rflags==initial.rflags);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        put_entry(&f,3,DATA_VA,leaf&~PTE_WRITE);
        state=initial;
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,cases[i].n,
           &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+cases[i].n &&
               result.memory_width==1 && result.memory_address==DATA_VA);
        assert(state.registers[cases[i].reg]==cases[i].value);
        assert((state.rflags&0x8c5)==(i==2?0x84:0x80));
        state.registers[cases[i].reg]=initial.registers[cases[i].reg];
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        uint64_t value;
        assert(skr_machine_read_le(&f.machine,DATA_PA0,1,&value)==SKR_MACHINE_OK && value==0x80);
    }
    puts("OR byte memory source: AL/AH/R8B, flags, read-only RAM and precise page fault PASS");
}

static void verify_paged_xor_byte_memory_source(SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint8_t bytes[4]; size_t n; unsigned reg; uint64_t value;} cases[]={
        {{0x32,0x14,0x0e},3,2,UINT64_C(0x1122334455667700)},
        {{0x32,0x65,0xa4},3,0,UINT64_C(0x112233445566f700)},
        {{0x44,0x32,0x45,0xa4},4,8,UINT64_C(0x2233445566778890)}
    };
    assert(skr_machine_write_le(&f.machine,DATA_PA0,1,0x80)==SKR_MACHINE_OK);
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=0x803,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[0]=UINT64_C(0x1122334455667700),[4]=DATA_VA+PAGE,[1]=3,[2]=UINT64_C(0x1122334455667780),[6]=DATA_VA-3,
                    [5]=DATA_VA+0x5c,[8]=UINT64_C(0x2233445566778810)}};
    const uint64_t leaf=get_entry(&f,3,DATA_VA);
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        memcpy(f.code[0],cases[i].bytes,cases[i].n);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        put_entry(&f,3,DATA_VA,0);
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,cases[i].n,
           &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA && state.rflags==initial.rflags);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        put_entry(&f,3,DATA_VA,leaf&~PTE_WRITE);
        state=initial;
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,cases[i].n,
           &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+cases[i].n &&
               result.memory_width==1 && result.memory_address==DATA_VA);
        assert(state.registers[cases[i].reg]==cases[i].value);
        assert((state.rflags&0x8c5)==(i==0?0x44:i==2?0x84:0x80));
        state.registers[cases[i].reg]=initial.registers[cases[i].reg];
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        uint64_t value;
        assert(skr_machine_read_le(&f.machine,DATA_PA0,1,&value)==SKR_MACHINE_OK && value==0x80);
    }
    puts("XOR byte memory source: DL/AH/R8B, flags, read-only RAM and precise page fault PASS");
}

static void verify_paged_add_byte_memory_source(SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const struct {uint8_t bytes[7]; size_t n; unsigned reg; uint64_t value;unsigned flags;} cases[]={
        {{0x02,0x45,0xa4},3,0,UINT64_C(0x1122334455667780),0x80},
        {{0x02,0x65,0xa4},3,0,UINT64_C(0x112233445566f700),0x80},
        {{0x44,0x02,0x45,0xa4},4,8,UINT64_C(0x2233445566778890),0x84},
        {{0x02,0x04,0xb5,0xf8,0xff,0xff,0xff},7,0,UINT64_C(0x1122334455667780),0x80}
    };
    assert(skr_machine_write_le(&f.machine,DATA_PA0,1,0x80)==SKR_MACHINE_OK);
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=0x803,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[0]=UINT64_C(0x1122334455667700),[4]=DATA_VA+PAGE,
                    [5]=DATA_VA+0x5c,[6]=(DATA_VA+8)/4,[8]=UINT64_C(0x2233445566778810)}};
    const uint64_t leaf=get_entry(&f,3,DATA_VA);
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        memcpy(f.code[0],cases[i].bytes,cases[i].n);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        put_entry(&f,3,DATA_VA,0);
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,cases[i].n,
           &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip==CODE_VA && state.cr2==DATA_VA && state.rflags==initial.rflags);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        put_entry(&f,3,DATA_VA,leaf&~PTE_WRITE);
        state=initial;
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,cases[i].n,
           &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+cases[i].n &&
               result.memory_width==1 && result.memory_address==DATA_VA);
        assert(state.registers[cases[i].reg]==cases[i].value);
        assert((state.rflags&0x8d5)==cases[i].flags);
        state.registers[cases[i].reg]=initial.registers[cases[i].reg];
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        uint64_t value;
        assert(skr_machine_read_le(&f.machine,DATA_PA0,1,&value)==SKR_MACHINE_OK && value==0x80);
    }
    puts("ADD byte memory source: AL/AH/R8B, flags, read-only RAM and precise page fault PASS");
}

static void verify_gs_qword_add_imm32(SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=0xc03,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[4]=DATA_VA+PAGE,[0]=0x50},
        .segment_bases={.gs=DATA_VA-0x60}};
    const struct {uint64_t old,value,flags; uint32_t imm;} cases[]={
        {0,0xc8,0,0xc8},{UINT64_MAX,0,0x55,1},
        {0,UINT64_MAX,0x84,UINT32_MAX},{INT64_MAX,UINT64_C(0x8000000000000000),0x894,1}
    };
    const uint64_t leaf=get_entry(&f,3,DATA_VA);
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        const uint32_t imm=cases[i].imm;
        const uint8_t code[]={0x65,0x48,0x81,0x40,0x10,(uint8_t)imm,
           (uint8_t)(imm>>8),(uint8_t)(imm>>16),(uint8_t)(imm>>24)};
        memcpy(f.code[0],code,sizeof code);
        uint64_t value;
        assert(skr_machine_write_le(&f.machine,DATA_PA0,8,cases[i].old)==SKR_MACHINE_OK);
        put_entry(&f,3,DATA_VA,leaf&~PTE_WRITE);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,sizeof code,
           &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip==CODE_VA && state.rflags==initial.rflags);
        assert(skr_machine_read_le(&f.machine,DATA_PA0,8,&value)==SKR_MACHINE_OK && value==cases[i].old);
        put_entry(&f,3,DATA_VA,leaf);
        state=initial;
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,sizeof code,
           &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+sizeof code &&
               result.memory_width==8 && result.memory_address==DATA_VA);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        assert((state.rflags&0xcd5)==(0x400|cases[i].flags));
        assert(skr_machine_read_le(&f.machine,DATA_PA0,8,&value)==SKR_MACHINE_OK && value==cases[i].value);
    }
    puts("GS ADD qword [RAX+disp8],imm32: sums, flags, write protection PASS");
}

static void verify_ds_qword_or_immediate(SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=0xc03,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[4]=DATA_VA+PAGE,[12]=DATA_VA}};
    const struct {uint64_t old,value,flags; uint8_t imm;} cases[]={
        {0,1,0,1},{UINT64_C(0x8000000000000002),UINT64_C(0x8000000000000003),0x84,1},
        {0,UINT64_C(0xffffffffffffff80),0x80,0x80}
    };
    const uint64_t leaf=get_entry(&f,3,DATA_VA);
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        const uint8_t code[]={0x3e,0x49,0x83,0x0c,0x24,cases[i].imm};
        memcpy(f.code[0],code,sizeof code);
        uint64_t value;
        assert(skr_machine_write_le(&f.machine,DATA_PA0,8,cases[i].old)==SKR_MACHINE_OK);
        put_entry(&f,3,DATA_VA,leaf&~PTE_WRITE);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,sizeof code,
           &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip==CODE_VA && state.rflags==initial.rflags);
        assert(skr_machine_read_le(&f.machine,DATA_PA0,8,&value)==SKR_MACHINE_OK && value==cases[i].old);
        put_entry(&f,3,DATA_VA,leaf);
        state=initial;
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,sizeof code,
           &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+sizeof code &&
               result.memory_width==8 && result.memory_address==DATA_VA);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        assert((state.rflags&0xcc5)==(0x400|cases[i].flags));
        assert(skr_machine_read_le(&f.machine,DATA_PA0,8,&value)==SKR_MACHINE_OK && value==cases[i].value);
    }
    puts("DS OR [R12],imm8: qword masks and write protection PASS");
}

static void verify_ds_qword_and_immediate(SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=0xc03,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[4]=DATA_VA+PAGE,[12]=DATA_VA}};
    const struct {uint64_t old,value,flags; uint8_t imm;} cases[]={
        {2,0,0x44,1},{UINT64_C(0x8000000000000002),UINT64_C(0x8000000000000000),0x84,0xf8},
        {UINT64_MAX,UINT64_C(0xfffffffffffffff8),0x80,0xf8}
    };
    const uint64_t leaf=get_entry(&f,3,DATA_VA);
    for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
        const uint8_t code[]={0x3e,0x49,0x83,0x24,0x24,cases[i].imm};
        memcpy(f.code[0],code,sizeof code);
        uint64_t value;
        assert(skr_machine_write_le(&f.machine,DATA_PA0,8,cases[i].old)==SKR_MACHINE_OK);
        put_entry(&f,3,DATA_VA,leaf&~PTE_WRITE);
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,sizeof code,
           &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip==CODE_VA && state.rflags==initial.rflags);
        assert(skr_machine_read_le(&f.machine,DATA_PA0,8,&value)==SKR_MACHINE_OK && value==cases[i].old);
        put_entry(&f,3,DATA_VA,leaf);
        state=initial;
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,sizeof code,
           &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+sizeof code &&
               result.memory_width==8 && result.memory_address==DATA_VA);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        assert((state.rflags&0xcc5)==(0x400|cases[i].flags));
        assert(skr_machine_read_le(&f.machine,DATA_PA0,8,&value)==SKR_MACHINE_OK && value==cases[i].value);
    }
    puts("DS AND [R12],imm8: qword masks and write protection PASS");
}

static void verify_paged_ds_or_byte(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|0x801,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[7]=DATA_VA,[4]=DATA_VA+PAGE}};
    const uint8_t code[]={0x3e,0x80,0x4f,0x01,0x40};
    memcpy(fixture.code[0],code,sizeof code);
    for (unsigned i=0;i<2;++i) {
        fixture.data[0][1]=i ? 0x81u : 0x01u;
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof code,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==1 && result.memory_address==DATA_VA+1);
        assert(fixture.data[0][1]==(i ? 0xc1u : 0x41u) &&
               fixture.data[0][0]==0x5a && fixture.data[0][2]==0x5a);
        assert((state.rflags&~UINT64_C(0x10))==(SKR_X64_INTERRUPT_RFLAGS_FIXED|(i ? 0x80u : 4u)));
    }
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    SkrX64SystemState state=initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof code,
                 &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.rflags==initial.rflags &&
           fixture.data[0][1]==0xc1);
    puts("DS OR byte: flags, adjacent bytes and precise protection fault PASS");
}

static void verify_paged_ds_xor_byte(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial={.rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|0x801,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[7]=DATA_VA,[4]=DATA_VA+PAGE}};
    const uint8_t code[]={0x3e,0x80,0x37,0x01};
    memcpy(fixture.code[0],code,sizeof code);
    for (unsigned i=0;i<2;++i) {
        fixture.data[0][0]=i ? 0x81u : 0x01u;
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof code,
                 &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && result.memory_width==1 && result.memory_address==DATA_VA);
        assert(fixture.data[0][0]==(i ? 0x80u : 0x00u) &&
               fixture.data[0][1]==0x5a && fixture.data[0][2]==0x5a);
        assert((state.rflags&~UINT64_C(0x10))==(SKR_X64_INTERRUPT_RFLAGS_FIXED|(i ? 0x80u : 0x44u)));
    }
    put_entry(&fixture,3,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_NX);
    SkrX64SystemState state=initial;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,sizeof code,
                 &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA && state.rflags==initial.rflags &&
           fixture.data[0][0]==0x80);
    puts("DS XOR byte: flags, adjacent bytes and precise protection fault PASS");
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

static void verify_system_and_al_immediate(SkrX64RunMode mode) {
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const uint64_t upper = UINT64_C(0x123456789abcde00);
    const uint8_t immediates[] = {0x3f, 0, 1, 0x55, 0x80, 0xff};
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    unsigned checked = 0;
    for (unsigned j = 0; j < sizeof immediates; ++j) {
        const uint8_t code[] = {0x24, immediates[j]};
        memcpy(fixture.code[0], code, sizeof code);
        for (unsigned i = 0; i < 256u; ++i) {
            const unsigned value = i & immediates[j];
            unsigned parity = 0;
            for (unsigned bit = 0; bit < 8; ++bit) parity ^= (value >> bit) & 1u;
            const uint64_t flags = (parity ? 0u : 4u) | (!value ? 0x40u : 0u) | (value & 0x80u);
            SkrX64SystemState state = {
                .registers = {[0] = upper | i, [4] = DATA_VA + PAGE},
                .rip = CODE_VA, .rflags = fixed | (flags ^ UINT64_C(0x8d5)),
                .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
            };
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[0] = upper | value;
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                      sizeof code, &state, 1, mode, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert((state.rflags & ~UINT64_C(0x10)) == (fixed | flags));
            assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
            ++checked;
        }
    }
    const struct { uint8_t code[3]; unsigned length; } refused[] = {
        {{0xf0, 0x24, 0x3f}, 3}, {{0x65, 0x24, 0x3f}, 3}, {{0x24}, 1}
    };
    for (unsigned i = 0; i < sizeof refused / sizeof refused[0]; ++i) {
        memcpy(fixture.code[0], refused[i].code, refused[i].length);
        SkrX64SystemState state = {
            .registers = {[0] = upper | 0xff, [4] = DATA_VA + PAGE},
            .rip = CODE_VA, .rflags = fixed | 1u,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  refused[i].length, &state, 1, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == CODE_VA && state.rflags == (fixed | 1u));
        assert(state.registers[0] == (upper | 0xff));
    }
    printf("AMD64 AND AL,imm8: %u cases PASS (mode %u)\n", checked, (unsigned)mode);
}

static void verify_system_xor_al_immediate(SkrX64RunMode mode) {
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const uint64_t upper = UINT64_C(0x123456789abcde00);
    const uint8_t immediates[] = {0x3f, 0, 1, 0x55, 0x80, 0xff};
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    unsigned checked = 0;
    for (unsigned j = 0; j < sizeof immediates; ++j) {
        const uint8_t code[] = {0x34, immediates[j]};
        memcpy(fixture.code[0], code, sizeof code);
        for (unsigned i = 0; i < 256u; ++i) {
            const unsigned value = i ^ immediates[j];
            unsigned parity = 0;
            for (unsigned bit = 0; bit < 8; ++bit) parity ^= (value >> bit) & 1u;
            const uint64_t flags = (parity ? 0u : 4u) | (!value ? 0x40u : 0u) | (value & 0x80u);
            SkrX64SystemState state = {
                .registers = {[0] = upper | i, [4] = DATA_VA + PAGE},
                .rip = CODE_VA, .rflags = fixed | (flags ^ UINT64_C(0x8d5)),
                .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
            };
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[0] = upper | value;
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                      sizeof code, &state, 1, mode, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert((state.rflags & ~UINT64_C(0x10)) == (fixed | flags));
            assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
            ++checked;
        }
    }
    const struct { uint8_t code[3]; unsigned length; } refused[] = {
        {{0xf0, 0x34, 0x3f}, 3}, {{0x65, 0x34, 0x3f}, 3}, {{0x34}, 1}
    };
    for (unsigned i = 0; i < sizeof refused / sizeof refused[0]; ++i) {
        memcpy(fixture.code[0], refused[i].code, refused[i].length);
        SkrX64SystemState state = {
            .registers = {[0] = upper | 0xff, [4] = DATA_VA + PAGE},
            .rip = CODE_VA, .rflags = fixed | 1u,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  refused[i].length, &state, 1, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == CODE_VA && state.rflags == (fixed | 1u));
        assert(state.registers[0] == (upper | 0xff));
    }
    printf("AMD64 XOR AL,imm8: %u cases PASS (mode %u)\n", checked, (unsigned)mode);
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

static void verify_system_cs_alignment_nop(SkrX64RunMode mode) {
    /* Register, no displacement, disp8, RIP-relative disp32, SIB,
       SIB no-base and the actual Linux ten-byte alignment sequence. */
    static const struct { uint8_t bytes[9]; unsigned length; } tails[] = {
        {{0x2e,0x0f,0x1f,0xc0},4},
        {{0x2e,0x0f,0x1f,0x00},4},
        {{0x2e,0x0f,0x1f,0x40,0x7f},5},
        {{0x2e,0x0f,0x1f,0x05,0,0,0,0},8},
        {{0x2e,0x0f,0x1f,0x04,0x24},5},
        {{0x2e,0x0f,0x1f,0x04,0x25,0,0,0,0},9},
        {{0x2e,0x0f,0x1f,0x84,0,0,0,0,0},9}
    };
    for (size_t i = 0; i < sizeof tails / sizeof tails[0]; ++i) {
        for (unsigned prefixes = 1; prefixes + tails[i].length <= 15; ++prefixes) {
            uint8_t bytes[15];
            const unsigned length = prefixes + tails[i].length;
            memset(bytes, 0x66, prefixes);
            memcpy(bytes + prefixes, tails[i].bytes, tails[i].length);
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
    }
    static const uint8_t rejected[][16] = {
        {0x66,0x2e,0x0f,0x1f,0xc8},
        {0x66,0x2e,0x8b,0x00,0x90},
        {0x66,0x66,0x90},
        {0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x2e,0x0f,0x1f,0x84,0,0,0,0,0},
        {0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x2e,0x0f,0x1f,0xc0}
    };
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; ++i) {
        Fixture fixture;
        init_fixture(&fixture);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        memcpy(fixture.code[0], rejected[i], sizeof rejected[i]);
        SkrX64SystemState state = {.rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
                                   .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS};
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                  sizeof rejected[i], &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == CODE_VA);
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
        {0x64, 0x0a, 0x07}, /* FS memory source remains outside the profile. */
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
        {{0x64, 0x20, 0x07}, 3}, /* FS memory destination remains unsupported. */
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
        {{0xf0, 0x32, 0x07}, 3}, /* LOCK with a memory source. */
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

static void verify_system_rotate_dword_one(SkrX64RunMode mode) {
    const uint32_t values[] = {0, 1, 2, UINT32_MAX, UINT64_C(0x80000000),
        UINT64_C(0x40000000), UINT64_C(0x80000001),
        UINT64_C(0x89abcdef), UINT64_C(0x76543210)};
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    for (unsigned reg = 0; reg < 16; ++reg)
    for (unsigned right = 0; right < 2; ++right)
    for (unsigned i = 0; i < sizeof values / sizeof values[0]; ++i)
    for (unsigned seed = 0; seed < 4; ++seed)
    {
        /* Avoid changing stack pointer to a noncanonical value in the fixture. */
        if (reg == 4) continue;
        const uint8_t code[] = {0x41, 0xd1,
                                (uint8_t)(0xc0 | (right << 3) | (reg & 7))};
        const unsigned length = reg < 8 ? 2 : 3;
        memcpy(fixture.code[0], code + (reg < 8), length);
        const uint32_t x = values[i];
        const uint32_t v = right ? ((x >> 1) | (x << 31)) : ((x << 1) | (x >> 31));
        const unsigned cf = right ? (unsigned)(x & 1) : (unsigned)(x >> 31);
        const unsigned of = right ? (unsigned)(((v >> 31) ^ (v >> 30)) & 1) :
                                   (unsigned)((v >> 31) ^ cf);
        const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x6d4);
        SkrX64SystemState state = {.rip = CODE_VA,
            .rflags = fixed | (seed & 1) | ((uint64_t)(seed >> 1) << 11),
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)(CMP_CF | CMP_OF)};
        state.registers[4] = DATA_VA + PAGE;
        state.registers[reg] = UINT64_C(0xdeadbeef00000000) | x;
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
        {{0xd1, 0x00}, 2},                   /* Memory ROL by one. */
        {{0x66, 0xd3, 0xc0}, 3},             /* Word ROL by CL. */
        {{0xd3, 0x00}, 2},                   /* Memory ROL by CL. */
        {{0xf0, 0xd3, 0xc0}, 3},             /* LOCK on register ROL by CL. */
        {{0x66, 0xc1, 0xe0, 0x08}, 4},       /* Word SHL. */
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

static void verify_system_register_rol_dword_cl(SkrX64RunMode mode) {
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    const uint64_t cf = UINT64_C(1), of = UINT64_C(0x800);
    const uint64_t other_flags = fixed | UINT64_C(0x4d4);
    const uint64_t other_defined = CMP_DF | CMP_PF | CMP_AF | CMP_ZF | CMP_SF;
    const unsigned counts[] = {0, 1, 2, 5, 31, 32, 33, 63, 64, 255};
    const uint32_t data[] = {0, 1, 0x80000000u, 0x80000001u, 0xffffffffu};
    const unsigned destinations[] = {0, 1, 8};
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    unsigned checked = 0;
    for (unsigned d = 0; d < sizeof destinations / sizeof destinations[0]; ++d) {
        const unsigned dest = destinations[d];
        const uint8_t code[] = {0x41, 0xd3, (uint8_t)(0xc0 | (dest & 7u))};
        const unsigned length = dest >= 8 ? 3 : 2;
        memcpy(fixture.code[0], code + (3 - length), length);
        for (unsigned i = 0; i < sizeof counts / sizeof counts[0]; ++i) {
            const unsigned count = counts[i] & 31u;
            for (unsigned j = 0; j < sizeof data / sizeof data[0]; ++j) {
                for (unsigned seed = 0; seed < 2; ++seed) {
                    const uint32_t prior = dest == 1 ? (data[j] & ~255u) | counts[i] : data[j];
                    const uint32_t expected = count ? (prior << count) | (prior >> (32u-count)) : prior;
                    const uint64_t incoming = seed ? cf | of : 0;
                    SkrX64SystemState state = {
                        .registers = {[4] = DATA_VA + PAGE},
                        .rip = CODE_VA, .rflags = other_flags | incoming,
                        .defined_flags = other_defined | (seed ? CMP_CF | CMP_OF : 0)
                    };
                    state.registers[1] = UINT64_C(0xfedcba9800000000) | counts[i];
                    state.registers[dest] = UINT64_C(0xdeadbeef00000000) | prior;
                    uint64_t registers[16];
                    memcpy(registers, state.registers, sizeof registers);
                    registers[dest] = expected;
                    SkrX64RunResult result;
                    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                              length, &state, 1, mode, &result) ==
                           SKR_X64_RUN_BUDGET_EXHAUSTED);
                    assert(result.instructions == 1 && state.rip == CODE_VA + length);
                    assert(!memcmp(state.registers, registers, sizeof registers));
                    const uint64_t defined = !count ? (seed ? CMP_CF | CMP_OF : 0) :
                                             count == 1 ? CMP_CF | CMP_OF : CMP_CF;
                    const uint64_t flags = !count ? incoming : (expected & 1u) |
                        (count == 1 && ((expected >> 31) ^ (expected & 1u)) ? of : 0);
                    const uint64_t mask = count > 1 ? ~of : UINT64_MAX;
                    assert((state.rflags & mask) == ((other_flags | flags) & mask));
                    assert(state.defined_flags == (other_defined | defined));
                    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
                    ++checked;
                }
            }
        }
    }
    printf("AMD64 register ROL dword by CL: %u cases PASS (mode %u)\n", checked, (unsigned)mode);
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
        {{0x66, 0xc1, 0xeb, 0x04}, 4, 3, upper | 0x36d4, upper | 0x036d, 0x000, with_carry},
        {{0x66, 0xc1, 0xeb, 0x01}, 4, 3, upper | 0x8001, upper | 0x4000, 0x805, single},
        {{0x66, 0xc1, 0xeb, 0x10}, 4, 3, upper | 0x8001, upper, 0x044, result_defined},
        {{0x66, 0xc1, 0xeb, 0x20}, 4, 3, upper | 0x8001, upper | 0x8001, 0x000, 0},
        {{0xd0, 0xe8}, 2, 0, upper | 0x15c3, upper | 0x1561, 0x801, single}, /* Linux SHR AL,1. */
        {{0xd0, 0xec}, 2, 0, upper | 0x8193, upper | 0x4093, 0x801, single}, /* AH. */
        {{0x44, 0xd0, 0xec}, 3, 4, DATA_VA | 0x381, DATA_VA | 0x340, 0x801, single}, /* SPL. */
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
        {{0xc0, 0xe0, 0x06}, 3},       /* SHL. */
        {{0xc0, 0xf8, 0x06}, 3},       /* SAR. */
        {{0xc0, 0xc8, 0x06}, 3},       /* ROR. */
        {{0xd0, 0xe0}, 2},             /* SHL by one. */
        {{0x66, 0xd0, 0xe8}, 3},       /* Operand-size prefix. */
        {{0xf0, 0xd0, 0xe8}, 3},       /* LOCK on register. */
        {{0xd2, 0xe8}, 2},             /* CL count. */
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

    /* The Ubuntu replay also supports the separate checked RAM D0 /5 path. */
    const uint8_t shr_memory[] = {0xd0, 0x2b}; /* SHR byte [RBX], 1 */
    memcpy(fixture.code[0], shr_memory, sizeof shr_memory);
    fixture.data[0][0] = 0x83;
    fixture.data[0][1] = 0x5a;
    SkrX64SystemState state = {
        .registers = {[3] = DATA_VA, [4] = DATA_VA + PAGE},
        .rip = CODE_VA, .rflags = preserved,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                              sizeof shr_memory, &state, 1, mode, &result) ==
           SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + sizeof shr_memory);
    assert(fixture.data[0][0] == 0x41 && fixture.data[0][1] == 0x5a);
    assert((state.rflags & ~UINT64_C(0x10)) == (preserved | UINT64_C(0x805)));
    assert(state.defined_flags == (CMP_DF | single));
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

/* Pinned WSL decompressor 49 0f a3 f1: BT R9,RSI. */
static void verify_system_register_bt_register(SkrX64RunMode mode, unsigned width) {
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    const uint64_t undefined = UINT64_C(0x894);
    const struct {
        uint8_t code[4];
        unsigned length;
        unsigned value_reg;
        unsigned index_reg;
    } forms[] = {
        {{0x49, 0x0f, 0xa3, 0xf1}, 4, 9, 6},
        {{0x4c, 0x0f, 0xa3, 0xd8}, 4, 0, 11},
        {{0x4d, 0x0f, 0xa3, 0xff}, 4, 15, 15},
        {{0x0f, 0xa3, 0xd8}, 3, 0, 3},
        {{0x44, 0x0f, 0xa3, 0xd8}, 4, 0, 11},
        {{0x45, 0x0f, 0xa3, 0xff}, 4, 15, 15}
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine,
                             SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {
        .idt = {.cs = 8, .ss = 16}, .lapic = &lapic
    };
    for (size_t form = width==64 ? 0u : 3u; form < (width==64 ? 3u : 6u); ++form) {
        memcpy(fixture.code[0], forms[form].code, sizeof forms[form].code);
        for (unsigned sample = 0; sample < 2*width; ++sample) {
            const uint64_t index = sample < width ? sample + (width==32 ? 32u : 0) : UINT64_MAX - (sample - width);
            const uint64_t mask = UINT64_C(1) << (index & (width-1u));
            for (unsigned set = 0; set < 2; ++set) {
                for (unsigned qual = 0; qual < 3; ++qual) {
                    const uint64_t kept = qual == 0 ? UINT64_C(0x440) :
                                          qual == 1 ? UINT64_C(0x400) : UINT64_C(0x40);
                    const uint64_t defined = qual == 0 ? CMP_DF | CMP_ZF :
                                            qual == 1 ? CMP_DF : CMP_ZF;
                    SkrX64SystemState state = {
                        .registers = {[4] = DATA_VA + PAGE},
                        .rip = CODE_VA,
                        .rflags = fixed | undefined | kept,
                        .defined_flags = CMP_PF | CMP_AF | CMP_SF | CMP_OF | defined
                    };
                    state.registers[forms[form].value_reg] = set ? mask : ~mask;
                    state.registers[forms[form].index_reg] = index;
                    const uint64_t expected_bit =
                        state.registers[forms[form].value_reg] >>
                        (state.registers[forms[form].index_reg] & (width-1u)) & 1;
                    state.rflags |= !expected_bit;
                    uint64_t expected[16];
                    memcpy(expected, state.registers, sizeof expected);
                    SkrX64RunResult result;
                    assert(skr_x64_run_system(&fixture.machine, &fixture.config,
                                              &config, CODE_VA, forms[form].length, &state, 1,
                                              mode, &result) ==
                           SKR_X64_RUN_BUDGET_EXHAUSTED);
                    assert(result.instructions == 1 && state.rip == CODE_VA + forms[form].length);
                    assert(!memcmp(state.registers, expected, sizeof expected));
                    assert((state.rflags & ~undefined) ==
                           (fixed | kept | expected_bit));
                    assert(state.defined_flags == (CMP_CF | defined));
                    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
                }
            }
        }
    }

    const struct {
        uint8_t code[5];
        size_t length;
    } rejected[] = {
        {{0x66, 0x0f, 0xa3, 0xf1}, 4},       /* word BT */
        {{0xf0, 0x49, 0x0f, 0xa3, 0xf1}, 5} /* LOCK register BT */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.code[0], rejected[sample].code, rejected[sample].length);
        SkrX64SystemState state = {
            .registers = {[4] = DATA_VA + PAGE},
            .rip = CODE_VA,
            .rflags = fixed,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config,
                                  CODE_VA, rejected[sample].length, &state, 1,
                                  mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.guest_pc == CODE_VA);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rip == before.rip && state.rflags == before.rflags &&
               state.defined_flags == before.defined_flags);
    }
    if (width==32) puts("BT dword: 1152 indexed cases, flags and no register writes PASS");
}

static void verify_system_memory_bit_register(SkrX64RunMode mode) {
    const uint64_t undefined = UINT64_C(0x894);
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    const unsigned opcodes[] = {0xa3, 0xab, 0xb3, 0xbb};
    for (unsigned width = 2; width <= 8; width *= 2) {
        const int64_t bits = width * 8;
        const int64_t offsets[] = {-2*bits-1, -bits-1, -bits, -1, 0, 1, bits-1, bits, 2*bits+1};
        for (unsigned op = 0; op < 4; ++op) {
            for (unsigned i = 0; i < sizeof offsets / sizeof offsets[0]; ++i) {
                for (unsigned old = 0; old < 2; ++old) {
                    Fixture fixture;
                    init_fixture(&fixture);
                    SkrX64Lapic lapic = {0};
                    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
                    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
                    unsigned n = 0;
                    uint8_t code[5];
                    if (width == 2) code[n++] = 0x66;
                    code[n++] = width == 8 ? 0x4c : 0x44;
                    code[n++] = 0x0f;
                    code[n++] = (uint8_t)opcodes[op];
                    code[n++] = 0x00; /* [RAX], R8W/R8D/R8 */
                    memcpy(fixture.code[0], code, n);
                    const int64_t offset = offsets[i];
                    const int64_t quotient = offset / bits - (offset % bits < 0);
                    const unsigned bit = (unsigned)(offset - quotient * bits);
                    const uint64_t mask = UINT64_C(1) << bit;
                    const uint64_t target = DATA_VA + PAGE - 1;
                    const uint64_t initial = (UINT64_C(0x5a5aa5a55a5aa5a5) & ~mask) | (old ? mask : 0);
                    uint64_t expected = initial;
                    if (op == 1) expected |= mask;
                    if (op == 2) expected &= ~mask;
                    if (op == 3) expected ^= mask;
                    uint8_t expected_data[2][PAGE];
                    fixture.data[0][PAGE-1] = (uint8_t)initial;
                    for (unsigned j = 1; j < width; ++j) fixture.data[1][j-1] = (uint8_t)(initial >> (8*j));
                    memcpy(expected_data, fixture.data, sizeof expected_data);
                    expected_data[0][PAGE-1] = (uint8_t)expected;
                    for (unsigned j = 1; j < width; ++j) expected_data[1][j-1] = (uint8_t)(expected >> (8*j));
                    const uint64_t low_mask = UINT64_MAX >> (64 - bits);
                    SkrX64SystemState state = {
                        .registers = {[0] = target - (uint64_t)(quotient * width),
                                      [4] = DATA_VA + 2*PAGE,
                                      [8] = ((uint64_t)offset & low_mask) | (UINT64_C(0x123456789abcdef0) & ~low_mask)},
                        .rip = CODE_VA, .rflags = fixed | UINT64_C(0x440) | undefined | !old,
                        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
                    };
                    const SkrX64SystemState before = state;
                    SkrX64RunResult result;
                    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                              n, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
                    assert(result.instructions == 1 && state.rip == CODE_VA + n);
                    assert(result.memory_address == target && result.memory_width == width);
                    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
                    assert((state.rflags & ~undefined) == (fixed | UINT64_C(0x440) | old));
                    assert(state.defined_flags == (CMP_CF | CMP_ZF | CMP_DF));
                    assert(!memcmp(fixture.data, expected_data, sizeof expected_data));
                    const uint64_t ad = PTE_ACCESSED | (op == 0 ? 0 : PTE_DIRTY);
                    assert(leaf_ad(&fixture, DATA_VA) == ad && leaf_ad(&fixture, DATA_VA + PAGE) == ad);
                    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
                }
            }
        }
    }
}

static void verify_system_carry_arithmetic(SkrX64RunMode mode) {
    for (unsigned width=1;width<=8;width*=2)
    for (unsigned sub=0;sub<2;sub++)
    for (unsigned form=0;form<7;form++)
    for (unsigned carry=0;carry<2;carry++)
    for (unsigned sample=0;sample<5;sample++) {
        if (form==0 && width==1) continue; /* 83 is not a byte opcode. */
        Fixture fixture; init_fixture(&fixture);
        SkrX64Lapic lapic={0};
        assert(skr_x64_lapic_map(&lapic,&fixture.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
        const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
        const uint64_t mask=UINT64_MAX>>(64-width*8), sign=UINT64_C(1)<<(width*8-1);
        const uint64_t values[]={0,1,mask,sign,sign-1};
        const uint64_t a=values[sample], b=sample==0?0:sample==1?1:sample==2?mask:1;
        uint8_t code[16]; unsigned n=0;
        if(width==2)code[n++]=0x66;
        if(width==8)code[n++]=0x48;
        const unsigned op=sub?0x18:0x10;
        const unsigned group=sub?3:2;
        const unsigned imm_bytes=width==8?4:width;
        uint64_t right=b;
        if(form==0||form==1||form==2||form==6){
            if(form==2) code[n++]=(uint8_t)(op+(width==1?4:5));
            else {
                code[n++]=(uint8_t)(width==1?0x80:form==0?0x83:0x81);
                code[n++]=(uint8_t)((form==6?0x03:0xc0)|(group<<3));
            }
            const unsigned count=form==0?1:imm_bytes;
            const uint64_t raw=b & (UINT64_MAX>>(64-8*count));
            right=raw;
            if(count<width && (raw&(UINT64_C(1)<<(count*8-1))))
                right|=mask & ~(UINT64_MAX>>(64-8*count));
            for(unsigned j=0;j<count;j++)code[n++]=(uint8_t)(raw>>(8*j));
        } else {
            code[n++]=(uint8_t)(op+(width!=1)+(form==5?2:0));
            code[n++]=(uint8_t)(form==3?0xc8:form==4?0x0b:0x03);
        }
        memcpy(fixture.code[0],code,n);
        const uint64_t addr=DATA_VA+PAGE-1;
        const int memory_dest=form==4||form==6, memory_src=form==5;
        const uint64_t mem_initial=memory_src?right:a;
        fixture.data[0][PAGE-1]=(uint8_t)mem_initial;
        for(unsigned j=1;j<width;j++)fixture.data[1][j-1]=(uint8_t)(mem_initial>>(8*j));
        SkrX64SystemState state={.registers={[0]=a,[1]=right,[3]=addr,[4]=DATA_VA+2*PAGE},
            .rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED|0x400|carry,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS};
        const SkrX64SystemState before=state;
        const uint64_t ordinary=sub?(a-right)&mask:(a+right)&mask;
        const uint64_t expected=sub?(ordinary-carry)&mask:(ordinary+carry)&mask;
        unsigned parity=1;for(unsigned k=0;k<8;k++)parity^=(unsigned)((expected>>k)&1);
        const unsigned cf=sub?(a<right||(carry&&a==right)):(a>mask-right||(carry&&ordinary==mask));
        const unsigned of=!!((sub?(a^right):~(a^right))&(a^expected)&sign);
        const uint64_t flags=SKR_X64_INTERRUPT_RFLAGS_FIXED|0x400|cf|(parity<<2)|
            (!!((a^right^expected)&16)<<4)|((expected==0)<<6)|(!!(expected&sign)<<7)|(of<<11);
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&config,CODE_VA,n,&state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1&&state.rip==CODE_VA+n&&state.rflags==flags);
        assert(state.defined_flags==SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(state.registers[0]==(memory_dest?a:expected));
        for(unsigned k=1;k<16;k++)assert(state.registers[k]==before.registers[k]);
        const uint64_t mem_expected=memory_dest?expected:mem_initial;
        assert(fixture.data[0][PAGE-1]==(uint8_t)mem_expected);
        for(unsigned j=1;j<width;j++)assert(fixture.data[1][j-1]==(uint8_t)(mem_expected>>(8*j)));
        if(mode==SKR_X64_RUN_NATIVE)assert(result.native_blocks==1);
    }
}

static void verify_system_memory_bit_immediate(SkrX64RunMode mode) {
    const uint64_t undefined = UINT64_C(0x894);
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    for (unsigned width = 2; width <= 8; width *= 2) {
        for (unsigned extension = 4; extension <= 7; ++extension) {
            for (unsigned imm = 0; imm < 256; ++imm) {
                for (unsigned old = 0; old < 2; ++old) {
                    Fixture fixture;
                    init_fixture(&fixture);
                    SkrX64Lapic lapic = {0};
                    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
                    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
                    unsigned n = 0;
                    uint8_t code[9];
                    if (width == 2) code[n++] = 0x66;
                    if (width == 8) code[n++] = 0x48;
                    code[n++] = 0x0f;
                    code[n++] = 0xba;
                    code[n++] = (uint8_t)(0x05u | (extension << 3));
                    /* RIP-relative target straddles two guest pages. */
                    const uint64_t target = DATA_VA + PAGE - 1;
                    const uint32_t disp = (uint32_t)(target - (CODE_VA + n + 5));
                    for (unsigned j = 0; j < 4; ++j) code[n++] = (uint8_t)(disp >> (8*j));
                    code[n++] = (uint8_t)imm;
                    memcpy(fixture.code[0], code, n);
                    const unsigned bit = imm & (width*8 - 1);
                    const uint64_t mask = UINT64_C(1) << bit;
                    const uint64_t initial = (UINT64_C(0xa5a55a5aa5a55a5a) & ~mask) | (old ? mask : 0);
                    uint64_t expected = initial;
                    if (extension == 5) expected |= mask;
                    if (extension == 6) expected &= ~mask;
                    if (extension == 7) expected ^= mask;
                    uint8_t expected_data[2][PAGE];
                    fixture.data[0][PAGE-1] = (uint8_t)initial;
                    for (unsigned j = 1; j < width; ++j)
                        fixture.data[1][j-1] = (uint8_t)(initial >> (8*j));
                    memcpy(expected_data, fixture.data, sizeof expected_data);
                    expected_data[0][PAGE-1] = (uint8_t)expected;
                    for (unsigned j = 1; j < width; ++j)
                        expected_data[1][j-1] = (uint8_t)(expected >> (8*j));
                    SkrX64SystemState state = {
                        .registers = {[0] = UINT64_C(0x123456789abcdef0), [4] = DATA_VA + 2*PAGE},
                        .rip = CODE_VA, .rflags = fixed | UINT64_C(0x440) | undefined | !old,
                        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
                    };
                    const SkrX64SystemState before = state;
                    SkrX64RunResult result;
                    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                              n, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
                    assert(result.instructions == 1 && state.rip == CODE_VA + n);
                    assert(result.memory_address == target && result.memory_width == width);
                    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
                    assert((state.rflags & ~undefined) == (fixed | UINT64_C(0x440) | old));
                    assert(state.defined_flags == (CMP_CF | CMP_ZF | CMP_DF));
                    assert(!memcmp(fixture.data, expected_data, sizeof expected_data));
                    const uint64_t ad = PTE_ACCESSED | (extension == 4 ? 0 : PTE_DIRTY);
                    assert(leaf_ad(&fixture, DATA_VA) == ad);
                    assert(leaf_ad(&fixture, DATA_VA + PAGE) == ad);
                    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
                }
            }
        }
    }
}

/* Linux __free_pages_core: BTR qword [RAX], imm8. */
static void verify_system_btr_immediate_failures(SkrX64RunMode mode, unsigned prefix) {
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const uint64_t undefined = UINT64_C(0x894);
    const uint64_t first_entry = DATA_PA0 | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t second_entry = DATA_PA1 | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t next_page = DATA_VA + PAGE;
    const uint8_t immediates[] = {13, 77, 0, 63, 255};
    /* Zero is a non-split control; 1..7 cover every qword page split. */
    for (unsigned split = 0; split < 8; ++split) {
        for (size_t sample = 0; sample < sizeof immediates; ++sample) {
            for (unsigned old_bit = 0; old_bit < 2; ++old_bit) {
                Fixture fixture;
                init_fixture(&fixture);
                const uint64_t target = split ? next_page - split : DATA_VA + 32;
                const uint8_t encoding[] = {prefix >= 2 ? 0x3e : 0xf0, 0x48, 0x0f, 0xba,
                                            prefix == 3 ? 0xa8 : 0xb0, 0xe0, 0, 0, 0,
                                            immediates[sample]};
                const unsigned length = sizeof encoding - !prefix;
                memcpy(fixture.code[0], encoding + !prefix, length);
                put_entry(&fixture, 3, DATA_VA, first_entry);
                put_entry(&fixture, 3, next_page, second_entry);
                const unsigned bit = immediates[sample] & 63u;
                const size_t pos = (size_t)(target - DATA_VA) + bit / 8;
                const uint8_t mask = (uint8_t)(1u << (bit % 8));
                fixture.data[pos / PAGE][pos % PAGE] =
                    (uint8_t)((fixture.data[pos / PAGE][pos % PAGE] & ~mask) |
                              (old_bit ? mask : 0));
                uint8_t before[2][PAGE];
                memcpy(before, fixture.data, sizeof before);
                SkrX64Lapic lapic = {0};
                assert(skr_x64_lapic_map(&lapic, &fixture.machine,
                                         SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
                const SkrX64SystemConfig config = {
                    .idt = {.cs = 8, .ss = 16}, .lapic = &lapic
                };
                const SkrX64SystemState initial = {
                    .registers = {[0] = target - 0xe0, [4] = next_page},
                    .rip = CODE_VA,
                    .rflags = fixed | undefined | UINT64_C(0x40) | !old_bit,
                    .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
                };
                SkrX64RunResult result;
                SkrX64SystemState state;

                /* A RAM-only RMW must reject MMIO before any callback or commit. */
                unsigned calls = 0;
                assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                           SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                           observed_read, observed_write) == SKR_MACHINE_OK);
                const uint64_t mmio_leaf = MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX;
                const uint64_t device_page = split ? next_page : DATA_VA;
                put_entry(&fixture, 3, device_page, mmio_leaf);
                state = initial;
                assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config,
                                          CODE_VA, length, &state, 1, mode,
                                          &result) == SKR_X64_RUN_MEMORY_FAULT);
                assert(result.mmu_status == SKR_X64_MMU_OK);
                assert(result.memory_status == SKR_MACHINE_NOT_RAM);
                assert(result.memory_address == (split ? next_page : target));
                assert(result.memory_width == 8 && !result.instructions);
                assert(!result.mmio_accesses && !calls);
                assert(state.rip == initial.rip && state.rflags == initial.rflags);
                assert(state.defined_flags == initial.defined_flags);
                assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
                assert(!memcmp(fixture.data, before, sizeof before));
                assert(get_entry(&fixture, 3, DATA_VA) ==
                       (split ? first_entry : mmio_leaf));
                assert(get_entry(&fixture, 3, next_page) ==
                       (split ? mmio_leaf : second_entry));
                put_entry(&fixture, 3, device_page, split ? second_entry : first_entry);

                if (split) {
                    const uint64_t denied[] = {0, second_entry & ~PTE_WRITE};
                    for (unsigned fault = 0; fault < 2; ++fault) {
                        put_entry(&fixture, 3, next_page, denied[fault]);
                        state = initial;
                        assert(skr_x64_run_system(&fixture.machine, &fixture.config,
                                                  &config, CODE_VA, length,
                                                  &state, 1, mode, &result) ==
                               SKR_X64_RUN_INTERRUPT_FAULT);
                        assert(!result.instructions && !result.mmio_accesses && !calls);
                        assert(state.rip == initial.rip);
                        assert(result.memory_address == next_page &&
                               result.memory_width == 8);
                        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
                        assert(state.cr2 == next_page);
                        assert(result.mmu.page_fault_error ==
                               (SKR_X64_MMU_PF_WRITE |
                                (fault ? SKR_X64_MMU_PF_PRESENT : 0)));
                        assert(state.rflags == initial.rflags);
                        assert(state.defined_flags == initial.defined_flags);
                        assert(!memcmp(state.registers, initial.registers,
                                       sizeof state.registers));
                        assert(!memcmp(fixture.data, before, sizeof before));
                        assert(get_entry(&fixture, 3, DATA_VA) == first_entry);
                        assert(get_entry(&fixture, 3, next_page) == denied[fault]);
                    }
                }
                put_entry(&fixture, 3, next_page, second_entry);
                state = initial;
                assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                          length, &state, 1, mode, &result) ==
                       SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions == 1 && state.rip == CODE_VA + length);
                assert(result.memory_address == target && result.memory_width == 8);
                assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
                assert((state.rflags & ~undefined) == (fixed | UINT64_C(0x40) | old_bit));
                assert(state.defined_flags == (CMP_CF | CMP_ZF | CMP_DF));
                if (prefix == 3) before[pos / PAGE][pos % PAGE] |= mask;
                else before[pos / PAGE][pos % PAGE] &= (uint8_t)~mask;
                assert(!memcmp(fixture.data, before, sizeof before));
            }
        }
    }
    if (prefix == 1)
        printf("AMD64 LOCK BTR immediate: 80 checked sequences PASS (mode %u)\n", (unsigned)mode);
    if (prefix >= 2)
        printf("DS immediate %s: 80 cases, all split positions and transactional refusals PASS\n",
               prefix == 3 ? "BTS" : "BTR");
}

/* Real Ubuntu decompressor 49 0f a3 f1: BT R9,RSI. */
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

static void verify_system_register_mul_byte(SkrX64RunMode mode) {
    const uint8_t factors[] = {0,1,2,15,16,127,128,254,255};
    Fixture f;
    init_fixture(&f);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig cfg = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    unsigned cases = 0;
    for (unsigned prefix=0; prefix<3; ++prefix)
    for (unsigned rm=0; rm<8; ++rm)
    for (unsigned i=0; i<sizeof factors; ++i)
    for (unsigned j=0; j<sizeof factors; ++j) {
        const uint8_t bytes[] = {prefix==2 ? 0x41 : 0x40, 0xf6, (uint8_t)(0xe0u|rm)};
        const unsigned n = prefix ? 3 : 2;
        memcpy(f.code[0],bytes+3-n,n);
        const unsigned index = prefix==2 ? 8+rm : !prefix && rm>=4 ? rm-4 : rm;
        const unsigned shift = !prefix && rm>=4 ? 8 : 0;
        SkrX64SystemState st = {.rip=CODE_VA,.rflags=0xcd7,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
            .registers={[0]=UINT64_C(0x123456789abcaa00)|factors[i],
                        [2]=UINT64_C(0x9988776655443322), [4]=DATA_VA+PAGE}};
        if (index || shift)
            st.registers[index]=(st.registers[index]&~(UINT64_C(255)<<shift))|
                                ((uint64_t)factors[j]<<shift);
        const unsigned product = factors[i]*((index||shift)?factors[j]:factors[i]);
        uint64_t expect[16]; memcpy(expect,st.registers,sizeof expect);
        expect[0]=(expect[0]&~UINT64_C(0xffff))|product;
        SkrX64RunResult r;
        assert(skr_x64_run_system(&f.machine,&f.config,&cfg,CODE_VA,n,&st,1,mode,&r)
               ==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1 && st.rip==CODE_VA+n);
        assert(!memcmp(st.registers,expect,sizeof expect));
        assert((st.rflags&0xc01)==(0x400u|(product>>8 ? 0x801u : 0)));
        assert(st.defined_flags==(CMP_DF|CMP_CF|CMP_OF));
        ++cases;
    }
    printf("AMD64 register MUL byte: %u cases PASS (mode %u)\n",cases,(unsigned)mode);
}

static void verify_system_register_mul_dword(SkrX64RunMode mode) {
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    const uint64_t carry_overflow = UINT64_C(0x801);
    const uint64_t direction = UINT64_C(1) << 10;
    const uint64_t undefined = UINT64_C(0xd4);
    const struct { uint32_t a, b; uint64_t product; } vectors[] = {
        {0, UINT32_MAX, 0},
        {1, UINT32_MAX, UINT32_MAX},
        {0x80000000u, 2, UINT64_C(0x100000000)},
        {UINT32_MAX, UINT32_MAX, UINT64_C(0xfffffffe00000001)},
        {UINT32_MAX, 0x80000000u, UINT64_C(0x7fffffff80000000)}
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    unsigned completed = 0;
    for (unsigned source = 0; source < 16; ++source) {
        if (source == 4) continue; /* Keep ESP a valid stack pointer in this fixture. */
        const uint8_t code[] = {0x41, 0xf7, (uint8_t)(0xe0 | (source & 7u))};
        const unsigned length = source >= 8 ? 3 : 2;
        memcpy(fixture.code[0], code + (3 - length), length);
        for (unsigned i = 0; i < sizeof vectors / sizeof vectors[0]; ++i) {
            const uint32_t a = vectors[i].a;
            const uint32_t b = source == 0 ? a : vectors[i].b;
            const uint64_t product = source == 0 ? (uint64_t)a * a : vectors[i].product;
            const uint64_t expected_flags = (product >> 32) ? carry_overflow : 0;
            for (unsigned dir = 0; dir < 2; ++dir) {
                SkrX64SystemState state = {
                    .registers = {[4] = DATA_VA + PAGE},
                    .rip = CODE_VA,
                    .rflags = fixed | (dir ? direction : 0) | undefined |
                              (expected_flags ^ carry_overflow),
                    .defined_flags = CMP_CF | CMP_OF | CMP_PF | CMP_AF | CMP_ZF | CMP_SF |
                                     (dir ? CMP_DF : 0)
                };
                state.registers[0] = UINT64_C(0xbeef000000000000) | a;
                state.registers[2] = UINT64_C(0xcafe000011111111);
                if (source != 0) state.registers[source] = UINT64_C(0xabcd000000000000) | b;
                uint64_t expected[16];
                memcpy(expected, state.registers, sizeof expected);
                expected[0] = (uint32_t)product;
                expected[2] = product >> 32;
                SkrX64RunResult result;
                assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                          length, &state, 1, mode, &result) ==
                       SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions == 1 && state.rip == CODE_VA + length);
                assert(!memcmp(state.registers, expected, sizeof expected));
                assert((state.rflags & ~undefined) ==
                       (fixed | expected_flags | (dir ? direction : 0)));
                assert(state.defined_flags == (CMP_CF | CMP_OF | (dir ? CMP_DF : 0)));
                ++completed;
            }
        }
    }
    printf("AMD64 register MUL dword: %u cases PASS (mode %u)\n", completed, (unsigned)mode);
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

static void verify_system_add_ax_immediate(SkrX64RunMode mode) {
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const uint64_t upper = UINT64_C(0xbeefcafe12340000);
    const uint16_t values[] = {0, 1, 7, 8, 0xf, 0x10, 0xff, 0x100, 0x09ff,
                               0x7fff, 0x8000, 0x8900, 0xfffe, 0xffff};
    const uint16_t immediates[] = {0x7700, 0, 1, 0xf, 0x10, 0xff, 0x8000, 0xffff};
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    unsigned checked = 0;
    for (unsigned j = 0; j < sizeof immediates / sizeof immediates[0]; ++j) {
        const uint16_t b = immediates[j];
        const uint8_t code[] = {0x66, 0x05, (uint8_t)b, (uint8_t)(b >> 8)};
        memcpy(fixture.code[0], code, sizeof code);
        for (unsigned i = 0; i < sizeof values / sizeof values[0]; ++i) {
            const uint16_t a = values[i];
            const uint32_t wide = (uint32_t)a + b;
            const uint16_t sum = (uint16_t)wide;
            unsigned parity = 0;
            for (unsigned bit = 0; bit < 8; ++bit) parity ^= (sum >> bit) & 1u;
            const uint64_t flags = (wide > UINT16_MAX ? 1u : 0u) | (parity ? 0u : 4u) |
                ((a ^ b ^ sum) & 0x10u) | (sum == 0 ? 0x40u : 0u) |
                (sum & 0x8000u ? 0x80u : 0u) |
                (((a ^ sum) & (b ^ sum) & 0x8000u) ? 0x800u : 0u);
            SkrX64SystemState state = {
                .registers = {[0] = upper | a, [4] = DATA_VA + PAGE},
                .rip = CODE_VA, .rflags = fixed | (flags ^ UINT64_C(0x8d5)),
                .defined_flags = i & 1u ? CMP_DF : SKR_X64_SYSTEM_DEFINED_FLAGS
            };
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[0] = upper | sum;
            SkrX64RunResult result;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                      sizeof code, &state, 1, mode, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert(state.rflags == (fixed | flags));
            assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
            ++checked;
        }
    }
    const struct { uint8_t code[5]; unsigned length; } refused[] = {
        {{0xf0, 0x66, 0x05, 0x00, 0x77}, 5}, /* LOCK register. */
        {{0x65, 0x66, 0x05, 0x00, 0x77}, 5}, /* No segmented extension. */
        {{0x66, 0x35, 0x00, 0x77}, 4},       /* Word accumulator XOR remains unsupported. */
        {{0x66, 0x05, 0x00}, 3},             /* Missing high immediate byte. */
    };
    for (unsigned i = 0; i < sizeof refused / sizeof refused[0]; ++i) {
        memcpy(fixture.code[0], refused[i].code, refused[i].length);
        SkrX64SystemState state = {
            .registers = {[0] = upper | 0x9ff, [4] = DATA_VA + PAGE},
            .rip = CODE_VA, .rflags = fixed | 1u,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  refused[i].length, &state, 1, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == before.rip && state.rflags == before.rflags);
        assert(state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    }
    printf("AMD64 ADD AX,imm16: %u cases PASS (mode %u)\n", checked, (unsigned)mode);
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

static void verify_memory_xchg(SkrX64RunMode mode, unsigned width) {
    const uint64_t initial_memory = width == 8 ? UINT64_C(0x8877665544332211) : UINT64_C(0x88776655);
    unsigned checked = 0;
    for (unsigned split = 0; split <= 1; ++split)
    for (unsigned alias = 0; alias <= 1; ++alias) {
        Fixture fixture;
        init_fixture(&fixture);
        memset(fixture.data, 0x5a, sizeof fixture.data);
        const unsigned at = split ? PAGE - width / 2 : 0x20;
        const uint64_t target = DATA_VA + at, last = target + width - 1;
        const unsigned reg = alias ? 8 : 3;
        const uint8_t code[] = {(uint8_t)((alias ? 0x45 : 0x41) | (width == 8 ? 8 : 0)), 0x87, alias ? 0x00 : 0x18};
        memcpy(fixture.code[0], code, sizeof code);
        const uint64_t stored = alias ? target : UINT64_C(0xfedcba9876543210);
        for (unsigned j = 0; j < width; ++j) {
            const unsigned pos = at + j;
            fixture.data[pos / PAGE][pos % PAGE] = (uint8_t)(initial_memory >> (8u*j));
        }
        uint8_t before[2][PAGE], expected[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        memcpy(expected, before, sizeof expected);
        for (unsigned j = 0; j < width; ++j) {
            const unsigned pos = at + j;
            expected[pos / PAGE][pos % PAGE] = (uint8_t)(stored >> (8u*j));
        }
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        const SkrX64SystemState initial = {
            .registers = {[3] = stored, [4] = DATA_VA + PAGE, [8] = target},
            .rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0xcd5),
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        const uint64_t leaf = get_entry(&fixture, 3, last);
        put_entry(&fixture, 3, last, leaf & ~PTE_WRITE);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(!memcmp(fixture.data, before, sizeof before) && !leaf_ad(&fixture, target));
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        put_entry(&fixture, 3, last, leaf);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(result.memory_width == width && result.memory_address == target);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(state.registers[reg] == initial_memory);
        state.registers[reg] = initial.registers[reg];
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        unsigned calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                    SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                    observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, last, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && !calls && !result.mmio_accesses);
        assert(!result.instructions && state.rip == CODE_VA && state.rflags == initial.rflags);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        ++checked;
    }
    printf("AMD64 XCHG %u-bit checked RAM: %u sequences PASS (mode %u)\n", width*8, checked, (unsigned)mode);
}

static void verify_bsr_qword_memory(SkrX64RunMode mode, unsigned shape) {
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const uint64_t sentinel = UINT64_C(0x12345678abcd0000);
    unsigned checked = 0;
    for (unsigned split = 0; split <= 1; ++split) {
        Fixture fixture;
        init_fixture(&fixture);
        const unsigned start = split ? PAGE - 4 : 0x20;
        const uint64_t address = DATA_VA + start, last = address + 7;
        uint8_t rip_code[] = {0x4c, 0x0f, 0xbd, 0x35, 0, 0, 0, 0}; /* BSR R14,[RIP+d32] */
        const uint8_t sib_code[] = {0x48, 0x0f, 0xbd, 0x04, 0xd6}; /* BSR RAX,[RSI+RDX*8] */
        const uint8_t disp_code[] = {0x49, 0x0f, 0xbd, 0x47, 0x40}; /* BSR RAX,[R15+64] */
        const uint8_t *code = shape == 2 ? disp_code : shape == 1 ? sib_code : rip_code;
        const size_t length = shape == 2 ? sizeof disp_code : shape == 1 ? sizeof sib_code : sizeof rip_code;
        const unsigned dst = shape ? 0 : 14;
        const uint32_t disp = (uint32_t)(address - CODE_VA - length);
        for (unsigned i = 0; i < 4; ++i) rip_code[4+i] = (uint8_t)(disp >> (8u*i));
        memcpy(fixture.code[0], code, length);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        const SkrX64SystemState initial = {
            .registers = {[0] = sentinel, [2] = 3, [4] = DATA_VA + PAGE,
                          [6] = address - 24, [14] = sentinel, [15] = address - 64},
            .rip = CODE_VA, .rflags = fixed | UINT64_C(0x895),
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        const uint64_t leaf = get_entry(&fixture, 3, last);
        put_entry(&fixture, 3, last, 0);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  length, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA && state.registers[dst] == sentinel);
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!leaf_ad(&fixture, address));
        put_entry(&fixture, 3, last, leaf & ~PTE_WRITE);
        for (unsigned k = 0; k < 129; ++k) {
            const unsigned index = k ? (k - 1) % 64 : 0;
            const uint64_t bit = k ? UINT64_C(1) << index : 0;
            const uint64_t word = k > 64 ? bit | (bit - 1) : bit;
            for (unsigned b = 0; b < 8; ++b) {
                const unsigned pos = start + b;
                fixture.data[pos / PAGE][pos % PAGE] = (uint8_t)(word >> (8u*b));
            }
            uint8_t memory[2][PAGE];
            memcpy(memory, fixture.data, sizeof memory);
            state = initial;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                      length, &state, 1, mode, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == CODE_VA + length);
            assert(result.memory_width == 8 && result.memory_address == address);
            assert(state.registers[dst] == (k ? index : sentinel));
            assert((state.rflags & UINT64_C(0x440)) == (UINT64_C(0x400) | (!k ? 0x40u : 0)));
            assert(state.defined_flags == (CMP_DF | CMP_ZF));
            assert(!memcmp(fixture.data, memory, sizeof memory));
            assert(leaf_ad(&fixture, address) == PTE_ACCESSED && leaf_ad(&fixture, last) == PTE_ACCESSED);
            ++checked;
        }
        unsigned calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                   &calls, observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, last, MMIO_PA | PTE_PRESENT | PTE_NX);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  length, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && !calls && !result.mmio_accesses);
        assert(!result.instructions && state.rip == CODE_VA && state.registers[dst] == sentinel);
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
    }
    printf("AMD64 qword %s BSR: %u cases PASS (mode %u)\n",
           shape == 2 ? "base+disp8" : shape == 1 ? "indexed" : "RIP-relative", checked, (unsigned)mode);
}

static void verify_segmented_dword_add_imm32(SkrX64RunMode mode) {
    const uint8_t code[] = {0x65, 0x81, 0x05, 0x73, 0x18, 0xf2, 0x7e, 0, 0, 1, 0};
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const struct { uint32_t in, out; unsigned flags; } cases[] = {
        {0, 0x00010000u, 4},
        {0x7fff0000u, 0x80000000u, 0x884},
        {0xffff0000u, 0, 0x45},
        {0xffffffffu, 0x0000ffffu, 5}
    };
    unsigned checked = 0;
    for (unsigned split = 0; split <= 1; ++split)
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], code, sizeof code);
        memset(fixture.data, 0x5a, sizeof fixture.data);
        const unsigned start = split ? PAGE - 2 : PAGE + 0x20;
        const uint64_t target = DATA_VA + start, last = target + 3;
        uint8_t expected[2][PAGE];
        memcpy(expected, fixture.data, sizeof expected);
        for (unsigned j = 0; j < 4; ++j) {
            const unsigned pos = start + j;
            fixture.data[pos / PAGE][pos % PAGE] = (uint8_t)(cases[i].in >> (8u*j));
            expected[pos / PAGE][pos % PAGE] = (uint8_t)(cases[i].out >> (8u*j));
        }
        uint8_t before[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        const SkrX64SystemState initial = {
            .registers = {[4] = DATA_VA + PAGE}, .rip = CODE_VA,
            .rflags = fixed | (cases[i].flags ^ 0x8d5u),
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
            .segment_bases = {.gs = target - CODE_VA - sizeof code - UINT64_C(0x7ef21873)}
        };
        const uint64_t writeable = get_entry(&fixture, 3, last);
        put_entry(&fixture, 3, last, writeable & ~PTE_WRITE);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(!memcmp(fixture.data, before, sizeof before) && !leaf_ad(&fixture, target));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        put_entry(&fixture, 3, last, writeable);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(result.memory_width == 4 && result.memory_address == target);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == (fixed | cases[i].flags));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        unsigned calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                   &calls, observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, last, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && !calls && !result.mmio_accesses);
        assert(!result.instructions && state.rip == CODE_VA && state.rflags == initial.rflags);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        ++checked;
    }
    printf("AMD64 GS RIP-relative ADD dword imm32: %u checked sequences PASS (mode %u)\n",
           checked, (unsigned)mode);
}

static void verify_x87_legacy_context(SkrX64RunMode mode) {
    const uint8_t save[] = {0xdd, 0x37};    /* FNSAVE [RDI], 108-byte form. */
    const uint8_t restore[] = {0xdd, 0x27}; /* FRSTOR [RDI]. */
    for (unsigned split = 0; split < 2; ++split) {
        Fixture fixture;
        init_fixture(&fixture);
        const unsigned start = split ? PAGE - 40 : 128;
        const uint64_t address = DATA_VA + start, last = address + 107;
        const uint64_t read_write = get_entry(&fixture, 3, last);
        memset(fixture.data, 0x5d, sizeof fixture.data);
        uint8_t before[2][PAGE], expected[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        memcpy(expected, before, sizeof expected);
        SkrX87LegacyState decoded = {.control = 0x027f, .status = 0x3000, .tag = 0x5555,
            .ip_offset = 0x12345678, .ip_selector_opcode = 0x01230008, .operand_offset = 0x23456789,
            .operand_selector = 0x10};
        for (unsigned r = 0; r < 8; ++r)
            for (unsigned j = 0; j < 10; ++j)
                decoded.physical_registers[r][j] = (uint8_t)(r*16u+j);
        uint8_t image[SKR_X87_LEGACY_STATE_BYTES];
        assert(skr_x87_legacy_encode(image, sizeof image, &decoded));
        for (unsigned j = 0; j < sizeof image; ++j) {
            const unsigned pos = start + j;
            expected[pos / PAGE][pos % PAGE] = image[j];
        }
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        SkrX64SystemState initial = {
            .registers = {[4] = DATA_VA + PAGE, [7] = address},
            .rip = CODE_VA,
            .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x441),
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
            .x87 = {.initialized = 1, .control = decoded.control, .status = decoded.status,
                    .tag = decoded.tag, .ip_offset = decoded.ip_offset,
                    .ip_selector_opcode = decoded.ip_selector_opcode,
                    .operand_offset = decoded.operand_offset, .operand_selector = decoded.operand_selector}
        };
        memcpy(initial.x87.physical_registers, decoded.physical_registers,
               sizeof decoded.physical_registers);
        memcpy(fixture.code[0], save, sizeof save);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        put_entry(&fixture, 3, last, read_write & ~PTE_WRITE);
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                    sizeof save, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA && state.x87.control == decoded.control);
        assert(!memcmp(fixture.data, before, sizeof before) && !leaf_ad(&fixture, address));
        put_entry(&fixture, 3, last, read_write);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                    sizeof save, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && result.memory_width == sizeof image);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(state.x87.control == 0x037f && !state.x87.status && state.x87.tag == 0xffff);
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        memcpy(fixture.code[0], restore, sizeof restore);
        state.rip = CODE_VA;
        put_entry(&fixture, 3, last, 0);
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                    sizeof restore, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA && state.x87.control == 0x037f);
        put_entry(&fixture, 3, last, read_write & ~PTE_WRITE);
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                    sizeof restore, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && result.memory_width == sizeof image);
        assert(state.x87.control == decoded.control && state.x87.status == decoded.status);
        assert(state.x87.tag == decoded.tag && state.x87.ip_offset == decoded.ip_offset);
        assert(state.x87.ip_selector_opcode == decoded.ip_selector_opcode);
        assert(state.x87.operand_offset == decoded.operand_offset && state.x87.operand_selector == decoded.operand_selector);
        assert(!memcmp(state.x87.physical_registers, decoded.physical_registers, sizeof decoded.physical_registers));
        assert(state.rflags == initial.rflags && !memcmp(fixture.data, expected, sizeof expected));
        unsigned calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
            SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls, observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, last, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
        for (unsigned write = 0; write < 2; ++write) {
            memcpy(fixture.code[0], write ? save : restore, sizeof save);
            state.rip = CODE_VA;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                        sizeof save, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
            assert(!result.instructions && !result.mmio_accesses && !calls && state.x87.control == decoded.control);
            assert(!memcmp(fixture.data, expected, sizeof expected));
        }
    }
    printf("AMD64 x87 108-byte FNSAVE/FRSTOR: aligned and split guest RAM PASS (mode %u)\n", (unsigned)mode);
}

static void verify_gs_dword_compare_exchange(SkrX64RunMode mode) {
    const uint8_t code[] = {0x65, 0x0f, 0xb1, 0x0d, 0x75, 0x45, 0xe6, 0x7e};
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const struct { uint32_t a, memory; unsigned flags; } cases[] = {
        {0x80000012u, 0x80000012u, 0x044},
        {0, 1, 0x095},
        {0x80000000u, 1, 0x814},
        {1, 0, 0}
    };
    unsigned checked = 0;
    for (unsigned split = 0; split <= 1; ++split)
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], code, sizeof code);
        memset(fixture.data, 0x5c, sizeof fixture.data);
        const unsigned begin = split ? PAGE - 2 : PAGE + 0x20;
        const uint64_t target = DATA_VA + begin, last = target + 3;
        const unsigned match = cases[i].a == cases[i].memory;
        const uint32_t replacement = UINT32_C(0x3a7e5081);
        for (unsigned j = 0; j < 4; ++j) {
            const unsigned pos = begin + j;
            fixture.data[pos / PAGE][pos % PAGE] = (uint8_t)(cases[i].memory >> (j*8u));
        }
        uint8_t before[2][PAGE], expected[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        memcpy(expected, before, sizeof expected);
        if (match) for (unsigned j = 0; j < 4; ++j) {
            const unsigned pos = begin + j;
            expected[pos / PAGE][pos % PAGE] = (uint8_t)(replacement >> (j*8u));
        }
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        const SkrX64SystemState initial = {
            .registers = {[0] = UINT64_C(0xdeadbeef00000000) | cases[i].a,
                          [1] = UINT64_C(0x1234567800000000) | replacement,
                          [4] = DATA_VA + PAGE},
            .rip = CODE_VA, .rflags = fixed | (cases[i].flags ^ 0x8d5u),
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
            .segment_bases = {.gs = target - CODE_VA - sizeof code - UINT64_C(0x7ee64575)}
        };
        const uint64_t leaf = get_entry(&fixture, 3, last);
        put_entry(&fixture, 3, last, leaf & ~PTE_WRITE);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(!memcmp(fixture.data, before, sizeof before) && !leaf_ad(&fixture, target));
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        put_entry(&fixture, 3, last, leaf);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(result.memory_width == 4 && result.memory_address == target);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(state.registers[0] == (match ? initial.registers[0] : cases[i].memory));
        assert(!memcmp(state.registers + 1, initial.registers + 1, 15u * sizeof(uint64_t)));
        assert(state.rflags == (fixed | cases[i].flags));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        unsigned calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                   &calls, observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, last, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && !calls && !result.mmio_accesses);
        assert(!result.instructions && state.rip == CODE_VA && state.rflags == initial.rflags);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        ++checked;
    }
    printf("AMD64 GS RIP-relative CMPXCHG dword: %u checked sequences PASS (mode %u)\n",
           checked, (unsigned)mode);
}

static void verify_segmented_word_or(SkrX64RunMode mode) {
    const uint8_t code[] = {0x65, 0x66, 0x09, 0x05, 0x4b, 0x17, 0xf2, 0x7e};
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const uint16_t values[] = {0, 1, 0x80, 0x100, 0x8000, 0x7f00, 0xffff};
    unsigned checked = 0;
    for (unsigned split = 0; split <= 1; ++split)
    for (unsigned i = 0; i < sizeof values / sizeof values[0]; ++i) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], code, sizeof code);
        memset(fixture.data, 0x6b, sizeof fixture.data);
        const unsigned start = split ? PAGE - 1 : PAGE + 0x20;
        const uint64_t target = DATA_VA + start, last = target + 1;
        const uint16_t lhs = values[i], rhs = values[(i * 3u) % 7u], out = lhs | rhs;
        fixture.data[start / PAGE][start % PAGE] = (uint8_t)lhs;
        fixture.data[(start+1) / PAGE][(start+1) % PAGE] = (uint8_t)(lhs >> 8);
        uint8_t before[2][PAGE], expected[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        memcpy(expected, before, sizeof expected);
        expected[start / PAGE][start % PAGE] = (uint8_t)out;
        expected[(start+1) / PAGE][(start+1) % PAGE] = (uint8_t)(out >> 8);
        unsigned parity = 0;
        for (unsigned bit = 0; bit < 8; ++bit) parity ^= (out >> bit) & 1u;
        const uint64_t flags = (parity ? 0u : 4u) | (!out ? 0x40u : 0u) | (out & 0x8000u ? 0x80u : 0u);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        const SkrX64SystemState initial = {
            .registers = {[0] = UINT64_C(0x8675421000000000) | rhs, [4] = DATA_VA + PAGE},
            .rip = CODE_VA, .rflags = fixed | (flags ^ 0x8c5u),
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
            .segment_bases = {.gs = target - CODE_VA - sizeof code - UINT64_C(0x7ef2174b)}
        };
        const uint64_t leaf = get_entry(&fixture, 3, last);
        put_entry(&fixture, 3, last, leaf & ~PTE_WRITE);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(!memcmp(fixture.data, before, sizeof before) && !leaf_ad(&fixture, target));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        put_entry(&fixture, 3, last, leaf);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(result.memory_width == 2 && result.memory_address == target);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert((state.rflags & ~UINT64_C(0x10)) == (fixed | flags));
        assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        unsigned calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                   SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                   observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, last, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && !calls && !result.mmio_accesses);
        assert(!result.instructions && state.rip == CODE_VA && state.rflags == initial.rflags);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        ++checked;
    }
    printf("AMD64 GS RIP-relative OR word: %u checked sequences PASS (mode %u)\n", checked, (unsigned)mode);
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
    assert(result.memory_address == DATA_VA + PAGE + 0x20 && result.memory_width == 4);
    const uint64_t entry = DATA_PA1 | PTE_PRESENT | PTE_WRITE | PTE_NX;
    unsigned device_calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &device_calls,
               observed_read, observed_write) == SKR_MACHINE_OK);
    put_entry(&fixture, 3, DATA_VA + PAGE, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    state = initial;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &system, CODE_VA, sizeof code,
                              &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && !device_calls &&
           !result.mmio_accesses && !result.instructions);
    assert(state.rip == initial.rip && state.rflags == initial.rflags);
    assert(!memcmp(fixture.data, expected, sizeof expected));
    put_entry(&fixture, 3, DATA_VA + PAGE, entry);

    const uint8_t refused[][3] = {{0x65, 0x09, 0x38}, {0x65, 0x09, 0xf8}};
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; ++i) {
        memcpy(fixture.code[0], refused[i], sizeof refused[i]);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &system, CODE_VA,
                   sizeof refused[i], &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == initial.rip && !device_calls);
        assert(!memcmp(fixture.data, expected, sizeof expected));
    }
}

static void verify_segmented_qword_add(SkrX64RunMode mode,unsigned base_form) {
    /* GS:RIP+0x2018 is shifted onto the second data page. REX.R selects R15. */
    const uint8_t relative[] = {0x65, 0x4c, 0x01, 0x3d, 0x18, 0x20, 0, 0};
    const uint8_t disp8[] = {0x65,0x4c,0x01,0x72,0x10};
    const uint8_t disp32[] = {0x65,0x4c,0x01,0xb2,0x10,0,0,0};
    const uint8_t sib[] = {0x65,0x4f,0x01,0x34,0x2c};
    const uint8_t scaled[] = {0x65,0x49,0x01,0x9c,0xc5,0xc0,0x01,0,0};
    const uint8_t signed_disp[] = {0x65,0x4b,0x01,0x44,0x2e,0xe8};
    const uint8_t *code = base_form == 5 ? signed_disp : base_form == 4 ? scaled : base_form == 3 ? sib : base_form == 1 ? disp8 : base_form == 2 ? disp32 : relative;
    const size_t length = base_form == 5 ? sizeof signed_disp : base_form == 4 ? sizeof scaled : base_form == 3 ? sizeof sib : base_form == 1 ? sizeof disp8 :
                          base_form == 2 ? sizeof disp32 : sizeof relative;
    const uint64_t target = DATA_VA + PAGE + 0x20;
    const struct { uint64_t old, add, sum, flags; } cases[] = {
        /* Use architectural RFLAGS here, not the USIR mask. */
        {UINT64_MAX, 1, 0, UINT64_C(0x055)},
        {UINT64_C(0x7fffffffffffffff), 1, UINT64_C(0x8000000000000000),
         UINT64_C(0x894)},
        {UINT64_C(0x100000000), 2, UINT64_C(0x100000002), 0}
    };
    for (size_t i=0;i<sizeof cases/sizeof cases[0];++i) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0],code,length);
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
            .registers={[0]=base_form==5?cases[i].add:base_form==4?4:0,[3]=base_form==4?cases[i].add:0,
                        [2]=DATA_VA+0x10,[12]=DATA_VA+0x10,[13]=base_form==5?0x30:base_form==4?DATA_VA-0x1c0:0x10,
                        [14]=base_form==5?DATA_VA+8:base_form?cases[i].add:0,[15]=base_form ? 0 : cases[i].add}, .rip=CODE_VA,
            .rflags=fixed | UINT64_C(0x8d5),
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS, .segment_bases={.gs=PAGE}
        };
        SkrX64SystemState state=initial;
        SkrX64RunResult result;
        const uint64_t leaf=get_entry(&fixture,3,target);
        put_entry(&fixture,3,target,leaf & ~PTE_WRITE);
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&system,CODE_VA,length,
              &state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip==CODE_VA && state.cr2==target);
        assert(result.mmu.page_fault_error==(SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(state.rflags==initial.rflags && state.defined_flags==initial.defined_flags);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(!memcmp(fixture.data,before,sizeof before));
        assert(get_entry(&fixture,3,target)==(leaf & ~PTE_WRITE));
        put_entry(&fixture,3,target,leaf);
        assert(skr_x64_run_system(&fixture.machine,&fixture.config,&system,CODE_VA,length,
              &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+length);
        assert(result.memory_address==target && result.memory_width==8);
        assert(state.rflags==(fixed | cases[i].flags));
        assert(state.defined_flags==SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
        assert(!memcmp(fixture.data,expected,sizeof expected));
        assert(!leaf_ad(&fixture,DATA_VA));
        assert(leaf_ad(&fixture,target)==(PTE_ACCESSED | PTE_DIRTY));
        if (mode==SKR_X64_RUN_NATIVE) assert(result.native_blocks==1);
        unsigned device_calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                   SKR_MACHINE_READ | SKR_MACHINE_WRITE, &device_calls,
                   observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, target, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &system, CODE_VA,
                   length, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM &&
               !device_calls && !result.mmio_accesses && !result.instructions);
        assert(state.rip == initial.rip && state.rflags == initial.rflags);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        put_entry(&fixture, 3, target, leaf);
        const struct { uint8_t code[9]; unsigned length; } refused[] = {
            {{0x65,0x4c,0x01,0x38},4},
            {{0x65,0x4c,0x01,0x3c,0x24},5},
            {{0x65,0x48,0x01,0x04,0xe5,0x40,0x05,0x03,0},9},
            {{0x65,0x48,0x01,0x04,0x15,0x40,0x05,0x03,0},9},
            {{0x65,0x48,0x01,0x04,0x55,0x40,0x05,0x03,0},9},
            {{0x65,0x48,0x01,0x04,0x95,0x40,0x05,0x03,0},9},
            {{0x65,0x48,0x01,0x04,0xd0},5},
            {{0x64,0x4c,0x01,0x3d,0x18,0x20,0,0},8},
            {{0x65,0x66,0x01,0x3d,0x18,0x20,0,0},8},
            {{0x65,0x4c,0x01,0xf8},4},
            {{0xf0,0x65,0x4c,0x01,0x3d,0x18,0x20,0,0},9}
        };
        for (size_t j = 0; j < sizeof refused / sizeof refused[0]; ++j) {
            memcpy(fixture.code[0], refused[j].code, refused[j].length);
            state = initial;
            assert(skr_x64_run_system(&fixture.machine, &fixture.config, &system, CODE_VA,
                refused[j].length, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
            assert(!result.instructions && state.rip == initial.rip && !device_calls);
            assert(!memcmp(fixture.data, expected, sizeof expected));
        }
    }
    if (base_form==5) puts("GS ADD qword base+index+negative disp8: checked RAM PASS");
    else if (base_form==4) puts("GS ADD qword scaled index+base+disp32: checked RAM PASS");
    else if (base_form==3) puts("GS ADD qword base+index: flags, precise retry and MMIO refusal PASS");
    else if (base_form) printf("GS ADD qword base+disp%u: flags, precise retry and MMIO refusal PASS\n",base_form==1?8:32);
}

static void verify_qword_memory_and_imm32(SkrX64RunMode mode) {
    const uint8_t code[] = {0x49, 0x81, 0x64, 0x24, 0x40, 0, 0xf9, 0xff, 0xff};
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const uint64_t sources[] = {0, 0x0080, 0x0001, UINT64_C(0x8000000000000000), UINT64_MAX, 0x03ff};
    unsigned checked = 0;
    for (unsigned split = 0; split <= 1; ++split)
    for (unsigned i = 0; i < sizeof sources / sizeof sources[0]; ++i) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], code, sizeof code);
        memset(fixture.data, 0x5a, sizeof fixture.data);
        const size_t at = split ? PAGE - 3 : 0x2a8;
        const uint64_t address = DATA_VA + at, last = address + 7;
        const uint64_t value = sources[i] & UINT64_C(0xfffffffffffff900);
        for (unsigned j=0;j<8;++j) fixture.data[(at+j)/PAGE][(at+j)%PAGE]=(uint8_t)(sources[i]>>(8*j));
        uint8_t before[2][PAGE], expected[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        memcpy(expected, before, sizeof expected);
        for (unsigned j=0;j<8;++j) expected[(at+j)/PAGE][(at+j)%PAGE]=(uint8_t)(value>>(8*j));
        unsigned parity = 0;
        for (unsigned bit = 0; bit < 8; ++bit) parity ^= (value >> bit) & 1u;
        const uint64_t outcome = (parity ? 0u : 4u) | (!value ? 0x40u : 0u) |
                                 (value >> 63 ? 0x80u : 0u);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        const SkrX64SystemState initial = {
            .registers = {[4] = DATA_VA + PAGE, [12] = address - 0x40},
            .rip = CODE_VA, .rflags = fixed | 0x8c5u,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        const uint64_t leaf = get_entry(&fixture, 3, last);
        put_entry(&fixture, 3, last, leaf & ~PTE_WRITE);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(!memcmp(fixture.data, before, sizeof before) && !leaf_ad(&fixture, address));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        put_entry(&fixture, 3, last, leaf);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(result.memory_width == 8 && result.memory_address == address);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == (fixed | outcome));
        assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        assert(leaf_ad(&fixture, address) == (PTE_ACCESSED | PTE_DIRTY));
        assert(leaf_ad(&fixture, last) == (PTE_ACCESSED | PTE_DIRTY));
        unsigned calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                   SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                   observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, last, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && !calls && !result.mmio_accesses);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        ++checked;
    }
    printf("AMD64 AND qword [R12+0x40],imm32: %u sign-extended checked RAM sequences PASS (mode %u)\n",
           checked, (unsigned)mode);
}

static void verify_qword_memory_xor_register(SkrX64RunMode mode) {
    const uint8_t code[] = {0x48, 0x31, 0x45, 0xf0};
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const uint64_t sources[] = {0, 0x0080, 0x0001, UINT64_C(0x8000000000000000), UINT64_MAX, 0x03ff};
    unsigned checked = 0;
    for (unsigned split = 0; split <= 1; ++split)
    for (unsigned i = 0; i < sizeof sources / sizeof sources[0]; ++i) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], code, sizeof code);
        memset(fixture.data, 0x5a, sizeof fixture.data);
        const size_t at = split ? PAGE - 3 : 0x2a8;
        const uint64_t address = DATA_VA + at, last = address + 7;
        const uint64_t value = sources[i] ^ UINT64_MAX;
        for (unsigned j=0;j<8;++j) fixture.data[(at+j)/PAGE][(at+j)%PAGE]=(uint8_t)(sources[i]>>(8*j));
        uint8_t before[2][PAGE], expected[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        memcpy(expected, before, sizeof expected);
        for (unsigned j=0;j<8;++j) expected[(at+j)/PAGE][(at+j)%PAGE]=(uint8_t)(value>>(8*j));
        unsigned parity = 0;
        for (unsigned bit = 0; bit < 8; ++bit) parity ^= (value >> bit) & 1u;
        const uint64_t outcome = (parity ? 0u : 4u) | (!value ? 0x40u : 0u) |
                                 (value >> 63 ? 0x80u : 0u);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        const SkrX64SystemState initial = {
            .registers = {[0] = UINT64_MAX, [4] = DATA_VA + PAGE, [5] = address + 0x10},
            .rip = CODE_VA, .rflags = fixed | 0x8c5u,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        const uint64_t leaf = get_entry(&fixture, 3, last);
        put_entry(&fixture, 3, last, leaf & ~PTE_WRITE);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(!memcmp(fixture.data, before, sizeof before) && !leaf_ad(&fixture, address));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        put_entry(&fixture, 3, last, leaf);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(result.memory_width == 8 && result.memory_address == address);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == (fixed | outcome));
        assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        assert(leaf_ad(&fixture, address) == (PTE_ACCESSED | PTE_DIRTY));
        assert(leaf_ad(&fixture, last) == (PTE_ACCESSED | PTE_DIRTY));
        unsigned calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                   SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                   observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, last, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && !calls && !result.mmio_accesses);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        ++checked;
    }
    printf("AMD64 XOR qword [RBP-0x10],RAX: %u checked RAM sequences PASS (mode %u)\n",
           checked, (unsigned)mode);
}

static void verify_word_memory_and_imm16(SkrX64RunMode mode) {
    const uint8_t code[] = {0x66, 0x81, 0xa7, 0xa8, 2, 0, 0, 0x7f, 0xfc};
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const uint16_t sources[] = {0, 0x0080, 0x0001, 0x8000, 0xffff, 0x03ff};
    unsigned checked = 0;
    for (unsigned split = 0; split <= 1; ++split)
    for (unsigned i = 0; i < sizeof sources / sizeof sources[0]; ++i) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], code, sizeof code);
        memset(fixture.data, 0x5a, sizeof fixture.data);
        const size_t at = split ? PAGE - 1 : 0x2a8;
        const uint64_t address = DATA_VA + at, last = address + 1;
        const uint16_t value = sources[i] & 0xfc7fu;
        fixture.data[at / PAGE][at % PAGE] = (uint8_t)sources[i];
        fixture.data[(at+1) / PAGE][(at+1) % PAGE] = (uint8_t)(sources[i] >> 8);
        uint8_t before[2][PAGE], expected[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        memcpy(expected, before, sizeof expected);
        expected[at / PAGE][at % PAGE] = (uint8_t)value;
        expected[(at+1) / PAGE][(at+1) % PAGE] = (uint8_t)(value >> 8);
        unsigned parity = 0;
        for (unsigned bit = 0; bit < 8; ++bit) parity ^= (value >> bit) & 1u;
        const uint64_t outcome = (parity ? 0u : 4u) | (!value ? 0x40u : 0u) |
                                 (value & 0x8000u ? 0x80u : 0u);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        const SkrX64SystemState initial = {
            .registers = {[4] = DATA_VA + PAGE, [7] = address - 0x2a8},
            .rip = CODE_VA, .rflags = fixed | 0x8c5u,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        const uint64_t leaf = get_entry(&fixture, 3, last);
        put_entry(&fixture, 3, last, leaf & ~PTE_WRITE);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(!memcmp(fixture.data, before, sizeof before) && !leaf_ad(&fixture, address));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        put_entry(&fixture, 3, last, leaf);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(result.memory_width == 2 && result.memory_address == address);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == (fixed | outcome));
        assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        assert(leaf_ad(&fixture, address) == (PTE_ACCESSED | PTE_DIRTY));
        assert(leaf_ad(&fixture, last) == (PTE_ACCESSED | PTE_DIRTY));
        unsigned calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                   SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                   observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, last, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && !calls && !result.mmio_accesses);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        ++checked;
    }
    printf("AMD64 AND word [RDI+disp32],imm16: %u checked RAM sequences PASS (mode %u)\n",
           checked, (unsigned)mode);
}

static void verify_word_memory_and_disp8(SkrX64RunMode mode) {
    const uint8_t code[] = {0x66, 0x81, 0x67, 0x20, 0xf4, 0xef};
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const uint16_t sources[] = {0, 0x0080, 0x0001, 0x8000, 0xffff, 0x03ff};
    unsigned checked = 0;
    for (unsigned split = 0; split <= 1; ++split)
    for (unsigned i = 0; i < sizeof sources / sizeof sources[0]; ++i) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], code, sizeof code);
        memset(fixture.data, 0x5a, sizeof fixture.data);
        const size_t at = split ? PAGE - 1 : 0x20;
        const uint64_t address = DATA_VA + at, last = address + 1;
        const uint16_t value = sources[i] & 0xeff4u;
        fixture.data[at / PAGE][at % PAGE] = (uint8_t)sources[i];
        fixture.data[(at+1) / PAGE][(at+1) % PAGE] = (uint8_t)(sources[i] >> 8);
        uint8_t before[2][PAGE], expected[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        memcpy(expected, before, sizeof expected);
        expected[at / PAGE][at % PAGE] = (uint8_t)value;
        expected[(at+1) / PAGE][(at+1) % PAGE] = (uint8_t)(value >> 8);
        unsigned parity = 0;
        for (unsigned bit = 0; bit < 8; ++bit) parity ^= (value >> bit) & 1u;
        const uint64_t outcome = (parity ? 0u : 4u) | (!value ? 0x40u : 0u) |
                                 (value & 0x8000u ? 0x80u : 0u);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        const SkrX64SystemState initial = {
            .registers = {[4] = DATA_VA + PAGE, [7] = address - 0x20},
            .rip = CODE_VA, .rflags = fixed | 0x8c5u,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        const uint64_t leaf = get_entry(&fixture, 3, last);
        put_entry(&fixture, 3, last, leaf & ~PTE_WRITE);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(!memcmp(fixture.data, before, sizeof before) && !leaf_ad(&fixture, address));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        put_entry(&fixture, 3, last, leaf);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(result.memory_width == 2 && result.memory_address == address);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == (fixed | outcome));
        assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        assert(leaf_ad(&fixture, address) == (PTE_ACCESSED | PTE_DIRTY));
        assert(leaf_ad(&fixture, last) == (PTE_ACCESSED | PTE_DIRTY));
        unsigned calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                   SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                   observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, last, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && !calls && !result.mmio_accesses);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        ++checked;
    }
    printf("AMD64 AND word [RDI+disp8],imm16: %u checked RAM sequences PASS (mode %u)\n",
           checked, (unsigned)mode);
}

static void verify_word_memory_and_r12disp(SkrX64RunMode mode) {
    const uint8_t code[] = {0x66, 0x41, 0x81, 0x64, 0x24, 0x20, 0x0b, 0xf7};
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const uint16_t sources[] = {0, 0x0080, 0x0001, 0x8000, 0xffff, 0x03ff};
    unsigned checked = 0;
    for (unsigned split = 0; split <= 1; ++split)
    for (unsigned i = 0; i < sizeof sources / sizeof sources[0]; ++i) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], code, sizeof code);
        memset(fixture.data, 0x5a, sizeof fixture.data);
        const size_t at = split ? PAGE - 1 : 0x20;
        const uint64_t address = DATA_VA + at, last = address + 1;
        const uint16_t value = sources[i] & 0xf70bu;
        fixture.data[at / PAGE][at % PAGE] = (uint8_t)sources[i];
        fixture.data[(at+1) / PAGE][(at+1) % PAGE] = (uint8_t)(sources[i] >> 8);
        uint8_t before[2][PAGE], expected[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        memcpy(expected, before, sizeof expected);
        expected[at / PAGE][at % PAGE] = (uint8_t)value;
        expected[(at+1) / PAGE][(at+1) % PAGE] = (uint8_t)(value >> 8);
        unsigned parity = 0;
        for (unsigned bit = 0; bit < 8; ++bit) parity ^= (value >> bit) & 1u;
        const uint64_t outcome = (parity ? 0u : 4u) | (!value ? 0x40u : 0u) |
                                 (value & 0x8000u ? 0x80u : 0u);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        const SkrX64SystemState initial = {
            .registers = {[4] = DATA_VA + PAGE, [12] = address - 0x20},
            .rip = CODE_VA, .rflags = fixed | 0x8c5u,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        const uint64_t leaf = get_entry(&fixture, 3, last);
        put_entry(&fixture, 3, last, leaf & ~PTE_WRITE);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(!memcmp(fixture.data, before, sizeof before) && !leaf_ad(&fixture, address));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        put_entry(&fixture, 3, last, leaf);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(result.memory_width == 2 && result.memory_address == address);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == (fixed | outcome));
        assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        assert(leaf_ad(&fixture, address) == (PTE_ACCESSED | PTE_DIRTY));
        assert(leaf_ad(&fixture, last) == (PTE_ACCESSED | PTE_DIRTY));
        unsigned calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                   SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                   observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, last, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && !calls && !result.mmio_accesses);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        ++checked;
    }
    printf("AMD64 AND word [R12+disp8],imm16: %u checked RAM sequences PASS (mode %u)\n",
           checked, (unsigned)mode);
}

static void verify_register_bts_dword(SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const uint32_t old[]={0,UINT32_MAX,0x80000000u,0x40000000u,0x0000001fu};
    const uint32_t bit[]={32,37,UINT32_MAX,63,31};
    for (unsigned ext=0;ext<2;++ext) for (unsigned i=0;i<sizeof old/sizeof old[0];++i) {
        const uint8_t cpu[]={0x0f,0xab,0xf0};
        const uint8_t rex[]={0x45,0x0f,0xab,i==4?0xc0:0xf0}; /* R8D with R14D or itself. */
        const size_t n=ext?sizeof rex:sizeof cpu;
        memcpy(f.code[0],ext?rex:cpu,n);
        const unsigned dst=ext?8:0, idx=ext?(i==4?8:14):6;
        SkrX64SystemState state={.rip=CODE_VA,.rflags=0xcd7,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[4]=DATA_VA+PAGE}};
        state.registers[idx]=UINT64_C(0x2468abcd00000000)|bit[i];
        state.registers[dst]=UINT64_C(0x1234abcd00000000)|old[i];
        const SkrX64SystemState initial=state;
        const uint32_t mask=UINT32_C(1)<<((unsigned)initial.registers[idx]&31u);
        SkrX64RunResult result;
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,n,
                  &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+n && !result.memory_width);
        assert(state.registers[dst]==(old[i]|mask));
        assert((state.rflags&0x441)==(0x440|!!(old[i]&mask)));
        assert(state.defined_flags==(CMP_CF|CMP_ZF|CMP_DF));
        state.registers[dst]=initial.registers[dst];
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
    }
    puts("BTS r32,r32: modulo-32, CF, zero extension and aliases PASS");
}

static void verify_register_btr_qword(SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    SkrX64Lapic lapic={0};
    assert(skr_x64_lapic_map(&lapic,&f.machine,SKR_X64_LAPIC_BASE)==SKR_MACHINE_OK);
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const uint64_t old[]={0,UINT64_MAX,UINT64_C(1)<<63,UINT64_C(1)<<62,63};
    const uint64_t bit[]={64,97,UINT64_MAX,126,63};
    for (unsigned ext=0;ext<2;++ext) for (unsigned i=0;i<sizeof old/sizeof old[0];++i) {
        const uint8_t cpu[]={0x48,0x0f,0xb3,0xf0};
        const uint8_t rex[]={0x4d,0x0f,0xb3,i==4?0xe4:0xf4}; /* R12 with R14 or itself. */
        const size_t n=ext?sizeof rex:sizeof cpu;
        memcpy(f.code[0],ext?rex:cpu,n);
        const unsigned dst=ext?12:0, idx=ext?(i==4?12:14):6;
        SkrX64SystemState state={.rip=CODE_VA,.rflags=0xcd7,
            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,.registers={[4]=DATA_VA+PAGE}};
        state.registers[idx]=bit[i];
        state.registers[dst]=old[i];
        const SkrX64SystemState initial=state;
        const uint64_t mask=UINT64_C(1)<<(initial.registers[idx]&63u);
        SkrX64RunResult result;
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,n,
                  &state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.rip==CODE_VA+n && !result.memory_width);
        assert(state.registers[dst]==(old[i]&~mask));
        assert((state.rflags&0x441)==(0x440|!!(old[i]&mask)));
        assert(state.defined_flags==(CMP_CF|CMP_ZF|CMP_DF));
        state.registers[dst]=initial.registers[dst];
        assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
    }
    puts("BTR r64,r64: modulo-64, CF, high bits and aliases PASS");
}

static void verify_word_memory_and_imm8(SkrX64RunMode mode) {
    const uint8_t code[] = {0x66, 0x83, 0x63, 2, 0xf7};
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const uint16_t sources[] = {0, 0x0080, 0x0001, 0x8000, 0xffff, 0x03ff};
    unsigned checked = 0;
    for (unsigned split = 0; split <= 1; ++split)
    for (unsigned i = 0; i < sizeof sources / sizeof sources[0]; ++i) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], code, sizeof code);
        memset(fixture.data, 0x5a, sizeof fixture.data);
        const size_t at = split ? PAGE - 1 : 0x2a8;
        const uint64_t address = DATA_VA + at, last = address + 1;
        const uint16_t value = sources[i] & 0xfff7u;
        fixture.data[at / PAGE][at % PAGE] = (uint8_t)sources[i];
        fixture.data[(at+1) / PAGE][(at+1) % PAGE] = (uint8_t)(sources[i] >> 8);
        uint8_t before[2][PAGE], expected[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        memcpy(expected, before, sizeof expected);
        expected[at / PAGE][at % PAGE] = (uint8_t)value;
        expected[(at+1) / PAGE][(at+1) % PAGE] = (uint8_t)(value >> 8);
        unsigned parity = 0;
        for (unsigned bit = 0; bit < 8; ++bit) parity ^= (value >> bit) & 1u;
        const uint64_t outcome = (parity ? 0u : 4u) | (!value ? 0x40u : 0u) |
                                 (value & 0x8000u ? 0x80u : 0u);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        const SkrX64SystemState initial = {
            .registers = {[4] = DATA_VA + PAGE, [3] = address - 2},
            .rip = CODE_VA, .rflags = fixed | 0x8c5u,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        const uint64_t leaf = get_entry(&fixture, 3, last);
        put_entry(&fixture, 3, last, leaf & ~PTE_WRITE);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(!memcmp(fixture.data, before, sizeof before) && !leaf_ad(&fixture, address));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        put_entry(&fixture, 3, last, leaf);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(result.memory_width == 2 && result.memory_address == address);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == (fixed | outcome));
        assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        assert(leaf_ad(&fixture, address) == (PTE_ACCESSED | PTE_DIRTY));
        assert(leaf_ad(&fixture, last) == (PTE_ACCESSED | PTE_DIRTY));
        unsigned calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                   SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                   observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, last, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && !calls && !result.mmio_accesses);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        ++checked;
    }
    printf("AMD64 AND word [RBX+2],sign-extended imm8: %u checked RAM sequences PASS (mode %u)\n",
           checked, (unsigned)mode);
}

static void verify_word_memory_and_register(SkrX64RunMode mode) {
    const uint8_t code[] = {0x66, 0x45, 0x21, 0x24, 0x4f};
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x400);
    const uint16_t sources[] = {0, 0x0080, 0x0001, 0x8000, 0xffff, 0x03ff};
    unsigned checked = 0;
    for (unsigned split = 0; split <= 1; ++split)
    for (unsigned i = 0; i < sizeof sources / sizeof sources[0]; ++i) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.code[0], code, sizeof code);
        memset(fixture.data, 0x5a, sizeof fixture.data);
        const size_t at = split ? PAGE - 1 : 0x2a8;
        const uint64_t address = DATA_VA + at, last = address + 1;
        const uint16_t value = sources[i] & 0xfc7fu;
        fixture.data[at / PAGE][at % PAGE] = (uint8_t)sources[i];
        fixture.data[(at+1) / PAGE][(at+1) % PAGE] = (uint8_t)(sources[i] >> 8);
        uint8_t before[2][PAGE], expected[2][PAGE];
        memcpy(before, fixture.data, sizeof before);
        memcpy(expected, before, sizeof expected);
        expected[at / PAGE][at % PAGE] = (uint8_t)value;
        expected[(at+1) / PAGE][(at+1) % PAGE] = (uint8_t)(value >> 8);
        unsigned parity = 0;
        for (unsigned bit = 0; bit < 8; ++bit) parity ^= (value >> bit) & 1u;
        const uint64_t outcome = (parity ? 0u : 4u) | (!value ? 0x40u : 0u) |
                                 (value & 0x8000u ? 0x80u : 0u);
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
        const SkrX64SystemState initial = {
            .registers = {[4] = DATA_VA + PAGE, [1] = 7, [15] = address - 14, [12] = UINT64_C(0x123456789ab0fc7f)},
            .rip = CODE_VA, .rflags = fixed | 0x8c5u,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        const uint64_t leaf = get_entry(&fixture, 3, last);
        put_entry(&fixture, 3, last, leaf & ~PTE_WRITE);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
        assert(!memcmp(fixture.data, before, sizeof before) && !leaf_ad(&fixture, address));
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        put_entry(&fixture, 3, last, leaf);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + sizeof code);
        assert(result.memory_width == 2 && result.memory_address == address);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == (fixed | outcome));
        assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(uint64_t)CMP_AF));
        assert(leaf_ad(&fixture, address) == (PTE_ACCESSED | PTE_DIRTY));
        assert(leaf_ad(&fixture, last) == (PTE_ACCESSED | PTE_DIRTY));
        unsigned calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                   SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                   observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, last, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
                                  sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && !calls && !result.mmio_accesses);
        assert(!result.instructions && state.rip == CODE_VA);
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        ++checked;
    }
    printf("AMD64 AND word [R15+RCX*2],R12W: %u checked RAM sequences PASS (mode %u)\n",
           checked, (unsigned)mode);
}

static void verify_word_memory_sar_one(SkrX64RunMode mode) {
    const uint8_t code[] = {0x66, 0x41, 0xd1, 0x7c, 0x24, 0x1c};
    const struct { uint16_t old, shifted; uint64_t flags; } cases[] = {
        {0x0000, 0x0000, 0x044}, {0x0001, 0x0000, 0x045},
        {0x8001, 0xc000, 0x085}, {0x8000, 0xc000, 0x084},
        {0xffff, 0xffff, 0x085}, {0x7fff, 0x3fff, 0x005},
        {0x0002, 0x0001, 0x000},
        /* Distinguish word ZF/SF from low-byte parity and sign. */
        {0x0200, 0x0100, 0x004}, {0x0100, 0x0080, 0x000},
        {0x0201, 0x0100, 0x005}, {0x8100, 0xc080, 0x080}
    };
    const uint64_t target = DATA_VA + 0x1c;
    for (unsigned seed=0; seed<4; ++seed)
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
        const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | ((seed & 2) ? UINT64_C(0x400) : 0);
        const SkrX64SystemState initial = {
            .registers={[12]=DATA_VA}, .rip=CODE_VA,
            .rflags=fixed | ((seed & 1) ? UINT64_C(0x8d5) : 0),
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
        unsigned device_calls = 0;
        assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
                   SKR_MACHINE_READ | SKR_MACHINE_WRITE, &device_calls,
                   observed_read, observed_write) == SKR_MACHINE_OK);
        put_entry(&fixture, 3, target, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
        state = initial;
        assert(skr_x64_run_system(&fixture.machine, &fixture.config, &system, CODE_VA,
                   sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && !device_calls);
        assert(!result.mmio_accesses && !result.instructions && state.rip == CODE_VA);
        assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(!memcmp(fixture.data, expected, sizeof expected));
    }
}

static void verify_gs_indexed_qword_add(SkrX64RunMode mode, unsigned extended) {
    const uint8_t code[] = {0x65,extended ? 0x4a : 0x48,0x01,0x04,
                            extended ? 0xe5 : 0xd5,0x40,0x05,0x03,0x00};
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
        .registers={[0]=UINT64_C(0x100000002),[2]=extended ? 5 : 3,
                    [4]=7,[5]=DATA_VA+0x180,[12]=extended ? 3 : 5},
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
    unsigned device_calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, MMIO_PA, PAGE,
               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &device_calls,
               observed_read, observed_write) == SKR_MACHINE_OK);
    put_entry(&fixture, 3, target, MMIO_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    state = initial;
    assert(skr_x64_run_system(&fixture.machine, &fixture.config, &config, CODE_VA,
               sizeof code, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && !device_calls);
    assert(!result.mmio_accesses && !result.instructions && state.rip == CODE_VA);
    assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers,initial.registers,sizeof state.registers));
    assert(!memcmp(fixture.data,expected,sizeof expected));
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
    verify_system_memory_xor_dword_imm8(mode);
    verify_system_memory_and_dword_register(mode);
    verify_system_memory_and_byte_register(mode);
    verify_system_memory_or_dword_imm32(mode);
    verify_system_locked_qword_add_imm32(mode);
    verify_system_locked_memory_and_byte(mode, 0);
    verify_system_locked_memory_and_byte(mode, 1);
    verify_paged_locked_bts_register(mode);
    verify_paged_locked_btr_register(mode, 0);
    verify_paged_locked_btr_register(mode, 1);
    verify_paged_ds_bts_register(mode);
    verify_paged_xadd_register(mode, 1);
    verify_paged_xadd_register(mode, 0);
    verify_paged_ds_cmpxchg_register(mode);
    verify_paged_ds_cmpxchg_dword(mode);
    verify_paged_ds_dec_dword(mode);
    verify_paged_ds_add_qword(mode);
    verify_paged_ds_inc_qword(mode);
    verify_paged_ds_dec_qword(mode);
    verify_paged_ds_inc_dword(mode);
    verify_paged_ds_and_r12(mode);
    verify_paged_ds_xadd_dword(mode);
    verify_paged_gs_xadd_dword(mode);
    verify_paged_qword_or_imm32(mode);
    verify_paged_ds_sub_dword(mode);
    verify_paged_ds_sub_qword(mode);
    verify_paged_ds_sub_qword_disp8(mode);
    verify_paged_ds_add_qword_imm32(mode);
    verify_paged_ds_sub_qword_imm32(mode);
    verify_paged_ds_add_dword_imm32(mode);
    verify_paged_ds_add_imm8_qword(mode);
    verify_paged_ds_sub_imm8_qword(mode);
    verify_paged_ds_dword_imm8_arithmetic(mode);
    verify_paged_ds_or_byte(mode);
    verify_paged_ds_xor_byte(mode);
    verify_ds_qword_or_immediate(mode);
    verify_gs_qword_add_imm32(mode);
    verify_ds_qword_and_immediate(mode);
    verify_paged_or_byte_memory_source(mode);
    verify_paged_xor_byte_memory_source(mode);
    verify_paged_add_byte_memory_source(mode);
    verify_system_or_ax_immediate(mode);
    verify_system_sub_ax_immediate(mode);
    verify_paged_word_or_imm(mode);
    verify_paged_gs_dword_add_register(mode);
    verify_paged_gs_dword_add_base(mode);
    verify_paged_ds_dword_add_base(mode);
    verify_paged_ds_dword_sub_base(mode);
    verify_paged_gs_dword_and_immediate(mode);
    verify_paged_gs_dword_or_immediate(mode);
    verify_paged_qword_divide(mode);
    verify_paged_div_memory_dword(mode);
    verify_paged_div_memory_qword(mode);
    verify_paged_verw_memory(mode);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    verify_paged_fxrstor64(mode);
#endif
    verify_paged_shr_qword_cl(mode);
    verify_paged_shrd_qword(mode);
    verify_paged_mfence_profile(mode);
    verify_paged_sfence_profile(mode);
    verify_paged_pause(mode);
    verify_paged_locked_bts_immediate(mode);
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
    verify_system_and_al_immediate(mode);
    verify_system_xor_al_immediate(mode);
    verify_system_register_or_immediate_byte(mode);
    verify_system_register_xor_byte(mode);
    verify_system_register_and_byte(mode);
    verify_system_register_or_byte(mode);
    verify_system_operand_size_nop(mode);
    verify_system_cs_alignment_nop(mode);
    verify_system_register_rotate_immediate(mode);
    verify_system_rotate_qword_one(mode);
    verify_system_rotate_dword_one(mode);
    verify_system_register_rol_dword_cl(mode);
    verify_system_register_shr_byte_immediate(mode);
    verify_system_register_bt_immediate(mode);
    verify_system_register_bt_register(mode,64);
    verify_system_register_bt_register(mode,32);
    verify_system_register_bts_immediate(mode);
    verify_system_memory_bit_immediate(mode);
    verify_system_btr_immediate_failures(mode, 0);
    verify_system_btr_immediate_failures(mode, 1);
    verify_system_btr_immediate_failures(mode, 2);
    verify_system_btr_immediate_failures(mode, 3);
    verify_system_carry_arithmetic(mode);
    verify_system_memory_bit_register(mode);
    verify_system_register_mul_dword(mode);
    verify_system_register_mul_byte(mode);
    verify_system_register_imul(mode);
    verify_system_accumulator_pair_sign_extension(mode);
    verify_system_accumulator_widening(mode);
    verify_system_register_inc(mode);
    verify_system_add_ax_immediate(mode);
    verify_system_register_cmp_ax_immediate(mode);
    verify_system_register_and_word_immediate(mode);
    verify_test_immediate_registers(mode);
    verify_paged_cmp_test_reads(mode);
    verify_paged_register_alu_memory_source(mode);
    verify_paged_read_alu_faults(mode);
    verify_test_immediate_rip_fetch(mode);
    verify_segmented_read_alu(mode);
    verify_memory_xchg(mode,8);
    verify_memory_xchg(mode,4);
    verify_bsr_qword_memory(mode, 0);
    verify_bsr_qword_memory(mode, 1);
    verify_bsr_qword_memory(mode, 2);
    verify_segmented_dword_add_imm32(mode);
    verify_x87_legacy_context(mode);
    verify_gs_dword_compare_exchange(mode);
    verify_segmented_word_or(mode);
    verify_segmented_dword_or(mode);
    verify_segmented_qword_add(mode,0);
    verify_segmented_qword_add(mode,1);
    verify_segmented_qword_add(mode,2);
    verify_segmented_qword_add(mode,3);
    verify_segmented_qword_add(mode,4);
    verify_segmented_qword_add(mode,5);
    verify_gs_indexed_qword_add(mode,0);
    verify_gs_indexed_qword_add(mode,1);
    verify_word_memory_and_imm16(mode);
    verify_word_memory_and_disp8(mode);
    verify_word_memory_and_r12disp(mode);
    verify_word_memory_and_imm8(mode);
    verify_word_memory_and_register(mode);
    verify_qword_memory_and_imm32(mode);
    verify_qword_memory_xor_register(mode);
    verify_register_bts_dword(mode);
    verify_register_btr_qword(mode);
    verify_word_memory_sar_one(mode);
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
        puts("AMD64 locked immediate qword BTS, exact RIP-relative encoding, split RAM and MMIO refusal: PASS (AArch64)");
        puts("AMD64 GS RIP-relative dword OR, precise RAM access and MMIO refusal: PASS (AArch64)");
        puts("AMD64 GS RIP-relative qword ADD, exact retry and bounded scope: PASS (AArch64)");
        puts("AMD64 GS indexed RAM qword ADD, RDX/R12 and precise retry: PASS (AArch64)");
        puts("AMD64 word RAM SAR by one, flags and MMIO refusal: PASS (AArch64)");
        puts("AMD64 dword RAM OR imm32, exact retry and MMIO refusal: PASS (AArch64)");
        puts("AMD64 serialized LOCK qword RAM ADD imm32, signs, flags and exact faults: PASS (AArch64)");
        puts("AMD64 dword RAM AND imm32, exact retry and MMIO refusal: PASS (AArch64)");
        puts("AMD64 immediate qword BTR split faults and MMIO refusal: PASS (AArch64)");
        puts("AMD64 memory-source IMUL, split reads and overflow: PASS (AArch64)");
        puts("AMD64 byte register immediate XOR lanes and flag effects: PASS (AArch64)");
        puts("AMD64 byte register immediate OR lanes and logical flags: PASS (AArch64)");
        puts("AMD64 byte register XOR, REX lanes and flags: PASS (AArch64)");
        puts("AMD64 byte register AND, REX lanes and logical flags: PASS (AArch64)");
        puts("AMD64 byte register OR, REX lanes and logical flags: PASS (AArch64)");
        puts("AMD64 operand-size NOP, exact fetch and state preservation: PASS (AArch64)");
        puts("AMD64 immediate register ROL/ROR widths, count masks and flags: PASS (AArch64)");
        puts("AMD64 byte/word register SHR, immediate and implicit-one, lanes and flags: PASS (AArch64)");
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
        puts("AMD64 locked immediate qword BTS, exact RIP-relative encoding, split RAM and MMIO refusal: PASS (USIR)");
        puts("AMD64 GS RIP-relative dword OR, precise RAM access and MMIO refusal: PASS (USIR)");
        puts("AMD64 GS RIP-relative qword ADD, exact retry and bounded scope: PASS (USIR)");
        puts("AMD64 GS indexed RAM qword ADD, RDX/R12 and precise retry: PASS (USIR)");
        puts("AMD64 word RAM SAR by one, flags and MMIO refusal: PASS (USIR)");
        puts("AMD64 dword RAM OR imm32, exact retry and MMIO refusal: PASS (USIR)");
        puts("AMD64 serialized LOCK qword RAM ADD imm32, signs, flags and exact faults: PASS (USIR)");
        puts("AMD64 dword RAM AND imm32, exact retry and MMIO refusal: PASS (USIR)");
        puts("AMD64 immediate qword BTR split faults and MMIO refusal: PASS (USIR)");
        puts("AMD64 memory-source IMUL, split reads and overflow: PASS (USIR)");
        puts("AMD64 byte register immediate XOR lanes and flag effects: PASS (USIR)");
        puts("AMD64 byte register immediate OR lanes and logical flags: PASS (USIR)");
        puts("AMD64 byte register XOR, REX lanes and flags: PASS (USIR)");
        puts("AMD64 byte register AND, REX lanes and logical flags: PASS (USIR)");
        puts("AMD64 byte register OR, REX lanes and logical flags: PASS (USIR)");
        puts("AMD64 operand-size NOP, exact fetch and state preservation: PASS (USIR)");
        puts("AMD64 immediate register ROL/ROR widths, count masks and flags: PASS (USIR)");
        puts("AMD64 byte/word register SHR, immediate and implicit-one, lanes and flags: PASS (USIR)");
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
