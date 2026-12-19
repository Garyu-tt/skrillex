/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_mmu.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define P UINT64_C(1)
#define RW (UINT64_C(1) << 1)
#define US (UINT64_C(1) << 2)
#define A (UINT64_C(1) << 5)
#define D (UINT64_C(1) << 6)
#define PS (UINT64_C(1) << 7)
#define G (UINT64_C(1) << 8)
#define NX (UINT64_C(1) << 63)

enum { PAGE_BYTES = 4096 };
static const uint64_t table_base = UINT64_C(0x0000000170000000);
static const uint64_t leaf_frame = UINT64_C(0x0004ef7f92000000);
static const uint64_t lower_address = UINT64_C(0x00004d24f30c8cab);
static const uint64_t upper_address = UINT64_C(0xffffcd24f30c8cab);

typedef struct Fixture {
    SkrMachine machine;
    SkrX64MmuConfig config;
    uint8_t tables[4 * PAGE_BYTES];
} Fixture;

static size_t entry_offset(unsigned level, uint64_t linear) {
    size_t index = (size_t)((linear >> (39 - 9 * level)) & UINT64_C(0x1ff));
    return level * PAGE_BYTES + index * 8;
}

static void put_entry(Fixture *fixture, unsigned level, uint64_t linear,
                      uint64_t value) {
    uint8_t *bytes = fixture->tables + entry_offset(level, linear);
    for (unsigned i = 0; i < 8; ++i)
        bytes[i] = (uint8_t)(value >> (8 * i));
}

static uint64_t next_table(unsigned level) {
    return table_base + (level + 1) * PAGE_BYTES;
}

static void install_path(Fixture *fixture, uint64_t linear, uint64_t frame) {
    for (unsigned level = 0; level < 3; ++level)
        put_entry(fixture, level, linear, next_table(level) | P | RW | US);
    put_entry(fixture, 3, linear, frame | P | RW | US);
}

static void init_fixture(Fixture *fixture) {
    memset(fixture, 0, sizeof *fixture);
    assert(skr_machine_map_ram(&fixture->machine, table_base, fixture->tables,
                               sizeof fixture->tables, SKR_MACHINE_READ) ==
           SKR_MACHINE_OK);
    fixture->config.cr3 = table_base | UINT64_C(0xfff);
    fixture->config.physical_address_bits = 52;
    fixture->config.write_protect = 1;
    fixture->config.nx_enabled = 1;
    fixture->config.allow_1g_pages = 1;
    install_path(fixture, lower_address, leaf_frame);
}

static void expect_frame(const Fixture *fixture, uint64_t linear,
                         SkrX64MmuAccess access, unsigned cpl, uint64_t physical,
                         uint64_t page_size) {
    SkrX64MmuResult result;
    assert(skr_x64_mmu_probe(&fixture->machine, &fixture->config, linear, access,
                             cpl, &result) == SKR_X64_MMU_OK);
    assert(result.linear_address == linear && result.physical_address == physical);
    assert(result.page_size == page_size && result.page_fault_error == 0);
    assert(result.machine_status == SKR_MACHINE_OK);
}

static void expect_pf(const Fixture *fixture, uint64_t linear,
                      SkrX64MmuAccess access, unsigned cpl, uint32_t flags) {
    SkrX64MmuResult result;
    assert(skr_x64_mmu_probe(&fixture->machine, &fixture->config, linear, access,
                             cpl, &result) == SKR_X64_MMU_PAGE_FAULT);
    assert(result.linear_address == linear && result.page_fault_error == flags);
    assert(result.table_address != 0 && result.machine_status == SKR_MACHINE_OK);
    assert(result.physical_address == 0 && result.page_size == 0);
}

static void test_cr0_load_and_permissions(void) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64MmuConfig *config = &fixture.config;
    const uint64_t fixed = UINT64_C(0x80000031);
    const uint64_t write_protected = UINT64_C(0x80010031);
    const uint64_t linux_startup = UINT64_C(0x80050033);
    const uint32_t write_fault = SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE;
    const uint32_t user_write_fault = write_fault | SKR_X64_MMU_PF_USER;
    put_entry(&fixture, 3, lower_address, leaf_frame | P | US);
    assert(skr_x64_mmu_read_cr0(NULL) == 0);
    assert(skr_x64_mmu_load_cr0(NULL, fixed) == SKR_X64_MMU_INVALID_ARGUMENT);
    assert(skr_x64_mmu_read_cr0(config) == write_protected);
    expect_pf(&fixture, lower_address, SKR_X64_MMU_WRITE, 0, write_fault);
    expect_pf(&fixture, lower_address, SKR_X64_MMU_WRITE, 3, user_write_fault);

    assert(skr_x64_mmu_load_cr0(config, fixed & ~SKR_X64_CR0_ET) == SKR_X64_MMU_OK);
    assert(skr_x64_mmu_read_cr0(config) == fixed);
    expect_frame(&fixture, lower_address, SKR_X64_MMU_WRITE, 0,
                 leaf_frame | UINT64_C(0xcab), PAGE_BYTES);
    expect_pf(&fixture, lower_address, SKR_X64_MMU_WRITE, 3, user_write_fault);

    assert(skr_x64_mmu_load_cr0(config, linux_startup) == SKR_X64_MMU_OK);
    assert(skr_x64_mmu_read_cr0(config) == linux_startup);
    assert(config->write_protect &&
           config->cr0_extra_flags == (SKR_X64_CR0_MP | SKR_X64_CR0_AM));
    expect_pf(&fixture, lower_address, SKR_X64_MMU_WRITE, 0, write_fault);
    expect_pf(&fixture, lower_address, SKR_X64_MMU_WRITE, 3, user_write_fault);

    const uint64_t unprotected = linux_startup & ~SKR_X64_CR0_WP;
    assert(skr_x64_mmu_load_cr0(config, unprotected) == SKR_X64_MMU_OK);
    assert(skr_x64_mmu_read_cr0(config) == unprotected);
    expect_frame(&fixture, lower_address, SKR_X64_MMU_WRITE, 0,
                 leaf_frame | UINT64_C(0xcab), PAGE_BYTES);
    expect_pf(&fixture, lower_address, SKR_X64_MMU_WRITE, 3, user_write_fault);

    for (unsigned bit = 0; bit < 64; ++bit) {
        const uint64_t mask = UINT64_C(1) << bit;
        if (mask & (SKR_X64_CR0_ET | SKR_X64_CR0_WP | SKR_X64_CR0_EXTRA_FLAGS)) continue;
        assert(skr_x64_mmu_load_cr0(config, write_protected ^ mask) ==
               SKR_X64_MMU_INVALID_CONFIG);
        assert(skr_x64_mmu_read_cr0(config) == unprotected);
    }

    assert(skr_x64_mmu_load_cr0(config, fixed | SKR_X64_CR0_MP) == SKR_X64_MMU_OK);
    assert(skr_x64_mmu_read_cr0(config) == (fixed | SKR_X64_CR0_MP));
    assert(skr_x64_mmu_load_cr0(config, fixed | SKR_X64_CR0_AM) == SKR_X64_MMU_OK);
    assert(skr_x64_mmu_read_cr0(config) == (fixed | SKR_X64_CR0_AM));
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    /* The probe admits EM/TS, but loading Linux's MP/AM image must not set them. */
    const uint64_t fpu_controls[] = {SKR_X64_CR0_EM, SKR_X64_CR0_TS,
                                    SKR_X64_CR0_EM | SKR_X64_CR0_TS};
    for (size_t i = 0; i < sizeof fpu_controls / sizeof fpu_controls[0]; ++i) {
        assert(skr_x64_mmu_load_cr0(config, fixed | fpu_controls[i]) == SKR_X64_MMU_OK);
        assert(skr_x64_mmu_read_cr0(config) == (fixed | fpu_controls[i]));
    }
#endif
    assert(skr_x64_mmu_load_cr0(config, write_protected) == SKR_X64_MMU_OK);
    assert(skr_x64_mmu_read_cr0(config) == write_protected);
    expect_pf(&fixture, lower_address, SKR_X64_MMU_WRITE, 0, write_fault);
    expect_pf(&fixture, lower_address, SKR_X64_MMU_WRITE, 3, user_write_fault);
    assert(config->cr3 == (table_base | UINT64_C(0xfff)));
    assert(config->physical_address_bits == 52 && config->nx_enabled && config->allow_1g_pages);

    config->cr0_extra_flags = SKR_X64_CR0_WP;
    SkrX64MmuResult result;
    assert(skr_x64_mmu_probe(&fixture.machine, config, lower_address,
                             SKR_X64_MMU_READ, 0, &result) == SKR_X64_MMU_INVALID_CONFIG);
}

static void test_cr4_load_validation(void) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64MmuConfig *config = &fixture.config;
    const uint64_t boot_mask = UINT64_C(0x1060);
    const uint64_t global = SKR_X64_CR4_PAE | SKR_X64_CR4_PGE;
    const uint64_t extended = global | SKR_X64_CR4_PSE;
    assert(skr_x64_mmu_read_cr4(NULL) == 0);
    assert(skr_x64_mmu_load_cr4(NULL, SKR_X64_CR4_PAE) == SKR_X64_MMU_INVALID_ARGUMENT);
    assert(!config->cr4 && skr_x64_mmu_read_cr4(config) == SKR_X64_CR4_PAE);

    const uint64_t boot_value = skr_x64_mmu_read_cr4(config) & boot_mask;
    assert(boot_value == SKR_X64_CR4_PAE);
    assert(skr_x64_mmu_load_cr4(config, boot_value) == SKR_X64_MMU_OK);
    assert(config->cr4 == boot_value && skr_x64_mmu_read_cr4(config) == boot_value);
    assert(skr_x64_mmu_load_cr4(config, global) == SKR_X64_MMU_OK);
    assert(skr_x64_mmu_read_cr4(config) == global);
    assert(skr_x64_mmu_load_cr4(config, boot_value | SKR_X64_CR4_PSE) == SKR_X64_MMU_OK);
    assert(skr_x64_mmu_read_cr4(config) == (boot_value | SKR_X64_CR4_PSE));
    assert(skr_x64_mmu_load_cr4(config, extended) == SKR_X64_MMU_OK);
    assert(skr_x64_mmu_read_cr4(config) == extended);

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    const uint64_t xmm_controls[] = {SKR_X64_CR4_OSFXSR, SKR_X64_CR4_OSXMMEXCPT,
                                    SKR_X64_CR4_OSFXSR | SKR_X64_CR4_OSXMMEXCPT};
    for (size_t i = 0; i < sizeof xmm_controls / sizeof xmm_controls[0]; ++i) {
        assert(skr_x64_mmu_load_cr4(config, extended | xmm_controls[i]) == SKR_X64_MMU_OK);
        assert(skr_x64_mmu_read_cr4(config) == (extended | xmm_controls[i]));
    }
    assert(skr_x64_mmu_load_cr4(config, extended) == SKR_X64_MMU_OK);
#endif

    const SkrX64MmuConfig before = *config;
    assert(skr_x64_mmu_load_cr4(config, 0) == SKR_X64_MMU_INVALID_CONFIG);
    assert(skr_x64_mmu_load_cr4(config, boot_mask) == SKR_X64_MMU_INVALID_CONFIG);
    assert(skr_x64_mmu_load_cr4(config, SKR_X64_CR4_PSE) == SKR_X64_MMU_INVALID_CONFIG);
    for (unsigned bit = 0; bit < 64; ++bit) {
        const uint64_t mask = UINT64_C(1) << bit;
        if (mask & (SKR_X64_CR4_PSE | SKR_X64_CR4_PGE)) continue;
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
        if (mask & (SKR_X64_CR4_OSFXSR | SKR_X64_CR4_OSXMMEXCPT)) continue;
#endif
        assert(skr_x64_mmu_load_cr4(config, extended ^ mask) == SKR_X64_MMU_INVALID_CONFIG);
        assert(skr_x64_mmu_read_cr4(config) == extended && config->cr4 == before.cr4);
        assert(config->cr3 == before.cr3 && config->physical_address_bits == before.physical_address_bits);
        assert(config->write_protect == before.write_protect && config->nx_enabled == before.nx_enabled);
        assert(config->allow_1g_pages == before.allow_1g_pages);
    }
    assert(skr_x64_mmu_load_cr4(config, SKR_X64_CR4_PAE) == SKR_X64_MMU_OK);
    assert(skr_x64_mmu_read_cr4(config) == SKR_X64_CR4_PAE);

    /* A caller-supplied nonzero image must also match four-level paging. */
    const uint64_t invalid[] = {SKR_X64_CR4_PGE, boot_mask, SKR_X64_CR4_PAE | (UINT64_C(1) << 17)};
    for (size_t sample = 0; sample < sizeof invalid / sizeof invalid[0]; ++sample) {
        SkrX64MmuConfig malformed = *config;
        malformed.cr4 = invalid[sample];
        SkrX64MmuResult result;
        assert(skr_x64_mmu_probe(&fixture.machine, &malformed, lower_address, SKR_X64_MMU_READ, 0,
                                 &result) == SKR_X64_MMU_INVALID_CONFIG);
        assert(result.linear_address == lower_address && !result.table_address && !result.page_fault_error);
    }
}

static void test_cr4_global_pages_are_uncached(void) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t remapped_frame = leaf_frame + PAGE_BYTES;
    for (unsigned pge = 0; pge <= 1; ++pge) {
        const uint64_t control = SKR_X64_CR4_PAE | (pge ? SKR_X64_CR4_PGE : 0);
        assert(skr_x64_mmu_load_cr4(&fixture.config, control) == SKR_X64_MMU_OK);
        put_entry(&fixture, 3, lower_address, leaf_frame | P | RW | US | G);
        expect_frame(&fixture, lower_address, SKR_X64_MMU_READ, 3,
                     leaf_frame | UINT64_C(0xcab), PAGE_BYTES);

        put_entry(&fixture, 3, lower_address, remapped_frame | P | US | G);
        expect_frame(&fixture, lower_address, SKR_X64_MMU_READ, 3,
                     remapped_frame | UINT64_C(0xcab), PAGE_BYTES);
        expect_pf(&fixture, lower_address, SKR_X64_MMU_WRITE, 0,
                  SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE);
    }
}

static void test_cr3_load_validation(void) {
    SkrX64MmuConfig config = {.cr3 = table_base, .write_protect = 1,
                              .nx_enabled = 1, .allow_1g_pages = 1};
    assert(skr_x64_mmu_load_cr3(NULL, table_base) == SKR_X64_MMU_INVALID_ARGUMENT);
    for (unsigned width = 32; width <= 52; ++width) {
        config.physical_address_bits = width;
        const uint64_t largest = (UINT64_C(1) << width) - 1;
        assert(skr_x64_mmu_load_cr3(&config, largest) == SKR_X64_MMU_OK);
        const uint64_t expected = (largest & ~UINT64_C(0xfff)) | 0x18;
        assert(config.cr3 == expected);
        for (unsigned bit = width; bit < 64; ++bit) {
            assert(skr_x64_mmu_load_cr3(&config, UINT64_C(1) << bit) ==
                   SKR_X64_MMU_INVALID_CONFIG);
            assert(config.cr3 == expected);
        }
        assert(config.physical_address_bits == width && config.write_protect &&
               config.nx_enabled && config.allow_1g_pages);
    }
    const uint64_t before = config.cr3;
    config.physical_address_bits = 31;
    assert(skr_x64_mmu_load_cr3(&config, 0) == SKR_X64_MMU_INVALID_CONFIG);
    assert(config.cr3 == before && config.physical_address_bits == 31);
    config.physical_address_bits = 53;
    assert(skr_x64_mmu_load_cr3(&config, 0) == SKR_X64_MMU_INVALID_CONFIG);
    assert(config.cr3 == before && config.physical_address_bits == 53);
}

static void test_cr3_load_and_root_backing(void) {
    Fixture fixture;
    init_fixture(&fixture);
    assert(fixture.config.cr3 == (table_base | UINT64_C(0xfff)));
    expect_frame(&fixture, lower_address, SKR_X64_MMU_READ, 0,
                 leaf_frame | UINT64_C(0xcab), PAGE_BYTES);
    for (unsigned low = 0; low < PAGE_BYTES; ++low) {
        assert(skr_x64_mmu_load_cr3(&fixture.config, table_base | low) == SKR_X64_MMU_OK);
        assert(fixture.config.cr3 == (table_base | (low & 0x18)));
    }
    expect_frame(&fixture, lower_address, SKR_X64_MMU_READ, 0,
                 leaf_frame | UINT64_C(0xcab), PAGE_BYTES);

    const uint64_t alternate_root = table_base + sizeof fixture.tables;
    const size_t slot = entry_offset(0, lower_address);
    assert(skr_x64_mmu_load_cr3(&fixture.config, alternate_root) == SKR_X64_MMU_OK);
    SkrX64MmuResult result;
    assert(skr_x64_mmu_probe(&fixture.machine, &fixture.config, lower_address,
                             SKR_X64_MMU_READ, 0, &result) == SKR_X64_MMU_TABLE_ACCESS);
    assert(result.machine_status == SKR_MACHINE_UNMAPPED);
    assert(result.table_address == alternate_root + slot);

    uint8_t alternate[PAGE_BYTES] = {0};
    assert(skr_machine_map_ram(&fixture.machine, alternate_root, alternate,
                               sizeof alternate, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    expect_pf(&fixture, lower_address, SKR_X64_MMU_READ, 0, 0);
    memcpy(alternate + slot, fixture.tables + slot, 8);
    expect_frame(&fixture, lower_address, SKR_X64_MMU_READ, 0,
                 leaf_frame | UINT64_C(0xcab), PAGE_BYTES);
}

static void test_base_walk(void) {
    Fixture fixture;
    init_fixture(&fixture);
    install_path(&fixture, upper_address, leaf_frame);
    install_path(&fixture, UINT64_MAX, leaf_frame);
    uint8_t before[sizeof fixture.tables];
    memcpy(before, fixture.tables, sizeof before);

    expect_frame(&fixture, lower_address, SKR_X64_MMU_READ, 3,
                 leaf_frame | UINT64_C(0xcab), PAGE_BYTES);
    expect_frame(&fixture, lower_address, SKR_X64_MMU_WRITE, 0,
                 leaf_frame | UINT64_C(0xcab), PAGE_BYTES);
    expect_frame(&fixture, upper_address, SKR_X64_MMU_EXECUTE, 3,
                 leaf_frame | UINT64_C(0xcab), PAGE_BYTES);
    expect_frame(&fixture, UINT64_MAX, SKR_X64_MMU_READ, 2,
                 leaf_frame | UINT64_C(0xfff), PAGE_BYTES);
    assert(memcmp(before, fixture.tables, sizeof before) == 0);

    /* A high software bit and the PTE PAT bit do not affect the address. */
    put_entry(&fixture, 3, upper_address, leaf_frame | P | RW | US | PS |
                                       (UINT64_C(1) << 52));
    expect_frame(&fixture, upper_address, SKR_X64_MMU_READ, 3,
                 leaf_frame | UINT64_C(0xcab), PAGE_BYTES);
    put_entry(&fixture, 3, upper_address, P | RW | US);
    expect_frame(&fixture, upper_address & ~UINT64_C(0xfff), SKR_X64_MMU_READ,
                 3, 0, PAGE_BYTES);
}

static void test_permissions(void) {
    Fixture fixture;
    init_fixture(&fixture);
    unsigned protection = SKR_X64_MMU_PF_PRESENT;
    unsigned write = SKR_X64_MMU_PF_WRITE;
    unsigned user = SKR_X64_MMU_PF_USER;
    unsigned fetch = SKR_X64_MMU_PF_INSTRUCTION;
    unsigned rsvd = SKR_X64_MMU_PF_RESERVED;
    for (unsigned level = 0; level < 4; ++level) {
        install_path(&fixture, lower_address, leaf_frame);
        fixture.config.write_protect = 1;
        fixture.config.nx_enabled = 1;
        uint64_t address = level == 3 ? leaf_frame : next_table(level);

        put_entry(&fixture, level, lower_address, address | P | US);
        expect_pf(&fixture, lower_address, SKR_X64_MMU_WRITE, 3,
                  protection | write | user);
        expect_pf(&fixture, lower_address, SKR_X64_MMU_WRITE, 0, protection | write);
        fixture.config.write_protect = 0;
        expect_frame(&fixture, lower_address, SKR_X64_MMU_WRITE, 1,
                     leaf_frame | UINT64_C(0xcab), PAGE_BYTES);
        expect_pf(&fixture, lower_address, SKR_X64_MMU_WRITE, 3,
                  protection | write | user);

        put_entry(&fixture, level, lower_address, address | P | RW);
        expect_pf(&fixture, lower_address, SKR_X64_MMU_READ, 3, protection | user);
        expect_frame(&fixture, lower_address, SKR_X64_MMU_READ, 2,
                     leaf_frame | UINT64_C(0xcab), PAGE_BYTES);

        put_entry(&fixture, level, lower_address, address | P | RW | US | NX);
        expect_frame(&fixture, lower_address, SKR_X64_MMU_READ, 3,
                     leaf_frame | UINT64_C(0xcab), PAGE_BYTES);
        expect_pf(&fixture, lower_address, SKR_X64_MMU_EXECUTE, 0,
                  protection | fetch);
        fixture.config.nx_enabled = 0;
        expect_pf(&fixture, lower_address, SKR_X64_MMU_EXECUTE, 3,
                  protection | user | rsvd);

        fixture.config.nx_enabled = 1;
        put_entry(&fixture, level, lower_address, UINT64_MAX & ~P);
        expect_pf(&fixture, lower_address, SKR_X64_MMU_EXECUTE, 3, fetch | user);
        expect_pf(&fixture, lower_address, SKR_X64_MMU_WRITE, 0, write);
    }

    install_path(&fixture, lower_address, leaf_frame);
    put_entry(&fixture, 0, lower_address, next_table(0) | P);
    put_entry(&fixture, 3, lower_address, 0);
    expect_pf(&fixture, lower_address, SKR_X64_MMU_WRITE, 3, write | user);
}

static void test_large_pages(void) {
    Fixture fixture;
    init_fixture(&fixture);
    const unsigned reserved = SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_RESERVED;
    const uint64_t upper = upper_address;
    const uint64_t two_mib = UINT64_C(1) << 21;
    const uint64_t two_mib_frame = UINT64_C(0x000802468ac00000);
    const uint64_t one_gib = UINT64_C(1) << 30;
    const uint64_t one_gib_frame = UINT64_C(0x000210c040000000);
    for (unsigned pse = 0; pse <= 1; ++pse) {
        const uint64_t control = SKR_X64_CR4_PAE | (pse ? SKR_X64_CR4_PSE : 0);
        assert(skr_x64_mmu_load_cr4(&fixture.config, control) == SKR_X64_MMU_OK);
        install_path(&fixture, upper, leaf_frame);
        expect_frame(&fixture, upper, SKR_X64_MMU_READ, 3,
                     leaf_frame | (upper & (PAGE_BYTES - 1)), PAGE_BYTES);
        put_entry(&fixture, 2, upper, two_mib_frame | P | RW | US | PS |
                                    (UINT64_C(1) << 12));
        expect_frame(&fixture, upper, SKR_X64_MMU_READ, 3,
                     two_mib_frame | (upper & (two_mib - 1)), two_mib);
        put_entry(&fixture, 2, upper, two_mib_frame | P | RW | US | PS |
                                    (UINT64_C(1) << 20));
        expect_pf(&fixture, upper, SKR_X64_MMU_READ, 0, reserved);

        put_entry(&fixture, 1, upper, one_gib_frame | P | RW | US | PS | NX |
                                    (UINT64_C(1) << 12));
        expect_frame(&fixture, upper, SKR_X64_MMU_READ, 3,
                     one_gib_frame | (upper & (one_gib - 1)), one_gib);
        expect_pf(&fixture, upper, SKR_X64_MMU_EXECUTE, 0,
                  SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_INSTRUCTION);
        fixture.config.allow_1g_pages = 0;
        expect_pf(&fixture, upper, SKR_X64_MMU_READ, 0, reserved);
        fixture.config.allow_1g_pages = 1;
        put_entry(&fixture, 1, upper, one_gib_frame | P | RW | US | PS |
                                    (UINT64_C(1) << 29));
        expect_pf(&fixture, upper, SKR_X64_MMU_READ, 0, reserved);
        put_entry(&fixture, 0, upper, next_table(0) | P | RW | US | PS);
        expect_pf(&fixture, upper, SKR_X64_MMU_READ, 0, reserved);
    }
}

static void map_table_levels(Fixture *fixture, unsigned count,
                             unsigned writable_levels) {
    fixture->machine = (SkrMachine){0};
    for (unsigned level = 0; level < count; ++level) {
        unsigned permissions = SKR_MACHINE_READ;
        if (writable_levels & (1u << level)) permissions |= SKR_MACHINE_WRITE;
        size_t offset = level * PAGE_BYTES;
        assert(skr_machine_map_ram(&fixture->machine, table_base + offset,
                                   fixture->tables + offset, PAGE_BYTES,
                                   permissions) == SKR_MACHINE_OK);
    }
}

static void test_ad_success(void) {
    Fixture fixture;
    init_fixture(&fixture);
    map_table_levels(&fixture, 4, 0xf);
    const SkrX64MmuAccess requests[] = {
        SKR_X64_MMU_READ, SKR_X64_MMU_EXECUTE, SKR_X64_MMU_WRITE,
    };
    for (unsigned request = 0; request < sizeof requests / sizeof requests[0];
         ++request) {
        install_path(&fixture, lower_address, leaf_frame);
        /* Preserve ignored parent bits, leaf PAT and a software-use bit. */
        put_entry(&fixture, 1, lower_address, next_table(1) | P | RW | US | D);
        put_entry(&fixture, 3, lower_address, leaf_frame | P | RW | US | PS |
                                             (UINT64_C(1) << 52));
        uint8_t expected[sizeof fixture.tables];
        memcpy(expected, fixture.tables, sizeof expected);
        for (unsigned level = 0; level < 4; ++level)
            expected[entry_offset(level, lower_address)] |= (uint8_t)A;
        if (requests[request] == SKR_X64_MMU_WRITE)
            expected[entry_offset(3, lower_address)] |= (uint8_t)D;

        SkrX64MmuResult result;
        assert(skr_x64_mmu_touch(&fixture.machine, &fixture.config, lower_address,
                                 requests[request], 3, &result) == SKR_X64_MMU_OK);
        assert(result.physical_address == (leaf_frame | UINT64_C(0xcab)));
        assert(result.page_size == PAGE_BYTES && result.machine_status == SKR_MACHINE_OK);
        assert(result.table_address == table_base + entry_offset(3, lower_address));
        assert(memcmp(expected, fixture.tables, sizeof expected) == 0);

        /* Idempotence needs only read permission on the paging structures. */
        map_table_levels(&fixture, 4, 0);
        assert(skr_x64_mmu_touch(&fixture.machine, &fixture.config, lower_address,
                                 requests[request], 3, &result) == SKR_X64_MMU_OK);
        assert(memcmp(expected, fixture.tables, sizeof expected) == 0);
        map_table_levels(&fixture, 4, 0xf);
    }
}

static void test_ad_large_pages_and_repeated_entry(void) {
    Fixture fixture;
    init_fixture(&fixture);
    map_table_levels(&fixture, 4, 0xf);
    for (unsigned leaf = 1; leaf <= 2; ++leaf) {
        install_path(&fixture, upper_address, leaf_frame);
        uint64_t page_size = UINT64_C(1) << (39 - 9 * leaf);
        uint64_t frame = leaf_frame & ~(page_size - 1);
        put_entry(&fixture, leaf, upper_address,
                  frame | P | RW | US | PS | (UINT64_C(1) << 12));
        uint8_t expected[sizeof fixture.tables];
        memcpy(expected, fixture.tables, sizeof expected);
        for (unsigned level = 0; level <= leaf; ++level)
            expected[entry_offset(level, upper_address)] |= (uint8_t)A;
        expected[entry_offset(leaf, upper_address)] |= (uint8_t)D;
        SkrX64MmuResult result;
        assert(skr_x64_mmu_touch(&fixture.machine, &fixture.config, upper_address,
                                 SKR_X64_MMU_WRITE, 0, &result) == SKR_X64_MMU_OK);
        assert(result.physical_address == (frame | (upper_address & (page_size - 1))));
        assert(result.page_size == page_size);
        assert(memcmp(expected, fixture.tables, sizeof expected) == 0);
    }

    /* A recursive mapping can use the same physical entry at every level. */
    put_entry(&fixture, 0, 0, table_base | P | RW | US);
    uint8_t expected[sizeof fixture.tables];
    memcpy(expected, fixture.tables, sizeof expected);
    expected[0] |= (uint8_t)(A | D);
    SkrX64MmuResult result;
    assert(skr_x64_mmu_touch(&fixture.machine, &fixture.config, 0,
                             SKR_X64_MMU_WRITE, 3, &result) == SKR_X64_MMU_OK);
    assert(result.physical_address == table_base && result.page_size == PAGE_BYTES);
    assert(memcmp(expected, fixture.tables, sizeof expected) == 0);
}

static void test_ad_failures(void) {
    Fixture fixture;
    init_fixture(&fixture);
    uint8_t before[sizeof fixture.tables];
    SkrX64MmuResult result;
    const uint64_t leaf_entry = table_base + entry_offset(3, lower_address);

    /* The three writable ancestors need A. The readable leaf needs D. */
    map_table_levels(&fixture, 4, 0x7);
    put_entry(&fixture, 3, lower_address, leaf_frame | P | RW | US | A);
    memcpy(before, fixture.tables, sizeof before);
    assert(skr_x64_mmu_touch(&fixture.machine, &fixture.config, lower_address,
                             SKR_X64_MMU_WRITE, 3, &result) ==
           SKR_X64_MMU_AD_UPDATE_FAILED);
    assert(result.table_address == leaf_entry && result.page_fault_error == 0);
    assert(result.linear_address == lower_address && result.machine_status == SKR_MACHINE_PERMISSION);
    assert(result.physical_address == 0 && result.page_size == 0);
    assert(memcmp(before, fixture.tables, sizeof before) == 0);

    /* A read can update the ancestors; the leaf already has A. */
    for (unsigned level = 0; level < 3; ++level)
        before[entry_offset(level, lower_address)] |= (uint8_t)A;
    assert(skr_x64_mmu_touch(&fixture.machine, &fixture.config, lower_address,
                             SKR_X64_MMU_READ, 3, &result) == SKR_X64_MMU_OK);
    assert(memcmp(before, fixture.tables, sizeof before) == 0);

    map_table_levels(&fixture, 4, 0xf);
    install_path(&fixture, lower_address, leaf_frame);
    put_entry(&fixture, 3, lower_address, leaf_frame | P | US);
    memcpy(before, fixture.tables, sizeof before);
    assert(skr_x64_mmu_touch(&fixture.machine, &fixture.config, lower_address,
                             SKR_X64_MMU_WRITE, 3, &result) == SKR_X64_MMU_PAGE_FAULT);
    assert(result.page_fault_error == (SKR_X64_MMU_PF_PRESENT |
                                     SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_USER));
    assert(memcmp(before, fixture.tables, sizeof before) == 0);

    put_entry(&fixture, 3, lower_address, 0);
    memcpy(before, fixture.tables, sizeof before);
    assert(skr_x64_mmu_touch(&fixture.machine, &fixture.config, lower_address,
                             SKR_X64_MMU_READ, 3, &result) == SKR_X64_MMU_PAGE_FAULT);
    assert(result.page_fault_error == SKR_X64_MMU_PF_USER);
    assert(memcmp(before, fixture.tables, sizeof before) == 0);

    map_table_levels(&fixture, 3, 0x7);
    assert(skr_x64_mmu_touch(&fixture.machine, &fixture.config, lower_address,
                             SKR_X64_MMU_READ, 3, &result) == SKR_X64_MMU_TABLE_ACCESS);
    assert(result.table_address == leaf_entry && result.machine_status == SKR_MACHINE_UNMAPPED);
    assert(memcmp(before, fixture.tables, sizeof before) == 0);
}

static int mmio_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    unsigned *calls = context;
    (void)offset;
    ++*calls;
    memset(bytes, 0, size);
    return 1;
}

static void test_invalid_and_inaccessible(void) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64MmuResult result;
    SkrX64MmuConfig config = fixture.config;
    uint64_t linear = UINT64_C(0x0000800000000000);
    assert(skr_x64_mmu_probe(&fixture.machine, &config, linear, SKR_X64_MMU_READ,
                             0, &result) == SKR_X64_MMU_NONCANONICAL);
    assert(result.linear_address == linear && result.table_address == 0 &&
           result.page_fault_error == 0);
    assert(skr_x64_mmu_probe(&fixture.machine, &config, UINT64_C(0xffff7fffffffffff),
                             SKR_X64_MMU_EXECUTE, 3, &result) ==
           SKR_X64_MMU_NONCANONICAL);

    assert(skr_x64_mmu_probe(&fixture.machine, &config, lower_address, SKR_X64_MMU_READ,
                             4, &result) == SKR_X64_MMU_INVALID_ARGUMENT);
    assert(skr_x64_mmu_probe(&fixture.machine, &config, lower_address, (SkrX64MmuAccess)-1,
                             0, &result) == SKR_X64_MMU_INVALID_ARGUMENT);
    config.physical_address_bits = 53;
    assert(skr_x64_mmu_probe(&fixture.machine, &config, lower_address, SKR_X64_MMU_READ,
                             0, &result) == SKR_X64_MMU_INVALID_CONFIG);
    config.physical_address_bits = 48;
    config.cr3 |= UINT64_C(1) << 48;
    assert(skr_x64_mmu_probe(&fixture.machine, &config, lower_address, SKR_X64_MMU_READ,
                             0, &result) == SKR_X64_MMU_INVALID_CONFIG);
    fixture.config.physical_address_bits = 48;
    expect_pf(&fixture, lower_address, SKR_X64_MMU_READ, 0,
              SKR_X64_MMU_PF_RESERVED | SKR_X64_MMU_PF_PRESENT);

    SkrMachine machine = {0};
    config = fixture.config;
    config.cr3 = 0;
    assert(skr_x64_mmu_probe(&machine, &config, 0, SKR_X64_MMU_READ,
                             0, &result) == SKR_X64_MMU_TABLE_ACCESS);
    assert(result.machine_status == SKR_MACHINE_UNMAPPED);
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&machine, 0, PAGE_BYTES, SKR_MACHINE_READ, &calls,
                                mmio_read, NULL) == SKR_MACHINE_OK);
    assert(skr_x64_mmu_probe(&machine, &config, 0, SKR_X64_MMU_READ,
                             0, &result) == SKR_X64_MMU_TABLE_ACCESS);
    assert(result.machine_status == SKR_MACHINE_NOT_RAM && calls == 0);

    machine = (SkrMachine){0};
    assert(skr_machine_map_ram(&machine, 0, fixture.tables, 4, SKR_MACHINE_READ) ==
           SKR_MACHINE_OK);
    assert(skr_x64_mmu_probe(&machine, &config, 0, SKR_X64_MMU_READ,
                             0, &result) == SKR_X64_MMU_TABLE_ACCESS);
    assert(result.machine_status == SKR_MACHINE_RANGE);
}

int main(void) {
    test_base_walk();
    test_permissions();
    test_large_pages();
    test_invalid_and_inaccessible();
    puts("AMD64 four-level paging, permissions and fault codes: PASS");
    test_cr0_load_and_permissions();
    puts("AMD64 prepared CR0 readback and supervisor write protection: PASS");
    test_cr3_load_validation();
    test_cr3_load_and_root_backing();
    puts("AMD64 CR3 reserved bits, readback and deferred root access: PASS");
    test_cr4_load_validation();
    test_cr4_global_pages_are_uncached();
    puts("AMD64 CR4 PAE/PGE validation and uncached global paging: PASS");
    test_ad_success();
    test_ad_large_pages_and_repeated_entry();
    test_ad_failures();
    puts("AMD64 paging accessed and dirty updates: PASS");
    return 0;
}
