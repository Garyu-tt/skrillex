/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Lost wake-ups: a signal that arrives around a blocking call must end it. */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>
static int fds[2];
static volatile sig_atomic_t hits;
static void wake(int s) { (void)s; ++hits; if (write(fds[1], "x", 1) < 0) {} }
static void count(int s) { (void)s; ++hits; }
static void arm(long us) {
    struct itimerval it = {{0, 0}, {0, us}};
    setitimer(ITIMER_REAL, &it, NULL);
}
int main(int argc, char **argv) {
    const int n = argc > 1 ? atoi(argv[1]) : 3000;
    if (pipe(fds)) return 2;
    struct sigaction sa = {0};
    /* 1: self-pipe. Before or during poll(), the handler's byte must end it. */
    sa.sa_handler = wake;
    sigaction(SIGALRM, &sa, NULL);
    int lost = 0;
    unsigned seed = 1;
    for (int i = 0; i < n; ++i) {
        const int before = hits;
        struct pollfd p = {fds[0], POLLIN, 0};
        arm(1 + rand_r(&seed) % 60);
        int r;
        do r = poll(&p, 1, 200); while (r < 0 && errno == EINTR);
        if (r == 0) ++lost;
        while (hits == before) usleep(10);
        char c;
        if (read(fds[0], &c, 1) != 1) return 3;
    }
    printf("self-pipe lost %d of %d\n", lost, n);
    /* 2: accepted or left pending: a signal blocked just after it is raised
     * must have run its handler or be there for sigtimedwait(). */
    sa.sa_handler = count;
    sigaction(SIGALRM, &sa, NULL);
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGALRM);
    int missing = 0;
    for (int i = 0; i < n; ++i) {
        const int before = hits;
        arm(1 + rand_r(&seed) % 60);
        for (volatile int k = rand_r(&seed) % 3000; k; --k) {}
        sigprocmask(SIG_BLOCK, &set, NULL);
        if (hits == before) {
            struct timespec ts = {0, 200000000};
            if (sigtimedwait(&set, NULL, &ts) != SIGALRM && hits == before) ++missing;
        }
        sigprocmask(SIG_UNBLOCK, &set, NULL);
        arm(0);
    }
    printf("blocked-after-accept missing %d of %d\n", missing, n);
    return 0;
}
