/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Small hosted throughput probe, not a Linux boot profile. */
#define _POSIX_C_SOURCE 200809L
#define main stack_regression_main
#include "x64_system_stack_regression.c"
#undef main

#include <time.h>

typedef struct BenchCase {
    const char *name;
    uint8_t bytes[24];
    size_t length;
    unsigned width, copy, scalar;
} BenchCase;

static const BenchCase cases[] = {
    {"rep-stosb", {0xf3,0xaa}, 2, 1, 0, 0},
    {"rep-stosq", {0xf3,0x48,0xab}, 3, 8, 0, 0},
    {"rep-movsb", {0xf3,0xa4}, 2, 1, 1, 0},
    {"rep-movsq", {0xf3,0x48,0xa5}, 3, 8, 1, 0},
    {"scalar-stosb", {0x88,0x07,0x48,0x83,0xc7,1,0x48,0x83,0xe9,1,0x75,0xf4}, 12, 1, 0, 1},
    {"scalar-stosq", {0x48,0x89,0x07,0x48,0x83,0xc7,8,0x48,0x83,0xe9,1,0x75,0xf3}, 13, 8, 0, 1},
    {"scalar-movsb", {0x8a,0x16,0x88,0x17,0x48,0x83,0xc6,1,0x48,0x83,0xc7,1,0x48,0x83,0xe9,1,0x75,0xee}, 18, 1, 1, 1},
    {"scalar-movsq", {0x48,0x8b,0x16,0x48,0x89,0x17,0x48,0x83,0xc6,8,0x48,0x83,0xc7,8,0x48,0x83,0xe9,1,0x75,0xec}, 20, 8, 1, 1}
};

static double now(void) {
    struct timespec value;
    assert(clock_gettime(CLOCK_MONOTONIC, &value) == 0);
    return (double)value.tv_sec + (double)value.tv_nsec / 1e9;
}

static void check_bytes(const Fixture *fixture, const BenchCase *test) {
    for (size_t byte = 0; byte < PAGE; ++byte) {
        uint8_t expected = test->copy ? fixture->stack[0][byte] :
            (uint8_t)(UINT64_C(0x8877665544332211) >> (8 * (byte % test->width)));
        assert(fixture->stack[1][byte] == expected);
    }
}

static void guest_case(const BenchCase *test) {
    enum { SAMPLES = 3 };
    unsigned rounds = 32;
    Fixture fixture;
    init_fixture(&fixture);
    memcpy(fixture.code, test->bytes, test->length);
    for (size_t byte = 0; byte < PAGE; ++byte) fixture.stack[0][byte] = (uint8_t)(byte * 29 + 7);
    double samples[SAMPLES];
    size_t calls = 0, retired = 0;
    for (unsigned sample = 0; sample < SAMPLES; ++sample) {
      for (;;) {
        calls = retired = 0;
        const double start = now();
        for (unsigned round = 0; round < rounds; ++round) {
            SkrX64SystemState state = initial_state(CODE_VA, STACK_VA0 + PAGE / 2, 0);
            state.rflags &= ~(RFLAGS_DF | SKR_X64_INTERRUPT_RFLAGS_IF);
            state.registers[0] = UINT64_C(0x8877665544332211);
            state.registers[1] = PAGE / test->width;
            state.registers[6] = STACK_VA0;
            state.registers[7] = STACK_VA1;
            size_t remaining = test->scalar ? (test->copy ? 6 : 4) * state.registers[1] : 1;
            while (remaining) {
                SkrX64RunResult result;
                assert(run(&fixture, &state, remaining, SKR_X64_RUN_REFERENCE, &result) ==
                       SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions <= remaining);
                remaining -= result.instructions;
                retired += result.instructions;
                ++calls;
            }
            assert(state.rip == CODE_VA + test->length);
            assert(state.registers[1] == 0 && state.registers[7] == STACK_VA1 + PAGE);
            assert(state.registers[6] == STACK_VA0 + (test->copy ? PAGE : 0));
        }
        samples[sample] = now() - start;
        check_bytes(&fixture, test);
        /* Calibrate the faster implementation too; avoid microsecond samples. */
        if (!sample && samples[sample] < 0.025 && rounds < (1u << 20)) {
            rounds *= 2;
            continue;
        }
        break;
      }
    }
    for (unsigned a = 0; a < SAMPLES; ++a)
        for (unsigned b = a + 1; b < SAMPLES; ++b)
            if (samples[b] < samples[a]) { double t = samples[a]; samples[a] = samples[b]; samples[b] = t; }
    printf("guest,%s,bytes=%llu,median_s=%.6f,mib_per_s=%.6f,calls=%zu,retired=%zu,min_s=%.6f,max_s=%.6f\n",
           test->name, (unsigned long long)rounds * PAGE, samples[1], ((double)rounds * PAGE / 1048576) / samples[1],
           calls, retired, samples[0], samples[2]);
}

#if defined(__x86_64__)
static void native_case(const BenchCase *test) {
    if (test->scalar) return;
    enum { ROUNDS = 65536 };
    Fixture fixture;
    init_fixture(&fixture);
    for (size_t byte = 0; byte < PAGE; ++byte) fixture.stack[0][byte] = (uint8_t)(byte * 29 + 7);
    const double start = now();
    for (unsigned round = 0; round < ROUNDS; ++round) {
        void *destination = fixture.stack[1];
        const void *source = fixture.stack[0];
        size_t count = PAGE / test->width;
        const uint64_t value = UINT64_C(0x8877665544332211);
        if (test->copy && test->width == 1)
            __asm__ volatile("cld; rep movsb" : "+D"(destination), "+S"(source), "+c"(count) : : "memory", "cc");
        else if (test->copy)
            __asm__ volatile("cld; rep movsq" : "+D"(destination), "+S"(source), "+c"(count) : : "memory", "cc");
        else if (test->width == 1)
            __asm__ volatile("cld; rep stosb" : "+D"(destination), "+c"(count) : "a"(value) : "memory", "cc");
        else
            __asm__ volatile("cld; rep stosq" : "+D"(destination), "+c"(count) : "a"(value) : "memory", "cc");
        assert(count == 0 && destination == fixture.stack[1] + PAGE);
    }
    const double seconds = now() - start;
    check_bytes(&fixture, test);
    printf("native,%s,bytes=%u,seconds=%.6f,mib_per_s=%.3f\n", test->name, ROUNDS * PAGE,
           seconds, ((double)ROUNDS * PAGE / 1048576) / seconds);
}
#endif

int main(void) {
    for (size_t row = 0; row < sizeof cases / sizeof cases[0]; ++row) {
        guest_case(&cases[row]);
#if defined(__x86_64__)
        native_case(&cases[row]);
#endif
    }
    puts("REP benchmark correctness: PASS (hosted reference; repeated 4 KiB working set)");
    return 0;
}
