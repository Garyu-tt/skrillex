/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "linux_direct16_session.h"
#include "linux_direct_cache_mmu.h"
#ifndef SKR_LINUX_DIRECT16_VIRT
#include "linux_direct_sha256.h"
#endif
#include "skrillex/linux_direct16_boot.h"
#include "skrillex/linux_direct16_report.h"
#include "skrillex/linux_bzimage.h"
#include "replay_system.h"

#ifndef SKR_X64_NATIVE_FIXED_CACHE
#error "Profile 16 native execution requires a borrowed Fixed128 session"
#endif
static void put64(volatile uint32_t *words, unsigned index, uint64_t n) {
    words[index] = (uint32_t)n;
    words[index + 1] = (uint32_t)(n >> 32);
}

static int transmit(void *context, uint8_t byte) {
    Console *c = context;
    const uint32_t pos = c->words[TX_LENGTH];
    if (pos == UINT32_MAX) {
        c->words[TX_OVERFLOW] = 1;
        return 0;
    }
    c->serial[pos % RING] = byte;
    c->words[TX_LENGTH] = pos + 1;
    return 1;
}

static void progress(void *context, uint64_t retired, uint64_t calls, uint64_t rip) {
    Console *c = context;
    put64(c->words, RETIRED, retired);
    put64(c->words, CALLS, calls);
    put64(c->words, RIP, rip);
}

#ifdef SKR_LINUX_DIRECT16_STORAGE
#include "replay_disk.h"

typedef struct {
    SkrVirtioMmio mmio;
    SkrX64Pic8259 *pic;
    unsigned irq;
} Ld16Drive;

static void drive_irq(void *context, unsigned level) {
    Ld16Drive *drive = context;
    (void)skr_x64_pic8259_set_irq(drive->pic, drive->irq, level);
}

static int attach_drive(Ld16Drive *drive, SkrMachine *machine, SkrX64Pic8259 *pic,
                        SkrVirtioBlock *block, uint64_t base, unsigned irq) {
    if (!block->size) return 1;
    drive->pic = pic;
    drive->irq = irq;
    if (skr_virtio_mmio_map(&drive->mmio, machine, base, block) != SKR_MACHINE_OK)
        return 0;
    skr_virtio_mmio_connect_irq(&drive->mmio, drive_irq, drive);
    return 1;
}
#elif !defined(SKR_LINUX_DIRECT16_VIRT)
struct SkrLd16Storage;
#endif

#ifdef SKR_LINUX_DIRECT16_VIRT
/* The isolated virt launcher has no external manifest provider. */
unsigned ld16_run_guest(uintptr_t runtime, const SkrLinuxDirect16Inputs *in,
                        const SkrLinuxDirect16BackingView *views, size_t count,
                        Console *c, SkrLinuxDirect16Report *report) {
#else
static int matches_sha256(const uint8_t *data, size_t size, const uint8_t expected[32]) {
    uint32_t words[8];
    sha256(data, size, words);
    for (unsigned i = 0; i < 8; ++i)
        if (words[i] != be32(expected + 4 * i)) return 0;
    return 1;
}

static unsigned run_session(uintptr_t runtime, const SkrLinuxDirect16Inputs *in,
                            const SkrLinuxDirect16BackingView *views, size_t count,
                            Console *c, SkrLinuxDirect16Report *report,
                            struct SkrLd16Storage *storage, const Ld16InputManifest *manifest) {
#endif
    if (!in || !views || !c || !c->words || !c->serial || !report ||
        count != in->ram_count) return BAD_INPUT;
    /* The isolated virt startup already rejects service spans in ld16_virt_spans. */
#ifndef SKR_LINUX_DIRECT16_VIRT
    const int service = in->storage_service || in->storage_service_reservation_size ||
                        in->storage_generation;
#ifdef SKR_LINUX_DIRECT16_STORAGE
    if (!!storage != service || (storage && !skr_ld16_storage_ready(storage,
        in->storage_generation, (uintptr_t)in->storage_service,
        in->storage_service_reservation_size))) return BAD_INPUT;
#else
    if (service || storage) return BAD_INPUT;
#endif
#endif
    const SkrLinuxDirect16PhysicalRange arena = {
        SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA,
        SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA_BYTES
    };
    SkrLinuxDirect16Layout layout;
    SkrMachine machine = {0};
    SkrLinuxBzImage image;
    volatile uint32_t *m = c->words;
    const uint32_t layout_status = skr_linux_direct16_build_layout(runtime,
        in, &arena, 1, &layout);
#ifndef SKR_LINUX_DIRECT16_VIRT
    /* Validate the layout and reservations first. Check the actual staged
     * bytes before initialising the report or clearing any guest bank. */
    if (manifest) {
        if (layout_status || layout.ram_count != count) return BAD_LAYOUT;
        if (!matches_sha256(in->kernel, in->kernel_size, manifest->kernel) ||
            !matches_sha256(in->initramfs, in->initramfs_size, manifest->initramfs))
            return BAD_INPUT;
    }
#endif
    m[LAYOUT_STATUS] = layout_status;
    if (m[LAYOUT_STATUS] || layout.ram_count != count ||
        !skr_linux_direct16_report_init(report, in, &layout, 0)) return BAD_LAYOUT;
#define LD16_ARGS "console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 nokaslr maxcpus=1 rdinit=/init"
#ifdef SKR_LINUX_DIRECT16_STORAGE
    const char *args = LD16_ARGS;
    if (storage) args = storage->block[1].size
        ? LD16_ARGS REPLAY_DISK_CMDLINE REPLAY_MEDIA_CMDLINE
        : LD16_ARGS REPLAY_DISK_CMDLINE;
#else
    static const char args[] = LD16_ARGS;
#endif
#undef LD16_ARGS
    if (skr_linux_bzimage_inspect_header(in->kernel, in->kernel_size, in->kernel_size,
                                        &image) != SKR_LINUX_BZIMAGE_OK ||
        skr_linux_direct16_scatter_zero(&layout, views, layout.ram_count) ||
        !skr_linux_direct16_populate(&layout, views, in, args) ||
        skr_linux_direct16_map_machine(&layout, views, layout.ram_count, &machine))
        return BAD_LAYOUT;

    ReplayDevices devices;
    if (!replay_devices_init(&devices, transmit, c)) return BAD_GUEST;
#ifdef SKR_LINUX_DIRECT16_STORAGE
    Ld16Drive drives[2] = {0};
    if (storage &&
        (!attach_drive(&drives[0], &machine, &devices.pic, &storage->block[0],
                       REPLAY_DISK_BASE, REPLAY_DISK_IRQ) ||
         !attach_drive(&drives[1], &machine, &devices.pic, &storage->block[1],
                       REPLAY_MEDIA_BASE, REPLAY_MEDIA_IRQ)))
        return BAD_LAYOUT;
#endif
    const ReplayConfig config = {
        .entry = SKR_LINUX_DIRECT16_KERNEL_BASE + (image.entry_offset - image.protected_offset),
        .budget = SKR_LINUX_REPLAY_MAX_RETIRED, .max_calls = SKR_LINUX_REPLAY_MAX_CALLS,
        .interval = 1000000, .progress = progress, .context = c,
        .profile16 = 1, .mode = SKR_X64_RUN_NATIVE
    };
    m[STATE] = RUNNING;
    ReplayExecution execution;
    if (!replay_execute(&machine, &devices, &config, &execution)) return BAD_GUEST;
    progress(c, execution.retired, execution.calls, execution.state.rip);
    m[GUEST_STATUS] = execution.status;
    m[OPCODE] = execution.result.stop_opcode;
    m[PORT] = execution.result.port_io_port;
    put64(m, MEMORY, execution.result.memory_address);
    m[ACCOUNTING] = execution.accounting_fault;
#ifdef SKR_LINUX_DIRECT16_STORAGE
    if (storage && storage->quarantined) return BAD_GUEST;
#endif
    /* A clean terminal halt is distinct from a verified serial witness. */
    return !execution.accounting_fault && execution.status == SKR_X64_RUN_HALTED
        ? TERMINAL : BAD_GUEST;
}

#ifndef SKR_LINUX_DIRECT16_VIRT
unsigned ld16_run_guest(uintptr_t runtime, const SkrLinuxDirect16Inputs *in,
                        const SkrLinuxDirect16BackingView *views, size_t count,
                        Console *c, SkrLinuxDirect16Report *report) {
    return run_session(runtime, in, views, count, c, report, NULL, NULL);
}

/* Only an independent caller can supply a trusted input manifest. */
unsigned ld16_run_guest_verified(uintptr_t runtime, const SkrLinuxDirect16Inputs *in,
                                 const SkrLinuxDirect16BackingView *views, size_t count,
                                 Console *c, SkrLinuxDirect16Report *report,
                                 const Ld16InputManifest *manifest) {
    if (!manifest) return BAD_INPUT;
    return run_session(runtime, in, views, count, c, report, NULL, manifest);
}
#endif

#ifdef SKR_LINUX_DIRECT16_STORAGE
unsigned ld16_run_guest_storage(uintptr_t runtime, const SkrLinuxDirect16Inputs *in,
                                const SkrLinuxDirect16BackingView *views, size_t count,
                                Console *c, SkrLinuxDirect16Report *report,
                                SkrLd16Storage *storage) {
    return run_session(runtime, in, views, count, c, report, storage, NULL);
}
#endif
