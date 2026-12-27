/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Signals, compared line by line with a real x86-64: delivery, the frame, what
 * survives a handler, faults, masks, interrupted waits, threads, fork, exec. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { printf("line %d: %s (errno %d)\n", __LINE__, #x, errno); \
    exit(1); } } while (0)

static volatile sig_atomic_t hits, last_signal, last_code, last_value, order[16], orders;
static volatile uint64_t last_address, last_error, handler_sp, last_mask;

static void on(int signal, void (*handler)(int, siginfo_t *, void *), int flags) {
    struct sigaction a = {.sa_sigaction = handler, .sa_flags = SA_SIGINFO | flags};
    CHECK(!sigaction(signal, &a, NULL));
}
static void count(int signal, siginfo_t *info, void *context) {
    ++hits;
    last_signal = signal;
    last_code = info->si_code;
    last_value = info->si_value.sival_int;
    if (orders < 16) order[orders++] = signal * 100 + (last_value & 99);
    sigset_t now;
    sigprocmask(SIG_BLOCK, NULL, &now);
    uint64_t m = 0;
    for (int s = 1; s < 32; ++s) m |= (uint64_t)!!sigismember(&now, s) << s;
    last_mask = m;
    handler_sp = (uint64_t)__builtin_frame_address(0);
    (void)context;
}

/* The handler wrecks the FPU and SSE state; the interrupted code must not see it. */
static void wreck(int signal, siginfo_t *info, void *context) {
    (void)signal; (void)info; (void)context;
    unsigned csr = 0x1f80 | 0x6000;
    __asm__ volatile("ldmxcsr %0; pxor %%xmm0, %%xmm0; pxor %%xmm7, %%xmm7; pxor %%xmm15, %%xmm15;"
                     "fninit; fldz; fldz" :: "m"(csr));
    ++hits;
}

static void registers_survive(void) {
    on(SIGUSR1, wreck, 0);
    uint64_t in[3] = {0x1111222233334444ull, 0x5555666677778888ull, 0x9999aaaabbbbccccull};
    uint64_t out[3], gp[4];
    unsigned csr = 0x3f80, after = 0, cw = 0x0c7f;
    double x87_in = 1234.5, x87_out = 0;
    const long pid = getpid(), tid = syscall(SYS_gettid);
    register long r12 __asm__("r12") = 0x1212, r15 __asm__("r15") = 0x1515;
    long result;
    __asm__ volatile(
        "ldmxcsr %[csr]; fldcw %[cw]; fldl %[x87]; movq %[a], %%xmm0; movq %[b], %%xmm7; movq %[c], %%xmm15;"
        "mov $0x1313, %%r13d; mov $0x1414, %%r14d; stc; syscall;"
        "setc %%cl; movzbl %%cl, %%ecx; mov %%rcx, %[g3];"
        "movq %%xmm0, %[oa]; movq %%xmm7, %[ob]; movq %%xmm15, %[oc]; stmxcsr %[after];"
        "fstpl %[x87out]; mov %%r13, %[g0]; mov %%r14, %[g1]; lea (%%r12,%%r15), %%rcx; mov %%rcx, %[g2];"
        : "=a"(result), [oa] "=m"(out[0]), [ob] "=m"(out[1]), [oc] "=m"(out[2]), [after] "=m"(after),
          [g0] "=m"(gp[0]), [g1] "=m"(gp[1]), [g2] "=m"(gp[2]), [g3] "=m"(gp[3]),
          [x87out] "=m"(x87_out)
        : "a"(SYS_tgkill), "D"(pid), "S"(tid), "d"(SIGUSR1), [a] "m"(in[0]), [b] "m"(in[1]),
          [c] "m"(in[2]), [csr] "m"(csr), [cw] "m"(cw), [x87] "m"(x87_in), "r"(r12), "r"(r15)
        : "rcx", "r11", "r13", "r14", "xmm0", "xmm7", "xmm15", "memory", "cc");
    unsigned normal = 0x1f80, ncw = 0x037f;
    __asm__ volatile("ldmxcsr %0; fldcw %1" :: "m"(normal), "m"(ncw));
    printf("survive: result=%ld hits=%d xmm=%d%d%d mxcsr=%#x x87=%.1f r13=%#llx r14=%#llx sum=%#llx\n",
           result, hits, out[0] == in[0], out[1] == in[1], out[2] == in[2], after, x87_out,
           (unsigned long long)gp[0], (unsigned long long)gp[1], (unsigned long long)gp[2]);
}

/* A timer interrupts a long computation many times; the result must not care. */
static uint64_t mix(uint64_t rounds) {
    uint64_t a = 1, b = 2, c = 3, d = 4;
    double f = 1.0;
    for (uint64_t i = 0; i < rounds; ++i) {
        a += b ^ (i << 7);
        b = (b << 13 | b >> 51) + c;
        c ^= a * 0x9e3779b97f4a7c15ull;
        d += (a < c) + (b > d);
        if (!(i & 1023)) f = f * 1.0000001 + (double)(a & 255);
    }
    return a ^ b ^ c ^ d ^ (uint64_t)f;
}
static void interrupted_computation(void) {
    static volatile uint64_t rounds = 3000000; /* or the calls fold into one */
    const uint64_t calm = mix(rounds);
    hits = 0;
    on(SIGALRM, wreck, SA_RESTART);
    const struct itimerval every = {{0, 1000}, {0, 1000}}, off = {{0, 0}, {0, 0}};
    CHECK(!setitimer(ITIMER_REAL, &every, NULL));
    int same = 1;
    for (int n = 0; n < 200 && (n < 4 || hits < 20); ++n) same &= mix(rounds) == calm;
    CHECK(!setitimer(ITIMER_REAL, &off, NULL));
    printf("async: same=%d interrupted=%d\n", same, hits >= 20);
}

static sigjmp_buf back;
static char *page;
static void repair(int signal, siginfo_t *info, void *context) {
    ucontext_t *u = context;
    ++hits;
    last_signal = signal;
    last_code = info->si_code;
    last_address = (uint64_t)info->si_addr;
    last_error = (uint64_t)u->uc_mcontext.gregs[REG_ERR];
    CHECK(!mprotect(page, 4096, PROT_READ | PROT_WRITE));
}
static void jump(int signal, siginfo_t *info, void *context) {
    (void)context;
    last_signal = signal;
    last_code = info->si_code;
    last_address = (uint64_t)info->si_addr;
    handler_sp = (uint64_t)__builtin_frame_address(0);
    siglongjmp(back, 1);
}
static void skip(int signal, siginfo_t *info, void *context) {
    ucontext_t *u = context;
    last_signal = signal;
    last_code = info->si_code;
    ++hits;
    if (signal != SIGTRAP) u->uc_mcontext.gregs[REG_RIP] += 2; /* div ecx, ud2 */
    u->uc_mcontext.gregs[REG_RBX] = 0x600d;
}

static void faults(void) {
    page = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(page != MAP_FAILED);
    on(SIGSEGV, repair, 0);
    hits = 0;
    CHECK(!*(volatile char *)(page + 100)); /* present before the fault */
    *(volatile char *)(page + 100) = 7; /* read-only: fault, repair, retry */
    printf("repair: hits=%d code=%d offset=%ld error=%lu value=%d\n", hits, last_code,
           (long)(last_address - (uint64_t)page), (unsigned long)last_error, page[100]);
    CHECK(!mprotect(page, 4096, PROT_NONE));
    hits = 0;
    const int got = *(volatile char *)(page + 100);
    printf("none: hits=%d code=%d error=%lu value=%d\n", hits, last_code,
           (unsigned long)last_error, got);
    CHECK(!munmap(page, 4096));
    on(SIGSEGV, jump, 0);
    if (!sigsetjmp(back, 1)) { *(volatile int *)page = 1; CHECK(0); }
    printf("unmapped: signal=%d code=%d offset=%ld\n", last_signal, last_code,
           (long)(last_address - (uint64_t)page));
    if (!sigsetjmp(back, 1)) { ((void (*)(void))(uintptr_t)0x10)(); CHECK(0); }
    printf("jump: signal=%d code=%d address=%#llx\n", last_signal, last_code,
           (unsigned long long)last_address);
    if (!sigsetjmp(back, 1)) { *(volatile int *)0x8000000000000000ull = 1; CHECK(0); }
    printf("noncanonical: signal=%d code=%d\n", last_signal, last_code);

    on(SIGFPE, skip, 0);
    on(SIGILL, skip, 0);
    on(SIGTRAP, skip, 0);
    static const char *const names[] = {"divide", "ud2", "int3"};
    for (int k = 0; k < 3; ++k) {
        uint64_t mark = 0;
        hits = 0;
        if (k == 0)
            __asm__ volatile("xor %%edx, %%edx; mov $5, %%eax; xor %%ecx, %%ecx; div %%ecx"
                             : "=b"(mark) :: "rax", "rcx", "rdx", "cc");
        else if (k == 1) __asm__ volatile("ud2" : "=b"(mark));
        else __asm__ volatile("int3" : "=b"(mark));
        printf("%s: hits=%d signal=%d code=%d rbx=%#llx\n", names[k], hits, last_signal, last_code,
               (unsigned long long)mark);
    }
}

static volatile int depth_sink, depth_limit = 1 << 30;
static int recurse(int n) {
    if (n >= depth_limit) return 0;
    volatile char big[4096];
    big[0] = (char)n;
    depth_sink = big[0];
    return recurse(n + 1) + big[0];
}
static void alternate_stack(void) {
    static char alt[65536];
    stack_t s = {.ss_sp = alt, .ss_size = sizeof alt}, old;
    CHECK(!sigaltstack(&s, &old));
    printf("altstack: previous disabled=%d\n", !!(old.ss_flags & SS_DISABLE));
    on(SIGSEGV, jump, SA_ONSTACK);
    if (!sigsetjmp(back, 1)) recurse(0);
    printf("overflow: signal=%d on the alternate stack=%d\n", last_signal,
           handler_sp > (uint64_t)alt && handler_sp < (uint64_t)alt + sizeof alt);
    on(SIGUSR1, count, SA_ONSTACK);
    hits = 0;
    raise(SIGUSR1);
    CHECK(!sigaltstack(NULL, &old));
    printf("on stack: %d flags after=%d\n",
           handler_sp > (uint64_t)alt && handler_sp < (uint64_t)alt + sizeof alt, old.ss_flags);
}

static void nest(int signal, siginfo_t *info, void *context) {
    (void)info; (void)context;
    static int depth;
    ++depth;
    if (++hits < 3) raise(signal);
    if (orders < 16) order[orders++] = depth;
    --depth;
}
static void masks(void) {
    sigset_t block, pending, old;
    on(SIGUSR1, count, 0);
    on(SIGUSR2, count, 0);
    sigemptyset(&block);
    sigaddset(&block, SIGUSR1);
    CHECK(!sigprocmask(SIG_BLOCK, &block, &old));
    hits = 0;
    raise(SIGUSR1);
    CHECK(!sigpending(&pending));
    printf("blocked: hits=%d pending=%d\n", hits, sigismember(&pending, SIGUSR1));
    CHECK(!sigprocmask(SIG_UNBLOCK, &block, NULL));
    printf("unblocked: hits=%d signal=%d code=%d mask-in-handler=%#llx\n", hits, last_signal,
           last_code, (unsigned long long)last_mask);

    on(SIGUSR1, nest, 0);
    hits = orders = 0;
    raise(SIGUSR1);
    printf("deferred: hits=%d order=%d,%d,%d\n", hits, order[0], order[1], order[2]);
    on(SIGUSR1, nest, SA_NODEFER);
    hits = orders = 0;
    raise(SIGUSR1);
    printf("nested: hits=%d order=%d,%d,%d\n", hits, order[0], order[1], order[2]);

    on(SIGUSR1, count, SA_RESETHAND);
    raise(SIGUSR1);
    struct sigaction now;
    CHECK(!sigaction(SIGUSR1, NULL, &now));
    printf("resethand: default=%d\n", now.sa_handler == SIG_DFL);
    signal(SIGUSR1, SIG_IGN);
    hits = 0;
    raise(SIGUSR1);
    printf("ignored: hits=%d\n", hits);

    /* Real-time signals queue, with their values, lowest number first. */
    const int rt = SIGRTMIN + 3;
    on(rt, count, 0);
    on(rt + 1, count, 0);
    sigemptyset(&block);
    sigaddset(&block, rt);
    sigaddset(&block, rt + 1);
    sigprocmask(SIG_BLOCK, &block, NULL);
    for (int i = 0; i < 3; ++i) CHECK(!sigqueue(getpid(), rt + (i == 0), (union sigval){.sival_int = i + 1}));
    hits = orders = 0;
    sigprocmask(SIG_UNBLOCK, &block, NULL);
    /* Each handler was entered over the previous one: the last runs first. */
    printf("queued: hits=%d code=%d order=%d,%d,%d\n", hits, last_code, order[0] - rt * 100,
           order[1] - rt * 100, order[2] - rt * 100);
}

static int pipes[2];
static void feed(int signal, siginfo_t *info, void *context) {
    (void)signal; (void)info; (void)context;
    ++hits;
    CHECK(write(pipes[1], "x", 1) == 1);
}
static void alarm_in(long microseconds) {
    const struct itimerval t = {{0, 0}, {0, microseconds}};
    CHECK(!setitimer(ITIMER_REAL, &t, NULL));
}
/* The result first: errno and the buffer are only meaningful after the call. */
static void report(const char *what, long result) {
    const int error = errno;
    printf("%s: %ld eintr=%d hits=%d\n", what, result, result < 0 && error == EINTR, hits);
    hits = 0;
}
static void waits(void) {
    char c = 0;
    CHECK(!pipe(pipes));
    on(SIGALRM, count, 0);
    hits = 0;
    alarm_in(30000);
    report("read", read(pipes[0], &c, 1));
    on(SIGALRM, feed, SA_RESTART);
    alarm_in(30000);
    report("restarted read", read(pipes[0], &c, 1));
    printf("byte: %c\n", c);
    alarm_in(30000);
    struct pollfd p = {.fd = pipes[0], .events = POLLIN};
    report("poll", poll(&p, 1, -1)); /* never restarted */
    CHECK(read(pipes[0], &c, 1) == 1);
    on(SIGALRM, count, SA_RESTART);
    alarm_in(30000);
    struct timespec want = {5, 0}, left = {0, 0};
    report("sleep", nanosleep(&want, &left));
    printf("left: %d\n", left.tv_sec == 4);
    alarm_in(30000);
    report("pause", pause());
    on(SIGALRM, count, 0);
    alarm_in(30000);
    fd_set set;
    FD_ZERO(&set);
    FD_SET(pipes[0], &set);
    report("select", select(pipes[0] + 1, &set, NULL, NULL, NULL));

    sigset_t block, old, pending;
    sigemptyset(&block);
    sigaddset(&block, SIGALRM);
    sigprocmask(SIG_BLOCK, &block, &old);
    hits = 0;
    alarm_in(30000);
    report("sigsuspend", sigsuspend(&old));
    CHECK(!sigprocmask(SIG_BLOCK, NULL, &pending));
    printf("blocked again: %d\n", sigismember(&pending, SIGALRM));
    raise(SIGALRM); /* already pending when the wait starts */
    hits = 0;
    report("ppoll", ppoll(&p, 1, NULL, &old));
    raise(SIGALRM);
    const int ep = epoll_create1(0);
    struct epoll_event event = {.events = EPOLLIN};
    CHECK(ep >= 0 && !epoll_ctl(ep, EPOLL_CTL_ADD, pipes[0], &event));
    report("epoll_pwait", epoll_pwait(ep, &event, 1, -1, &old));
    raise(SIGALRM);
    report("pselect", pselect(0, NULL, NULL, NULL, NULL, &old));
    raise(SIGALRM);
    int taken = 0;
    CHECK(!sigwait(&block, &taken));
    printf("sigwait: %d hits=%d\n", taken == SIGALRM, hits);
    sigprocmask(SIG_SETMASK, &old, NULL);
    hits = 0;
    CHECK(!alarm(1));
    pause();
    printf("alarm: hits=%d left=%u\n", hits, alarm(0));
}

static volatile pid_t handled_in;
static void who(int signal, siginfo_t *info, void *context) {
    (void)signal; (void)info; (void)context;
    handled_in = (pid_t)syscall(SYS_gettid);
}
static volatile int ready, stop;
static pid_t worker_tid;
static void *spin(void *argument) {
    (void)argument;
    worker_tid = (pid_t)syscall(SYS_gettid);
    __atomic_store_n(&ready, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&stop, __ATOMIC_ACQUIRE)) {}
    return NULL;
}
static void *sleeper(void *argument) {
    (void)argument;
    for (;;) pause();
    return NULL;
}
static void threads(void) {
    on(SIGUSR2, who, 0);
    pthread_t t;
    CHECK(!pthread_create(&t, NULL, spin, NULL));
    while (!__atomic_load_n(&ready, __ATOMIC_ACQUIRE)) sched_yield();
    CHECK(!pthread_kill(t, SIGUSR2));
    while (!handled_in) sched_yield();
    printf("thread kill: right thread=%d\n", handled_in == worker_tid);
    __atomic_store_n(&stop, 1, __ATOMIC_RELEASE);
    CHECK(!pthread_join(t, NULL));
    void *result = NULL;
    CHECK(!pthread_create(&t, NULL, sleeper, NULL));
    usleep(20000);
    CHECK(!pthread_cancel(t) && !pthread_join(t, &result));
    printf("cancel: %d\n", result == PTHREAD_CANCELED);
}

static volatile uintptr_t small_address = 8;
static void processes(const char *self) {
    sigset_t block, old;
    on(SIGUSR1, count, 0);
    sigemptyset(&block);
    sigaddset(&block, SIGUSR1);
    sigprocmask(SIG_BLOCK, &block, &old);
    hits = 0;
    fflush(stdout);
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) {
        kill(getppid(), SIGUSR1);
        _exit(3);
    }
    while (!hits) sigsuspend(&old);
    int status = 0;
    while (waitpid(child, &status, 0) < 0) CHECK(errno == EINTR);
    printf("child signalled: hits=%d code=%d exit=%d\n", hits, last_code, WEXITSTATUS(status));
    sigprocmask(SIG_SETMASK, &old, NULL);

    for (int k = 0; k < 4; ++k) {
        fflush(stdout);
        child = fork();
        CHECK(child >= 0);
        if (!child) {
            signal(SIGSEGV, SIG_DFL);
            signal(SIGFPE, k == 3 ? SIG_IGN : SIG_DFL);
            signal(SIGTERM, SIG_DFL);
            if (k == 0) *(volatile int *)small_address = 1;
            if (k == 2) raise(SIGTERM);
            volatile int zero = 0;
            _exit(100 / zero);
        }
        CHECK(waitpid(child, &status, 0) == child);
        printf("dies %d: signalled=%d signal=%d\n", k, WIFSIGNALED(status), WTERMSIG(status));
    }

    on(SIGUSR1, count, 0);
    signal(SIGUSR2, SIG_IGN);
    fflush(stdout);
    execl(self, self, "after-exec", NULL);
    CHECK(0);
}

int main(int argc, char **argv) {
    if (argc > 1) {
        struct sigaction a, b;
        sigaction(SIGUSR1, NULL, &a);
        sigaction(SIGUSR2, NULL, &b);
        printf("after exec: usr1 default=%d usr2 ignored=%d\n", a.sa_handler == SIG_DFL,
               b.sa_handler == SIG_IGN);
        return 0;
    }
    registers_survive();
    interrupted_computation();
    faults();
    alternate_stack();
    masks();
    waits();
    threads();
    processes(argv[0]);
    return 1;
}
