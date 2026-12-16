/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct16_boot.h"
#include "skrillex/linux_bzimage.h"

#include <string.h>

static int populate(const SkrLinuxDirect16Layout *layout,
                    const SkrLinuxDirect16BackingView *backing,
                    uint64_t address, const void *bytes, size_t size) {
    return skr_linux_direct16_scatter_write(
        layout, backing, layout->ram_count, address, bytes, size) ==
        SKR_LINUX_DIRECT16_OK;
}

int skr_linux_direct16_populate(const SkrLinuxDirect16Layout *layout,
                                const SkrLinuxDirect16BackingView *backing,
                                const SkrLinuxDirect16Inputs *inputs,
                                const char *cmdline) {
    if (!layout || !backing || !inputs || !cmdline ||
        !inputs->kernel || !inputs->initramfs || !inputs->ram ||
        !layout->ram_count || layout->ram_count > SKR_LINUX_DIRECT16_MAX_DESCRIPTORS ||
        layout->ram_count != inputs->ram_count ||
        layout->e820_count > SKR_LINUX_DIRECT16_E820_MAX_ENTRIES ||
        inputs->kernel_size > inputs->kernel_reservation_size ||
        inputs->initramfs_size > inputs->initramfs_reservation_size ||
        !layout->initrd_size || layout->initrd_size != inputs->initramfs_size ||
        memcmp(layout->ram, inputs->ram, layout->ram_count * sizeof layout->ram[0]))
        return 0;
    size_t command_length = 0;
    while (command_length < SKR_LINUX_DIRECT16_PAGE_BYTES && cmdline[command_length])
        ++command_length;
    if (command_length == SKR_LINUX_DIRECT16_PAGE_BYTES) return 0;

    SkrLinuxBzImage info;
    if (skr_linux_bzimage_inspect_header(
            inputs->kernel, inputs->kernel_size, inputs->kernel_size, &info) !=
            SKR_LINUX_BZIMAGE_OK ||
        info.protected_size > info.init_size ||
        (uint64_t)SKR_LINUX_DIRECT16_KERNEL_BASE + info.init_size > layout->boot_required_end ||
        layout->boot_required_end > layout->ram[0].bytes ||
        layout->initrd_address < UINT32_C(0x100000) ||
        (layout->initrd_address < layout->boot_required_end &&
         (uint64_t)layout->initrd_address + layout->initrd_size > SKR_LINUX_DIRECT16_KERNEL_BASE))
        return 0;

    SkrLinuxE820Entry map[SKR_LINUX_DIRECT16_E820_MAX_ENTRIES];
    for (size_t i = 0; i < layout->e820_count; ++i) {
        const SkrLinuxDirect16E820Entry *e = &layout->e820[i];
        map[i] = (SkrLinuxE820Entry){e->address, e->size, e->type};
    }
    const SkrLinuxBzImageOptions opts = {
        .command_line_address = SKR_LINUX_DIRECT16_COMMAND_LINE,
        .initrd_address = layout->initrd_address, .initrd_size = layout->initrd_size
    };
    /* Reuse the boot_params scratch page for the six guest translation tables. */
    uint8_t page[SKR_LINUX_BOOT_PARAMS_BYTES];
    _Static_assert(sizeof page == SKR_LINUX_DIRECT16_PD_ENTRIES * sizeof(uint64_t),
                   "boot_params and directory page sizes differ");
    if (skr_linux_bzimage_build_zero_page_options(
            inputs->kernel, inputs->kernel_size, inputs->kernel_size,
            map, layout->e820_count, &opts, page) != SKR_LINUX_BZIMAGE_OK)
        return 0;
    /* The initrd is the only payload that may live outside bank zero.
     * Validate that scatter span and every backing view on the first write. */
    if (!populate(layout, backing, layout->initrd_address,
                  inputs->initramfs, inputs->initramfs_size) ||
        !populate(layout, backing, SKR_LINUX_DIRECT16_BOOT_PARAMS, page, sizeof page))
        return 0;
    static const uint32_t locations[] = {
        SKR_LINUX_DIRECT16_PML4, SKR_LINUX_DIRECT16_PDPT, SKR_LINUX_DIRECT16_PD0,
        SKR_LINUX_DIRECT16_PD1, SKR_LINUX_DIRECT16_PD2, SKR_LINUX_DIRECT16_PD3
    };
    const uint64_t *pages[] = {
        layout->tables.pml4, layout->tables.pdpt, layout->tables.pd[0],
        layout->tables.pd[1], layout->tables.pd[2], layout->tables.pd[3]
    };
    for (size_t i = 0; i < sizeof locations / sizeof locations[0]; ++i) {
        for (size_t j = 0; j < SKR_LINUX_DIRECT16_PD_ENTRIES; ++j)
            skr_linux_direct16_store_le64(page + j * 8, pages[i][j]);
        if (!populate(layout, backing, locations[i], page, sizeof page)) return 0;
    }
    uint8_t gdt[32] = {0};
    skr_linux_direct16_store_le64(gdt + 16, UINT64_C(0x00af9b000000ffff));
    skr_linux_direct16_store_le64(gdt + 24, UINT64_C(0x00cf93000000ffff));
    return populate(layout, backing, SKR_LINUX_DIRECT16_GDT, gdt, sizeof gdt) &&
           populate(layout, backing, SKR_LINUX_DIRECT16_COMMAND_LINE,
                    cmdline, command_length + 1) &&
           populate(layout, backing, SKR_LINUX_DIRECT16_KERNEL_BASE,
                    inputs->kernel + info.protected_offset, info.protected_size);
}
