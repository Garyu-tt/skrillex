/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Linux userspace integration test. Bind the exact external ABI2 fixture
 * to private anonymous memory. No physical mappings, EL3 or board receipts. */
#include "../tools/exoboot/linux_direct16_session.h"
#include "replay_system.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

enum { PREFIX = 32768 };
static ReplayExecution observed;
static unsigned entries;
static void (*publish)(void *, uint64_t, uint64_t, uint64_t);

static void trace(void *context, uint64_t retired, uint64_t calls, uint64_t rip) {
    publish(context, retired, calls, rip);
    fprintf(stderr, "progress retired=%" PRIu64 " calls=%" PRIu64 " rip=%016" PRIx64 "\n",
            retired, calls, rip);
}

int __real_replay_execute(SkrMachine *, ReplayDevices *, const ReplayConfig *, ReplayExecution *);

/* Linker wrapper in this test executable only. Stop early, preserving
 * the real entry point, instruction retirement, interrupts and call cap. */
int __wrap_replay_execute(SkrMachine *m, ReplayDevices *d,
                          const ReplayConfig *config, ReplayExecution *out) {
    ++entries;
    assert(config->profile16 && config->mode == SKR_X64_RUN_NATIVE);
    assert(config->budget == SKR_LINUX_REPLAY_MAX_RETIRED && config->budget > PREFIX);
    assert(config->max_calls == SKR_LINUX_REPLAY_MAX_CALLS);
    ReplayConfig bounded = *config;
    bounded.budget = PREFIX;
    assert(config->progress);
    publish = config->progress;
    bounded.progress = trace;
    bounded.interval = SKR_LINUX_REPLAY_SLICE;
    int rc = __real_replay_execute(m, d, &bounded, out);
    assert(rc);
    observed = *out;
    return rc;
}

static uint8_t *reserve(uintptr_t hint, size_t length) {
    /* A hint must never replace an existing mapping. Skip an incompatible
     * process layout by failing the test before reading either input. */
    void *p = mmap((void *)hint, length, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(p != MAP_FAILED && (uintptr_t)p == hint);
    return p;
}

static void load_exact(const char *path, uint8_t *buffer, size_t bytes) {
    FILE *f = fopen(path, "rb");
    assert(f && fread(buffer, 1, bytes, f) == bytes && fgetc(f) == EOF && !ferror(f));
    assert(fclose(f) == 0);
}

int main(int argc, char **argv) {
    if (argc != 5) return 2;
    Ld16InputManifest manifest;
    _Static_assert(sizeof manifest == 64, "expected two consecutive SHA-256 digests");
    load_exact(argv[4], (uint8_t *)&manifest, sizeof manifest);
    const uintptr_t base = UINT64_C(0xb0200000);
    const size_t bytes = SKR_LINUX_DIRECT16_INSTALLER_BYTES;
    uint8_t *runtime = reserve(base, SKR_LINUX_DIRECT16_RUNTIME_BYTES);
    uint8_t *page = runtime + SKR_LINUX_DIRECT16_MAILBOX_OFFSET;
    uint8_t *kernel = reserve(0xb4000000, 0x2000000);
    uint8_t *initrd = reserve(0xb6000000, 0x200000);
    uint8_t *ram = reserve(UINT64_C(0x100000000), bytes);
    load_exact(argv[1], page, SKR_LINUX_DIRECT16_MAILBOX_BYTES);
    SkrLinuxDirect16Inputs in;
    SkrLinuxDirect16RamDescriptor banks[SKR_LINUX_DIRECT16_MAX_DESCRIPTORS];
    volatile uint8_t *stop = NULL;
    assert(!skr_linux_direct16_decode_inputs(base, page, SKR_LINUX_DIRECT16_MAILBOX_BYTES,
                                            &in, banks, &stop));
    assert(in.input_crc32c == 0xaaa7a2c7 && in.descriptor_crc32c == 0xb7a08e9d);
    assert(in.kernel == kernel && in.kernel_size == 15128968 &&
           in.kernel_reservation_size == 0x2000000);
    assert(in.initramfs == initrd && in.initramfs_size == 209 &&
           in.initramfs_reservation_size == 0x200000);
    assert(in.ram_count == 1 && !banks[0].guest_base &&
           banks[0].backing_physical == (uintptr_t)ram && banks[0].bytes == bytes);
    load_exact(argv[2], kernel, in.kernel_size);
    load_exact(argv[3], initrd, in.initramfs_size);
    assert(mprotect(kernel, 0x2000000, PROT_READ) == 0);
    const SkrLinuxDirect16BackingView view = {(uintptr_t)ram, ram, bytes};
    Console console = {(volatile uint32_t *)page, page + SERIAL_OFFSET};
    SkrLinuxDirect16Report report = {0};

    /* Change one byte after file checks and ABI2 decode, without changing
     * addresses, lengths or CRCs. Even a transient bank write must fault. */
    uint8_t original_page[SKR_LINUX_DIRECT16_MAILBOX_BYTES];
    console.words[LAYOUT_STATUS] = UINT32_MAX;
    memcpy(original_page, page, sizeof original_page);
    assert(mprotect(page, sizeof original_page, PROT_READ) == 0);
    ram[bytes - 1] = 0xa5;
    assert(mprotect(ram, bytes, PROT_READ) == 0);
    initrd[in.initramfs_size - 1] ^= 1;
    assert(mprotect(initrd, 0x200000, PROT_READ) == 0);
    assert(ld16_run_guest_verified(base, &in, &view, 1, &console, &report, &manifest) == BAD_INPUT);
    assert(!entries && ram[bytes - 1] == 0xa5 && !memcmp(page, original_page, sizeof original_page));
    assert(mprotect(initrd, 0x200000, PROT_READ | PROT_WRITE) == 0);
    initrd[in.initramfs_size - 1] ^= 1;
    assert(mprotect(initrd, 0x200000, PROT_READ) == 0);
    Ld16InputManifest wrong = manifest;
    wrong.kernel[0] ^= 1;
    assert(ld16_run_guest_verified(base, &in, &view, 1, &console, &report, &wrong) == BAD_INPUT);
    assert(ld16_run_guest_verified(base, &in, &view, 1, &console, &report, NULL) == BAD_INPUT);
    assert(!entries && ram[bytes - 1] == 0xa5 && !memcmp(page, original_page, sizeof original_page));
    fprintf(stderr, "staged integrity: rejected before bank clear and guest entry\n");

    assert(mprotect(ram, bytes, PROT_READ | PROT_WRITE) == 0);
    assert(mprotect(page, sizeof original_page, PROT_READ | PROT_WRITE) == 0);
    unsigned stage = ld16_run_guest_verified(base, &in, &view, 1, &console, &report, &manifest);
    assert(entries == 1 && !ram[bytes - 1]);
    const uint32_t *r = report.words;
    fprintf(stderr, "hosted-abi2 stage=%u layout=%u status=%u retired=%" PRIu64
            " calls=%" PRIu64 " rip=%016" PRIx64 " initrd=%08x\n",
            stage, console.words[LAYOUT_STATUS], console.words[GUEST_STATUS],
            observed.retired, observed.calls, observed.state.rip, r[SKR_LD16_R_INITRD_ADDRESS]);
    assert(stage == BAD_GUEST && observed.status == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(observed.retired == PREFIX && !observed.accounting_fault);
    assert(!console.words[TX_LENGTH] && !console.words[TX_OVERFLOW]);
    fprintf(stderr, "prefix rip=%016" PRIx64 " retired=%" PRIu64
            " opcode=%x memory=%016" PRIx64 " port=%04x calls=%" PRIu64 " rcx=%016" PRIx64 "\n",
            observed.state.rip, observed.retired, (unsigned)observed.result.stop_opcode,
            observed.result.memory_address, (unsigned)observed.result.port_io_port,
            observed.calls, observed.state.registers[1]);
    assert(!console.words[LAYOUT_STATUS] && !console.words[CURRENT_EL] &&
           !console.words[SKR_LINUX_DIRECT16_STOP_WORD]);
    assert(skr_linux_direct16_report_valid(&report) && r[SKR_LD16_R_INPUT_CRC32C] == in.input_crc32c);
    assert(r[SKR_LD16_R_INITRD_BYTES] == in.initramfs_size &&
           r[SKR_LD16_R_INITRD_ADDRESS] <= bytes - in.initramfs_size);
    assert(memcmp(ram + r[SKR_LD16_R_INITRD_ADDRESS], initrd, in.initramfs_size) == 0);
    assert(munmap(ram, bytes) == 0 && munmap(initrd, 0x200000) == 0 &&
           munmap(kernel, 0x2000000) == 0 && munmap(runtime, SKR_LINUX_DIRECT16_RUNTIME_BYTES) == 0);
    return 0;
}
