/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Guest threads are host threads that take turns. One of them at a time holds
 * the guest: it runs the translator and changes the mappings. The others wait
 * for their turn or sit in a blocking host call.
 *
 * Turns are what make this correct with no work in the translator: x86 memory
 * ordering and LOCK prefixes hold trivially, and there is one translation cache
 * and one TLB. The price is that guest threads do not run in parallel. */
#include "guest.h"
#include <errno.h>
#include <limits.h>
#include <linux/futex.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdlib.h>
#include <sys/syscall.h>
#include <unistd.h>

_Thread_local GuestThread *guest_self;

/* A ticket lock, so that a thread giving up its turn queues behind the rest. */
static uint32_t next_ticket, serving;

void guest_lock(Guest *g) {
    const uint32_t ticket = __atomic_fetch_add(&next_ticket, 1, __ATOMIC_ACQ_REL);
    for (;;) {
        const uint32_t now = __atomic_load_n(&serving, __ATOMIC_ACQUIRE);
        if (now == ticket) break;
        syscall(SYS_futex, &serving, FUTEX_WAIT_PRIVATE, now, NULL, NULL, 0);
    }
    g->state = &guest_self->state;
}

void guest_unlock(Guest *g) {
    (void)g;
    const uint32_t now = __atomic_add_fetch(&serving, 1, __ATOMIC_ACQ_REL);
    if (__atomic_load_n(&next_ticket, __ATOMIC_ACQUIRE) != now)
        syscall(SYS_futex, &serving, FUTEX_WAKE_PRIVATE, INT_MAX, NULL, NULL, 0);
}

int guest_contended(void) {
    return __atomic_load_n(&next_ticket, __ATOMIC_ACQUIRE) !=
           __atomic_load_n(&serving, __ATOMIC_RELAXED) + 1u;
}

/* The child of a fork has one thread, and nobody holds anything. */
void guest_forked(Guest *g) {
    g->multi = 0;
    g->live_threads = 1;
    next_ticket = serving = 0;
    guest_self->queued = 0; /* pending signals stay with the parent */
}

typedef struct Start {
    Guest *g;
    GuestThread *thread;
    sigset_t mask; /* the creator's, which the new thread inherits */
    sem_t ready;
} Start;

static void *thread_start(void *argument) {
    Start *start = argument;
    Guest *g = start->g;
    guest_self = start->thread;
    guest_self->tid = (int)syscall(SYS_gettid);
    pthread_sigmask(SIG_SETMASK, &start->mask, NULL); /* now there is a queue */
    sem_post(&start->ready); /* `start` is the creator's from here on */
    guest_lock(g);
    guest_run(g);
    return NULL;
}

int64_t guest_thread_create(Guest *g, uint64_t flags, uint64_t stack, uint64_t parent_tid,
                            uint64_t child_tid, uint64_t tls) {
    enum { SETTLS = 0x80000, PARENT_SETTID = 0x100000, CHILD_CLEARTID = 0x200000,
           CHILD_SETTID = 0x1000000 };
    int *parent = NULL, *child = NULL;
    if ((flags & PARENT_SETTID) && !(parent = guest_ptr(g, parent_tid, 4, GUEST_W)))
        return -EFAULT;
    if ((flags & (CHILD_SETTID | CHILD_CLEARTID)) &&
        !(child = guest_ptr(g, child_tid, 4, GUEST_W)))
        return -EFAULT;
    Start start = {.g = g, .thread = calloc(1, sizeof *start.thread)};
    if (!start.thread) return -ENOMEM;
    start.thread->allocated = 1;
    start.thread->state = *g->state; /* already past the SYSCALL */
    start.thread->state.registers[0] = 0;
    if (stack) start.thread->state.registers[4] = stack;
    if (flags & SETTLS) start.thread->state.segment_bases.fs = tls;
    if (flags & CHILD_CLEARTID) start.thread->clear_child_tid = child_tid;
    sem_init(&start.ready, 0, 0);
    if (!g->multi) { /* the only thread so far: the guest is free to take */
        g->multi = 1;
        guest_lock(g);
    }
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    pthread_t host;
    ++g->live_threads;
    sigset_t all;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &start.mask);
    const int rc = pthread_create(&host, &attributes, thread_start, &start);
    pthread_sigmask(SIG_SETMASK, &start.mask, NULL);
    pthread_attr_destroy(&attributes);
    if (rc) {
        --g->live_threads;
        sem_destroy(&start.ready);
        free(start.thread);
        return -rc;
    }
    while (sem_wait(&start.ready) && errno == EINTR) {}
    sem_destroy(&start.ready);
    /* The child cannot run before this thread gives up its turn. */
    const int tid = start.thread->tid;
    if (flags & PARENT_SETTID) *parent = tid;
    if (flags & CHILD_SETTID) *child = tid;
    return tid;
}

void guest_thread_exit(Guest *g) {
    if (guest_self->clear_child_tid) {
        uint32_t *word = guest_ptr(g, guest_self->clear_child_tid, 4, GUEST_W);
        if (word) {
            __atomic_store_n(word, 0, __ATOMIC_RELEASE);
            syscall(SYS_futex, word, FUTEX_WAKE, 1, NULL, NULL, 0);
        }
    }
    --g->live_threads;
    if (guest_self->allocated) free(guest_self);
    guest_unlock(g);
    pthread_exit(NULL);
}
