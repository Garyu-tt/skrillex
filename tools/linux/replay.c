/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bounded direct long-mode bzImage entry, optionally with a virtio-blk image. */
#define _FILE_OFFSET_BITS 64
#include "skrillex/linux_bzimage.h"
#include "skrillex/x64_run.h"
#include "skrillex/x64_pic8259.h"
#include "skrillex/x64_pit8254.h"
#include "skrillex/x64_uart16550.h"
#include "replay_budget.h"
#include "replay_clock.h"
#include "replay_disk.h"
#include "replay_profile16.h"
#include "skrillex/linux_direct16.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <poll.h>
#include <unistd.h>

enum { PAGE = 4096, MIB = 1024 * 1024, BOOT = 0x90000, COMMAND = 0x91000,
       STACK = 0x8f000, TABLE = 0x1000, GDT = 0x7000 };
static const char command[] =
    "console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 nokaslr maxcpus=1 rdinit=/init";
_Static_assert(sizeof command + sizeof REPLAY_DISK_CMDLINE - 1 <= PAGE,
               "command line must fit the reserved page");

static int distinct_input(int fd, const char *path) {
    struct stat disk, input;
    return !fstat(fd, &disk) && !stat(path, &input) &&
           (disk.st_dev != input.st_dev || disk.st_ino != input.st_ino);
}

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
    SkrX64Uart16550 uart;
    uint8_t tx;
    uint32_t pci_address;
    SkrX64Pic8259 pic;
    SkrX64Pit8254 pit;
    SkrX64Rtc rtc;
} ReplayDevices;
static void com1_irq(void *context, unsigned level) {
    (void)skr_x64_pic8259_set_irq(context, SKR_X64_UART16550_COM1_IRQ, level);
}

/* Opt-in stdin. Leave a pending byte in the host until the guest has
 * consumed RBR. Neither EOF nor an idle host console stalls guest time. */
static int receive_input(SkrX64Uart16550 *uart, int *active) {
    if (!*active || uart->rx_ready) return 1;
    struct pollfd input = {.fd = STDIN_FILENO, .events = POLLIN};
    int ready = poll(&input, 1, 0);
    if (ready < 0) return errno == EINTR;
    if (!ready) return 1;
    if (input.revents & (POLLERR | POLLNVAL)) return 0;
    uint8_t byte;
    ssize_t n = read(input.fd, &byte, 1);
    if (n < 0) return errno == EINTR || errno == EAGAIN;
    if (!n) { *active = 0; return 1; }
    return skr_x64_uart16550_receive(uart, byte);
}

static SkrMachineStatus ports(void *opaque, uint16_t port, unsigned width,
                              unsigned write, uint32_t *value) {
    ReplayDevices *s = opaque;
    SkrMachineStatus device = skr_x64_pic8259_port_io(&s->pic, port, width, write, value);
    if (device != SKR_MACHINE_UNMAPPED) return device;
    device = skr_x64_pit8254_port_io(&s->pit, port, width, write, value);
    if (device != SKR_MACHINE_UNMAPPED) return device;
    device = skr_x64_rtc_port_io(&s->rtc, port, width, write, value);
    if (device != SKR_MACHINE_UNMAPPED) return device;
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
    /* The legacy byte output delay is ordered by the synchronous bus. */
    if (port == 0xed && write) return SKR_MACHINE_OK;
    if (port == 0x80) {
        if (!write) *value = 0;
        return SKR_MACHINE_OK;
    }
    device = skr_x64_uart16550_port_io(&s->uart, port, width, write, value);
    if (device == SKR_MACHINE_UNMAPPED) return SKR_MACHINE_DEVICE_FAULT;
    if (device == SKR_MACHINE_OK && s->uart.tx_length) {
        s->uart.tx_length = 0;
        if (fputc(s->tx, stdout) == EOF || fflush(stdout)) return SKR_MACHINE_DEVICE_FAULT;
    }
    return device;
}
static int canonical(uint64_t address) {
    return address <= UINT64_C(0x00007fffffffffff) ||
           address >= UINT64_C(0xffff800000000000);
}
int main(int argc, char **argv) {
    uint64_t mib, budget, max_calls = SKR_LINUX_REPLAY_MAX_CALLS;
    uint64_t progress_interval = 0;
    int seen_max_calls = 0, seen_progress = 0, invalid_option = 0;
    ReplayDisk disk = {0}, media = {0};
    const char *disk_path = NULL, *media_path = NULL;
    ReplayProfile16 profile = {0};
    const char *custom = NULL;
    int writable = 0, serial_input = 0, profile16 = 0;
    if (argc < 6 || argc > 13 || sizeof(size_t) < 8 ||
        !number(argv[3], &mib) ||
        mib < 32 || mib > 3072 || !number(argv[4], &budget) ||
        !budget || budget > SKR_LINUX_REPLAY_MAX_RETIRED ||
        (strcmp(argv[5], "reference") && strcmp(argv[5], "native")))
        invalid_option = 1;
    for (int i = 6; !invalid_option && i < argc; ++i) {
        uint64_t value;
        if (!strcmp(argv[i], "--profile16")) {
            if (profile16) invalid_option = 1;
            profile16 = 1;
        } else if (!strncmp(argv[i], "--cmdline=", 10)) {
            if (custom || !argv[i][10]) invalid_option = 1;
            custom = argv[i] + 10;
        } else if (!strcmp(argv[i], "--serial-stdin")) {
            if (serial_input) invalid_option = 1;
            serial_input = 1;
        } else if (!strncmp(argv[i], "--media-ro=", 11)) {
            if (media_path || !argv[i][11]) invalid_option = 1;
            media_path = argv[i] + 11;
        } else if (!strncmp(argv[i], "--disk-ro=", 10) || !strncmp(argv[i], "--disk-rw=", 10)) {
            if (disk_path || !argv[i][10]) invalid_option = 1;
            disk_path = argv[i] + 10;
            writable = argv[i][8] == 'w';
        } else if (!strncmp(argv[i], "--max-calls=", 12)) {
            if (seen_max_calls || !number(argv[i] + 12, &value) || !value ||
                value > SKR_LINUX_REPLAY_MAX_CALLS)
                invalid_option = 1;
            else {
                max_calls = value;
                seen_max_calls = 1;
            }
        } else if (!strncmp(argv[i], "--progress=", 11)) {
            if (seen_progress || !number(argv[i] + 11, &value) || !value ||
                value > budget)
                invalid_option = 1;
            else {
                progress_interval = value;
                seen_progress = 1;
            }
        } else {
            invalid_option = 1;
        }
    }
    if (!invalid_option && (profile16 ? ((mib != 1536 && mib != 3072) || !strcmp(argv[2], "-"))
                                      : mib > 1024)) invalid_option = 1;
    if (invalid_option) {
        fprintf(stderr, "Usage: %s bzImage initrd-or-- RAM-MiB instruction-budget reference|native "
                        "[--max-calls=N] [--progress=N] [--disk-ro=RAW|--disk-rw=RAW] [--serial-stdin] "
                        "[--media-ro=IMAGE] [--profile16] [--cmdline=TEXT]\n", argv[0]);
        return 2;
    }
    const size_t ram_size = (size_t)mib * MIB;
    size_t kernel_size = 0, initrd_size = 0;
    uint8_t *kernel = read_input(argv[1], &kernel_size, 128u * MIB);
    uint8_t *initrd = strcmp(argv[2], "-") ?
        read_input(argv[2], &initrd_size, profile16 ? 512u * MIB : ram_size) : NULL;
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
    SkrMachine machine = {0};
    uint64_t load;
    char cmdline[PAGE];
    /* Describe the two independent MMIO windows before any bootloader
     * delimiter in a supplied command line. Keep the legacy default intact. */
    const char *disk_arg = disk_path ? REPLAY_DISK_CMDLINE : "";
    const char *media_arg = media_path ? REPLAY_MEDIA_CMDLINE : "";
    int length;
    if (custom && (disk_path || media_path)) {
        /* Both descriptors include a leading space. */
        length = snprintf(cmdline, sizeof cmdline, "%s%s %s",
                          disk_path ? disk_arg + 1 : media_arg + 1,
                          disk_path ? media_arg : "", custom);
    } else {
        length = snprintf(cmdline, sizeof cmdline, "%s%s%s", custom ? custom : command,
                          disk_arg, media_arg);
    }
    const uint32_t command_max = get32(kernel + 0x238);
    if (length < 0 || (size_t)length >= sizeof cmdline ||
        (uint32_t)length > (command_max ? command_max : 255u)) {
        fprintf(stderr, "Command line exceeds boot protocol limit\n");
        goto done;
    }
    if (profile16) {
        if (!replay_profile16_prepare(&profile, &machine, kernel, kernel_size,
                                      initrd, initrd_size, (unsigned)mib, cmdline)) {
            perror("Cannot prepare profile 16 guest memory");
            goto done;
        }
        load = SKR_LINUX_DIRECT16_KERNEL_BASE;
        fprintf(stderr, "profile=16 ram-mib=%" PRIu64 " kernel=%zu initrd=%zu\n",
                mib, kernel_size, initrd_size);
    } else {
        const uint64_t align = info.kernel_alignment;
        load = info.preferred_address;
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
        memcpy(ram + COMMAND, cmdline, strlen(cmdline) + 1);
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
        if (skr_machine_map_ram(&machine, 0, ram, ram_size,
                SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) != SKR_MACHINE_OK) goto done;
    }
    SkrX64Lapic lapic = {0};
    ReplayDevices serial = {0};
    skr_x64_pic8259_init(&serial.pic);
    if (!skr_x64_uart16550_init(&serial.uart, &serial.tx, 1)) goto done;
    serial.uart.msr = 0xb0;
    skr_x64_uart16550_connect_irq(&serial.uart, com1_irq, &serial.pic);
    skr_x64_pit8254_init(&serial.pit);
    skr_x64_rtc_init(&serial.rtc);
    skr_x64_rtc_advance(&serial.rtc, &serial.pic, 0);
    const SkrX64InterruptSource interrupt_source = skr_x64_pic8259_source(&serial.pic);
    if (skr_x64_lapic_map(&lapic, &machine, SKR_X64_LAPIC_BASE) != SKR_MACHINE_OK) goto done;
    if (media_path) {
        if (!replay_media_attach(&media, &machine, &serial.pic, media_path)) {
            perror("Cannot attach read-only media");
            goto done;
        }
        fprintf(stderr, "virtio-media mode=ro bytes=%" PRIu64 "%s\n",
                media.block.size, REPLAY_MEDIA_CMDLINE);
    }
    if (disk_path) {
        if (!replay_disk_attach(&disk, &machine, &serial.pic, disk_path, writable)) {
            perror("Cannot attach dedicated RAW image");
            goto done;
        }
        if (writable && (!distinct_input(disk.fd, argv[1]) ||
                         (media_path && !distinct_input(disk.fd, media_path)) ||
                         (initrd && !distinct_input(disk.fd, argv[2])))) {
            fprintf(stderr, "Writable RAW must be separate from boot inputs\n");
            goto done;
        }
        fprintf(stderr, "virtio-blk mode=%s bytes=%" PRIu64 "%s\n",
                writable ? "rw" : "ro", disk.block.size, REPLAY_DISK_CMDLINE);
    }
    const SkrX64MmuConfig paging = {
        .cr3 = profile16 ? SKR_LINUX_DIRECT16_PML4 : TABLE,
        .physical_address_bits = 36, .write_protect = 1,
        .nx_enabled = 1, .cr4 = SKR_X64_CR4_PAE | SKR_X64_CR4_PSE
    };
    const SkrX64SystemConfig system = {
        .idt = {.cs = 16, .ss = 24, .gdtr_base = profile16 ? SKR_LINUX_DIRECT16_GDT : GDT,
                .gdtr_limit = 31, .gdtr_loaded = 1},
        .lapic = &lapic, .port_io = ports, .port_io_context = &serial,
        .interrupt_source = &interrupt_source
    };
    SkrX64SystemState state = {
        .registers = {[4] = profile16 ? SKR_LINUX_DIRECT16_STACK : STACK,
                      [6] = profile16 ? SKR_LINUX_DIRECT16_BOOT_PARAMS : BOOT},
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
    uint64_t calls = 0, previous_progress = 0;
    SkrLinuxReplayIdle idle = {0};
    unsigned transitions = 0;
    int accounting_fault = 0;
    for (; calls < max_calls && total < budget;) {
        const uint64_t old_rip = state.rip, old_count = state.registers[1];
        const uint64_t start = old_rip >> 63 ? UINT64_C(0xffff800000000000) : 0;
        if (!canonical(old_rip)) break;
        if (!receive_input(&serial.uart, &serial_input)) {
            fprintf(stderr, "COM1 input failed\n");
            goto done;
        }
        ++calls;
        const uint64_t slice = budget - total < SKR_LINUX_REPLAY_SLICE ?
                               budget - total : SKR_LINUX_REPLAY_SLICE;
        status = skr_x64_run_system(&machine, &paging, &system, start,
                    (size_t)(UINT64_C(1) << 47), &state, (size_t)slice, mode, &result);
        if (!skr_linux_replay_commit_slice(&serial.pit, &serial.pic, &total,
                                           budget, slice, &result)) {
            accounting_fault = 1;
            break;
        }
        skr_x64_rtc_advance(&serial.rtc, &serial.pic, result.instructions);
        if (skr_linux_replay_progress_due(previous_progress, total,
                                          progress_interval)) {
            fprintf(stderr, "progress retired=%" PRIu64 " calls=%" PRIu64
                            " rip=%016" PRIx64 "\n",
                    total, calls, state.rip);
            previous_progress = total;
        }
        if (status == SKR_X64_RUN_HALTED && calls < max_calls && total < budget &&
            skr_linux_replay_wake(&serial.pit, &serial.pic, &state, &idle, &serial.rtc))
            continue;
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
                    " opcode=%x memory=%016" PRIx64 " port=%04x calls=%" PRIu64 " rcx=%016" PRIx64 "\n",
            accounting_fault ? "runner accounting fault" :
            skr_x64_run_status_name(status), state.rip, total, result.stop_opcode,
            result.memory_address, (unsigned)result.port_io_port, calls, state.registers[1]);
    if (idle.pending_wakes || idle.pit_wakes || idle.rtc_wakes)
        fprintf(stderr, "hlt pending-wakes=%" PRIu64 " pit-wakes=%" PRIu64
                        " rtc-wakes=%" PRIu64 " idle-ticks=%" PRIu64 "\n",
                idle.pending_wakes, idle.pit_wakes, idle.rtc_wakes, idle.ticks);
    if (!accounting_fault && calls == max_calls && total < budget &&
        status == SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "runner-call limit reached\n");
    /* Read diagnostic bytes through the final guest page tables, without
       setting A/D bits or invoking MMIO. Never guess bytes from the file. */
    if (!accounting_fault && status == SKR_X64_RUN_UNSUPPORTED_GUEST) {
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
    /* No stop status, including HLT, is a claim that Linux booted. */
    rc = 3;
done:
    if (media.pic)
        fprintf(stderr, "virtio-media read=%" PRIu64 " written=%" PRIu64 "\n",
                media.read_bytes, media.written_bytes);
    if (!replay_disk_close(&media)) {
        fprintf(stderr, "Read-only media close failed\n");
        rc = 2;
    }
    if (disk.pic)
        fprintf(stderr, "virtio-blk read=%" PRIu64 " written=%" PRIu64 " guest-flushes=%" PRIu64 "\n",
                disk.read_bytes, disk.written_bytes, disk.flushes);
    if (!replay_disk_close(&disk)) {
        fprintf(stderr, "RAW image sync/close failed\n");
        rc = 2;
    }
    replay_profile16_close(&profile);
    free(ram); free(initrd); free(kernel);
    return rc;
}
