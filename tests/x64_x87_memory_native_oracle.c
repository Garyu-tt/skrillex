/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#if defined(__x86_64__) && defined(__linux__)
#include <cpuid.h>
#include <setjmp.h>
#include <signal.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

typedef struct { uint8_t bytes[10]; } Memory80;
typedef struct { _Alignas(16) uint8_t bytes[512]; } FxImage;
static sigjmp_buf recovery;
static volatile sig_atomic_t caught, trap;
static unsigned long fault_error;
static FxImage interrupted;
static unsigned cases, suppressed, partial_stores;
static unsigned intel_memory_profile;

/* These are two measured implementation profiles, not vendor-wide promises.
 * The recorded AMD 00a10f11 CPU checks the full destination before a new stack
 * exception and performs no partial FSTP store. Intel 000806c1 suppresses the
 * access for an unmasked empty source and may write the first eight bytes before
 * faulting on the last two. The guest deliberately uses the first contract.
 * SDM Vol. 3A permits multiple accesses for x87 operands larger than a quadword;
 * it does not require the partial write. Keep exact expectations for each native
 * profile instead of accepting arbitrary outcomes. */

static void fault_handler(int signal, siginfo_t *information, void *context) {
    (void)information;
    const ucontext_t *u = context;
    caught = signal;
    trap = (sig_atomic_t)u->uc_mcontext.gregs[REG_TRAPNO];
    fault_error = (unsigned long)u->uc_mcontext.gregs[REG_ERR];
    const uint8_t *fp = (const uint8_t *)u->uc_mcontext.fpregs;
    for (unsigned i = 0; i < sizeof interrupted.bytes; ++i) interrupted.bytes[i] = fp[i];
    siglongjmp(recovery, 1);
}
static void put(uint8_t *p, uint64_t value, unsigned size) {
    for (unsigned i = 0; i < size; ++i) p[i] = (uint8_t)(value >> (8u * i));
}
static FxImage state(unsigned full, unsigned unmasked, unsigned pending) {
    FxImage f = {{0}};
    put(f.bytes, 0x37fu ^ unmasked, 2);
    put(f.bytes + 2, 0x4700u | (pending ? 0x8081u : 0), 2);
    f.bytes[4] = full ? 255 : 0;
    put(f.bytes + 24, 0x1f80, 4);
    for (unsigned i = 0; i < 8; ++i) {
        put(f.bytes + 32 + 16 * i, UINT64_C(0x8000000000000000) + i, 8);
        put(f.bytes + 40 + 16 * i, 0x3fff, 2);
    }
    return f;
}
static void unchanged(const FxImage *before) {
    assert(!memcmp(interrupted.bytes, before->bytes, 5));
    for (unsigned i = 0; i < 8; ++i)
        assert(!memcmp(interrupted.bytes + 32 + 16 * i, before->bytes + 32 + 16 * i, 10));
}
static void empty_store(const FxImage *before, const FxImage *after) {
    assert(!memcmp(after->bytes, before->bytes, 2));
    const unsigned before_sw = before->bytes[2] | ((unsigned)before->bytes[3] << 8);
    const unsigned after_sw = after->bytes[2] | ((unsigned)after->bytes[3] << 8);
    /* C0/C2/C3 are undefined for FSTP. C1 is cleared; TOP/payloads do not move. */
    assert((after_sw & 0xbaffu) == (((before_sw & ~0x200u) | 0x80c1u) & 0xbaffu));
    assert(after->bytes[4] == before->bytes[4]);
    for (unsigned i = 0; i < 8; ++i)
        assert(!memcmp(after->bytes + 32 + 16 * i, before->bytes + 32 + 16 * i, 10));
    ++suppressed;
}
static void memory_bytes(const uint8_t *base, size_t length, const uint8_t *destination,
                         unsigned split, unsigned store, unsigned full,
                         unsigned unmasked, unsigned pending) {
    const unsigned prefix = intel_memory_profile && store && split >= 8 &&
                            !pending && (full || !unmasked) ? 8u : 0u;
    const FxImage input = state(full, unmasked, pending);
    for (size_t i = 0; i < length; ++i) {
        uint8_t expected = 0xa5;
        if (prefix && base + i >= destination && base + i < destination + prefix) {
            const size_t offset = (size_t)(base + i - destination);
            expected = full ? input.bytes[32 + offset] : (offset == 7 ? 0xc0 : 0);
        }
        assert(base[i] == expected);
    }
    partial_stores += prefix != 0;
}
static void memory_fault(uint8_t *memory, unsigned width, unsigned store,
                         unsigned full, unsigned unmasked, unsigned pending) {
    FxImage saved, output;
    const FxImage input = state(full, unmasked, pending);
    __asm__ volatile("fxsave64 %0" : "=m"(saved) : : "memory");
    caught = trap = 0; fault_error = 0;
    if (!sigsetjmp(recovery, 1)) {
#define EXECUTE(instruction) __asm__ volatile( \
        "fxrstor64 %[input]; " instruction " %[memory]; fxsave64 %[output]; fxrstor64 %[saved]" \
        : [memory]"+m"(*(Memory80 *)memory), [output]"=m"(output) \
        : [input]"m"(input), [saved]"m"(saved) : "memory")
        if (store) { EXECUTE("fstpt"); }
        else if (width == 10) { EXECUTE("fldt"); }
        else if (width == 8) { EXECUTE("fldl"); }
        else { EXECUTE("flds"); }
#undef EXECUTE
    } else {
        __asm__ volatile("fxrstor64 %0" : : "m"(saved) : "memory");
    }
    if (intel_memory_profile && store && !full && unmasked && !pending) {
        assert(!caught && !trap && !fault_error);
        empty_store(&input, &output);
    } else {
        if (!caught || trap != (pending ? 16 : 14))
            fprintf(stderr, "memory width=%u store=%u full=%u unmasked=%u pending=%u signal=%d trap=%d error=%lu\n",
                    width, store, full, unmasked, pending, caught, trap, fault_error);
        assert(caught && trap == (pending ? 16 : 14));
        if (!pending) assert((fault_error & 6u) == (store ? 6u : 4u));
        unchanged(&input);
    }
    ++cases;
}

/* A fault is mandatory. The signal trampoline runs on an alternate stack,
 * and siglongjmp restores all host callee-saved registers and RSP. */
#define BASE_FUNCTION(name, reg, prefix) \
    extern void name(uint64_t); \
    __asm__(".text\n.global " #name "\n" #name ":\nmov %rdi,%" reg "\n" \
            "fldt " prefix "(%" reg ")\nret\n")
BASE_FUNCTION(x87_fault_rdx, "rdx", "");
BASE_FUNCTION(x87_fault_rbp, "rbp", "");
BASE_FUNCTION(x87_fault_rsp, "rsp", "");
BASE_FUNCTION(x87_fault_r12, "r12", "");
BASE_FUNCTION(x87_fault_r13, "r13", "");
BASE_FUNCTION(x87_fault_fs_rbp, "rbp", "%fs:");
#undef BASE_FUNCTION

/* Unlike the load probes, an Intel empty-store probe may return. Preserve the
 * original base register, including RSP, before returning to the C caller. */
#define STORE_BASE(name, reg, prefix) \
    extern void name(uint64_t); \
    __asm__(".text\n.global " #name "\n" #name ":\nmov %" reg ",%r11\nmov %rdi,%" reg "\n" \
            "fstpt " prefix "(%" reg ")\nmov %r11,%" reg "\nret\n")
STORE_BASE(x87_store_rdx, "rdx", "");
STORE_BASE(x87_store_rbp, "rbp", "");
STORE_BASE(x87_store_rsp, "rsp", "");
STORE_BASE(x87_store_r12, "r12", "");
STORE_BASE(x87_store_r13, "r13", "");
STORE_BASE(x87_store_fs_rbp, "rbp", "%fs:");
#undef STORE_BASE

static void store_noncanonical(void (*operation)(uint64_t), volatile unsigned expected,
                               unsigned full, unsigned unmasked, unsigned pending) {
    FxImage saved, output;
    const FxImage input = state(full, unmasked, pending);
    __asm__ volatile("fxsave64 %0" : "=m"(saved) : : "memory");
    caught = trap = 0; fault_error = 0;
    if (!sigsetjmp(recovery, 1)) {
        __asm__ volatile("fxrstor64 %0" : : "m"(input) : "memory");
        operation(UINT64_C(0x0100000000000000));
        __asm__ volatile("fxsave64 %0; fxrstor64 %1" : "=m"(output) : "m"(saved) : "memory");
    } else {
        __asm__ volatile("fxrstor64 %0" : : "m"(saved) : "memory");
    }
    if (intel_memory_profile && !full && unmasked && !pending) {
        assert(!caught && !trap && !fault_error);
        empty_store(&input, &output);
    } else {
        assert(caught && (unsigned)trap == (pending ? 16u : expected) && !fault_error);
        unchanged(&input);
    }
    ++cases;
}

static void noncanonical(void (*operation)(uint64_t), volatile unsigned expected, unsigned pending) {
    FxImage saved;
    const FxImage input = state(0, pending, pending);
    __asm__ volatile("fxsave64 %0" : "=m"(saved) : : "memory");
    caught = trap = 0; fault_error = 0;
    if (!sigsetjmp(recovery, 1)) {
        __asm__ volatile("fxrstor64 %0" : : "m"(input) : "memory");
        operation(UINT64_C(0x0100000000000000)); /* Noncanonical with 48 or 57 VA bits. */
        __asm__ volatile("fxrstor64 %0" : : "m"(saved) : "memory");
    } else {
        __asm__ volatile("fxrstor64 %0" : : "m"(saved) : "memory");
    }
    if (!caught || (unsigned)trap != (pending ? 16u : expected))
        fprintf(stderr, "noncanonical expected=%u pending=%u signal=%d trap=%d error=%lu\n",
                expected, pending, caught, trap, fault_error);
    assert(caught && (unsigned)trap == (pending ? 16u : expected) && !fault_error);
    unchanged(&input);
    ++cases;
}
int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    unsigned eax = 0, ebx = 0, ecx = 0, edx = 0;
    assert(__get_cpuid(0, &eax, &ebx, &ecx, &edx));
    char vendor[13];
    memcpy(vendor, &ebx, 4); memcpy(vendor + 4, &edx, 4); memcpy(vendor + 8, &ecx, 4); vendor[12] = 0;
    assert(__get_cpuid(1, &eax, &ebx, &ecx, &edx));
    const unsigned signature = eax;
    assert(__get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx));
    printf("native x87 oracle vendor=%s signature=%08x cpuid7_ebx=%08x FDP_EXCPTN_ONLY=%u ZERO_FCS_FDS=%u\n",
           vendor, signature, ebx, (ebx >> 6) & 1u, (ebx >> 13) & 1u);
    if (argc == 2 && !strcmp(argv[1], "--guest-contract")) {
        intel_memory_profile = 0;
    } else if (argc == 1 && !strcmp(vendor, "GenuineIntel")) {
        intel_memory_profile = 1;
    } else if (argc != 1 || strcmp(vendor, "AuthenticAMD")) {
        fputs("unsupported native fault profile; use --guest-contract to check the exact guest model\n", stderr);
        return 2;
    }
    printf("native fault profile=%s; a profile result describes this CPU only\n",
           intel_memory_profile ? "intel-empty-first-split-store" : "guest-memory-first-transactional");
    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    assert(page >= 4096);
    uint8_t *memory = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(memory != MAP_FAILED);
    void *signal_memory = mmap(NULL, 4 * (size_t)SIGSTKSZ, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(signal_memory != MAP_FAILED);
    const stack_t alternate = {.ss_sp = signal_memory, .ss_size = 4 * (size_t)SIGSTKSZ};
    assert(!sigaltstack(&alternate, NULL));
    struct sigaction action = {0};
    action.sa_sigaction = fault_handler; action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    assert(!sigaction(SIGSEGV, &action, NULL) && !sigaction(SIGBUS, &action, NULL) &&
           !sigaction(SIGFPE, &action, NULL));
    const unsigned widths[] = {4, 8, 10, 10};
    for (unsigned family = 0; family < 4; ++family)
        for (unsigned split = 1; split < widths[family]; ++split)
            for (unsigned full = 0; full < 2; ++full)
                for (unsigned unmasked = 0; unmasked < 2; ++unmasked) {
                    memset(memory, 0xa5, page);
                    assert(!mprotect(memory + page, page, PROT_NONE));
                    memory_fault(memory + page - split, widths[family], family == 3, full, unmasked, 0);
                    memory_bytes(memory, page, memory + page - split, split,
                                 family == 3, full, unmasked, 0);
                }
    /* A read-only second page is a distinct present write-protection fault. */
    assert(!mprotect(memory + page, page, PROT_READ | PROT_WRITE));
    memset(memory, 0xa5, 2 * page);
    assert(!mprotect(memory + page, page, PROT_READ));
    for (unsigned split = 1; split < 10; ++split)
        for (unsigned full = 0; full < 2; ++full)
            for (unsigned unmasked = 0; unmasked < 2; ++unmasked) {
                memset(memory, 0xa5, page);
                memory_fault(memory + page - split, 10, 1, full, unmasked, 0);
                memory_bytes(memory, 2 * page, memory + page - split, split, 1, full, unmasked, 0);
            }
    assert(!mprotect(memory + page, page, PROT_NONE));
    for (unsigned family = 0; family < 4; ++family) {
        memset(memory, 0xa5, page);
        memory_fault(memory + page - 1, widths[family], family == 3, 0, 1, 1);
        memory_bytes(memory, page, memory + page - 1, 1, family == 3, 0, 1, 1);
    }
    void (*const operations[])(uint64_t) = {x87_fault_rdx, x87_fault_rbp, x87_fault_rsp,
        x87_fault_r12, x87_fault_r13, x87_fault_fs_rbp};
    const unsigned vectors[] = {13, 12, 12, 13, 13, 13};
    for (unsigned i = 0; i < 6; ++i)
        for (unsigned pending = 0; pending < 2; ++pending)
            noncanonical(operations[i], vectors[i], pending);
    void (*const stores[])(uint64_t) = {x87_store_rdx, x87_store_rbp, x87_store_rsp,
        x87_store_r12, x87_store_r13, x87_store_fs_rbp};
    for (unsigned i = 0; i < 6; ++i) {
        store_noncanonical(stores[i], vectors[i], 0, 0, 0);
        store_noncanonical(stores[i], vectors[i], 0, 1, 0);
        store_noncanonical(stores[i], vectors[i], 1, 1, 0);
        store_noncanonical(stores[i], vectors[i], 0, 1, 1);
    }
    assert(cases == 188 && suppressed == (intel_memory_profile ? 24u : 0u) &&
           partial_stores == (intel_memory_profile ? 12u : 0u));
    printf("native x87 fault profile PASS cases=%u suppressed=%u partial_stores=%u guest_contract=%s; pending #MF precedes operands; RSP/RBP=#SS, R12/R13=#GP\n",
           cases, suppressed, partial_stores, intel_memory_profile ? "separate" : "matched");
    assert(!munmap(memory, 2 * page));
    const stack_t disabled = {.ss_flags = SS_DISABLE};
    assert(!sigaltstack(&disabled, NULL));
    assert(!munmap(signal_memory, 4 * (size_t)SIGSTKSZ));
    return 0;
}
#else
int main(void) { puts("native x87 fault oracle requires Linux AMD64"); return 0; }
#endif
