/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x86_translate.h"

#include "skrillex/aarch64_emit.h"
#include "skrillex/usir_opt.h"
#include "skrillex/x86_lift.h"

#include <stdlib.h>
#include <string.h>

enum {
    DECODER_WINDOW_BYTES = 64 * 15,
    EMISSION_CAPACITY = 64 * 1024,
    CACHE_ENTRIES = 64,
    CACHE_OWNED_BYTES = 512 * 1024,
    MAX_ACCESS_SIZE = 4
};

/* Private metadata stored with each native fragment in this process only. */
typedef struct CachedBlock {
    SkrX86MemoryAccess access;
    uint8_t instruction_count;
} CachedBlock;

int skr_x86_translator_init(SkrX86Translator *translator) {
    if (!translator || translator->scratch ||
        skr_native_code_capability() == SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        return 0;
    if (skr_block_cache_init(&translator->cache, CACHE_ENTRIES,
                             CACHE_OWNED_BYTES) != SKR_BLOCK_CACHE_OK)
        return 0;
    translator->scratch = malloc(EMISSION_CAPACITY + sizeof(CachedBlock));
    if (!translator->scratch) {
        skr_block_cache_destroy(&translator->cache);
        return 0;
    }
    usir_program_init(&translator->program);
    return 1;
}

void skr_x86_translator_destroy(SkrX86Translator *translator) {
    if (!translator) return;
    free(translator->scratch);
    usir_program_free(&translator->program);
    skr_block_cache_destroy(&translator->cache);
    *translator = (SkrX86Translator){0};
}

static uint32_t access_address(const SkrX86MemoryAccess *access,
                               const UsirMachine *machine) {
    uint32_t address = access->displacement;
    if (access->base_register != SKR_X86_NO_ADDRESS_REGISTER)
        address += (uint32_t)machine->registers[access->base_register];
    if (access->index_register != SKR_X86_NO_ADDRESS_REGISTER)
        address += (uint32_t)machine->registers[access->index_register]
                   << access->scale_shift;
    return address;
}

static uint8_t *find_guest_bytes(const SkrX86GuestRegion *regions,
                                 size_t count, uint32_t address, uint8_t width) {
    if ((uint32_t)(width - 1) > UINT32_MAX - address) return NULL;
    for (size_t i = 0; i < count; ++i) {
        const SkrX86GuestRegion *region = &regions[i];
        if (!region->bytes || address < region->base) continue;
        uint64_t offset = address - region->base;
        if (offset <= region->size && width <= region->size - (size_t)offset)
            return region->bytes + (size_t)offset;
    }
    return NULL;
}

static void record_memory_fallback(SkrX86Translator *translator,
                                    uint32_t address, uint8_t width) {
    ++translator->memory_fallbacks;
    translator->last_memory_address = address;
    translator->last_memory_width = width;
}

size_t skr_x86_translator_try_regions(SkrX86Translator *translator,
                                      const uint8_t *code, size_t available,
                                      uint32_t guest_pc, size_t instruction_budget,
                                      UsirMachine *machine,
                                      const SkrX86GuestRegion *regions,
                                      size_t region_count) {
    if (!translator || !translator->scratch || translator->native_disabled ||
        !machine || !code || (!regions && region_count) ||
        !available || !instruction_budget)
        return 0;

    uint64_t address_limit = (uint64_t)UINT32_MAX - guest_pc + 1;
    if (available > DECODER_WINDOW_BYTES) available = DECODER_WINDOW_BYTES;
    if (available > address_limit) available = (size_t)address_limit;
    SkrBlockCacheKey key = {SKR_GUEST_ARCH_X86, 32, guest_pc, code, available};
    SkrBlockCacheView view;
    int found;
    if (skr_block_cache_lookup_prefix(&translator->cache, &key, &view,
                                      &found) != SKR_BLOCK_CACHE_OK)
        return 0;

    const uint8_t *payload = view.payload;
    size_t payload_size = view.payload_size;
    CachedBlock block = {0};
    if (!found) {
        SkrX86LiftResult lift;
        if (skr_x86_lift_block(code, available, guest_pc, &translator->program,
                               &lift) != USIR_STATUS_OK ||
            !lift.instruction_count || lift.instruction_count > UINT8_MAX ||
            lift.instruction_count > instruction_budget ||
            skr_usir_fold_constants(&translator->program, NULL) != USIR_STATUS_OK ||
            skr_usir_eliminate_dead_values(&translator->program, NULL) !=
                USIR_STATUS_OK)
            return 0;
        block.instruction_count = (uint8_t)lift.instruction_count;
        block.access = lift.memory_access;
        SkrAarch64EmitResult emission;
        if (skr_aarch64_emit_machine(&translator->program,
                                     translator->scratch + sizeof block,
                                     EMISSION_CAPACITY,
                                     &emission) != SKR_AARCH64_EMIT_OK)
            return 0;
        memcpy(translator->scratch, &block, sizeof block);
        payload = translator->scratch;
        payload_size = emission.code_size + sizeof block;
        key.source_size = lift.bytes_consumed;
    } else {
        if (payload_size <= sizeof block) return 0;
        memcpy(&block, payload, sizeof block);
    }
    if (!block.instruction_count || block.instruction_count > instruction_budget)
        return 0;

    UsirMachine next = *machine;
    uint8_t staging[MAX_ACCESS_SIZE];
    uint8_t *guest_bytes = NULL;
    uint32_t guest_address = 0;
    const SkrX86MemoryAccess *access = &block.access;
    next.memory = NULL;
    next.memory_size = 0;
    next.memory_base = 0;
    if (access->width) {
        if (block.instruction_count != 1 || access->width > sizeof staging ||
            access->base_register > SKR_X86_NO_ADDRESS_REGISTER ||
            access->index_register > SKR_X86_NO_ADDRESS_REGISTER ||
            access->scale_shift > 3 || access->is_store > 1)
            return 0;
        guest_address = access_address(access, machine);
        guest_bytes = find_guest_bytes(regions, region_count,
                                        guest_address, access->width);
        if (!guest_bytes) {
            record_memory_fallback(translator, guest_address, access->width);
            return 0;
        }
        memcpy(staging, guest_bytes, access->width);
        next.memory = staging;
        next.memory_size = access->width;
        next.memory_base = guest_address;
    }

    SkrNativeCodeResult execution;
    SkrNativeCodeStatus status = skr_native_code_execute_machine(
        payload + sizeof block, payload_size - sizeof block, &next, &execution);
    if (status != SKR_NATIVE_CODE_OK) {
        ++translator->native_failures;
        translator->last_failure = status;
        translator->last_platform_error = execution.platform_error;
        if (status == SKR_NATIVE_CODE_UNAVAILABLE ||
            status == SKR_NATIVE_CODE_CLEANUP_FAILED)
            translator->native_disabled = 1;
        return 0;
    }
    if (execution.machine_status != USIR_STATUS_OK || !next.exited ||
        next.exception || next.next_pc > UINT32_MAX) {
        if (access->width)
            record_memory_fallback(translator, guest_address, access->width);
        return 0;
    }
    next.memory = machine->memory;
    next.memory_size = machine->memory_size;
    next.memory_base = machine->memory_base;

    if (!found) {
        /* Copy the original source bytes before a store can change them. */
        (void)skr_block_cache_put(&translator->cache, &key, payload, payload_size);
    } else {
        ++translator->cache_hits;
    }
    if (access->width) {
        ++translator->memory_blocks;
        if (access->is_store && memcmp(guest_bytes, staging, access->width)) {
            memcpy(guest_bytes, staging, access->width);
            size_t invalidated = 0;
            (void)skr_block_cache_invalidate_write(&translator->cache,
                                                   guest_address, access->width,
                                                   &invalidated);
            translator->invalidated_blocks += invalidated;
        }
    }
    ++translator->native_blocks;
    *machine = next;
    return block.instruction_count;
}

size_t skr_x86_translator_try(SkrX86Translator *translator,
                              const uint8_t *code, size_t available,
                              uint32_t guest_pc, size_t instruction_budget,
                              UsirMachine *machine) {
    if (!machine) return 0;
    SkrX86GuestRegion region = {machine->memory_base, machine->memory,
                                machine->memory_size};
    return skr_x86_translator_try_regions(translator, code, available, guest_pc,
                                           instruction_budget, machine, &region, 1);
}

void skr_x86_translator_revalidate(SkrX86Translator *translator,
                                   uint32_t image_address,
                                   const uint8_t *image, size_t image_size) {
    if (!translator || !translator->scratch) return;
    translator->invalidated_blocks += skr_block_cache_revalidate_image(
        &translator->cache, image_address, image, image_size);
}
