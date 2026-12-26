/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bounded direct long-mode bzImage entry, optionally with a virtio-blk image. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#define _FILE_OFFSET_BITS 64
#include "skrillex/linux_bzimage.h"
#include "skrillex/x64_run.h"
#include "skrillex/x64_pic8259.h"
#include "skrillex/x64_pit8254.h"
#include "skrillex/x64_uart16550.h"
#include "replay_budget.h"
#include "replay_system.h"
#include "replay_fault_report.h"
#include "replay_code_fingerprint.h"
#include "replay_disk.h"
#include "replay_net.h"
#include "replay_gpu.h"
#include "replay_input.h"
#ifdef SKR_REPLAY_HOST_OUTPUT
#ifndef SKR_REPLAY_GPU_VIRGL
#error SKR_REPLAY_HOST_OUTPUT requires SKR_REPLAY_GPU_VIRGL
#endif
#include "replay_host_output.h"
#endif
#include "replay_profile16.h"
#if defined(SKR_REPLAY_INSTALLED1280) || defined(SKR_REPLAY_INSTALLED1216)
#if !defined(SKR_X64_SYSTEM_CANONICAL_PAIR) || defined(SKR_LD16_HOST_MEASURE)
#error "installed replay requires hosted canonical windows and excludes installer measurement"
#endif
#include "replay_installed.h"
#endif
#include "replay_rng_seed.h"
#ifdef SKR_REPLAY_KERNEL_ZSTD
#include "replay_kernel_zstd.h"
#endif
#include "skrillex/linux_direct16.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <poll.h>
#include <unistd.h>
#include <time.h>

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
static int transmit(void *context, uint8_t byte) {
    (void)context;
    return fputc(byte, stdout) != EOF && !fflush(stdout);
}

static void show_progress(void *context, uint64_t total, uint64_t calls, uint64_t rip) {
    (void)context;
    fprintf(stderr, "progress retired=%" PRIu64 " calls=%" PRIu64
                    " rip=%016" PRIx64 "\n", total, calls, rip);
}

typedef struct ReplayHostStatistics {
    struct timespec start;
    const char *mode;
    int clock_valid;
#if defined(SKR_REPLAY_GPU_VIRGL) && (defined(SKR_DIAGNOSTIC_GPU_SUBMITS) || defined(SKR_DIAGNOSTIC_GPU_BACKING))
    const SkrVirtioGpu *gpu;
#endif
} ReplayHostStatistics;

static void start_statistics(ReplayHostStatistics *host) {
    host->clock_valid = !clock_gettime(CLOCK_MONOTONIC, &host->start) &&
        host->start.tv_sec >= 0 && host->start.tv_nsec >= 0 &&
        host->start.tv_nsec < 1000000000L;
}

static void show_statistics(void *context, const ReplayStatistics *stats) {
    ReplayHostStatistics *host = context;
    struct timespec now;
    uint64_t elapsed = 0;
    if (host->clock_valid &&
        (clock_gettime(CLOCK_MONOTONIC, &now) || now.tv_sec < 0 ||
         now.tv_nsec < 0 || now.tv_nsec >= 1000000000L ||
         !replay_stats_elapsed((uint64_t)host->start.tv_sec,
            (uint32_t)host->start.tv_nsec, (uint64_t)now.tv_sec,
            (uint32_t)now.tv_nsec, &elapsed))) host->clock_valid = 0;
    fprintf(stderr, "runtime-stats final=%u mode=%s elapsed-ns=%" PRIu64
        " clock-valid=%d retired=%" PRIu64 " calls=%" PRIu64 " rip=%016" PRIx64
        " results=%" PRIu64 " native-blocks=%" PRIu64 " cache-hits=%" PRIu64
        " counter-overflow=%u status=%u accounting-fault=%u\n",
        stats->final, host->mode, elapsed, host->clock_valid, stats->retired,
        stats->calls, stats->rip, stats->results, stats->native_blocks,
        stats->cache_hits, stats->overflow, (unsigned)stats->status,
        stats->accounting_fault);
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
    /* No new clock read or guest data. Emitted only with --runtime-stats. */
    fprintf(stderr, "fixed-cache-stats version=2 final=%u retired=%" PRIu64
                    " calls=%" PRIu64, stats->final, stats->retired, stats->calls);
#define SHOW_FIXED_STAT(name) fprintf(stderr, " " #name "=%" PRIu64, stats->fixed_cache.name);
    SKR_X64_FIXED_STATS_FIELDS(SHOW_FIXED_STAT)
#undef SHOW_FIXED_STAT
    fprintf(stderr, " overflow=%u\n", stats->fixed_cache.overflow);
#endif
#if defined(SKR_DIAGNOSTIC_GPU_SUBMITS) && defined(SKR_REPLAY_GPU_VIRGL)
    SkrVirtioGpuSubmitStats submits;
    if (skr_virtio_gpu_submit_stats(host->gpu, &submits))
        fprintf(stderr, "gpu-submit-stats version=1 final=%u retired=%" PRIu64 " calls=%" PRIu64
                " completed=%" PRIu64 " nonempty=%" PRIu64 " payload-bytes=%" PRIu64
                " resets=%" PRIu64 " overflow=%u\n",
                stats->final, stats->retired, stats->calls, submits.completed,
                submits.nonempty, submits.payload_bytes, submits.resets, submits.overflow);
#endif
#if defined(SKR_DIAGNOSTIC_GPU_BACKING) && defined(SKR_REPLAY_GPU_VIRGL)
    SkrVirtioGpuBackingStats b;
    if (skr_virtio_gpu_backing_stats(host->gpu, &b)) {
        static const char *const reason[] = {
            "none", "invalid", "command-limit", "request-oom", "entry-limit", "resource-limit",
            "total-limit", "sg-oom", "shadow-oom", "backend", "finish", "quarantine",
#ifdef SKR_VIRTIO_GPU_SG_LIMIT_BYTES
            "sg-limit",
#endif
        };
        _Static_assert(sizeof(reason) / sizeof(*reason) == SKR_GPU_BACKING_REJECT_COUNT,
                       "GPU backing rejection names");
#ifdef SKR_VIRTIO_GPU_SG_LIMIT_BYTES
        fprintf(stderr, "gpu-backing-stats version=2 final=%u retired=%" PRIu64 " calls=%" PRIu64
#else
        fprintf(stderr, "gpu-backing-stats version=1 final=%u retired=%" PRIu64 " calls=%" PRIu64
#endif
                " shadow-bytes=%" PRIu64 " sg-bytes=%" PRIu64 " total-bytes=%" PRIu64
                " peak-shadow-bytes=%" PRIu64 " peak-sg-bytes=%" PRIu64 " peak-total-bytes=%" PRIu64
                " peak-requested-bytes=%" PRIu64 " max-control-bytes=%" PRIu64
                " max-attach-bytes=%" PRIu64 " max-shadow-request=%" PRIu64 " max-sg-request=%" PRIu64
                " attempts=%" PRIu64 " completed=%" PRIu64 " resets=%" PRIu64,
                stats->final, stats->retired, stats->calls, b.shadow_bytes, b.sg_bytes, b.total_bytes,
                b.peak_shadow_bytes, b.peak_sg_bytes, b.peak_total_bytes, b.peak_requested_bytes,
                b.max_control_bytes, b.max_attach_bytes, b.max_shadow_request, b.max_sg_request,
                b.attempts, b.completed, b.resets);
        for (unsigned i = 1; i < SKR_GPU_BACKING_REJECT_COUNT; ++i)
            fprintf(stderr, " reject-%s=%" PRIu64, reason[i], b.rejected[i]);
#ifdef SKR_VIRTIO_GPU_SG_LIMIT_BYTES
        fprintf(stderr, " sg-limit-bytes=%" PRIu64, b.sg_limit_bytes);
#endif
        fprintf(stderr, " last-rejection=%s quarantined=%u backend-error=%u overflow=%u\n",
                reason[b.last_rejection], b.quarantined, (unsigned)b.backend_error, b.overflow);
    }
#endif
}

/* Guest time uses a separate, explicitly selected provider. Runtime statistics
 * and --rtc-host alone never change deterministic guest timing. */
static int host_monotonic_now(void *context, uint64_t *value) {
    /* --clock-slow: guest time runs this many times slower than the host's. */
    const unsigned *slow = context;
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) {
        perror("Cannot sample host monotonic clock"); return 0;
    }
    if (now.tv_sec < 0 || now.tv_nsec < 0 || now.tv_nsec >= 1000000000L) {
        fputs("Invalid host monotonic timestamp\n", stderr); return 0;
    }
    const uint64_t seconds = (uint64_t)now.tv_sec, fraction = (uint64_t)now.tv_nsec;
    if (seconds > UINT64_MAX / SKR_REPLAY_NS_PER_SECOND ||
        seconds * SKR_REPLAY_NS_PER_SECOND > UINT64_MAX - fraction) {
        fputs("Host monotonic timestamp overflows uint64 nanoseconds\n", stderr); return 0;
    }
    *value = (seconds * SKR_REPLAY_NS_PER_SECOND + fraction) / *slow;
    return 1;
}
static int host_monotonic_wait(void *context, uint64_t requested) {
    (void)context;
    if (!requested || requested > SKR_REPLAY_HOST_IDLE_MAX_NS) return 0;
    const struct timespec delay = {.tv_sec = 0, .tv_nsec = (long)requested};
    if (!nanosleep(&delay, NULL) || errno == EINTR) return 1;
    perror("Cannot wait on host monotonic clock");
    return 0;
}

/* Opt-in stdin. Leave a pending byte in the host until the guest has
 * consumed RBR. Neither EOF nor an idle host console stalls guest time. */
static int receive_input(SkrX64Uart16550 *uart, void *opaque) {
    int *active = opaque;
    if (!*active || uart->rx_ready || (uart->mcr & SKR_X64_UART16550_LOOP)) return 1;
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

/* Host calendar seeding is an explicit opt-in; default replay keeps its
 * original calendar. Program the standard CMOS interface before guest entry. */
static int seed_host_rtc(SkrX64Rtc *rtc) {
    time_t now = time(NULL);
    struct tm *view = now == (time_t)-1 ? NULL : gmtime(&now);
    if (!view || view->tm_year < -1900 || view->tm_year > 8099) return 0;
    const struct tm utc = *view;
    unsigned year = (unsigned)(utc.tm_year + 1900);
    const unsigned registers[] = {11, 0, 2, 4, 6, 7, 8, 9, 0x32, 11};
    const unsigned values[] = {0x82, (unsigned)utc.tm_sec, (unsigned)utc.tm_min,
        (unsigned)utc.tm_hour, (unsigned)utc.tm_wday + 1, (unsigned)utc.tm_mday,
        (unsigned)utc.tm_mon + 1, year % 100, year / 100, 2};
    for (unsigned index = 0; index < sizeof registers / sizeof registers[0]; ++index) {
        uint32_t reg = registers[index], value = values[index];
        if (reg != 11) value = value / 10 * 16 + value % 10;
        if (skr_x64_rtc_port_io(rtc, 0x70, 1, 1, &reg) != SKR_MACHINE_OK ||
            skr_x64_rtc_port_io(rtc, 0x71, 1, 1, &value) != SKR_MACHINE_OK) return 0;
    }
    char selected[32];
    if (!strftime(selected, sizeof selected, "%Y-%m-%dT%H:%M:%SZ", &utc)) return 0;
    fprintf(stderr, "rtc-host utc=%s unix=%jd\n", selected, (intmax_t)now);
    return 1;
}

#if defined(SKR_REPLAY_NET_USER) || defined(SKR_REPLAY_GPU_VIRGL) || defined(SKR_REPLAY_INPUT_EVDEV)
typedef struct ReplayHostServices {
    ReplayNet *network;
    ReplayGpu *gpu;
    ReplayInput *inputs;
    unsigned input_count;
} ReplayHostServices;

/* One CPU-owned event pump. Neither native library owns guest RAM or a worker
 * that can race CPU execution. A completed GPU IRQ must not wait for sockets. */
static int host_service(void *context, int may_wait) {
    ReplayHostServices *services = context;
#ifdef SKR_REPLAY_GPU_VIRGL
    if (services->gpu) {
        if (!replay_gpu_poll(services->gpu)) return 0;
        if (skr_virtio_mmio_irq_pending(&services->gpu->transport)) may_wait = 0;
    }
#endif
#ifdef SKR_REPLAY_INPUT_EVDEV
    if (services->input_count) {
        /* Network's existing poll owns the idle wait when both are enabled.
         * Otherwise wait on these fds only, with the same 10ms upper bound. */
        unsigned wait = may_wait && !services->network ? 10u : 0u;
        if (!replay_input_service(services->inputs, services->input_count, wait)) return 0;
        if (replay_input_irq_pending(services->inputs, services->input_count)) may_wait = 0;
    }
#endif
#ifdef SKR_REPLAY_NET_USER
    if (services->network && !replay_net_service(services->network, may_wait)) return 0;
#else
    (void)may_wait;
#endif
    return 1;
}
#endif

int main(int argc, char **argv) {
#ifdef SKR_DIAGNOSTIC_PROBE_AMD64_V1
    fputs("SKRILLEX_EXPERIMENTAL_AMD64_V1: unqualified CPUID probe; "
          "uncovered instructions may stop execution; not a release profile\n", stderr);
#endif
#ifdef SKR_LD16_HOST_MEASURE
    /* Dedicated hosted reference measurement. The call ceiling and
     * maximum slice size set an independent, finite upper bound. */
    uint64_t retired_limit = SKR_LINUX_REPLAY_MAX_CALLS * SKR_LINUX_REPLAY_SLICE;
#else
    uint64_t retired_limit = SKR_LINUX_REPLAY_MAX_RETIRED;
#endif
    uint64_t mib, budget, max_calls = 0, call_limit = SKR_LINUX_REPLAY_MAX_CALLS;
    uint64_t progress_interval = 0;
    int seen_progress = 0, invalid_option = 0;
    const char *boot_budget = NULL;
    ReplayDisk disk = {0}, media = {0};
#ifdef SKR_REPLAY_NET_USER
    ReplayNet network = {0};
#endif
#ifdef SKR_REPLAY_GPU_VIRGL
    ReplayGpu graphics = {0};
#endif
#ifdef SKR_REPLAY_HOST_OUTPUT
    ReplayHostOutput host_output = {0};
#endif
#ifdef SKR_REPLAY_INPUT_EVDEV
    ReplayInput inputs[REPLAY_INPUT_MAX_DEVICES] = {0};
    const char *input_paths[REPLAY_INPUT_MAX_DEVICES] = {0};
#endif
    unsigned input_count = 0;
    const char *disk_path = NULL, *media_path = NULL, *cow_path = NULL;
    uint64_t cow_limit = 0;
    int disk_zstd = 0;
    ReplayProfile16 profile = {0};
#ifdef REPLAY_INSTALLED_MIB
    ReplayInstalled installed = {0};
    int installed_mode = 0;
#endif
#ifdef SKR_REPLAY_KERNEL_ZSTD
    ReplayKernelZstd native_image = {0};
#endif
    const char *custom = NULL;
    int writable = 0, serial_input = 0, profile16 = 0, net_user = 0, rtc_host = 0;
    int native_kernel = 0, rng_seed_host = 0, runtime_stats = 0, code_fingerprint = 0;
    int clock_host = 0;
    int gpu_api = 0, gpu_software_test = 0, seen_gpu_device = 0;
    const char *output_options = NULL;
    unsigned gpu_device = 0;
    unsigned cycles_per_tick = 0;
    int apic = 0;
    unsigned cpus = 1, clock_slow = 1;
    int seen_clock_slow = 0;
    const int maximum_argc = 21
#ifdef SKR_REPLAY_KERNEL_ZSTD
        + 3
#endif
#ifdef SKR_REPLAY_GPU_VIRGL
        + 3
#endif
#ifdef SKR_REPLAY_HOST_OUTPUT
        + 1
#endif
#ifdef SKR_REPLAY_INPUT_EVDEV
        + 2 * REPLAY_INPUT_MAX_DEVICES
#endif
        ;
    if (argc < 6 || argc > maximum_argc || sizeof(size_t) < 8 ||
        !number(argv[3], &mib) ||
        mib < 32 || mib > 3072 || !number(argv[4], &budget) ||
        !budget ||
        (strcmp(argv[5], "reference") && strcmp(argv[5], "native")))
        invalid_option = 1;
    for (int i = 6; !invalid_option && i < argc; ++i) {
        uint64_t value;
        if (!strcmp(argv[i], "--extended-boot-budget")) {
            if (boot_budget) invalid_option = 1;
            boot_budget = "extended-boot-budget";
            retired_limit = SKR_LINUX_REPLAY_EXTENDED_MAX_RETIRED;
            call_limit = SKR_LINUX_REPLAY_EXTENDED_MAX_CALLS;
        } else if (!strcmp(argv[i], "--graphics-boot-budget")) {
            if (boot_budget) invalid_option = 1;
            boot_budget = "graphics-boot-budget";
            retired_limit = SKR_LINUX_REPLAY_GRAPHICS_MAX_RETIRED;
            call_limit = SKR_LINUX_REPLAY_GRAPHICS_MAX_CALLS;
        } else if (!strcmp(argv[i], "--profile16")) {
            if (profile16) invalid_option = 1;
            profile16 = 1;
#ifdef REPLAY_INSTALLED_MIB
        } else if (!strcmp(argv[i], "--" REPLAY_INSTALLED_NAME)) {
            if (installed_mode) invalid_option = 1;
            installed_mode = 1;
#endif
        } else if (!strcmp(argv[i], "--native-kernel-zstd")) {
#ifdef SKR_REPLAY_KERNEL_ZSTD
            if (native_kernel) invalid_option = 1;
            native_kernel = 1;
#else
            invalid_option = 1;
#endif
        } else if (!strncmp(argv[i], "--cmdline=", 10)) {
            if (custom || !argv[i][10]) invalid_option = 1;
            custom = argv[i] + 10;
        } else if (!strcmp(argv[i], "--serial-stdin")) {
            if (serial_input) invalid_option = 1;
            serial_input = 1;
        } else if (!strcmp(argv[i], "--rtc-host")) {
            if (rtc_host) invalid_option = 1;
            rtc_host = 1;
        } else if (!strcmp(argv[i], "--apic")) {
            if (apic) invalid_option = 1;
            apic = 1;
        } else if (!strncmp(argv[i], "--cpus=", 7)) {
#ifdef SKR_X64_VCPU_THREADS
            if (cpus != 1 || !number(argv[i] + 7, &value) || value < 2 ||
                value > SKR_X64_APIC_BUS_MAX_CPUS) invalid_option = 1;
            else cpus = (unsigned)value;
#else
            invalid_option = 1;
#endif
        } else if (!strncmp(argv[i], "--clock-slow=", 13)) {
            if (seen_clock_slow || !number(argv[i] + 13, &value) || !value || value > 1000)
                invalid_option = 1;
            else clock_slow = (unsigned)value;
            seen_clock_slow = 1;
        } else if (!strcmp(argv[i], "--clock-host-monotonic")) {
            if (clock_host) invalid_option = 1;
            clock_host = 1;
        } else if (!strcmp(argv[i], "--rng-seed-host")) {
            if (rng_seed_host) invalid_option = 1;
            rng_seed_host = 1;
        } else if (!strcmp(argv[i], "--runtime-stats")) {
            if (runtime_stats) invalid_option = 1;
            runtime_stats = 1;
        } else if (!strcmp(argv[i], "--code-fingerprint")) {
            if (code_fingerprint) invalid_option = 1;
            code_fingerprint = 1;
        } else if (!strcmp(argv[i], "--net-user")) {
#ifdef SKR_REPLAY_NET_USER
            if (net_user) invalid_option = 1;
            net_user = 1;
#else
            invalid_option = 1;
#endif
        } else if (!strncmp(argv[i], "--gpu-virgl=", 12)) {
#ifdef SKR_REPLAY_GPU_VIRGL
            if (gpu_api) invalid_option = 1;
            if (!strcmp(argv[i] + 12, "gl")) gpu_api = 1;
            else if (!strcmp(argv[i] + 12, "gles")) gpu_api = 2;
            else invalid_option = 1;
#else
            invalid_option = 1;
#endif
        } else if (!strncmp(argv[i], "--gpu-output=", 13)) {
#ifdef SKR_REPLAY_HOST_OUTPUT
            if (output_options || !argv[i][13] || strlen(argv[i] + 13) > 512)
                invalid_option = 1;
            else output_options = argv[i] + 13;
#else
            invalid_option = 1;
#endif
        } else if (!strcmp(argv[i], "--gpu-software-test")) {
#ifdef SKR_REPLAY_GPU_VIRGL
            if (gpu_software_test) invalid_option = 1;
            gpu_software_test = 1;
#else
            invalid_option = 1;
#endif
        } else if (!strncmp(argv[i], "--gpu-device=", 13)) {
#ifdef SKR_REPLAY_GPU_VIRGL
            if (seen_gpu_device || !number(argv[i] + 13, &value) || value >= 64)
                invalid_option = 1;
            else { seen_gpu_device = 1; gpu_device = (unsigned)value; }
#else
            invalid_option = 1;
#endif
        } else if (!strcmp(argv[i], "--input-evdev")) {
#ifdef SKR_REPLAY_INPUT_EVDEV
            if (input_count == REPLAY_INPUT_MAX_DEVICES || i + 1 == argc ||
                !argv[i+1][0] || argv[i+1][0] == '-') invalid_option = 1;
            else {
                const char *path = argv[++i];
                for (unsigned j = 0; j < input_count; ++j)
                    if (!strcmp(path, input_paths[j])) invalid_option = 1;
                input_paths[input_count++] = path;
            }
#else
            invalid_option = 1;
#endif
        } else if (!strncmp(argv[i], "--media-ro=", 11)) {
            if (media_path || !argv[i][11]) invalid_option = 1;
            media_path = argv[i] + 11;
        } else if (!strncmp(argv[i], "--disk-zstd=", 12)) {
#ifdef SKR_REPLAY_KERNEL_ZSTD
            if (disk_path || !argv[i][12]) invalid_option = 1;
            else { disk_path = argv[i] + 12; disk_zstd = 1; }
#else
            invalid_option = 1;
#endif
        } else if (!strncmp(argv[i], "--disk-cow=", 11)) {
#ifdef SKR_REPLAY_KERNEL_ZSTD
            if (cow_path || !argv[i][11]) invalid_option = 1;
            else cow_path = argv[i] + 11;
#else
            invalid_option = 1;
#endif
        } else if (!strncmp(argv[i], "--disk-cow-limit-mib=", 21)) {
#ifdef SKR_REPLAY_KERNEL_ZSTD
            if (cow_limit || !number(argv[i] + 21, &value) || !value ||
                value > REPLAY_COW_MAX_BYTES / MIB) invalid_option = 1;
            else cow_limit = value * MIB;
#else
            invalid_option = 1;
#endif
        } else if (!strncmp(argv[i], "--disk-ro=", 10) || !strncmp(argv[i], "--disk-rw=", 10)) {
            if (disk_path || !argv[i][10]) invalid_option = 1;
            disk_path = argv[i] + 10;
            writable = argv[i][8] == 'w';
        } else if (!strncmp(argv[i], "--tick-cycles=", 14)) {
            if (cycles_per_tick || !number(argv[i] + 14, &value) ||
                value < SKR_LD16_CYCLES_PER_TICK || value > SKR_REPLAY_MAX_CYCLES_PER_TICK)
                invalid_option = 1;
            else cycles_per_tick = (unsigned)value;
        } else if (!strncmp(argv[i], "--max-calls=", 12)) {
            if (max_calls || !number(argv[i] + 12, &value) || !value)
                invalid_option = 1;
            else max_calls = value;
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
    /* A positive --max-calls may precede the option selecting its ceiling. */
    if (!max_calls) max_calls = call_limit;
    if (!invalid_option && (budget > retired_limit || max_calls > call_limit))
        invalid_option = 1;
    if (!gpu_api && (gpu_software_test || seen_gpu_device || output_options)) invalid_option = 1;
    if (output_options && gpu_device) invalid_option = 1;
    if ((!disk_zstd && (cow_path || cow_limit)) || (!!cow_path != !!cow_limit)) invalid_option = 1;
    if (disk_zstd) writable = cow_path != NULL;
#ifndef SKR_REPLAY_GPU_VIRGL
    (void)gpu_device;
#endif
#ifdef REPLAY_INSTALLED_MIB
    if (!invalid_option && installed_mode) {
        if (profile16 || mib != REPLAY_INSTALLED_MIB || strcmp(argv[3], REPLAY_INSTALLED_ARG) ||
            !strcmp(argv[2], "-") || (writable && !disk_zstd)) invalid_option = 1;
    } else
#endif
    if (!invalid_option && (profile16 ? ((mib != 1536 && mib != 3072) || !strcmp(argv[2], "-"))
                                      : mib > 1024)) invalid_option = 1;
    /* The host monotonic clock has its own fixed ratio, and the slower ratio
     * only exists where the device clock is divided at all. */
    if (cycles_per_tick && (clock_host || !(profile16 || apic
#ifdef REPLAY_INSTALLED_MIB
                                            || installed_mode
#endif
                                            ))) invalid_option = 1;
    /* A slowed clock is for emulated runs, where real-time ticks arrive faster
     * than the guest can handle them. */
    if (seen_clock_slow && !clock_host) invalid_option = 1;
    /* Several CPU threads share one host clock and the APIC bus. */
    if (cpus > 1 && (!apic || !clock_host || profile16 || strcmp(argv[5], "native")))
        invalid_option = 1;
#ifdef SKR_LD16_HOST_MEASURE
    if (!invalid_option && (!profile16 || strcmp(argv[5], "reference") ||
        serial_input || custom || disk_path || media_path || net_user || rtc_host || gpu_api ||
        boot_budget || input_count || native_kernel || rng_seed_host || code_fingerprint || clock_host || cycles_per_tick))
        invalid_option = 1;
#endif
    if (invalid_option) {
        fprintf(stderr, "Usage: %s bzImage initrd-or-- RAM-MiB instruction-budget reference|native "
                        "[--max-calls=N] [--progress=N] [--disk-ro=RAW|--disk-rw=RAW] [--serial-stdin] "
                        "[--media-ro=IMAGE] [--profile16] [--cmdline=TEXT] [--rtc-host] [--clock-host-monotonic] [--clock-slow=N] [--apic] [--cpus=N] [--tick-cycles=N] "
#ifdef REPLAY_INSTALLED_MIB
                        "[--" REPLAY_INSTALLED_NAME "] "
#endif
                        "[--extended-boot-budget|--graphics-boot-budget] "
                        "[--rng-seed-host] [--runtime-stats] [--code-fingerprint]"
#ifdef SKR_REPLAY_NET_USER
                        " [--net-user]"
#endif
#ifdef SKR_REPLAY_GPU_VIRGL
                        " [--gpu-virgl=gl|gles] [--gpu-device=N] [--gpu-software-test]"
#endif
#ifdef SKR_REPLAY_HOST_OUTPUT
                        " [--gpu-output=HOST_OPTIONS]"
#endif
#ifdef SKR_REPLAY_INPUT_EVDEV
                        " [--input-evdev PATH] [--input-evdev PATH]"
#endif
#ifdef SKR_REPLAY_KERNEL_ZSTD
                        " [--native-kernel-zstd] [--disk-zstd=BASE]"
                        " [--disk-cow=FILE --disk-cow-limit-mib=N]"
#endif
                        "\n", argv[0]);
        return 2;
    }
    const size_t ram_size = (size_t)mib * MIB;
    /* The hosted ReplayConfig selector controls the low boot addresses,
     * canonical pair and divided device clock. It grants no installer ABI. */
#ifdef REPLAY_INSTALLED_MIB
    const int paired_boot = profile16 || installed_mode;
#else
    const int paired_boot = profile16;
#endif
    if (boot_budget)
        fprintf(stderr, "%s retired-limit=%" PRIu64
                        " call-limit=%" PRIu64 " requested=%" PRIu64 " max-calls=%" PRIu64 "\n",
                boot_budget, retired_limit, call_limit, budget, max_calls);
#ifdef SKR_LD16_HOST_MEASURE
    fprintf(stderr, "host-measurement-only budget=%" PRIu64 " max-calls=%" PRIu64 "\n",
            budget, max_calls);
#endif
    size_t kernel_size = 0, initrd_size = 0;
    uint8_t *kernel = read_input(argv[1], &kernel_size, 128u * MIB);
    uint8_t *initrd = strcmp(argv[2], "-") ?
        read_input(argv[2], &initrd_size, paired_boot ? 512u * MIB : ram_size) : NULL;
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
    uint64_t load, initrd_at = 0;
    char cmdline[PAGE];
    /* Describe independent MMIO windows before any bootloader
     * delimiter in a supplied command line. Keep the legacy default intact. */
    const char *disk_arg = disk_path ? REPLAY_DISK_CMDLINE : "";
    const char *media_arg = media_path ? REPLAY_MEDIA_CMDLINE : "";
    const char *net_arg = net_user ? REPLAY_NET_CMDLINE : "";
    const char *gpu_arg = gpu_api ? REPLAY_GPU_CMDLINE : "";
    const char *input0_arg = input_count ? REPLAY_INPUT0_CMDLINE : "";
    const char *input1_arg = input_count > 1 ? REPLAY_INPUT1_CMDLINE : "";
    char devices[sizeof REPLAY_DISK_CMDLINE + sizeof REPLAY_MEDIA_CMDLINE +
                 sizeof REPLAY_NET_CMDLINE + sizeof REPLAY_GPU_CMDLINE +
                 sizeof REPLAY_INPUT0_CMDLINE + sizeof REPLAY_INPUT1_CMDLINE];
    snprintf(devices, sizeof devices, "%s%s%s%s%s%s", disk_arg, media_arg, net_arg, gpu_arg,
             input0_arg, input1_arg);
    int length;
    if (custom && devices[0]) {
        length = snprintf(cmdline, sizeof cmdline, "%s %s", devices + 1, custom);
    } else {
        length = snprintf(cmdline, sizeof cmdline, "%s%s", custom ? custom : command, devices);
    }
    const uint32_t command_max = get32(kernel + 0x238);
    if (length < 0 || (size_t)length >= sizeof cmdline ||
        (uint32_t)length > (command_max ? command_max : 255u)) {
        fprintf(stderr, "Command line exceeds boot protocol limit\n");
        goto done;
    }
#ifdef SKR_REPLAY_KERNEL_ZSTD
    if (native_kernel &&
        ((paired_boot && info.preferred_address != SKR_LINUX_DIRECT16_KERNEL_BASE) ||
         !replay_kernel_zstd_prepare(&native_image, kernel, kernel_size, cmdline))) {
        fprintf(stderr, "Cannot prepare native decompressed original kernel\n");
        goto done;
    }
#else
    (void)native_kernel;
#endif
    if (profile16) {
        if (!replay_profile16_prepare(&profile, &machine, kernel, kernel_size,
                                      initrd, initrd_size, (unsigned)mib, cmdline)) {
            perror("Cannot prepare profile 16 guest memory");
            goto done;
        }
        load = SKR_LINUX_DIRECT16_KERNEL_BASE;
        initrd_at = profile.layout.initrd_address;
        fprintf(stderr, "profile=16 ram-mib=%" PRIu64 " kernel=%zu initrd=%zu\n",
                mib, kernel_size, initrd_size);
#ifdef REPLAY_INSTALLED_MIB
    } else if (installed_mode) {
        if (!replay_installed_prepare(&installed, &machine, (unsigned)mib,
                kernel, kernel_size, initrd, initrd_size, cmdline)) {
            fprintf(stderr, "Cannot prepare " REPLAY_INSTALLED_NAME " guest memory\n");
            goto done;
        }
        load = SKR_LINUX_DIRECT16_KERNEL_BASE;
        initrd_at = installed.initrd_at;
        fprintf(stderr, "hosted-layout=" REPLAY_INSTALLED_NAME " installer-capable=0 ram-mib=" REPLAY_INSTALLED_ARG
                        " mapped=%zu e820-ram=%" PRIu64 " kernel=%zu initrd=%zu initrd-at=%08" PRIx32 "\n",
                installed.mapped_bytes, installed.e820_ram_bytes, kernel_size, initrd_size,
                installed.initrd_at);
#endif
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
        /* Linux takes its real-mode trampoline from RAM below 1 MiB and panics
         * without it, before reaching userspace. The default map stays as it
         * was so that earlier measurements remain comparable. */
        const SkrLinuxE820Entry trampoline_map[] = {
            {0, 0x10000, SKR_LINUX_E820_RESERVED},
            {0x10000, 0x70000, SKR_LINUX_E820_RAM},
            {0x80000, MIB - 0x80000, SKR_LINUX_E820_RESERVED},
            {MIB, ram_size - MIB, SKR_LINUX_E820_RAM}
        };
        const SkrLinuxBzImageOptions opts = {
            .command_line_address = COMMAND, .initrd_address = (uint32_t)initrd_at,
            .initrd_size = (uint32_t)initrd_size
        };
        ram = calloc(1, ram_size);
        if (!ram) goto done;
        if (skr_linux_bzimage_build_zero_page_options(kernel, kernel_size, kernel_size,
                apic ? trampoline_map : map,
                apic ? 4 : 2, &opts, ram + BOOT) != SKR_LINUX_BZIMAGE_OK) {
            fprintf(stderr, "Boot parameters rejected\n");
            goto done;
        }
        /* The last KiB of base memory, where a guest without ACPI looks. */
        if (apic && !skr_x64_mptable_build(ram + 0x9fc00, 0x400, 0x9fc00, cpus,
                                           UINT32_C(0x600), UINT32_C(1) << 9)) {
            fprintf(stderr, "MP table does not fit\n");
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
#ifdef SKR_REPLAY_KERNEL_ZSTD
    if (native_kernel &&
        (load != info.preferred_address || !replay_kernel_zstd_install(&native_image, &machine))) {
        fprintf(stderr, "Cannot install fixed-address original kernel ELF\n");
        goto done;
    }
#endif
    ReplayDevices serial;
    if (!replay_devices_init(&serial, transmit, NULL)) goto done;
    if (rtc_host && !seed_host_rtc(&serial.rtc)) {
        fprintf(stderr, "Cannot seed guest CMOS from host UTC\n");
        goto done;
    }
    if (media_path) {
        if (!replay_media_attach(&media, &machine, &serial.pic, media_path)) {
            perror("Cannot attach read-only media");
            goto done;
        }
        fprintf(stderr, "virtio-media mode=ro bytes=%" PRIu64 "%s\n",
                media.block.size, REPLAY_MEDIA_CMDLINE);
    }
    if (disk_path) {
        int attached;
#ifdef SKR_REPLAY_KERNEL_ZSTD
        if (disk_zstd)
            attached = replay_disk_attach_compressed(&disk, &machine, &serial.pic,
                                                     disk_path, cow_path, cow_limit);
        else
#endif
            attached = replay_disk_attach(&disk, &machine, &serial.pic, disk_path, writable);
        if (!attached) {
            perror("Cannot attach dedicated block image");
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
#ifdef SKR_REPLAY_KERNEL_ZSTD
        if (disk_zstd) {
            ReplayCompressedDiskInfo packed;
            replay_compressed_disk_info(disk.compressed, &packed);
            fprintf(stderr, "virtio-blk backend=zstd compressed-bytes=%" PRIu64
                    " overlay-file-bytes=%" PRIu64 " overlay-cap=%" PRIu64
                    " metadata-workspace-bytes=%zu original-sha256=",
                    packed.compressed_bytes, packed.overlay_bytes, packed.overlay_limit,
                    packed.memory_bytes);
            for (unsigned i = 0; i < 32; ++i) fprintf(stderr, "%02x", packed.original_sha256[i]);
            fputc('\n', stderr);
        }
#endif
    }
#ifdef SKR_REPLAY_NET_USER
    if (net_user) {
        if (!replay_net_attach(&network, &machine, &serial.pic)) {
            perror("Cannot attach native libslirp network backend");
            goto done;
        }
        fprintf(stderr, "net-user libslirp=%s mac=02:53:4b:52:00:02 subnet=10.0.2.0/24"
                        " dhcp=10.0.2.15 dns=10.0.2.3%s\n", replay_net_version(), REPLAY_NET_CMDLINE);
    }
#endif
#ifdef SKR_REPLAY_GPU_VIRGL
#ifdef SKR_REPLAY_HOST_OUTPUT
    if (output_options && (!replay_host_output_open(&host_output, output_options, stderr) ||
            !host_output.egl_display || !host_output.presenter)) {
        fprintf(stderr, "Cannot open explicitly selected native GPU output\n");
        goto done;
    }
#endif
    if (gpu_api && !replay_gpu_attach(&graphics, &machine, &serial.pic,
            (ReplayGpuOptions){.device_index = gpu_device, .gles = gpu_api == 2,
                               .software_test = gpu_software_test, .log = stderr
#ifdef SKR_REPLAY_HOST_OUTPUT
                               , .presenter = host_output.presenter,
                               .egl_display = host_output.egl_display
#endif
                               })) {
        perror("Cannot attach native EGLDevice/VirGL GPU backend");
        goto done;
    }
#endif
#ifdef SKR_REPLAY_INPUT_EVDEV
    for (unsigned i = 0; i < input_count; ++i) {
        if (!replay_input_attach(&inputs[i], &machine, &serial.pic, i, input_paths[i], stderr)) {
            perror("Cannot attach explicitly selected native evdev input");
            goto done;
        }
    }
    if (input_count > 1) {
        struct stat a, b;
        if (fstat(inputs[0].fd, &a) || fstat(inputs[1].fd, &b) ||
            (a.st_dev == b.st_dev && a.st_ino == b.st_ino) ||
            (S_ISCHR(a.st_mode) && S_ISCHR(b.st_mode) && a.st_rdev == b.st_rdev)) {
            fprintf(stderr, "Native input devices must be distinct\n");
            goto done;
        }
    }
#endif
#if defined(SKR_REPLAY_NET_USER) || defined(SKR_REPLAY_GPU_VIRGL) || defined(SKR_REPLAY_INPUT_EVDEV)
    ReplayHostServices services = {0};
#ifdef SKR_REPLAY_NET_USER
    services.network = net_user ? &network : NULL;
#endif
#ifdef SKR_REPLAY_GPU_VIRGL
    services.gpu = gpu_api ? &graphics : NULL;
#endif
#ifdef SKR_REPLAY_INPUT_EVDEV
    services.inputs = inputs;
    services.input_count = input_count;
#endif
#endif
    ReplayHostStatistics statistics = {.mode = argv[5]};
#if defined(SKR_REPLAY_GPU_VIRGL) && (defined(SKR_DIAGNOSTIC_GPU_SUBMITS) || defined(SKR_DIAGNOSTIC_GPU_BACKING))
    if (services.gpu) statistics.gpu = &services.gpu->device;
#endif
    const SkrLinuxReplayHostTimeSource time_source = {
        .now_ns = host_monotonic_now, .wait_ns = host_monotonic_wait, .context = &clock_slow
    };
    const ReplayConfig config = {
#ifdef SKR_REPLAY_KERNEL_ZSTD
        .entry = native_kernel ? native_image.plan.entry :
                 load + (info.entry_offset - info.protected_offset),
#else
        .entry = load + (info.entry_offset - info.protected_offset),
#endif
        .budget = budget, .max_calls = max_calls, .interval = progress_interval,
        .mode = !strcmp(argv[5], "native") ? SKR_X64_RUN_NATIVE : SKR_X64_RUN_REFERENCE,
        .profile16 = paired_boot, .receive = receive_input, .context = &serial_input,
        .progress = show_progress,
        .statistics = runtime_stats ? show_statistics : NULL,
        .statistics_context = &statistics,
        .host_clock = clock_host ? &time_source : NULL,
        .cycles_per_tick = cycles_per_tick,
        .apic = apic,
        .cpus = cpus,
#if defined(SKR_REPLAY_NET_USER) || defined(SKR_REPLAY_GPU_VIRGL) || defined(SKR_REPLAY_INPUT_EVDEV)
        .service = services.network || services.gpu || services.input_count ? host_service : NULL,
        .service_context = &services
#endif
    };
    if (rng_seed_host) {
        /* Reserve an independent setup_data node after the command page.
         * This shared low-memory window is mapped by both existing layouts;
         * kernel initialization and initrd remain separate occupied ranges. */
        _Static_assert((unsigned)BOOT == SKR_LINUX_DIRECT16_BOOT_PARAMS &&
                       (unsigned)COMMAND == SKR_LINUX_DIRECT16_COMMAND_LINE &&
                       (unsigned)REPLAY_RNG_SEED_ADDRESS >= SKR_LINUX_DIRECT16_LOW_BOOT_END,
                       "host seed must not overlap the existing low boot layout");
        const ReplayRngSeedRange occupied[] = {
            {0, SKR_LINUX_DIRECT16_LOW_BOOT_END},
            {load, info.init_size}, {initrd_at, initrd_size}
        };
        const ReplayRngSeedLayout seed_layout = {
            BOOT, REPLAY_RNG_SEED_ADDRESS, occupied, initrd_size ? 3u : 2u
        };
        uint8_t seed[REPLAY_RNG_SEED_BYTES] = {0};
        if (!replay_rng_seed_install(&machine, kernel, kernel_size, &seed_layout,
                                     seed, replay_rng_seed_host, NULL)) {
            perror("Cannot supply host entropy through Linux SETUP_RNG_SEED");
            goto done;
        }
        fputs("rng-seed-host setup-type=9 bytes=32 source=getrandom "
              "guest-consumption=unverified sensitive-diagnostics=omitted\n", stderr);
    }
    /* Both layouts own copies of the input payloads in guest RAM. The entry
     * was copied into config and RNG setup was the last original-header reader.
     * Release host staging before guest execution and later GPU allocations. */
    free(kernel); kernel = NULL;
    free(initrd); initrd = NULL;
#ifdef SKR_REPLAY_KERNEL_ZSTD
    replay_kernel_zstd_close(&native_image);
#endif
    if (runtime_stats) start_statistics(&statistics);
    if (cycles_per_tick)
        fprintf(stderr, "clock-retired tick-cycles=%u tsc-hz=%u device-hz=%u\n", cycles_per_tick,
                SKR_X64_RTC_HZ * cycles_per_tick, SKR_X64_RTC_HZ);
    if (clock_slow > 1) fprintf(stderr, "clock-slow=%u\n", clock_slow);
    if (clock_host)
        fprintf(stderr, "clock-host-monotonic tsc-hz=%u device-hz=%u idle-wait-max-ns=%u\n",
                SKR_X64_RTC_HZ * (paired_boot ? SKR_LD16_CYCLES_PER_TICK : 1u),
                SKR_X64_RTC_HZ, SKR_REPLAY_HOST_IDLE_MAX_NS);
    ReplayExecution execution;
    if (!replay_execute(&machine, &serial, &config, &execution)) {
        fprintf(stderr, "Runner setup, COM1 input or host event service failed\n");
        goto done;
    }
    const SkrX64SystemState state = execution.state;
    const SkrX64RunResult result = execution.result;
    const SkrLinuxReplayIdle idle = execution.idle;
    const uint64_t total = execution.retired, calls = execution.calls;
    const int accounting_fault = execution.accounting_fault;
    const SkrX64RunStatus status = execution.status;
    if (clock_host)
        fprintf(stderr, "clock-host-monotonic error=%s waits=%" PRIu64 " requested-wait-ns=%" PRIu64 "\n",
                skr_linux_replay_clock_error_name(execution.clock_error),
                execution.host_clock_waits, execution.host_clock_wait_ns);
    fprintf(stderr, "stop=%s rip=%016" PRIx64 " retired=%" PRIu64
                    " opcode=%x memory=%016" PRIx64 " port=%04x calls=%" PRIu64,
            accounting_fault ? "runner accounting fault" :
            skr_x64_run_status_name(status), state.rip, total, result.stop_opcode,
            result.memory_address, (unsigned)result.port_io_port, calls);
    if (!rng_seed_host) fprintf(stderr, " rcx=%016" PRIx64, state.registers[1]);
    fputc('\n', stderr);
    if (!accounting_fault && code_fingerprint) {
        const SkrX64MmuConfig initial_paging = replay_paging(paired_boot);
        replay_report_code_fingerprint(stderr, status, &machine, &initial_paging, &state);
    }
    /* Explicit final-fault context remains useful with host entropy enabled.
     * It captures control/stack state only; the general register/operand dump
     * below keeps its existing entropy gate. No per-step logging is added. */
    if (!accounting_fault && (!rng_seed_host || code_fingerprint))
        replay_report_fault(stderr, status, &state, &result);
    if (!accounting_fault && !rng_seed_host) {
        /* Final architectural registers distinguish reachable libc branches
           without another physical boot solely to recover an argument. */
        static const char *const names[16] = {
            "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
            "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"
        };
        _Static_assert(sizeof names / sizeof names[0] ==
                       sizeof state.registers / sizeof state.registers[0],
                       "GPR diagnostic names must match architectural state");
        for (unsigned i = 0; i < 16; ++i) {
            if (i % 4 == 0) fputs("guest-gpr", stderr);
            fprintf(stderr, " %s=%016" PRIx64, names[i], state.registers[i]);
            if (i % 4 == 3) fputc('\n', stderr);
        }
    }
    if (idle.uart_wakes)
        fprintf(stderr, "hlt uart-wakes=%" PRIu64 "\n", idle.uart_wakes);
    if (idle.pending_wakes || idle.pit_wakes || idle.rtc_wakes || idle.uart_wakes)
        fprintf(stderr, "hlt pending-wakes=%" PRIu64 " pit-wakes=%" PRIu64
                        " rtc-wakes=%" PRIu64 " idle-ticks=%" PRIu64 "\n",
                idle.pending_wakes, idle.pit_wakes, idle.rtc_wakes, idle.ticks);
    if (!accounting_fault && calls == max_calls && total < budget &&
        status == SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "runner-call limit reached\n");
    /* Read diagnostic bytes through the final guest page tables, without
       setting A/D bits or invoking MMIO. Never guess bytes from the file. */
    if (!accounting_fault && !rng_seed_host && status == SKR_X64_RUN_UNSUPPORTED_GUEST) {
        fprintf(stderr, "guest-flags rflags=%016" PRIx64
                        " defined=%016" PRIx64 "\n",
                state.rflags, state.defined_flags);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
        fprintf(stderr, "guest-fx initialized=%u mxcsr=%08" PRIx32 "\n",
                state.fx.initialized, state.fx.mxcsr);
        if (state.fx.initialized) {
            for (unsigned reg = 0; reg < 16; ++reg) {
                fprintf(stderr, "guest-xmm%u bytes=", reg);
                for (unsigned byte = 0; byte < sizeof state.fx.xmm[reg]; ++byte)
                    fprintf(stderr, "%02x", (unsigned)state.fx.xmm[reg][byte]);
                fputc('\n', stderr);
            }
        }
#endif
        SkrX64MmuConfig active = replay_paging(paired_boot);
        if (state.cr3_loaded) active.cr3 = state.cr3;
        if (state.cr4_loaded) active.cr4 = state.cr4;
        if (state.mmu_controls_loaded) {
            active.nx_enabled = state.nx_enabled;
            active.write_protect = state.write_protect;
            active.cr0_extra_flags = state.cr0_extra_flags;
        }
        unsigned cpl = (state.segments_loaded ? state.cs : 16u) & 3u;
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
        /* Bounded operand evidence for libc's string routines. Probe only
           readable guest RAM: never touch A/D bits or invoke MMIO. These
           bytes are observations after the stop, not guessed ELF contents. */
        static const unsigned operand_registers[] = {6, 7};
        static const char *const operand_names[] = {"rsi", "rdi"};
        for (unsigned operand = 0; operand < 2; ++operand) {
            uint64_t address = state.registers[operand_registers[operand]];
            unsigned length = 0;
            fprintf(stderr, "guest-read %s=%016" PRIx64 " bytes=",
                    operand_names[operand], address);
            for (; length < 64 && address <= UINT64_MAX - length; ++length) {
                SkrX64MmuResult probe;
                const uint8_t *byte;
                if (skr_x64_mmu_probe(&machine, &active, address + length,
                        SKR_X64_MMU_READ, cpl, &probe) != SKR_X64_MMU_OK ||
                    skr_machine_ram_span(&machine, probe.physical_address, 1,
                        SKR_MACHINE_READ, &byte) != SKR_MACHINE_OK)
                    break;
                fprintf(stderr, "%02x", (unsigned)*byte);
            }
            fprintf(stderr, " length=%u\n", length);
        }
    }
    /* No stop status, including HLT, is a claim that Linux booted. */
    rc = 3;
done:
#ifdef SKR_REPLAY_INPUT_EVDEV
    for (unsigned i = 0; i < REPLAY_INPUT_MAX_DEVICES; ++i) {
        if (!replay_input_close(&inputs[i])) {
            fprintf(stderr, "Native input cleanup failed\n");
            rc = 2;
        }
    }
#endif
#ifdef SKR_REPLAY_GPU_VIRGL
    if (!replay_gpu_close(&graphics)) {
        fprintf(stderr, "Native GPU cleanup failed\n");
        rc = 2;
    }
#endif
#ifdef SKR_REPLAY_HOST_OUTPUT
    if (!replay_host_output_close(&host_output)) {
        fprintf(stderr, "Native GPU output cleanup failed\n");
        rc = 2;
    }
#endif
#ifdef SKR_REPLAY_NET_USER
    if (network.backend)
        fprintf(stderr, "net-user tx-packets=%" PRIu64 " tx-bytes=%" PRIu64
                        " rx-packets=%" PRIu64 " rx-bytes=%" PRIu64
                        " rx-dropped=%" PRIu64 " host-dropped=%" PRIu64
                        " polls=%" PRIu64 " guest-errors=%" PRIu64 "\n",
                network.device.tx_packets, network.device.tx_bytes,
                network.device.rx_packets, network.device.rx_bytes,
                network.device.rx_dropped, network.host_rx_dropped,
                network.polls, network.guest_errors);
    replay_net_close(&network);
#endif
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
#ifdef REPLAY_INSTALLED_MIB
    if (installed.allocation && !replay_installed_close(&installed)) {
        fprintf(stderr, REPLAY_INSTALLED_NAME " memory release failed\n");
        rc = 2;
    }
#endif
#ifdef SKR_REPLAY_KERNEL_ZSTD
    replay_kernel_zstd_close(&native_image);
#endif
    free(ram); free(initrd); free(kernel);
    return rc;
}
