/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Independent AMD64 Linux oracle. Execute only the constant encodings below.
 * The two MOVLPS stores match G04 libgallium +0xc1a990 and +0xc1a9b0.
 * No guest file, JIT, device, special privilege or external data is needed. */
#define _GNU_SOURCE
#include <stdio.h>
#if !defined(__linux__) || !defined(__x86_64__) || defined(__ILP32__)
int main(void) {
    puts("SKIP: requires Linux AMD64 LP64");
    return 77;
}
#else
#include <errno.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct Snapshot {
    uint64_t gpr[16], flags, padding;
    _Alignas(16) unsigned char fx[512];
} Snapshot;
typedef struct Pair { Snapshot before, after; } Pair;
_Static_assert(offsetof(Snapshot, flags) == 128 && offsetof(Snapshot, fx) == 144 &&
               offsetof(Pair, after) == 656 && sizeof(Pair) == 1312, "snapshot layout");

/* In the SysV ABI rdi points to Pair, rsi is the address base, rdx points
 * to two arbitrary 64-bit patterns, and rcx gives CF/PF/AF/ZF/SF/DF/OF.
 * Clearing this mask before OR uses the signed immediate ~0xcd5 = -3286.
 * MOV, PUSHFQ, POP to memory and FXSAVE64 preserve these flags. No helper
 * call or compiler-generated instruction can intervene between snapshots. */
#define SNAP(n) \
    "movq %rax," #n "+0(%rdi)\n"    "movq %rbx," #n "+8(%rdi)\n" \
    "movq %rcx," #n "+16(%rdi)\n"   "movq %rdx," #n "+24(%rdi)\n" \
    "movq %rsi," #n "+32(%rdi)\n"   "movq %rdi," #n "+40(%rdi)\n" \
    "movq %rbp," #n "+48(%rdi)\n"   "movq %rsp," #n "+56(%rdi)\n" \
    "movq %r8,"  #n "+64(%rdi)\n"   "movq %r9,"  #n "+72(%rdi)\n" \
    "movq %r10," #n "+80(%rdi)\n"   "movq %r11," #n "+88(%rdi)\n" \
    "movq %r12," #n "+96(%rdi)\n"   "movq %r13," #n "+104(%rdi)\n" \
    "movq %r14," #n "+112(%rdi)\n"  "movq %r15," #n "+120(%rdi)\n" \
    "pushfq\npopq " #n "+128(%rdi)\nfxsave64 " #n "+144(%rdi)\n"

#define ENTRY(name) \
    ".pushsection .text\n.p2align 4\n.globl " #name "\n.hidden " #name "\n" \
    ".type " #name ",@function\n" #name ":\nendbr64\n"
#define END(name) "ret\n.size " #name ",.-" #name "\n.popsection\n"
#define STORE(name, bytes) \
    extern void name(Pair *, unsigned char *, const uint64_t *, uint64_t); \
    __asm__(ENTRY(name) \
            "pushq %rbx\npushfq\nmovq %rsi,%rbx\nmovdqu (%rdx),%xmm0\n" \
            "pushfq\npopq %rax\nandq $-3286,%rax\norq %rcx,%rax\npushq %rax\npopfq\n" \
            SNAP(0) ".byte " bytes "\n" SNAP(656) "popfq\npopq %rbx\n" END(name))
#define INVALID(name, bytes) \
    extern void name(void); \
    __asm__(ENTRY(name) ".byte " bytes "\n" END(name))

STORE(probe_movlps,     "0x0f,0x13,0x83,0x3c,0x02,0x00,0x00");
STORE(probe_movlps_250, "0x0f,0x13,0x83,0x50,0x02,0x00,0x00");
STORE(probe_movlpd,     "0x66,0x0f,0x13,0x83,0x3c,0x02,0x00,0x00");
STORE(probe_movhps,     "0x0f,0x17,0x83,0x3c,0x02,0x00,0x00");
STORE(probe_movhpd,     "0x66,0x0f,0x17,0x83,0x3c,0x02,0x00,0x00");
INVALID(reg_movlps, "0x0f,0x13,0xc3");
INVALID(reg_movlpd, "0x66,0x0f,0x13,0xc3");
INVALID(reg_movhps, "0x0f,0x17,0xc3");
INVALID(reg_movhpd, "0x66,0x0f,0x17,0xc3");

static const struct Form {
    const char *name;
    void (*run)(Pair *, unsigned char *, const uint64_t *, uint64_t);
    size_t displacement, half;
} forms[] = {
    {"MOVLPS", probe_movlps, 0x23c, 0}, {"MOVLPS", probe_movlps_250, 0x250, 0},
    {"MOVLPD", probe_movlpd, 0x23c, 0}, {"MOVHPS", probe_movhps, 0x23c, 1},
    {"MOVHPD", probe_movhpd, 0x23c, 1}
};
static const uint64_t payloads[][2] = {
    {UINT64_C(0x0123456789abcdef), UINT64_C(0xfedcba9876543210)},
    {UINT64_C(0x7ff0000000000001), UINT64_C(0x8000000000000000)},
    {UINT64_C(0x7f80000100000001), UINT64_C(0x0000000180000001)},
    {UINT64_MAX, 0}
};
static const uint64_t patterns[] = {0, 0xcd5, 0x891, 0x444};
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static int unchanged(const Pair *p, const uint64_t *src, unsigned char *base, uint64_t flags) {
    const Snapshot *a = &p->before, *b = &p->after;
    return a->gpr[1] == (uintptr_t)base && !memcmp(a->gpr, b->gpr, sizeof a->gpr) &&
           (a->flags & 0xcd5) == flags && a->flags == b->flags &&
           !memcmp(a->fx + 24, b->fx + 24, 4) && /* MXCSR */
           !memcmp(a->fx + 160, src, 16) &&
           !memcmp(a->fx + 160, b->fx + 160, 16 * 16); /* XMM0..15 */
}

static int check_memory(unsigned char *data, size_t page, unsigned char *expected) {
    size_t offsets[26], n = 0;
    offsets[n++] = 0;
    for (size_t i = 0; i < 16; ++i) offsets[n++] = 1024 + i;
    for (size_t i = 1; i < 8; ++i) offsets[n++] = page - i;
    offsets[n++] = page;
    offsets[n++] = page * 2 - 8;
    size_t total = 0, crossing = 0;
    for (size_t f = 0; f < COUNT(forms); ++f) {
        const struct Form *op = forms + f;
        for (size_t v = 0; v < COUNT(payloads); ++v)
            for (size_t j = 0; j < COUNT(patterns); ++j)
                for (size_t i = 0; i < n; ++i) {
                    const size_t at = offsets[i];
                    unsigned char *base = data + at - op->displacement;
                    Pair pair = {0};
                    memset(expected, (total & 1) ? 0x5a : 0xa5, page * 2);
                    memcpy(data, expected, page * 2);
                    memcpy(expected + at, payloads[v] + op->half, 8);
                    op->run(&pair, base, payloads[v], patterns[j]);
                    if (!unchanged(&pair, payloads[v], base, patterns[j]) ||
                        memcmp(expected, data, page * 2)) {
                        fprintf(stderr, "FAIL %s disp=%zx offset=%zu vector=%zu flags=%zu\n",
                                op->name, op->displacement, at, v, j);
                        return 0;
                    }
                    ++total;
                    crossing += at < page && at + 8 > page;
                }
    }
    printf("stores=%zu page_bytes=%zu cross_page=%zu address_mod16=all guard_edges=both\n",
           total, page, crossing);
    puts("checked=both-pages,16-GPR,16-XMM,RFLAGS,MXCSR");
    return n == COUNT(offsets) && total == 2080 && crossing == 560;
}

static int rejects_register(void (*run)(void)) {
    pid_t pid = fork();
    if (pid < 0) return 0;
    if (!pid) {
        sigset_t clear;
        sigemptyset(&clear);
        if (prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) != 0 ||
            signal(SIGILL, SIG_DFL) == SIG_ERR || sigprocmask(SIG_SETMASK, &clear, NULL))
            _exit(2);
        run();
        _exit(1);
    }
    int status;
    pid_t waited;
    do { waited = waitpid(pid, &status, 0); } while (waited < 0 && errno == EINTR);
    return waited == pid && WIFSIGNALED(status) && WTERMSIG(status) == SIGILL && !WCOREDUMP(status);
}

int main(void) {
    const long bytes = sysconf(_SC_PAGESIZE);
    const struct rlimit zero = {0, 0};
    if (bytes < 4096 || bytes > 65536 || setrlimit(RLIMIT_CORE, &zero)) return 1;
    const size_t page = (size_t)bytes;
    unsigned char *arena = mmap(NULL, 4 * page, PROT_NONE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
    if (arena == MAP_FAILED) return 1;
    unsigned char *expected = malloc(2 * page);
    int ok = expected && !mprotect(arena + page, 2 * page, PROT_READ | PROT_WRITE) &&
             check_memory(arena + page, page, expected);
    free(expected);
    if (munmap(arena, 4 * page) || !ok) return 1;
    void (*const illegal[])(void) = {reg_movlps, reg_movlpd, reg_movhps, reg_movhpd};
    for (size_t i = 0; i < COUNT(illegal); ++i) {
        if (!rejects_register(illegal[i])) {
            fprintf(stderr, "FAIL register encoding %zu\n", i);
            return 1;
        }
    }
    puts("modrm=c3 SIGILL=4 core_dumps=0");
    puts("AMD64 MOVLPS/MOVLPD/MOVHPS/MOVHPD store oracle: PASS");
    return 0;
}
#endif
