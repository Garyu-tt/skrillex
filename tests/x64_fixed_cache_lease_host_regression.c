/* SPDX-License-Identifier: GPL-3.0-or-later */
/* POSIX host-only lease test. Run from the repository root:
 * cc -std=c11 -O2 -pthread -Iinclude -Isource tests/x64_fixed_cache_lease_host_regression.c -o /tmp/lease-test
 * /tmp/lease-test
 * This exercises the atomic call lease, not concurrent session lifecycle. */
#define _POSIX_C_SOURCE 200809L
#include "x64_native_fixed_cache.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

#define REQUIRE(x) do { if (!(x)) { fprintf(stderr, "lease check failed: %s\n", #x); abort(); } } while (0)
enum { ROUNDS = 4096 };
static SkrX64FixedCacheLease lease;
static pthread_barrier_t barrier;
static atomic_uint owners;
static atomic_uint successes;

static void rendezvous(void) {
    int rc = pthread_barrier_wait(&barrier);
    REQUIRE(rc == 0 || rc == PTHREAD_BARRIER_SERIAL_THREAD);
}

static void *contend(void *unused) {
    (void)unused;
    for (unsigned round = 0; round < ROUNDS; ++round) {
        rendezvous();
        int acquired = skr_x64_fixed_cache_acquire(&lease);
        if (acquired) {
            REQUIRE(atomic_fetch_add(&owners, 1) == 0);
            atomic_fetch_add(&successes, 1);
        }
        /* Neither contender can release until both attempts complete. */
        rendezvous();
        REQUIRE(atomic_load(&owners) == 1);
        REQUIRE(!skr_x64_fixed_cache_acquire(&lease));
        rendezvous();
        if (acquired) {
            REQUIRE(atomic_fetch_sub(&owners, 1) == 1);
            skr_x64_fixed_cache_release(&lease);
        }
        rendezvous();
        REQUIRE(atomic_load(&owners) == 0);
    }
    return NULL;
}

int main(void) {
    pthread_t workers[2];
    REQUIRE(pthread_barrier_init(&barrier, NULL, 2) == 0);
    for (unsigned i = 0; i < 2; ++i)
        REQUIRE(pthread_create(&workers[i], NULL, contend, NULL) == 0);
    for (unsigned i = 0; i < 2; ++i)
        REQUIRE(pthread_join(workers[i], NULL) == 0);
    REQUIRE(pthread_barrier_destroy(&barrier) == 0);
    REQUIRE(atomic_load(&successes) == ROUNDS);
    REQUIRE(skr_x64_fixed_cache_acquire(&lease));
    skr_x64_fixed_cache_release(&lease);
    printf("fixed cache lease: %u contended rounds PASS\n", (unsigned)ROUNDS);
    return 0;
}
