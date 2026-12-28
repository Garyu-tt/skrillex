/* SPDX-License-Identifier: GPL-3.0-or-later */
/* x86-64 Linux signals. The host kernel keeps the masks, the dispositions that
 * are not handlers, and the sending: guest signal numbers and thread ids are
 * host ones. For a caught signal the host runs a recorder, and the guest enters
 * its handler at the next boundary between two runs, on an x86-64 rt_sigframe.
 * A fault of guest code arrives as a run status and takes the same frame. */
#include "guest.h"
#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <ucontext.h>
#ifdef SKR_DIRECT_MEMORY
#include "aarch64_tlb_probe.h"
#endif
#include <unistd.h>

enum { RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11 };

/* These values are the same on x86-64 and ARM64. */
#define X_SIG_DFL 0u
#define X_SIG_IGN 1u
#define X_NOCLDSTOP UINT64_C(1)
#define X_NOCLDWAIT UINT64_C(2)
#define X_SIGINFO UINT64_C(4)
#define X_RESTORER UINT64_C(0x04000000)
#define X_ONSTACK UINT64_C(0x08000000)
#define X_RESTART UINT64_C(0x10000000)
#define X_NODEFER UINT64_C(0x40000000)
#define X_RESETHAND UINT64_C(0x80000000)
#define X_SS_ONSTACK 1u
#define X_SS_DISABLE 2u
#define X_SS_AUTODISARM 0x80000000u
#define BIT(signal) (UINT64_C(1) << ((signal) - 1))
#define UNMASKABLE (BIT(SIGKILL) | BIT(SIGSTOP))

typedef struct X64Context {
    uint64_t r8, r9, r10, r11, r12, r13, r14, r15;
    uint64_t rdi, rsi, rbp, rbx, rdx, rax, rcx, rsp, rip, eflags;
    uint16_t cs, gs, fs, ss;
    uint64_t err, trapno, oldmask, cr2, fpstate, reserved[8];
} X64Context;

typedef struct X64Stack {
    uint64_t sp;
    uint32_t flags, pad;
    uint64_t size;
} X64Stack;

typedef struct X64Frame {
    uint64_t restorer;
    uint64_t uc_flags, uc_link;
    X64Stack uc_stack;
    X64Context context;
    uint64_t mask;
    uint8_t info[128];
} X64Frame;
_Static_assert(sizeof(X64Context) == 256, "x86-64 struct sigcontext");
_Static_assert(sizeof(X64Frame) == 440, "x86-64 struct rt_sigframe");
_Static_assert(sizeof(siginfo_t) == 128, "siginfo");

typedef struct KernelAction { uint64_t handler, flags, restorer, mask; } KernelAction;

static int host_action(int signal, const KernelAction *act, KernelAction *old) {
    return syscall(SYS_rt_sigaction, signal, act, old, 8) ? -errno : 0;
}
static uint64_t host_mask(void) {
    uint64_t mask = 0;
    syscall(SYS_rt_sigprocmask, SIG_BLOCK, NULL, &mask, 8);
    return mask;
}
static void set_host_mask(uint64_t mask) {
    syscall(SYS_rt_sigprocmask, SIG_SETMASK, &mask, NULL, 8);
}
static uint64_t block_all(void) {
    uint64_t all = ~UINT64_C(0), old = 0;
    syscall(SYS_rt_sigprocmask, SIG_SETMASK, &all, &old, 8);
    return old;
}

/* A signal recorded here and blocked before its handler ran is the kernel's
 * again, pending, where sigwait, sigpending and signalfd find it. */
static void set_guest_mask(uint64_t next) {
    GuestThread *t = guest_self;
    block_all();
    for (unsigned i = 0; i < t->queued;) {
        const int signal = t->queue[i].si_signo;
        if (!(next & BIT(signal)) ||
            syscall(SYS_rt_tgsigqueueinfo, getpid(), syscall(SYS_gettid), signal, &t->queue[i])) {
            ++i;
            continue;
        }
        memmove(t->queue + i, t->queue + i + 1, (t->queued - i - 1) * sizeof t->queue[0]);
        --t->queued;
    }
    set_host_mask(next);
}

void signals_remasked(void) {
    if (guest_self->queued) set_guest_mask(host_mask());
}

static int synchronous(int signal) {
    return signal == SIGSEGV || signal == SIGBUS || signal == SIGFPE || signal == SIGILL ||
           signal == SIGTRAP;
}

/* skr_guest_syscall(arrived, nr, a...): SYSCALL unless a signal was recorded.
 * From the look at `arrived` to the SVC the handler can still turn it back. */
__asm__(".pushsection .text\n"
        ".p2align 2\n"
        ".global skr_guest_syscall\n.hidden skr_guest_syscall\n"
        ".type skr_guest_syscall, %function\n"
        "skr_guest_syscall:\n"
        "mov x9, x0\nmov x8, x1\n"
        "mov x0, x2\nmov x1, x3\nmov x2, x4\nmov x3, x5\nmov x4, x6\nmov x5, x7\n"
        ".global skr_guest_syscall_check\n.hidden skr_guest_syscall_check\n"
        "skr_guest_syscall_check:\n"
        "ldr w10, [x9]\n"
        "cbnz w10, skr_guest_syscall_abort\n"
        ".global skr_guest_syscall_svc\n.hidden skr_guest_syscall_svc\n"
        "skr_guest_syscall_svc:\n"
        "svc #0\n"
        "ret\n"
        ".global skr_guest_syscall_abort\n.hidden skr_guest_syscall_abort\n"
        "skr_guest_syscall_abort:\n"
        "mov x0, #-513\n"
        "ret\n"
        ".size skr_guest_syscall, . - skr_guest_syscall\n"
        ".popsection\n");
long skr_guest_syscall(const volatile unsigned *arrived, long nr, long a, long b, long c, long d,
                       long e, long f) __attribute__((visibility("hidden")));
extern const char skr_guest_syscall_check[] __attribute__((visibility("hidden")));
extern const char skr_guest_syscall_svc[] __attribute__((visibility("hidden")));
extern const char skr_guest_syscall_abort[] __attribute__((visibility("hidden")));
_Static_assert(GUEST_NOT_STARTED == -513, "the stub's answer");

int64_t signals_syscall(long nr, long a, long b, long c, long d, long e, long f) {
    return skr_guest_syscall(&guest_self->arrived, nr, a, b, c, d, e, f);
}

/* The host handler of every caught signal; it runs with all signals blocked. */
static void record(int signal, siginfo_t *info, void *context) {
    if (info->si_code > 0 && info->si_code != SI_KERNEL && synchronous(signal)) {
        /* A fault of the runtime itself: let it happen again, and kill. */
        const KernelAction fatal = {.handler = X_SIG_DFL};
        host_action(signal, &fatal, NULL);
        return;
    }
    GuestThread *t = guest_self;
    if (!t) return;
    t->arrived = 1;
    ucontext_t *const interrupted = context;
    const uintptr_t pc = (uintptr_t)interrupted->uc_mcontext.pc;
    if (pc >= (uintptr_t)skr_guest_syscall_check && pc <= (uintptr_t)skr_guest_syscall_svc)
        interrupted->uc_mcontext.pc = (uintptr_t)skr_guest_syscall_abort;
    if (signal < 32) /* standard signals do not queue */
        for (unsigned i = 0; i < t->queued; ++i)
            if (t->queue[i].si_signo == signal) return;
    if (t->queued < GUEST_SIGNAL_QUEUE) t->queue[t->queued++] = *info;
}

#ifdef SKR_DIRECT_MEMORY
static const Guest *direct_guest;

/* A translated block's access the host refused: go where the block's own check
 * sends a bad address, and it leaves before the instruction. */
static int direct_fault(const siginfo_t *info, ucontext_t *context) {
    if (info->si_code <= 0 || !direct_guest ||
        (uintptr_t)info->si_addr - (uintptr_t)direct_guest->ram >= GUEST_DIRECT_SPAN)
        return 0;
    const uint32_t *const pc = (const uint32_t *)(uintptr_t)context->uc_mcontext.pc;
    for (int back = 1; back <= 16; ++back) {
        const uint32_t word = pc[-back];
        if ((word & 0xff00001fu) == 0x54000001u && /* b.ne */
            (pc[-back - 1] & 0xfffffc1fu) == SKR_AARCH64_DIRECT_TEST) {
            const int32_t words = (int32_t)(word << 8) >> 13;
            context->uc_mcontext.pc = (uintptr_t)(pc - back + words);
            return 1;
        }
    }
    return 0;
}

/* SIGSEGV and SIGBUS are always caught, whatever the guest asked for them. */
static void direct_record(int signal, siginfo_t *info, void *context) {
    if (direct_fault(info, context)) return;
    const uint64_t handler = direct_guest->action[signal].handler;
    if (handler > X_SIG_IGN) {
        record(signal, info, context);
        return;
    }
    const int fault = info->si_code > 0 && info->si_code != SI_KERNEL;
    if (!fault && handler == X_SIG_IGN) return;
    const KernelAction fatal = {.handler = X_SIG_DFL};
    host_action(signal, &fatal, NULL);
    if (!fault) raise(signal);
}

static int install_direct(int signal) {
    const KernelAction host = {.handler = (uint64_t)(uintptr_t)direct_record,
                               .flags = X_SIGINFO, .mask = ~UINT64_C(0)};
    return host_action(signal, &host, NULL);
}
#endif

static int install(int signal, const GuestAction *action) {
#ifdef SKR_DIRECT_MEMORY
    if (signal == SIGSEGV || signal == SIGBUS) return install_direct(signal);
#endif
    KernelAction host = {.handler = action->handler};
    host.flags = action->flags & (X_NOCLDSTOP | X_NOCLDWAIT);
    if (action->handler > X_SIG_IGN) {
        host.handler = (uint64_t)(uintptr_t)record;
        host.flags |= X_SIGINFO;
        host.mask = ~UINT64_C(0);
    }
    return host_action(signal, &host, NULL);
}

static void count_caught(Guest *g) {
    unsigned n = 0;
    for (int s = 1; s <= 64; ++s) n += g->action[s].handler > X_SIG_IGN;
    g->caught = n;
}

/* What the parent ignored stays ignored, and the program may ask. */
void signals_init(Guest *g) {
    for (int s = 1; s <= 64; ++s) {
        KernelAction host = {0};
        if (!host_action(s, NULL, &host) && host.handler == X_SIG_IGN)
            g->action[s].handler = X_SIG_IGN;
    }
#ifdef SKR_DIRECT_MEMORY
    direct_guest = g;
    if (install_direct(SIGSEGV) || install_direct(SIGBUS)) abort();
#endif
}

/* execve: handlers go back to the default; ignored signals and the mask stay. */
void signals_exec(Guest *g) {
    for (int s = 1; s <= 64; ++s) {
        if (g->action[s].handler > X_SIG_IGN) {
            memset(&g->action[s], 0, sizeof g->action[s]);
            install(s, &g->action[s]);
        }
        g->action[s].flags = g->action[s].mask = 0;
    }
    g->caught = 0;
    guest_self->alt_sp = guest_self->alt_size = 0;
    guest_self->alt_flags = 0;
}

int64_t signals_action(Guest *g, uint64_t signal, uint64_t act, uint64_t old, uint64_t size) {
    if (size != 8 || signal < 1 || signal > 64) return -EINVAL;
    GuestAction next = {0}, *out = NULL;
    if (act) {
        const GuestAction *in = guest_ptr(g, act, sizeof *in, GUEST_R);
        if (!in) return -EFAULT;
        next = *in;
        if (signal == SIGKILL || signal == SIGSTOP) return -EINVAL;
    }
    if (old && !(out = guest_ptr(g, old, sizeof *out, GUEST_W))) return -EFAULT;
    const GuestAction previous = g->action[signal];
    if (act) {
        const int rc = install((int)signal, &next);
        if (rc) return rc;
        next.mask &= ~UNMASKABLE;
        g->action[signal] = next;
        count_caught(g);
    }
    if (out) *out = previous;
    return 0;
}

int64_t signals_altstack(Guest *g, uint64_t next_address, uint64_t old_address) {
    GuestThread *t = guest_self;
    const uint64_t sp = g->state->registers[RSP];
    const int on = t->alt_size && sp > t->alt_sp && sp - t->alt_sp <= t->alt_size;
    X64Stack next = {0}, *out = NULL;
    if (next_address) {
        const X64Stack *in = guest_ptr(g, next_address, sizeof *in, GUEST_R);
        if (!in) return -EFAULT;
        next = *in;
    }
    if (old_address && !(out = guest_ptr(g, old_address, sizeof *out, GUEST_W))) return -EFAULT;
    const X64Stack previous = {
        .sp = t->alt_sp, .size = t->alt_size,
        .flags = !t->alt_size ? X_SS_DISABLE : (on ? X_SS_ONSTACK : 0u) | t->alt_flags};
    if (next_address) {
        if (on) return -EPERM;
        const uint32_t mode = next.flags & ~X_SS_AUTODISARM;
        if (mode != 0 && mode != X_SS_DISABLE && mode != X_SS_ONSTACK) return -EINVAL;
        if (mode == X_SS_DISABLE) {
            t->alt_sp = t->alt_size = 0;
            t->alt_flags = 0;
        } else {
            if (next.size < 2048) return -ENOMEM;
            t->alt_sp = next.sp;
            t->alt_size = next.size;
            t->alt_flags = next.flags & X_SS_AUTODISARM;
        }
    }
    if (out) *out = previous;
    return 0;
}

/* The FXSAVE image of the guest x87 and SSE state, as the frame carries it. */
static void save_fp(const SkrX64SystemState *s, uint8_t image[512]) {
    const int x87 = s->x87.initialized != 0, fx = s->fx.initialized != 0;
    const uint16_t control = x87 ? s->x87.control : 0x037f;
    const uint16_t status = x87 ? s->x87.status : 0;
    const uint16_t tag = x87 ? s->x87.tag : 0xffff;
    const uint32_t mxcsr = fx ? s->fx.mxcsr : 0x1f80, mxcsr_mask = 0xffff;
    memset(image, 0, 512);
    memcpy(image, &control, 2);
    memcpy(image + 2, &status, 2);
    for (unsigned i = 0; i < 8; ++i)
        if (((tag >> (2 * i)) & 3u) != 3u) image[4] |= (uint8_t)(1u << i);
    if (x87) {
        const uint16_t opcode = (uint16_t)(s->x87.ip_selector_opcode >> 16) & 0x7ffu;
        const uint64_t ip = (uint64_t)s->fx.ip_high << 32 | s->x87.ip_offset;
        const uint64_t data = (uint64_t)s->fx.operand_high << 32 | s->x87.operand_offset;
        memcpy(image + 6, &opcode, 2);
        memcpy(image + 8, &ip, 8);
        memcpy(image + 16, &data, 8);
        for (unsigned i = 0; i < 8; ++i)
            memcpy(image + 32 + 16 * i, s->x87.physical_registers[((status >> 11) + i) & 7u], 10);
    }
    memcpy(image + 24, &mxcsr, 4);
    memcpy(image + 28, &mxcsr_mask, 4);
    if (fx) memcpy(image + 160, s->fx.xmm, sizeof s->fx.xmm);
}

static void restore_fp(SkrX64SystemState *s, const uint8_t image[512]) {
    uint16_t control, status, opcode, tag = 0;
    uint64_t ip, data;
    uint32_t mxcsr;
    memcpy(&control, image, 2);
    memcpy(&status, image + 2, 2);
    memcpy(&opcode, image + 6, 2);
    memcpy(&ip, image + 8, 8);
    memcpy(&data, image + 16, 8);
    memcpy(&mxcsr, image + 24, 4);
    control = (uint16_t)((control & 0x1f3fu) | 0x0040u);
    status &= (uint16_t)~0x8080u;
    if (status & ~control & 0x3fu) status |= 0x8080u;
    memset(&s->x87, 0, sizeof s->x87);
    for (unsigned i = 0; i < 8; ++i) {
        const unsigned slot = ((status >> 11) + i) & 7u;
        const uint8_t *v = image + 32 + 16 * i;
        uint64_t mantissa;
        uint16_t exponent;
        memcpy(&mantissa, v, 8);
        memcpy(&exponent, v + 8, 2);
        exponent &= 0x7fff;
        memcpy(s->x87.physical_registers[slot], v, 10);
        unsigned t = 3; /* empty */
        if (image[4] & (1u << slot))
            t = !exponent ? (mantissa ? 2u : 1u) : exponent != 0x7fff && mantissa >> 63 ? 0u : 2u;
        tag |= (uint16_t)(t << (2 * slot));
    }
    s->x87.control = control;
    s->x87.status = status;
    s->x87.tag = tag;
    s->x87.initialized = 1;
    s->x87.ip_selector_opcode = (uint32_t)(opcode & 0x7ffu) << 16;
    s->x87.ip_offset = (uint32_t)ip;
    s->x87.operand_offset = (uint32_t)data;
    s->fx.ip_high = (uint32_t)(ip >> 32);
    s->fx.operand_high = (uint32_t)(data >> 32);
    s->fx.mxcsr = mxcsr & 0xffffu;
    s->fx.initialized = 1;
    memcpy(s->fx.xmm, image + 160, sizeof s->fx.xmm);
}

_Noreturn void signals_die(int signal) {
    const KernelAction fatal = {.handler = X_SIG_DFL};
    host_action(signal, &fatal, NULL);
    /* A core of the runtime is not a core of the program, and writing one
     * takes seconds: the console's systemd-coredump spent 5 s on each. */
    prctl(PR_SET_DUMPABLE, 0);
    set_host_mask(host_mask() & ~BIT(signal));
    syscall(SYS_tgkill, getpid(), syscall(SYS_gettid), signal);
    _exit(128 + signal);
}

/* Enter the handler: the frame records `resume_mask`, and the handler runs with
 * `mask` plus what its action blocks. */
static void enter(Guest *g, int signal, const siginfo_t *info, uint64_t mask,
                  uint64_t resume_mask, uint64_t error, uint64_t vector, uint64_t fault) {
    GuestThread *t = guest_self;
    SkrX64SystemState *s = g->state;
    uint64_t *r = s->registers;
    const GuestAction action = g->action[signal];
    const uint64_t old_sp = r[RSP];
    const int on = t->alt_size && old_sp > t->alt_sp && old_sp - t->alt_sp <= t->alt_size;
    uint64_t sp = old_sp - 128; /* the red zone */
    if ((action.flags & X_ONSTACK) && t->alt_size && !on) sp = t->alt_sp + t->alt_size;
    const uint64_t fp = (sp - 512) & ~UINT64_C(63);
    const uint64_t at = ((fp - sizeof(X64Frame)) & ~UINT64_C(15)) - 8;
    uint8_t *out = guest_ptr(g, at, fp + 512 - at, GUEST_W);
    if (!out || !(action.flags & X_RESTORER)) signals_die(SIGSEGV);

    X64Frame frame = {
        .restorer = action.restorer,
        .uc_stack = {.sp = t->alt_sp, .size = t->alt_size,
                     .flags = !t->alt_size ? X_SS_DISABLE
                                           : (on ? X_SS_ONSTACK : 0u) | t->alt_flags},
        .context = {.r8 = r[R8], .r9 = r[R9], .r10 = r[R10], .r11 = r[R11], .r12 = r[12],
                    .r13 = r[13], .r14 = r[14], .r15 = r[15], .rdi = r[RDI], .rsi = r[RSI],
                    .rbp = r[RBP], .rbx = r[RBX], .rdx = r[RDX], .rax = r[RAX],
                    .rcx = r[RCX], .rsp = old_sp, .rip = s->rip, .eflags = s->rflags,
                    .cs = (uint16_t)s->cs, .ss = (uint16_t)s->ss, .err = error,
                    .trapno = vector, .oldmask = resume_mask, .cr2 = fault, .fpstate = fp},
        .mask = resume_mask};
    memcpy(frame.info, info, sizeof frame.info);
    uint8_t image[512];
    save_fp(s, image);
    memcpy(out + (fp - at), image, sizeof image);
    memcpy(out, &frame, sizeof frame);
    if (t->alt_flags & X_SS_AUTODISARM) {
        t->alt_sp = t->alt_size = 0;
        t->alt_flags = 0;
    }

    r[RDI] = (uint64_t)signal;
    r[RSI] = at + offsetof(X64Frame, info);
    r[RDX] = at + offsetof(X64Frame, uc_flags);
    r[RAX] = 0;
    r[RSP] = at;
    s->rip = action.handler;
    s->rflags &= ~(UINT64_C(0x400) | UINT64_C(0x100) | SKR_X64_INTERRUPT_RFLAGS_RF);
    s->x87.initialized = 0; /* the handler starts with a fresh FPU */
    s->fx.initialized = 0;
    if (action.flags & X_RESETHAND) {
        memset(&g->action[signal], 0, sizeof g->action[signal]);
        install(signal, &g->action[signal]);
        count_caught(g);
    }
    mask |= action.mask;
    if (!(action.flags & X_NODEFER)) mask |= BIT(signal);
    set_guest_mask(mask & ~UNMASKABLE);
}

/* The queued signal to take next under `mask`: the lowest number, oldest first. */
static int next_queued(const GuestThread *t, uint64_t mask) {
    int best = -1;
    for (unsigned i = 0; i < t->queued; ++i) {
        const int signal = t->queue[i].si_signo;
        if (!(mask & BIT(signal)) && (best < 0 || signal < t->queue[best].si_signo))
            best = (int)i;
    }
    return best;
}

int signals_restart(Guest *g) {
    if (!guest_self->queued) return 0;
    const uint64_t mask = block_all();
    const int i = next_queued(guest_self, mask);
    const int restart = i >= 0 && (g->action[guest_self->queue[i].si_signo].flags & X_RESTART);
    set_host_mask(mask);
    return restart;
}

int signals_deliverable(void) {
    if (!guest_self->queued) return 0;
    const uint64_t mask = block_all();
    const int i = next_queued(guest_self, mask);
    set_host_mask(mask);
    return i >= 0;
}

void signals_deliver(Guest *g) {
    GuestThread *t = guest_self;
    for (;;) {
        const uint64_t mask = block_all();
        const int i = next_queued(t, mask);
        siginfo_t info;
        if (i >= 0) {
            info = t->queue[i];
            memmove(t->queue + i, t->queue + i + 1, (t->queued - (unsigned)i - 1) * sizeof info);
            --t->queued;
        }
        set_host_mask(mask);
        if (i < 0) break;
        const int signal = info.si_signo;
        if (g->action[signal].handler == X_SIG_IGN) continue;
        if (g->action[signal].handler == X_SIG_DFL) { /* reset since it was recorded */
            syscall(SYS_tgkill, getpid(), syscall(SYS_gettid), signal);
            continue;
        }
        const uint64_t resume = t->restore_mask ? t->saved_mask : mask;
        t->restore_mask = 0;
        enter(g, signal, &info, mask, resume, 0, 0, 0);
    }
    if (t->restore_mask) { /* the wait ended with nothing to run */
        t->restore_mask = 0;
        set_guest_mask(t->saved_mask);
    }
}

/* A wait under a temporary mask ended with a signal: its handler runs under
 * that mask, and returning from it brings `old` back. */
void signals_after_wait(uint64_t temporary, uint64_t old) {
    set_guest_mask(temporary & ~UNMASKABLE);
    guest_self->saved_mask = old;
    guest_self->restore_mask = 1;
}

int64_t signals_suspend(uint64_t temporary) {
    const uint64_t old = host_mask();
    set_host_mask(~UINT64_C(0));
    /* Recorded before the call, and let through by the new mask: no wait. */
    if (next_queued(guest_self, temporary) < 0) syscall(SYS_rt_sigsuspend, &temporary, 8);
    signals_after_wait(temporary, old);
    return -EINTR;
}

int64_t signals_pending(uint64_t *out) {
    uint64_t set = 0;
    if (syscall(SYS_rt_sigpending, &set, 8)) return -errno;
    const uint64_t mask = block_all();
    for (unsigned i = 0; i < guest_self->queued; ++i)
        set |= BIT(guest_self->queue[i].si_signo) & mask;
    set_host_mask(mask);
    *out = set;
    return 0;
}

int signals_return(Guest *g) {
    SkrX64SystemState *s = g->state;
    uint64_t *r = s->registers;
    const uint64_t at = r[RSP] - 8; /* the handler's ret consumed the restorer */
    const X64Frame *in = guest_ptr(g, at, sizeof *in, GUEST_R);
    if (!in) return 0;
    const X64Frame frame = *in;
    const X64Context *c = &frame.context;
    if (c->fpstate) {
        const uint8_t *image = guest_ptr(g, c->fpstate, 512, GUEST_R);
        if (!image) return 0;
        restore_fp(s, image);
    }
    const uint64_t values[16] = {c->rax, c->rcx, c->rdx, c->rbx, c->rsp, c->rbp, c->rsi, c->rdi,
                                 c->r8, c->r9, c->r10, c->r11, c->r12, c->r13, c->r14, c->r15};
    memcpy(r, values, sizeof values);
    s->rip = c->rip;
    s->rflags = (c->eflags & SKR_X64_SYSTEM_RFLAGS_MASK) |
                SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF;
    s->defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS;
    set_guest_mask(frame.mask & ~UNMASKABLE);
    if (frame.uc_stack.flags & X_SS_AUTODISARM) {
        guest_self->alt_sp = frame.uc_stack.sp;
        guest_self->alt_size = frame.uc_stack.size;
        guest_self->alt_flags = X_SS_AUTODISARM;
    }
    return 1;
}

int signals_fault(Guest *g, SkrX64RunStatus status, const SkrX64RunResult *result) {
    unsigned vector;
    switch (status) {
    case SKR_X64_RUN_INTERRUPT_FAULT: vector = result->interrupt_vector; break;
    case SKR_X64_RUN_PAGE_FAULT: vector = 14; break;
    case SKR_X64_RUN_DIVIDE_FAULT: vector = 0; break;
    case SKR_X64_RUN_MEMORY_FAULT: case SKR_X64_RUN_PRIVILEGE_FAULT: vector = 13; break;
    case SKR_X64_RUN_UNSUPPORTED_GUEST: vector = 6; break;
    default: return SIGSEGV;
    }
    siginfo_t info;
    memset(&info, 0, sizeof info);
    uint64_t error = 0, address = 0;
    switch (vector) {
    case 0: case 16: case 19:
        info.si_signo = SIGFPE;
        info.si_code = vector == 0 ? FPE_INTDIV : FPE_FLTINV;
        info.si_addr = (void *)(uintptr_t)g->state->rip;
        break;
    case 3: /* the frame points past INT3 */
        info.si_signo = SIGTRAP;
        info.si_code = SI_KERNEL;
        g->state->rip += 1;
        break;
    case 6:
        info.si_signo = SIGILL;
        info.si_code = ILL_ILLOPN;
        info.si_addr = (void *)(uintptr_t)g->state->rip;
        break;
    case 14:
        address = result->mmu.linear_address;
        error = result->mmu.page_fault_error;
        info.si_signo = SIGSEGV;
        info.si_code = address < g->size && (g->prot[address >> 12] & GUEST_MAPPED)
                           ? SEGV_ACCERR : SEGV_MAPERR;
        info.si_addr = (void *)(uintptr_t)address;
        break;
    default:
        info.si_signo = SIGSEGV;
        info.si_code = SI_KERNEL;
        break;
    }
    const int signal = info.si_signo;
    const uint64_t mask = host_mask();
    /* Blocked or ignored, a fault still kills. */
    if (g->action[signal].handler <= X_SIG_IGN || (mask & BIT(signal))) return signal;
    enter(g, signal, &info, mask, mask, error, vector, address);
    return 0;
}

/* alarm() has no ARM64 system call. */
int64_t signals_alarm(uint64_t seconds) {
    struct itimerval next = {{0, 0}, {(time_t)(seconds & 0xffffffffu), 0}}, old;
    if (syscall(SYS_setitimer, ITIMER_REAL, &next, &old)) return -errno;
    return old.it_value.tv_sec + (old.it_value.tv_usec != 0);
}
