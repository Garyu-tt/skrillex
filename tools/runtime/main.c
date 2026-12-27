/* SPDX-License-Identifier: GPL-3.0-or-later */
/* skrillex-run: execute an x86-64 Linux program on an ARM64 Linux system. */
#include "guest.h"
#include "core.h"
#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <sys/time.h>
#include <ucontext.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef SKR_RUNTIME_DYNAMIC
#include <dlfcn.h>
#endif

extern char **environ;

/* --sample=FILE: where the host CPU is, a thousand times per CPU second, as raw
 * 64-bit program counters. Symbolize with addr2line against this binary;
 * addresses outside its text are translated guest code. */
#define SAMPLE_LIMIT (1u << 20)
static uint64_t *samples;
static volatile sig_atomic_t sample_count;
static void sample(int signal, siginfo_t *info, void *context) {
    (void)signal; (void)info;
#ifdef __aarch64__
    if ((unsigned)sample_count < SAMPLE_LIMIT)
        samples[sample_count++] = ((ucontext_t *)context)->uc_mcontext.pc;
#else
    (void)context;
#endif
}
static int sample_start(void) {
    samples = malloc(SAMPLE_LIMIT * sizeof *samples);
    struct sigaction action = {.sa_sigaction = sample, .sa_flags = SA_SIGINFO | SA_RESTART};
    const struct itimerval every = {{0, 1000}, {0, 1000}};
    return samples && !sigaction(SIGPROF, &action, NULL) &&
           !setitimer(ITIMER_PROF, &every, NULL);
}

/* FILE.code: each sampled 4 KiB page of translated code, as its 64-bit address
 * followed by its bytes, so that the samples can be read as instructions. */
static void sample_code_write(const char *path) {
    char name[4096], line[512];
    if (snprintf(name, sizeof name, "%s.code", path) >= (int)sizeof name) return;
    FILE *f = fopen(name, "wb"), *maps = fopen("/proc/self/maps", "r");
    while (f && maps && fgets(line, sizeof line, maps)) {
        unsigned long long start, end;
        char access[5];
        if (sscanf(line, "%llx-%llx %4s", &start, &end, access) != 3 || access[2] != 'x' ||
            strchr(line, '[') || (strchr(line, '/') && !strstr(line, "/memfd:")))
            continue; /* the programme's own text, libraries and the vdso */
        static uint8_t seen[1 << 16];
        const unsigned long long pages = (end - start) >> 12;
        if (pages > sizeof seen) continue;
        memset(seen, 0, (size_t)pages);
        for (long i = 0; i < sample_count; ++i)
            if (samples[i] >= start && samples[i] < end) seen[(samples[i] - start) >> 12] = 1;
        for (uint64_t page = 0; page < pages; ++page) {
            if (!seen[page]) continue;
            const uint64_t address = start + (page << 12);
            fwrite(&address, sizeof address, 1, f);
            fwrite((const void *)(uintptr_t)address, 1, 4096, f);
        }
    }
    if (maps) fclose(maps);
    if (f) fclose(f);
}
static void sample_write(const char *path) {
    const struct itimerval off = {{0, 0}, {0, 0}};
    setitimer(ITIMER_PROF, &off, NULL);
    sample_code_write(path);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(samples, sizeof *samples, (size_t)sample_count, f);
    fclose(f);
}

static uint64_t now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
}

/* The guest TSC is a 1 GHz monotonic counter. */
static uint64_t tsc_offset;
static int tsc_read(void *context, uint64_t *value) {
    (void)context;
    *value = now_ns() + tsc_offset;
    return 1;
}
static int tsc_write(void *context, uint64_t value) {
    (void)context;
    tsc_offset = value - now_ns();
    return 1;
}
static int no_interrupt_peek(void *context, uint8_t *vector) {
    (void)context; (void)vector;
    return 0;
}
static int no_interrupt_accept(void *context, unsigned vector) {
    (void)context; (void)vector;
    return 0;
}

typedef struct Engine {
    const SkrEngine *api;
    void *session;
    const char *path; /* shared object, or NULL for the built-in engine */
    void *library;
    struct timespec stamp;
} Engine;

static int engine_open(Engine *e) {
#ifdef SKR_RUNTIME_DYNAMIC
    struct stat st;
    if (stat(e->path, &st)) return 0;
    e->library = dlopen(e->path, RTLD_NOW | RTLD_LOCAL);
    if (!e->library) { fprintf(stderr, "skrillex-run: %s\n", dlerror()); return 0; }
    const SkrEngineEntry entry = (SkrEngineEntry)dlsym(e->library, "skr_engine_entry");
    e->api = entry ? entry() : NULL;
    e->stamp = st.st_mtim;
#else
    if (e->path) {
        char error[128];
        e->api = skr_core_load(e->path, error, sizeof error);
        if (!e->api) {
            fprintf(stderr, "skrillex-run: %s: %s\n", e->path, error);
            return 0;
        }
    } else {
        e->api = skr_engine_entry();
    }
#endif
    if (!e->api || e->api->abi != SKR_ENGINE_ABI ||
        e->api->state_size != sizeof(SkrX64SystemState) ||
        e->api->result_size != sizeof(SkrX64RunResult) ||
        e->api->machine_size != sizeof(SkrMachine) ||
        e->api->config_size != sizeof(SkrX64SystemConfig)) {
        fprintf(stderr, "skrillex-run: engine does not match this runtime\n");
        return 0;
    }
    e->session = e->api->begin();
    return e->session != NULL;
}

static void engine_close(Engine *e) {
    if (e->session) e->api->end(e->session);
    e->session = NULL;
#ifdef SKR_RUNTIME_DYNAMIC
    if (e->library) dlclose(e->library);
    e->library = NULL;
#endif
}

/* Swap in a rebuilt engine while the guest keeps its registers and memory.
 * Replace the file with rename(), so a half-written one is never opened. */
static int engine_reload_if_changed(Engine *e, int verbose) {
#ifdef SKR_RUNTIME_DYNAMIC
    struct stat st;
    if (stat(e->path, &st) || (st.st_mtim.tv_sec == e->stamp.tv_sec &&
                               st.st_mtim.tv_nsec == e->stamp.tv_nsec)) return 1;
    engine_close(e);
    if (!engine_open(e)) return 0;
    if (verbose) fprintf(stderr, "skrillex-run: engine reloaded\n");
#else
    (void)e; (void)verbose;
#endif
    return 1;
}

static void report_fault(const Guest *g, const Engine *e, SkrX64RunStatus status,
                         const SkrX64RunResult *r) {
    fprintf(stderr, "skrillex-run: %s at guest rip=%#" PRIx64,
            e->api->status_name(status), g->state->rip);
    if (status == SKR_X64_RUN_PAGE_FAULT || status == SKR_X64_RUN_INTERRUPT_FAULT ||
        status == SKR_X64_RUN_MEMORY_FAULT)
        fprintf(stderr, " address=%#" PRIx64 " error=%#x", r->mmu.linear_address,
                r->mmu.page_fault_error);
    const uint8_t *code = guest_ptr(g, g->state->rip, 8, GUEST_X);
    if (code) {
        fprintf(stderr, " bytes=");
        for (int i = 0; i < 8; ++i) fprintf(stderr, "%02x", code[i]);
    }
    fputc('\n', stderr);
}

static int usage(void) {
    fprintf(stderr, "usage: skrillex-run [--root=DIR] [--mem=MiB] [--stats] [--trace] [--sample=FILE]"
#ifdef SKR_RUNTIME_DYNAMIC
            " [--engine=FILE] [--watch]"
#else
            " [--core=FILE]"
#endif
            " program [arguments]\n");
    return 2;
}

static Engine engine;
static int stats, watch;
static const char *sample_path;
static uint64_t started;

static void write_reports(const Guest *g) {
    if (sample_path) sample_write(sample_path);
    if (stats) {
        const double seconds = (double)(now_ns() - started) * 1e-9;
        fprintf(stderr, "skrillex-run: %.3f s, %" PRIu64 " guest instructions, "
                "%.1f million/s, %" PRIu64 " system calls\n", seconds, g->instructions,
                seconds > 0 ? (double)g->instructions / seconds * 1e-6 : 0.0, g->syscalls);
    }
    fflush(NULL);
}

/* One thread ending the program ends the process, whatever the others do. */
static _Noreturn void finish(Guest *g) {
    write_reports(g);
    if (!g->multi) engine_close(&engine);
    _exit(g->status);
}

/* Instructions a thread may run before it looks whether another is waiting.
 * Each handover wakes a thread on a sleeping core: on a Switch Lite 200k made
 * four threads take 5.0 s for what one does in 3.2; 1M takes 3.7. */
#define TURN 1000000u

_Noreturn void guest_run(Guest *g) {
    static _Thread_local SkrX64RunResult result;
    uint64_t next_watch = 0;
    while (!g->exited) {
        if (watch && !g->multi && now_ns() >= next_watch) {
            if (!engine_reload_if_changed(&engine, 1)) _exit(126);
            next_watch = now_ns() + 200000000;
        }
        if (guest_self->queued) signals_deliver(g);
        /* A caught signal waits for the run to end: keep runs short then. */
        const uint64_t rip = g->state->rip, rcx = g->state->registers[1];
        const SkrX64RunStatus status = engine.api->run(engine.session, &g->machine,
            &g->paging, &g->config, g->state,
            g->multi || g->caught ? TURN : watch ? 4000000 : (size_t)1 << 30, &result);
        ++g->runs;
        g->instructions += result.instructions;
        if (status == SKR_X64_RUN_SYSTEM_CALL) {
            guest_syscall(g);
        } else if (!(status == SKR_X64_RUN_BUDGET_EXHAUSTED &&
                     (result.instructions ||
                      (g->state->rip == rip && g->state->registers[1] < rcx)))) {
            const int fatal = signals_fault(g, status, &result);
            if (fatal) { /* no handler: die of it, as the parent expects */
                report_fault(g, &engine, status, &result);
                write_reports(g);
                signals_die(fatal);
            }
        }
        if (g->multi && guest_contended()) {
            guest_unlock(g);
            guest_lock(g);
        }
    }
    finish(g);
}

int main(int argc, char **argv) {
    static Guest guest;
    static GuestThread first;
    Guest *g = &guest;
    guest_self = &first;
    g->state = &first.state;
    g->live_threads = 1;
    uint64_t memory = UINT64_C(2048) << 20;
    int i = 1;
#ifdef SKR_RUNTIME_DYNAMIC
    static char default_engine[4096];
    const ssize_t self = readlink("/proc/self/exe", default_engine, sizeof default_engine - 32);
    char *slash = self > 0 ? (default_engine[self] = 0, strrchr(default_engine, '/')) : NULL;
    if (slash) strcpy(slash + 1, "skrillex-engine.so");
    engine.path = default_engine;
#endif
    g->root = getenv("SKRILLEX_ROOT");
    for (; i < argc && !strncmp(argv[i], "--", 2); ++i) {
        const char *a = argv[i];
        if (!strcmp(a, "--")) { ++i; break; }
        if (!strncmp(a, "--root=", 7)) g->root = a + 7;
        else if (!strncmp(a, "--mem=", 6)) memory = strtoull(a + 6, NULL, 10) << 20;
        else if (!strcmp(a, "--stats")) stats = 1;
        else if (!strcmp(a, "--trace")) g->trace = 2;
        else if (!strncmp(a, "--sample=", 9)) sample_path = a + 9;
#ifdef SKR_RUNTIME_DYNAMIC
        else if (!strncmp(a, "--engine=", 9)) engine.path = a + 9;
        else if (!strcmp(a, "--watch")) watch = 1;
#else
        else if (!strncmp(a, "--core=", 7)) engine.path = a + 7;
#endif
        else return usage();
    }
    if (i >= argc) return usage();
    if (g->root && !*g->root) g->root = NULL;
    if (!guest_init(g, memory)) {
        fprintf(stderr, "skrillex-run: cannot reserve guest memory\n");
        return 126;
    }
    if (!engine_open(&engine)) return 126;
    signals_init(g);
    const int rc = guest_load(g, argv[i], argv + i, environ);
    if (rc) {
        fprintf(stderr, "skrillex-run: %s: %s\n", argv[i], strerror(-rc));
        return rc == -ENOENT ? 127 : 126;
    }
    if (engine.api->map_ram(&g->machine, 0, g->ram, g->size,
            SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) != SKR_MACHINE_OK ||
        engine.api->map_ram(&g->machine, g->size, g->system, g->system_size,
            SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) != SKR_MACHINE_OK)
        return 126;

    static SkrX64InterruptSource source = {.peek = no_interrupt_peek,
                                           .accept = no_interrupt_accept};
    static const SkrX64TscClock clock = {.read = tsc_read, .write = tsc_write};
    g->config = (SkrX64SystemConfig){
        .idt = {.cs = 16, .ss = 24}, .interrupt_source = &source, .tsc_clock = &clock,
        .host_syscalls = 1, .mapping_generation = &g->mapping_generation,
        .host_system_call = guest_syscall_in_run, .host_context = g};

    if (sample_path && !sample_start()) return 126;
    started = now_ns();
    guest_run(g);
}
