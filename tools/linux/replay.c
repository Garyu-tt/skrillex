/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bounded, direct long-mode bzImage entry experiment; no firmware or disk. */
#include "skrillex/linux_bzimage.h"
#include "skrillex/x64_run.h"
#include "skrillex/x64_pic8259.h"
#include "skrillex/x64_pit8254.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PAGE = 4096, MIB = 1024 * 1024, BOOT = 0x90000, COMMAND = 0x91000,
       STACK = 0x8f000, TABLE = 0x1000, GDT = 0x7000 };
static const char command[] =
    "console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 nokaslr maxcpus=1 rdinit=/init";

static uint8_t *read_input(const char *path, size_t *length, size_t cap) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    uint8_t *bytes = NULL;
    if (!fseek(file, 0, SEEK_END)) {
        long n = ftell(file);
        if (n > 0 && (uint64_t)n <= cap && !fseek(file, 0, SEEK_SET)) {
            bytes = malloc((size_t)n);
            if (bytes && fread(bytes, 1, (size_t)n, file) == (size_t)n)
                *length = (size_t)n;
            else { free(bytes); bytes = NULL; }
        }
    }
    fclose(file);
    return bytes;
}
static int number(const char *s, uint64_t *out) {
    if (!*s) return 0;
    for (const char *p = s; *p; ++p) if (*p < '0' || *p > '9') return 0;
    errno = 0;
    char *end;
    unsigned long long n = strtoull(s, &end, 10);
    if (errno || *end) return 0;
    *out = (uint64_t)n;
    return 1;
}
static void put64(uint8_t *p, uint64_t n) {
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(n >> (8 * i));
}
static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
typedef struct ReplayDevices {
    uint8_t regs[8], divisor_low, divisor_high;
    uint32_t pci_address;
    uint8_t rtc_index;
    SkrX64Pic8259 pic;
    SkrX64Pit8254 pit;
} ReplayDevices;
#ifdef SKR_DIAGNOSTIC_UART_TX_IRQ
/* Only the diagnostic COM1 transmit-empty interrupt is modeled. The sink
   drains bytes synchronously; register slot 5 stores the pending TX latch
   internally, and LSR readback is unchanged. */
static void update_com1_tx_irq(ReplayDevices *s) {
    (void)skr_x64_pic8259_set_irq(&s->pic,4,
        (s->regs[5] != 0) && (s->regs[1]&2u) && (s->regs[4]&8u));
}
#endif
static SkrMachineStatus ports(void *opaque, uint16_t port, unsigned width,
                              unsigned write, uint32_t *value) {
    ReplayDevices *s = opaque;
    SkrMachineStatus device = skr_x64_pic8259_port_io(&s->pic, port, width, write, value);
    if (device != SKR_MACHINE_UNMAPPED) return device;
    device = skr_x64_pit8254_port_io(&s->pit, port, width, write, value);
    if (device != SKR_MACHINE_UNMAPPED) return device;
    /* PCI configuration mechanism #1: an empty bus, no fabricated devices.
       The address latch is readable; absent functions return all ones.
       Only aligned, architecturally sized accesses to this window work. */
    /* Linux direct.c probes type 1 with CFB=1 before touching CF8.
       Type 2 is absent: tolerate its zero setup strobes and return an open
       bus for its byte readback. The type-1 dword latch is independent. */
    if (width == 1 && port == 0xcfb && write && *value <= 1)
        return SKR_MACHINE_OK;
    if (width == 1 && (port == 0xcf8 || port == 0xcfa)) {
        if (write && *value) return SKR_MACHINE_DEVICE_FAULT;
        if (!write) *value = 0xff;
        return SKR_MACHINE_OK;
    }
    if (port == 0xcf8 && width == 4) {
        if (write) s->pci_address = *value & UINT32_C(0x80fffffc);
        else *value = s->pci_address;
        return SKR_MACHINE_OK;
    }
    if ((s->pci_address & UINT32_C(0x80000000)) && port >= 0xcfc && port <= 0xcff &&
        (width == 1 || width == 2 || width == 4) &&
        !(port & (width - 1)) && (unsigned)port + width <= 0xd00) {
        if (!write) *value = UINT32_MAX >> (32 - width * 8);
        return SKR_MACHINE_OK;
    }
    /* No legacy UARTs other than COM1 in the diagnostic machine. */
    if (width == 1 && ((port >= 0x2f8 && port <= 0x2ff) ||
                       (port >= 0x3e8 && port <= 0x3ef) ||
                       (port >= 0x2e8 && port <= 0x2ef))) {
        if (!write) *value = 0xff;
        return SKR_MACHINE_OK;
    }
    /* Absent i8042: bounded legacy probes see open bus, no device or IRQ. */
    if (width == 1 && !write && (port == 0x60 || port == 0x64)) {
        *value = 0xff;
        return SKR_MACHINE_OK;
    }
    /* No ISA DMA controller: the Linux presence probe reads an open bus.
       Do not create DMA channels or grant any additional port access. */
    if (port == 0x87 && width == 1 && !write) {
        *value = 0xff;
        return SKR_MACHINE_OK;
    }
    if (width != 1) return SKR_MACHINE_DEVICE_FAULT;
    /* Replay-only CMOS clock, frozen at 2024-01-01 00:00:00 in BCD.
       Selection never touches host ports or controls interrupt delivery. */
    if (port == 0x70 && write) {
        s->rtc_index = (uint8_t)*value & 0x7fu;
        return SKR_MACHINE_OK;
    }
    /* Identical control reprogramming leaves the fixed clock unchanged. */
    if (port == 0x71 && write && ((s->rtc_index == 0x0a && *value == 0x26) ||
                                  (s->rtc_index == 0x0b && *value == 0x02)))
        return SKR_MACHINE_OK;
    if (port == 0x71 && !write) {
        switch (s->rtc_index) {
        case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x0c: *value = 0; break;
        case 0x06: *value = 0x02; break; /* Monday, Sunday = 1. */
        case 0x07: case 0x08: *value = 0x01; break;
        case 0x09: *value = 0x24; break;
        case 0x0a: *value = 0x26; break; /* No update in progress. */
        case 0x0b: *value = 0x02; break; /* BCD, 24-hour mode. */
        case 0x0d: *value = 0x80; break; /* Valid RAM/time. */
        case 0x32: *value = 0x20; break; /* Century. */
        default: return SKR_MACHINE_DEVICE_FAULT;
        }
        return SKR_MACHINE_OK;
    }
    /* Linux also uses byte output to 0xed as a legacy I/O pause.
       Replay orders calls synchronously; no real I/O or host delay. */
    if (port == 0xed && write) return SKR_MACHINE_OK;
    if (port == 0x80) {
        if (!write) *value = 0;
        return SKR_MACHINE_OK;
    }
    if (port < 0x3f8 || port > 0x3ff) return SKR_MACHINE_DEVICE_FAULT;
    unsigned reg = port - 0x3f8;
#ifdef SKR_DIAGNOSTIC_SAMPLE_LATE
    fprintf(stderr,"uart %c%u data=%02x ier=%02x mcr=%02x picmask=%02x PIC=%02x\n",
            write?'W':'R',reg,write?*value:0u,s->regs[1],s->regs[4],
            s->pic.master.imr,s->pic.master.irr);
#endif
    if (reg < 2 && (s->regs[3] & 0x80)) {
        uint8_t *d = reg ? &s->divisor_high : &s->divisor_low;
        if (write) *d = (uint8_t)*value; else *value = *d;
    } else if (write) {
        if (reg == 0) {
            if (fputc((uint8_t)*value, stdout) == EOF || fflush(stdout))
                return SKR_MACHINE_DEVICE_FAULT;
#ifdef SKR_DIAGNOSTIC_UART_TX_IRQ
            s->regs[5]=0;
            update_com1_tx_irq(s);
            s->regs[5]=1;
            update_com1_tx_irq(s);
#endif
        } else if (reg != 5 && reg != 6) {
#ifdef SKR_DIAGNOSTIC_UART_TX_IRQ
            if (reg==1 && !((uint8_t)*value&2u)) s->regs[5]=0;
            if (reg==1 && ((uint8_t)*value&2u) && !(s->regs[1]&2u)) s->regs[5]=1;
#endif
            s->regs[reg] = (uint8_t)*value;
#ifdef SKR_DIAGNOSTIC_UART_TX_IRQ
            if (reg==1 || reg==4) update_com1_tx_irq(s);
#endif
        }
    } else {
#ifdef SKR_DIAGNOSTIC_UART_TX_IRQ
        if (reg==2 && s->regs[5] && (s->regs[1]&2u)) {
            *value=2u;
            s->regs[5]=0;
            update_com1_tx_irq(s);
            return SKR_MACHINE_OK;
        }
#endif
        *value = reg == 0 ? 0 : reg == 2 ? 1 : reg == 5 ? 0x60 :
                 reg == 6 ? 0xb0 : s->regs[reg];
    }
    return SKR_MACHINE_OK;
}
static int canonical(uint64_t address) {
    return address <= UINT64_C(0x00007fffffffffff) ||
           address >= UINT64_C(0xffff800000000000);
}
/* Local diagnostic snapshots: same host ABI and trusted files only.
   Host pointers and machine mappings are rebuilt, never serialized. */
typedef struct ReplaySnapshot {
    uint64_t magic, ram_size, kernel_id, initrd_id, payload_id;
    uint64_t state_size, devices_size, lapic_size, total;
    unsigned calls, transitions, mode;
} ReplaySnapshot;

static uint64_t hash_bytes(uint64_t h, const void *data, size_t length) {
    const uint8_t *bytes = data;
    for (size_t i = 0; i < length; ++i)
        h = (h ^ bytes[i]) * UINT64_C(1099511628211);
    return h;
}

static uint64_t input_id(const void *data, size_t length) {
    return hash_bytes(UINT64_C(14695981039346656037), data, length);
}

static uint64_t snapshot_id(const ReplaySnapshot *meta, const SkrX64SystemState *state,
                            const ReplayDevices *devices, const SkrX64Lapic *lapic,
                            const uint8_t *ram, size_t bytes) {
    uint64_t h = input_id(state, (size_t)meta->state_size);
    h = hash_bytes(h, devices, sizeof *devices);
    h = hash_bytes(h, lapic, sizeof *lapic);
    h = hash_bytes(h, &meta->total, sizeof meta->total);
    h = hash_bytes(h, &meta->calls, sizeof meta->calls);
    h = hash_bytes(h, &meta->transitions, sizeof meta->transitions);
    return hash_bytes(h, ram, bytes);
}

static int save_snapshot(const char *path, ReplaySnapshot meta,
                         const SkrX64SystemState *state, const ReplayDevices *devices,
                         const SkrX64Lapic *lapic, const uint8_t *ram, size_t bytes) {
    FILE *f = fopen(path, "wbx");
    if (!f) return 0;
    meta.payload_id = snapshot_id(&meta, state, devices, lapic, ram, bytes);
    int ok = fwrite(&meta, sizeof meta, 1, f) == 1 &&
             fwrite(state, sizeof *state, 1, f) == 1 &&
             fwrite(devices, sizeof *devices, 1, f) == 1 &&
             fwrite(lapic, sizeof *lapic, 1, f) == 1 &&
             fwrite(ram, bytes, 1, f) == 1;
    if (fclose(f) != 0) ok = 0;
    return ok;
}

static int load_snapshot(const char *path, const ReplaySnapshot *expected,
                         SkrX64SystemState *state, ReplayDevices *devices, SkrX64Lapic *lapic,
                         uint8_t *ram, size_t bytes, uint64_t budget, unsigned max_calls, uint64_t *total,
                         unsigned *calls, unsigned *transitions) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    ReplaySnapshot meta;
    memset(state,0,sizeof *state);
    int ok = fread(&meta, sizeof meta, 1, f) == 1 &&
             meta.magic == expected->magic && meta.ram_size == bytes &&
             meta.kernel_id == expected->kernel_id && meta.initrd_id == expected->initrd_id &&
             (meta.state_size == sizeof *state
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
              || meta.state_size == offsetof(SkrX64SystemState, fx)
#endif
             ) && meta.devices_size == sizeof *devices &&
             meta.lapic_size == sizeof *lapic && meta.mode == expected->mode &&
             meta.total > 0 && meta.total < budget && meta.calls > 0 &&
             meta.calls < max_calls && meta.transitions <= 64u &&
             fread(state, (size_t)meta.state_size, 1, f) == 1 &&
             fread(devices, sizeof *devices, 1, f) == 1 &&
             fread(lapic, sizeof *lapic, 1, f) == 1 &&
             fread(ram, bytes, 1, f) == 1 && fgetc(f) == EOF && !ferror(f) &&
             canonical(state->rip) && lapic->mapped == 1 &&
             meta.payload_id == snapshot_id(&meta, state, devices, lapic, ram, bytes);
    if (fclose(f) != 0) ok = 0;
    if (ok) {
        *total = meta.total;
        *calls = meta.calls;
        *transitions = meta.transitions;
    }
    return ok;
}

int main(int argc, char **argv) {
#ifdef SKR_DIAGNOSTIC_LONG_REPLAY
    const uint64_t max_budget = UINT64_C(3200000000);
    const unsigned max_calls = 440000;
#else
    const uint64_t max_budget = UINT64_C(2000000000);
    const unsigned max_calls = 262144;
#endif
    uint64_t mib, budget;
    if (argc < 6 || argc > 9 || sizeof(size_t) < 8 || !number(argv[3], &mib) ||
        mib < 32 || mib > 1024 || !number(argv[4], &budget) ||
        !budget || budget > max_budget ||
        (strcmp(argv[5], "reference") && strcmp(argv[5], "native"))) {
        fprintf(stderr, "Usage: %s bzImage initrd-or-- RAM-MiB instruction-budget reference|native "
                        "[--save-local=FILE --after=N] [--resume-local=FILE]\n", argv[0]);
        return 2;
    }
    const char *save = NULL, *resume = NULL;
    uint64_t after = 0;
    for (int i = 6; i < argc; ++i) {
        const char *arg = argv[i];
        if (!strncmp(arg, "--save-local=", 13) && arg[13] && !save) save = arg + 13;
        else if (!strncmp(arg, "--resume-local=", 15) && arg[15] && !resume) resume = arg + 15;
        else if (!strncmp(arg, "--after=", 8) && !after && number(arg + 8, &after) && after)
            continue;
        else { fprintf(stderr, "Invalid snapshot option\n"); return 2; }
    }
    if ((save != NULL) != (after != 0) || after >= budget || (save && resume && !strcmp(save, resume))) {
        fprintf(stderr, "Invalid snapshot request\n");
        return 2;
    }
    const size_t ram_size = (size_t)mib * MIB;
    size_t kernel_size = 0, initrd_size = 0;
    uint8_t *kernel = read_input(argv[1], &kernel_size, 128u * MIB);
    uint8_t *initrd = strcmp(argv[2], "-") ? read_input(argv[2], &initrd_size, ram_size) : NULL;
    uint8_t *ram = NULL;
    int rc = 2;
    SkrLinuxBzImage info;
    if (!kernel || (strcmp(argv[2], "-") && !initrd) ||
        skr_linux_bzimage_inspect_header(kernel, kernel_size, kernel_size, &info) != SKR_LINUX_BZIMAGE_OK ||
        !info.relocatable_kernel || !info.kernel_alignment ||
        (info.kernel_alignment & (info.kernel_alignment - 1)) ||
        info.init_size < info.protected_size) {
        fprintf(stderr, "Unsupported or invalid relocatable bzImage/initrd\n");
        goto done;
    }
    const uint64_t align = info.kernel_alignment;
    uint64_t load = info.preferred_address;
    if (load < 2u * MIB || load % align || load >= ram_size ||
        info.init_size > ram_size - load)
        load = (16u * MIB + align - 1) & ~(align - 1);
    if (load >= ram_size || info.init_size > ram_size - load) {
        fprintf(stderr, "Kernel initialization extent exceeds guest RAM\n");
        goto done;
    }
    uint64_t initrd_at = 0;
    if (initrd_size) {
        const uint64_t max_end = (uint64_t)get32(kernel + 0x22c) + 1;
        const uint64_t limit = max_end < ram_size ? max_end : ram_size;
        if (initrd_size > limit) goto done;
        initrd_at = (limit - initrd_size) & ~(uint64_t)(PAGE - 1);
        if (!initrd_at || initrd_at < load + info.init_size) {
            fprintf(stderr, "Initrd overlaps kernel extent or low reserved memory\n");
            goto done;
        }
    }
    const SkrLinuxE820Entry map[] = {
#ifdef SKR_DIAGNOSTIC_TRAMPOLINE_RAM
        /* Temporary loader tables/GDT are below 64 KiB, stack and boot
           params are above 512 KiB. Offer only the verified unused window. */
        {0, 0x10000, SKR_LINUX_E820_RESERVED},
        {0x10000, 0x70000, SKR_LINUX_E820_RAM},
        {0x80000, MIB - 0x80000, SKR_LINUX_E820_RESERVED},
#else
        {0, MIB, SKR_LINUX_E820_RESERVED},
#endif
        {MIB, ram_size - MIB, SKR_LINUX_E820_RAM}
    };
    const SkrLinuxBzImageOptions opts = {
        .command_line_address = COMMAND, .initrd_address = (uint32_t)initrd_at,
        .initrd_size = (uint32_t)initrd_size
    };
    ram = calloc(1, ram_size);
    if (!ram) goto done;
    if (skr_linux_bzimage_build_zero_page_options(kernel, kernel_size, kernel_size,
            map, sizeof map / sizeof map[0], &opts, ram + BOOT) != SKR_LINUX_BZIMAGE_OK) {
        fprintf(stderr, "Boot parameters rejected\n");
        goto done;
    }
    memcpy(ram + COMMAND, command, sizeof command);
    memcpy(ram + (size_t)load, kernel + info.protected_offset, info.protected_size);
    if (initrd_size) memcpy(ram + (size_t)initrd_at, initrd, initrd_size);
    /* Identity map 0..4 GiB using 2 MiB leaves; unmapped physical RAM still faults. */
    put64(ram + TABLE, (TABLE + PAGE) | 3u);
    for (unsigned pd = 0; pd < 4; ++pd) {
        size_t directory = TABLE + (2u + pd) * PAGE;
        put64(ram + TABLE + PAGE + pd * 8, directory | 3u);
        for (unsigned i = 0; i < 512; ++i)
            put64(ram + directory + i * 8, ((uint64_t)pd * 512 + i) * 2u * MIB | 0x83u);
    }
    put64(ram + GDT + 16, UINT64_C(0x00af9b000000ffff));
    put64(ram + GDT + 24, UINT64_C(0x00cf93000000ffff));
    SkrMachine machine = {0};
    SkrX64Lapic lapic = {0};
    ReplayDevices serial = {0};
    skr_x64_pic8259_init(&serial.pic);
    skr_x64_pit8254_init(&serial.pit);
    const SkrX64InterruptSource interrupt_source = skr_x64_pic8259_source(&serial.pic);
    if (skr_machine_map_ram(&machine, 0, ram, ram_size,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) != SKR_MACHINE_OK ||
        skr_x64_lapic_map(&lapic, &machine, SKR_X64_LAPIC_BASE) != SKR_MACHINE_OK) goto done;
    const SkrX64MmuConfig paging = {
        .cr3 = TABLE, .physical_address_bits = 36, .write_protect = 1,
        .nx_enabled = 1, .cr4 = SKR_X64_CR4_PAE | SKR_X64_CR4_PSE
    };
    const SkrX64SystemConfig system = {
        .idt = {.cs = 16, .ss = 24, .gdtr_base = GDT, .gdtr_limit = 31, .gdtr_loaded = 1},
        .lapic = &lapic, .port_io = ports, .port_io_context = &serial,
        .interrupt_source = &interrupt_source
    };
    SkrX64SystemState state = {
        .registers = {[4] = STACK, [6] = BOOT},
        .rip = load + (info.entry_offset - info.protected_offset),
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    const SkrX64RunMode mode = !strcmp(argv[5], "native") ? SKR_X64_RUN_NATIVE : SKR_X64_RUN_REFERENCE;
    uint64_t total = 0;
    SkrX64RunStatus status = SKR_X64_RUN_INVALID_PC;
    SkrX64RunResult result = {0};
    /* Long REP operations yield after an internal iteration quantum, possibly
       without retiring an instruction. Resume their committed restart state.
       Independently bound runner calls and canonical-half transitions. */
    unsigned calls = 0, transitions = 0;
    const ReplaySnapshot snapshot = {
#ifdef SKR_DIAGNOSTIC_TRAMPOLINE_RAM
        .magic = UINT64_C(0x534b524c4f574131),
#else
        .magic = UINT64_C(0x534b524c4f434131),
#endif
        .ram_size = ram_size,
        .kernel_id = (save || resume) ? input_id(kernel, kernel_size) : 0,
        .initrd_id = (save || resume) ? input_id(initrd, initrd_size) : 0,
        .state_size = sizeof state, .devices_size = sizeof serial, .lapic_size = sizeof lapic,
        .mode = (unsigned)mode,
    };
    if (resume && !load_snapshot(resume, &snapshot, &state, &serial, &lapic, ram, ram_size,
                                 budget, max_calls, &total, &calls, &transitions)) {
        fprintf(stderr, "Local replay snapshot rejected\n");
        goto done;
    }
    if (resume) fprintf(stderr, "resumed-local retired=%" PRIu64 " calls=%u\n", total, calls);
    for (; calls < max_calls && total < budget;) {
        if (save && total >= after) {
            ReplaySnapshot current = snapshot;
            current.total = total;
            current.calls = calls;
            current.transitions = transitions;
            if (!save_snapshot(save, current, &state, &serial, &lapic, ram, ram_size)) {
                fprintf(stderr, "Local replay snapshot could not be written\n");
                goto done;
            }
            fprintf(stderr, "saved-local retired=%" PRIu64 " calls=%u\n", total, calls);
            save = NULL;
        }
        const uint64_t old_rip = state.rip, old_count = state.registers[1];
        const uint64_t start = old_rip >> 63 ? UINT64_C(0xffff800000000000) : 0;
        if (!canonical(old_rip)) break;
        ++calls;
        /* Deterministic diagnostic time, not a calibrated wall clock. A halted
           guest remains a reported stop; this tool does not fast-forward HLT. */
        const uint64_t slice = budget - total < 8192 ? budget - total : 8192;
        const uint64_t old_tick = state.tsc;
        status = skr_x64_run_system(&machine, &paging, &system, start,
                    (size_t)(UINT64_C(1) << 47), &state, (size_t)slice, mode, &result);
        const unsigned pit_before=serial.pit.counter;
        const unsigned pending_before=serial.pic.master.irr;
        uint64_t pit_ticks=state.tsc-old_tick;
#ifdef SKR_DIAGNOSTIC_LATE_PIT_DIVISOR
        /* Diagnostic alternate clock only for a resumed late-boot trial.
           Integral quotients preserve fractional phase across slices.
           Do not touch interrupt masks, delivery, or Linux watchdog. */
        if (resume && total>=UINT64_C(3100763303))
            pit_ticks = (total+result.instructions)/SKR_DIAGNOSTIC_LATE_PIT_DIVISOR -
                        total/SKR_DIAGNOSTIC_LATE_PIT_DIVISOR;
#endif
        const uint64_t expired=skr_x64_pit8254_advance(&serial.pit,&serial.pic,pit_ticks);
#ifdef SKR_DIAGNOSTIC_SAMPLE_LATE
        if (total>UINT64_C(3101005000) && transitions<8)
            fprintf(stderr,"timer ticks=%" PRIu64 " reload=%u mode=%u counter=%u->%u PIC=%02x->%02x expiry=%" PRIu64 "\n",
                    pit_ticks,serial.pit.reload,(unsigned)serial.pit.mode,
                    pit_before,serial.pit.counter,pending_before,(unsigned)serial.pic.master.irr,expired);
#else
        (void)pit_before; (void)pending_before; (void)expired;
#endif
        total += result.instructions;
#ifdef SKR_DIAGNOSTIC_SAMPLE_LATE
        if (!(calls & 7u)) {
            fprintf(stderr, "sample %" PRIu64 " %016" PRIx64 " %016" PRIx64
                            " %016" PRIx64 " %016" PRIx64 " %016" PRIx64
                            " %016" PRIx64 "\n",
                    total, state.rip, state.tsc, state.rflags, state.registers[4],
                    state.registers[0], state.registers[7]);
            if (state.rip >= UINT64_C(0xffffffff810e6400) &&
                state.rip < UINT64_C(0xffffffff810e6500))
                fprintf(stderr, "walk %" PRIu64 " %016" PRIx64 " %016" PRIx64
                                " %016" PRIx64 " %016" PRIx64 "\n",
                        total, state.rip, state.registers[6], state.registers[13], state.registers[14]);
        }
#endif

        if (status == SKR_X64_RUN_BUDGET_EXHAUSTED && total < budget) {
            if (result.instructions ||
                (state.rip == old_rip && state.registers[1] < old_count))
                continue;
            break; /* No demonstrated progress; do not spin. */
        }

#ifdef SKR_DIAGNOSTIC_SAMPLE_LATE
        if (status == SKR_X64_RUN_INVALID_PC) fprintf(stderr,"domain old=%016" PRIx64 " new=%016" PRIx64 " ins=%zu irq=%zu exception=%zu iret=%zu cs=%x vec=%u\n",old_rip,state.rip,result.instructions,result.interrupt_entries,result.exception_entries,result.interrupt_returns,(unsigned)state.cs,result.interrupt_vector);
#endif
        /* A valid interrupt may cross into the kernel before the first
           instruction at the userspace entry. Rebase the next slice only
           after a committed transition, and keep the hard transition cap. */
        if (status == SKR_X64_RUN_INVALID_PC && canonical(state.rip) &&
            ((state.rip >> 63) != (start >> 63)) &&
            (result.instructions ||
             (!start && (state.rip >> 63) && !(state.cs & 3u) && (result.interrupt_entries || result.exception_entries))) &&
            ++transitions <= 64) continue;
        break;
    }
    fprintf(stderr, "stop=%s rip=%016" PRIx64 " retired=%" PRIu64
                    " opcode=%x memory=%016" PRIx64 " port=%04x calls=%u rcx=%016" PRIx64 "\n",
            skr_x64_run_status_name(status), state.rip, total, result.stop_opcode,
            result.memory_address, (unsigned)result.port_io_port, calls, state.registers[1]);
    if (calls == max_calls && total < budget && status == SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "runner-call limit reached\n");
    /* Read diagnostic bytes through the final guest page tables, without
       setting A/D bits or invoking MMIO. Never guess bytes from the file. */
    if (status == SKR_X64_RUN_EXECUTION_FAILED) {
        fprintf(stderr, "terminal-mmu-status=%d rdi=%016" PRIx64
                        " rax=%016" PRIx64 " cr4=%016" PRIx64 "\n",
                (int)result.mmu_status, state.registers[7], state.registers[0],
                state.cr4_loaded ? state.cr4 : paging.cr4);
    }
    if (status == SKR_X64_RUN_UNSUPPORTED_GUEST ||
        status == SKR_X64_RUN_EXECUTION_FAILED
#ifdef SKR_DIAGNOSTIC_SAMPLE_LATE
        || status == SKR_X64_RUN_BUDGET_EXHAUSTED
#endif
        ) {
        SkrX64MmuConfig active = paging;
        if (state.cr3_loaded) active.cr3 = state.cr3;
        if (state.cr4_loaded) active.cr4 = state.cr4;
        if (state.mmu_controls_loaded) {
            active.nx_enabled = state.nx_enabled;
            active.write_protect = state.write_protect;
            active.cr0_extra_flags = state.cr0_extra_flags;
        }
        unsigned cpl = (state.segments_loaded ? state.cs : system.idt.cs) & 3u;
        fprintf(stderr, "guest-bytes=");
        for (unsigned i = 0; i < 15 && state.rip <= UINT64_MAX - i; ++i) {
            SkrX64MmuResult probe;
            const uint8_t *byte;
            if (skr_x64_mmu_probe(&machine, &active, state.rip + i,
                    SKR_X64_MMU_EXECUTE, cpl, &probe) != SKR_X64_MMU_OK ||
                skr_machine_ram_span(&machine, probe.physical_address, 1,
                    SKR_MACHINE_READ | SKR_MACHINE_EXECUTE, &byte) != SKR_MACHINE_OK)
                break;
            fprintf(stderr, "%02x", (unsigned)*byte);
        }
        fputc('\n', stderr);
    }
#ifdef SKR_DIAGNOSTIC_SAMPLE_LATE
    if (status == SKR_X64_RUN_INTERRUPT_FAULT || status == SKR_X64_RUN_SYSCALL_FAULT) {
        fprintf(stderr,"terminal detail irq=%d syscall=%d linear=%016" PRIx64
                       " mmu=%d machine=%d vec=%u cs=%x ss=%x rsp=%016" PRIx64
                       " flags=%016" PRIx64 " cr3=%016" PRIx64 " gdt=%016" PRIx64 " limit=%x\n",
            (int)result.interrupt_status,(int)result.syscall_status,result.interrupt.linear_address,
            (int)result.interrupt.mmu_status,(int)result.interrupt.machine_status,
            (unsigned)result.interrupt_vector,(unsigned)state.cs,(unsigned)state.ss,
            state.registers[4],state.rflags,state.cr3,state.gdtr_base,(unsigned)state.gdtr_limit);
        SkrX64MmuConfig active = paging;
        if (state.cr3_loaded) active.cr3=state.cr3;
        if (state.cr4_loaded) active.cr4=state.cr4;
        for (unsigned i=0;i<5;++i) {
            const uint64_t at=state.registers[4]+8u*i;
            SkrX64MmuResult desc;
            uint64_t value;
            if (skr_x64_mmu_probe(&machine,&active,at,SKR_X64_MMU_READ,0,&desc)==SKR_X64_MMU_OK &&
                skr_machine_read_le(&machine,desc.physical_address,8,&value)==SKR_MACHINE_OK)
                fprintf(stderr,"frame[%u]=%016" PRIx64 "\n",i,value);
        }
    }
#endif
    /* No stop status, including HLT, is a claim that Linux booted. */
    rc = 3;
done:
    free(ram); free(initrd); free(kernel);
    return rc;
}
