/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bounded, direct long-mode bzImage entry experiment; no firmware or disk. */
#include "skrillex/linux_bzimage.h"
#include "skrillex/x64_run.h"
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
} ReplayDevices;
static SkrMachineStatus ports(void *opaque, uint16_t port, unsigned width,
                              unsigned write, uint32_t *value) {
    ReplayDevices *s = opaque;
    /* PCI configuration mechanism #1: an empty bus, no fabricated devices.
       The address latch is readable; absent functions return all ones.
       Only aligned, architecturally sized accesses to this window work. */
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
    if (width != 1) return SKR_MACHINE_DEVICE_FAULT;
    if (port == 0x80) {
        if (!write) *value = 0;
        return SKR_MACHINE_OK;
    }
    if (port < 0x3f8 || port > 0x3ff) return SKR_MACHINE_DEVICE_FAULT;
    unsigned reg = port - 0x3f8;
    if (reg < 2 && (s->regs[3] & 0x80)) {
        uint8_t *d = reg ? &s->divisor_high : &s->divisor_low;
        if (write) *d = (uint8_t)*value; else *value = *d;
    } else if (write) {
        if (reg == 0) {
            if (fputc((uint8_t)*value, stdout) == EOF || fflush(stdout))
                return SKR_MACHINE_DEVICE_FAULT;
        } else if (reg != 5 && reg != 6) s->regs[reg] = (uint8_t)*value;
    } else {
        *value = reg == 0 ? 0 : reg == 2 ? 1 : reg == 5 ? 0x60 :
                 reg == 6 ? 0xb0 : s->regs[reg];
    }
    return SKR_MACHINE_OK;
}
static int canonical(uint64_t address) {
    return address <= UINT64_C(0x00007fffffffffff) ||
           address >= UINT64_C(0xffff800000000000);
}
/* Optional comparison evidence, not a restore format. Encode values
   explicitly: raw C structs contain padding and are not a portable digest. */
static void checkpoint(const SkrX64SystemState *cpu, const SkrX64MmuConfig *paging,
                       const SkrX64SystemConfig *system, const SkrX64Lapic *lapic,
                       const ReplayDevices *devices, const uint8_t *ram, size_t ram_size) {
    uint64_t hash = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < ram_size; ++i)
        hash = (hash ^ ram[i]) * UINT64_C(1099511628211);
    fprintf(stderr, "checkpoint-v2 ram-bytes=%zu ram-fnv1a=%016" PRIx64
                    " rip=%016" PRIx64 " rflags=%016" PRIx64 " defined=%016" PRIx64
                    " cr2=%016" PRIx64 " cr3=%016" PRIx64 " cr4=%016" PRIx64
                    " cs=%04x ss=%04x halted=%u shadow=%u gprs=",
            ram_size, hash, cpu->rip, cpu->rflags, cpu->defined_flags,
            cpu->cr2, cpu->cr3_loaded ? cpu->cr3 : paging->cr3,
            cpu->cr4_loaded ? cpu->cr4 : paging->cr4,
            (unsigned)(cpu->segments_loaded ? cpu->cs : system->idt.cs),
            (unsigned)(cpu->segments_loaded ? cpu->ss : system->idt.ss),
            cpu->halted, cpu->interrupt_shadow);
    for (size_t i = 0; i < 16; ++i)
        fprintf(stderr, "%s%016" PRIx64, i ? "," : "", cpu->registers[i]);
    fprintf(stderr, " lapic=%u:%08x:%08x", (unsigned)lapic->mapped,
            (unsigned)lapic->tpr, (unsigned)lapic->svr);
    for (size_t i = 0; i < 8; ++i)
        fprintf(stderr, ":%08x/%08x", (unsigned)lapic->irr[i], (unsigned)lapic->isr[i]);
    fprintf(stderr, " pci-cf8=%08" PRIx32 "\n", devices->pci_address);
}

int main(int argc, char **argv) {
    uint64_t mib, budget, progress = 0;
    int report_checkpoint = 0, bad_option = 0;
    static const char progress_option[] = "--progress-every=";
    for (int i = 6; i < argc; ++i) {
        if (!report_checkpoint && !strcmp(argv[i], "--checkpoint")) report_checkpoint = 1;
        else if (!progress && !strncmp(argv[i], progress_option, sizeof progress_option - 1) &&
                 number(argv[i] + sizeof progress_option - 1, &progress) && progress) {}
        else bad_option = 1;
    }
    if (argc < 6 || bad_option || sizeof(size_t) < 8 || !number(argv[3], &mib) ||
        mib < 32 || mib > 1024 || !number(argv[4], &budget) ||
        !budget || budget > UINT64_C(2000000000) ||
        (progress && (progress > budget || budget / progress > 2000)) ||
        (strcmp(argv[5], "reference") && strcmp(argv[5], "native"))) {
        fprintf(stderr, "Usage: %s bzImage initrd-or-- RAM-MiB instruction-budget reference|native "
                        "[--checkpoint] [--progress-every=INSTRUCTIONS]\n", argv[0]);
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
        {0, MIB, SKR_LINUX_E820_RESERVED},
        {MIB, ram_size - MIB, SKR_LINUX_E820_RAM}
    };
    const SkrLinuxBzImageOptions opts = {
        .command_line_address = COMMAND, .initrd_address = (uint32_t)initrd_at,
        .initrd_size = (uint32_t)initrd_size
    };
    ram = calloc(1, ram_size);
    if (!ram) goto done;
    if (skr_linux_bzimage_build_zero_page_options(kernel, kernel_size, kernel_size,
            map, 2, &opts, ram + BOOT) != SKR_LINUX_BZIMAGE_OK) {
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
    if (skr_machine_map_ram(&machine, 0, ram, ram_size,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) != SKR_MACHINE_OK ||
        skr_x64_lapic_map(&lapic, &machine, SKR_X64_LAPIC_BASE) != SKR_MACHINE_OK) goto done;
    const SkrX64MmuConfig paging = {
        .cr3 = TABLE, .physical_address_bits = 36, .write_protect = 1,
        .nx_enabled = 1, .cr4 = SKR_X64_CR4_PAE | SKR_X64_CR4_PSE
    };
    const SkrX64SystemConfig system = {
        .idt = {.cs = 16, .ss = 24, .gdtr_base = GDT, .gdtr_limit = 31, .gdtr_loaded = 1},
        .lapic = &lapic, .port_io = ports, .port_io_context = &serial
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
    uint64_t next_progress = progress;
    const unsigned max_calls = 262144;
    for (; calls < max_calls && total < budget;) {
        const uint64_t old_rip = state.rip, old_count = state.registers[1];
        const uint64_t start = old_rip >> 63 ? UINT64_C(0xffff800000000000) : 0;
        if (!canonical(old_rip)) break;
        ++calls;
        uint64_t slice = budget - total;
        if (progress && next_progress - total < slice)
            slice = next_progress - total;
        status = skr_x64_run_system(&machine, &paging, &system, start,
                    (size_t)(UINT64_C(1) << 47), &state, (size_t)slice, mode, &result);
        total += result.instructions;
        if (progress && total == next_progress) {
            fprintf(stderr, "progress retired=%" PRIu64 " rip=%016" PRIx64 "\n",
                    total, state.rip);
            fflush(stderr);
            next_progress += progress;
        }
        if (status == SKR_X64_RUN_BUDGET_EXHAUSTED && total < budget) {
            if (result.instructions ||
                (state.rip == old_rip && state.registers[1] < old_count))
                continue;
            break; /* No demonstrated progress; do not spin. */
        }
        if (status == SKR_X64_RUN_INVALID_PC && canonical(state.rip) &&
            ((state.rip >> 63) != (start >> 63)) && result.instructions &&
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
    if (status == SKR_X64_RUN_UNSUPPORTED_GUEST) {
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
    if (report_checkpoint) checkpoint(&state, &paging, &system, &lapic, &serial, ram, ram_size);
    /* No stop status, including HLT, is a claim that Linux booted. */
    rc = 3;
done:
    free(ram); free(initrd); free(kernel);
    return rc;
}
