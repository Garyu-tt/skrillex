/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Two vCPU threads on one guest RAM: LOCK and XCHG must not lose updates. */
#ifdef NDEBUG
#error This test requires assertions
#endif
#define main existing_mmu_controls_main
#include "x64_system_mmu_controls_regression.c"
#undef main
#include <pthread.h>

enum { LOOPS = 20000, COUNTERS = 0x100 /* from the data page */ };
#define SHARED_PA UINT64_C(0x860000000)
/* Page aligned in host memory, as guest RAM is. */
static __attribute__((aligned(PAGE_SIZE))) uint8_t shared[PAGE_SIZE];

static const uint8_t program[] = {
    0x48, 0xc7, 0xc1, LOOPS & 0xff, (LOOPS >> 8) & 0xff, 0, 0, /* mov rcx,LOOPS */
    /* again: */
    0xf0, 0x48, 0xff, 0x03,             /* lock inc qword [rbx] */
    0xb8, 1, 0, 0, 0,                   /* mov eax,1 */
    0xf0, 0x48, 0x0f, 0xc1, 0x43, 0x08, /* lock xadd [rbx+8],rax */
    0x48, 0x8b, 0x43, 0x10,             /* mov rax,[rbx+16] */
    0x48, 0x8d, 0x50, 0x01,             /* retry: lea rdx,[rax+1] */
    0xf0, 0x48, 0x0f, 0xb1, 0x53, 0x10, /* lock cmpxchg [rbx+16],rdx */
    0x75, 0xf4,                         /* jnz retry */
    0xb8, 1, 0, 0, 0,                   /* take: mov eax,1 */
    0x87, 0x43, 0x18,                   /* xchg [rbx+24],eax */
    0x85, 0xc0,                         /* test eax,eax */
    0x75, 0xf4,                         /* jnz take */
    0x48, 0x8b, 0x53, 0x20,             /* mov rdx,[rbx+32] */
    0x48, 0xff, 0xc2,                   /* inc rdx */
    0x48, 0x89, 0x53, 0x20,             /* mov [rbx+32],rdx */
    0xc7, 0x43, 0x18, 0, 0, 0, 0,       /* mov dword [rbx+24],0 */
    0xf0, 0xff, 0x43, 0x41,             /* lock inc dword [rbx+0x41]: within a qword */
    0xf0, 0x83, 0x43, 0x4e, 0x01,       /* lock add dword [rbx+0x4e],1: split */
    0x48, 0xff, 0xc9,                   /* dec rcx */
    0x75, 0xb5,                         /* jnz again */
    0xf4                                /* hlt */
};

typedef struct Vcpu {
    Fixture *fixture;
    pthread_barrier_t *start;
} Vcpu;

static void *run_vcpu(void *opaque) {
    Vcpu *vcpu = opaque;
    SkrX64SystemState state = initial_state(0, CODE_VA);
    state.registers[3] = DATA_VA + COUNTERS;
    state.rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    pthread_barrier_wait(vcpu->start);
    while (!state.halted) {
        SkrX64RunResult result;
        const SkrX64RunStatus status = run(vcpu->fixture, &prepared, &state,
                                           100000, SKR_X64_RUN_NATIVE, &result);
        if (status != SKR_X64_RUN_BUDGET_EXHAUSTED && status != SKR_X64_RUN_HALTED) {
            fprintf(stderr, "vCPU stopped: %s at %llx\n", skr_x64_run_status_name(status),
                    (unsigned long long)result.guest_pc);
            assert(0);
        }
    }
    assert(!state.registers[1]);
    return NULL;
}

static uint64_t counter(unsigned offset, unsigned width) {
    uint64_t value = 0;
    memcpy(&value, shared + COUNTERS + offset, width);
    return value;
}

int main(void) {
    static Fixture fixture;
    Fixture *f = &fixture;
    init_fixture(f);
    memcpy(f->control, program, sizeof program);
    assert(skr_machine_map_ram(&f->machine, SHARED_PA, shared, sizeof shared,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    write64(&f->machine, leaf_address(DATA_VA), SHARED_PA | PTE_PRESENT | PTE_WRITE);
    pthread_barrier_t start;
    assert(!pthread_barrier_init(&start, NULL, 2));
    Vcpu vcpu[2] = {{f, &start}, {f, &start}};
    pthread_t other;
    assert(!pthread_create(&other, NULL, run_vcpu, &vcpu[1]));
    run_vcpu(&vcpu[0]);
    assert(!pthread_join(other, NULL));
    const uint64_t expected = 2 * LOOPS;
    const struct { const char *name; unsigned offset, width; } counters[] = {
        {"lock inc", 0, 8}, {"lock xadd", 8, 8}, {"lock cmpxchg", 16, 8},
        {"xchg spinlock", 32, 8}, {"misaligned lock inc", 0x41, 4}, {"split lock add", 0x4e, 4}
    };
    int lost = 0;
    for (size_t i = 0; i < sizeof counters / sizeof counters[0]; ++i) {
        const uint64_t value = counter(counters[i].offset, counters[i].width);
        if (value != expected) {
            printf("%s: %llu of %llu\n", counters[i].name, (unsigned long long)value,
                   (unsigned long long)expected);
            lost = 1;
        }
    }
    assert(!lost);
    puts("two vCPU threads lost no locked update PASS");
    return 0;
}
