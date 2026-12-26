/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Executable memory for translated code in a hosted process. */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>

static uint8_t *arena;

uint8_t *skr_x64_native_borrowed_test_arena(void) {
    if (!arena) {
        void *p = mmap(NULL, SKR_NATIVE_CODE_BARE_METAL_BYTES,
                       PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) abort();
        arena = p;
    }
    return arena;
}

void skr_x64_native_borrowed_test_sync(const uint8_t *code, size_t size) {
    __builtin___clear_cache((char *)(uintptr_t)code, (char *)(uintptr_t)(code + size));
}

/* Unloading the engine must give the arena back. */
__attribute__((destructor)) static void release_arena(void) {
    if (arena) munmap(arena, SKR_NATIVE_CODE_BARE_METAL_BYTES);
    arena = NULL;
}
