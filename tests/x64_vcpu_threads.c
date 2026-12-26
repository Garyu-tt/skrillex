/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Two threads run translated code at once, each with its own cache and TLB. */
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "skrillex/x64_run.h"

#define GUEST_PC UINT64_C(0x00100000)
enum { ROUNDS = 200, LOOPS = 5000 };

typedef struct Vcpu {
    pthread_barrier_t *start;
    uint8_t step;
    unsigned long long total;
} Vcpu;

static void *run(void *opaque) {
    Vcpu *vcpu = opaque;
    const uint8_t code[] = {
        0x48, 0xc7, 0xc0, 0, 0, 0, 0,          /* mov rax,0 */
        0x48, 0xc7, 0xc1, LOOPS & 0xff, LOOPS >> 8, 0, 0, /* mov rcx,LOOPS */
        0x48, 0x83, 0xc0, vcpu->step,          /* add rax,step */
        0x48, 0xff, 0xc9,                      /* dec rcx */
        0x75, 0xf7,                            /* jnz the add */
        0xc3                                   /* ret */
    };
    pthread_barrier_wait(vcpu->start);
    for (unsigned round = 0; round < ROUNDS; ++round) {
        SkrX64RunResult result;
        const SkrX64RunStatus status = skr_x64_run_code(code, sizeof code,
            GUEST_PC, GUEST_PC, 4 * LOOPS, SKR_X64_RUN_NATIVE, &result);
        assert(status == SKR_X64_RUN_OK);
        assert(result.machine.registers[0] == (uint64_t)vcpu->step * LOOPS);
        vcpu->total += result.machine.registers[0];
    }
    return NULL;
}

int main(void) {
    pthread_barrier_t start;
    assert(!pthread_barrier_init(&start, NULL, 2));
    Vcpu vcpu[2] = {{&start, 3, 0}, {&start, 5, 0}};
    pthread_t other;
    assert(!pthread_create(&other, NULL, run, &vcpu[1]));
    run(&vcpu[0]);
    assert(!pthread_join(other, NULL));
    assert(vcpu[0].total == 3ull * LOOPS * ROUNDS);
    assert(vcpu[1].total == 5ull * LOOPS * ROUNDS);
    puts("two vCPU threads ran translated code side by side PASS");
    return 0;
}
