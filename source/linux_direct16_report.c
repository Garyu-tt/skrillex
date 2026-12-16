/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct16_report.h"
#include "../tools/exoboot/linux_direct_cache_mmu.h"

#include <string.h>

static void set_u64(uint32_t *words, unsigned lo, uint64_t value) {
    words[lo] = (uint32_t)value;
    words[lo + 1] = (uint32_t)(value >> 32);
}

static int include_span(uint64_t *maximum, uint64_t base, uint64_t size) {
    if (!base || !size || size > UINT64_MAX - base) return 0;
    if (*maximum < base + size) *maximum = base + size;
    return 1;
}

int skr_linux_direct16_report_init(SkrLinuxDirect16Report *report,
                                   const SkrLinuxDirect16Inputs *inputs,
                                   const SkrLinuxDirect16Layout *layout,
                                   uint32_t status) {
    if (!report || !inputs || !layout || !inputs->ram || inputs->flags ||
        !layout->ram_count || layout->ram_count > SKR_LINUX_DIRECT16_MAX_DESCRIPTORS ||
        layout->ram_count != inputs->ram_count ||
        layout->e820_count > SKR_LINUX_DIRECT16_E820_MAX_ENTRIES ||
        !inputs->kernel_size || inputs->kernel_size > inputs->kernel_reservation_size ||
        inputs->initramfs_size > inputs->initramfs_reservation_size ||
        layout->initrd_size != inputs->initramfs_size ||
        memcmp(layout->ram, inputs->ram, layout->ram_count * sizeof layout->ram[0]))
        return 0;

    /* The native profile retains the A57 runtime and code arena reservations.
     * Count leased ranges through their exclusive ends, including padding. */
    uint64_t maximum = SKR_LD_CACHE_MMU_PROFILE14_RUNTIME + SKR_LINUX_DIRECT16_RUNTIME_BYTES;
    if (!include_span(&maximum, SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA,
                      SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA_BYTES) ||
        !include_span(&maximum, (uintptr_t)inputs->kernel, inputs->kernel_reservation_size) ||
        !include_span(&maximum, (uintptr_t)inputs->initramfs, inputs->initramfs_reservation_size))
        return 0;
    if (inputs->storage_service || inputs->storage_service_reservation_size ||
        inputs->storage_generation) {
        if (!inputs->storage_generation ||
            !include_span(&maximum, (uintptr_t)inputs->storage_service,
                          inputs->storage_service_reservation_size))
            return 0;
    }
    uint64_t total = 0;
    for (size_t i = 0; i < layout->ram_count; ++i) {
        const SkrLinuxDirect16RamDescriptor *bank = &layout->ram[i];
        if (!include_span(&maximum, bank->backing_physical, bank->bytes) ||
            bank->bytes > UINT64_MAX - total)
            return 0;
        total += bank->bytes;
    }
    const SkrLinuxDirect16RamDescriptor *last = &layout->ram[layout->ram_count - 1];
    if (total != layout->total_usable_bytes || last->guest_base > layout->guest_end ||
        last->bytes != layout->guest_end - last->guest_base)
        return 0;

    SkrLinuxDirect16Report candidate = {0};
    uint32_t *words = candidate.words;
    words[SKR_LD16_R_MAGIC] = SKR_LINUX_DIRECT16_REPORT_MAGIC;
    words[SKR_LD16_R_ABI_VERSION] = SKR_LINUX_DIRECT16_ABI_VERSION;
    words[SKR_LD16_R_WORD_COUNT] = SKR_LINUX_DIRECT16_REPORT_WORDS;
    words[SKR_LD16_R_PROFILE] = SKR_LINUX_DIRECT16_PROFILE;
    words[SKR_LD16_R_GENERATION] = inputs->generation;
    words[SKR_LD16_R_STATUS] = status;
    words[SKR_LD16_R_FLAGS] = SKR_LINUX_DIRECT16_REPORT_F_LAYOUT;
    if (layout->installer_capable)
        words[SKR_LD16_R_FLAGS] |= SKR_LINUX_DIRECT16_REPORT_F_INSTALLER_CAPABLE;
    if (layout->target_3gib)
        words[SKR_LD16_R_FLAGS] |= SKR_LINUX_DIRECT16_REPORT_F_TARGET_3GIB;
    words[SKR_LD16_R_DESCRIPTOR_COUNT] = (uint32_t)layout->ram_count;
    words[SKR_LD16_R_DESCRIPTOR_CRC32C] = inputs->descriptor_crc32c;
    words[SKR_LD16_R_INPUT_CRC32C] = inputs->input_crc32c;
    set_u64(words, SKR_LD16_R_TOTAL_USABLE_LO, total);
    set_u64(words, SKR_LD16_R_GUEST_END_LO, layout->guest_end);
    set_u64(words, SKR_LD16_R_BOOT_REQUIRED_END_LO, layout->boot_required_end);
    words[SKR_LD16_R_INITRD_ADDRESS] = layout->initrd_address;
    words[SKR_LD16_R_INITRD_BYTES] = layout->initrd_size;
    words[SKR_LD16_R_E820_COUNT] = (uint32_t)layout->e820_count;
    words[SKR_LD16_R_PD_COUNT] = SKR_LINUX_DIRECT16_PD_COUNT;
    set_u64(words, SKR_LD16_R_LEASE_GENERATION_LO, inputs->lease_generation);
    memcpy(words + SKR_LD16_R_LEASE_DIGEST, inputs->lease_digest, sizeof inputs->lease_digest);
    set_u64(words, SKR_LD16_R_STORAGE_GENERATION_LO, inputs->storage_generation);
    words[SKR_LD16_R_PML4] = SKR_LINUX_DIRECT16_PML4;
    words[SKR_LD16_R_PDPT] = SKR_LINUX_DIRECT16_PDPT;
    words[SKR_LD16_R_PD0] = SKR_LINUX_DIRECT16_PD0;
    words[SKR_LD16_R_PD1] = SKR_LINUX_DIRECT16_PD1;
    words[SKR_LD16_R_PD2] = SKR_LINUX_DIRECT16_PD2;
    words[SKR_LD16_R_PD3] = SKR_LINUX_DIRECT16_PD3;
    set_u64(words, SKR_LD16_R_MAXIMUM_PHYSICAL_END_LO, maximum);
    if (skr_linux_direct16_report_finalize(&candidate) != SKR_LINUX_DIRECT16_OK)
        return 0;
    *report = candidate;
    return 1;
}
