/* SPDX-License-Identifier: GPL-3.0-or-later */
/* thread_bench <parallel|mutex|create> [threads]: prints a checksum on stdout. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static uint64_t shared;
static int threads = 4;

static void *parallel(void *argument) { /* independent integer work */
    uint32_t table[4096];
    uint64_t x = (uintptr_t)argument + 1;
    for (int i = 0; i < 4096; ++i) table[i] = (uint32_t)(i * 2654435761u);
    const long rounds = 40000000 / threads;
    for (long i = 0; i < rounds; ++i) {
        x ^= x << 13; x ^= x >> 7; x ^= x << 17;
        table[x & 4095] += (uint32_t)(x >> 32);
        x += table[(x >> 20) & 4095];
    }
    return (void *)(uintptr_t)x;
}

static void *contended(void *argument) { /* a short critical section */
    const long rounds = 1000000 / threads;
    for (long i = 0; i < rounds; ++i) {
        pthread_mutex_lock(&mutex);
        shared += (uint64_t)i ^ (uintptr_t)argument;
        pthread_mutex_unlock(&mutex);
    }
    return NULL;
}

static void *nothing(void *argument) { return argument; }

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "parallel";
    if (argc > 2) threads = atoi(argv[2]);
    if (threads < 1 || threads > 64) return 2;
    pthread_t thread[64];
    uint64_t sum = 0;
    if (!strcmp(mode, "create")) {
        for (uintptr_t i = 0; i < 5000; ++i) {
            void *result;
            if (pthread_create(&thread[0], NULL, nothing, (void *)i)) return 1;
            pthread_join(thread[0], &result);
            sum += (uintptr_t)result;
        }
    } else {
        void *(*work)(void *) = strcmp(mode, "mutex") ? parallel : contended;
        for (uintptr_t i = 0; i < (uintptr_t)threads; ++i)
            if (pthread_create(&thread[i], NULL, work, (void *)i)) return 1;
        for (int i = 0; i < threads; ++i) {
            void *result;
            pthread_join(thread[i], &result);
            sum ^= (uintptr_t)result;
        }
        sum ^= shared;
    }
    printf("%s %d %016llx\n", mode, threads, (unsigned long long)sum);
    return 0;
}
