/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Compile twice. Give each generated emitter a distinct external namespace. */
#define CAT2(a,b) a##b
#define CAT(a,b) CAT2(a,b)
#define NAME(n) CAT(PREFIX,n)
#define skr_aarch64_emit NAME(simple)
#define skr_aarch64_emit_machine NAME(machine)
#define skr_aarch64_opcode_is_supported NAME(supported)
#define skr_aarch64_machine_opcode_is_supported NAME(machine_supported)
#define skr_aarch64_emit_status_name NAME(status_name)
#define probe_preflights NAME(plans)
#define probe_ops NAME(ops)
#include "aarch64_emit.c"
#include "x64_native_fixed_cache_dense.h"

SkrAarch64EmitStatus NAME(dense)(const UsirProgram *p, uint8_t *arena, size_t index,
        uint8_t **code, SkrAarch64EmitResult *result, SkrX64FixedCacheStats *stats)
{
    return skr_x64_dense_emit_observed(p, arena, index, code, result, stats);
}
