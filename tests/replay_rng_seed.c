/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../tools/linux/replay_rng_seed.h"
#include "skrillex/linux_bzimage.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>

enum { RAM_BYTES = 0x200000, BOOT = 0x90000, KI = 0xb00, RECORD = 0x92000 };
enum { FULL, SHORT, INTERRUPT_ONCE, AGAIN, NO_SYSCALL, ZERO, TOO_LONG,
       FAIL_AFTER_PART, INTERRUPT_ALWAYS, ERROR_WITHOUT_ERRNO };
static uint8_t *ram, *before;
static uint8_t image[4096], scratch_box[REPLAY_RNG_SEED_BYTES + 16];
static SkrMachine machine;
static ReplayRngSeedRange occupied[2];
static ReplayRngSeedLayout layout;
static unsigned calls, generated, mode, mmio_calls;

static void put(uint8_t *p, uint64_t n, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) p[i] = (uint8_t)(n >> (8 * i));
}
static uint64_t get(const uint8_t *p, unsigned bytes) {
    uint64_t n = 0;
    for (unsigned i = 0; i < bytes; ++i) n |= (uint64_t)p[i] << (8 * i);
    return n;
}
static ssize_t source(void *context, void *bytes, size_t size, unsigned flags) {
    assert(context == &calls && flags == GRND_NONBLOCK && size && size <= 32);
    ++calls;
    if (mode == INTERRUPT_ALWAYS || (mode == INTERRUPT_ONCE && calls == 1)) {
        errno = EINTR; return -1;
    }
    if (mode == AGAIN || mode == NO_SYSCALL ||
        (mode == FAIL_AFTER_PART && calls > 1)) {
        errno = mode == NO_SYSCALL ? ENOSYS : EAGAIN; return -1;
    }
    if (mode == ZERO) return 0;
    if (mode == ERROR_WITHOUT_ERRNO) return -1;
    if (mode == TOO_LONG) { memset(bytes, 0x7c, size); return (ssize_t)size + 1; }
    if (mode == SHORT) size = 1;
    if (mode == FAIL_AFTER_PART && size > 7) size = 7;
    /* Deliberately public fixture, never a production entropy source. */
    for (size_t i = 0; i < size; ++i) ((uint8_t *)bytes)[i] = (uint8_t)(0x41 + generated++);
    return (ssize_t)size;
}
static void fresh(void) {
    memset(ram, 0, RAM_BYTES);
    memset(image, 0, sizeof image);
    image[0x1f1] = 4;
    put(image + 0x1f4, 96, 4);
    put(image + 0x1fe, 0xaa55, 2);
    memcpy(image + 0x200, "\xeb\x6aHdrS", 6);
    put(image + 0x206, 0x20f, 2);
    image[0x211] = 1;
    put(image + 0x22c, 0x7fffffff, 4);
    put(image + 0x230, 0x200000, 4);
    image[0x234] = 1;
    put(image + 0x236, 1, 2);
    put(image + 0x258, 0x1000000, 8);
    put(image + 0x260, 0x200000, 4);
    put(image + 0x268, KI - 2560, 4);
    memcpy(image + KI, "LToP", 4);
    put(image + KI + 4, 16, 4);
    put(image + KI + 8, 16, 4);
    put(image + KI + 12, UINT32_C(0x80000009), 4);
    const SkrLinuxE820Entry map[] = {{0, 0x100000, SKR_LINUX_E820_RESERVED},
                                    {0x100000, 0x100000, SKR_LINUX_E820_RAM}};
    assert(skr_linux_bzimage_build_zero_page(image, sizeof image, sizeof image,
            map, 2, 0x91000, ram + BOOT) == SKR_LINUX_BZIMAGE_OK);
    machine = (SkrMachine){0};
    assert(skr_machine_map_ram(&machine, 0, ram, RAM_BYTES,
            SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    occupied[0] = (ReplayRngSeedRange){0, RECORD};
    occupied[1] = (ReplayRngSeedRange){0x100000, 4096};
    layout = (ReplayRngSeedLayout){BOOT, RECORD, occupied, 2};
    memset(scratch_box, 0xa5, sizeof scratch_box);
    calls = generated = mode = mmio_calls = 0;
}
static void erased(void) {
    for (unsigned i = 0; i < 8; ++i) {
        assert(scratch_box[i] == 0xa5);
        assert(scratch_box[40 + i] == 0xa5);
    }
    for (unsigned i = 8; i < 40; ++i) assert(!scratch_box[i]);
}
static int apply(void) {
    return replay_rng_seed_install(&machine, image, sizeof image, &layout,
                                    scratch_box + 8, source, &calls);
}
static void rejected(int error, unsigned expected_calls) {
    memcpy(before, ram, RAM_BYTES);
    uint8_t original[sizeof image]; memcpy(original, image, sizeof image);
    assert(!apply() && errno == error && calls == expected_calls);
    assert(!memcmp(before, ram, RAM_BYTES) && !memcmp(original, image, sizeof image));
    erased();
}
static void record_ok(const uint8_t *p) {
    assert(get(p, 8) == 0 && get(p + 8, 4) == 9 && get(p + 12, 4) == 32);
    for (unsigned i = 0; i < 32; ++i) assert(p[16 + i] == 0x41 + i);
    assert(get(ram + BOOT + 0x250, 8) == layout.record_address);
    erased();
}
static int mmio_read(void *context, uint64_t at, uint8_t *bytes, size_t n) {
    (void)context; (void)at; (void)bytes; (void)n; ++mmio_calls; return 1;
}
static int mmio_write(void *context, uint64_t at, const uint8_t *bytes, size_t n) {
    (void)context; (void)at; (void)bytes; (void)n; ++mmio_calls; return 1;
}

int main(void) {
    ram = malloc(RAM_BYTES); before = malloc(RAM_BYTES); assert(ram && before);
    for (unsigned m = FULL; m <= INTERRUPT_ONCE; ++m) {
        fresh(); mode = m;
        assert(apply()); record_ok(ram + RECORD);
        assert(calls == (m == SHORT ? 32u : m == INTERRUPT_ONCE ? 2u : 1u));
        assert(!ram[RECORD - 1] && !ram[RECORD + REPLAY_RNG_SEED_RECORD_BYTES]);
        /* Never replace an existing list or reuse the previous boot's seed. */
        memset(scratch_box + 8, 0xa5, 32); calls = 0;
        rejected(EINVAL, 0);
    }
    const struct { unsigned mode; int error; unsigned calls; } failures[] = {
        {AGAIN, EAGAIN, 1}, {NO_SYSCALL, ENOSYS, 1}, {ZERO, EIO, 1},
        {TOO_LONG, EIO, 1}, {FAIL_AFTER_PART, EAGAIN, 2},
        {INTERRUPT_ALWAYS, EINTR, REPLAY_RNG_SEED_MAX_READS},
        {ERROR_WITHOUT_ERRNO, EIO, 1}
    };
    for (unsigned i = 0; i < sizeof failures / sizeof failures[0]; ++i) {
        fresh(); mode = failures[i].mode;
        rejected(failures[i].error, failures[i].calls);
    }
    /* Protocol 2.09 has setup_data, but it does not assert type 9 support.
     * Do not confuse SETUP_INDIRECT with a sufficiently recent ordinary type. */
    fresh(); put(image + 0x206, 0x20e, 2); rejected(ENOTSUP, 0);
    fresh(); put(image + 0x206, 0x209, 2); rejected(EINVAL, 0);
    fresh(); put(image + KI + 12, UINT32_C(0x80000008), 4); rejected(ENOTSUP, 0);
    fresh(); put(image + KI + 12, 9, 4); assert(apply()); record_ok(ram + RECORD);
    fresh(); put(image + 0x206, 0x210, 2); put(ram + BOOT + 0x206, 0x210, 2);
    assert(apply()); record_ok(ram + RECORD);
    fresh(); put(image + 0x268, 0, 4); rejected(ENOTSUP, 0);
    fresh(); put(image + 0x268, UINT32_MAX, 4); rejected(ENOTSUP, 0);
    fresh(); put(image + 0x268, 1536 - 8, 4); rejected(ENOTSUP, 0);
    fresh(); image[KI] = '?'; rejected(ENOTSUP, 0);
    fresh(); put(image + KI + 4, 12, 4); rejected(ENOTSUP, 0);
    fresh(); put(image + KI + 8, 15, 4); rejected(ENOTSUP, 0);
    fresh(); put(image + KI + 8, UINT32_MAX, 4); rejected(ENOTSUP, 0);
    fresh(); ram[BOOT + 0x202] = '?'; rejected(EINVAL, 0);
    fresh(); put(ram + BOOT + 0x206, 0x20c, 2); rejected(EINVAL, 0);
    fresh(); put(ram + BOOT + 0x250, UINT64_MAX, 8); rejected(EINVAL, 0);
    fresh(); ++layout.boot_params; rejected(EINVAL, 0);
    fresh(); ++layout.record_address; rejected(EINVAL, 0);
    fresh(); layout.record_address = 0; rejected(EINVAL, 0);
    fresh(); layout.record_address = UINT64_MAX - 7; rejected(EINVAL, 0);
    fresh(); layout.record_address = UINT64_C(0x100000000) - 40; rejected(EINVAL, 0);
    fresh(); layout.record_address = BOOT + 4096 - 8; rejected(EINVAL, 0);
    fresh(); layout.boot_params = UINT64_C(0x100000000); rejected(EINVAL, 0);
    fresh(); occupied[1].base = RECORD; rejected(EINVAL, 0);
    fresh(); occupied[1].bytes = 0; rejected(EINVAL, 0);
    fresh(); occupied[1] = (ReplayRngSeedRange){UINT64_MAX - 7, 8}; rejected(EINVAL, 0);
    fresh(); occupied[1].base = RAM_BYTES; rejected(EINVAL, 0);
    fresh(); ram[BOOT + 0x1e8] = 255; rejected(EINVAL, 0);
    fresh(); ram[BOOT + 0x1e8] = 0; rejected(EINVAL, 0);
    fresh(); put(ram + BOOT + 0x2d0 + 8, RECORD + 47, 8); rejected(EINVAL, 0);
    fresh(); put(ram + BOOT + 0x2d0 + 8, RECORD + 48, 8);
    assert(apply()); record_ok(ram + RECORD);
    fresh(); put(ram + BOOT + 0x2d0 + 8, 0, 8); rejected(EINVAL, 0);
    fresh(); put(ram + BOOT + 0x2d0 + 16, 3, 4); rejected(EINVAL, 0);
    fresh(); put(ram + BOOT + 0x2d0 + 20, 0x1000, 8); rejected(EINVAL, 0);
    fresh(); put(ram + BOOT + 0x2d0 + 20, UINT64_MAX - 7, 8); rejected(EINVAL, 0);
    /* The loader's two layouts use reserved or RAM low memory. Both are
     * backed by real RAM; mapped MMIO is never called to fetch a seed node. */
    fresh(); put(ram + BOOT + 0x2d0 + 16, SKR_LINUX_E820_RAM, 4);
    assert(apply()); record_ok(ram + RECORD);
    fresh(); machine.regions[0].permissions = SKR_MACHINE_READ; rejected(EINVAL, 0);
    fresh(); machine.regions[0].last = RECORD + 46; rejected(EINVAL, 0);
    fresh(); machine = (SkrMachine){0};
    assert(skr_machine_map_ram(&machine, 0, ram, RECORD, 3) == SKR_MACHINE_OK);
    assert(skr_machine_map_mmio(&machine, RECORD, 48, 3, NULL,
                               mmio_read, mmio_write) == SKR_MACHINE_OK);
    rejected(EINVAL, 0); assert(!mmio_calls);
    /* Guest-disjoint addresses can alias the same host RAM. Neither target
     * may corrupt another mapping or source/ownership metadata. */
    fresh(); assert(skr_machine_map_ram(&machine, RAM_BYTES, ram + RECORD, 4096, 3)
                    == SKR_MACHINE_OK); rejected(EINVAL, 0);
    fresh(); assert(skr_machine_map_ram(&machine, RAM_BYTES, ram + BOOT, 4096, 3)
                    == SKR_MACHINE_OK); rejected(EINVAL, 0);
    fresh(); memcpy(ram + RECORD, image, sizeof image);
    memcpy(before, ram, RAM_BYTES);
    assert(!replay_rng_seed_install(&machine, ram + RECORD, sizeof image, &layout,
                                    scratch_box + 8, source, &calls));
    assert(!calls && !memcmp(before, ram, RAM_BYTES)); erased();
    fresh(); SkrMachine *aliased_owner = (SkrMachine *)(void *)(ram + RECORD);
    memcpy(aliased_owner, &machine, sizeof machine); memcpy(before, ram, RAM_BYTES);
    assert(!replay_rng_seed_install(aliased_owner, image, sizeof image, &layout,
                                    scratch_box + 8, source, &calls));
    assert(!calls && !memcmp(before, ram, RAM_BYTES)); erased();
    fresh(); memcpy(before, ram, RAM_BYTES);
    assert(!replay_rng_seed_install(&machine, image, sizeof image, &layout,
                                    ram + RECORD, source, &calls));
    assert(!calls && !memcmp(before, ram, RAM_BYTES));
    fresh(); uint8_t original[4096]; memcpy(original, image, sizeof image);
    assert(!replay_rng_seed_install(&machine, image, sizeof image, &layout,
                                    image + 1024, source, &calls));
    assert(!calls && !memcmp(original, image, sizeof image));
    fresh(); machine.regions[0].ram = (uint8_t *)(UINTPTR_MAX - 16);
    assert(!apply() && !calls); /* Reject before pointer arithmetic/dereference. */
    fresh(); assert(!replay_rng_seed_install(&machine, image, sizeof image, &layout,
                         (uint8_t *)(UINTPTR_MAX - 16), source, &calls) && !calls);
    /* Last legal 48-byte record below 4 GiB: full u64 little-endian pointer,
     * no truncation and no implicit requirement for one giant host mapping. */
    uint8_t tail[4096] = {0};
    fresh(); assert(skr_machine_map_ram(&machine, UINT64_C(0xfffff000), tail,
                                       sizeof tail, 3) == SKR_MACHINE_OK);
    layout.record_address = UINT64_C(0xffffffd0);
    put(ram + BOOT + 0x2d0 + 20, UINT64_C(0xfffff000), 8);
    put(ram + BOOT + 0x2d0 + 28, 4096, 8);
    assert(apply()); record_ok(tail + 4096 - 48);
    /* Native source smoke: only structural assertions, never serialize or
     * print seed material, hash it, or apply a statistical randomness test. */
    fresh(); assert(replay_rng_seed_install(&machine, image, sizeof image, &layout,
                            scratch_box + 8, replay_rng_seed_host, NULL));
    assert(get(ram + RECORD + 8, 4) == 9 && get(ram + RECORD + 12, 4) == 32);
    erased(); memset(ram, 0, RAM_BYTES);
    free(before); free(ram);
    puts("SETUP_RNG_SEED transaction, provider faults, bounds, aliases and scratch erase: PASS");
    return 0;
}
