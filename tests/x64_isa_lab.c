/* SPDX-License-Identifier: GPL-3.0-or-later */
/* ISA lab: every enumerated encoding form is run through Skrillex and compared
 * with the real CPU.
 *
 * On x86-64:  x64_isa_lab forms.tsv results.tsv [expected.bin]
 *   runs each form natively and in the Skrillex reference runner; optionally
 *   records the hardware result of every input for other hosts.
 * On AArch64: x64_isa_lab forms.tsv results.tsv expected.bin [native|reference]
 *   replays the same inputs through the ARM64 backend (or reference) and
 *   compares with the recorded hardware results.
 */
#define _GNU_SOURCE
#define main original_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main

#include <signal.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __x86_64__
#include <sys/syscall.h>
#include <ucontext.h>
#endif

#define INPUTS 6
#define GS_BASE UINT64_C(0x100)
#define FS_BASE UINT64_C(0x200)
#define DATA_BYTES (DATA_PAGES * PAGE)
#define ARITH UINT64_C(0x8d5)
enum { F_CF = 1, F_PF = 4, F_AF = 0x10, F_ZF = 0x40, F_SF = 0x80, F_DF = 0x400, F_OF = 0x800 };
enum { NAT_OK = 0, NAT_PF, NAT_DE, NAT_GP, NAT_UD, NAT_FP, NAT_OTHER, NAT_SKIP };
static const char *const nat_name[] = {"ok", "pf", "de", "gp", "ud", "fp", "other", "skip"};
enum { D_REGS = 1, D_RIP = 2, D_FLAGS = 4, D_XMM = 8, D_X87 = 16, D_MEM = 32, D_MXCSR = 64,
       D_FAULT = 128 };

typedef struct Form {
    char space[8], mnemonic[24], operands[40], prefix[4], opcode[4], variant[12];
    int map, w, l;
    uint8_t bytes[96];
    unsigned n, steps;
} Form;

typedef struct State {
    uint64_t r[16], rip, flags;
    uint8_t xmm[16][16], st[8][10];
    uint16_t fcw, fsw;
    uint8_t ftw; /* abridged, one bit per physical register */
    uint32_t mxcsr;
    uint8_t mem[DATA_BYTES];
} State;

typedef struct Expected { uint8_t cls, pad[7]; uint64_t hash; } Expected;

static uint64_t rng_state;
static uint64_t rnd(void) {
    uint64_t z = (rng_state += UINT64_C(0x9e3779b97f4a7c15));
    z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
    return z ^ (z >> 31);
}

static uint64_t fnv(uint64_t h, const void *p, size_t n) {
    for (const uint8_t *b = p; n--; ++b) h = (h ^ *b) * UINT64_C(0x100000001b3);
    return h;
}

/* The same form bytes and input number always give the same input state. */
static void make_input(const Form *f, unsigned i, State *s) {
    rng_state = fnv(UINT64_C(0xcbf29ce484222325), f->bytes, f->n) + i * UINT64_C(0x1000193);
    static const uint64_t edges[] = {0, 1, UINT64_C(0x7f), UINT64_C(0x80), UINT64_C(0x7fff),
        UINT64_C(0x8000), UINT64_C(0x7fffffff), UINT64_C(0x80000000), UINT64_C(0xffffffff),
        UINT64_C(0x7fffffffffffffff), UINT64_C(0x8000000000000000), UINT64_MAX};
    memset(s, 0, sizeof *s);
    for (unsigned r = 0; r < 16; ++r)
        s->r[r] = (i == 2 || i == 4) ? edges[rnd() % 12] : rnd();
    for (size_t k = 0; k < DATA_BYTES; k += 8) {
        const uint64_t v = (i == 4) ? edges[rnd() % 12] : rnd();
        memcpy(s->mem + k, &v, 8);
    }
    static const uint64_t counts[INPUTS] = {0, 1, 3, 37, 8, 63};
    s->r[1] = counts[i];                 /* rcx: index, shift count, repeat count */
    s->r[3] = DATA_VA + 0x1000;          /* rbx: ModRM base */
    s->r[4] = DATA_VA + 0x1800;          /* rsp */
    s->r[5] = DATA_VA + 0x1200;          /* rbp */
    s->r[6] = DATA_VA + 0x300;           /* rsi */
    s->r[7] = DATA_VA + 0x500;           /* rdi */
    if (i == 0) s->r[2] = 0;             /* rdx: lets small dividends divide */
    if (i == 1) memcpy(&s->r[0], s->mem + 0x1000, 8); /* CMPXCHG success path */
    if (i == 3) s->r[0] = (uint64_t)(int64_t)(int)(rnd() % 4096) - 2048; /* bit offsets */
    s->r[9] = s->r[1];                   /* extended-register variants */
    s->r[11] = s->r[3];
    s->r[13] = s->r[5];
    /* Make a truncation or segment mistake visible instead of harmless. */
    if (!strcmp(f->variant, "addr32")) s->r[3] |= UINT64_C(0xdeadbeef00000000);
    if (!strcmp(f->variant, "gs")) s->r[3] -= GS_BASE;
    /* "ptr": every possible base register holds a valid, aligned data address, so a memory
     * form is really executed instead of faulting the same way on both sides. */
    if (!strcmp(f->variant, "ptr")) {
        uint64_t segment = 0;
        for (unsigned k = 0; k < f->n; ++k) {
            const unsigned b = f->bytes[k];
            if (b == 0x64) segment = FS_BASE;
            else if (b == 0x65) segment = GS_BASE;
            else if (b != 0x26 && b != 0x2e && b != 0x36 && b != 0x3e && b != 0x66 && b != 0x67 &&
                     b != 0xf0 && b != 0xf2 && b != 0xf3 && (b & 0xf0) != 0x40) break;
        }
        /* With 67 the upper half must be ignored: poison it so a missed truncation faults. */
        uint64_t high = 0;
        for (unsigned k = 0; k < f->n; ++k) {
            const unsigned b = f->bytes[k];
            if (b == 0x67) high = UINT64_C(0xdeadbeef00000000);
            else if (b != 0x26 && b != 0x2e && b != 0x36 && b != 0x3e && b != 0x64 && b != 0x65 &&
                     b != 0x66 && b != 0xf0 && b != 0xf2 && b != 0xf3 && (b & 0xf0) != 0x40) break;
        }
        for (unsigned r = 0; r < 16; ++r)
            if (r != 4 && r != 5) s->r[r] = (DATA_VA + 0x1000 - segment) | high;
    }
    s->rip = WITNESS_PC;
    s->flags = rnd() & ARITH;
    for (unsigned r = 0; r < 16; ++r)
        for (unsigned b = 0; b < 16; b += 8) {
            uint64_t v = rnd();
            if (i == 2 || i == 3) {
                static const uint64_t fp[] = {0, UINT64_C(0x3ff0000000000000),
                    UINT64_C(0x7ff0000000000000), UINT64_C(0x7ff8000000000000),
                    UINT64_C(0x8000000000000000), UINT64_C(0x3f8000007f800000),
                    UINT64_C(0x7fc0000080000000), UINT64_C(0x0000000100000001)};
                v = fp[rnd() % 8];
            }
            memcpy(s->xmm[r] + b, &v, 8);
        }
    s->fcw = 0x37f;
    s->mxcsr = i == 5 ? 0x3f80 : 0x1f80;
    if (i >= 2) {
        s->ftw = 0xff;
        for (unsigned m = 0; m < 8; ++m) {
            const uint64_t mant = rnd() | (UINT64_C(1) << 63);
            const uint16_t exp = (uint16_t)(0x3ff0 + rnd() % 40);
            memcpy(s->st[m], &mant, 8);
            memcpy(s->st[m] + 8, &exp, 2);
        }
    }
}

static int is(const Form *f, const char *name) {
    const char *m = f->mnemonic;
    const char *space = strrchr(m, ' ');
    return !strcmp(space ? space + 1 : m, name);
}

static int in(const Form *f, const char *list) {
    const char *m = strrchr(f->mnemonic, ' ');
    char key[28];
    snprintf(key, sizeof key, " %s ", m ? m + 1 : f->mnemonic);
    return strstr(list, key) != NULL;
}

/* Flags the architecture leaves undefined for this instruction and input. */
static uint64_t undefined_flags(const Form *f, const State *input) {
    if (f->steps > 1) return F_AF;
    if (in(f, " and or xor test ")) return F_AF;
    if (in(f, " mul imul ")) return F_SF | F_ZF | F_AF | F_PF;
    if (in(f, " div idiv ")) return ARITH;
    if (in(f, " bsf bsr ")) return F_CF | F_OF | F_SF | F_AF | F_PF;
    if (in(f, " bt bts btr btc ")) return F_OF | F_SF | F_AF | F_PF;
    if (in(f, " lzcnt tzcnt ")) return F_OF | F_SF | F_AF | F_PF;
    if (in(f, " shl shr sar sal rol ror rcl rcr shld shrd ")) {
        const unsigned at = f->n;
        unsigned count;
        const uint8_t op = (uint8_t)strtoul(f->opcode, NULL, 16);
        if (f->map == 0 && (op == 0xd0 || op == 0xd1)) count = 1;
        else if ((f->map == 0 && (op == 0xd2 || op == 0xd3)) || (f->map == 1 && (op == 0xa5 || op == 0xad)))
            count = (unsigned)input->r[1];
        else count = f->bytes[at - 1];
        count &= f->w ? 63u : 31u;
        uint64_t mask = 0;
        if (count > 1) mask |= F_OF;
        if (count && in(f, " shl shr sar sal shld shrd ")) mask |= F_AF;
        if (count > 7) mask |= F_CF;
        if (count >= 16 && in(f, " shld shrd ") && strstr(f->operands, "r16")) mask |= ARITH;
        return mask;
    }
    return 0;
}

/* Results come from the machine or the OS, not from the instruction alone. */
static int environment_defined(const Form *f) {
    return in(f, " rdtsc rdtscp rdrand rdseed cpuid rdpid rdpmc smsw sldt str sgdt sidt lsl lar "
                 "verr verw xgetbv tzcnt lzcnt fxsave fxsave64 xsave xsave64 xsaveopt xsavec xsaves rcpps rcpss rsqrtps rsqrtss ") || strstr(f->operands, "seg") || strstr(f->operands, "cr") ||
           strstr(f->operands, "dr");
}

/* Running these natively would leave the sandbox or damage the lab process. */
static int native_unsafe(const Form *f) {
    const uint8_t op = (uint8_t)strtoul(f->opcode, NULL, 16);
    if (in(f, " syscall sysenter sysexit sysexitq sysret sysretq int int3 int1 into icebp iret iretd "
              "iretq retf lret ljmp lcall wrfsbase wrgsbase wrpkru xrstor xrstor64 xrstors popf popfq "
              "lfs lgs lss mwait monitor umwait tpause umonitor swapgs wrmsr hlt uiret senduipi "
              "xbegin xabort enclu enclv encls ptwrite "))
        return 1;
    if (!strcmp(f->space, "legacy") && f->map == 0 && (op == 0x8e || op == 0xca || op == 0xcb))
        return 1;
    if (!strcmp(f->space, "legacy") && f->map == 1 && (op == 0xa1 || op == 0xa9)) return 1;
    if (is(f, "call") || is(f, "jmp")) return strstr(f->operands, "m48") != NULL;
    return 0;
}

#ifdef __x86_64__
static State nat_in, nat_out;
static volatile sig_atomic_t nat_active;
static int nat_cls;
static greg_t saved_gregs[NGREG];
static struct _libc_fpstate saved_fp;
static uint8_t *host_code, *host_data;

static void set_xstate(struct _libc_fpstate *fp) {
    /* Mark x87 and SSE state present so sigreturn loads them. */
    uint64_t *header = (uint64_t *)((uint8_t *)fp + 512);
    uint32_t magic;
    memcpy(&magic, (uint8_t *)fp + 464, 4);
    if (magic == 0x46505853u) header[0] |= 3;
}

static unsigned long host_fs;

/* No libc here: while FS holds the test base, thread-local storage is unreachable. */
static inline long raw_arch_prctl(long code, unsigned long arg) {
    long ret;
    __asm__ volatile("syscall" : "=a"(ret) : "0"(158L), "D"(code), "S"(arg) : "rcx", "r11", "memory");
    return ret;
}

__attribute__((no_stack_protector))
static void on_enter(int sig, siginfo_t *info, void *context) {
    (void)sig; (void)info;
    ucontext_t *uc = context;
    greg_t *g = uc->uc_mcontext.gregs;
    struct _libc_fpstate *fp = uc->uc_mcontext.fpregs;
    memcpy(saved_gregs, g, sizeof saved_gregs);
    memcpy(&saved_fp, fp, sizeof saved_fp);
    static const int map[16] = {REG_RAX, REG_RCX, REG_RDX, REG_RBX, REG_RSP, REG_RBP, REG_RSI,
        REG_RDI, REG_R8, REG_R9, REG_R10, REG_R11, REG_R12, REG_R13, REG_R14, REG_R15};
    for (unsigned r = 0; r < 16; ++r) g[map[r]] = (greg_t)nat_in.r[r];
    g[REG_RIP] = (greg_t)nat_in.rip;
    g[REG_EFL] = (greg_t)(0x202 | nat_in.flags);
    fp->cwd = nat_in.fcw;
    fp->swd = nat_in.fsw;
    fp->ftw = nat_in.ftw;
    fp->fop = 0;
    fp->rip = fp->rdp = 0;
    fp->mxcsr = nat_in.mxcsr;
    for (unsigned m = 0; m < 8; ++m) {
        memset(&fp->_st[m], 0, sizeof fp->_st[m]);
        memcpy(&fp->_st[m], nat_in.st[m], 10);
    }
    memcpy(fp->_xmm, nat_in.xmm, sizeof nat_in.xmm);
    set_xstate(fp);
    nat_active = 1;
    raw_arch_prctl(0x1003 /* ARCH_GET_FS */, (unsigned long)&host_fs);
    raw_arch_prctl(0x1002 /* ARCH_SET_FS */, FS_BASE);
}

__attribute__((no_stack_protector))
static void on_exit_signal(int sig, siginfo_t *info, void *context) {
    if (nat_active) raw_arch_prctl(0x1002 /* ARCH_SET_FS */, host_fs);
    ucontext_t *uc = context;
    greg_t *g = uc->uc_mcontext.gregs;
    struct _libc_fpstate *fp = uc->uc_mcontext.fpregs;
    if (!nat_active) {
        signal(sig, SIG_DFL);
        return;
    }
    nat_active = 0;
    static const int map[16] = {REG_RAX, REG_RCX, REG_RDX, REG_RBX, REG_RSP, REG_RBP, REG_RSI,
        REG_RDI, REG_R8, REG_R9, REG_R10, REG_R11, REG_R12, REG_R13, REG_R14, REG_R15};
    for (unsigned r = 0; r < 16; ++r) nat_out.r[r] = (uint64_t)g[map[r]];
    nat_out.rip = (uint64_t)g[REG_RIP];
    nat_out.flags = (uint64_t)g[REG_EFL];
    nat_out.fcw = fp->cwd;
    nat_out.fsw = fp->swd;
    nat_out.ftw = (uint8_t)fp->ftw;
    nat_out.mxcsr = fp->mxcsr;
    for (unsigned m = 0; m < 8; ++m) memcpy(nat_out.st[m], &fp->_st[m], 10);
    memcpy(nat_out.xmm, fp->_xmm, sizeof nat_out.xmm);
    const long trap = (long)g[REG_TRAPNO];
    if (trap == 3 && sig == SIGTRAP) {
        nat_cls = NAT_OK;
        nat_out.rip -= 1;
    } else if (trap == 14 && nat_out.rip != nat_in.rip && (uint64_t)info->si_addr == nat_out.rip) {
        nat_cls = NAT_OK; /* a branch that left the code page */
    } else {
        nat_cls = trap == 14 || trap == 12 ? NAT_PF : trap == 0 ? NAT_DE : trap == 13 ? NAT_GP :
                  trap == 6 || trap == 7 ? NAT_UD : trap == 16 || trap == 19 ? NAT_FP : NAT_OTHER;
    }
    memcpy(g, saved_gregs, sizeof saved_gregs);
    memcpy(fp, &saved_fp, offsetof(struct _libc_fpstate, __glibc_reserved1));
    set_xstate(fp);
}

static void native_setup(void) {
    static uint8_t alt[1 << 16];
    const stack_t stack = {.ss_sp = alt, .ss_size = sizeof alt};
    assert(!sigaltstack(&stack, NULL));
    struct sigaction sa = {.sa_flags = SA_SIGINFO | SA_ONSTACK};
    sigfillset(&sa.sa_mask);
    sa.sa_sigaction = on_enter;
    assert(!sigaction(SIGUSR1, &sa, NULL));
    sa.sa_sigaction = on_exit_signal;
    const int sigs[] = {SIGTRAP, SIGSEGV, SIGFPE, SIGILL, SIGBUS};
    for (unsigned i = 0; i < 5; ++i) assert(!sigaction(sigs[i], &sa, NULL));
    assert(!syscall(SYS_arch_prctl, 0x1001 /* ARCH_SET_GS */, GS_BASE));
    host_code = mmap((void *)(uintptr_t)CODE_VA, CODE_PAGES * PAGE, PROT_READ | PROT_WRITE | PROT_EXEC,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    host_data = mmap((void *)(uintptr_t)DATA_VA, DATA_BYTES, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    assert(host_code == (void *)(uintptr_t)CODE_VA && host_data == (void *)(uintptr_t)DATA_VA);
}

static int run_native(const Form *f, const State *input, State *out) {
    nat_in = *input;
    memset(host_code, 0xcc, CODE_PAGES * PAGE);
    memcpy(host_code + (WITNESS_PC - CODE_VA), f->bytes, f->n);
    memcpy(host_data, input->mem, DATA_BYTES);
    raise(SIGUSR1);
    nat_out.flags &= ARITH | F_DF;
    memcpy(nat_out.mem, host_data, DATA_BYTES);
    *out = nat_out;
    return nat_cls;
}
#endif

/* Runs one instruction in Skrillex. Returns the run status. */
static SkrX64RunStatus run_guest(Fixture *fx, const Form *f, const State *input, State *out,
                                 SkrX64RunMode mode, int kernel, size_t *retired) {
    memset(fx->code, 0xcc, sizeof fx->code);
    memcpy(fx->data, input->mem, DATA_BYTES);
    SkrX64SystemState s = initial();
    memcpy(s.registers, input->r, sizeof s.registers);
    s.rip = input->rip;
    s.segment_bases.gs = GS_BASE;
    s.segment_bases.fs = FS_BASE;
    s.rflags = 0x202 | input->flags;
    if (kernel) { s.cs = KERNEL_CS; s.ss = KERNEL_SS; }
    memcpy(s.fx.xmm, input->xmm, sizeof input->xmm);
    s.fx.mxcsr = input->mxcsr;
    s.x87.control = input->fcw;
    s.x87.status = input->fsw;
    s.x87.tag = input->ftw ? 0 : 0xffff;
    for (unsigned m = 0; m < 8; ++m) memcpy(s.x87.physical_registers[m], input->st[m], 10);
    SkrX64RunResult r = {0};
    /* One instruction budget per step, so a sequence translates as a block. */
    memcpy(fx->code + (size_t)(s.rip - CODE_VA), f->bytes, f->n);
    SkrX64SystemConfig c = config(fx, 0);
    const SkrX64RunStatus status = skr_x64_run_system(&fx->machine, &fx->paging, &c, CODE_VA,
                                                      sizeof fx->code, &s, f->steps, mode, &r);
    *retired = r.instructions;
    memcpy(out->r, s.registers, sizeof out->r);
    out->rip = s.rip;
    out->flags = s.rflags & (ARITH | F_DF);
    memcpy(out->xmm, s.fx.xmm, sizeof out->xmm);
    out->mxcsr = s.fx.mxcsr;
    out->fcw = s.x87.control;
    out->fsw = s.x87.status;
    out->ftw = 0;
    const unsigned top = (s.x87.status >> 11) & 7u;
    for (unsigned m = 0; m < 8; ++m) {
        if (((s.x87.tag >> (2 * m)) & 3u) != 3u) out->ftw |= (uint8_t)(1u << m);
        memcpy(out->st[m], s.x87.physical_registers[(top + m) & 7u], 10);
    }
    memcpy(out->mem, fx->data, DATA_BYTES);
    return status;
}

/* Clear what the comparison must not see. */
static void canonical(const Form *f, const State *input, State *s) {
    s->flags &= ~undefined_flags(f, input);
    /* C0..C3 are partly undefined after most x87 operations. */
    s->fsw &= (uint16_t)~0x4700u;
    for (unsigned m = 0; m < 8; ++m) {
        const unsigned top = (s->fsw >> 11) & 7u;
        if (!(s->ftw & (1u << ((top + m) & 7u)))) memset(s->st[m], 0, 10);
    }
}

static uint64_t state_hash(const State *s) {
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    h = fnv(h, s->r, sizeof s->r);
    h = fnv(h, &s->rip, 8);
    h = fnv(h, &s->flags, 8);
    h = fnv(h, s->xmm, sizeof s->xmm);
    h = fnv(h, s->st, sizeof s->st);
    h = fnv(h, &s->fsw, 2);
    h = fnv(h, &s->ftw, 1);
    h = fnv(h, &s->mxcsr, 4);
    return fnv(h, s->mem, sizeof s->mem);
}

static unsigned difference(const State *a, const State *b) {
    unsigned d = 0;
    if (memcmp(a->r, b->r, sizeof a->r)) d |= D_REGS;
    if (a->rip != b->rip) d |= D_RIP;
    if (a->flags != b->flags) d |= D_FLAGS;
    if (memcmp(a->xmm, b->xmm, sizeof a->xmm)) d |= D_XMM;
    if (memcmp(a->st, b->st, sizeof a->st) || a->fsw != b->fsw || a->ftw != b->ftw) d |= D_X87;
    if (memcmp(a->mem, b->mem, sizeof a->mem)) d |= D_MEM;
    if (a->mxcsr != b->mxcsr) d |= D_MXCSR;
    return d;
}

static void describe(char *out, size_t cap, unsigned input, const State *want, const State *got,
                     unsigned d) {
    size_t n = (size_t)snprintf(out, cap, "input=%u", input);
    if (d & D_REGS)
        for (unsigned r = 0; r < 16 && n < cap; ++r)
            if (want->r[r] != got->r[r]) {
                n += (size_t)snprintf(out + n, cap - n, " r%u=%" PRIx64 "/%" PRIx64, r, want->r[r], got->r[r]);
                break;
            }
    if ((d & D_FLAGS) && n < cap)
        n += (size_t)snprintf(out + n, cap - n, " flags=%" PRIx64 "/%" PRIx64, want->flags, got->flags);
    if ((d & D_RIP) && n < cap)
        n += (size_t)snprintf(out + n, cap - n, " rip=%" PRIx64 "/%" PRIx64, want->rip, got->rip);
    if (d & D_XMM)
        for (unsigned r = 0; r < 16 && n < cap; ++r)
            if (memcmp(want->xmm[r], got->xmm[r], 16)) {
                uint64_t a[2], b[2];
                memcpy(a, want->xmm[r], 16); memcpy(b, got->xmm[r], 16);
                n += (size_t)snprintf(out + n, cap - n, " xmm%u=%016" PRIx64 "%016" PRIx64 "/%016" PRIx64
                                      "%016" PRIx64, r, a[1], a[0], b[1], b[0]);
                break;
            }
    if (d & D_MEM)
        for (size_t k = 0; k < DATA_BYTES && n < cap; ++k)
            if (want->mem[k] != got->mem[k]) {
                n += (size_t)snprintf(out + n, cap - n, " mem+%zx=%02x/%02x", k, want->mem[k], got->mem[k]);
                break;
            }
}

static size_t load_forms(const char *path, Form **forms) {
    FILE *in_file = fopen(path, "r");
    assert(in_file);
    size_t n = 0, cap = 0;
    char line[1024];
    assert(fgets(line, sizeof line, in_file));
    while (fgets(line, sizeof line, in_file)) {
        if (n == cap) {
            cap = cap ? 2 * cap : 4096;
            *forms = realloc(*forms, cap * sizeof **forms);
            assert(*forms);
        }
        Form *f = &(*forms)[n];
        char hex[200];
        const char *fields[11];
        unsigned count = 0;
        char *p = line;
        line[strcspn(line, "\r\n")] = 0;
        for (fields[count++] = p; (p = strchr(p, '\t')) && count < 11; fields[count++] = p) *p++ = 0;
        assert(count == 11);
        snprintf(f->variant, sizeof f->variant, "%s", fields[10]);
        snprintf(f->space, sizeof f->space, "%s", fields[0]);
        f->map = atoi(fields[1]);
        snprintf(f->opcode, sizeof f->opcode, "%s", fields[2]);
        snprintf(f->prefix, sizeof f->prefix, "%s", fields[3]);
        f->w = atoi(fields[4]);
        f->l = atoi(fields[5]);
        snprintf(f->mnemonic, sizeof f->mnemonic, "%s", fields[6]);
        snprintf(f->operands, sizeof f->operands, "%s", fields[7]);
        snprintf(hex, sizeof hex, "%s", fields[8]);
        f->n = (unsigned)strlen(hex) / 2;
        f->steps = strncmp(f->variant, "seq", 3) ? 1u : (unsigned)atoi(f->variant + 3);
        for (unsigned i = 0; i < f->n; ++i) {
            const char pair[3] = {hex[2 * i], hex[2 * i + 1], 0};
            f->bytes[i] = (uint8_t)strtoul(pair, NULL, 16);
        }
        ++n;
    }
    fclose(in_file);
    return n;
}

static int undefined_result(const Form *f, const State *input) {
    if (!in(f, " shld shrd ") || !strstr(f->operands, "r16")) return 0;
    const uint8_t op = (uint8_t)strtoul(f->opcode, NULL, 16);
    const unsigned count = (op == 0xa5 || op == 0xad) ? (unsigned)(input->r[1] & 31u)
                                                      : (unsigned)(f->bytes[f->n - 1] & 31u);
    return count > 16;
}

static void report(FILE *out, size_t index, const Form *f, const char *native, const char *verdict,
                   const char *detail) {
    fprintf(out, "%zu\t%s\t%d\t%s\t%s\t%d\t%d\t%s\t%s\t", index, f->space, f->map, f->opcode,
            f->prefix, f->w, f->l, f->mnemonic, f->operands);
    for (unsigned i = 0; i < f->n; ++i) fprintf(out, "%02x", f->bytes[i]);
    fprintf(out, "\t%s\t%s\t%s\t%s\n", native, verdict, f->variant, detail);
    fflush(out);
}

static void probe(Fixture *fx, size_t index, const Form *f, FILE *out, Expected *expected,
                  SkrX64RunMode mode) {
    static State input, want, got;
    unsigned diff = 0, missing = 0, kernel_only = 0;
    int native = NAT_SKIP, faults = 0, retired_cases = 0;
    SkrX64RunStatus odd = SKR_X64_RUN_OK;
    char detail[200] = "";
    for (unsigned i = 0; i < INPUTS; ++i) {
        make_input(f, i, &input);
        if (undefined_result(f, &input)) continue;
        int cls = NAT_SKIP;
        uint64_t hash = 0;
#ifdef __x86_64__
        (void)expected;
        /* Decode-coverage probes of extracted binaries must never execute natively. */
        if (!native_unsafe(f) && !getenv("SKR_LAB_NO_NATIVE")) {
            cls = run_native(f, &input, &want);
            if (cls == NAT_OK) {
                canonical(f, &input, &want);
                hash = state_hash(&want);
            }
        }
        if (expected) {
            expected[i].cls = (uint8_t)(environment_defined(f) ? NAT_SKIP : cls);
            expected[i].hash = hash;
        }
        native = i == 0 || native != NAT_OK ? cls : native;
#else
        cls = expected[i].cls;
        native = i == 0 || native != NAT_OK ? cls : native;
#endif
        size_t retired = 0;
        SkrX64RunStatus status = run_guest(fx, f, &input, &got, mode, 0, &retired);
        if (status == SKR_X64_RUN_UNSUPPORTED_GUEST) {
            status = run_guest(fx, f, &input, &got, mode, 1, &retired);
            if (status == SKR_X64_RUN_UNSUPPORTED_GUEST) { missing = 1; continue; }
            kernel_only = 1;
        }
        if (cls == NAT_SKIP || environment_defined(f) || cls == NAT_UD) continue;
        const int ran = status == SKR_X64_RUN_BUDGET_EXHAUSTED && retired == f->steps;
        if (cls != NAT_OK) {
            ++faults;
            if (ran) {
                diff |= D_FAULT;
                if (!*detail) snprintf(detail, sizeof detail, "input=%u cpu=%s guest=retired", i, nat_name[cls]);
            }
            continue;
        }
        if (!ran) {
            odd = status;
            if (!*detail) snprintf(detail, sizeof detail, "input=%u cpu=ok guest=%s retired=%zu", i,
                                   skr_x64_run_status_name(status), retired);
            continue;
        }
        ++retired_cases;
        canonical(f, &input, &got);
#ifdef __x86_64__
        const unsigned d = difference(&want, &got);
        if (d && !diff && !*detail) describe(detail, sizeof detail, i, &want, &got, d);
        diff |= d;
#else
        if (state_hash(&got) != expected[i].hash) {
            if (!diff && !*detail) snprintf(detail, sizeof detail, "input=%u state differs", i);
            diff |= D_REGS;
        }
#endif
    }
    char verdict[64];
    if (missing) snprintf(verdict, sizeof verdict, "missing");
    else if (diff) snprintf(verdict, sizeof verdict, "mismatch:%u", diff);
    else if (odd != SKR_X64_RUN_OK) snprintf(verdict, sizeof verdict, "refused:%s", skr_x64_run_status_name(odd));
    else if (retired_cases) snprintf(verdict, sizeof verdict, "match");
    else if (faults) snprintf(verdict, sizeof verdict, "fault-only");
    else snprintf(verdict, sizeof verdict, "accepted-unverified");
    if (kernel_only) strncat(verdict, "+cpl0", sizeof verdict - strlen(verdict) - 1);
    report(out, index, f, nat_name[native], verdict, detail);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s forms.tsv results.tsv [expected.bin [native|reference]]\n", argv[0]);
        return 2;
    }
    Form *forms = NULL;
    const size_t n = load_forms(argv[1], &forms);
    Expected *expected = NULL;
    SkrX64RunMode mode = SKR_X64_RUN_REFERENCE;
    const size_t bytes = n * INPUTS * sizeof *expected;
    expected = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    assert(expected != MAP_FAILED);
#ifndef __x86_64__
    assert(argc >= 4);
    FILE *ef = fopen(argv[3], "rb");
    assert(ef && fread(expected, 1, bytes, ef) == bytes);
    fclose(ef);
    mode = argc > 4 && !strcmp(argv[4], "reference") ? SKR_X64_RUN_REFERENCE : SKR_X64_RUN_NATIVE;
#endif
    FILE *out = fopen(argv[2], "w");
    assert(out);
    fprintf(out, "index\tspace\tmap\topcode\tprefix\tw\tl\tmnemonic\toperands\tbytes\tcpu\tverdict\tvariant\tdetail\n");
    fflush(out);
    volatile size_t *at = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    assert(at != MAP_FAILED);
    *at = 0;
    while (*at < n) {
        const pid_t child = fork();
        assert(child >= 0);
        if (!child) {
            static Fixture fx;
#ifdef __x86_64__
            native_setup();
#endif
            init(&fx);
            for (; *at < n; ++*at) {
                alarm(10);
                probe(&fx, *at, &forms[*at], out, expected + *at * INPUTS, mode);
            }
            _exit(0);
        }
        int status = 0;
        assert(waitpid(child, &status, 0) == child);
        if (*at < n) {
            char why[48];
            snprintf(why, sizeof why, WIFSIGNALED(status) ? "signal %d" : "exit %d",
                     WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
            fseek(out, 0, SEEK_END);
            report(out, *at, &forms[*at], "?", "crash", why);
            ++*at;
        }
    }
    fclose(out);
#ifdef __x86_64__
    if (argc > 3) {
        FILE *ef = fopen(argv[3], "wb");
        assert(ef && fwrite(expected, 1, bytes, ef) == bytes);
        fclose(ef);
    }
#endif
    printf("probed %zu forms\n", n);
    return 0;
}
