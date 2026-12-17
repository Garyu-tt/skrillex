/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct16.h"
#include "skrillex/linux_bzimage.h"

#include <limits.h>
#include <string.h>

enum {
    INITRD_ADDRESS_MAX_OFFSET = 0x22c,
    LOW_RAM_END = 0x000a0000,
    BIOS_RESERVED_END = 0x00100000
};

static int range_end(uint64_t base, uint64_t bytes, uint64_t *end) {
    if (!bytes || bytes > UINT64_MAX - base) return 0;
    *end = base + bytes;
    return 1;
}

static int ranges_overlap(uint64_t a, uint64_t a_end,
                          uint64_t b, uint64_t b_end) {
    return a < b_end && b < a_end;
}

static int aligned(uint64_t value, uint64_t alignment) {
    return !(value & (alignment - 1u));
}

static int digest_nonzero(const uint32_t digest[8]) {
    uint32_t combined = 0;
    for (unsigned index = 0; index < 8; ++index) combined |= digest[index];
    return combined != 0;
}

static uint64_t minimum_u64(uint64_t left, uint64_t right) {
    return left < right ? left : right;
}

static uint64_t maximum_u64(uint64_t left, uint64_t right) {
    return left > right ? left : right;
}

static int append_e820(SkrLinuxDirect16Layout *layout, uint64_t address,
                       uint64_t size, uint32_t type) {
    if (!size || layout->e820_count >= SKR_LINUX_DIRECT16_E820_MAX_ENTRIES)
        return 0;
    layout->e820[layout->e820_count++] = (SkrLinuxDirect16E820Entry) {
        .address = address,
        .size = size,
        .type = type
    };
    return 1;
}

static SkrLinuxDirect16Status validate_layout_contract(
    uintptr_t runtime, const SkrLinuxDirect16Inputs *inputs,
    const SkrLinuxDirect16PhysicalRange *exclusions, size_t exclusion_count,
    uint64_t *total_usable, uint64_t *guest_end) {
    if (!runtime || !inputs || !inputs->kernel || !inputs->initramfs ||
        !inputs->ram || !inputs->ram_count ||
        inputs->ram_count > SKR_LINUX_DIRECT16_MAX_DESCRIPTORS ||
        (exclusion_count && !exclusions) ||
        exclusion_count > SKR_LINUX_DIRECT16_MAX_PHYSICAL_EXCLUSIONS)
        return SKR_LINUX_DIRECT16_INVALID_ARGUMENT;
    if (!aligned(runtime, SKR_LINUX_DIRECT16_ALIGNMENT))
        return SKR_LINUX_DIRECT16_UNALIGNED;
    if (inputs->generation != SKR_LINUX_DIRECT16_GENERATION || inputs->flags ||
        !inputs->lease_generation || !digest_nonzero(inputs->lease_digest) ||
        !inputs->kernel_size || !inputs->initramfs_size ||
        inputs->kernel_size > inputs->kernel_reservation_size ||
        inputs->initramfs_size > inputs->initramfs_reservation_size)
        return SKR_LINUX_DIRECT16_INVALID_CONTRACT;

    const uint64_t kernel = (uintptr_t)inputs->kernel;
    const uint64_t initramfs = (uintptr_t)inputs->initramfs;
    uint64_t runtime_end;
    if (runtime > UINTPTR_MAX - SKR_LINUX_DIRECT16_RUNTIME_BYTES ||
        !range_end(runtime, SKR_LINUX_DIRECT16_RUNTIME_BYTES, &runtime_end))
        return SKR_LINUX_DIRECT16_RANGE;
    if (!aligned(kernel, SKR_LINUX_DIRECT16_ALIGNMENT) ||
        !aligned(initramfs, SKR_LINUX_DIRECT16_ALIGNMENT) ||
        !aligned(inputs->kernel_reservation_size,
                 SKR_LINUX_DIRECT16_ALIGNMENT) ||
        !aligned(inputs->initramfs_reservation_size,
                 SKR_LINUX_DIRECT16_ALIGNMENT))
        return SKR_LINUX_DIRECT16_UNALIGNED;
    if (inputs->kernel_reservation_size > UINTPTR_MAX - kernel ||
        inputs->initramfs_reservation_size > UINTPTR_MAX - initramfs)
        return SKR_LINUX_DIRECT16_RANGE;
    uint64_t kernel_end;
    uint64_t initramfs_end;
    if (!range_end(kernel, inputs->kernel_reservation_size, &kernel_end) ||
        !range_end(initramfs, inputs->initramfs_reservation_size,
                   &initramfs_end))
        return SKR_LINUX_DIRECT16_RANGE;
    if (ranges_overlap(kernel, kernel_end, initramfs, initramfs_end) ||
        ranges_overlap(runtime, runtime_end, kernel, kernel_end) ||
        ranges_overlap(runtime, runtime_end, initramfs, initramfs_end))
        return SKR_LINUX_DIRECT16_OVERLAP;

    const uint64_t storage = (uintptr_t)inputs->storage_service;
    uint64_t storage_end = 0;
    const int has_storage = storage || inputs->storage_service_reservation_size ||
        inputs->storage_generation;
    if (has_storage) {
        if (!storage || !inputs->storage_service_reservation_size ||
            !inputs->storage_generation ||
            inputs->storage_service_reservation_size <
                SKR_LINUX_DIRECT16_ALIGNMENT)
            return SKR_LINUX_DIRECT16_INVALID_CONTRACT;
        if (!aligned(storage, SKR_LINUX_DIRECT16_ALIGNMENT) ||
            !aligned(inputs->storage_service_reservation_size,
                     SKR_LINUX_DIRECT16_ALIGNMENT))
            return SKR_LINUX_DIRECT16_UNALIGNED;
        if (inputs->storage_service_reservation_size > UINTPTR_MAX - storage)
            return SKR_LINUX_DIRECT16_RANGE;
        if (!range_end(storage, inputs->storage_service_reservation_size,
                       &storage_end))
            return SKR_LINUX_DIRECT16_RANGE;
        if (ranges_overlap(storage, storage_end, runtime, runtime_end) ||
            ranges_overlap(storage, storage_end, kernel, kernel_end) ||
            ranges_overlap(storage, storage_end, initramfs, initramfs_end))
            return SKR_LINUX_DIRECT16_OVERLAP;
    }

    for (size_t index = 0; index < exclusion_count; ++index) {
        uint64_t end;
        if (!range_end(exclusions[index].base, exclusions[index].bytes, &end))
            return SKR_LINUX_DIRECT16_RANGE;
    }

    uint64_t total = 0;
    uint64_t previous_guest_end = 0;
    for (size_t index = 0; index < inputs->ram_count; ++index) {
        const SkrLinuxDirect16RamDescriptor *descriptor = &inputs->ram[index];
        if (!descriptor->bytes || !descriptor->backing_physical ||
            descriptor->flags || descriptor->reserved)
            return SKR_LINUX_DIRECT16_INVALID_CONTRACT;
        if (!aligned(descriptor->guest_base, SKR_LINUX_DIRECT16_ALIGNMENT) ||
            !aligned(descriptor->backing_physical,
                     SKR_LINUX_DIRECT16_ALIGNMENT) ||
            !aligned(descriptor->bytes, SKR_LINUX_DIRECT16_ALIGNMENT))
            return SKR_LINUX_DIRECT16_UNALIGNED;
        uint64_t this_guest_end;
        uint64_t this_physical_end;
        if (!range_end(descriptor->guest_base, descriptor->bytes,
                       &this_guest_end) ||
            !range_end(descriptor->backing_physical, descriptor->bytes,
                       &this_physical_end))
            return SKR_LINUX_DIRECT16_RANGE;
        if (this_guest_end > SKR_LINUX_DIRECT16_GUEST_ADDRESS_LIMIT ||
            this_guest_end > SKR_LINUX_DIRECT16_GUEST_POLICY_LIMIT ||
            descriptor->bytes > SIZE_MAX)
            return SKR_LINUX_DIRECT16_RANGE;
        if ((!index && descriptor->guest_base) ||
            (index && (descriptor->guest_base < previous_guest_end ||
                       descriptor->guest_base - previous_guest_end <
                           SKR_LINUX_DIRECT16_ALIGNMENT)))
            return index ? SKR_LINUX_DIRECT16_OVERLAP :
                           SKR_LINUX_DIRECT16_INVALID_CONTRACT;
        if (descriptor->bytes > UINT64_MAX - total)
            return SKR_LINUX_DIRECT16_RANGE;
        total += descriptor->bytes;
        previous_guest_end = this_guest_end;

        if (ranges_overlap(descriptor->backing_physical, this_physical_end,
                           runtime, runtime_end) ||
            ranges_overlap(descriptor->backing_physical, this_physical_end,
                           kernel, kernel_end) ||
            ranges_overlap(descriptor->backing_physical, this_physical_end,
                           initramfs, initramfs_end) ||
            (has_storage && ranges_overlap(
                descriptor->backing_physical, this_physical_end,
                storage, storage_end)))
            return SKR_LINUX_DIRECT16_OVERLAP;
        for (size_t excluded = 0; excluded < exclusion_count; ++excluded) {
            const uint64_t excluded_end = exclusions[excluded].base +
                exclusions[excluded].bytes;
            if (ranges_overlap(descriptor->backing_physical,
                               this_physical_end, exclusions[excluded].base,
                               excluded_end))
                return SKR_LINUX_DIRECT16_OVERLAP;
        }
        for (size_t earlier = 0; earlier < index; ++earlier) {
            const uint64_t earlier_end =
                inputs->ram[earlier].backing_physical +
                inputs->ram[earlier].bytes;
            if (ranges_overlap(descriptor->backing_physical,
                               this_physical_end,
                               inputs->ram[earlier].backing_physical,
                               earlier_end))
                return SKR_LINUX_DIRECT16_OVERLAP;
        }
    }
    if (total < SKR_LINUX_DIRECT16_INSTALLER_BYTES)
        return SKR_LINUX_DIRECT16_CAPACITY;
    *total_usable = total;
    *guest_end = previous_guest_end;
    return SKR_LINUX_DIRECT16_OK;
}

static int build_e820(SkrLinuxDirect16Layout *layout) {
    const uint64_t descriptor0_end =
        layout->ram[0].guest_base + layout->ram[0].bytes;
    if (descriptor0_end <= BIOS_RESERVED_END ||
        !append_e820(layout, 0, LOW_RAM_END,
                     SKR_LINUX_DIRECT16_E820_RAM) ||
        !append_e820(layout, LOW_RAM_END,
                     BIOS_RESERVED_END - LOW_RAM_END,
                     SKR_LINUX_DIRECT16_E820_RESERVED) ||
        !append_e820(layout, BIOS_RESERVED_END,
                     descriptor0_end - BIOS_RESERVED_END,
                     SKR_LINUX_DIRECT16_E820_RAM))
        return 0;
    uint64_t previous_end = descriptor0_end;
    for (size_t index = 1; index < layout->ram_count; ++index) {
        const SkrLinuxDirect16RamDescriptor *descriptor = &layout->ram[index];
        if (!append_e820(layout, previous_end,
                         descriptor->guest_base - previous_end,
                         SKR_LINUX_DIRECT16_E820_RESERVED) ||
            !append_e820(layout, descriptor->guest_base, descriptor->bytes,
                         SKR_LINUX_DIRECT16_E820_RAM))
            return 0;
        previous_end = descriptor->guest_base + descriptor->bytes;
    }
    return 1;
}

static void build_page_tables(SkrLinuxDirect16Layout *layout) {
    static const uint32_t pd_addresses[SKR_LINUX_DIRECT16_PD_COUNT] = {
        SKR_LINUX_DIRECT16_PD0, SKR_LINUX_DIRECT16_PD1,
        SKR_LINUX_DIRECT16_PD2, SKR_LINUX_DIRECT16_PD3
    };
    layout->tables.pml4[0] = SKR_LINUX_DIRECT16_PDPT | UINT64_C(3);
    for (unsigned index = 0; index < SKR_LINUX_DIRECT16_PD_COUNT; ++index)
        layout->tables.pdpt[index] = pd_addresses[index] | UINT64_C(3);

    for (size_t descriptor_index = 0;
         descriptor_index < layout->ram_count; ++descriptor_index) {
        const SkrLinuxDirect16RamDescriptor *descriptor =
            &layout->ram[descriptor_index];
        const uint64_t end = descriptor->guest_base + descriptor->bytes;
        for (uint64_t address = descriptor->guest_base; address < end;
             address += SKR_LINUX_DIRECT16_ALIGNMENT) {
            const uint64_t block = address / SKR_LINUX_DIRECT16_ALIGNMENT;
            const size_t directory = (size_t)(block /
                SKR_LINUX_DIRECT16_PD_ENTRIES);
            const size_t entry = (size_t)(block %
                SKR_LINUX_DIRECT16_PD_ENTRIES);
            layout->tables.pd[directory][entry] = address | UINT64_C(0x83);
        }
    }
}

static int segment_candidate(uint64_t start, uint64_t end, uint64_t bytes,
                             uint64_t *candidate) {
    if (end <= start || bytes > end - start) return 0;
    const uint64_t address = (end - bytes) &
        ~(uint64_t)(SKR_LINUX_DIRECT16_PAGE_BYTES - 1u);
    if (address < start) return 0;
    *candidate = address;
    return 1;
}

static int select_initrd(const SkrLinuxDirect16Inputs *inputs,
                         uint64_t boot_required_end, uint32_t initrd_max,
                         uint32_t *selected) {
    if (!inputs->initramfs_size || inputs->initramfs_size > UINT32_MAX ||
        inputs->initramfs_size >
            UINT64_MAX - (SKR_LINUX_DIRECT16_PAGE_BYTES - 1u))
        return 0;
    const uint64_t rounded = (inputs->initramfs_size +
        SKR_LINUX_DIRECT16_PAGE_BYTES - 1u) &
        ~(uint64_t)(SKR_LINUX_DIRECT16_PAGE_BYTES - 1u);
    const uint64_t maximum_end = (uint64_t)initrd_max + 1u;
    uint64_t best = 0;
    int found = 0;

    for (size_t index = 0; index < inputs->ram_count; ++index) {
        const SkrLinuxDirect16RamDescriptor *descriptor = &inputs->ram[index];
        const uint64_t descriptor_end = descriptor->guest_base +
            descriptor->bytes;
        const uint64_t end = minimum_u64(descriptor_end, maximum_end);
        uint64_t candidate;

        const uint64_t high_start = maximum_u64(
            descriptor->guest_base, boot_required_end);
        if (segment_candidate(high_start, end, rounded, &candidate) &&
            (!found || candidate > best)) {
            best = candidate;
            found = 1;
        }

        const uint64_t low_start = maximum_u64(
            descriptor->guest_base, BIOS_RESERVED_END);
        const uint64_t low_end = minimum_u64(
            end, SKR_LINUX_DIRECT16_KERNEL_BASE);
        if (segment_candidate(low_start, low_end, rounded, &candidate) &&
            (!found || candidate > best)) {
            best = candidate;
            found = 1;
        }
    }
    if (!found || best > UINT32_MAX ||
        best + inputs->initramfs_size - 1u > initrd_max)
        return 0;
    *selected = (uint32_t)best;
    return 1;
}

SkrLinuxDirect16Status skr_linux_direct16_build_layout(
    uintptr_t runtime, const SkrLinuxDirect16Inputs *inputs,
    const SkrLinuxDirect16PhysicalRange *physical_exclusions,
    size_t exclusion_count, SkrLinuxDirect16Layout *layout) {
    if (!layout) return SKR_LINUX_DIRECT16_INVALID_ARGUMENT;
    uint8_t canonical_mailbox[SKR_LINUX_DIRECT16_MAILBOX_BYTES] = {0};
    SkrLinuxDirect16Status status = skr_linux_direct16_encode_inputs(
        runtime, inputs, canonical_mailbox, sizeof canonical_mailbox);
    if (status != SKR_LINUX_DIRECT16_OK) return status;
    const uint32_t descriptor_crc = skr_linux_direct16_load_le32(
        canonical_mailbox +
        SKR_LD16_I_DESCRIPTOR_CRC32C * sizeof(uint32_t));
    const uint32_t input_crc = skr_linux_direct16_load_le32(
        canonical_mailbox + SKR_LD16_I_INPUT_CRC32C * sizeof(uint32_t));
    if (inputs->descriptor_crc32c != descriptor_crc ||
        inputs->input_crc32c != input_crc)
        return SKR_LINUX_DIRECT16_CRC_MISMATCH;
    uint64_t total;
    uint64_t guest_end;
    status = validate_layout_contract(
        runtime, inputs, physical_exclusions, exclusion_count,
        &total, &guest_end);
    if (status != SKR_LINUX_DIRECT16_OK) return status;

    SkrLinuxBzImage image;
    if (skr_linux_bzimage_inspect_header(
            inputs->kernel, inputs->kernel_size, inputs->kernel_size,
            &image) != SKR_LINUX_BZIMAGE_OK || !image.init_size ||
        !image.relocatable_kernel || !image.kernel_alignment ||
        (image.kernel_alignment & (image.kernel_alignment - 1u)) ||
        SKR_LINUX_DIRECT16_KERNEL_BASE % image.kernel_alignment ||
        image.protected_size > image.init_size)
        return SKR_LINUX_DIRECT16_IMAGE_REJECTED;
    const uint64_t kernel_end = SKR_LINUX_DIRECT16_KERNEL_BASE +
        image.init_size;
    const uint64_t required = maximum_u64(
        SKR_LINUX_DIRECT16_LOW_BOOT_END, kernel_end);
    if (required > UINT64_MAX - (SKR_LINUX_DIRECT16_ALIGNMENT - 1u))
        return SKR_LINUX_DIRECT16_RANGE;
    const uint64_t boot_required_end = (required +
        SKR_LINUX_DIRECT16_ALIGNMENT - 1u) &
        ~(uint64_t)(SKR_LINUX_DIRECT16_ALIGNMENT - 1u);
    if (boot_required_end > inputs->ram[0].bytes)
        return SKR_LINUX_DIRECT16_NO_SPACE;

    const uint32_t initrd_max = skr_linux_direct16_load_le32(
        inputs->kernel + INITRD_ADDRESS_MAX_OFFSET);
    uint32_t initrd_address;
    if (!select_initrd(inputs, boot_required_end, initrd_max,
                       &initrd_address))
        return SKR_LINUX_DIRECT16_NO_SPACE;

    SkrLinuxDirect16Layout candidate = {0};
    memcpy(candidate.ram, inputs->ram,
           inputs->ram_count * sizeof(*inputs->ram));
    candidate.ram_count = inputs->ram_count;
    candidate.total_usable_bytes = total;
    candidate.guest_end = guest_end;
    candidate.boot_required_end = boot_required_end;
    candidate.initrd_address = initrd_address;
    candidate.initrd_size = (uint32_t)inputs->initramfs_size;
    candidate.installer_capable = total >= SKR_LINUX_DIRECT16_INSTALLER_BYTES;
    candidate.target_3gib = total >= SKR_LINUX_DIRECT16_TARGET_BYTES;
    if (!build_e820(&candidate)) return SKR_LINUX_DIRECT16_CAPACITY;
    build_page_tables(&candidate);
    *layout = candidate;
    return SKR_LINUX_DIRECT16_OK;
}

static SkrLinuxDirect16Status validate_layout_geometry(
    const SkrLinuxDirect16Layout *layout) {
    if (!layout || !layout->ram_count ||
        layout->ram_count > SKR_LINUX_DIRECT16_MAX_DESCRIPTORS)
        return SKR_LINUX_DIRECT16_INVALID_ARGUMENT;
    uint64_t total = 0;
    uint64_t previous_guest_end = 0;
    for (size_t index = 0; index < layout->ram_count; ++index) {
        const SkrLinuxDirect16RamDescriptor *descriptor = &layout->ram[index];
        if (!descriptor->bytes || !descriptor->backing_physical ||
            descriptor->flags || descriptor->reserved ||
            !aligned(descriptor->guest_base, SKR_LINUX_DIRECT16_ALIGNMENT) ||
            !aligned(descriptor->backing_physical,
                     SKR_LINUX_DIRECT16_ALIGNMENT) ||
            !aligned(descriptor->bytes, SKR_LINUX_DIRECT16_ALIGNMENT))
            return SKR_LINUX_DIRECT16_INVALID_CONTRACT;
        uint64_t this_guest_end;
        uint64_t this_physical_end;
        if (!range_end(descriptor->guest_base, descriptor->bytes,
                       &this_guest_end) ||
            !range_end(descriptor->backing_physical, descriptor->bytes,
                       &this_physical_end) ||
            this_guest_end > SKR_LINUX_DIRECT16_GUEST_ADDRESS_LIMIT ||
            this_guest_end > SKR_LINUX_DIRECT16_GUEST_POLICY_LIMIT ||
            descriptor->bytes > SIZE_MAX ||
            descriptor->bytes > UINT64_MAX - total)
            return SKR_LINUX_DIRECT16_RANGE;
        if ((!index && descriptor->guest_base) ||
            (index && (descriptor->guest_base < previous_guest_end ||
                       descriptor->guest_base - previous_guest_end <
                           SKR_LINUX_DIRECT16_ALIGNMENT)))
            return SKR_LINUX_DIRECT16_INVALID_CONTRACT;
        for (size_t earlier = 0; earlier < index; ++earlier) {
            const uint64_t earlier_end =
                layout->ram[earlier].backing_physical +
                layout->ram[earlier].bytes;
            if (ranges_overlap(descriptor->backing_physical,
                               this_physical_end,
                               layout->ram[earlier].backing_physical,
                               earlier_end))
                return SKR_LINUX_DIRECT16_OVERLAP;
        }
        total += descriptor->bytes;
        previous_guest_end = this_guest_end;
    }
    if (layout->total_usable_bytes != total ||
        layout->guest_end != previous_guest_end)
        return SKR_LINUX_DIRECT16_INVALID_CONTRACT;
    return SKR_LINUX_DIRECT16_OK;
}

static SkrLinuxDirect16Status validate_backing(
    const SkrLinuxDirect16Layout *layout,
    const SkrLinuxDirect16BackingView *backing, size_t backing_count) {
    SkrLinuxDirect16Status status = validate_layout_geometry(layout);
    if (status != SKR_LINUX_DIRECT16_OK) return status;
    if (!backing || backing_count != layout->ram_count)
        return SKR_LINUX_DIRECT16_INVALID_ARGUMENT;
    for (size_t index = 0; index < backing_count; ++index) {
        const SkrLinuxDirect16RamDescriptor *descriptor = &layout->ram[index];
        if (!backing[index].bytes ||
            backing[index].backing_physical !=
                descriptor->backing_physical ||
            descriptor->bytes > SIZE_MAX ||
            backing[index].size != (size_t)descriptor->bytes)
            return SKR_LINUX_DIRECT16_INVALID_CONTRACT;
        const uintptr_t start = (uintptr_t)backing[index].bytes;
        if (backing[index].size > UINTPTR_MAX - start)
            return SKR_LINUX_DIRECT16_RANGE;
        const uintptr_t end = start + backing[index].size;
        for (size_t earlier = 0; earlier < index; ++earlier) {
            const uintptr_t earlier_start =
                (uintptr_t)backing[earlier].bytes;
            const uintptr_t earlier_end = earlier_start +
                backing[earlier].size;
            if (start < earlier_end && earlier_start < end)
                return SKR_LINUX_DIRECT16_OVERLAP;
        }
    }
    return SKR_LINUX_DIRECT16_OK;
}

SkrLinuxDirect16Status skr_linux_direct16_map_machine(
    const SkrLinuxDirect16Layout *layout,
    const SkrLinuxDirect16BackingView *backing, size_t backing_count,
    SkrMachine *machine) {
    if (!machine) return SKR_LINUX_DIRECT16_INVALID_ARGUMENT;
    SkrLinuxDirect16Status status =
        validate_backing(layout, backing, backing_count);
    if (status != SKR_LINUX_DIRECT16_OK) return status;
    SkrMachine candidate = {0};
    for (size_t index = 0; index < layout->ram_count; ++index) {
        if (skr_machine_map_ram(
                &candidate, layout->ram[index].guest_base,
                backing[index].bytes, backing[index].size,
                SKR_MACHINE_READ | SKR_MACHINE_WRITE |
                    SKR_MACHINE_EXECUTE) != SKR_MACHINE_OK)
            return SKR_LINUX_DIRECT16_MACHINE_REJECTED;
    }
    *machine = candidate;
    return SKR_LINUX_DIRECT16_OK;
}

static SkrLinuxDirect16Status find_span(
    const SkrLinuxDirect16Layout *layout,
    const SkrLinuxDirect16BackingView *backing, size_t backing_count,
    uint64_t guest_address, size_t size, uint8_t **bytes) {
    if (!size) return SKR_LINUX_DIRECT16_INVALID_ARGUMENT;
    SkrLinuxDirect16Status status =
        validate_backing(layout, backing, backing_count);
    if (status != SKR_LINUX_DIRECT16_OK) return status;
    if (size > UINT64_MAX - guest_address)
        return SKR_LINUX_DIRECT16_RANGE;
    const uint64_t requested_end = guest_address + size;
    for (size_t index = 0; index < layout->ram_count; ++index) {
        const SkrLinuxDirect16RamDescriptor *descriptor = &layout->ram[index];
        const uint64_t descriptor_end = descriptor->guest_base +
            descriptor->bytes;
        if (guest_address < descriptor->guest_base ||
            requested_end > descriptor_end)
            continue;
        const uint64_t offset = guest_address - descriptor->guest_base;
        if (offset > SIZE_MAX || size > backing[index].size - (size_t)offset)
            return SKR_LINUX_DIRECT16_RANGE;
        *bytes = backing[index].bytes + (size_t)offset;
        return SKR_LINUX_DIRECT16_OK;
    }
    return SKR_LINUX_DIRECT16_RANGE;
}

SkrLinuxDirect16Status skr_linux_direct16_scatter_read(
    const SkrLinuxDirect16Layout *layout,
    const SkrLinuxDirect16BackingView *backing, size_t backing_count,
    uint64_t guest_address, void *bytes, size_t size) {
    if (!bytes) return SKR_LINUX_DIRECT16_INVALID_ARGUMENT;
    uint8_t *source;
    SkrLinuxDirect16Status status = find_span(
        layout, backing, backing_count, guest_address, size, &source);
    if (status != SKR_LINUX_DIRECT16_OK) return status;
    memmove(bytes, source, size);
    return SKR_LINUX_DIRECT16_OK;
}

SkrLinuxDirect16Status skr_linux_direct16_scatter_write(
    const SkrLinuxDirect16Layout *layout,
    const SkrLinuxDirect16BackingView *backing, size_t backing_count,
    uint64_t guest_address, const void *bytes, size_t size) {
    if (!bytes) return SKR_LINUX_DIRECT16_INVALID_ARGUMENT;
    uint8_t *destination;
    SkrLinuxDirect16Status status = find_span(
        layout, backing, backing_count, guest_address, size, &destination);
    if (status != SKR_LINUX_DIRECT16_OK) return status;
    memmove(destination, bytes, size);
    return SKR_LINUX_DIRECT16_OK;
}

SkrLinuxDirect16Status skr_linux_direct16_scatter_zero(
    const SkrLinuxDirect16Layout *layout,
    const SkrLinuxDirect16BackingView *backing, size_t backing_count) {
    SkrLinuxDirect16Status status =
        validate_backing(layout, backing, backing_count);
    if (status != SKR_LINUX_DIRECT16_OK) return status;
    for (size_t index = 0; index < backing_count; ++index)
        memset(backing[index].bytes, 0, backing[index].size);
    return SKR_LINUX_DIRECT16_OK;
}
