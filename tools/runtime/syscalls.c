/* SPDX-License-Identifier: GPL-3.0-or-later */
/* x86-64 Linux system calls on an ARM64 Linux kernel. Calls whose arguments
 * mean the same thing on both are forwarded; the rest are converted. A call
 * that is not implemented returns -ENOSYS and is reported once. */
#include "guest.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

enum { RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11 };

#define HOST(...) host_result(syscall(__VA_ARGS__))
static int64_t host_result(long r) { return r == -1 ? -errno : r; }
/* A call that may sleep: see signals_syscall. It returns -errno itself. */
#define BLOCKING_SIX(nr, a, b, c, d, e, f, ...) \
    signals_syscall((long)(nr), (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), (long)(f))
#define BLOCKING(...) BLOCKING_SIX(__VA_ARGS__, 0, 0, 0, 0, 0, 0)

/* A guest buffer the kernel reads or writes. Guest memory is one host block,
 * so a checked range is directly usable. */
#define IN(address, length) guest_ptr(g, (address), (length), GUEST_R)
#define OUT(address, length) guest_ptr(g, (address), (length), GUEST_W)
#define NEED(pointer) do { if (!(pointer)) return -EFAULT; } while (0)
#define NEED_OPTIONAL(address, pointer) do { if ((address) && !(pointer)) return -EFAULT; } while (0)

/* The generic ARM64 and the x86-64 values differ for these four. */
static int open_flags_in(uint64_t f) {
    int r = (int)(f & ~UINT64_C(0740000));
    if (f & 040000) r |= O_DIRECT;
    if (f & 0200000) r |= O_DIRECTORY;
    if (f & 0400000) r |= O_NOFOLLOW;
    return r;
}
static uint64_t open_flags_out(int f) {
    uint64_t r = (uint64_t)f & ~(uint64_t)(O_DIRECT | O_DIRECTORY | O_NOFOLLOW | 0400000);
    if (f & O_DIRECT) r |= 040000;
    if (f & O_DIRECTORY) r |= 0200000;
    if (f & O_NOFOLLOW) r |= 0400000;
    return r;
}

typedef struct X64Stat {
    uint64_t dev, ino, nlink;
    uint32_t mode, uid, gid, pad0;
    uint64_t rdev;
    int64_t size, blksize, blocks;
    uint64_t atime, atime_ns, mtime, mtime_ns, ctime, ctime_ns;
    int64_t unused[3];
} X64Stat;
_Static_assert(sizeof(X64Stat) == 144, "x86-64 struct stat");

static int64_t put_stat(Guest *g, uint64_t address, const struct stat *s) {
    X64Stat *out = OUT(address, sizeof *out);
    NEED(out);
    const X64Stat v = {.dev = s->st_dev, .ino = s->st_ino, .nlink = s->st_nlink,
        .mode = s->st_mode, .uid = s->st_uid, .gid = s->st_gid, .rdev = s->st_rdev,
        .size = s->st_size, .blksize = s->st_blksize, .blocks = s->st_blocks,
        .atime = (uint64_t)s->st_atim.tv_sec, .atime_ns = (uint64_t)s->st_atim.tv_nsec,
        .mtime = (uint64_t)s->st_mtim.tv_sec, .mtime_ns = (uint64_t)s->st_mtim.tv_nsec,
        .ctime = (uint64_t)s->st_ctim.tv_sec, .ctime_ns = (uint64_t)s->st_ctim.tv_nsec};
    memcpy(out, &v, sizeof v);
    return 0;
}

static const char *path_at(Guest *g, uint64_t address, char *buffer, size_t size) {
    const char *p = guest_string(g, address);
    return p ? guest_path(g, p, buffer, size) : NULL;
}

/* x86-64 packs struct epoll_event; ARM64 does not. */
typedef struct __attribute__((packed)) X64EpollEvent { uint32_t events; uint64_t data; } X64EpollEvent;

static int64_t sys_mmap(Guest *g, uint64_t address, uint64_t length, uint64_t prot,
                        uint64_t flags, int fd, uint64_t offset) {
    if (!length || (offset & (GUEST_PAGE - 1))) return -EINVAL;
    if (length > g->size) return -ENOMEM;
    length = (length + GUEST_PAGE - 1) & ~(GUEST_PAGE - 1);
    const int fixed = !!(flags & (MAP_FIXED | 0x100000 /* NOREPLACE */));
    if (fixed) {
        if (address & (GUEST_PAGE - 1)) return -EINVAL;
        if (address < 0x10000 || address >= g->size || length > g->size - address) return -ENOMEM;
        if ((flags & 0x100000) && !guest_range_free(g, address, length)) return -EEXIST;
    } else {
        address &= ~(GUEST_PAGE - 1);
        if (address < 0x10000 || !guest_range_free(g, address, length))
            address = guest_find(g, length);
        if (!address) return -ENOMEM;
    }
    int host_flags = MAP_FIXED | (flags & MAP_SHARED ? MAP_SHARED : MAP_PRIVATE) |
                     (flags & MAP_ANONYMOUS ? MAP_ANONYMOUS : 0) | MAP_NORESERVE;
    /* The host never executes guest memory; the translator only reads it. */
    int host_prot = PROT_READ | PROT_WRITE;
    if (!(flags & MAP_ANONYMOUS) && (flags & MAP_SHARED) && !(prot & PROT_WRITE))
        host_prot = PROT_READ;
    if (mmap(g->ram + address, length, host_prot, host_flags,
             flags & MAP_ANONYMOUS ? -1 : fd, (off_t)offset) == MAP_FAILED) {
        return -errno;
    }
    guest_set_prot(g, address, length, GUEST_MAPPED | (unsigned)(prot & 7) |
                                           (flags & MAP_SHARED ? GUEST_SHARED : 0));
    return (int64_t)address;
}

static int64_t sys_munmap(Guest *g, uint64_t address, uint64_t length) {
    if ((address & (GUEST_PAGE - 1)) || !length || length > g->size) return -EINVAL;
    length = (length + GUEST_PAGE - 1) & ~(GUEST_PAGE - 1);
    if (address >= g->size || length > g->size - address) return -EINVAL;
    if (mmap(g->ram + address, length, PROT_READ | PROT_WRITE,
             MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0) == MAP_FAILED)
        return -errno;
    guest_set_prot(g, address, length, 0);
    return 0;
}

static int64_t sys_mprotect(Guest *g, uint64_t address, uint64_t length, uint64_t prot) {
    if (address & (GUEST_PAGE - 1)) return -EINVAL;
    if (!length) return 0;
    if (length > g->size) return -ENOMEM;
    length = (length + GUEST_PAGE - 1) & ~(GUEST_PAGE - 1);
    if (address >= g->size || length > g->size - address) return -ENOMEM;
    for (uint64_t a = address; a < address + length; a += GUEST_PAGE)
        if (!g->prot[a >> 12]) return -ENOMEM;
    for (uint64_t a = address; a < address + length; a += GUEST_PAGE)
        guest_set_prot(g, a, GUEST_PAGE,
                       GUEST_MAPPED | (unsigned)(prot & 7) | (g->prot[a >> 12] & GUEST_SHARED));
    return 0;
}

static int64_t sys_mremap(Guest *g, uint64_t old, uint64_t old_length, uint64_t length,
                          uint64_t flags) {
    if ((old & (GUEST_PAGE - 1)) || !old_length || !length || old_length > g->size ||
        length > g->size || (flags & ~UINT64_C(1) /* MAYMOVE */)) return -EINVAL;
    old_length = (old_length + GUEST_PAGE - 1) & ~(GUEST_PAGE - 1);
    length = (length + GUEST_PAGE - 1) & ~(GUEST_PAGE - 1);
    if (old >= g->size || old_length > g->size - old || !g->prot[old >> 12]) return -EFAULT;
    const unsigned prot = g->prot[old >> 12];
    if (length <= old_length) {
        if (length < old_length) sys_munmap(g, old + length, old_length - length);
        return (int64_t)old;
    }
    if (guest_range_free(g, old + old_length, length - old_length)) {
        guest_set_prot(g, old + old_length, length - old_length, prot);
        return (int64_t)old;
    }
    if (!(flags & 1)) return -ENOMEM;
    const uint64_t moved = guest_find(g, length);
    if (!moved) return -ENOMEM;
#ifdef SKR_DIRECT_MEMORY
    /* mremap takes one host mapping, and differing page rights split it. */
    if (mprotect(g->ram + old, old_length, PROT_READ | PROT_WRITE))
        (void)mprotect(g->ram + old, old_length, PROT_READ);
#endif
    /* The host moves the pages, so file mappings stay file mappings. */
    if (mremap(g->ram + old, old_length, old_length, MREMAP_MAYMOVE | MREMAP_FIXED,
               g->ram + moved) == MAP_FAILED) return -errno;
    if (mmap(g->ram + old, old_length, PROT_READ | PROT_WRITE,
             MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0) == MAP_FAILED)
        abort();
    guest_set_prot(g, old, old_length, 0);
    guest_set_prot(g, moved, length, prot);
    return (int64_t)moved;
}

static int64_t sys_brk(Guest *g, uint64_t address) {
    if (address >= g->brk_base && address <= g->brk_limit) {
        const uint64_t old = (g->brk_end + GUEST_PAGE - 1) & ~(GUEST_PAGE - 1);
        const uint64_t new = (address + GUEST_PAGE - 1) & ~(GUEST_PAGE - 1);
        if (new > old) guest_set_prot(g, old, new - old, GUEST_MAPPED | GUEST_R | GUEST_W);
        else if (new < old) sys_munmap(g, new, old - new);
        g->brk_end = address;
    }
    return (int64_t)g->brk_end;
}

static int64_t sys_ioctl(Guest *g, int fd, uint64_t request, uint64_t argument) {
    size_t size = 0;
    int write = 1;
    switch (request) { /* asm-generic numbers, shared by both architectures */
    case TCGETS: size = 36; break;
    case TCSETS: case TCSETSW: case TCSETSF: size = 36; write = 0; break;
    case TIOCGWINSZ: size = 8; break;
    case TIOCSWINSZ: size = 8; write = 0; break;
    case TIOCGPGRP: size = 4; break;
    case TIOCSPGRP: case FIONBIO: size = 4; write = 0; break;
    case FIONREAD: size = 4; break;
    case FIOCLEX: case FIONCLEX: case TIOCSCTTY: case TIOCNOTTY:
        return HOST(SYS_ioctl, fd, request, argument);
    default: return -ENOTTY;
    }
    void *p = write ? OUT(argument, size) : IN(argument, size);
    NEED(p);
    return HOST(SYS_ioctl, fd, request, p);
}

/* struct iovec has the same layout; the bases are guest addresses. */
static int get_iov(Guest *g, uint64_t address, uint64_t count, unsigned need,
                   struct iovec *out) {
    if (count > 1024) return -EINVAL;
    const struct iovec *in = IN(address, count * sizeof *in);
    if (count && !in) return -EFAULT;
    for (uint64_t i = 0; i < count; ++i) {
        out[i].iov_len = in[i].iov_len;
        out[i].iov_base = guest_ptr(g, (uint64_t)(uintptr_t)in[i].iov_base, in[i].iov_len, need);
        if (in[i].iov_len && !out[i].iov_base) return -EFAULT;
    }
    return 0;
}

static int64_t sys_msg(Guest *g, int fd, uint64_t address, int flags, int send) {
    struct msghdr *in = guest_ptr(g, address, sizeof *in, send ? GUEST_R : GUEST_R | GUEST_W);
    NEED(in);
    struct msghdr m = *in;
    struct iovec iov[1024];
    const int rc = get_iov(g, (uint64_t)(uintptr_t)m.msg_iov, m.msg_iovlen,
                           send ? GUEST_R : GUEST_W, iov);
    if (rc) return rc;
    m.msg_iov = iov;
    const unsigned need = send ? GUEST_R : GUEST_W;
    if (m.msg_name) NEED(m.msg_name = guest_ptr(g, (uint64_t)(uintptr_t)m.msg_name,
                                                  m.msg_namelen, need));
    if (m.msg_control) NEED(m.msg_control = guest_ptr(g, (uint64_t)(uintptr_t)m.msg_control,
                                                        m.msg_controllen, need));
    const int64_t n = BLOCKING(send ? SYS_sendmsg : SYS_recvmsg, fd, &m, flags);
    if (!send && n >= 0) {
        in->msg_namelen = m.msg_namelen;
        in->msg_controllen = m.msg_controllen;
        in->msg_flags = m.msg_flags;
    }
    return n;
}

/* fork and vfork become a host fork: guest memory is private to each copy. */
static int64_t sys_fork(Guest *g, uint64_t flags, uint64_t stack, uint64_t parent_tid,
                        uint64_t child_tid, uint64_t tls) {
    enum { VM = 0x100, VFORK = 0x4000, THREAD = 0x10000, SETTLS = 0x80000,
           PARENT_SETTID = 0x100000, CHILD_CLEARTID = 0x200000, CHILD_SETTID = 0x1000000 };
    if (flags & THREAD)
        return flags & VM ? guest_thread_create(g, flags, stack, parent_tid, child_tid, tls)
                          : -EINVAL;
    if ((flags & VM) && !(flags & VFORK)) return -ENOSYS;
    int *parent = NULL, *child = NULL;
    if (flags & PARENT_SETTID) NEED(parent = OUT(parent_tid, 4));
    if (flags & CHILD_SETTID) NEED(child = OUT(child_tid, 4));
    fflush(NULL);
    const pid_t pid = fork();
    if (pid < 0) return -errno;
    if (!pid) {
        guest_forked(g);
        if (stack) g->state->registers[RSP] = stack;
        if (flags & SETTLS) g->state->segment_bases.fs = tls;
        if (child) *child = getpid();
    } else if (parent) {
        *parent = pid;
    }
    return pid;
}

/* Copy a NULL-terminated vector of guest strings to the host heap. */
static int copy_vector(Guest *g, uint64_t address, char ***out) {
    size_t n = 0;
    for (;; ++n) {
        const uint64_t *p = IN(address + n * 8, 8);
        if (!p) return -EFAULT;
        if (!*p) break;
        if (n > 100000) return -E2BIG;
    }
    char **v = calloc(n + 1, sizeof *v);
    if (!v) return -ENOMEM;
    for (size_t i = 0; i < n; ++i) {
        const char *s = guest_string(g, *(const uint64_t *)(g->ram + address + i * 8));
        if (!s || !(v[i] = strdup(s))) return -EFAULT;
    }
    *out = v;
    return 0;
}

static void free_vector(char **v) {
    for (size_t i = 0; v && v[i]; ++i) free(v[i]);
    free(v);
}

/* An x86-64 image replaces the guest; anything else the host executes itself,
 * which is how a guest program starts a native ARM64 one. */
static int64_t sys_execve(Guest *g, uint64_t path_address, uint64_t argv_address,
                          uint64_t envp_address) {
    char buffer[4096], name[4096];
    const char *raw = guest_string(g, path_address);
    NEED(raw);
    snprintf(name, sizeof name, "%s", raw);
    const char *host = guest_path(g, name, buffer, sizeof buffer);
    if (access(host, X_OK)) return -errno;
    char **argv = NULL, **envp = NULL;
    int rc = copy_vector(g, argv_address, &argv);
    if (!rc) rc = copy_vector(g, envp_address, &envp);
    if (rc) goto done;

    unsigned char head[256] = {0};
    const int fd = open(host, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { rc = -errno; goto done; }
    const ssize_t got = read(fd, head, sizeof head - 1);
    close(fd);
    if (got >= 2 && head[0] == '#' && head[1] == '!') {
        char *line = (char *)head + 2;
        line[strcspn(line, "\n")] = 0;
        line += strspn(line, " \t");
        char *argument = line + strcspn(line, " \t");
        if (*argument) *argument++ = 0, argument += strspn(argument, " \t");
        size_t n = 0;
        while (argv[n]) ++n;
        char **v = calloc(n + 4, sizeof *v);
        if (!v) { rc = -ENOMEM; goto done; }
        size_t k = 0;
        v[k++] = strdup(line);
        if (*argument) v[k++] = strdup(argument);
        v[k++] = strdup(name);
        for (size_t j = 1; j < n; ++j) v[k++] = strdup(argv[j]);
        free_vector(argv);
        argv = v;
        snprintf(name, sizeof name, "%s", v[0]);
        host = guest_path(g, name, buffer, sizeof buffer);
        head[0] = 0;
        const int interpreter = open(host, O_RDONLY | O_CLOEXEC);
        if (interpreter < 0) { rc = -errno; goto done; }
        if (read(interpreter, head, 64) < 20) head[0] = 0;
        close(interpreter);
    }
    if (!(head[0] == 0x7f && head[1] == 'E' && head[18] == 62 && head[19] == 0)) {
        execve(host, argv, envp);
        rc = -errno;
        goto done;
    }
    /* Past this point the old program is gone. */
    for (int f = 3; f < 1024; ++f) {
        const int flags = fcntl(f, F_GETFD);
        if (flags >= 0 && (flags & FD_CLOEXEC)) close(f);
    }
    signals_exec(g);
    rc = guest_load(g, name, argv, envp);
    if (rc) {
        fprintf(stderr, "skrillex-run: %s: %s\n", name, strerror(-rc));
        g->exited = 1;
        g->status = 126;
    }
done:
    free_vector(argv);
    free_vector(envp);
    return rc;
}

/* Returns the call's result; -ENOSYS marks what is not implemented. */
static int64_t dispatch(Guest *g, uint64_t nr, const uint64_t a[6], int *known) {
    char p1[4096], p2[4096];
    const char *s, *t;
    void *m;
    switch (nr) {
    case 0: m = OUT(a[1], a[2]); NEED(m); return BLOCKING(SYS_read, a[0], m, a[2]);
    case 1: m = IN(a[1], a[2]); NEED(m); return BLOCKING(SYS_write, a[0], m, a[2]);
    case 2: s = path_at(g, a[0], p1, sizeof p1); NEED(s);
        return BLOCKING(SYS_openat, AT_FDCWD, s, open_flags_in(a[1]), a[2]);
    case 3: return HOST(SYS_close, a[0]);
    case 4: case 6: {
        struct stat st;
        s = path_at(g, a[0], p1, sizeof p1); NEED(s);
        if (nr == 4 ? stat(s, &st) : lstat(s, &st)) return -errno;
        return put_stat(g, a[1], &st);
    }
    case 5: {
        struct stat st;
        if (fstat((int)a[0], &st)) return -errno;
        return put_stat(g, a[1], &st);
    }
    case 7: m = OUT(a[0], a[1] * sizeof(struct pollfd)); if (a[1] && !m) return -EFAULT;
        const int milliseconds = (int)a[2];
        struct timespec until = {milliseconds / 1000, (long)(milliseconds % 1000) * 1000000};
        return BLOCKING(SYS_ppoll, m, a[1], milliseconds < 0 ? NULL : &until, NULL, 8);
    case 8: return HOST(SYS_lseek, a[0], a[1], a[2]);
    case 9: return sys_mmap(g, a[0], a[1], a[2], a[3], (int)a[4], a[5]);
    case 10: return sys_mprotect(g, a[0], a[1], a[2]);
    case 11: return sys_munmap(g, a[0], a[1]);
    case 12: return sys_brk(g, a[0]);
    case 13: return signals_action(g, a[0], a[1], a[2], a[3]);
    case 14: { /* rt_sigprocmask: the host thread's mask is the guest's */
        const void *in = IN(a[1], 8); NEED_OPTIONAL(a[1], in);
        m = OUT(a[2], 8); NEED_OPTIONAL(a[2], m);
        const int64_t r = HOST(SYS_rt_sigprocmask, a[0], in, m, a[3]);
        if (!r && in) signals_remasked();
        return r;
    }
    case 34: return BLOCKING(SYS_ppoll, NULL, 0, NULL, NULL, 8); /* pause */
    case 36: m = OUT(a[1], 32); NEED(m); return HOST(SYS_getitimer, a[0], m);
    case 37: return signals_alarm(a[0]);
    case 38: {
        const void *in = IN(a[1], 32); NEED_OPTIONAL(a[1], in);
        m = OUT(a[2], 32); NEED_OPTIONAL(a[2], m);
        return HOST(SYS_setitimer, a[0], in, m);
    }
    case 127: {
        if (a[1] != 8) return -EINVAL;
        uint64_t *out = OUT(a[0], 8); NEED(out);
        return signals_pending(out);
    }
    case 128: { /* rt_sigtimedwait; siginfo is the same everywhere */
        const void *set = IN(a[0], 8); NEED(set);
        m = OUT(a[1], 128); NEED_OPTIONAL(a[1], m);
        const void *timeout = IN(a[2], 16); NEED_OPTIONAL(a[2], timeout);
        return BLOCKING(SYS_rt_sigtimedwait, set, m, timeout, a[3]);
    }
    case 129: m = IN(a[2], 128); NEED(m); return HOST(SYS_rt_sigqueueinfo, a[0], a[1], m);
    case 130: {
        if (a[1] != 8) return -EINVAL;
        const uint64_t *set = IN(a[0], 8); NEED(set);
        return signals_suspend(*set);
    }
    case 200: return HOST(SYS_tkill, a[0], a[1]);
    case 282: case 289: m = IN(a[1], 8); NEED(m);
        return HOST(SYS_signalfd4, a[0], m, a[2], nr == 289 ? a[3] : 0);
    case 16: return sys_ioctl(g, (int)a[0], a[1], a[2]);
    case 17: m = OUT(a[1], a[2]); NEED(m); return BLOCKING(SYS_pread64, a[0], m, a[2], a[3]);
    case 18: m = IN(a[1], a[2]); NEED(m); return BLOCKING(SYS_pwrite64, a[0], m, a[2], a[3]);
    case 19: case 20: {
        struct iovec iov[1024];
        const int rc = get_iov(g, a[1], a[2], nr == 19 ? GUEST_W : GUEST_R, iov);
        if (rc) return rc;
        return BLOCKING(nr == 19 ? SYS_readv : SYS_writev, a[0], iov, a[2]);
    }
    case 21: s = path_at(g, a[0], p1, sizeof p1); NEED(s);
        return HOST(SYS_faccessat, AT_FDCWD, s, a[1]);
    case 22: m = OUT(a[0], 8); NEED(m); return HOST(SYS_pipe2, m, 0);
    case 23: case 270: { /* select, pselect6: fd_set has the same layout */
        const size_t bytes = (size_t)((a[0] + 63) / 64 * 8);
        void *r = OUT(a[1], bytes), *w = OUT(a[2], bytes), *x = OUT(a[3], bytes);
        NEED_OPTIONAL(a[1], r); NEED_OPTIONAL(a[2], w); NEED_OPTIONAL(a[3], x);
        struct timespec ts, *timeout = NULL;
        if (a[4]) {
            const int64_t *tv = IN(a[4], 16); NEED(tv);
            ts.tv_sec = tv[0];
            ts.tv_nsec = nr == 23 ? tv[1] * 1000 : tv[1];
            timeout = &ts;
        }
        /* pselect6 passes { const sigset_t *, size_t } by address. */
        const uint64_t *mask = NULL;
        if (nr == 270 && a[5]) {
            const uint64_t *pair = IN(a[5], 16); NEED(pair);
            if (pair[0]) {
                if (pair[1] != 8) return -EINVAL;
                mask = IN(pair[0], 8); NEED(mask);
            }
        }
        const uint64_t temporary = mask ? *mask : 0;
        const struct { const uint64_t *set; size_t size; } wait = {mask ? &temporary : NULL, 8};
        uint64_t old = 0;
        syscall(SYS_rt_sigprocmask, SIG_BLOCK, NULL, &old, 8);
        const int64_t n = BLOCKING(SYS_pselect6, a[0], r, w, x, timeout, &wait);
        if (n == -EINTR && mask) signals_after_wait(temporary, old);
        return n;
    }
    case 24: return HOST(SYS_sched_yield);
    case 25: return sys_mremap(g, a[0], a[1], a[2], a[3]);
    case 28: /* madvise: only DONTNEED changes what the program sees. */
        if (a[2] != MADV_DONTNEED) return 0;
        if (a[0] & (GUEST_PAGE - 1)) return -EINVAL;
        m = guest_ptr(g, a[0], a[1], GUEST_MAPPED); NEED(m);
        ++g->mapping_generation; /* read-only pages return to their file */
        return HOST(SYS_madvise, m, a[1], MADV_DONTNEED);
    case 32: return HOST(SYS_dup, a[0]);
    case 33:
        if (a[0] == a[1]) return fcntl((int)a[0], F_GETFD) < 0 ? -EBADF : (int64_t)a[1];
        return HOST(SYS_dup3, a[0], a[1], 0);
    case 35: case 230: {
        const uint64_t request = nr == 35 ? a[0] : a[2], remain = nr == 35 ? a[1] : a[3];
        const void *in = IN(request, 16); NEED(in);
        void *out = OUT(remain, 16); NEED_OPTIONAL(remain, out);
        if (nr == 35) return BLOCKING(SYS_nanosleep, in, out);
        return BLOCKING(SYS_clock_nanosleep, a[0], a[1], in, out);
    }
    case 39: return getpid();
    case 41: return HOST(SYS_socket, a[0], a[1], a[2]);
    case 42: m = IN(a[1], a[2]); NEED(m); return BLOCKING(SYS_connect, a[0], m, a[2]);
    case 43: case 288: case 51: case 52: {
        uint32_t *length = OUT(a[2], 4); NEED_OPTIONAL(a[2], length);
        m = length ? OUT(a[1], *length) : NULL; NEED_OPTIONAL(a[1], m);
        if (nr == 51) return HOST(SYS_getsockname, a[0], m, length);
        if (nr == 52) return HOST(SYS_getpeername, a[0], m, length);
        return BLOCKING(SYS_accept4, a[0], m, length, nr == 288 ? a[3] : 0);
    }
    case 44: m = IN(a[1], a[2]); NEED(m); {
        void *to = IN(a[4], a[5]); NEED_OPTIONAL(a[4], to);
        return BLOCKING(SYS_sendto, a[0], m, a[2], a[3], to, a[5]);
    }
    case 45: m = OUT(a[1], a[2]); NEED(m); {
        uint32_t *length = OUT(a[5], 4); NEED_OPTIONAL(a[5], length);
        void *from = length ? OUT(a[4], *length) : NULL;
        return BLOCKING(SYS_recvfrom, a[0], m, a[2], a[3], from, length);
    }
    case 46: return sys_msg(g, (int)a[0], a[1], (int)a[2], 1);
    case 47: return sys_msg(g, (int)a[0], a[1], (int)a[2], 0);
    case 48: return HOST(SYS_shutdown, a[0], a[1]);
    case 49: m = IN(a[1], a[2]); NEED(m); return HOST(SYS_bind, a[0], m, a[2]);
    case 50: return HOST(SYS_listen, a[0], a[1]);
    case 53: m = OUT(a[3], 8); NEED(m); return HOST(SYS_socketpair, a[0], a[1], a[2], m);
    case 54: m = IN(a[3], a[4]); NEED_OPTIONAL(a[3], m);
        return HOST(SYS_setsockopt, a[0], a[1], a[2], m, a[4]);
    case 55: {
        uint32_t *length = OUT(a[4], 4); NEED(length);
        m = OUT(a[3], *length); NEED(m);
        return HOST(SYS_getsockopt, a[0], a[1], a[2], m, length);
    }
    case 56: return sys_fork(g, a[0], a[1], a[2], a[3], a[4]);
    case 57: return sys_fork(g, SIGCHLD, 0, 0, 0, 0);
    case 58: return sys_fork(g, 0x4000 | SIGCHLD, 0, 0, 0, 0);
    case 59: return sys_execve(g, a[0], a[1], a[2]);
    case 60: /* exit: this thread; the last one takes the program with it */
        if (g->live_threads > 1) guest_thread_exit(g);
        __attribute__((fallthrough));
    case 231:
        g->exited = 1;
        g->status = (int)(a[0] & 0xff);
        return 0;
    case 61: {
        int *status = OUT(a[1], 4); NEED_OPTIONAL(a[1], status);
        void *usage = OUT(a[3], 144); NEED_OPTIONAL(a[3], usage);
        return BLOCKING(SYS_wait4, a[0], status, a[2], usage);
    }
    case 62: return HOST(SYS_kill, a[0], a[1]);
    case 63: {
        struct utsname *u = OUT(a[0], sizeof *u); NEED(u);
        if (uname(u)) return -errno;
        snprintf(u->machine, sizeof u->machine, "x86_64");
        return 0;
    }
    case 72: {
        if (a[1] == F_GETLK || a[1] == F_SETLK || a[1] == F_SETLKW) {
            m = OUT(a[2], 32); NEED(m);
            return BLOCKING(SYS_fcntl, a[0], a[1], m);
        }
        if (a[1] == F_SETFL) return HOST(SYS_fcntl, a[0], a[1], open_flags_in(a[2]));
        const int64_t r = HOST(SYS_fcntl, a[0], a[1], a[2]);
        return a[1] == F_GETFL && r >= 0 ? (int64_t)open_flags_out((int)r) : r;
    }
    case 73: return BLOCKING(SYS_flock, a[0], a[1]);
    case 74: return BLOCKING(SYS_fsync, a[0]);
    case 75: return BLOCKING(SYS_fdatasync, a[0]);
    case 76: s = path_at(g, a[0], p1, sizeof p1); NEED(s); return host_result(truncate(s, (off_t)a[1]));
    case 77: return HOST(SYS_ftruncate, a[0], a[1]);
    case 217: m = OUT(a[1], a[2]); NEED(m); return HOST(SYS_getdents64, a[0], m, a[2]);
    case 79: m = OUT(a[0], a[1]); NEED(m); return HOST(SYS_getcwd, m, a[1]);
    case 80: s = path_at(g, a[0], p1, sizeof p1); NEED(s); return host_result(chdir(s));
    case 81: return HOST(SYS_fchdir, a[0]);
    case 82: s = path_at(g, a[0], p1, sizeof p1); t = path_at(g, a[1], p2, sizeof p2);
        NEED(s); NEED(t); return host_result(rename(s, t));
    case 83: s = path_at(g, a[0], p1, sizeof p1); NEED(s); return host_result(mkdir(s, (mode_t)a[1]));
    case 84: s = path_at(g, a[0], p1, sizeof p1); NEED(s); return host_result(rmdir(s));
    case 86: s = path_at(g, a[0], p1, sizeof p1); t = path_at(g, a[1], p2, sizeof p2);
        NEED(s); NEED(t); return host_result(link(s, t));
    case 87: s = path_at(g, a[0], p1, sizeof p1); NEED(s); return host_result(unlink(s));
    case 88: s = guest_string(g, a[0]); t = path_at(g, a[1], p2, sizeof p2);
        NEED(s); NEED(t); return host_result(symlink(s, t));
    case 89: case 267: {
        const uint64_t path = nr == 89 ? a[0] : a[1], out = nr == 89 ? a[1] : a[2];
        const uint64_t size = nr == 89 ? a[2] : a[3];
        s = guest_string(g, path); NEED(s);
        m = OUT(out, size); NEED(m);
        if (!strcmp(s, "/proc/self/exe")) {
            const size_t length = strlen(g->exe) < size ? strlen(g->exe) : size;
            memcpy(m, g->exe, length);
            return (int64_t)length;
        }
        s = guest_path(g, s, p1, sizeof p1);
        return HOST(SYS_readlinkat, nr == 89 ? AT_FDCWD : (int)a[0], s, m, size);
    }
    case 90: s = path_at(g, a[0], p1, sizeof p1); NEED(s); return host_result(chmod(s, (mode_t)a[1]));
    case 91: return HOST(SYS_fchmod, a[0], a[1]);
    case 92: s = path_at(g, a[0], p1, sizeof p1); NEED(s);
        return host_result(chown(s, (uid_t)a[1], (gid_t)a[2]));
    case 93: return HOST(SYS_fchown, a[0], a[1], a[2]);
    case 95: return umask((mode_t)a[0]);
    case 96: {
        void *tv = OUT(a[0], 16), *tz = OUT(a[1], 8);
        NEED_OPTIONAL(a[0], tv); NEED_OPTIONAL(a[1], tz);
        return HOST(SYS_gettimeofday, tv, tz);
    }
    case 97: m = OUT(a[1], 16); NEED(m); return HOST(SYS_prlimit64, 0, a[0], NULL, m);
    case 98: m = OUT(a[1], 144); NEED(m); return HOST(SYS_getrusage, a[0], m);
    case 99: m = OUT(a[0], 112); NEED(m); return HOST(SYS_sysinfo, m);
    case 100: m = OUT(a[0], 32); NEED_OPTIONAL(a[0], m); return HOST(SYS_times, m);
    case 102: return getuid();
    case 104: return getgid();
    case 105: return HOST(SYS_setuid, a[0]);
    case 106: return HOST(SYS_setgid, a[0]);
    case 107: return geteuid();
    case 108: return getegid();
    case 109: return HOST(SYS_setpgid, a[0], a[1]);
    case 110: return getppid();
    case 111: return HOST(SYS_getpgid, 0);
    case 112: return HOST(SYS_setsid);
    case 115: m = OUT(a[1], a[0] * 4); NEED_OPTIONAL(a[0], m); return HOST(SYS_getgroups, a[0], m);
    case 121: return HOST(SYS_getpgid, a[0]);
    case 124: return HOST(SYS_getsid, a[0]);
    case 131: return signals_altstack(g, a[0], a[1]);
    case 137: s = path_at(g, a[0], p1, sizeof p1); NEED(s); m = OUT(a[1], 120); NEED(m);
        return HOST(SYS_statfs, s, m);
    case 138: m = OUT(a[1], 120); NEED(m); return HOST(SYS_fstatfs, a[0], m);
    case 158: /* arch_prctl */
        if (a[0] == 0x1002) g->state->segment_bases.fs = a[1];
        else if (a[0] == 0x1001) g->state->segment_bases.gs = a[1];
        else if (a[0] == 0x1003 || a[0] == 0x1004) {
            uint64_t *out = OUT(a[1], 8); NEED(out);
            *out = a[0] == 0x1003 ? g->state->segment_bases.fs : g->state->segment_bases.gs;
        } else return -EINVAL;
        return 0;
    case 186: return HOST(SYS_gettid);
    case 191: case 192: { /* getxattr, lgetxattr */
        s = path_at(g, a[0], p1, sizeof p1); t = guest_string(g, a[1]); NEED(s); NEED(t);
        m = OUT(a[2], a[3]); if (a[3] && !m) return -EFAULT;
        return HOST(nr == 191 ? SYS_getxattr : SYS_lgetxattr, s, t, m, a[3]);
    }
    case 193: t = guest_string(g, a[1]); NEED(t); m = OUT(a[2], a[3]);
        if (a[3] && !m) return -EFAULT;
        return HOST(SYS_fgetxattr, a[0], t, m, a[3]);
    case 194: case 195: s = path_at(g, a[0], p1, sizeof p1); NEED(s);
        m = OUT(a[1], a[2]); if (a[2] && !m) return -EFAULT;
        return HOST(nr == 194 ? SYS_listxattr : SYS_llistxattr, s, m, a[2]);
    case 196: m = OUT(a[1], a[2]); if (a[2] && !m) return -EFAULT;
        return HOST(SYS_flistxattr, a[0], m, a[2]);
    case 201: {
        const time_t now = time(NULL);
        if (a[0]) { int64_t *out = OUT(a[0], 8); NEED(out); *out = now; }
        return now;
    }
    case 202: { /* futex: the host's, on the same memory */
        const int operation = (int)a[1] & 127;
        uint32_t *word = OUT(a[0], 4); NEED(word);
        if (operation == 0 || operation == 9) { /* WAIT, WAIT_BITSET */
            void *timeout = IN(a[3], 16); NEED_OPTIONAL(a[3], timeout);
            return BLOCKING(SYS_futex, word, a[1], a[2], timeout, NULL, a[5]);
        }
        if (operation == 1 || operation == 10) /* WAKE, WAKE_BITSET */
            return HOST(SYS_futex, word, a[1], a[2], NULL, NULL, a[5]);
        if (operation >= 3 && operation <= 5) { /* REQUEUE, CMP_REQUEUE, WAKE_OP */
            uint32_t *other = OUT(a[4], 4); NEED(other);
            return HOST(SYS_futex, word, a[1], a[2], a[3], other, a[5]);
        }
        break;
    }
    case 204: m = OUT(a[2], a[1]); NEED(m); return HOST(SYS_sched_getaffinity, a[0], a[1], m);
    case 213: case 291: return HOST(SYS_epoll_create1, nr == 291 ? a[0] : 0);
    case 218: /* set_tid_address */
        guest_self->clear_child_tid = a[0];
        return HOST(SYS_gettid);
    case 221: return HOST(SYS_fadvise64, a[0], a[1], a[2], a[3]);
    case 222: { /* timer_create: struct sigevent is the same everywhere */
        const void *event = IN(a[1], 64); NEED_OPTIONAL(a[1], event);
        m = OUT(a[2], 4); NEED(m);
        return HOST(SYS_timer_create, a[0], event, m);
    }
    case 223: {
        const void *in = IN(a[2], 32); NEED(in);
        m = OUT(a[3], 32); NEED_OPTIONAL(a[3], m);
        return HOST(SYS_timer_settime, a[0], a[1], in, m);
    }
    case 224: m = OUT(a[1], 32); NEED(m); return HOST(SYS_timer_gettime, a[0], m);
    case 225: return HOST(SYS_timer_getoverrun, a[0]);
    case 226: return HOST(SYS_timer_delete, a[0]);
    case 228: case 229: m = OUT(a[1], 16); NEED_OPTIONAL(a[1], m);
        return HOST(nr == 228 ? SYS_clock_gettime : SYS_clock_getres, a[0], m);
    case 232: case 281: {
        if ((int)a[2] <= 0 || a[2] > 4096) return -EINVAL;
        X64EpollEvent *out = OUT(a[1], a[2] * sizeof *out); NEED(out);
        struct epoll_event events[4096];
        const uint64_t *mask = NULL;
        if (nr == 281 && a[4]) {
            if (a[5] != 8) return -EINVAL;
            mask = IN(a[4], 8); NEED(mask);
        }
        const uint64_t temporary = mask ? *mask : 0;
        uint64_t old = 0;
        syscall(SYS_rt_sigprocmask, SIG_BLOCK, NULL, &old, 8);
        const int n = (int)BLOCKING(SYS_epoll_pwait, (int)a[0], events, (int)a[2], (int)a[3],
                                    mask ? &temporary : NULL, 8);
        if (n < 0) {
            if (n == -EINTR && mask) signals_after_wait(temporary, old);
            return n;
        }
        for (int i = 0; i < n; ++i) out[i] = (X64EpollEvent){events[i].events, events[i].data.u64};
        return n;
    }
    case 233: {
        struct epoll_event event = {0};
        if (a[3]) {
            const X64EpollEvent *in = IN(a[3], sizeof *in); NEED(in);
            event.events = in->events;
            event.data.u64 = in->data;
        }
        return host_result(epoll_ctl((int)a[0], (int)a[1], (int)a[2], a[3] ? &event : NULL));
    }
    case 234: return HOST(SYS_tgkill, a[0], a[1], a[2]);
    case 257: s = path_at(g, a[1], p1, sizeof p1); NEED(s);
        return BLOCKING(SYS_openat, a[0], s, open_flags_in(a[2]), a[3]);
    case 258: s = path_at(g, a[1], p1, sizeof p1); NEED(s); return HOST(SYS_mkdirat, a[0], s, a[2]);
    case 260: s = path_at(g, a[1], p1, sizeof p1); NEED(s);
        return HOST(SYS_fchownat, a[0], s, a[2], a[3], a[4]);
    case 262: {
        struct stat st;
        s = path_at(g, a[1], p1, sizeof p1); NEED(s);
        if (fstatat((int)a[0], s, &st, (int)a[3])) return -errno;
        return put_stat(g, a[2], &st);
    }
    case 263: s = path_at(g, a[1], p1, sizeof p1); NEED(s); return HOST(SYS_unlinkat, a[0], s, a[2]);
    case 264: case 316: s = path_at(g, a[1], p1, sizeof p1); t = path_at(g, a[3], p2, sizeof p2);
        NEED(s); NEED(t);
        return HOST(SYS_renameat2, a[0], s, a[2], t, nr == 316 ? a[4] : 0);
    case 265: s = path_at(g, a[1], p1, sizeof p1); t = path_at(g, a[3], p2, sizeof p2);
        NEED(s); NEED(t); return HOST(SYS_linkat, a[0], s, a[2], t, a[4]);
    case 266: s = guest_string(g, a[0]); t = path_at(g, a[2], p2, sizeof p2);
        NEED(s); NEED(t); return HOST(SYS_symlinkat, s, a[1], t);
    case 268: s = path_at(g, a[1], p1, sizeof p1); NEED(s); return HOST(SYS_fchmodat, a[0], s, a[2]);
    case 269: case 439: s = path_at(g, a[1], p1, sizeof p1); NEED(s);
        if (nr == 439 && a[3]) return host_result(faccessat((int)a[0], s, (int)a[2], (int)a[3]));
        return HOST(SYS_faccessat, a[0], s, a[2]);
    case 271: {
        m = OUT(a[0], a[1] * sizeof(struct pollfd)); if (a[1] && !m) return -EFAULT;
        struct timespec ts, *timeout = NULL;
        if (a[2]) { const struct timespec *in = IN(a[2], 16); NEED(in); ts = *in; timeout = &ts; }
        const uint64_t *mask = NULL;
        if (a[3]) {
            if (a[4] != 8) return -EINVAL;
            mask = IN(a[3], 8); NEED(mask);
        }
        const uint64_t temporary = mask ? *mask : 0;
        uint64_t old = 0;
        syscall(SYS_rt_sigprocmask, SIG_BLOCK, NULL, &old, 8);
        const int64_t n = BLOCKING(SYS_ppoll, m, a[1], timeout, mask ? &temporary : NULL, 8);
        if (n == -EINTR && mask) signals_after_wait(temporary, old);
        return n;
    }
    case 273: return 0; /* set_robust_list: no other thread can observe it */
    case 280: {
        s = a[1] ? path_at(g, a[1], p1, sizeof p1) : NULL; NEED_OPTIONAL(a[1], s);
        m = IN(a[2], 32); NEED_OPTIONAL(a[2], m);
        return HOST(SYS_utimensat, a[0], s, m, a[3]);
    }
    case 284: case 290: return HOST(SYS_eventfd2, a[0], nr == 290 ? a[1] : 0);
    case 292: return HOST(SYS_dup3, a[0], a[1], open_flags_in(a[2]));
    case 293: m = OUT(a[0], 8); NEED(m); return HOST(SYS_pipe2, m, open_flags_in(a[1]));
    case 302: {
        const void *in = IN(a[2], 16); NEED_OPTIONAL(a[2], in);
        void *out = OUT(a[3], 16); NEED_OPTIONAL(a[3], out);
        return HOST(SYS_prlimit64, a[0], a[1], in, out);
    }
    case 318: m = OUT(a[0], a[1]); NEED(m); return HOST(SYS_getrandom, m, a[1], a[2]);
    case 332: {
        s = path_at(g, a[1], p1, sizeof p1); NEED(s);
        m = OUT(a[4], 256); NEED(m); /* struct statx is the same everywhere */
        return HOST(SYS_statx, a[0], s, a[2], a[3], m);
    }
    case 334: return -ENOSYS; /* rseq */
    case 435: return -ENOSYS; /* clone3: glibc falls back to clone */
    default: break;
    }
    *known = 0;
    return -ENOSYS;
}

/* Calls that can sleep: the thread gives up its turn around them. None of them
 * changes the mappings or the CPU state. */
static int may_block(uint64_t nr, uint64_t a1) {
    switch (nr) {
    case 0: case 1: case 7: case 17: case 18: case 19: case 20: case 23: case 24:
    case 34: case 128: case 130:
    case 35: case 42: case 43: case 44: case 45: case 46: case 47: case 61: case 73:
    case 74: case 75: case 230: case 232: case 270: case 271: case 281: case 288:
        return 1;
    case 72: return a1 == F_SETLKW;
    case 202: return (a1 & 127) == 0 || (a1 & 127) == 9; /* futex waits */
    default: return 0;
    }
}

/* What Linux restarts after a handler with SA_RESTART. The sleeps and the
 * poll family return -EINTR whatever the handler says. */
static int restartable(uint64_t nr, const uint64_t a[6]) {
    switch (nr) {
    case 0: case 1: case 2: case 16: case 17: case 18: case 19: case 20: case 42: case 43:
    case 44: case 45: case 46: case 47: case 61: case 72: case 73: case 257: case 288:
        return 1;
    case 202: return !a[3] && ((a[1] & 127) == 0 || (a[1] & 127) == 9);
    default: return 0;
    }
}

void guest_syscall(Guest *g) {
    static uint8_t reported[512];
    uint64_t *r = g->state->registers;
    const uint64_t nr = r[RAX];
    const uint64_t a[6] = {r[RDI], r[RSI], r[RDX], r[R10], r[R8], r[R9]};
    /* SYSCALL left the return address and flags in RCX and R11. */
    g->state->rip = r[RCX];
    g->state->rflags = (r[R11] & SKR_X64_SYSTEM_RFLAGS_MASK) |
                      SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF;
    g->state->cs = 40 | 3;
    g->state->ss = 32 | 3;
    g->state->halted = 0;
    /* A signal that arrived before the call runs before it: the call is made
     * again when the handler returns. One that arrives from here on, and before
     * a sleeping call is entered, turns it back the same way. */
    guest_self->arrived = 0;
    if (signals_deliverable()) {
        g->state->rip -= 2;
        return;
    }
    ++g->syscalls;
    if (nr == 15) {
        if (!signals_return(g)) signals_die(SIGSEGV);
        return;
    }
    int known = 1;
    const int release = g->multi && may_block(nr, a[1]);
    if (release) guest_unlock(g);
    const int64_t result = nr == 59 && g->live_threads > 1
                               ? -ENOSYS /* would have to end the other threads */
                               : dispatch(g, nr, a, &known);
    if (release) guest_lock(g);
    if (result == GUEST_NOT_STARTED) { /* r[RAX] still holds the number */
        --g->syscalls;
        g->state->rip -= 2;
        return;
    }
    /* A successful execve replaced the whole state. */
    if (!(nr == 59 && !result)) r[RAX] = (uint64_t)result;
    if (result == -EINTR && restartable(nr, a) && signals_restart(g)) {
        r[RAX] = nr;
        g->state->rip -= 2;
    }
    if (!known && nr < 512 && !reported[nr]) {
        reported[nr] = 1;
        fprintf(stderr, "skrillex-run: system call %" PRIu64 " is not implemented\n", nr);
    }
    if (g->trace == 2)
        fprintf(stderr, "skrillex-run: [%d] syscall %" PRIu64 "(%#" PRIx64 ", %#" PRIx64
                ", %#" PRIx64 ") = %" PRId64 "\n", (int)getpid(), nr, a[0], a[1], a[2], result);
}

int guest_syscall_in_run(void *context, uint64_t *r) {
    Guest *g = context;
    const uint64_t nr = r[RAX];
    switch (nr) {
    case 0: case 1:                     /* read, write */
    case 5: case 8:                     /* fstat, lseek */
    case 17: case 18:                   /* pread64, pwrite64 */
    case 24: case 39: case 96:          /* sched_yield, getpid, gettimeofday */
    case 102: case 104: case 107:       /* getuid, getgid, geteuid */
    case 108: case 110: case 186:       /* getegid, getppid, gettid */
    case 201: case 228: case 318:       /* time, clock_gettime, getrandom */
        break;
    default:
        return 0;
    }
    /* Out of the run for a signal, or for a wait that one may interrupt. */
    if (g->trace == 2 || guest_self->queued || ((g->multi || g->caught) && may_block(nr, r[RSI])))
        return 0;
    const uint64_t a[6] = {r[RDI], r[RSI], r[RDX], r[R10], r[R8], r[R9]};
    int known = 1;
    ++g->syscalls;
    r[RAX] = (uint64_t)dispatch(g, nr, a, &known);
    return 1;
}
