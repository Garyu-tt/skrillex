/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct.h"
#include "skrillex/linux_bzimage.h"
#include "skrillex/x64_run.h"
#include <string.h>
#ifdef SKR_X64_NATIVE_FIXED_CACHE
#include "x64_native_fixed_cache.h"
#endif

enum {
    PAGE_BYTES = 0x1000,
    TWO_MIB = 0x200000,
    LOW_RAM_END = 0x0009f000,
    RESERVED_END = 0x00100000,
    PML4 = 0x00070000,
    PDPT = 0x00071000,
    PD = 0x00072000,
    GDT = 0x00073000,
    STACK = 0x0008f000,
    BOOT_PARAMS = 0x00090000,
    COMMAND_LINE = 0x00091000,
    KERNEL_BASE = 0x01000000,
    INITRAMFS_BASE = 0x04c00000,
    COARSE_RETIREMENT = 534000,
    EXPECTED_KERNEL_BYTES = 0x01088200,
    EXPECTED_PROTECTED_OFFSET = 0x4000,
    EXPECTED_PROTECTED_BYTES = 0x01084200,
    EXPECTED_ENTRY_OFFSET = 0x4200,
    EXPECTED_INIT_SIZE = 0x03be2000,
    EXPECTED_INITRAMFS_BYTES = 209,
    REPORT_HEADER_WORDS = 16
};
#define EXPECTED_ELF4 UINT32_C(0x464c457f)
#define EXPECTED_CR2 UINT64_C(0x01000000)

#ifdef SKR_LINUX_DIRECT_NATIVE
#define SKR_LINUX_DIRECT_RUN_MODE SKR_X64_RUN_NATIVE
#define SKR_LINUX_DIRECT_MODE_FLAG SKR_LINUX_DIRECT_F_NATIVE
#define SKR_LINUX_DIRECT_EXPECTED_PASS_MASK SKR_LINUX_DIRECT_F_NATIVE_PASS_MASK
#else
#define SKR_LINUX_DIRECT_RUN_MODE SKR_X64_RUN_REFERENCE
#define SKR_LINUX_DIRECT_MODE_FLAG SKR_LINUX_DIRECT_F_REFERENCE
#define SKR_LINUX_DIRECT_EXPECTED_PASS_MASK SKR_LINUX_DIRECT_F_REFERENCE_PASS_MASK
#endif

static const char command_line[] =
    "console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 nokaslr "
    "maxcpus=1 rdinit=/init";
static const uint32_t expected_kernel_sha256[8] = {
    0xd540850b, 0xfbf1beba, 0x3ded6b29, 0x65b9d024,
    0x9b23fbcb, 0x3e90e7dc, 0x0845ac7a, 0xd86bc861
};
static const uint32_t expected_initramfs_sha256[8] = {
    0x1d4f4689, 0x3301bd15, 0xc214524d, 0xab0e44c3,
    0x3d79cf54, 0x9bc0bb14, 0x711ab222, 0x4b548d40
};

typedef struct Sha256 {
    uint32_t h[8];
    uint64_t bytes;
    uint8_t block[64];
    size_t used;
} Sha256;

typedef struct DirectIo {
    uint8_t regs[8];
    uint8_t divisor_low;
    uint8_t divisor_high;
} DirectIo;

static uint32_t rotr32(uint32_t value, unsigned count) {
    return value >> count | value << (32u - count);
}

static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
           (uint32_t)p[2] << 8 | p[3];
}

static void sha256_block(Sha256 *state, const uint8_t block[64]) {
    static const uint32_t constants[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
        0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
        0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
        0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
        0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
        0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
        0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
        0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
    };
    uint32_t words[64];
    for (unsigned i = 0; i < 16; ++i) words[i] = be32(block + i * 4u);
    for (unsigned i = 16; i < 64; ++i) {
        const uint32_t a = rotr32(words[i - 15], 7) ^
                           rotr32(words[i - 15], 18) ^ (words[i - 15] >> 3);
        const uint32_t b = rotr32(words[i - 2], 17) ^
                           rotr32(words[i - 2], 19) ^ (words[i - 2] >> 10);
        words[i] = words[i - 16] + a + words[i - 7] + b;
    }
    uint32_t a = state->h[0], b = state->h[1], c = state->h[2], d = state->h[3];
    uint32_t e = state->h[4], f = state->h[5], g = state->h[6], h = state->h[7];
    for (unsigned i = 0; i < 64; ++i) {
        const uint32_t upper = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        const uint32_t choose = (e & f) ^ (~e & g);
        const uint32_t first = h + upper + choose + constants[i] + words[i];
        const uint32_t lower = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        const uint32_t second = lower + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + first;
        d = c; c = b; b = a; a = first + second;
    }
    state->h[0] += a; state->h[1] += b; state->h[2] += c; state->h[3] += d;
    state->h[4] += e; state->h[5] += f; state->h[6] += g; state->h[7] += h;
}

static void sha256_init(Sha256 *state) {
    *state = (Sha256){.h = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                            0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}};
}

static void sha256_update(Sha256 *state, const uint8_t *bytes, size_t size) {
    state->bytes += size;
    while (size) {
        size_t part = sizeof state->block - state->used;
        if (part > size) part = size;
        memcpy(state->block + state->used, bytes, part);
        state->used += part;
        bytes += part;
        size -= part;
        if (state->used == sizeof state->block) {
            sha256_block(state, state->block);
            state->used = 0;
        }
    }
}

static void sha256_finish(Sha256 *state, uint32_t output[8]) {
    const uint64_t bits = state->bytes * 8;
    state->block[state->used++] = 0x80;
    if (state->used > 56) {
        memset(state->block + state->used, 0, 64 - state->used);
        sha256_block(state, state->block);
        state->used = 0;
    }
    memset(state->block + state->used, 0, 56 - state->used);
    for (unsigned i = 0; i < 8; ++i)
        state->block[63 - i] = (uint8_t)(bits >> (8u * i));
    sha256_block(state, state->block);
    memcpy(output, state->h, 8 * sizeof output[0]);
}

static void sha256(const uint8_t *bytes, size_t size, uint32_t output[8]) {
    Sha256 state;
    sha256_init(&state);
    sha256_update(&state, bytes, size);
    sha256_finish(&state, output);
}

static void put64(uint8_t *bytes, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) bytes[i] = (uint8_t)(value >> (8u * i));
}

static uint32_t get32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
           (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static void report64(uint32_t *words, unsigned low_word, uint64_t value) {
    words[low_word] = (uint32_t)value;
    words[low_word + 1] = (uint32_t)(value >> 32);
}

uint32_t skr_linux_direct_report_crc32c(const uint32_t *words, size_t word_count) {
    uint32_t crc = ~UINT32_C(0);
    if (!words && word_count) return 0;
    for (size_t i = 0; i < word_count; ++i) {
        uint32_t value = words[i];
        for (unsigned byte = 0; byte < 4; ++byte) {
            crc ^= (uint8_t)value;
            value >>= 8;
            for (unsigned bit = 0; bit < 8; ++bit)
                crc = crc >> 1 ^ ((UINT32_C(0) - (crc & 1u)) &
                                  UINT32_C(0x82f63b78));
        }
    }
    return ~crc;
}

static void initialize_report(SkrLinuxDirectReport *report, uint32_t generation) {
    memset(report, 0, sizeof *report);
    uint32_t *r = report->words;
    r[SKR_LD_R_MAGIC] = SKR_LINUX_DIRECT_REPORT_MAGIC;
    r[SKR_LD_R_ABI_VERSION] = 1;
    r[SKR_LD_R_WORD_COUNT] = SKR_LINUX_DIRECT_REPORT_WORDS;
    r[SKR_LD_R_HEADER_WORDS] = REPORT_HEADER_WORDS;
    r[SKR_LD_R_PROFILE] = SKR_LINUX_DIRECT_PROFILE;
    r[SKR_LD_R_BUDGET] = SKR_LINUX_DIRECT_INSTRUCTION_BUDGET;
    r[SKR_LD_R_RUN_MODE] = SKR_LINUX_DIRECT_RUN_MODE;
    r[SKR_LD_R_CACHE_ENTRIES] = 0;
    r[SKR_LD_R_GENERATION] = generation;
    r[SKR_LD_R_EXPECTED_ELF4] = EXPECTED_ELF4;
    report64(r, SKR_LD_R_EXPECTED_CR2_LO, EXPECTED_CR2);
    r[SKR_LD_R_KERNEL_BYTES] = EXPECTED_KERNEL_BYTES;
    r[SKR_LD_R_PROTECTED_OFFSET] = EXPECTED_PROTECTED_OFFSET;
    r[SKR_LD_R_PROTECTED_BYTES] = EXPECTED_PROTECTED_BYTES;
    r[SKR_LD_R_ENTRY_OFFSET] = EXPECTED_ENTRY_OFFSET;
    r[SKR_LD_R_KERNEL_BASE] = KERNEL_BASE;
    r[SKR_LD_R_KERNEL_END] = KERNEL_BASE + EXPECTED_PROTECTED_BYTES;
    r[SKR_LD_R_INIT_SIZE] = EXPECTED_INIT_SIZE;
    r[SKR_LD_R_KERNEL_RESERVATION_END] = KERNEL_BASE + EXPECTED_INIT_SIZE;
    r[SKR_LD_R_INITRAMFS_BASE] = INITRAMFS_BASE;
    r[SKR_LD_R_INITRAMFS_BYTES] = EXPECTED_INITRAMFS_BYTES;
    r[SKR_LD_R_INITRAMFS_END] = INITRAMFS_BASE + EXPECTED_INITRAMFS_BYTES;
    r[SKR_LD_R_GUEST_BASE] = 0;
    r[SKR_LD_R_GUEST_BYTES] = SKR_LINUX_DIRECT_GUEST_BYTES;
    r[SKR_LD_R_GUEST_END] = SKR_LINUX_DIRECT_GUEST_BYTES;
    r[SKR_LD_R_LOW_RAM_BASE] = 0;
    r[SKR_LD_R_LOW_RAM_END] = LOW_RAM_END;
    r[SKR_LD_R_RESERVED_BASE] = LOW_RAM_END;
    r[SKR_LD_R_RESERVED_END] = RESERVED_END;
    r[SKR_LD_R_HIGH_RAM_BASE] = RESERVED_END;
    r[SKR_LD_R_HIGH_RAM_END] = SKR_LINUX_DIRECT_GUEST_BYTES;
    r[SKR_LD_R_PML4] = PML4;
    r[SKR_LD_R_PDPT] = PDPT;
    r[SKR_LD_R_PD] = PD;
    r[SKR_LD_R_GDT] = GDT;
    r[SKR_LD_R_STACK] = STACK;
    r[SKR_LD_R_BOOT_PARAMS] = BOOT_PARAMS;
    r[SKR_LD_R_COMMAND_LINE] = COMMAND_LINE;
}

static void finish_report(SkrLinuxDirectReport *report,
                          SkrLinuxDirectStatus status,
                          SkrLinuxDirectStopReason reason) {
    report->words[SKR_LD_R_STATUS] = status;
    report->words[SKR_LD_R_STOP_REASON] = reason;
    report->words[SKR_LD_R_CRC32C] = skr_linux_direct_report_crc32c(
        report->words, SKR_LINUX_DIRECT_REPORT_CRC_WORD);
}

static int equal8(const uint32_t *a, const uint32_t *b) {
    uint32_t difference = 0;
    for (unsigned i = 0; i < 8; ++i) difference |= a[i] ^ b[i];
    return difference == 0;
}

static int overlap(const void *a, size_t a_size, const void *b, size_t b_size) {
    const uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    if (!a_size || !b_size) return 0;
    if (a_size - 1 > UINTPTR_MAX - x || b_size - 1 > UINTPTR_MAX - y) return 1;
    return x <= y + b_size - 1 && y <= x + a_size - 1;
}

static SkrMachineStatus direct_ports(void *opaque, uint16_t port,
                                     unsigned width, unsigned write,
                                     uint32_t *value) {
    DirectIo *io = opaque;
    if (width != 1) return SKR_MACHINE_DEVICE_FAULT;
    if (port == 0x80) {
        if (!write) *value = 0;
        return SKR_MACHINE_OK;
    }
    if (port < 0x3f8 || port > 0x3ff) return SKR_MACHINE_DEVICE_FAULT;
    const unsigned reg = port - 0x3f8;
    if (reg < 2 && (io->regs[3] & 0x80)) {
        uint8_t *divisor = reg ? &io->divisor_high : &io->divisor_low;
        if (write) *divisor = (uint8_t)*value;
        else *value = *divisor;
    } else if (write) {
        if (reg && reg != 5 && reg != 6) io->regs[reg] = (uint8_t)*value;
    } else {
        *value = reg == 0 ? 0 : reg == 2 ? 1 : reg == 5 ? 0x60 :
                 reg == 6 ? 0xb0 : io->regs[reg];
    }
    return SKR_MACHINE_OK;
}

static int canonical(uint64_t address) {
    return address <= UINT64_C(0x00007fffffffffff) ||
           address >= UINT64_C(0xffff800000000000);
}

#ifdef SKR_LINUX_DIRECT_PROGRESS
enum {
    PROGRESS_CHUNK_BYTES = 0x00100000,
    PROGRESS_RUNNER_INSTRUCTION_INTERVAL = 8192,
    PROGRESS_RUNNER_LOOP_INTERVAL = 1024
};

typedef struct LinuxDirectRunnerProgress {
    SkrLinuxDirectProgressObserver observer;
    void *observer_context;
    uint64_t retired_before;
    uint32_t runner_calls;
    uint32_t *heartbeat;
} LinuxDirectRunnerProgress;

static void observe_progress(SkrLinuxDirectProgressObserver observer,
                             void *observer_context, uint32_t phase,
                             uint32_t runner_status, uint64_t retired,
                             uint32_t runner_calls, uint32_t *heartbeat,
                             uint64_t rip) {
    if (!observer) return;
    SkrLinuxDirectProgress progress = {
        .phase = phase,
        .runner_status = runner_status,
        .retired = retired,
        .runner_calls = runner_calls,
        .heartbeat = ++*heartbeat,
        .rip = rip
    };
    observer(observer_context, &progress);
}

static void observe_runner(void *opaque, const SkrX64RunResult *result,
                           size_t loop_iterations) {
    LinuxDirectRunnerProgress *progress = opaque;
    (void)loop_iterations;
    observe_progress(progress->observer, progress->observer_context,
                     SKR_LINUX_DIRECT_PROGRESS_RUNNER, SKR_X64_RUN_OK,
                     progress->retired_before + result->instructions,
                     progress->runner_calls, progress->heartbeat,
                     result->guest_pc);
}

static void sha256_with_progress(
    const uint8_t *bytes, size_t size, uint32_t output[8],
    SkrLinuxDirectProgressObserver observer, void *observer_context,
    uint32_t *heartbeat) {
    Sha256 state;
    sha256_init(&state);
    size_t processed = 0;
    while (processed < size) {
        size_t chunk = size - processed;
        if (chunk > PROGRESS_CHUNK_BYTES) chunk = PROGRESS_CHUNK_BYTES;
        sha256_update(&state, bytes + processed, chunk);
        processed += chunk;
        observe_progress(observer, observer_context,
                         SKR_LINUX_DIRECT_PROGRESS_HASH_PROGRESS, 0,
                         processed, 0, heartbeat, 0);
    }
    sha256_finish(&state, output);
}

static void zero_with_progress(
    uint8_t *bytes, size_t size, SkrLinuxDirectProgressObserver observer,
    void *observer_context, uint32_t *heartbeat) {
    size_t processed = 0;
    while (processed < size) {
        size_t chunk = size - processed;
        if (chunk > PROGRESS_CHUNK_BYTES) chunk = PROGRESS_CHUNK_BYTES;
        memset(bytes + processed, 0, chunk);
        processed += chunk;
        observe_progress(observer, observer_context,
                         SKR_LINUX_DIRECT_PROGRESS_GUEST_ZERO_PROGRESS, 0,
                         processed, 0, heartbeat, 0);
    }
}

static void copy_kernel_with_progress(
    uint8_t *destination, const uint8_t *source, size_t size,
    SkrLinuxDirectProgressObserver observer, void *observer_context,
    uint32_t *heartbeat) {
    size_t processed = 0;
    while (processed < size) {
        size_t chunk = size - processed;
        if (chunk > PROGRESS_CHUNK_BYTES) chunk = PROGRESS_CHUNK_BYTES;
        memcpy(destination + processed, source + processed, chunk);
        processed += chunk;
        observe_progress(observer, observer_context,
                         SKR_LINUX_DIRECT_PROGRESS_KERNEL_COPY_PROGRESS, 0,
                         processed, 0, heartbeat, 0);
    }
}

static SkrLinuxDirectStatus linux_direct_elf4_progress_impl(
    const SkrLinuxDirectInputs *inputs, SkrLinuxDirectReport *report,
    SkrLinuxDirectProgressObserver observer, void *observer_context
#ifdef SKR_X64_NATIVE_PROFILE
    ,uint8_t *profile,size_t capacity
#endif
    ) {
#ifdef SKR_X64_NATIVE_PROFILE
    if(profile && capacity>=SKR_PROFILE_WIRE_BYTES)
        memset(profile,0,SKR_PROFILE_WIRE_BYTES);
#endif
    uint32_t progress_heartbeat = 0;
#else
SkrLinuxDirectStatus skr_linux_direct_elf4(const SkrLinuxDirectInputs *inputs,
                                           SkrLinuxDirectReport *report) {
#endif
    if (!report) return SKR_LINUX_DIRECT_INVALID_ARGUMENT;
    initialize_report(report, inputs ? inputs->generation : 0);
    uint32_t *r = report->words;
#ifdef SKR_LINUX_DIRECT_PROGRESS
    observe_progress(observer, observer_context,
                     SKR_LINUX_DIRECT_PROGRESS_REPORT_INITIALIZED, 0, 0, 0,
                     &progress_heartbeat, 0);
#endif
    if (!inputs || !inputs->kernel || !inputs->initramfs || !inputs->guest ||
        inputs->generation != 1 || inputs->kernel_size != EXPECTED_KERNEL_BYTES ||
        inputs->initramfs_size != EXPECTED_INITRAMFS_BYTES ||
        inputs->guest_size != SKR_LINUX_DIRECT_GUEST_BYTES ||
        overlap(inputs->kernel, inputs->kernel_size,
                inputs->initramfs, inputs->initramfs_size) ||
        overlap(inputs->guest, inputs->guest_size,
                inputs->kernel, inputs->kernel_size) ||
        overlap(inputs->guest, inputs->guest_size,
                inputs->initramfs, inputs->initramfs_size)) {
        finish_report(report, SKR_LINUX_DIRECT_INVALID_ARGUMENT,
                      SKR_LINUX_DIRECT_STOP_NONE);
        return SKR_LINUX_DIRECT_INVALID_ARGUMENT;
    }

    uint32_t kernel_hash[8], initramfs_hash[8];
#ifdef SKR_LINUX_DIRECT_PROGRESS
    observe_progress(observer, observer_context,
                     SKR_LINUX_DIRECT_PROGRESS_HASH_BEGIN, 0, 0, 0,
                     &progress_heartbeat, 0);
    sha256_with_progress(inputs->kernel, inputs->kernel_size, kernel_hash,
                         observer, observer_context, &progress_heartbeat);
#else
    sha256(inputs->kernel, inputs->kernel_size, kernel_hash);
#endif
    sha256(inputs->initramfs, inputs->initramfs_size, initramfs_hash);
#ifdef SKR_LINUX_DIRECT_PROGRESS
    observe_progress(observer, observer_context,
                     SKR_LINUX_DIRECT_PROGRESS_HASH_DONE, 0,
                     inputs->kernel_size + inputs->initramfs_size, 0,
                     &progress_heartbeat, 0);
#endif
    memcpy(r + SKR_LD_R_KERNEL_SHA256, kernel_hash, sizeof kernel_hash);
    memcpy(r + SKR_LD_R_INITRAMFS_SHA256, initramfs_hash, sizeof initramfs_hash);
    if (!equal8(kernel_hash, expected_kernel_sha256) ||
        !equal8(initramfs_hash, expected_initramfs_sha256)) {
        finish_report(report, SKR_LINUX_DIRECT_HASH_MISMATCH,
                      SKR_LINUX_DIRECT_STOP_NONE);
        return SKR_LINUX_DIRECT_HASH_MISMATCH;
    }
    r[SKR_LD_R_FLAGS] |= SKR_LINUX_DIRECT_F_HASHES;

    SkrLinuxBzImage image;
    if (skr_linux_bzimage_inspect_header(inputs->kernel, inputs->kernel_size,
            inputs->kernel_size, &image) != SKR_LINUX_BZIMAGE_OK ||
        image.protected_offset != EXPECTED_PROTECTED_OFFSET ||
        image.protected_size != EXPECTED_PROTECTED_BYTES ||
        image.entry_offset - image.protected_offset != 0x200 ||
        image.preferred_address != KERNEL_BASE ||
        image.kernel_alignment != KERNEL_BASE ||
        image.init_size != EXPECTED_INIT_SIZE || !image.relocatable_kernel ||
        KERNEL_BASE + image.init_size > INITRAMFS_BASE) {
        finish_report(report, SKR_LINUX_DIRECT_IMAGE_REJECTED,
                      SKR_LINUX_DIRECT_STOP_NONE);
        return SKR_LINUX_DIRECT_IMAGE_REJECTED;
    }

#ifdef SKR_LINUX_DIRECT_PROGRESS
    zero_with_progress(inputs->guest, inputs->guest_size, observer,
                       observer_context, &progress_heartbeat);
    observe_progress(observer, observer_context,
                     SKR_LINUX_DIRECT_PROGRESS_GUEST_ZERO_DONE, 0,
                     inputs->guest_size, 0, &progress_heartbeat, 0);
#else
    memset(inputs->guest, 0, inputs->guest_size);
#endif
    const SkrLinuxE820Entry map[] = {
        {0, LOW_RAM_END, SKR_LINUX_E820_RAM},
        {LOW_RAM_END, RESERVED_END - LOW_RAM_END, SKR_LINUX_E820_RESERVED},
        {RESERVED_END, SKR_LINUX_DIRECT_GUEST_BYTES - RESERVED_END,
         SKR_LINUX_E820_RAM}
    };
    const SkrLinuxBzImageOptions options = {
        .command_line_address = COMMAND_LINE,
        .initrd_address = INITRAMFS_BASE,
        .initrd_size = EXPECTED_INITRAMFS_BYTES
    };
    if (skr_linux_bzimage_build_zero_page_options(
            inputs->kernel, inputs->kernel_size, inputs->kernel_size,
            map, sizeof map / sizeof map[0], &options,
            inputs->guest + BOOT_PARAMS) != SKR_LINUX_BZIMAGE_OK ||
        sizeof command_line > PAGE_BYTES ||
        KERNEL_BASE + image.protected_size > INITRAMFS_BASE) {
        finish_report(report, SKR_LINUX_DIRECT_LAYOUT_REJECTED,
                      SKR_LINUX_DIRECT_STOP_NONE);
        return SKR_LINUX_DIRECT_LAYOUT_REJECTED;
    }
    memcpy(inputs->guest + COMMAND_LINE, command_line, sizeof command_line);
#ifdef SKR_LINUX_DIRECT_PROGRESS
    copy_kernel_with_progress(
        inputs->guest + KERNEL_BASE,
        inputs->kernel + image.protected_offset, image.protected_size,
        observer, observer_context, &progress_heartbeat);
#else
    memcpy(inputs->guest + KERNEL_BASE,
           inputs->kernel + image.protected_offset, image.protected_size);
#endif
    memcpy(inputs->guest + INITRAMFS_BASE,
           inputs->initramfs, inputs->initramfs_size);
    put64(inputs->guest + PML4, PDPT | 3u);
    put64(inputs->guest + PDPT, PD | 3u);
    for (unsigned page = 0; page < 512; ++page)
        put64(inputs->guest + PD + page * 8u,
              (uint64_t)page * TWO_MIB | 0x83u);
    put64(inputs->guest + GDT + 16, UINT64_C(0x00af9b000000ffff));
    put64(inputs->guest + GDT + 24, UINT64_C(0x00cf93000000ffff));
    r[SKR_LD_R_FLAGS] |= SKR_LINUX_DIRECT_F_LAYOUT |
                         SKR_LINUX_DIRECT_MODE_FLAG |
                         SKR_LINUX_DIRECT_F_CACHE_ZERO;
#ifdef SKR_LINUX_DIRECT_PROGRESS
    observe_progress(observer, observer_context,
                     SKR_LINUX_DIRECT_PROGRESS_LAYOUT_DONE, 0,
                     image.protected_size, 0, &progress_heartbeat, 0);
#endif

    SkrMachine machine = {0};
    SkrX64Lapic lapic = {0};
    DirectIo io = {0};
    if (skr_machine_map_ram(&machine, 0, inputs->guest, inputs->guest_size,
            SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) !=
            SKR_MACHINE_OK ||
        skr_x64_lapic_map(&lapic, &machine, SKR_X64_LAPIC_BASE) !=
            SKR_MACHINE_OK) {
        finish_report(report, SKR_LINUX_DIRECT_MACHINE_REJECTED,
                      SKR_LINUX_DIRECT_STOP_NONE);
        return SKR_LINUX_DIRECT_MACHINE_REJECTED;
    }
    const SkrX64MmuConfig paging = {
        .cr3 = PML4,
        .physical_address_bits = 36,
        .write_protect = 1,
        .nx_enabled = 1,
        .cr4 = SKR_X64_CR4_PAE | SKR_X64_CR4_PSE
    };
#ifdef SKR_LINUX_DIRECT_PROGRESS
    LinuxDirectRunnerProgress runner_progress = {
        .observer = observer,
        .observer_context = observer_context,
        .heartbeat = &progress_heartbeat
    };
#endif
    const SkrX64SystemConfig system = {
        .idt = {.cs = 16, .ss = 24, .gdtr_base = GDT,
                .gdtr_limit = 31, .gdtr_loaded = 1},
        .lapic = &lapic,
        .port_io = direct_ports,
        .port_io_context = &io
#ifdef SKR_LINUX_DIRECT_PROGRESS
        , .progress_observer = observe_runner
        , .progress_context = &runner_progress
        , .progress_instruction_interval =
              PROGRESS_RUNNER_INSTRUCTION_INTERVAL
        , .progress_loop_interval = PROGRESS_RUNNER_LOOP_INTERVAL
#endif
    };
    SkrX64SystemState state = {
        .registers = {[4] = STACK, [6] = BOOT_PARAMS},
        .rip = KERNEL_BASE + 0x200,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };

    uint64_t retired = 0, exception_entries = 0;
    unsigned calls = 0;
    int page_fault_seen = 0;
    SkrX64RunStatus run_status = SKR_X64_RUN_INVALID_ARGUMENT;
    SkrX64RunResult result = {0};
    SkrLinuxDirectStatus final_status = SKR_LINUX_DIRECT_RUNNER_STOP;
    SkrLinuxDirectStopReason stop_reason = SKR_LINUX_DIRECT_STOP_RUNNER;
#ifdef SKR_LINUX_DIRECT_PROGRESS
    observe_progress(observer, observer_context,
                     SKR_LINUX_DIRECT_PROGRESS_RUNNER_BEGIN, 0, 0, 0,
                     &progress_heartbeat, state.rip);
#endif
#ifdef SKR_X64_NATIVE_FIXED_CACHE
    SkrX64FixedCacheSession fixed_session = {0};
    const int fixed_session_open = skr_x64_fixed_session_begin(&fixed_session);
    if (!fixed_session_open) {
        finish_report(report, SKR_LINUX_DIRECT_RUNNER_STOP, SKR_LINUX_DIRECT_STOP_RUNNER);
        return SKR_LINUX_DIRECT_RUNNER_STOP;
    }
#endif
    while (retired < SKR_LINUX_DIRECT_INSTRUCTION_BUDGET) {
        const size_t remaining =
            SKR_LINUX_DIRECT_INSTRUCTION_BUDGET - (size_t)retired;
        const size_t step = retired < COARSE_RETIREMENT
            ? (size_t)(COARSE_RETIREMENT - retired) : 1;
        const size_t call_budget = step < remaining ? step : remaining;
        const uint64_t old_rip = state.rip;
        const uint64_t old_rcx = state.registers[1];
        const uint64_t code_start = state.rip >> 63
            ? UINT64_C(0xffff800000000000) : 0;
        if (!canonical(state.rip)) break;
        ++calls;
#ifdef SKR_LINUX_DIRECT_PROGRESS
        runner_progress.retired_before = retired;
        runner_progress.runner_calls = calls;
#endif
#ifdef SKR_X64_NATIVE_FIXED_CACHE
        run_status = skr_x64_fixed_session_run(&fixed_session,
            &machine, &paging, &system, code_start,
            (size_t)(UINT64_C(1) << 47), &state, call_budget, &result);
#else
        run_status = skr_x64_run_system(
            &machine, &paging, &system, code_start,
            (size_t)(UINT64_C(1) << 47), &state, call_budget,
            SKR_LINUX_DIRECT_RUN_MODE, &result);
#endif
        retired += result.instructions;
        exception_entries += result.exception_entries;
#ifdef SKR_X64_NATIVE_PROFILE_LIVE
        if (profile && observer_context && (calls==1 || !(calls&255u))) {
            uint8_t sample[SKR_PROFILE_WIRE_BYTES];
            if(skr_x64_fixed_session_profile(&fixed_session,sample,sizeof sample)==sizeof sample)
                skr_linux_direct_live_observe(observer_context,sample,sizeof sample,inputs->generation);
        }
#endif
#ifdef SKR_LINUX_DIRECT_PROGRESS
        /* After the coarse call, profile14 intentionally uses budget-one
         * calls. Journal at most every 256 returns to avoid thousands of
         * cache cleans while retaining terminal and coarse-call visibility. */
        if (skr_linux_direct_progress_return_due(
                call_budget, calls, (uint32_t)run_status))
            observe_progress(observer, observer_context,
                             SKR_LINUX_DIRECT_PROGRESS_RUNNER_RETURN,
                             (uint32_t)run_status, retired, calls,
                             &progress_heartbeat, state.rip);
#endif
        if (result.exception_entries &&
            result.interrupt_vector == SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR &&
            state.cr2 == EXPECTED_CR2) {
            page_fault_seen = 1;
            r[SKR_LD_R_EXCEPTION_VECTOR] = result.interrupt_vector;
            r[SKR_LD_R_INTERRUPT_STATUS] = result.interrupt_status;
        }
        const uint32_t elf4 = get32(inputs->guest + KERNEL_BASE);
        if (page_fault_seen && elf4 == EXPECTED_ELF4 &&
            !state.page_fault_active && !result.machine.exception) {
            final_status = SKR_LINUX_DIRECT_PASS;
            stop_reason = SKR_LINUX_DIRECT_STOP_REQUESTED_CHECKPOINT;
            break;
        }
        if (run_status == SKR_X64_RUN_BUDGET_EXHAUSTED) {
            if (result.instructions ||
                (state.rip == old_rip && state.registers[1] < old_rcx))
                continue;
            final_status = SKR_LINUX_DIRECT_NO_PROGRESS;
            stop_reason = SKR_LINUX_DIRECT_STOP_NO_PROGRESS;
            break;
        }
        if (run_status == SKR_X64_RUN_INVALID_PC && canonical(state.rip) &&
            (state.rip >> 63) != (code_start >> 63) && result.instructions)
            continue;
        break;
    }
#ifdef SKR_X64_NATIVE_FIXED_CACHE
#if defined(SKR_X64_NATIVE_PROFILE) && defined(SKR_LINUX_DIRECT_PROGRESS)
    if(profile && capacity>=SKR_PROFILE_WIRE_BYTES) {
#ifdef SKR_X64_NATIVE_PROFILE_LIVE
        if(skr_x64_fixed_session_profile(&fixed_session,profile,capacity)==SKR_PROFILE_WIRE_BYTES && observer_context)
            skr_linux_direct_live_observe(observer_context,profile,SKR_PROFILE_WIRE_BYTES,inputs->generation);
#else
        (void)skr_x64_fixed_session_profile(&fixed_session,profile,capacity);
#endif
    }
#endif
#ifdef SKR_X64_NATIVE_PROFILE_TIMED
    SkrStageClock timing;
    if(profile&&observer_context&&skr_x64_fixed_session_timing(&fixed_session,&timing))
        skr_linux_direct_timing_observe(observer_context,&timing);
#endif
    if (!skr_x64_fixed_session_end(&fixed_session)) {
        finish_report(report, SKR_LINUX_DIRECT_RUNNER_STOP, SKR_LINUX_DIRECT_STOP_RUNNER);
        return SKR_LINUX_DIRECT_RUNNER_STOP;
    }
#endif
    if (retired >= SKR_LINUX_DIRECT_INSTRUCTION_BUDGET &&
        final_status != SKR_LINUX_DIRECT_PASS) {
        final_status = SKR_LINUX_DIRECT_BUDGET_EXHAUSTED;
        stop_reason = SKR_LINUX_DIRECT_STOP_BUDGET;
    }
#ifdef SKR_LINUX_DIRECT_PROGRESS
    observe_progress(observer, observer_context,
                     SKR_LINUX_DIRECT_PROGRESS_FINALIZE,
                     (uint32_t)run_status, retired, calls,
                     &progress_heartbeat, state.rip);
#endif

    report64(r, SKR_LD_R_RETIRED_LO, retired);
    r[SKR_LD_R_RUNNER_CALLS] = calls;
    r[SKR_LD_R_RUNNER_STATUS] = run_status;
    r[SKR_LD_R_PAGE_FAULT_SEEN] = (uint32_t)page_fault_seen;
    r[SKR_LD_R_EXCEPTION_ENTRIES] = (uint32_t)exception_entries;
    report64(r, SKR_LD_R_CR2_LO, state.cr2);
    r[SKR_LD_R_PAGE_FAULT_ACTIVE] = state.page_fault_active;
    report64(r, SKR_LD_R_PAGE_FAULT_RETURN_RSP_LO,
             state.page_fault_return_rsp);
    r[SKR_LD_R_PENDING_EXCEPTION] =
        state.page_fault_active || result.machine.exception;
    r[SKR_LD_R_STOP_OPCODE] = result.stop_opcode;
    r[SKR_LD_R_IR_STATUS] = result.ir_status;
    r[SKR_LD_R_MMU_STATUS] = result.mmu_status;
    r[SKR_LD_R_MEMORY_STATUS] = result.memory_status;
    report64(r, SKR_LD_R_RIP_LO, state.rip);
    report64(r, SKR_LD_R_RSP_LO, state.registers[4]);
    r[SKR_LD_R_RFLAGS_LO] = (uint32_t)state.rflags;
    if (state.rip <= inputs->guest_size - 4)
        r[SKR_LD_R_STOP_BYTES] =
            get32(inputs->guest + (size_t)state.rip);
    r[SKR_LD_R_ELF4] = get32(inputs->guest + KERNEL_BASE);
    if (page_fault_seen)
        r[SKR_LD_R_FLAGS] |= SKR_LINUX_DIRECT_F_PAGE_FAULT;
    if (r[SKR_LD_R_ELF4] == EXPECTED_ELF4)
        r[SKR_LD_R_FLAGS] |= SKR_LINUX_DIRECT_F_ELF4;
    if (!r[SKR_LD_R_PENDING_EXCEPTION])
        r[SKR_LD_R_FLAGS] |= SKR_LINUX_DIRECT_F_NO_PENDING;
    if (stop_reason == SKR_LINUX_DIRECT_STOP_REQUESTED_CHECKPOINT)
        r[SKR_LD_R_FLAGS] |= SKR_LINUX_DIRECT_F_CHECKPOINT;
    if (retired <= SKR_LINUX_DIRECT_INSTRUCTION_BUDGET)
        r[SKR_LD_R_FLAGS] |= SKR_LINUX_DIRECT_F_BOUNDED;
    if (r[SKR_LD_R_FLAGS] != SKR_LINUX_DIRECT_EXPECTED_PASS_MASK)
        final_status = SKR_LINUX_DIRECT_PREDICATE_FAILED;
    finish_report(report, final_status, stop_reason);
    return final_status;
}

#ifdef SKR_LINUX_DIRECT_PROGRESS
SkrLinuxDirectStatus skr_linux_direct_elf4(const SkrLinuxDirectInputs *inputs,
                                           SkrLinuxDirectReport *report) {
    return linux_direct_elf4_progress_impl(inputs, report, NULL, NULL
#ifdef SKR_X64_NATIVE_PROFILE
        ,NULL,0
#endif
        );
}

SkrLinuxDirectStatus skr_linux_direct_elf4_progress(
    const SkrLinuxDirectInputs *inputs, SkrLinuxDirectReport *report,
    SkrLinuxDirectProgressObserver observer, void *observer_context) {
    return linux_direct_elf4_progress_impl(
        inputs, report, observer, observer_context
#ifdef SKR_X64_NATIVE_PROFILE
        ,NULL,0
#endif
        );
}
#ifdef SKR_X64_NATIVE_PROFILE
SkrLinuxDirectStatus skr_linux_direct_elf4_profile(
    const SkrLinuxDirectInputs *inputs,SkrLinuxDirectReport *report,
    SkrLinuxDirectProgressObserver observer,void *observer_context,
    uint8_t *profile,size_t capacity)
{
    if(!profile || capacity<SKR_PROFILE_WIRE_BYTES)
        return SKR_LINUX_DIRECT_INVALID_ARGUMENT;
    return linux_direct_elf4_progress_impl(inputs,report,observer,observer_context,
                                         profile,capacity);
}
#endif
#endif

int skr_linux_direct_report_valid(const SkrLinuxDirectReport *report) {
    if (!report ||
        report->words[SKR_LD_R_MAGIC] != SKR_LINUX_DIRECT_REPORT_MAGIC ||
        report->words[SKR_LD_R_ABI_VERSION] != 1 ||
        report->words[SKR_LD_R_WORD_COUNT] != SKR_LINUX_DIRECT_REPORT_WORDS ||
        report->words[SKR_LD_R_HEADER_WORDS] != REPORT_HEADER_WORDS ||
        report->words[SKR_LD_R_PROFILE] != SKR_LINUX_DIRECT_PROFILE ||
        report->words[SKR_LD_R_RESERVED_83] ||
        report->words[SKR_LD_R_RESERVED_84] ||
        report->words[SKR_LD_R_RESERVED_85])
        return 0;
    return report->words[SKR_LD_R_CRC32C] ==
        skr_linux_direct_report_crc32c(
            report->words, SKR_LINUX_DIRECT_REPORT_CRC_WORD);
}

int skr_linux_direct_report_passed(const SkrLinuxDirectReport *report) {
    if (!skr_linux_direct_report_valid(report)) return 0;
    const uint32_t *r = report->words;
    if (r[SKR_LD_R_STATUS] != SKR_LINUX_DIRECT_PASS ||
        r[SKR_LD_R_STOP_REASON] != SKR_LINUX_DIRECT_STOP_REQUESTED_CHECKPOINT ||
        r[SKR_LD_R_FLAGS] != SKR_LINUX_DIRECT_EXPECTED_PASS_MASK ||
        r[SKR_LD_R_BUDGET] != SKR_LINUX_DIRECT_INSTRUCTION_BUDGET ||
        r[SKR_LD_R_RUNNER_STATUS] != SKR_X64_RUN_BUDGET_EXHAUSTED ||
        r[SKR_LD_R_RUN_MODE] != SKR_LINUX_DIRECT_RUN_MODE ||
        r[SKR_LD_R_CACHE_ENTRIES] != 0 || r[SKR_LD_R_GENERATION] != 1)
        return 0;
    if (r[SKR_LD_R_RETIRED_HI] || r[SKR_LD_R_RETIRED_LO] <= COARSE_RETIREMENT ||
        r[SKR_LD_R_RETIRED_LO] > SKR_LINUX_DIRECT_INSTRUCTION_BUDGET ||
        !r[SKR_LD_R_RUNNER_CALLS] ||
        r[SKR_LD_R_RUNNER_CALLS] > SKR_LINUX_DIRECT_INSTRUCTION_BUDGET)
        return 0;
    if (r[SKR_LD_R_PAGE_FAULT_SEEN] != 1 ||
        r[SKR_LD_R_EXCEPTION_VECTOR] != SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR ||
        r[SKR_LD_R_EXCEPTION_ENTRIES] != 1 ||
        r[SKR_LD_R_INTERRUPT_STATUS] != SKR_X64_INTERRUPT_OK ||
        r[SKR_LD_R_CR2_LO] != (uint32_t)EXPECTED_CR2 || r[SKR_LD_R_CR2_HI] ||
        r[SKR_LD_R_PAGE_FAULT_ACTIVE] ||
        r[SKR_LD_R_PAGE_FAULT_RETURN_RSP_LO] ||
        r[SKR_LD_R_PAGE_FAULT_RETURN_RSP_HI] ||
        r[SKR_LD_R_PENDING_EXCEPTION])
        return 0;
    if (r[SKR_LD_R_STOP_OPCODE] || r[SKR_LD_R_IR_STATUS] != USIR_STATUS_OK ||
        r[SKR_LD_R_MMU_STATUS] != SKR_X64_MMU_OK ||
        r[SKR_LD_R_MEMORY_STATUS] != SKR_MACHINE_OK ||
        r[SKR_LD_R_RIP_LO] != UINT32_C(0x04b807f5) || r[SKR_LD_R_RIP_HI] ||
        r[SKR_LD_R_RSP_LO] != UINT32_C(0x04ba0d50) || r[SKR_LD_R_RSP_HI] ||
        r[SKR_LD_R_RFLAGS_LO] != UINT32_C(0x46) ||
        r[SKR_LD_R_STOP_BYTES] != UINT32_C(0x01c38349) ||
        r[SKR_LD_R_ELF4] != EXPECTED_ELF4 ||
        r[SKR_LD_R_EXPECTED_ELF4] != EXPECTED_ELF4 ||
        r[SKR_LD_R_EXPECTED_CR2_LO] != (uint32_t)EXPECTED_CR2 ||
        r[SKR_LD_R_EXPECTED_CR2_HI])
        return 0;
    if (!equal8(r + SKR_LD_R_KERNEL_SHA256, expected_kernel_sha256) ||
        !equal8(r + SKR_LD_R_INITRAMFS_SHA256, expected_initramfs_sha256))
        return 0;
    return r[SKR_LD_R_KERNEL_BYTES] == EXPECTED_KERNEL_BYTES &&
           r[SKR_LD_R_PROTECTED_OFFSET] == EXPECTED_PROTECTED_OFFSET &&
           r[SKR_LD_R_PROTECTED_BYTES] == EXPECTED_PROTECTED_BYTES &&
           r[SKR_LD_R_ENTRY_OFFSET] == EXPECTED_ENTRY_OFFSET &&
           r[SKR_LD_R_KERNEL_BASE] == KERNEL_BASE &&
           r[SKR_LD_R_KERNEL_END] == KERNEL_BASE + EXPECTED_PROTECTED_BYTES &&
           r[SKR_LD_R_INIT_SIZE] == EXPECTED_INIT_SIZE &&
           r[SKR_LD_R_KERNEL_RESERVATION_END] == KERNEL_BASE + EXPECTED_INIT_SIZE &&
           r[SKR_LD_R_INITRAMFS_BASE] == INITRAMFS_BASE &&
           r[SKR_LD_R_INITRAMFS_BYTES] == EXPECTED_INITRAMFS_BYTES &&
           r[SKR_LD_R_INITRAMFS_END] == INITRAMFS_BASE + EXPECTED_INITRAMFS_BYTES &&
           r[SKR_LD_R_GUEST_BASE] == 0 &&
           r[SKR_LD_R_GUEST_BYTES] == SKR_LINUX_DIRECT_GUEST_BYTES &&
           r[SKR_LD_R_GUEST_END] == SKR_LINUX_DIRECT_GUEST_BYTES &&
           r[SKR_LD_R_LOW_RAM_BASE] == 0 && r[SKR_LD_R_LOW_RAM_END] == LOW_RAM_END &&
           r[SKR_LD_R_RESERVED_BASE] == LOW_RAM_END &&
           r[SKR_LD_R_RESERVED_END] == RESERVED_END &&
           r[SKR_LD_R_HIGH_RAM_BASE] == RESERVED_END &&
           r[SKR_LD_R_HIGH_RAM_END] == SKR_LINUX_DIRECT_GUEST_BYTES &&
           r[SKR_LD_R_PML4] == PML4 && r[SKR_LD_R_PDPT] == PDPT &&
           r[SKR_LD_R_PD] == PD && r[SKR_LD_R_GDT] == GDT &&
           r[SKR_LD_R_STACK] == STACK && r[SKR_LD_R_BOOT_PARAMS] == BOOT_PARAMS &&
           r[SKR_LD_R_COMMAND_LINE] == COMMAND_LINE;
}

const char *skr_linux_direct_status_name(SkrLinuxDirectStatus status) {
    switch (status) {
    case SKR_LINUX_DIRECT_NOT_RUN: return "not run";
    case SKR_LINUX_DIRECT_PASS: return "pass";
    case SKR_LINUX_DIRECT_INVALID_ARGUMENT: return "invalid argument";
    case SKR_LINUX_DIRECT_HASH_MISMATCH: return "hash mismatch";
    case SKR_LINUX_DIRECT_IMAGE_REJECTED: return "image rejected";
    case SKR_LINUX_DIRECT_LAYOUT_REJECTED: return "layout rejected";
    case SKR_LINUX_DIRECT_MACHINE_REJECTED: return "machine rejected";
    case SKR_LINUX_DIRECT_RUNNER_STOP: return "runner stop";
    case SKR_LINUX_DIRECT_NO_PROGRESS: return "no progress";
    case SKR_LINUX_DIRECT_BUDGET_EXHAUSTED: return "budget exhausted";
    case SKR_LINUX_DIRECT_PREDICATE_FAILED: return "predicate failed";
    default: return "unknown";
    }
}
