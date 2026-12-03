/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/pe64_image.h"
#include "skrillex/uefi_x64_tables.h"
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void put(uint8_t *p, uint64_t value, unsigned n) {
    for (unsigned i = 0; i < n; ++i, value >>= 8) p[i] = (uint8_t)value;
}

static void check(SkrX64RunMode mode, int relocate) {
    const uint64_t base = 0x400000, table_address = 0x200000;
    const uint64_t loaded = relocate ? 0x690000 : base;
    const uint64_t handle = 0x210000, stack_top = 0x310000, return_pc = 0x220000;
    uint8_t code[] = {
        0x49, 0xba, 0, 0, 0, 0, 0, 0, 0, 0,  /* mov r10, preferred image entry */
        0x48, 0x8b, 0x02,             /* mov rax, [rdx] - system table signature */
        0x48, 0x31, 0xc8,             /* xor rax, rcx   - image handle */
        0x4c, 0x8b, 0x04, 0x24,       /* mov r8, [rsp] - return address */
        0x4c, 0x31, 0xc0,             /* xor rax, r8 */
        0x4c, 0x8b, 0x4c, 0x24, 0x20, /* mov r9, [rsp+32] - last home slot */
        0x4c, 0x31, 0xc8,             /* xor rax, r9 */
        0x4c, 0x31, 0xd0,             /* xor rax, r10 (relocated absolute pointer) */
        0xc3                          /* flat fixture exit, not firmware return */
    };
    put(code + 2, base + 0x1000, 8);
    uint8_t file[0x600] = {0};
    uint8_t *pe = file + 0x80, *opt = pe + 24, *sec = opt + 0xf0;
    put(file, 0x5a4d, 2);
    put(file + 60, 0x80, 4);
    put(pe, 0x4550, 4);
    put(pe + 4, 0x8664, 2);
    put(pe + 6, relocate ? 2 : 1, 2);
    put(pe + 20, 0xf0, 2);
    put(pe + 22, relocate ? 2 : 3, 2);
    put(opt, 0x20b, 2);
    put(opt + 16, 0x1000, 4);
    put(opt + 24, base, 8);
    put(opt + 32, 0x1000, 4);
    put(opt + 36, 0x200, 4);
    put(opt + 56, relocate ? 0x3000 : 0x2000, 4);
    put(opt + 60, 0x200, 4);
    put(opt + 68, 10, 2);
    put(opt + 70, relocate ? 0x100 : 0, 2); /* Passive NX compatibility, as in GRUB. */
    memcpy(sec, ".text", 5);
    put(sec + 8, sizeof code, 4);
    put(sec + 12, 0x1000, 4);
    put(sec + 16, 0x200, 4);
    put(sec + 20, 0x200, 4);
    put(sec + 36, 0x60000020, 4);
    memcpy(file + 0x200, code, sizeof code);
    if (relocate) {
        put(opt + 108, 16, 4);
        put(opt + 112 + 5 * 8, 0x2000, 4);
        put(opt + 112 + 5 * 8 + 4, 12, 4);
        memcpy(sec + 40, ".reloc", 6);
        put(sec + 40 + 8, 12, 4);
        put(sec + 40 + 12, 0x2000, 4);
        put(sec + 40 + 16, 0x200, 4);
        put(sec + 40 + 20, 0x400, 4);
        put(sec + 40 + 36, 0x42000040, 4);
        put(file + 0x400, 0x1000, 4);
        put(file + 0x404, 12, 4);
        put(file + 0x408, 0xa002, 2);
    }

    SkrPe64Image image = {0};
    const SkrPe64Status status = relocate
        ? skr_pe64_load_efi_at(file, sizeof file, loaded, &image)
        : skr_pe64_load_efi_fixed(file, 0x400, &image);
    assert(status == SKR_PE64_OK);
    uint8_t table[SKR_UEFI_X64_SYSTEM_BYTES];
    const SkrUefiX64SystemPointers pointers = {
        .vendor = 0x230000, .runtime_services = 0x240000, .boot_services = 0x250000
    };
    assert(skr_uefi_x64_system_table(&pointers, table));
    SkrUefiX64Entry entry;
    memset(&entry, 0xa5, sizeof entry);
    SkrUefiX64Entry prior;
    memcpy(&prior, &entry, sizeof entry);
    assert(!skr_uefi_x64_prepare_entry(handle, table_address, stack_top - 8, return_pc, &entry));
    assert(!skr_uefi_x64_prepare_entry(handle, table_address + 1, stack_top, return_pc, &entry));
    assert(!skr_uefi_x64_prepare_entry(handle, table_address, stack_top, UINT64_C(1) << 47, &entry));
    assert(!memcmp(&entry, &prior, sizeof entry));
    assert(skr_uefi_x64_prepare_entry(handle, table_address, stack_top, return_pc, &entry));
    assert(entry.registers[4] % 16 == 8);
    assert(entry.registers[4] + sizeof entry.stack == stack_top);
    for (unsigned i = 8; i < sizeof entry.stack; ++i) assert(!entry.stack[i]);
    SkrMachine machine = {0};
    assert(skr_machine_map_ram(&machine, image.code_start, image.sections[0].bytes,
                               image.code_size, SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine, table_address, table, sizeof table,
                               SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine, entry.registers[4], entry.stack,
                               sizeof entry.stack, SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    SkrX64RunResult result;
    assert(skr_x64_run_machine(&machine, image.code_start, image.code_size, image.entry,
                              entry.registers, 20, mode, &result) == SKR_X64_RUN_OK);
    assert(result.machine.registers[10] == loaded + 0x1000);
    assert(result.machine.registers[0] ==
           (SKR_UEFI_X64_SYSTEM_SIGNATURE ^ handle ^ return_pc ^ (loaded + 0x1000)));
    assert(result.machine.registers[8] == return_pc && result.machine.registers[9] == 0);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
    skr_pe64_free(&image);
}

int main(void) {
    check(SKR_X64_RUN_REFERENCE, 0);
    check(SKR_X64_RUN_REFERENCE, 1);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        check(SKR_X64_RUN_NATIVE, 0);
        check(SKR_X64_RUN_NATIVE, 1);
    }
    puts("EFI fixtures: fixed/relocated PE application and Microsoft x64 entry ABI: PASS");
    return 0;
}
