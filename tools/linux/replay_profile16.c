/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "replay_profile16.h"
#include "skrillex/linux_bzimage.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

enum {
    ALIGNMENT = SKR_LINUX_DIRECT16_ALIGNMENT,
    BANK_MIB = 512,
    BANK_BYTES = BANK_MIB * 1024 * 1024,
    PAGE_BYTES = SKR_LINUX_DIRECT16_PAGE_BYTES
};

/* All callers bound size to a bank or two banks plus the runtime area. */
static size_t round_up(size_t bytes) {
    return (bytes + ALIGNMENT - 1u) & ~(size_t)(ALIGNMENT - 1u);
}

static uint8_t *reserve(size_t bytes, void **reservation) {
    void *raw = mmap(NULL, bytes + ALIGNMENT, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (raw == MAP_FAILED) return NULL;
    *reservation = raw;
    return (uint8_t *)round_up((uintptr_t)raw);
}

void replay_profile16_close(ReplayProfile16 *p) {
    if (!p) return;
    for (size_t i = 0; i < REPLAY_PROFILE16_MAX_BANKS; ++i)
        if (p->reservations[i]) munmap(p->reservations[i], BANK_BYTES + ALIGNMENT);
    *p = (ReplayProfile16){0};
}

static int checked(const char *stage, SkrLinuxDirect16Status status) {
    if (status == SKR_LINUX_DIRECT16_OK) return 1;
    fprintf(stderr, "profile16 %s failed (%s)\n", stage, skr_linux_direct16_status_name(status));
    errno = status == SKR_LINUX_DIRECT16_NO_SPACE ? ENOSPC : EINVAL;
    return 0;
}

static int populate(ReplayProfile16 *p, uint64_t address, const void *bytes, size_t n) {
    return checked("scatter", skr_linux_direct16_scatter_write(
        &p->layout, p->backing, p->layout.ram_count, address, bytes, n));
}

/* The ABI owner here is the Linux process. Host virtual addresses identify
 * its mappings locally, including in the ABI's backing_physical field.
 * The opaque lease digest binds each local allocation with CRC32C. No
 * console addresses, storage leases or hardware reports are produced. */
static int build_layout(ReplayProfile16 *p, uint8_t *runtime,
                        SkrLinuxDirect16Inputs inputs, size_t staging_size) {
    SkrLinuxDirect16RamDescriptor banks[SKR_LINUX_DIRECT16_MAX_DESCRIPTORS] = {0};
    for (size_t i = 0; i < inputs.ram_count; ++i) {
        uint8_t *bytes = reserve(BANK_BYTES, &p->reservations[i]);
        if (!bytes) return 0;
        banks[i] = (SkrLinuxDirect16RamDescriptor){
            .guest_base = i * (uint64_t)(BANK_BYTES + ALIGNMENT),
            .backing_physical = (uintptr_t)bytes, .bytes = BANK_BYTES
        };
        p->backing[i] = (SkrLinuxDirect16BackingView){
            .backing_physical = banks[i].backing_physical, .bytes = bytes, .size = BANK_BYTES
        };
        inputs.lease_digest[i] = skr_linux_direct16_crc32c(&banks[i], sizeof banks[i]);
    }
    const uint64_t staging[] = {(uintptr_t)runtime, staging_size};
    const uint64_t assets[] = {(uintptr_t)inputs.kernel, inputs.kernel_size,
                               (uintptr_t)inputs.initramfs, inputs.initramfs_size};
    inputs.lease_digest[6] = skr_linux_direct16_crc32c(staging, sizeof staging);
    inputs.lease_digest[7] = skr_linux_direct16_crc32c(assets, sizeof assets);
    inputs.ram = banks;
    uint8_t *mailbox = runtime + SKR_LINUX_DIRECT16_MAILBOX_OFFSET;
    const size_t size = SKR_LINUX_DIRECT16_MAILBOX_BYTES;
    SkrLinuxDirect16Inputs decoded;
    volatile uint8_t *stop;
    return checked("encode", skr_linux_direct16_encode_inputs(
               (uintptr_t)runtime, &inputs, mailbox, size)) &&
           checked("decode", skr_linux_direct16_decode_inputs(
               (uintptr_t)runtime, mailbox, size, &decoded, banks, &stop)) &&
           checked("layout", skr_linux_direct16_build_layout(
               (uintptr_t)runtime, &decoded, NULL, 0, &p->layout));
}

static int populate_boot(ReplayProfile16 *p, const SkrLinuxDirect16Inputs *inputs,
                         const SkrLinuxBzImage *info, const char *cmdline, size_t command_size) {
    const SkrLinuxDirect16Layout *layout = &p->layout;
    SkrLinuxE820Entry map[SKR_LINUX_DIRECT16_E820_MAX_ENTRIES];
    for (size_t i = 0; i < layout->e820_count; ++i) {
        const SkrLinuxDirect16E820Entry *e = &layout->e820[i];
        map[i] = (SkrLinuxE820Entry){e->address, e->size, e->type};
    }
    const SkrLinuxBzImageOptions opts = {
        .command_line_address = SKR_LINUX_DIRECT16_COMMAND_LINE,
        .initrd_address = layout->initrd_address, .initrd_size = layout->initrd_size
    };
    uint8_t params[SKR_LINUX_BOOT_PARAMS_BYTES];
    if (skr_linux_bzimage_build_zero_page_options(
            inputs->kernel, inputs->kernel_size, inputs->kernel_size,
            map, layout->e820_count, &opts, params) != SKR_LINUX_BZIMAGE_OK) {
        errno = ENOEXEC;
        return 0;
    }
    const uint32_t locations[] = {
        SKR_LINUX_DIRECT16_PML4, SKR_LINUX_DIRECT16_PDPT, SKR_LINUX_DIRECT16_PD0,
        SKR_LINUX_DIRECT16_PD1, SKR_LINUX_DIRECT16_PD2, SKR_LINUX_DIRECT16_PD3
    };
    const uint64_t *pages[] = {
        layout->tables.pml4, layout->tables.pdpt, layout->tables.pd[0],
        layout->tables.pd[1], layout->tables.pd[2], layout->tables.pd[3]
    };
    for (size_t i = 0; i < sizeof locations / sizeof locations[0]; ++i) {
        uint8_t page[PAGE_BYTES];
        for (size_t j = 0; j < SKR_LINUX_DIRECT16_PD_ENTRIES; ++j)
            skr_linux_direct16_store_le64(page + j * 8, pages[i][j]);
        if (!populate(p, locations[i], page, sizeof page)) return 0;
    }
    uint8_t gdt[32] = {0};
    skr_linux_direct16_store_le64(gdt + 16, UINT64_C(0x00af9b000000ffff));
    skr_linux_direct16_store_le64(gdt + 24, UINT64_C(0x00cf93000000ffff));
    return populate(p, SKR_LINUX_DIRECT16_GDT, gdt, sizeof gdt) &&
           populate(p, SKR_LINUX_DIRECT16_BOOT_PARAMS, params, sizeof params) &&
           populate(p, SKR_LINUX_DIRECT16_COMMAND_LINE, cmdline, command_size) &&
           populate(p, SKR_LINUX_DIRECT16_KERNEL_BASE,
                    inputs->kernel + info->protected_offset, info->protected_size) &&
           populate(p, layout->initrd_address, inputs->initramfs, inputs->initramfs_size);
}

int replay_profile16_prepare(ReplayProfile16 *p, SkrMachine *machine,
                             const uint8_t *kernel, size_t kernel_size,
                             const uint8_t *initrd, size_t initrd_size,
                             unsigned ram_mib, const char *cmdline) {
    if (!p || p->reservations[0] || !machine || machine->region_count ||
        !kernel || !kernel_size || !initrd || !initrd_size || !cmdline ||
        (ram_mib != 1536 && ram_mib != 3072) || sizeof(size_t) < 8) {
        errno = EINVAL;
        return 0;
    }
    size_t command_length = strnlen(cmdline, PAGE_BYTES);
    if (command_length == PAGE_BYTES || kernel_size > BANK_BYTES || initrd_size > BANK_BYTES) {
        errno = E2BIG;
        return 0;
    }
    SkrLinuxBzImage info;
    if (skr_linux_bzimage_inspect_header(kernel, kernel_size, kernel_size, &info)
            != SKR_LINUX_BZIMAGE_OK) {
        errno = ENOEXEC;
        return 0;
    }
    const size_t staging_size = SKR_LINUX_DIRECT16_RUNTIME_BYTES +
                                round_up(kernel_size) + round_up(initrd_size);
    void *staging;
    uint8_t *runtime = reserve(staging_size, &staging);
    if (!runtime) return 0;
    uint8_t *image = runtime + SKR_LINUX_DIRECT16_RUNTIME_BYTES;
    uint8_t *ramdisk = image + round_up(kernel_size);
    memcpy(image, kernel, kernel_size);
    memcpy(ramdisk, initrd, initrd_size);
    SkrLinuxDirect16Inputs inputs = {
        .kernel = image, .kernel_size = kernel_size,
        .kernel_reservation_size = round_up(kernel_size),
        .initramfs = ramdisk, .initramfs_size = initrd_size,
        .initramfs_reservation_size = round_up(initrd_size),
        .ram_count = ram_mib / BANK_MIB, .lease_generation = 1,
        .generation = SKR_LINUX_DIRECT16_GENERATION
    };
    /* Fresh anonymous pages are zeroed on demand. Never eagerly zero 3 GiB. */
    int ok = build_layout(p, runtime, inputs, staging_size) &&
             populate_boot(p, &inputs, &info, cmdline, command_length + 1) &&
             checked("map", skr_linux_direct16_map_machine(
                 &p->layout, p->backing, p->layout.ram_count, machine));
    int error = errno;
    munmap(staging, staging_size + ALIGNMENT);
    if (!ok) {
        replay_profile16_close(p);
        errno = error;
    }
    return ok;
}
