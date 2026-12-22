/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The persistent translation cache: what may be reused, what must not, what a
 * damaged or foreign file does, and on AArch64 that code taken from the file
 * runs like code just emitted. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "skrillex/x64_run.h"
#include "../source/x64_disk_cache_internal.h"

#define CAP ((size_t)1 << 20)

static char directory[] = "/tmp/skr-dbt-test-XXXXXX";
static char path[128], other[128];
static uint8_t code_bytes[4096];
static uint8_t guest[960];

static size_t file_size(void) {
    struct stat status;
    assert(!stat(path, &status));
    return (size_t)status.st_size;
}

static SkrX64DiskCacheStats stats(void) {
    SkrX64DiskCacheStats value;
    skr_x64_disk_cache_stats(&value);
    return value;
}

static void reopen(size_t cap) {
    skr_x64_disk_cache_close();
    assert(skr_x64_disk_cache_open(path, cap));
}

static SkrX64LiftResult block(SkrX64LiftEnd end, size_t consumed, size_t count) {
    SkrX64LiftResult lift;
    memset(&lift, 0, sizeof lift);
    lift.status = USIR_STATUS_OK;
    lift.end = end;
    lift.bytes_consumed = lift.stop_offset = consumed;
    lift.instruction_count = count;
    return lift;
}

/* Returns the size of the code found, zero on a miss. */
static size_t lookup(uint64_t pc, const uint8_t *bytes, size_t available, size_t limit,
                     int system) {
    const SkrX64DiskKey key = {pc, bytes, available, limit, system};
    SkrX64LiftResult lift;
    const uint8_t *code = NULL;
    size_t size = 0;
    if (!skr_x64_disk_cache_lookup(&key, &lift, &code, &size)) return 0;
    assert(lift.bytes_consumed && lift.bytes_consumed <= available);
    assert(!memcmp(code, code_bytes, size));
    return size;
}

static void store(uint64_t pc, size_t available, size_t limit, const SkrX64LiftResult *lift,
                  size_t code_size) {
    const SkrX64DiskKey key = {pc, guest, available, limit, 1};
    skr_x64_disk_cache_store(&key, lift, code_bytes, code_size);
}

static void check_matching(void) {
    const SkrX64LiftResult branch = block(SKR_X64_LIFT_DIRECT_BRANCH, 12, 3);
    const SkrX64LiftResult boundary = block(SKR_X64_LIFT_MEMORY_BOUNDARY, 7, 2);
    const SkrX64LiftResult open_end = block(SKR_X64_LIFT_UNSUPPORTED, 9, 2);
    const SkrX64LiftResult capped = block(SKR_X64_LIFT_INSTRUCTION_LIMIT, 8, 4);
    uint8_t changed[sizeof guest];

    assert(skr_x64_disk_cache_open(path, CAP));
    assert(!skr_x64_disk_cache_open(path, CAP)); /* one per process */
    assert(!lookup(0x1000, guest, 200, 64, 1));
    store(0x1000, 200, 64, &branch, 64);
    store(0x2000, 200, 64, &boundary, 68);
    store(0x3000, 200, 64, &open_end, 72);
    store(0x4000, 200, 4, &capped, 76);
    for (int pass = 0; pass < 3; ++pass) { /* buffered, flushed, reloaded */
        if (pass == 1) skr_x64_disk_cache_flush();
        if (pass == 2) reopen(CAP);
        assert(lookup(0x1000, guest, 200, 64, 1) == 64);
        assert(lookup(0x1000, guest, 12, 64, 1) == 64); /* only its own bytes matter */
        assert(!lookup(0x1000, guest, 11, 64, 1));
        assert(!lookup(0x1001, guest, 200, 64, 1));
        assert(!lookup(0x1000, guest, 200, 64, 0));
        assert(lookup(0x1000, guest, 200, 8, 1) == 64);
        assert(!lookup(0x1000, guest, 200, 2, 1));
        for (size_t i = 0; i < 13; ++i) {
            memcpy(changed, guest, sizeof changed);
            changed[i] ^= 0x10;
            assert(!lookup(0x1000, changed, 200, 64, 1) == (i < 12));
        }
        /* A block stopped before a memory instruction also depends on it. */
        for (size_t i = 0; i < 24; ++i) {
            memcpy(changed, guest, sizeof changed);
            changed[i] ^= 0x10;
            assert(!lookup(0x2000, changed, 200, 64, 1) == (i < 22));
        }
        assert(lookup(0x3000, guest, 200, 64, 1) == 72);
        assert(!lookup(0x3000, guest, 199, 64, 1));
        assert(lookup(0x4000, guest, 200, 4, 1) == 76);
        assert(!lookup(0x4000, guest, 200, 64, 1)); /* a longer budget goes further */
    }
    assert(stats().loaded == 4 && !stats().rejected);
    skr_x64_disk_cache_close();
}

static void flip(size_t offset) {
    const int fd = open(path, O_RDWR);
    uint8_t byte;
    assert(fd >= 0 && pread(fd, &byte, 1, (off_t)offset) == 1);
    byte ^= 1;
    assert(pwrite(fd, &byte, 1, (off_t)offset) == 1 && !close(fd));
}

static void check_damage(void) {
    const size_t whole = file_size();
    /* A changed code byte: that record is refused, the others stay. */
    flip(whole - 16);
    assert(skr_x64_disk_cache_open(path, CAP));
    assert(stats().loaded == 4);
    assert(!lookup(0x4000, guest, 200, 4, 1) && stats().rejected == 1);
    assert(lookup(0x1000, guest, 200, 64, 1) == 64);
    skr_x64_disk_cache_close();
    flip(whole - 16);

    /* A torn last record is cut off. */
    assert(!truncate(path, (off_t)whole - 10));
    assert(skr_x64_disk_cache_open(path, CAP));
    assert(stats().loaded == 3 && file_size() < whole - 10);
    assert(!lookup(0x4000, guest, 200, 4, 1));
    skr_x64_disk_cache_close();

    /* Written by another binary: discarded. Byte 16 starts the build hash. */
    flip(16);
    assert(skr_x64_disk_cache_open(path, CAP));
    assert(!stats().loaded && !lookup(0x1000, guest, 200, 64, 1));
    skr_x64_disk_cache_close();

    /* Files others could have written are not trusted. */
    assert(!chmod(path, 0666) && !skr_x64_disk_cache_open(path, CAP));
    assert(!chmod(path, 0600));
    assert(!symlink(path, other) && !skr_x64_disk_cache_open(other, CAP));
    assert(!unlink(other));
    assert(!skr_x64_disk_cache_open(directory, CAP));
    assert(!skr_x64_disk_cache_open(path, 4096));
}

static void check_full(void) {
    const size_t cap = (size_t)512 << 10;
    const SkrX64LiftResult branch = block(SKR_X64_LIFT_DIRECT_BRANCH, 12, 3);
    assert(!unlink(path));
    assert(skr_x64_disk_cache_open(path, cap));
    unsigned stored = 0;
    while (!stats().full) store(0x10000 + 16 * stored++, 200, 64, &branch, sizeof code_bytes);
    --stored;
    assert(stored > 100 && stats().stored == stored && file_size() <= cap);
    reopen(cap);
    assert(stats().loaded == stored);
    /* Use a few, then ask for more room than there is. */
    for (unsigned i = 0; i < 10; ++i) assert(lookup(0x10000 + 16 * i, guest, 200, 64, 1));
    store(0x90000, 200, 64, &branch, sizeof code_bytes);
    assert(stats().full == 1);
    skr_x64_disk_cache_close();
    assert(skr_x64_disk_cache_open(path, cap));
    assert(stats().loaded == 10);
    for (unsigned i = 0; i < 10; ++i) assert(lookup(0x10000 + 16 * i, guest, 200, 64, 1));
    store(0x90000, 200, 64, &branch, sizeof code_bytes);
    assert(stats().stored == 1 && lookup(0x90000, guest, 200, 64, 1));
    skr_x64_disk_cache_close();
    assert(!unlink(path));
}

#ifdef __aarch64__
typedef struct Outcome {
    uint64_t rax, instructions;
    SkrX64DiskCacheStats stats;
} Outcome;

static Outcome run(const uint8_t *program, size_t size, int writable, int cached) {
    static uint8_t ram[64];
    SkrX64RunResult result;
    if (cached) assert(skr_x64_disk_cache_open(path, CAP));
    if (writable) { /* self-modifying guest */
        SkrMachine machine = {0};
        assert(size <= sizeof ram);
        memcpy(ram, program, size);
        assert(skr_machine_map_ram(&machine, 0x100000, ram, size,
            SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
        assert(skr_x64_run_machine(&machine, 0x100000, size, 0x100000, NULL, 200,
                                   SKR_X64_RUN_NATIVE, &result) == SKR_X64_RUN_OK);
    } else {
        assert(skr_x64_run_code(program, size, 0x100000, 0x100000, 200,
                                SKR_X64_RUN_NATIVE, &result) == SKR_X64_RUN_OK);
    }
    Outcome outcome = {result.machine.registers[0], result.instructions, {0}};
    if (cached) {
        outcome.stats = stats();
        skr_x64_disk_cache_close();
    }
    return outcome;
}

static void check_execution(void) {
    /* mov ecx,10; xor eax,eax; loop: add eax,1; dec ecx; jne loop; ret */
    static uint8_t loop[] = {0xb9,10,0,0,0,0x31,0xc0,0x83,0xc0,1,0xff,0xc9,0x75,0xf9,0xc3};
    /* Patches the immediate of its own add on every iteration. */
    static const uint8_t smc[] = {0x31,0xc0,0xb9,4,0,0,0,0xbb,1,0,0,0,
        0x83,0xc0,1,0xff,0xc3,0x88,0x1d,0xf7,0xff,0xff,0xff,0xff,0xc9,0x75,0xf1,0xc3};
    const Outcome plain = run(loop, sizeof loop, 0, 0);
    assert(plain.rax == 10);
    const Outcome cold = run(loop, sizeof loop, 0, 1);
    assert(cold.rax == 10 && cold.instructions == plain.instructions);
    assert(cold.stats.stored && !cold.stats.loaded);
    const Outcome warm = run(loop, sizeof loop, 0, 1);
    assert(warm.rax == 10 && warm.instructions == plain.instructions);
    assert(warm.stats.loaded == cold.stats.stored && warm.stats.hits && !warm.stats.stored &&
           !warm.stats.misses);
    /* Changed guest code is translated again. */
    loop[9] = 3;
    const Outcome changed = run(loop, sizeof loop, 0, 1);
    assert(changed.rax == 30 && changed.stats.stored && changed.stats.misses);
    loop[9] = 1;

    const Outcome reference = run(smc, sizeof smc, 1, 0);
    const Outcome first = run(smc, sizeof smc, 1, 1);
    const Outcome second = run(smc, sizeof smc, 1, 1);
    assert(reference.rax == 10 && first.rax == 10 && second.rax == 10);
    assert(first.instructions == reference.instructions &&
           second.instructions == reference.instructions);
    assert(first.stats.stored && second.stats.hits && !second.stats.stored);
    assert(!unlink(path));
}
#endif

int main(void) {
    assert(mkdtemp(directory));
    snprintf(path, sizeof path, "%s/cache", directory);
    snprintf(other, sizeof other, "%s/link", directory);
    for (size_t i = 0; i < sizeof guest; ++i) guest[i] = (uint8_t)(i * 7 + 3);
    for (size_t i = 0; i < sizeof code_bytes; ++i) code_bytes[i] = (uint8_t)(i * 13 + 1);
    check_matching();
    check_damage();
    check_full();
#ifdef __aarch64__
    check_execution();
#endif
    assert(!rmdir(directory));
    printf("x64 disk cache: passed\n");
    return 0;
}
