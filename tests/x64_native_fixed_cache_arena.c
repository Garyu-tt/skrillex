/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Hosted test adapter: real generated code, not a Tegra EL3/MMU model. */
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>

static uint8_t *arena;
static unsigned long count;

uint8_t *skr_x64_native_borrowed_test_arena(void)
{
    if (!arena) {
        void *p = mmap(NULL, SKR_NATIVE_CODE_BARE_METAL_BYTES,
                       PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        assert(p != MAP_FAILED);
        arena = p;
    }
    return arena;
}

void skr_x64_native_borrowed_test_sync(const uint8_t *code, size_t size)
{
    assert(code >= arena && size && size <= SKR_NATIVE_CODE_BARE_METAL_BYTES && (size_t)(code - arena) <= SKR_NATIVE_CODE_BARE_METAL_BYTES - size);
    __builtin___clear_cache((char *)(uintptr_t)code,
                           (char *)(uintptr_t)(code + size));
    if (++count % 10000 == 0)
        fprintf(stderr, "native executions=%lu last_size=%zu\n", count, size);
}

__attribute__((destructor)) static void report_count(void)
{
    fprintf(stderr, "native replay total executions=%lu\n", count);
}
