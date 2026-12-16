/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef _WIN32
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#endif
#include "skrillex/linux_direct16.h"
#include "skrillex/linux_bzimage.h"
#include "../tools/linux/replay_disk.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

enum {
    SETUP_SECTORS = 0x1f1,
    SYSTEM_SIZE = 0x1f4,
    BOOT_FLAG = 0x1fe,
    HEADER_JUMP = 0x200,
    HEADER_MAGIC = 0x202,
    PROTOCOL = 0x206,
    LOAD_FLAGS = 0x211,
    INITRD_ADDRESS_MAX = 0x22c,
    KERNEL_ALIGNMENT = 0x230,
    RELOCATABLE_KERNEL = 0x234,
    MIN_ALIGNMENT = 0x235,
    XLOAD_FLAGS = 0x236,
    PREFERRED_ADDRESS = 0x258,
    INIT_SIZE = 0x260,
    HEADER_END = 0x26c,
    FILE_BYTES = 0x2000,
    PROTECTED_OFFSET = 0x0a00,
    PROTECTED_BYTES = 0x1000,
    ASSET_RESERVATION = SKR_LINUX_DIRECT16_ALIGNMENT
};

#define RUNTIME_BASE UINT64_C(0x80000000)

typedef struct AlignedBuffer {
    uint8_t *raw;
    uint8_t *bytes;
    size_t size;
} AlignedBuffer;

typedef struct SparseReservation {
    uint8_t *raw;
    size_t raw_size;
    uint8_t *bytes;
    size_t size;
} SparseReservation;

static AlignedBuffer allocate_aligned(size_t size) {
    assert(size <= SIZE_MAX - SKR_LINUX_DIRECT16_ALIGNMENT);
    uint8_t *raw = malloc(size + SKR_LINUX_DIRECT16_ALIGNMENT);
    assert(raw);
    const uintptr_t address = ((uintptr_t)raw +
        SKR_LINUX_DIRECT16_ALIGNMENT - 1u) &
        ~(uintptr_t)(SKR_LINUX_DIRECT16_ALIGNMENT - 1u);
    return (AlignedBuffer) {
        .raw = raw,
        .bytes = (uint8_t *)address,
        .size = size
    };
}

static void release_aligned(AlignedBuffer *buffer) {
    free(buffer->raw);
    *buffer = (AlignedBuffer){0};
}

static SparseReservation reserve_sparse(size_t size) {
    assert(size <= SIZE_MAX - SKR_LINUX_DIRECT16_ALIGNMENT);
    const size_t raw_size = size + SKR_LINUX_DIRECT16_ALIGNMENT;
#ifdef _WIN32
    void *raw = VirtualAlloc(NULL, raw_size, MEM_RESERVE, PAGE_NOACCESS);
    assert(raw);
#else
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#ifdef MAP_NORESERVE
    flags |= MAP_NORESERVE;
#endif
    void *raw = mmap(NULL, raw_size, PROT_READ | PROT_WRITE, flags, -1, 0);
    assert(raw != MAP_FAILED);
#endif
    const uintptr_t aligned = ((uintptr_t)raw +
        SKR_LINUX_DIRECT16_ALIGNMENT - 1u) &
        ~(uintptr_t)(SKR_LINUX_DIRECT16_ALIGNMENT - 1u);
    assert(!(aligned & (SKR_LINUX_DIRECT16_ALIGNMENT - 1u)) &&
           aligned >= (uintptr_t)raw &&
           size <= raw_size - (size_t)(aligned - (uintptr_t)raw));
    return (SparseReservation){raw, raw_size, (uint8_t *)aligned, size};
}

static void commit_sparse(const SparseReservation *reservation,
                          size_t offset, size_t size) {
    const size_t page = SKR_LINUX_DIRECT16_PAGE_BYTES;
    assert(size && offset <= reservation->size &&
           size <= reservation->size - offset);
    const size_t first = offset & ~(page - 1u);
    const size_t end = (offset + size + page - 1u) & ~(page - 1u);
    assert(end <= reservation->size);
#ifdef _WIN32
    assert(VirtualAlloc(reservation->bytes + first, end - first,
                        MEM_COMMIT, PAGE_READWRITE) ==
           reservation->bytes + first);
#else
    (void)first;
    (void)end;
#endif
}

static void release_sparse(SparseReservation *reservation) {
#ifdef _WIN32
    assert(VirtualFree(reservation->raw, 0, MEM_RELEASE));
#else
    assert(!munmap(reservation->raw, reservation->raw_size));
#endif
    *reservation = (SparseReservation){0};
}

static void put_le(uint8_t *bytes, uint64_t value, unsigned width) {
    for (unsigned index = 0; index < width; ++index) {
        bytes[index] = (uint8_t)value;
        value >>= 8;
    }
}

static void make_image(uint8_t *file, uint32_t init_size,
                       uint32_t initrd_max) {
    memset(file, 0, FILE_BYTES);
    file[SETUP_SECTORS] = 4;
    put_le(file + SYSTEM_SIZE, PROTECTED_BYTES / 16, 4);
    put_le(file + BOOT_FLAG, 0xaa55, 2);
    file[HEADER_JUMP] = 0xeb;
    file[HEADER_JUMP + 1] = HEADER_END - HEADER_MAGIC;
    memcpy(file + HEADER_MAGIC, "HdrS", 4);
    put_le(file + PROTOCOL, 0x020f, 2);
    file[LOAD_FLAGS] = 1;
    put_le(file + INITRD_ADDRESS_MAX, initrd_max, 4);
    put_le(file + KERNEL_ALIGNMENT, SKR_LINUX_DIRECT16_KERNEL_BASE, 4);
    file[RELOCATABLE_KERNEL] = 1;
    file[MIN_ALIGNMENT] = 12;
    put_le(file + XLOAD_FLAGS, 1, 2);
    put_le(file + PREFERRED_ADDRESS, SKR_LINUX_DIRECT16_KERNEL_BASE, 8);
    put_le(file + INIT_SIZE, init_size, 4);
    for (size_t index = 0; index < PROTECTED_BYTES; ++index)
        file[PROTECTED_OFFSET + index] = (uint8_t)(index * 17u + 3u);
}

static void make_vector(SkrLinuxDirect16RamDescriptor *descriptors,
                        size_t count) {
    for (size_t index = 0; index < count; ++index) {
        descriptors[index] = (SkrLinuxDirect16RamDescriptor) {
            .guest_base = (uint64_t)index * UINT64_C(0x20200000),
            .backing_physical = UINT64_C(0x100000000) +
                (uint64_t)index * UINT64_C(0x20000000),
            .bytes = UINT64_C(0x20000000)
        };
    }
}

static SkrLinuxDirect16Inputs make_inputs(
    const AlignedBuffer *kernel, const AlignedBuffer *initramfs,
    SkrLinuxDirect16RamDescriptor *descriptors, size_t count) {
    SkrLinuxDirect16Inputs inputs = {
        .kernel = kernel->bytes,
        .kernel_size = FILE_BYTES,
        .kernel_reservation_size = kernel->size,
        .initramfs = initramfs->bytes,
        .initramfs_size = 0x3001,
        .initramfs_reservation_size = initramfs->size,
        .ram = descriptors,
        .ram_count = count,
        .lease_generation = 19,
        .generation = SKR_LINUX_DIRECT16_GENERATION
    };
    for (unsigned index = 0; index < 8; ++index)
        inputs.lease_digest[index] = UINT32_C(0xabcdef00) + index;
    uint8_t mailbox[SKR_LINUX_DIRECT16_MAILBOX_BYTES] = {0};
    assert(skr_linux_direct16_encode_inputs(
               RUNTIME_BASE, &inputs, mailbox, sizeof mailbox) ==
           SKR_LINUX_DIRECT16_OK);
    inputs.descriptor_crc32c = skr_linux_direct16_load_le32(
        mailbox + SKR_LD16_I_DESCRIPTOR_CRC32C * sizeof(uint32_t));
    inputs.input_crc32c = skr_linux_direct16_load_le32(
        mailbox + SKR_LD16_I_INPUT_CRC32C * sizeof(uint32_t));
    return inputs;
}

static uint64_t pde(const SkrLinuxDirect16Layout *layout, uint64_t address) {
    const uint64_t block = address / SKR_LINUX_DIRECT16_ALIGNMENT;
    return layout->tables.pd[block / SKR_LINUX_DIRECT16_PD_ENTRIES]
                            [block % SKR_LINUX_DIRECT16_PD_ENTRIES];
}

static void verify_1_5_gib(const SkrLinuxDirect16Inputs *inputs) {
    SkrLinuxDirect16Layout layout;
    assert(skr_linux_direct16_build_layout(
               RUNTIME_BASE, inputs, NULL, 0, &layout) ==
           SKR_LINUX_DIRECT16_OK);
    assert(layout.ram_count == 3);
    assert(layout.total_usable_bytes == UINT64_C(0x60000000));
    assert(layout.guest_end == UINT64_C(0x60400000));
    assert(layout.boot_required_end == UINT64_C(0x04c00000));
    assert(layout.installer_capable && !layout.target_3gib);
    assert(layout.initrd_address == UINT32_C(0x603fc000));
    assert(layout.initrd_size == inputs->initramfs_size);
    assert(layout.e820_count == 7);
    assert(layout.e820[0].address == 0 &&
           layout.e820[0].size == UINT64_C(0xa0000) &&
           layout.e820[0].type == SKR_LINUX_DIRECT16_E820_RAM);
    assert(layout.e820[1].address == UINT64_C(0xa0000) &&
           layout.e820[1].size == UINT64_C(0x60000) &&
           layout.e820[1].type == SKR_LINUX_DIRECT16_E820_RESERVED);
    assert(layout.e820[2].address == UINT64_C(0x100000) &&
           layout.e820[2].size == UINT64_C(0x1ff00000));
    assert(layout.e820[3].address == UINT64_C(0x20000000) &&
           layout.e820[3].size == SKR_LINUX_DIRECT16_ALIGNMENT &&
           layout.e820[3].type == SKR_LINUX_DIRECT16_E820_RESERVED);
    assert(layout.tables.pml4[0] ==
           (SKR_LINUX_DIRECT16_PDPT | UINT64_C(3)));
    assert(layout.tables.pdpt[0] ==
           (SKR_LINUX_DIRECT16_PD0 | UINT64_C(3)));
    assert(pde(&layout, UINT64_C(0x1fe00000)) ==
           UINT64_C(0x1fe00083));
    assert(pde(&layout, UINT64_C(0x20000000)) == 0);
    assert(pde(&layout, UINT64_C(0x20200000)) ==
           UINT64_C(0x20200083));
    assert(pde(&layout, UINT64_C(0x40200000)) == 0);
    assert(pde(&layout, UINT64_C(0x40400000)) ==
           UINT64_C(0x40400083));
}

static void verify_3_gib(const AlignedBuffer *kernel,
                         const AlignedBuffer *initramfs) {
    SkrLinuxDirect16RamDescriptor descriptors[6];
    make_vector(descriptors, 6);
    const SkrLinuxDirect16Inputs inputs = make_inputs(
        kernel, initramfs, descriptors, 6);
    SkrLinuxDirect16Layout layout;
    assert(skr_linux_direct16_build_layout(
               RUNTIME_BASE, &inputs, NULL, 0, &layout) ==
           SKR_LINUX_DIRECT16_OK);
    assert(layout.total_usable_bytes == UINT64_C(0xc0000000));
    assert(layout.guest_end == UINT64_C(0xc0a00000));
    assert(layout.installer_capable && layout.target_3gib);
    assert(layout.e820_count == 13);
    assert(layout.initrd_address == UINT32_C(0xc09fc000));
    assert(pde(&layout, UINT64_C(0x00000000)) == UINT64_C(0x83));
    assert(pde(&layout, UINT64_C(0x40000000)) ==
           UINT64_C(0x40000083));
    assert(pde(&layout, UINT64_C(0x80000000)) ==
           UINT64_C(0x80000083));
    assert(pde(&layout, UINT64_C(0xc0000000)) ==
           UINT64_C(0xc0000083));
    for (unsigned index = 0; index < 5; ++index) {
        const uint64_t hole = UINT64_C(0x20000000) +
            (uint64_t)index * UINT64_C(0x20200000);
        assert(pde(&layout, hole) == 0);
    }
}

static void verify_dynamic_boot_and_initrd(
    AlignedBuffer *kernel, SkrLinuxDirect16Inputs *inputs) {
    SkrLinuxDirect16Layout layout;
    make_image(kernel->bytes, UINT32_C(0x04100001), UINT32_MAX);
    assert(skr_linux_direct16_build_layout(
               RUNTIME_BASE, inputs, NULL, 0, &layout) ==
           SKR_LINUX_DIRECT16_OK);
    assert(layout.boot_required_end == UINT64_C(0x05200000));

    make_image(kernel->bytes, UINT32_C(0x03be2000), UINT32_C(0x1fffffff));
    assert(skr_linux_direct16_build_layout(
               RUNTIME_BASE, inputs, NULL, 0, &layout) ==
           SKR_LINUX_DIRECT16_OK);
    assert(layout.initrd_address == UINT32_C(0x1fffc000));

    make_image(kernel->bytes, UINT32_C(0x03be2000), UINT32_C(0x403fffff));
    assert(skr_linux_direct16_build_layout(
               RUNTIME_BASE, inputs, NULL, 0, &layout) ==
           SKR_LINUX_DIRECT16_OK);
    assert(layout.initrd_address == UINT32_C(0x401fc000));
    make_image(kernel->bytes, UINT32_C(0x03be2000), UINT32_MAX);
}

static void expect_layout_failure(const SkrLinuxDirect16Inputs *inputs,
                                  const SkrLinuxDirect16PhysicalRange *ranges,
                                  size_t range_count) {
    SkrLinuxDirect16Layout layout;
    SkrLinuxDirect16Layout before;
    memset(&layout, 0xa5, sizeof layout);
    memcpy(&before, &layout, sizeof before);
    assert(skr_linux_direct16_build_layout(
               RUNTIME_BASE, inputs, ranges, range_count, &layout) !=
           SKR_LINUX_DIRECT16_OK);
    assert(!memcmp(&layout, &before, sizeof layout));
}

static void verify_layout_refusals(
    AlignedBuffer *kernel, const AlignedBuffer *initramfs) {
    SkrLinuxDirect16RamDescriptor descriptors[3];
    make_vector(descriptors, 3);
    SkrLinuxDirect16Inputs inputs = make_inputs(
        kernel, initramfs, descriptors, 3);

    inputs.input_crc32c ^= 1u;
    expect_layout_failure(&inputs, NULL, 0);
    inputs = make_inputs(kernel, initramfs, descriptors, 3);

    descriptors[1].guest_base = descriptors[0].bytes;
    expect_layout_failure(&inputs, NULL, 0);
    make_vector(descriptors, 3);
    descriptors[1].guest_base++;
    expect_layout_failure(&inputs, NULL, 0);
    make_vector(descriptors, 3);
    descriptors[1].backing_physical = descriptors[0].backing_physical +
        SKR_LINUX_DIRECT16_ALIGNMENT;
    expect_layout_failure(&inputs, NULL, 0);
    make_vector(descriptors, 3);
    descriptors[0].backing_physical = RUNTIME_BASE;
    expect_layout_failure(&inputs, NULL, 0);
    make_vector(descriptors, 3);
    descriptors[2].bytes = SKR_LINUX_DIRECT16_ALIGNMENT;
    expect_layout_failure(&inputs, NULL, 0);
    make_vector(descriptors, 3);
    descriptors[2].guest_base = UINT64_C(0xe0000000);
    expect_layout_failure(&inputs, NULL, 0);
    make_vector(descriptors, 3);
    descriptors[2].guest_base = UINT64_C(0x100000000);
    expect_layout_failure(&inputs, NULL, 0);
    make_vector(descriptors, 3);

    const SkrLinuxDirect16PhysicalRange exclusion = {
        .base = descriptors[1].backing_physical +
            SKR_LINUX_DIRECT16_ALIGNMENT,
        .bytes = SKR_LINUX_DIRECT16_ALIGNMENT
    };
    expect_layout_failure(&inputs, &exclusion, 1);

    inputs.lease_generation = 0;
    expect_layout_failure(&inputs, NULL, 0);
    inputs = make_inputs(kernel, initramfs, descriptors, 3);
    memset(inputs.lease_digest, 0, sizeof inputs.lease_digest);
    expect_layout_failure(&inputs, NULL, 0);
    inputs = make_inputs(kernel, initramfs, descriptors, 3);

    make_image(kernel->bytes, UINT32_C(0x21000000), UINT32_MAX);
    expect_layout_failure(&inputs, NULL, 0);
    make_image(kernel->bytes, UINT32_C(0x03be2000), UINT32_MAX);
    kernel->bytes[HEADER_MAGIC] = 'X';
    expect_layout_failure(&inputs, NULL, 0);
    make_image(kernel->bytes, UINT32_C(0x03be2000), UINT32_MAX);
}

static void verify_max_descriptors(const AlignedBuffer *kernel,
                                   const AlignedBuffer *initramfs) {
    SkrLinuxDirect16RamDescriptor descriptors[
        SKR_LINUX_DIRECT16_MAX_DESCRIPTORS];
    const uint64_t bytes = UINT64_C(0x06000000);
    uint64_t guest = 0;
    uint64_t physical = UINT64_C(0x100000000);
    for (size_t index = 0; index < SKR_LINUX_DIRECT16_MAX_DESCRIPTORS;
         ++index) {
        descriptors[index] = (SkrLinuxDirect16RamDescriptor) {
            .guest_base = guest,
            .backing_physical = physical,
            .bytes = bytes
        };
        guest += bytes + SKR_LINUX_DIRECT16_ALIGNMENT;
        physical += bytes;
    }
    const SkrLinuxDirect16Inputs inputs = make_inputs(
        kernel, initramfs, descriptors,
        SKR_LINUX_DIRECT16_MAX_DESCRIPTORS);
    SkrLinuxDirect16Layout layout;
    assert(skr_linux_direct16_build_layout(
               RUNTIME_BASE, &inputs, NULL, 0, &layout) ==
           SKR_LINUX_DIRECT16_OK);
    assert(layout.ram_count == SKR_LINUX_DIRECT16_MAX_DESCRIPTORS);
    assert(layout.e820_count == SKR_LINUX_DIRECT16_E820_MAX_ENTRIES);
    for (size_t index = 0; index + 1 < layout.ram_count; ++index)
        assert(pde(&layout, layout.ram[index].guest_base +
                             layout.ram[index].bytes) == 0);
}

static void verify_backing_views(void) {
    AlignedBuffer first = allocate_aligned(SKR_LINUX_DIRECT16_ALIGNMENT);
    AlignedBuffer second = allocate_aligned(SKR_LINUX_DIRECT16_ALIGNMENT);
    memset(first.bytes, 0x11, first.size);
    memset(second.bytes, 0x22, second.size);
    SkrLinuxDirect16Layout layout = {0};
    layout.ram_count = 2;
    layout.ram[0] = (SkrLinuxDirect16RamDescriptor) {
        .guest_base = 0,
        .backing_physical = UINT64_C(0x100000000),
        .bytes = SKR_LINUX_DIRECT16_ALIGNMENT
    };
    layout.ram[1] = (SkrLinuxDirect16RamDescriptor) {
        .guest_base = UINT64_C(0x00400000),
        .backing_physical = UINT64_C(0x100200000),
        .bytes = SKR_LINUX_DIRECT16_ALIGNMENT
    };
    layout.total_usable_bytes = UINT64_C(0x00400000);
    layout.guest_end = UINT64_C(0x00600000);
    SkrLinuxDirect16BackingView backing[2] = {
        {layout.ram[0].backing_physical, first.bytes, first.size},
        {layout.ram[1].backing_physical, second.bytes, second.size}
    };

    SkrMachine machine;
    assert(skr_linux_direct16_map_machine(
               &layout, backing, 2, &machine) == SKR_LINUX_DIRECT16_OK);
    assert(machine.region_count == 2);
    assert(machine.regions[0].base == 0 &&
           machine.regions[0].ram == first.bytes);
    assert(machine.regions[1].base == UINT64_C(0x00400000) &&
           machine.regions[1].ram == second.bytes);

    const uint8_t pattern[] = {0xde, 0xad, 0xbe, 0xef};
    assert(skr_linux_direct16_scatter_write(
               &layout, backing, 2, UINT64_C(0x001ffffc),
               pattern, sizeof pattern) == SKR_LINUX_DIRECT16_OK);
    uint8_t observed[sizeof pattern] = {0};
    assert(skr_linux_direct16_scatter_read(
               &layout, backing, 2, UINT64_C(0x001ffffc),
               observed, sizeof observed) == SKR_LINUX_DIRECT16_OK);
    assert(!memcmp(pattern, observed, sizeof pattern));

    uint8_t unchanged[2] = {0xa5, 0x5a};
    const uint8_t before[2] = {0xa5, 0x5a};
    const uint8_t tail_before = first.bytes[first.size - 1];
    assert(skr_linux_direct16_scatter_read(
               &layout, backing, 2, UINT64_C(0x001fffff),
               unchanged, sizeof unchanged) == SKR_LINUX_DIRECT16_RANGE);
    assert(!memcmp(unchanged, before, sizeof before));
    assert(skr_linux_direct16_scatter_write(
               &layout, backing, 2, UINT64_C(0x001fffff),
               pattern, 2) == SKR_LINUX_DIRECT16_RANGE);
    assert(first.bytes[first.size - 1] == tail_before);

    assert(skr_linux_direct16_scatter_write(
               &layout, backing, 2, UINT64_C(0x00400000),
               pattern, sizeof pattern) == SKR_LINUX_DIRECT16_OK);
    assert(!memcmp(second.bytes, pattern, sizeof pattern));
    assert(skr_linux_direct16_scatter_zero(
               &layout, backing, 2) == SKR_LINUX_DIRECT16_OK);
    assert(first.bytes[0] == 0 && first.bytes[first.size - 1] == 0);
    assert(second.bytes[0] == 0 && second.bytes[second.size - 1] == 0);

    SkrLinuxDirect16BackingView invalid[2] = {backing[0], backing[1]};
    invalid[1].backing_physical += SKR_LINUX_DIRECT16_ALIGNMENT;
    SkrMachine refused;
    SkrMachine refused_before;
    memset(&refused, 0xa5, sizeof refused);
    memcpy(&refused_before, &refused, sizeof refused);
    assert(skr_linux_direct16_map_machine(
               &layout, invalid, 2, &refused) != SKR_LINUX_DIRECT16_OK);
    assert(!memcmp(&refused, &refused_before, sizeof refused));

    SkrLinuxDirect16Layout adjacent = layout;
    adjacent.ram[1].guest_base = SKR_LINUX_DIRECT16_ALIGNMENT;
    adjacent.guest_end = UINT64_C(0x00400000);
    assert(skr_linux_direct16_map_machine(
               &adjacent, backing, 2, &refused) != SKR_LINUX_DIRECT16_OK);
    assert(!memcmp(&refused, &refused_before, sizeof refused));

    release_aligned(&second);
    release_aligned(&first);
}

static void commit_guest_range(const SkrLinuxDirect16Layout *layout,
                               const SparseReservation *reservations,
                               uint64_t address, size_t size) {
    assert(size <= UINT64_MAX - address);
    const uint64_t end = address + size;
    for (size_t index = 0; index < layout->ram_count; ++index) {
        const uint64_t descriptor_end = layout->ram[index].guest_base +
            layout->ram[index].bytes;
        if (address >= layout->ram[index].guest_base && end <= descriptor_end) {
            const uint64_t offset = address - layout->ram[index].guest_base;
            assert(offset <= SIZE_MAX);
            commit_sparse(&reservations[index], (size_t)offset, size);
            return;
        }
    }
    assert(!"guest range must fit one sparse descriptor");
}

/* Only touch the first and last already committed guest pages. The ring
 * lives in the first RAM descriptor and receives data in the final one. */
static void verify_virtio_aperture(const SkrLinuxDirect16Layout *layout,
                                   SkrMachine *machine) {
    const uint64_t base = REPLAY_DISK_BASE;
    assert(base == UINT64_C(0xf0000000) && layout->guest_end <= base);
    assert(!pde(layout, base)); /* Linux owns subsequent device mappings. */
    for (size_t i = 0; i < layout->e820_count; ++i)
        assert(layout->e820[i].address + layout->e820[i].size <= base);

    uint8_t image[SKR_VIRTIO_BLOCK_SECTOR_SIZE];
    for (size_t i = 0; i < sizeof image; ++i) image[i] = (uint8_t)(i * 17 + 11);
    SkrVirtioBlock block;
    SkrVirtioMmio transport = {0};
    assert(skr_virtio_block_init(&block, image, sizeof image));
    assert(skr_virtio_mmio_map(&transport, machine, base, &block) == SKR_MACHINE_OK);
    assert(machine->region_count == layout->ram_count + 1);
    uint64_t value;
    assert(skr_machine_read_le(machine, base, 4, &value) == SKR_MACHINE_OK &&
           value == SKR_VIRTIO_MMIO_MAGIC);
    assert(skr_machine_read_le(machine, base + SKR_VIRTIO_MMIO_BYTES, 4, &value)
           == SKR_MACHINE_UNMAPPED);
    const uint8_t *span;
    assert(skr_machine_ram_span(machine, base, 4, SKR_MACHINE_READ, &span)
           == SKR_MACHINE_NOT_RAM);

    enum { DESC = 0x100, AVAIL = 0x200, USED = 0x300, HEADER = 0x400 };
    const uint64_t output = layout->guest_end - 1024;
    const uint32_t setup[][2] = {
        {0x70, 1}, {0x70, 3}, {0x24, 1}, {0x20, 1}, {0x24, 0},
        {0x20, SKR_VIRTIO_BLOCK_F_RO}, {0x70, 11}, {0x38, 8},
        {0x80, DESC}, {0x90, AVAIL}, {0xa0, USED}, {0x44, 1}, {0x70, 15}
    };
    for (size_t i = 0; i < sizeof setup / sizeof setup[0]; ++i)
        assert(skr_machine_write_le(machine, base + setup[i][0], 4, setup[i][1])
               == SKR_MACHINE_OK);
    /* IN at sector 0. The writable descriptor includes the status byte. */
    uint8_t request[16] = {0}, descriptors[32] = {0};
    put_le(descriptors, HEADER, 8);
    put_le(descriptors + 8, sizeof request, 4);
    put_le(descriptors + 12, 1, 2);
    put_le(descriptors + 14, 1, 2);
    put_le(descriptors + 16, output, 8);
    put_le(descriptors + 24, sizeof image + 1, 4);
    put_le(descriptors + 28, 2, 2);
    assert(skr_machine_write(machine, DESC, descriptors, sizeof descriptors) == SKR_MACHINE_OK);
    assert(skr_machine_write(machine, HEADER, request, sizeof request) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(machine, output + sizeof image, 1, 0xff) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(machine, AVAIL, 8, 1u << 16) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(machine, base + 0x50, 4, 0) == SKR_MACHINE_OK);
    assert(skr_virtio_mmio_irq_pending(&transport));
    assert(skr_machine_read_le(machine, USED + 8, 4, &value) == SKR_MACHINE_OK &&
           value == sizeof image + 1);
    assert(skr_machine_ram_span(machine, output, sizeof image + 1, SKR_MACHINE_READ, &span)
           == SKR_MACHINE_OK);
    assert(!memcmp(span, image, sizeof image) && !span[sizeof image]);
    assert(skr_machine_write_le(machine, base + 0x64, 4, 1) == SKR_MACHINE_OK);
    assert(!skr_virtio_mmio_irq_pending(&transport));
}

static void verify_sparse_vector(const AlignedBuffer *kernel,
                                 const AlignedBuffer *initramfs,
                                 size_t descriptor_count) {
    assert(descriptor_count == 3 || descriptor_count == 6);
    SkrLinuxDirect16RamDescriptor descriptors[
        SKR_LINUX_DIRECT16_MAX_DESCRIPTORS];
    make_vector(descriptors, descriptor_count);
    const SkrLinuxDirect16Inputs inputs = make_inputs(
        kernel, initramfs, descriptors, descriptor_count);
    SkrLinuxDirect16Layout layout;
    assert(skr_linux_direct16_build_layout(
               RUNTIME_BASE, &inputs, NULL, 0, &layout) ==
           SKR_LINUX_DIRECT16_OK);

    SparseReservation reservations[SKR_LINUX_DIRECT16_MAX_DESCRIPTORS] = {{0}};
    SkrLinuxDirect16BackingView backing[
        SKR_LINUX_DIRECT16_MAX_DESCRIPTORS] = {{0}};
    for (size_t index = 0; index < descriptor_count; ++index) {
        reservations[index] = reserve_sparse((size_t)descriptors[index].bytes);
        assert(!((uintptr_t)reservations[index].bytes &
                 (SKR_LINUX_DIRECT16_ALIGNMENT - 1u)));
        commit_sparse(&reservations[index], 0,
                      SKR_LINUX_DIRECT16_PAGE_BYTES);
        commit_sparse(&reservations[index], reservations[index].size -
                          SKR_LINUX_DIRECT16_PAGE_BYTES,
                      SKR_LINUX_DIRECT16_PAGE_BYTES);
        backing[index] = (SkrLinuxDirect16BackingView) {
            .backing_physical = descriptors[index].backing_physical,
            .bytes = reservations[index].bytes,
            .size = reservations[index].size
        };
    }

    SkrMachine machine;
    assert(skr_linux_direct16_map_machine(
               &layout, backing, descriptor_count, &machine) ==
           SKR_LINUX_DIRECT16_OK);
    assert(machine.region_count == descriptor_count);
    uint8_t expected[64];
    uint8_t observed[64];
    for (size_t byte = 0; byte < sizeof expected; ++byte)
        expected[byte] = (uint8_t)(byte ^ descriptor_count);
    for (size_t index = 0; index < descriptor_count; ++index) {
        const uint64_t first = descriptors[index].guest_base;
        const uint64_t last = first + descriptors[index].bytes -
            sizeof expected;
        assert(skr_linux_direct16_scatter_write(
                   &layout, backing, descriptor_count, first,
                   expected, sizeof expected) == SKR_LINUX_DIRECT16_OK);
        assert(skr_linux_direct16_scatter_write(
                   &layout, backing, descriptor_count, last,
                   expected, sizeof expected) == SKR_LINUX_DIRECT16_OK);
        memset(observed, 0, sizeof observed);
        assert(skr_linux_direct16_scatter_read(
                   &layout, backing, descriptor_count, first,
                   observed, sizeof observed) == SKR_LINUX_DIRECT16_OK);
        assert(!memcmp(expected, observed, sizeof expected));
        memset(observed, 0, sizeof observed);
        assert(skr_linux_direct16_scatter_read(
                   &layout, backing, descriptor_count, last,
                   observed, sizeof observed) == SKR_LINUX_DIRECT16_OK);
        assert(!memcmp(expected, observed, sizeof expected));
    }

    static const uint32_t table_addresses[] = {
        SKR_LINUX_DIRECT16_PML4, SKR_LINUX_DIRECT16_PDPT,
        SKR_LINUX_DIRECT16_PD0, SKR_LINUX_DIRECT16_PD1,
        SKR_LINUX_DIRECT16_PD2, SKR_LINUX_DIRECT16_PD3
    };
    const uint64_t *table_pages[] = {
        layout.tables.pml4, layout.tables.pdpt,
        layout.tables.pd[0], layout.tables.pd[1],
        layout.tables.pd[2], layout.tables.pd[3]
    };
    for (size_t index = 0;
         index < sizeof table_addresses / sizeof table_addresses[0]; ++index) {
        commit_guest_range(&layout, reservations, table_addresses[index],
                           SKR_LINUX_DIRECT16_PAGE_BYTES);
        assert(skr_linux_direct16_scatter_write(
                   &layout, backing, descriptor_count, table_addresses[index],
                   table_pages[index], SKR_LINUX_DIRECT16_PAGE_BYTES) ==
               SKR_LINUX_DIRECT16_OK);
        uint64_t observed_table[SKR_LINUX_DIRECT16_PD_ENTRIES];
        assert(skr_linux_direct16_scatter_read(
                   &layout, backing, descriptor_count, table_addresses[index],
                   observed_table, sizeof observed_table) ==
               SKR_LINUX_DIRECT16_OK);
        assert(!memcmp(observed_table, table_pages[index],
                       sizeof observed_table));
    }

    SkrLinuxBzImage image;
    assert(skr_linux_bzimage_inspect_header(
               inputs.kernel, inputs.kernel_size, inputs.kernel_size,
               &image) == SKR_LINUX_BZIMAGE_OK);
    assert(image.protected_offset == PROTECTED_OFFSET &&
           image.protected_size == PROTECTED_BYTES);
    commit_guest_range(&layout, reservations,
                       SKR_LINUX_DIRECT16_KERNEL_BASE,
                       image.protected_size);
    commit_guest_range(&layout, reservations, layout.initrd_address,
                       inputs.initramfs_size);
    assert(skr_linux_direct16_scatter_write(
               &layout, backing, descriptor_count,
               SKR_LINUX_DIRECT16_KERNEL_BASE,
               inputs.kernel + image.protected_offset,
               image.protected_size) == SKR_LINUX_DIRECT16_OK);
    assert(skr_linux_direct16_scatter_write(
               &layout, backing, descriptor_count, layout.initrd_address,
               inputs.initramfs, inputs.initramfs_size) ==
           SKR_LINUX_DIRECT16_OK);
    uint8_t kernel_copy[PROTECTED_BYTES];
    assert(skr_linux_direct16_scatter_read(
               &layout, backing, descriptor_count,
               SKR_LINUX_DIRECT16_KERNEL_BASE, kernel_copy,
               sizeof kernel_copy) == SKR_LINUX_DIRECT16_OK);
    assert(!memcmp(kernel_copy, inputs.kernel + image.protected_offset,
                   sizeof kernel_copy));
    uint8_t initramfs_copy[0x3001];
    assert(skr_linux_direct16_scatter_read(
               &layout, backing, descriptor_count, layout.initrd_address,
               initramfs_copy, sizeof initramfs_copy) ==
           SKR_LINUX_DIRECT16_OK);
    assert(!memcmp(initramfs_copy, inputs.initramfs,
                   sizeof initramfs_copy));

    SkrLinuxE820Entry e820[SKR_LINUX_DIRECT16_E820_MAX_ENTRIES];
    for (size_t index = 0; index < layout.e820_count; ++index) {
        e820[index] = (SkrLinuxE820Entry) {
            .address = layout.e820[index].address,
            .size = layout.e820[index].size,
            .type = layout.e820[index].type
        };
    }
    const SkrLinuxBzImageOptions options = {
        .initrd_address = layout.initrd_address,
        .initrd_size = layout.initrd_size
    };
    uint8_t boot_params[SKR_LINUX_BOOT_PARAMS_BYTES];
    assert(skr_linux_bzimage_build_zero_page_options(
               inputs.kernel, inputs.kernel_size, inputs.kernel_size,
               e820, layout.e820_count, &options, boot_params) ==
           SKR_LINUX_BZIMAGE_OK);
    commit_guest_range(&layout, reservations,
                       SKR_LINUX_DIRECT16_BOOT_PARAMS,
                       sizeof boot_params);
    assert(skr_linux_direct16_scatter_write(
               &layout, backing, descriptor_count,
               SKR_LINUX_DIRECT16_BOOT_PARAMS, boot_params,
               sizeof boot_params) == SKR_LINUX_DIRECT16_OK);
    uint8_t observed_boot_params[SKR_LINUX_BOOT_PARAMS_BYTES];
    assert(skr_linux_direct16_scatter_read(
               &layout, backing, descriptor_count,
               SKR_LINUX_DIRECT16_BOOT_PARAMS, observed_boot_params,
               sizeof observed_boot_params) == SKR_LINUX_DIRECT16_OK);
    assert(!memcmp(observed_boot_params, boot_params,
                   sizeof observed_boot_params));

    /* Last machine operation: the borrowed VirtIO transport is scoped to this call. */
    verify_virtio_aperture(&layout, &machine);
    for (size_t index = descriptor_count; index-- > 0;)
        release_sparse(&reservations[index]);
}

int main(int argc, char **argv) {
    assert(argc == 1 || (argc == 2 && !strcmp(argv[1], "--large")));
    AlignedBuffer kernel = allocate_aligned(ASSET_RESERVATION);
    AlignedBuffer initramfs = allocate_aligned(ASSET_RESERVATION);
    make_image(kernel.bytes, UINT32_C(0x03be2000), UINT32_MAX);
    memset(initramfs.bytes, 0x69, initramfs.size);

    SkrLinuxDirect16RamDescriptor descriptors[3];
    make_vector(descriptors, 3);
    SkrLinuxDirect16Inputs inputs = make_inputs(
        &kernel, &initramfs, descriptors, 3);
    verify_1_5_gib(&inputs);
    verify_3_gib(&kernel, &initramfs);
    verify_dynamic_boot_and_initrd(&kernel, &inputs);
    verify_layout_refusals(&kernel, &initramfs);
    verify_max_descriptors(&kernel, &initramfs);
    verify_backing_views();
    if (argc == 2) {
        verify_sparse_vector(&kernel, &initramfs, 3);
        verify_sparse_vector(&kernel, &initramfs, 6);
        puts("profile16 sparse 1.5/3 GiB first/last-page IO and VirtIO-MMIO DMA: PASS");
    }

    release_aligned(&initramfs);
    release_aligned(&kernel);
    puts("profile16 1.5/3 GiB scatter layout, E820 and four-PD plan: PASS");
    return 0;
}
