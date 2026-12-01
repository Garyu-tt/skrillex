/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x86_translate.h"

#include "skrillex/aarch64_emit.h"
#include "skrillex/usir_opt.h"
#include "skrillex/x86_lift.h"

#include <stdlib.h>

enum {
    DECODER_WINDOW_BYTES = 64 * 15,
    EMISSION_CAPACITY = 64 * 1024,
    CACHE_ENTRIES = 64,
    CACHE_OWNED_BYTES = 512 * 1024
};

int skr_x86_translator_init(SkrX86Translator *translator) {
    if (!translator || translator->scratch ||
        skr_native_code_capability() == SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        return 0;
    if (skr_block_cache_init(&translator->cache, CACHE_ENTRIES,
                             CACHE_OWNED_BYTES) != SKR_BLOCK_CACHE_OK)
        return 0;
    translator->scratch = malloc(EMISSION_CAPACITY + 1);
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

size_t skr_x86_translator_try(SkrX86Translator *translator,
                              const uint8_t *code, size_t available,
                              uint32_t guest_pc, size_t instruction_budget,
                              UsirMachine *machine) {
    if (!translator || !translator->scratch || translator->native_disabled ||
        !machine || !code ||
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
        SkrAarch64EmitResult emission;
        if (skr_aarch64_emit_machine(&translator->program, translator->scratch + 1,
                                     EMISSION_CAPACITY,
                                     &emission) != SKR_AARCH64_EMIT_OK)
            return 0;
        translator->scratch[0] = (uint8_t)lift.instruction_count;
        payload = translator->scratch;
        payload_size = emission.code_size + 1;
        key.source_size = lift.bytes_consumed;
    }
    if (payload_size <= 1 || !payload[0] || payload[0] > instruction_budget)
        return 0;

    UsirMachine next = *machine;
    /* Native runtime blocks currently access only registers and flags. */
    next.memory = NULL;
    next.memory_size = 0;
    SkrNativeCodeResult execution;
    SkrNativeCodeStatus status = skr_native_code_execute_machine(
        payload + 1, payload_size - 1, &next, &execution);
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
        next.exception || next.next_pc > UINT32_MAX)
        return 0;
    next.memory = machine->memory;
    next.memory_size = machine->memory_size;

    if (!found) {
        /* Executing a generated block does not depend on admitting it to cache. */
        (void)skr_block_cache_put(&translator->cache, &key, payload, payload_size);
    } else {
        ++translator->cache_hits;
    }
    ++translator->native_blocks;
    *machine = next;
    return payload[0];
}

void skr_x86_translator_revalidate(SkrX86Translator *translator,
                                   uint32_t image_address,
                                   const uint8_t *image, size_t image_size) {
    if (!translator || !translator->scratch) return;
    translator->invalidated_blocks += skr_block_cache_revalidate_image(
        &translator->cache, image_address, image, image_size);
}
