/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Threads with results that do not depend on the schedule. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { THREADS = 8, ROUNDS = 20000 };

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t full = PTHREAD_COND_INITIALIZER, empty = PTHREAD_COND_INITIALIZER;
static pthread_barrier_t barrier;
static atomic_long atomic_total;
static long locked_total;
static __thread long local_total = 7;
static __thread char local_text[64];
static int queue[4], queued, head;
static sem_t tokens;

static void *worker(void *argument) {
    const long id = (long)argument;
    snprintf(local_text, sizeof local_text, "thread %ld", id);
    errno = 100 + (int)id;
    pthread_barrier_wait(&barrier);
    for (long i = 0; i < ROUNDS; ++i) {
        atomic_fetch_add(&atomic_total, i ^ id);
        local_total += i + id;
        if (i % 16 == 0) {
            pthread_mutex_lock(&mutex);
            locked_total += id + 1;
            pthread_mutex_unlock(&mutex);
        }
    }
    void *block = malloc(100000 + (size_t)id * 4096);
    memset(block, (int)id, 100000);
    const int sum = ((unsigned char *)block)[99999];
    free(block);
    if (errno != 100 + (int)id && errno != 0) return NULL;
    char expected[64];
    snprintf(expected, sizeof expected, "thread %ld", id);
    if (strcmp(expected, local_text) || sum != id) return NULL;
    return (void *)(local_total * 3 + id);
}

static void *consumer(void *argument) {
    long sum = 0;
    for (;;) {
        pthread_mutex_lock(&mutex);
        while (!queued) pthread_cond_wait(&empty, &mutex);
        const int value = queue[head];
        head = (head + 1) % 4;
        --queued;
        pthread_cond_signal(&full);
        pthread_mutex_unlock(&mutex);
        if (value < 0) break;
        sum += value;
    }
    (void)argument;
    pthread_exit((void *)sum);
}

static void put(int value) {
    pthread_mutex_lock(&mutex);
    while (queued == 4) pthread_cond_wait(&full, &mutex);
    queue[(head + queued++) % 4] = value;
    pthread_cond_signal(&empty);
    pthread_mutex_unlock(&mutex);
}

/* One thread spins on memory the other writes: both have to keep running. */
static atomic_int flag, answered;
static void *spinner(void *argument) {
    while (!atomic_load_explicit(&flag, memory_order_acquire)) {}
    atomic_store(&answered, 1);
    return argument;
}

/* A thread blocked in read() must not stop the others. */
static int pipe_ends[2];
static void *reader(void *argument) {
    char byte = 0;
    if (read(pipe_ends[0], &byte, 1) != 1) return NULL;
    sem_post(&tokens);
    (void)argument;
    return (void *)(long)byte;
}

static void *detached(void *argument) {
    sem_post(&tokens);
    return argument;
}

int main(void) {
    pthread_t thread[THREADS];
    pthread_barrier_init(&barrier, NULL, THREADS);
    for (int round = 0; round < 3; ++round) {
        for (long i = 0; i < THREADS; ++i)
            if (pthread_create(&thread[i], NULL, worker, (void *)i)) return 1;
        for (int i = 0; i < THREADS; ++i) {
            void *result;
            if (pthread_join(thread[i], &result)) return 2;
            printf("round %d thread %d: %ld\n", round, i, (long)result);
        }
    }
    printf("atomic %ld locked %ld main tls %ld\n", atomic_load(&atomic_total), locked_total,
           local_total);

    pthread_create(&thread[0], NULL, consumer, NULL);
    for (int i = 0; i < 5000; ++i) put(i);
    put(-1);
    void *result;
    pthread_join(thread[0], &result);
    printf("queue %ld\n", (long)result);

    pthread_create(&thread[0], NULL, spinner, NULL);
    atomic_store_explicit(&flag, 1, memory_order_release);
    while (!atomic_load(&answered)) {}
    pthread_join(thread[0], NULL);
    puts("spin ok");

    sem_init(&tokens, 0, 0);
    if (pipe(pipe_ends)) return 3;
    pthread_create(&thread[0], NULL, reader, NULL);
    usleep(20000);
    if (write(pipe_ends[1], "x", 1) != 1) return 4;
    sem_wait(&tokens);
    pthread_join(thread[0], &result);
    printf("pipe %ld\n", (long)result);

    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    for (int i = 0; i < 100; ++i) {
        if (pthread_create(&thread[0], &attributes, detached, NULL)) return 5;
        sem_wait(&tokens);
    }
    puts("detached ok");
    fflush(stdout);
    /* Leaving with a thread still blocked. */
    pthread_create(&thread[0], NULL, reader, NULL);
    usleep(1000);
    return 0;
}
