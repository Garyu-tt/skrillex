/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_X64_AOT_H
#define SKRILLEX_X64_AOT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_X64_AOT_MAX_BYTES (48u + 64u * 15u + 64u * 1024u)

typedef enum SkrX64AotStatus {
    SKR_X64_AOT_OK = 0,
    SKR_X64_AOT_INVALID_ARGUMENT,
    SKR_X64_AOT_UNSUPPORTED_GUEST,
    SKR_X64_AOT_TRANSLATION_FAILED,
    SKR_X64_AOT_OUT_OF_MEMORY,
    SKR_X64_AOT_OUTPUT_TOO_SMALL,
    SKR_X64_AOT_MISMATCH
} SkrX64AotStatus;

/*
 * Translate one bounded AMD64 dispatch block to an offline AArch64 artifact.
 * The artifact binds the full guest PC and exact consumed source bytes.
 * Bytes past a completed block may appear in available and have no identity
 * in this artifact. A prefix stopped by unsupported bytes cannot be saved.
 *
 * Pass out=NULL and capacity=0 to query the exact size. written is required
 * and reports the same size for OUTPUT_TOO_SMALL. These paths make no buffer
 * writes. The result is deterministic across build hosts with this pipeline.
 */
SkrX64AotStatus skr_x64_aot_build(const uint8_t *guest, size_t available,
                                  uint64_t pc, uint8_t *out, size_t capacity,
                                  size_t *written);

/*
 * Verify via fresh translation and byte-for-byte comparison, including the
 * envelope. No values or instructions from a stored artifact are executed.
 */
SkrX64AotStatus skr_x64_aot_verify(const uint8_t *guest, size_t available,
                                   uint64_t pc, const uint8_t *artifact,
                                   size_t artifact_size);

const char *skr_x64_aot_status_name(SkrX64AotStatus status);

#ifdef __cplusplus
}
#endif

#endif
