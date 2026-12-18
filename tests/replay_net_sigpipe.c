/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <libslirp.h>
#include <errno.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

/* Keep the existing real libslirp ARP/DHCP/ring control unchanged. Link wrappers
 * inject a real closed native stream at each library boundary; no TCP stack or
 * guest is substituted. Old unprotected replay_net.c dies on the first send. */
#define main real_network_control
#include "replay_net.c"
#undef main

static unsigned injections[4];
static volatile sig_atomic_t handler_calls;
static void handler(int signal_number) { assert(signal_number == SIGPIPE); ++handler_calls; }
static void closed_stream(unsigned boundary) {
    int pair[2], saved = errno;
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    assert(!close(pair[1]));
    assert(send(pair[0], "x", 1, 0) == -1 && errno == EPIPE);
    assert(!close(pair[0])); ++injections[boundary]; errno = saved;
}

Slirp *__real_slirp_new(const SlirpConfig *, const SlirpCb *, void *);
Slirp *__wrap_slirp_new(const SlirpConfig *c, const SlirpCb *cb, void *p) {
    closed_stream(0); return __real_slirp_new(c, cb, p);
}
void __real_slirp_input(Slirp *, const uint8_t *, int);
void __wrap_slirp_input(Slirp *s, const uint8_t *p, int n) {
    __real_slirp_input(s, p, n); closed_stream(1);
}
void __real_slirp_pollfds_poll(Slirp *, int, SlirpGetREventsCb, void *);
void __wrap_slirp_pollfds_poll(Slirp *s, int error, SlirpGetREventsCb cb, void *p) {
    __real_slirp_pollfds_poll(s, error, cb, p); closed_stream(2);
}
void __real_slirp_cleanup(Slirp *);
void __wrap_slirp_cleanup(Slirp *s) { __real_slirp_cleanup(s); closed_stream(3); }

static void run(void (*disposition)(int), int pending_before) {
    struct sigaction action = {.sa_handler = disposition}, before, after;
    sigemptyset(&action.sa_mask); sigaddset(&action.sa_mask, SIGUSR1);
    assert(!sigaction(SIGPIPE, &action, &before));
    sigset_t mask, original, snapshot, after_mask, pending;
    sigemptyset(&mask); sigaddset(&mask, SIGUSR2);
    if (pending_before) sigaddset(&mask, SIGPIPE);
    assert(!sigprocmask(SIG_BLOCK, &mask, &original));
    if (pending_before) assert(!raise(SIGPIPE));
    assert(!sigprocmask(SIG_SETMASK, NULL, &snapshot));
    memset(injections, 0, sizeof injections); handler_calls = 0;
    assert(real_network_control() == 0);
    for (unsigned i = 0; i < 4; ++i) assert(injections[i]);
    assert(!handler_calls && !sigaction(SIGPIPE, NULL, &after));
    assert(after.sa_handler == disposition && sigismember(&after.sa_mask, SIGUSR1));
    assert(!sigprocmask(SIG_SETMASK, NULL, &after_mask));
    for (int signal_number = 1; signal_number <= SIGRTMAX; ++signal_number)
        assert(sigismember(&snapshot, signal_number) == sigismember(&after_mask, signal_number));
    assert(!sigpending(&pending));
    assert(sigismember(&pending, SIGPIPE) == pending_before);
    if (pending_before) {
        sigemptyset(&mask); sigaddset(&mask, SIGPIPE);
        assert(sigtimedwait(&mask, NULL, &(struct timespec){0}) == SIGPIPE);
    }
    assert(!sigprocmask(SIG_SETMASK, &original, NULL));
    assert(!sigaction(SIGPIPE, &before, NULL));
}
int main(void) {
    run(SIG_DFL, 0); run(handler, 0); run(SIG_IGN, 0); run(SIG_DFL, 1);
    puts("Closed native streams: EPIPE contained at new/input/poll/cleanup; caller dispositions, masks and preexisting pending SIGPIPE preserved: PASS");
    return 0;
}
