/* SPDX-License-Identifier: GPL-3.0-or-later */
/* One x86-64 Linux process inside an ARM64 Linux process. Guest virtual
 * addresses are offsets into one host reservation; guest page tables carry the
 * guest's permissions, and the guest's file descriptors are the host's. */
#ifndef SKR_RUNTIME_GUEST_H
#define SKR_RUNTIME_GUEST_H

#include "engine.h"
#include <stdio.h>

#define GUEST_PAGE UINT64_C(4096)
/* Guest protection bits, as in the x86-64 and ARM64 PROT_*. */
enum { GUEST_R = 1, GUEST_W = 2, GUEST_X = 4, GUEST_MAPPED = 8,
       GUEST_SHARED = 16 }; /* another mapping may change these bytes */

typedef struct GuestThread {
    SkrX64SystemState state;
    uint64_t clear_child_tid; /* zeroed and woken when the thread exits */
    int tid;
    int allocated;
} GuestThread;

typedef struct Guest {
    uint8_t *ram;         /* guest address 0 */
    uint64_t size;        /* bytes of guest user space */
    uint8_t *system;      /* GDT, system-call stub and page tables */
    uint64_t system_size;
    uint8_t *prot;        /* one byte per user page */
    uint64_t mapping_generation; /* changes with the guest page tables */
    uint64_t brk_base, brk_end, brk_limit;
    uint64_t mmap_low, mmap_top; /* allocation window, searched downwards */

    SkrMachine machine;
    SkrX64MmuConfig paging;
    SkrX64SystemConfig config;
    SkrX64SystemState *state; /* of the thread that has the turn */
    unsigned multi;           /* more than one thread has existed: take turns */
    unsigned live_threads;

    const char *root;     /* prefix for guest absolute paths, or NULL */
    char exe[4096];       /* guest path of the running program */
    int trace;            /* 1: unknown system calls, 2: all of them */
    int exited, status;
    uint64_t syscalls, instructions, runs;
} Guest;

/* Memory. Addresses and lengths are page aligned unless noted. */
int guest_init(Guest *g, uint64_t size);
void guest_reset(Guest *g); /* drop every mapping, for execve */
uint64_t guest_find(Guest *g, uint64_t length);
void guest_set_prot(Guest *g, uint64_t address, uint64_t length, unsigned prot);
int guest_range_free(const Guest *g, uint64_t address, uint64_t length);
/* Host pointer for [address, address+length) if every byte has `need`. */
void *guest_ptr(const Guest *g, uint64_t address, uint64_t length, unsigned need);
const char *guest_string(const Guest *g, uint64_t address);

int guest_load(Guest *g, const char *path, char *const argv[], char *const envp[]);
/* Host path for a guest path: under the root when it exists there. */
const char *guest_path(const Guest *g, const char *path, char *buffer, size_t size);
void guest_syscall(Guest *g);

/* threads.c */
extern _Thread_local GuestThread *guest_self;
void guest_lock(Guest *g); /* wait for the turn; g->state becomes this thread's */
void guest_unlock(Guest *g);
int guest_contended(void); /* for the holder: is somebody waiting? */
void guest_forked(Guest *g);
int64_t guest_thread_create(Guest *g, uint64_t flags, uint64_t stack, uint64_t parent_tid,
                            uint64_t child_tid, uint64_t tls);
_Noreturn void guest_thread_exit(Guest *g); /* not the last one */
/* main.c: run the current thread until the program ends. */
_Noreturn void guest_run(Guest *g);
/* SkrX64SystemConfig.host_system_call: the calls that leave mappings and
 * segment bases alone. */
int guest_syscall_in_run(void *context, uint64_t *registers);

#endif
