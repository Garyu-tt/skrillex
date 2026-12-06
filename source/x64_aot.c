/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/x64_aot.h"

#include "skrillex/aarch64_emit.h"
#include "skrillex/block_cache.h"
#include "skrillex/usir_opt.h"
#include "skrillex/x64_lift.h"

#include <stdlib.h>
#include <string.h>

enum {
    AOT_HEADER_SIZE = 48,
    AOT_FORMAT_VERSION = 1,
    /* AArch64 stateful UsirMachine ABI, with an AAPCS64 call boundary. */
    AOT_AARCH64_ABI_VERSION = 1,
    AOT_GUEST_LIMIT = SKR_X64_MAX_BLOCK_INSTRUCTIONS * 15,
    AOT_NATIVE_LIMIT = 64 * 1024
};

static const uint8_t artifact_magic[8] = {'S', 'K', 'R', '-', 'A', '6', '4', 0};

_Static_assert(AOT_HEADER_SIZE + AOT_GUEST_LIMIT + AOT_NATIVE_LIMIT ==
                   SKR_X64_AOT_MAX_BYTES, "inconsistent AOT artifact limit");

static void write_le(uint8_t *data, uint64_t value, unsigned width) {
    for (unsigned index = 0; index < width; ++index) {
        data[index] = (uint8_t)value;
        value >>= 8;
    }
}

SkrX64AotStatus skr_x64_aot_build(const uint8_t *guest, size_t available,
                                  uint64_t pc, uint8_t *out, size_t capacity,
                                  size_t *written) {
    if (!written) return SKR_X64_AOT_INVALID_ARGUMENT;
    *written = 0;
    if (!guest || !available || (!out && capacity))
        return SKR_X64_AOT_INVALID_ARGUMENT;
    if (available > AOT_GUEST_LIMIT) available = AOT_GUEST_LIMIT;
    if (available - 1 > UINT64_MAX - pc) return SKR_X64_AOT_INVALID_ARGUMENT;

    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    UsirStatus ir = skr_x64_lift_block(guest, available, pc, &program, &lift);
    SkrX64AotStatus status = SKR_X64_AOT_TRANSLATION_FAILED;
    if (ir == USIR_STATUS_UNSUPPORTED || lift.end == SKR_X64_LIFT_UNSUPPORTED) {
        status = SKR_X64_AOT_UNSUPPORTED_GUEST;
        goto done;
    }
    if (ir == USIR_STATUS_OK) ir = skr_usir_fold_constants(&program, NULL);
    if (ir == USIR_STATUS_OK) ir = skr_usir_eliminate_dead_values(&program, NULL);
    if (ir != USIR_STATUS_OK) {
        if (ir == USIR_STATUS_OUT_OF_MEMORY) status = SKR_X64_AOT_OUT_OF_MEMORY;
        goto done;
    }

    SkrAarch64EmitResult emission;
    if (skr_aarch64_emit_machine(&program, NULL, 0, &emission) != SKR_AARCH64_EMIT_OK ||
        !emission.code_size || emission.code_size > AOT_NATIVE_LIMIT)
        goto done;
    size_t native_size = emission.code_size;
    size_t native_offset = (AOT_HEADER_SIZE + lift.bytes_consumed + 3u) & ~(size_t)3;
    size_t required = native_offset + native_size;
    if (!out || capacity < required) {
        *written = required;
        status = out ? SKR_X64_AOT_OUTPUT_TOO_SMALL : SKR_X64_AOT_OK;
        goto done;
    }

    uint8_t *native = malloc(native_size);
    if (!native) {
        status = SKR_X64_AOT_OUT_OF_MEMORY;
        goto done;
    }
    if (skr_aarch64_emit_machine(&program, native, native_size, &emission) !=
            SKR_AARCH64_EMIT_OK || emission.code_size != native_size) {
        free(native);
        goto done;
    }

    /* Format v1: header, exact source, zero padding, native little-endian bytes. */
    memmove(out + AOT_HEADER_SIZE, guest, lift.bytes_consumed);
    memset(out, 0, AOT_HEADER_SIZE);
    memcpy(out, artifact_magic, sizeof artifact_magic);
    write_le(out + 8, AOT_FORMAT_VERSION, 4);
    write_le(out + 12, AOT_AARCH64_ABI_VERSION, 4);
    write_le(out + 16, SKR_GUEST_ARCH_AMD64, 4);
    write_le(out + 20, SKR_GUEST_ARCH_AARCH64, 4);
    write_le(out + 24, pc, 8);
    write_le(out + 32, lift.bytes_consumed, 4);
    write_le(out + 36, native_size, 4);
    write_le(out + 40, lift.instruction_count, 4);
    size_t source_end = AOT_HEADER_SIZE + lift.bytes_consumed;
    memset(out + source_end, 0, native_offset - source_end);
    memcpy(out + native_offset, native, native_size);
    free(native);
    *written = required;
    status = SKR_X64_AOT_OK;

done:
    usir_program_free(&program);
    return status;
}

SkrX64AotStatus skr_x64_aot_verify(const uint8_t *guest, size_t available,
                                   uint64_t pc, const uint8_t *artifact,
                                   size_t artifact_size) {
    if (!guest || !available || !artifact) return SKR_X64_AOT_INVALID_ARGUMENT;
    if (artifact_size <= AOT_HEADER_SIZE || artifact_size > SKR_X64_AOT_MAX_BYTES)
        return SKR_X64_AOT_MISMATCH;

    /* Rebuild from source rather than trusting offsets and lengths from disk. */
    uint8_t *expected = malloc(artifact_size);
    if (!expected) return SKR_X64_AOT_OUT_OF_MEMORY;
    size_t written;
    SkrX64AotStatus status = skr_x64_aot_build(guest, available, pc, expected,
                                               artifact_size, &written);
    if (status == SKR_X64_AOT_OUTPUT_TOO_SMALL ||
        (status == SKR_X64_AOT_OK &&
         (written != artifact_size || memcmp(expected, artifact, written))))
        status = SKR_X64_AOT_MISMATCH;
    free(expected);
    return status;
}

const char *skr_x64_aot_status_name(SkrX64AotStatus status) {
    static const char *const names[] = {
        "ok", "invalid argument", "unsupported guest instruction",
        "translation failed", "out of memory", "output buffer too small",
        "artifact does not match fresh translation"
    };
    return (unsigned)status < sizeof names / sizeof names[0] ? names[status]
                                                              : "unknown";
}
