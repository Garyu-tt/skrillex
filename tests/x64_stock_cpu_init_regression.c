/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Execute the original loader's vendor dispatch and raw/active feature setup.
 * Vendor controls change only CPUID.0's three vendor-return registers at its
 * completed instruction boundary. They never seed a feature bit or ISA level. */
#include "skrillex/x64_aot.h"
#include "skrillex/x64_cpuid.h"
#include "skrillex/x64_run.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "fixtures/p1_ubuntu_cpu_init.h"

enum { PAGE = 4096, CODE = 0x18000, CODE_BYTES = 0xb000,
       DATA = 0x37000, STACK = 0x40000, GDT = 0x41000,
       START = 0x195e0, CLASSIFIED = 0x190ca, RAW_EDX = 0x37b30,
       ACTIVE_EDX = 0x37b40, ISA_LEVEL = 0x37c68,
       PROPERTY = 0x2268a, ACCEPT = 0x2269d, REJECT = 0x23334 };
#define BIAS UINT64_C(0x0000700000000000)
#define TABLE_PA UINT64_C(0x11000000)
#define CODE_PA UINT64_C(0x21000000)
#define DATA_PA UINT64_C(0x31000000)
#define STACK_PA UINT64_C(0x41000000)
#define GDT_PA UINT64_C(0x51000000)
#define BASELINE UINT32_C(0x07808101)

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    uint8_t tables[4 * PAGE], code[CODE_BYTES], data[PAGE], stack[PAGE], gdt[PAGE];
} Fixture;

static const SkrX64MmuConfig paging = {
    .cr3 = TABLE_PA, .physical_address_bits = 48, .write_protect = 1,
    .nx_enabled = 1, .allow_1g_pages = 1
};

static void put(const SkrMachine *m, uint64_t address, size_t width, uint64_t value) {
    assert(skr_machine_write_le(m, address, width, value) == SKR_MACHINE_OK);
}
static uint32_t data32(Fixture *f, unsigned offset) {
    uint64_t value;
    assert(skr_machine_read_le(&f->machine, DATA_PA + offset - DATA, 4, &value) == SKR_MACHINE_OK);
    return (uint32_t)value;
}
static void page(Fixture *f, unsigned offset, uint64_t physical, unsigned flags) {
    put(&f->machine, TABLE_PA + 3 * PAGE + ((BIAS + offset) >> 12 & 511) * 8,
        8, physical | flags);
}
static void init(Fixture *f) {
    memset(f, 0, sizeof *f);
    for (size_t i = 0; i < sizeof stock_cpu_spans / sizeof *stock_cpu_spans; ++i) {
        const struct StockCpuSpan *s = &stock_cpu_spans[i];
        assert(s->offset >= CODE && s->offset + s->size <= CODE + CODE_BYTES);
        memcpy(f->code + s->offset - CODE, s->bytes, s->size);
    }
    assert(skr_machine_map_ram(&f->machine, TABLE_PA, f->tables, sizeof f->tables, 3) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, CODE_PA, f->code, sizeof f->code,
           SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, DATA_PA, f->data, sizeof f->data, 3) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, STACK_PA, f->stack, sizeof f->stack, 3) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, GDT_PA, f->gdt, sizeof f->gdt, 3) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&f->lapic, &f->machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    for (unsigned level = 0; level < 3; ++level) {
        const uint64_t table = TABLE_PA + level * PAGE;
        const size_t index = (size_t)(((BIAS + CODE) >> (39 - 9 * level)) & 511);
        put(&f->machine, table + index * 8, 8, (table + PAGE) | 7);
    }
    for (unsigned offset = 0; offset < CODE_BYTES; offset += PAGE)
        page(f, CODE + offset, CODE_PA + offset, 5);
    page(f, DATA, DATA_PA, 7); page(f, STACK, STACK_PA, 7); page(f, GDT, GDT_PA, 3);
    put(&f->machine, GDT_PA + 8, 8, UINT64_C(0x00af9a000000ffff));
    put(&f->machine, GDT_PA + 16, 8, UINT64_C(0x00cf92000000ffff));
    put(&f->machine, GDT_PA + 24, 8, UINT64_C(0x00affa000000ffff));
    put(&f->machine, GDT_PA + 32, 8, UINT64_C(0x00cff2000000ffff));
    /* These raw/active and auxiliary fields are zero in the original ELF.
     * No generated CPUID feature state is written by the test. */
    assert(!data32(f, RAW_EDX) && !data32(f, ACTIVE_EDX) && !data32(f, ISA_LEVEL));
}
static SkrX64RunStatus step(Fixture *f, SkrX64SystemState *state,
                            SkrX64RunMode mode, SkrX64RunResult *result) {
    const SkrX64SystemConfig config = {.lapic = &f->lapic, .idt = {
        .cs = 8, .ss = 16, .gdtr_base = BIAS + GDT, .gdtr_limit = 39, .gdtr_loaded = 1
    }};
    return skr_x64_run_system(&f->machine, &paging, &config, BIAS + CODE,
                             CODE_BYTES, state, 1, mode, result);
}
static int original_instruction(uint64_t pc) {
    for (size_t i = 0; i < sizeof stock_cpu_spans / sizeof *stock_cpu_spans; ++i)
        if (pc >= BIAS + stock_cpu_spans[i].offset &&
            pc < BIAS + stock_cpu_spans[i].offset + stock_cpu_spans[i].size) return 1;
    return 0;
}
static int intel_vendor(SkrX64CpuidResult v) {
    return v.ebx == UINT32_C(0x756e6547) && v.edx == UINT32_C(0x49656e69) &&
           v.ecx == UINT32_C(0x6c65746e);
}
static void check(SkrX64RunMode mode, unsigned control) {
    Fixture f; init(&f);
    SkrX64SystemState state = {
        .rip = BIAS + START, .registers = {[4] = BIAS + STACK + PAGE - 8},
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED, .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = 27, .ss = 35, .segments_loaded = 1
    };
    const SkrX64CpuidResult actual = skr_x64_cpuid(&paging, 0, 0);
    const uint32_t edx = skr_x64_cpuid(&paging, 1, 0).edx;
    const int intel = control == 2 || (!control && intel_vendor(actual));
    uint32_t queries[16] = {0}, subleaves[16] = {0}, branches[16] = {0};
    unsigned query_count = 0, leaf1_count = 0, branch_count = 0;
    unsigned unknown_branch = 0, intel_branch = 0, steps = 0;
    SkrX64RunResult result;
    while (state.rip != BIAS + CLASSIFIED && steps < 512) {
        const uint64_t pc = state.rip;
        assert(original_instruction(pc));
        static const uint32_t checkpoints[] = {START, 0x19616, 0x197a0,
            0x1a078, 0x1a099, 0x1a89e, 0x19642, 0x1a3f8, 0x18400,
            0x18415, 0x18ef0, 0x190b5, 0x190c4};
        for (size_t i = 0; i < sizeof checkpoints / sizeof *checkpoints; ++i)
            if (pc == BIAS + checkpoints[i]) {
                assert(branch_count < sizeof branches / sizeof *branches);
                branches[branch_count++] = checkpoints[i];
            }
        const size_t offset = (size_t)(pc - BIAS - CODE);
        const int cpuid = f.code[offset] == 0x0f && f.code[offset + 1] == 0xa2;
        if (cpuid) {
            assert(query_count < sizeof queries / sizeof *queries);
            subleaves[query_count] = (uint32_t)state.registers[1];
            queries[query_count++] = (uint32_t)state.registers[0];
            leaf1_count += (uint32_t)state.registers[0] == 1;
        }
        unknown_branch += pc == BIAS + 0x19642;
        intel_branch += pc == BIAS + 0x1a3f8;
        const SkrX64RunStatus status = step(&f, &state, mode, &result);
        if (status != SKR_X64_RUN_BUDGET_EXHAUSTED) {
            fprintf(stderr, "loader init failed at %" PRIx64 " status=%u ir=%u\n",
                    pc - BIAS, (unsigned)status, (unsigned)result.ir_status);
        }
        assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1);
        assert(!result.mmio_accesses && !result.exception_entries && !result.interrupt_entries);
        if (pc == BIAS + 0x19616 && control) {
            /* Test-only causal control: original CPUID executed, feature EAX
             * and every later query stay unchanged. Only vendor words vary. */
            state.registers[3] = control == 2 ? UINT32_C(0x756e6547) : UINT32_C(0x69726b53);
            state.registers[2] = control == 2 ? UINT32_C(0x49656e69) : UINT32_C(0x78656c6c);
            state.registers[1] = control == 2 ? UINT32_C(0x6c65746e) : UINT32_C(0x21555043);
        }
        ++steps;
    }
    assert(state.rip == BIAS + CLASSIFIED);
    const uint32_t raw = data32(&f, RAW_EDX), active = data32(&f, ACTIVE_EDX);
    const uint32_t level = data32(&f, ISA_LEVEL);
    assert(raw == (intel ? edx : 0));
    assert(active == (intel ? edx & UINT32_C(0x17888110) : 0));
    assert(level == (uint32_t)(intel && (edx & BASELINE) == BASELINE));
    assert(leaf1_count == (unsigned)intel && intel_branch == (unsigned)intel);
    assert(unknown_branch == (unsigned)!intel);
    static const uint32_t unknown_queries[] = {0, 7, 7};
    static const uint32_t intel_queries[] = {0, 1, 7, 7, 0x80000000, 0x80000001, 0x80000007, 0x80000008};
    const size_t wanted_queries = intel ? sizeof intel_queries : sizeof unknown_queries;
    assert(query_count * sizeof *queries == wanted_queries);
    assert(!memcmp(queries, intel ? intel_queries : unknown_queries, wanted_queries));
    assert(subleaves[intel ? 2 : 1] == 0 && subleaves[intel ? 3 : 2] == 1);
    static const uint32_t unknown_path[] = {START, 0x19616, 0x197a0, 0x1a078,
        0x1a099, 0x1a89e, 0x19642, 0x18ef0, 0x190b5, 0x190c4};
    static const uint32_t intel_path[] = {START, 0x19616, 0x1a3f8, 0x18400,
        0x18415, 0x18ef0, 0x190b5, 0x190c4};
    const size_t wanted_path = intel ? sizeof intel_path : sizeof unknown_path;
    assert(branch_count * sizeof *branches == wanted_path);
    assert(!memcmp(branches, intel ? intel_path : unknown_path, wanted_path));

    /* The original property branch consumes the level just produced by the
     * original initializer. Synthetic link-map metadata carries libc's exact
     * GNU_PROPERTY_X86_ISA_1_NEEDED=1; feature state remains untouched. */
    put(&f.machine, DATA_PA + 0x360, 4, 1);
    state.rip = BIAS + PROPERTY; state.registers[7] = level; state.registers[2] = BIAS + DATA;
    for (unsigned i = 0; i < 4; ++i) {
        assert(step(&f, &state, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && !result.exception_entries && !result.mmio_accesses);
    }
    assert(state.rip == BIAS + (level & 1 ? ACCEPT : REJECT));
    for (size_t i = 0; i < sizeof stock_cpu_spans / sizeof *stock_cpu_spans; ++i)
        assert(!memcmp(f.code + stock_cpu_spans[i].offset - CODE,
                       stock_cpu_spans[i].bytes, stock_cpu_spans[i].size));
    printf("{\"witness\":\"original Ubuntu loader CPU initializer\",\"mode\":%u,"
           "\"control\":%u,\"intel_branch\":%d,\"declared_edx\":\"%08" PRIx32 "\","
           "\"raw_edx\":\"%08" PRIx32 "\",\"active_edx\":\"%08" PRIx32 "\","
           "\"isa_1\":%u,\"init_instructions\":%u,\"cpuid_queries\":[",
           (unsigned)mode, control, intel, edx, raw, active, level, steps);
    for (unsigned i = 0; i < query_count; ++i) printf("%s%u", i ? "," : "", queries[i]);
    printf("],\"branch_checkpoints\":[");
    for (unsigned i = 0; i < branch_count; ++i)
        printf("%s\"%x\"", i ? "," : "", branches[i]);
    puts("]}");
#ifdef SKR_DIAGNOSTIC_PROBE_AMD64_V1
    /* Production probe identity must pass the complete original initializer.
     * The old unknown-vendor profile fails here despite all baseline bits. */
    fflush(stdout);
    if (!control) assert(intel && raw == edx && level == 1);
#endif
}
int main(void) {
    static const unsigned controls[] = {1, 2, 0};
    for (size_t i = 0; i < 3; ++i) check(SKR_X64_RUN_REFERENCE, controls[i]);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        for (size_t i = 0; i < 3; ++i) check(SKR_X64_RUN_NATIVE, controls[i]);
    puts("Original loader vendor/raw/active/ISA path: PASS");
    return 0;
}
