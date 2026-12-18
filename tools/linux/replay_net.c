/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "replay_net.h"

#include <libslirp.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { MAX_FDS = 256, MAX_TIMERS = 8, MAX_WAIT_MS = 10 };

typedef struct HostTimer {
    SlirpTimerCb callback;
    void *opaque;
    int64_t deadline_ms;
    int used, armed;
} HostTimer;

typedef struct HostNet {
    ReplayNet *owner;
    Slirp *slirp;
    struct pollfd fds[MAX_FDS];
    unsigned fd_count;
    HostTimer timers[MAX_TIMERS];
    uint64_t pipe_count;
    int failed, in_library;
} HostNet;

/* Upstream slirp_send() uses send(..., flags) without MSG_NOSIGNAL. A closed
 * native stream must become EPIPE, not terminate the translator. On Linux this
 * mask is per calling thread; no process-wide signal disposition is changed.
 * Preserve any SIGPIPE already pending before entering the native library. */
typedef struct PipeGuard { sigset_t previous, pipe; int pending; } PipeGuard;
static int pipe_begin(PipeGuard *guard) {
    sigemptyset(&guard->pipe); sigaddset(&guard->pipe, SIGPIPE);
    if (sigprocmask(SIG_BLOCK, &guard->pipe, &guard->previous)) return 0;
    sigset_t pending;
    if (sigpending(&pending)) {
        int saved = errno;
        (void)sigprocmask(SIG_SETMASK, &guard->previous, NULL);
        errno = saved; return 0;
    }
    guard->pending = sigismember(&pending, SIGPIPE);
    return 1;
}
static int pipe_end(HostNet *host, PipeGuard *guard, const char *boundary) {
    int saved = errno, ok = 1;
    if (!guard->pending) {
        int result;
        do { result = sigtimedwait(&guard->pipe, NULL, &(struct timespec){0}); }
        while (result < 0 && errno == EINTR);
        if (result == SIGPIPE) {
            if (!host->pipe_count++)
                fprintf(stderr, "net-user host-sigpipe-suppressed boundary=%s\n", boundary);
        } else if (result >= 0 || errno != EAGAIN) ok = 0;
    }
    if (sigprocmask(SIG_SETMASK, &guard->previous, NULL)) ok = 0;
    if (!ok) host->failed = 1;
    errno = ok ? saved : EIO;
    return ok;
}
static int cleanup_library(HostNet *host) {
    if (!host->slirp) return 1;
    PipeGuard guard;
    if (!pipe_begin(&guard)) { host->failed = 1; return 0; }
    slirp_cleanup(host->slirp); host->slirp = NULL;
    (void)pipe_end(host, &guard, "cleanup");
    return 1;
}

static int64_t clock_ns(void *context) {
    HostNet *host = context;
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) || now.tv_sec < 0 ||
        (uint64_t)now.tv_sec > (uint64_t)(INT64_MAX - 999999999) / 1000000000) {
        host->failed = 1;
        return 0;
    }
    return (int64_t)now.tv_sec * INT64_C(1000000000) + now.tv_nsec;
}

static slirp_ssize_t receive_packet(const void *bytes, size_t size, void *context) {
    HostNet *host = context;
    if (size > INT_MAX) { host->failed = 1; return -1; }
    if (skr_virtio_net_enqueue_rx(&host->owner->device, bytes, size) != SKR_VIRTIO_NET_RX_QUEUED)
        ++host->owner->host_rx_dropped;
    /* libslirp explicitly permits a dropped frame when a guest cannot receive.
     * Returning the size prevents a second submission of an accepted TX. */
    return (slirp_ssize_t)size;
}

static void guest_error(const char *message, void *context) {
    HostNet *host = context;
    ++host->owner->guest_errors;
    fprintf(stderr, "net-user guest-error=%.256s\n", message ? message : "unknown");
}

static void *timer_new(SlirpTimerCb callback, void *opaque, void *context) {
    HostNet *host = context;
    if (callback) {
        for (unsigned index = 0; index < MAX_TIMERS; ++index) {
            if (host->timers[index].used) continue;
            host->timers[index] = (HostTimer){.callback = callback, .opaque = opaque, .used = 1};
            return &host->timers[index];
        }
    }
    host->failed = 1;
    return NULL;
}

static HostTimer *find_timer(HostNet *host, void *value) {
    for (unsigned index = 0; index < MAX_TIMERS; ++index)
        if (value == &host->timers[index] && host->timers[index].used)
            return &host->timers[index];
    host->failed = 1;
    return NULL;
}

static void timer_free(void *value, void *context) {
    HostTimer *timer = find_timer(context, value);
    if (timer) *timer = (HostTimer){0};
}

static void timer_mod(void *value, int64_t deadline, void *context) {
    HostTimer *timer = find_timer(context, value);
    if (timer) { timer->deadline_ms = deadline; timer->armed = 1; }
}

/* fill/poll enumerates the current socket set on the same thread. There is no
 * persistent external fd watcher or I/O thread to register or wake. */
static void register_fd(int fd, void *context) { (void)fd; (void)context; }
static void notify(void *context) { (void)context; }

/* libslirp retains this callback table, so its lifetime must be static. */
static const SlirpCb callbacks = {
    .send_packet = receive_packet, .guest_error = guest_error, .clock_get_ns = clock_ns,
    .timer_new = timer_new, .timer_free = timer_free, .timer_mod = timer_mod,
    .register_poll_fd = register_fd, .unregister_poll_fd = register_fd, .notify = notify
};

static SkrVirtioNetSendResult send_frame(void *context, const uint8_t *frame, size_t size) {
    HostNet *host = context;
    if (host->failed || host->in_library || !host->slirp || size > INT_MAX)
        return SKR_VIRTIO_NET_SEND_ERROR;
    PipeGuard guard;
    if (!pipe_begin(&guard)) { host->failed = 1; return SKR_VIRTIO_NET_SEND_ERROR; }
    host->in_library = 1;
    /* libslirp copies IPv4/IPv6 payloads into its own mbufs and consumes ARP
     * synchronously. It never receives a borrowed guest pointer: frame is the
     * VirtIO device's bounded TX copy and is valid only through this call. */
    slirp_input(host->slirp, frame, (int)size);
    host->in_library = 0;
    (void)pipe_end(host, &guard, "input");
    /* Input was submitted. Even a later backend error cannot undo that fact
     * or return RETRY/ERROR under the VirtIO callback transaction contract. */
    return SKR_VIRTIO_NET_SEND_ACCEPTED;
}

static void set_irq(void *context, unsigned level) {
    ReplayNet *net = context;
    (void)skr_x64_pic8259_set_irq(net->pic, REPLAY_NET_IRQ, level);
}

int replay_net_attach(ReplayNet *net, SkrMachine *machine, SkrX64Pic8259 *pic) {
    if (!net || !machine || !pic || net->backend || net->pic || net->transport.machine) {
        errno = EINVAL;
        return 0;
    }
    HostNet *host = calloc(1, sizeof *host);
    if (!host) return 0;
    host->owner = net;
    const uint8_t mac[6] = {0x02, 0x53, 0x4b, 0x52, 0x00, 0x02};
    if (!skr_virtio_net_init(&net->device, mac, (SkrVirtioNetIo){host, send_frame}, 1))
        goto failed;
    SlirpConfig config = {.version = 4, .in_enabled = true, .in6_enabled = false,
        .if_mtu = 1500, .if_mru = 1500, .disable_host_loopback = true,
        .enable_emu = false, .vhostname = "skrillex"};
    if (inet_pton(AF_INET, "10.0.2.0", &config.vnetwork) != 1 ||
        inet_pton(AF_INET, "255.255.255.0", &config.vnetmask) != 1 ||
        inet_pton(AF_INET, "10.0.2.2", &config.vhost) != 1 ||
        inet_pton(AF_INET, "10.0.2.15", &config.vdhcp_start) != 1 ||
        inet_pton(AF_INET, "10.0.2.3", &config.vnameserver) != 1) goto failed;
    PipeGuard guard;
    if (!pipe_begin(&guard)) goto failed;
    host->slirp = slirp_new(&config, &callbacks, host);
    (void)pipe_end(host, &guard, "new");
    if (!host->slirp || host->failed ||
        skr_virtio_net_map(&net->transport, machine, REPLAY_NET_BASE, &net->device) != SKR_MACHINE_OK)
        goto failed;
    net->backend = host;
    net->pic = pic;
    skr_virtio_mmio_connect_irq(&net->transport, set_irq, net);
    return 1;
failed:
    if (!cleanup_library(host)) {
        /* Fail closed if signal containment cannot be established: retain the
         * native object for a later close, never destroy it unprotected. */
        net->backend = host; errno = EIO; return 0;
    }
    free(host);
    *net = (ReplayNet){0};
    errno = EINVAL;
    return 0;
}

static int add_poll(int fd, int events, void *context) {
    HostNet *host = context;
    if (host->fd_count == MAX_FDS || fd < 0) { host->failed = 1; return -1; }
    short mask = 0;
    if (events & SLIRP_POLL_IN) mask |= POLLIN;
    if (events & SLIRP_POLL_OUT) mask |= POLLOUT;
    if (events & SLIRP_POLL_PRI) mask |= POLLPRI;
    if (events & SLIRP_POLL_ERR) mask |= POLLERR;
    if (events & SLIRP_POLL_HUP) mask |= POLLHUP;
    unsigned index = host->fd_count++;
    host->fds[index] = (struct pollfd){.fd = fd, .events = mask};
    return (int)index;
}

static int get_revents(int index, void *context) {
    HostNet *host = context;
    if (index < 0 || (unsigned)index >= host->fd_count) { host->failed = 1; return SLIRP_POLL_ERR; }
    short events = host->fds[index].revents;
    int mask = 0;
    if (events & POLLIN) mask |= SLIRP_POLL_IN;
    if (events & POLLOUT) mask |= SLIRP_POLL_OUT;
    if (events & POLLPRI) mask |= SLIRP_POLL_PRI;
    if (events & (POLLERR | POLLNVAL)) mask |= SLIRP_POLL_ERR;
    if (events & POLLHUP) mask |= SLIRP_POLL_HUP;
    return mask;
}

int replay_net_poll(ReplayNet *net, unsigned maximum_wait_ms) {
    if (!net || !net->backend || maximum_wait_ms > MAX_WAIT_MS) { errno = EINVAL; return 0; }
    HostNet *host = net->backend;
    if (host->failed || host->in_library) { errno = EIO; return 0; }
    ++net->polls;
    if (skr_virtio_mmio_poll(&net->transport) < 0) { errno = EIO; return 0; }
    if (host->failed) { errno = EIO; return 0; }
    uint32_t timeout = maximum_wait_ms;
    int64_t now_ms = clock_ns(host) / 1000000;
    PipeGuard guard;
    if (!pipe_begin(&guard)) { host->failed = 1; return 0; }
    host->in_library = 1;
    for (unsigned index = 0; index < MAX_TIMERS; ++index) {
        HostTimer *timer = &host->timers[index];
        if (!timer->used || !timer->armed) continue;
        if (timer->deadline_ms <= now_ms) {
            timer->armed = 0;
            timer->callback(timer->opaque);
        }
        if (timer->used && timer->armed) {
            if (timer->deadline_ms <= now_ms) timeout = 0;
            else {
                uint64_t left = (uint64_t)timer->deadline_ms - (uint64_t)now_ms;
                if (left < timeout) timeout = (uint32_t)left;
            }
        }
    }
    host->fd_count = 0;
    slirp_pollfds_fill(host->slirp, &timeout, add_poll, host);
    /* The application owns the maximum wait even if a future library changes
     * timeout behavior. The array and each fd index remain strictly bounded. */
    if (timeout > maximum_wait_ms) timeout = maximum_wait_ms;
    if (host->failed) {
        host->in_library = 0; (void)pipe_end(host, &guard, "poll");
        errno = EIO; return 0;
    }
    int ready = poll(host->fds, host->fd_count, (int)timeout);
    int saved_errno = errno;
    slirp_pollfds_poll(host->slirp, ready < 0, get_revents, host);
    host->in_library = 0;
    (void)pipe_end(host, &guard, "poll");
    if (host->failed || (ready < 0 && saved_errno != EINTR)) { errno = EIO; return 0; }
    return skr_virtio_mmio_poll(&net->transport) >= 0;
}

int replay_net_service(void *context, int may_wait) {
    return replay_net_poll(context, may_wait ? MAX_WAIT_MS : 0);
}

void replay_net_close(ReplayNet *net) {
    if (!net || !net->backend) return;
    HostNet *host = net->backend;
    if (!cleanup_library(host)) { errno = EIO; return; }
    free(host);
    if (net->pic) set_irq(net, 0);
    net->backend = NULL;
    net->pic = NULL;
    net->device.io = (SkrVirtioNetIo){0};
}

const char *replay_net_version(void) { return slirp_version_string(); }
