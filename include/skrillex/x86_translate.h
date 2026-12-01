/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_X86_TRANSLATE_H
#define SKRILLEX_X86_TRANSLATE_H

#include "skrillex/block_cache.h"
#include "skrillex/native_code.h"
#include "skrillex/usir.h"

typedef struct SkrX86Translator {
    SkrBlockCache cache;
    UsirProgram program;
    uint8_t *scratch;
    size_t native_blocks;
    size_t cache_hits;
    size_t invalidated_blocks;
    size_t native_failures;
    SkrNativeCodeStatus last_failure;
    uint64_t last_platform_error;
    int native_disabled;
} SkrX86Translator;

/* A translator owns one guest image at a time and requires zero initialization. */
int skr_x86_translator_init(SkrX86Translator *translator);
void skr_x86_translator_destroy(SkrX86Translator *translator);

/*
 * Try a register/flag-only block from an immutable view of guest image bytes.
 * Returns the number of completed guest instructions, or zero to fall back.
 * Guest machine state is committed only on success.
 */
size_t skr_x86_translator_try(SkrX86Translator *translator,
                              const uint8_t *code, size_t available,
                              uint32_t guest_pc, size_t instruction_budget,
                              UsirMachine *machine);

/* Call after interpreted guest execution, which can mutate any image bytes. */
void skr_x86_translator_revalidate(SkrX86Translator *translator,
                                   uint32_t image_address,
                                   const uint8_t *image, size_t image_size);

#endif
