/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Independent native AMD64 oracle. It does not link Skrillex. */
#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

#if !defined(__x86_64__) || !(defined(__GNUC__) || defined(__clang__))
#error This oracle requires a native AMD64 host
#endif
#ifdef NDEBUG
#error This oracle requires assertions
#endif

typedef struct Observed {
    uint64_t a, b, c, d, flags;
} Observed;

/* Restore host flags before entering C again, including DF. RDI fixes the
 * operand encoding; this also makes ignored REX.R and 67 testable exactly. */
#define OBSERVE(bytes) \
    __asm__ volatile("pushfq\n\tpopq %%r11\n\tpushq %4\n\tpopfq\n\t" \
                     bytes "\n\tpushfq\n\tpopq %4\n\tpushq %%r11\n\tpopfq" \
                     : "+a"(s.a), "+b"(s.b), "+c"(s.c), "+d"(s.d), "+r"(s.flags), \
                       "+m"(*(uint8_t (*)[8])p) \
                     : "D"(p) : "r11", "cc", "memory")

static Observed observe(unsigned form, uint8_t *p, Observed s) {
    switch (form) {
    case 0: OBSERVE(".byte 0x0f,0xc7,0x0f"); break;
    case 1: OBSERVE(".byte 0xf0,0x0f,0xc7,0x0f"); break;
    case 2: OBSERVE(".byte 0x66,0x0f,0xc7,0x0f"); break;
    case 3: OBSERVE(".byte 0xf0,0x66,0x0f,0xc7,0x0f"); break;
    case 4: OBSERVE(".byte 0x44,0x0f,0xc7,0x0f"); break;
    case 5: OBSERVE(".byte 0xf2,0x0f,0xc7,0x0f"); break;
    case 6: OBSERVE(".byte 0xf3,0x0f,0xc7,0x0f"); break;
    case 7: OBSERVE(".byte 0x67,0x0f,0xc7,0x0f"); break;
    case 8: OBSERVE(".byte 0x2e,0x0f,0xc7,0x0f"); break;
    case 9: OBSERVE(".byte 0x36,0x0f,0xc7,0x0f"); break;
    case 10: OBSERVE(".byte 0x26,0x0f,0xc7,0x0f"); break;
    case 11: OBSERVE(".byte 0x3e,0x0f,0xc7,0x0f"); break;
    case 12: OBSERVE(".byte 0x48,0x66,0x0f,0xc7,0x0f"); break;
    default: assert(0);
    }
    return s;
}
#undef OBSERVE

static uint64_t next_random(uint64_t *state) {
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return *state;
}

typedef struct FaultRecord {
    uint64_t a, b, c, d, flags, error, address;
    int signal;
} FaultRecord;
static int fault_pipe;

static void fault_handler(int signal, siginfo_t *info, void *context) {
    const ucontext_t *u = context;
    const greg_t *r = u->uc_mcontext.gregs;
    const FaultRecord record = {(uint64_t)r[REG_RAX], (uint64_t)r[REG_RBX],
        (uint64_t)r[REG_RCX], (uint64_t)r[REG_RDX], (uint64_t)r[REG_EFL],
        (uint64_t)r[REG_ERR], (uint64_t)(uintptr_t)info->si_addr, signal};
    const ssize_t written = write(fault_pipe, &record, sizeof record);
    _exit(written == (ssize_t)sizeof record ? 0 : 90);
}

static unsigned fault_oracle(void) {
    uint8_t *p = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    assert(p != MAP_FAILED);
    unsigned cases = 0;
    for (unsigned locked = 0; locked < 2; ++locked)
    for (unsigned match = 0; match < 2; ++match) {
        const uint64_t prior = UINT64_C(0x8123456789abcdef);
        memcpy(p, &prior, 8);
        const Observed before = {UINT64_C(0xfedcba9800000000) | ((uint32_t)prior ^ !match),
                                 UINT64_C(0x1234567887654321), UINT64_C(0xdeadbeef11223344),
                                 UINT64_C(0xbaddecaf00000000) | (uint32_t)(prior >> 32), UINT64_C(0xad7)};
        int pipe_fds[2]; assert(pipe(pipe_fds) == 0);
        const pid_t child = fork(); assert(child >= 0);
        if (!child) {
            close(pipe_fds[0]); fault_pipe = pipe_fds[1];
            struct sigaction action; memset(&action, 0, sizeof action);
            action.sa_sigaction = fault_handler; action.sa_flags = SA_SIGINFO;
            if (sigaction(SIGSEGV, &action, NULL) || mprotect(p, 4096, PROT_READ)) _exit(91);
            /* Populate the child's read-only PTE before observing the write
             * protection fault; a shared VMA can otherwise fault in lazily. */
            const volatile uint8_t *prefault = p;
            const uint8_t observed_byte = *prefault; (void)observed_byte;
            (void)observe(locked, p, before);
            _exit(92);
        }
        close(pipe_fds[1]);
        FaultRecord actual; memset(&actual, 0, sizeof actual);
        assert(read(pipe_fds[0], &actual, sizeof actual) == (ssize_t)sizeof actual);
        close(pipe_fds[0]);
        int status; assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
        if (actual.signal != SIGSEGV || (actual.error & 7) != 7)
            fprintf(stderr, "native fault signal=%d error=%llu address=%llx\n", actual.signal,
                    (unsigned long long)actual.error, (unsigned long long)actual.address);
        assert(actual.signal == SIGSEGV && (actual.error & 7) == 7);
        assert(actual.address == (uintptr_t)p);
        assert(actual.a == before.a && actual.b == before.b && actual.c == before.c && actual.d == before.d);
        assert((actual.flags & UINT64_C(0xcd5)) == (before.flags & UINT64_C(0xcd5)));
        uint64_t unchanged; memcpy(&unchanged, p, 8); assert(unchanged == prior);
        ++cases;
    }
    assert(munmap(p, 8192) == 0);
    return cases;
}

int main(void) {
    uint8_t *mapping = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    assert(mapping != MAP_FAILED && (uintptr_t)mapping < UINT32_MAX - 4096u);
    const uint64_t changed = UINT64_C(0x40), arithmetic = UINT64_C(0x8d5);
    uint64_t random = UINT64_C(0x4c078da60e21f937);
    unsigned cases = 0;
    for (unsigned form = 0; form < 13; ++form) {
        /* Avoid host split-lock handling: every unaligned operand still
         * fits within a single cache line. Guest split-page cases are separate. */
        for (unsigned offset = 0; offset < 8; ++offset) {
            uint8_t *p = mapping + 64 + offset;
            for (unsigned sample = 0; sample < 128; ++sample) {
                const unsigned f = sample >> 1;
                Observed before = {next_random(&random), next_random(&random),
                                   next_random(&random), next_random(&random),
                                   UINT64_C(0x202) | (f & 1u) |
                                   ((uint64_t)(f >> 1) & 1u) << 2 |
                                   ((uint64_t)(f >> 2) & 1u) << 4 |
                                   ((uint64_t)(f >> 3) & 1u) << 6 |
                                   ((uint64_t)(f >> 4) & 1u) << 7 |
                                   ((uint64_t)(f >> 5) & 1u) << 11 |
                                   (form & 1u ? UINT64_C(0x400) : 0)};
                uint64_t prior = (uint64_t)(uint32_t)before.d << 32 | (uint32_t)before.a;
                if (sample & 1u) prior ^= UINT64_C(0x8000000000000001);
                memset(mapping, 0xa5, 192);
                memcpy(p, &prior, 8);
                const Observed actual = observe(form, p, before);
                uint64_t stored;
                memcpy(&stored, p, 8);
                const int equal = !(sample & 1u);
                assert(actual.a == (equal ? before.a : (uint32_t)prior));
                assert(actual.d == (equal ? before.d : (uint32_t)(prior >> 32)));
                assert(actual.b == before.b && actual.c == before.c);
                assert((actual.flags & (arithmetic | UINT64_C(0x400))) ==
                       ((before.flags & (arithmetic | UINT64_C(0x400)) & ~changed) |
                        (equal ? changed : 0)));
                assert(stored == (equal ? (uint64_t)(uint32_t)before.c << 32 |
                                           (uint32_t)before.b : prior));
                assert(p[-1] == 0xa5 && p[8] == 0xa5);
                ++cases;
            }
        }
    }
    assert(munmap(mapping, 4096) == 0);
    printf("Native AMD64 CMPXCHG8B oracle: PASS (%u cases; 13 exact encodings; upper halves, ZF-only, unaligned exact writes; %u readonly #PF controls)\n", cases, fault_oracle());
    return 0;
}
