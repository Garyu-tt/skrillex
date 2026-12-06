/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/efi_pages.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define EFI_ERROR(n) (UINT64_C(0x8000000000000000) | (n))

static void check_arena(uint64_t base, unsigned count) {
    SkrMachine machine = {0};
    SkrEfiPages pages = {0};
    uint8_t ram[2 * SKR_EFI_PAGE_BYTES] = {0}, output[8];
    const uint64_t out_address = 0x4000;
    uint64_t registers[16] = {0}, value;
    memset(output, 0xa5, sizeof output);
    assert(skr_efi_pages_map(&pages, &machine, base, ram, count) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine, out_address, output, sizeof output,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    registers[1] = 2; /* EfiLoaderData */
    registers[2] = 24;
    registers[8] = out_address;
    uint64_t status = skr_efi_call_page_service(&pages, SKR_EFI_ALLOCATE_POOL_SLOT, registers);
    if (base == 0 && count == 1) {
        assert(status == EFI_ERROR(9));
        assert(pages.key == 1 && pages.allocated[0] == 0);
        for (size_t i = 0; i < sizeof output; ++i) assert(output[i] == 0xa5);
    } else {
        const unsigned index = base == 0 ? 1u : 0u;
        assert(status == 0);
        assert(skr_machine_read_le(&machine, out_address, 8, &value) == SKR_MACHINE_OK);
        assert(value == base + index * SKR_EFI_PAGE_BYTES && value != 0);
        assert(pages.key == 2 && pages.allocated[index] != 0);
        if (base == 0) assert(pages.allocated[0] == 0);
        registers[1] = value;
        assert(skr_efi_call_page_service(&pages, SKR_EFI_FREE_POOL_SLOT, registers) == 0);
        assert(pages.key == 3 && pages.allocated[index] == 0);
    }
    /* A physical page at address zero remains available to AllocatePages. */
    const uint64_t key = pages.key;
    assert(skr_efi_allocate_pages(&pages, 0, 2, 1, out_address) == 0);
    assert(skr_machine_read_le(&machine, out_address, 8, &value) == SKR_MACHINE_OK);
    assert(value == base && pages.key == key + 1);
    assert(skr_efi_free_pages(&pages, base, 1) == 0);
    assert(pages.key == key + 2 && pages.allocated[0] == 0);
}

int main(void) {
    check_arena(0, 1);
    check_arena(0, 2);
    check_arena(0x8000, 1);
    puts("EFI pool null-address regression: 3/3 PASS");
    return 0;
}
