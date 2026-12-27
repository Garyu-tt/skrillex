/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What the translator takes from its surroundings, when it is its own image:
 * the code arena from the caller and cache maintenance from the processor. */
#include "core.h"
#include <stdlib.h>
#include <string.h>

#if SKR_NATIVE_CODE_BARE_METAL_BYTES > 64u * 1024u * 1024u
#error "raise SKR_CORE_ARENA_BYTES"
#endif

static uint8_t *arena;

/* The optimizer passes take their per-block work arrays with calloc and give
 * all of them back before returning, so this is a stack that empties. At most
 * one value in two arrays of USIR's 4096: far below the size. A request that
 * did not fit would only skip the pass. */
static _Alignas(16) uint8_t scratch[128 * 1024];
static size_t scratch_used;
static unsigned scratch_live;

void *calloc(size_t count, size_t size) {
    if (size && count > (sizeof scratch - scratch_used) / size) return 0;
    const size_t bytes = (count * size + 15u) & ~(size_t)15;
    if (bytes > sizeof scratch - scratch_used) return 0;
    uint8_t *p = scratch + scratch_used;
    scratch_used += bytes;
    ++scratch_live;
    return memset(p, 0, bytes);
}

void free(void *memory) {
    if (memory && !--scratch_live) scratch_used = 0;
}

uint8_t *skr_x64_native_borrowed_test_arena(void) { return arena; }

/* Linux lets EL0 do this: clean to the point of unification, then invalidate. */
void skr_x64_native_borrowed_test_sync(const uint8_t *code, size_t size) {
    uint64_t type;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(type));
    const uintptr_t data = (uintptr_t)4 << ((type >> 16) & 15u);
    const uintptr_t instruction = (uintptr_t)4 << (type & 15u);
    const uintptr_t start = (uintptr_t)code, end = start + size;
    for (uintptr_t p = start & ~(data - 1u); p < end; p += data)
        __asm__ volatile("dc cvau, %0" : : "r"(p) : "memory");
    __asm__ volatile("dsb ish" : : : "memory");
    for (uintptr_t p = start & ~(instruction - 1u); p < end; p += instruction)
        __asm__ volatile("ic ivau, %0" : : "r"(p) : "memory");
    __asm__ volatile("dsb ish\n\tisb" : : : "memory");
}

__attribute__((used, visibility("default")))
const SkrEngine *skr_core_entry(const SkrCoreHost *host) {
    if (!host || host->abi != SKR_CORE_HOST_ABI || host->size < sizeof *host ||
        !host->arena || ((uintptr_t)host->arena & 4095u) ||
        host->arena_bytes < SKR_CORE_ARENA_BYTES)
        return 0;
    arena = host->arena;
    return skr_engine_entry();
}
