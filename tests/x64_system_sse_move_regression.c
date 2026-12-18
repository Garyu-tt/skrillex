/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../source/x64_lift_internal.h"
#include "skrillex/x64_cpuid.h"
#include "skrillex/x64_run.h"

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static const uint8_t physical_movd[] = {0x66,0x0f,0x6e,0x44,0x24,0x64};
static const uint8_t physical_movq[] = {0xf3,0x0f,0x7e,0x05,0x9b,0xc4,0x14,0x00};
static const uint8_t physical_movq_gpr[] = {0x66,0x48,0x0f,0x6e,0xc0};
static const uint8_t physical_movdqu[] = {0xf3,0x0f,0x6f,0x40,0x20};
#define CODE_VA UINT64_C(0x4a8000)
#define WITNESS_PC (CODE_VA + 0x45)

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
enum { PAGE = 4096, CODE_PAGES = 2, DATA_PAGES = 2,
       KERNEL_CS = 8, KERNEL_SS = 16, USER_CS = 27, USER_SS = 35,
       GDT_OFFSET = 0, IDT_OFFSET = 0x100, TSS_OFFSET = 0x300,
       TSS_SELECTOR = 40, HANDLER_OFFSET = 0x300 };
#define TABLE_PA UINT64_C(0x110000000)
#define CODE_PA UINT64_C(0x120000000)
#define DATA_PA UINT64_C(0x230000000)
#define META_PA UINT64_C(0x340000000)
#define STACK_PA UINT64_C(0x450000000)
#define MMIO_PA UINT64_C(0x560000000)
#define DATA_VA (CODE_VA + CODE_PAGES * PAGE)
#define META_VA (DATA_VA + DATA_PAGES * PAGE)
#define STACK_VA (META_VA + PAGE)
#define PTE_P UINT64_C(1)
#define PTE_W (UINT64_C(1) << 1)
#define PTE_U (UINT64_C(1) << 2)
#define PTE_A (UINT64_C(1) << 5)
#define PTE_D (UINT64_C(1) << 6)
#define PTE_NX (UINT64_C(1) << 63)

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    SkrX64MmuConfig paging;
    uint8_t tables[4 * PAGE], code[CODE_PAGES * PAGE], data[DATA_PAGES * PAGE];
    uint8_t meta[PAGE], stack[PAGE];
    unsigned mmio_calls;
} Fixture;

static size_t table_offset(unsigned level, uint64_t va) {
    return level * PAGE + (size_t)((va >> (39 - 9 * level)) & 511u) * 8;
}
static void put64(uint8_t *p, uint64_t v) {
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(v >> (8u * i));
}
static uint64_t get64(const uint8_t *p) {
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; ++i) v |= (uint64_t)p[i] << (8u * i);
    return v;
}
static void pte(Fixture *f, uint64_t va, uint64_t value) {
    put64(f->tables + table_offset(3, va), value);
}
static uint64_t leaf(const Fixture *f, uint64_t va) {
    return get64(f->tables + table_offset(3, va));
}
static int mmio_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    (void)offset;
    ++*(unsigned *)context; memset(bytes, 0xff, size);
    return 1;
}
static int mmio_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    (void)offset; (void)bytes; (void)size;
    ++*(unsigned *)context;
    return 1;
}
static void init(Fixture *f) {
    memset(f, 0, sizeof *f);
    memset(f->code, 0x90, sizeof f->code);
    memset(f->data, 0xa5, sizeof f->data);
    memset(f->stack, 0x5a, sizeof f->stack);
    f->paging = (SkrX64MmuConfig){.cr3 = TABLE_PA, .physical_address_bits = 48,
        .write_protect = 1, .nx_enabled = 1};
    f->paging.cr4 = skr_x64_mmu_read_cr4(&f->paging) | SKR_X64_CR4_OSFXSR;
    assert(skr_machine_map_ram(&f->machine, TABLE_PA, f->tables, sizeof f->tables,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, CODE_PA, f->code, sizeof f->code,
        SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, DATA_PA, f->data, sizeof f->data,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, META_PA, f->meta, sizeof f->meta,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, STACK_PA, f->stack, sizeof f->stack,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_mmio(&f->machine, MMIO_PA, PAGE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
        &f->mmio_calls, mmio_read, mmio_write) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&f->lapic, &f->machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    for (unsigned l = 0; l < 3; ++l)
        put64(f->tables + table_offset(l, CODE_VA), (TABLE_PA + (l + 1) * PAGE) | PTE_P | PTE_W | PTE_U);
    for (unsigned i = 0; i < CODE_PAGES; ++i)
        pte(f, CODE_VA + i * PAGE, (CODE_PA + i * PAGE) | PTE_P | PTE_U);
    for (unsigned i = 0; i < DATA_PAGES; ++i)
        pte(f, DATA_VA + i * PAGE, (DATA_PA + i * PAGE) | PTE_P | PTE_W | PTE_U | PTE_NX);
    pte(f, META_VA, META_PA | PTE_P | PTE_W | PTE_NX);
    pte(f, STACK_VA, STACK_PA | PTE_P | PTE_W | PTE_NX);
    put64(f->meta + KERNEL_CS, UINT64_C(0x00af9b000000ffff));
    put64(f->meta + KERNEL_SS, UINT64_C(0x00cf93000000ffff));
    put64(f->meta + (USER_CS & ~3u), UINT64_C(0x00affb000000ffff));
    put64(f->meta + (USER_SS & ~3u), UINT64_C(0x00cff3000000ffff));
}
static SkrX64SystemState initial(void) {
    SkrX64SystemState s = {.rip = WITNESS_PC, .rflags = 0x4d7,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .segments_loaded = 1, .cs = USER_CS, .ss = USER_SS,
        .fx = {.initialized = 1, .mxcsr = 0x3f80, .ip_high = 0x11223344, .operand_high = 0x55667788},
        .x87 = {.initialized = 1, .control = 0x37f, .status = 0x2800, .tag = 0xffff}};
    for (unsigned r = 0; r < 16; ++r) {
        s.registers[r] = UINT64_C(0xa1b2c3d498765432) ^ ((uint64_t)r << 32) ^ r;
        for (unsigned b = 0; b < 16; ++b) s.fx.xmm[r][b] = (uint8_t)(17 * r + b + 1);
    }
    s.registers[4] = DATA_VA + 0x81;
    return s;
}
static SkrX64SystemConfig config(Fixture *f, int gates) {
    SkrX64SystemConfig c = {.idt = {.cs = USER_CS, .ss = USER_SS,
        .gdtr_base = META_VA + GDT_OFFSET, .gdtr_limit = TSS_SELECTOR + 15,
        .gdtr_loaded = 1}, .lapic = &f->lapic};
    if (gates) {
        c.idt.idtr_base = META_VA + IDT_OFFSET;
        c.idt.limit = 8 * 16 - 1;
        c.idt.gdtr_base = META_VA + GDT_OFFSET;
        c.idt.gdtr_limit = TSS_SELECTOR + 15;
        c.idt.gdtr_loaded = 1;
        c.idt.tr = (SkrX64TaskRegister){.base = META_VA + TSS_OFFSET,
            .limit = 0x67, .selector = TSS_SELECTOR};
    }
    return c;
}
static SkrX64RunStatus run(Fixture *f, SkrX64SystemState *s, const uint8_t *code, size_t n,
                           int gates, SkrX64RunMode mode, SkrX64RunResult *r) {
    assert(s->rip >= CODE_VA && s->rip + n <= CODE_VA + sizeof f->code);
    memcpy(f->code + (size_t)(s->rip - CODE_VA), code, n);
    SkrX64SystemConfig c = config(f, gates);
    return skr_x64_run_system(&f->machine, &f->paging, &c, CODE_VA, sizeof f->code,
                              s, 1, mode, r);
}
static void unchanged(const SkrX64SystemState *s, const SkrX64SystemState *before) {
    assert(s->rflags == before->rflags && s->defined_flags == before->defined_flags);
    assert(!memcmp(s->registers, before->registers, sizeof s->registers));
    assert(!memcmp(&s->x87, &before->x87, sizeof s->x87));
    assert(s->fx.mxcsr == before->fx.mxcsr && s->fx.ip_high == before->fx.ip_high &&
           s->fx.operand_high == before->fx.operand_high && s->fx.initialized == before->fx.initialized);
}
static void verify_exact_witness(SkrX64RunMode mode) {
    Fixture f; init(&f);
    SkrX64SystemState s = initial(), before = s;
    const uint64_t address = s.registers[4] + 0x64;
    const size_t at = (size_t)(address - DATA_VA);
    const uint8_t value[] = {0x78,0x56,0x34,0x92};
    memcpy(f.data + at, value, sizeof value);
    SkrX64RunResult r = {0};
    const SkrX64RunStatus status = run(&f, &s, physical_movd, sizeof physical_movd, 0, mode, &r);
    /* Distinguish an unsupported instruction from an invalid test fixture. */
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "physical MOVD witness: status=%s (%d) retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), (int)status, r.instructions, s.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && s.rip == WITNESS_PC + sizeof physical_movd);
    assert(r.memory_address == address && r.memory_width == 4 && !r.mmio_accesses);
    uint8_t expected[16] = {0}; memcpy(expected, value, sizeof value);
    assert(!memcmp(s.fx.xmm[0], expected, sizeof expected));
    assert(!memcmp(s.fx.xmm + 1, before.fx.xmm + 1, sizeof s.fx.xmm - 16));
    unchanged(&s, &before);
    assert((leaf(&f, address) & (PTE_A | PTE_D)) == PTE_A);
    assert(!memcmp(f.data + at, value, sizeof value));
}
static void verify_register_forms(SkrX64RunMode mode) {
    for (unsigned dst = 0; dst < 16; ++dst) for (unsigned src = 0; src < 16; ++src) {
        Fixture f; init(&f); SkrX64SystemState s = initial(), before = s;
        uint8_t code[] = {0x66, (uint8_t)(0x40 | (dst >= 8 ? 4 : 0) | (src >= 8 ? 1 : 0)),
                          0x0f,0x6e,(uint8_t)(0xc0 | ((dst & 7) << 3) | (src & 7))};
        SkrX64RunResult r;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        uint8_t expected[16] = {0};
        for (unsigned b = 0; b < 4; ++b) expected[b] = (uint8_t)(before.registers[src] >> (8 * b));
        assert(!memcmp(s.fx.xmm[dst], expected, 16));
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
        unchanged(&s, &before);
        s = before; code[0] = 0x66; code[1] |= 8; code[3] = 0x6e;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        memset(expected, 0, sizeof expected); put64(expected, before.registers[src]);
        assert(!memcmp(s.fx.xmm[dst], expected, 16));
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
        unchanged(&s, &before);
        s = before; code[1] &= (uint8_t)~8u; code[3] = 0x6c;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        memcpy(expected, before.fx.xmm[dst], 8); memcpy(expected + 8, before.fx.xmm[src], 8);
        assert(!memcmp(s.fx.xmm[dst], expected, 16));
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
        unchanged(&s, &before);
        s = before; code[3] = 0x62;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        memcpy(expected, before.fx.xmm[dst], 4); memcpy(expected + 4, before.fx.xmm[src], 4);
        memcpy(expected + 8, before.fx.xmm[dst] + 4, 4); memcpy(expected + 12, before.fx.xmm[src] + 4, 4);
        assert(!memcmp(s.fx.xmm[dst], expected, 16));
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
        unchanged(&s, &before);
        s = before; code[0] = 0xf3; code[3] = 0x7e;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        memset(expected, 0, sizeof expected); memcpy(expected, before.fx.xmm[src], 8);
        assert(!memcmp(s.fx.xmm[dst], expected, 16));
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
        unchanged(&s, &before);
        s = before; code[0] = 0x66; code[3] = 0xdb;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        for (unsigned b = 0; b < 16; ++b) expected[b] = before.fx.xmm[dst][b] & before.fx.xmm[src][b];
        assert(!memcmp(s.fx.xmm[dst], expected, 16));
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
        unchanged(&s, &before);
    }
}
static void verify_movq_witness(SkrX64RunMode mode) {
    Fixture f; init(&f); SkrX64SystemState s = initial();
    /* Exact S16 instruction bytes and virtual addresses from pinned BusyBox. */
    pte(&f, UINT64_C(0x5f4000), DATA_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
    pte(&f, UINT64_C(0x5a4000), (DATA_PA + PAGE) | PTE_P | PTE_W | PTE_U | PTE_NX);
    const uint64_t value = UINT64_C(0xfedcba9876543210), mask = UINT64_C(0xf03c5aa50ff0c33c);
    put64(f.data + 0xa28, value); put64(f.data + PAGE + 0x60, mask);
    s.rip = UINT64_C(0x4a8585); SkrX64SystemState before = s;
    SkrX64RunResult r;
    const SkrX64RunStatus status = run(&f, &s, physical_movq, sizeof physical_movq, 0, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "physical S16 MOVQ witness: status=%s (%d) retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), (int)status, r.instructions, s.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    assert(s.rip == UINT64_C(0x4a858d) && r.memory_address == UINT64_C(0x5f4a28) && r.memory_width == 8);
    assert(get64(s.fx.xmm[0]) == value && !get64(s.fx.xmm[0] + 8));
    assert(!memcmp(s.fx.xmm + 1, before.fx.xmm + 1, sizeof s.fx.xmm - 16));
    unchanged(&s, &before);
    const uint8_t second[] = {0xf3,0x0f,0x7e,0x0d,0xc9,0xba,0x0f,0x00};
    s.rip = UINT64_C(0x4a858f); before = s;
    assert(run(&f, &s, second, sizeof second, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(get64(s.fx.xmm[1]) == mask && !get64(s.fx.xmm[1] + 8)); unchanged(&s, &before);
    const uint8_t pand[] = {0x66,0x0f,0xdb,0xc1};
    s.rip = UINT64_C(0x4a85ad); before = s;
    assert(run(&f, &s, pand, sizeof pand, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(get64(s.fx.xmm[0]) == (value & mask) && !get64(s.fx.xmm[0] + 8)); unchanged(&s, &before);
    const uint8_t store[] = {0x66,0x0f,0xd6,0x05,0x58,0xc4,0x14,0x00};
    s.rip = UINT64_C(0x4a85c8); before = s;
    assert(run(&f, &s, store, sizeof store, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(get64(f.data + 0xa28) == (value & mask));
    assert(f.data[0xa27] == 0xa5 && f.data[0xa30] == 0xa5);
    assert(!memcmp(&s.fx, &before.fx, sizeof s.fx)); unchanged(&s, &before);
}
static void verify_pointer_list_witness(SkrX64RunMode mode) {
    Fixture f; init(&f); SkrX64SystemState s = initial();
    const uint64_t base = UINT64_C(0x4d9000), pc = UINT64_C(0x4d9897);
    pte(&f, base, CODE_PA | PTE_P | PTE_U);
    pte(&f, base + PAGE, (CODE_PA + PAGE) | PTE_P | PTE_U);
    pte(&f, UINT64_C(0x5f4000), DATA_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
    s.rip = pc; s.registers[0] = UINT64_C(0x5f4960);
    const SkrX64SystemState before = s;
    memcpy(f.code + pc - base, physical_movq_gpr, sizeof physical_movq_gpr);
    SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
    const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
        base, sizeof f.code, &s, 1, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "physical S17 MOVQ GPR witness: status=%s (%d) retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), (int)status, r.instructions, s.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    assert(s.rip == pc + sizeof physical_movq_gpr && get64(s.fx.xmm[0]) == before.registers[0]);
    assert(!get64(s.fx.xmm[0] + 8)); unchanged(&s, &before);
    /* Exact following LEA / PUNPCKLQDQ / MOVUPS sequence through 0x4d98d5. */
    const uint8_t chain[] = {
        0x48,0x8d,0x05,0xad,0xb0,0x11,0x00, 0x66,0x0f,0x6c,0xc0,
        0x0f,0x11,0x05,0xb2,0xb0,0x11,0x00, 0x66,0x48,0x0f,0x6e,0xc0,
        0x48,0x8d,0x05,0x86,0xb0,0x11,0x00, 0x66,0x0f,0x6c,0xc0,
        0x0f,0x11,0x05,0x8b,0xb0,0x11,0x00, 0x66,0x48,0x0f,0x6e,0xc0,
        0x66,0x0f,0x6c,0xc0, 0x0f,0x11,0x05,0x6b,0xb0,0x11,0x00
    };
    memcpy(f.code + s.rip - base, chain, sizeof chain);
    assert(skr_x64_run_system(&f.machine, &f.paging, &c, base, sizeof f.code,
        &s, 10, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 10 && s.rip == UINT64_C(0x4d98d5));
    for (unsigned at = 0x940; at <= 0x960; at += 16) {
        assert(get64(f.data + at) == UINT64_C(0x5f4000) + at);
        assert(get64(f.data + at + 8) == UINT64_C(0x5f4000) + at);
    }
    assert(f.data[0x93f] == 0xa5 && f.data[0x970] == 0xa5);
    assert(s.rflags == before.rflags && s.defined_flags == before.defined_flags);
    assert(!memcmp(&s.x87, &before.x87, sizeof s.x87));
    for (unsigned i = 1; i < 16; ++i) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
}
static void verify_movdqu_witness(SkrX64RunMode mode) {
    Fixture f; init(&f); SkrX64SystemState s = initial();
    pte(&f, UINT64_C(0x5ef000), DATA_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
    pte(&f, UINT64_C(0x5ee000), (DATA_PA + PAGE) | PTE_P | PTE_W | PTE_U | PTE_NX);
    s.rip = UINT64_C(0x4a9292); s.registers[0] = DATA_VA + 0x101;
    s.registers[3] = DATA_VA + 0x301; s.registers[2] = 0x789;
    uint8_t value[16];
    for (unsigned i = 0; i < sizeof value; ++i) value[i] = (uint8_t)(0xf1 - 7 * i);
    memcpy(f.data + 0x121, value, sizeof value);
    put64(f.data + 0x131, UINT64_C(0xfedcba9876543210));
    put64(f.data + 0x301, 0x12345000); f.data[0x657] = 0x12;
    uint8_t expected[sizeof f.data]; memcpy(expected, f.data, sizeof expected);
    const SkrX64SystemState before = s;
    SkrX64RunResult r;
    const SkrX64RunStatus status = run(&f, &s, physical_movdqu, sizeof physical_movdqu, 0, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "physical S18 MOVDQU witness: status=%s (%d) retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), (int)status, r.instructions, s.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    assert(s.rip == UINT64_C(0x4a9297) && r.memory_address == DATA_VA + 0x121 && r.memory_width == 16);
    assert(!memcmp(s.fx.xmm[0], value, sizeof value) && !r.mmio_accesses);
    for (unsigned i = 1; i < 16; ++i) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
    unchanged(&s, &before); assert(!memcmp(f.data, expected, sizeof expected));
    assert((leaf(&f, DATA_VA) & (PTE_A | PTE_D)) == PTE_A);
    /* Exact thirteen instructions following the load, through the MOVUPS
     * at 0x4a92ee. The scalar field stores surround its sixteen bytes. */
    const uint8_t chain[] = {
        0x48,0x8b,0x40,0x30,0x48,0x03,0x13,0x48,0x89,0x1d,0xe3,0x5f,
        0x14,0x00,0x48,0xc7,0x05,0xb0,0x5f,0x14,0x00,0x40,0x00,0x00,
        0x00,0x48,0x89,0x83,0x78,0x04,0x00,0x00,0x48,0x8d,0x05,0xa2,
        0x5f,0x14,0x00,0x80,0x8b,0x56,0x03,0x00,0x00,0x80,0x48,0x89,
        0x93,0x60,0x04,0x00,0x00,0x48,0x89,0x05,0x65,0x5b,0x14,0x00,
        0xb8,0x01,0x00,0x00,0x00,0x48,0xc7,0x83,0x90,0x04,0x00,0x00,
        0x01,0x00,0x00,0x00,0x48,0xc7,0x05,0x5a,0x5b,0x14,0x00,0x01,
        0x00,0x00,0x00,0x0f,0x11,0x83,0x68,0x04,0x00,0x00
    };
    memcpy(f.code + s.rip - CODE_VA, chain, sizeof chain);
    SkrX64SystemConfig c = config(&f, 0);
    assert(skr_x64_run_system(&f.machine, &f.paging, &c, CODE_VA, sizeof f.code,
        &s, 13, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 13 && s.rip == UINT64_C(0x4a92f5));
    put64(expected + 0x288, before.registers[3]); put64(expected + 0x260, 0x40);
    put64(expected + 0x779, UINT64_C(0xfedcba9876543210)); expected[0x657] |= 0x80;
    put64(expected + 0x761, 0x12345789); put64(expected + PAGE + 0xe38, UINT64_C(0x5ef260));
    put64(expected + 0x791, 1); put64(expected + PAGE + 0xe48, 1);
    memcpy(expected + 0x769, value, sizeof value);
    assert(!memcmp(f.data, expected, sizeof expected));
    assert(!memcmp(s.fx.xmm[0], value, sizeof value));
    assert(!memcmp(&s.x87, &before.x87, sizeof s.x87));
    for (unsigned i = 1; i < 16; ++i) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
    /* Every XMM destination, including extended registers, copies all 128 bits. */
    for (unsigned dst = 0; dst < 16; ++dst) {
        init(&f); s = initial(); s.registers[7] = DATA_VA + 0x121;
        const SkrX64SystemState old = s;
        memcpy(f.data + 0x121, value, sizeof value);
        const uint8_t code[] = {0xf3, (uint8_t)(dst >= 8 ? 0x44 : 0x40), 0x0f,0x6f,
                                (uint8_t)(((dst & 7) << 3) | 7)};
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && r.memory_width == 16 && !memcmp(s.fx.xmm[dst], value, 16));
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], old.fx.xmm[i], 16));
        unchanged(&s, &old);
    }
}
static void verify_adjacent_chain(SkrX64RunMode mode) {
    Fixture f; init(&f); SkrX64SystemState s = initial();
    s.registers[2] = UINT64_C(0xfedcba9812345678);
    const uint8_t movd[] = {0x66,0x0f,0x6e,0xca};
    const uint8_t unpack[] = {0x66,0x0f,0x62,0xc8};
    /* Actual 0x4a80ba store; relocation targets this fixture's checked RAM. */
    const uint64_t dest = DATA_VA + 0x103;
    uint8_t store[] = {0x66,0x0f,0xd6,0x0d,0,0,0,0};
    const uint32_t disp = (uint32_t)(dest - (UINT64_C(0x4a80ba) + sizeof store));
    for (unsigned i = 0; i < 4; ++i) store[4+i] = (uint8_t)(disp >> (8*i));
    SkrX64RunResult r;
    s.rip = UINT64_C(0x4a808c);
    assert(run(&f, &s, movd, sizeof movd, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    s.rip = UINT64_C(0x4a8096);
    uint8_t expected[8]; memcpy(expected, s.fx.xmm[1], 4); memcpy(expected+4, s.fx.xmm[0], 4);
    assert(run(&f, &s, unpack, sizeof unpack, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    s.rip = UINT64_C(0x4a80ba); const SkrX64SystemState before = s;
    assert(run(&f, &s, store, sizeof store, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(!memcmp(f.data + (dest-DATA_VA), expected, sizeof expected));
    assert(f.data[dest-DATA_VA-1] == 0xa5 && f.data[dest-DATA_VA+8] == 0xa5);
    assert(!memcmp(&s.fx, &before.fx, sizeof s.fx)); unchanged(&s, &before);
    assert((leaf(&f, dest) & (PTE_A | PTE_D)) == (PTE_A | PTE_D));
}
static void verify_memory_transactions(SkrX64RunMode mode) {
    const uint8_t load[] = {0x66,0x47,0x0f,0x6e,0x44,0xac,0x07}; /* xmm8,[r12+r13*4+7] */
    const uint8_t store[] = {0x66,0x47,0x0f,0xd6,0x44,0xac,0x07};
    const uint8_t load64[] = {0xf3,0x47,0x0f,0x7e,0x44,0xac,0x07};
    const uint8_t store128[] = {0x47,0x0f,0x11,0x44,0xac,0x07};
    const uint8_t load128[] = {0xf3,0x47,0x0f,0x6f,0x44,0xac,0x07};
    for (unsigned form = 0; form < 5; ++form) for (unsigned fault = 0; fault < 6; ++fault) {
        Fixture f; init(&f); SkrX64SystemState s = initial();
        const unsigned writing = form == 1 || form == 3, width = form >= 3 ? 16 : form ? 8 : 4;
        const uint64_t address = DATA_VA + PAGE - (writing ? 3 : 1);
        s.registers[12] = address - 7 - 12; s.registers[13] = 3;
        const SkrX64SystemState before = s;
        for (size_t i = 0; i < sizeof f.data; ++i) f.data[i] = (uint8_t)(29 * i + 7);
        uint8_t memory[sizeof f.data]; memcpy(memory, f.data, sizeof memory);
        if (fault == 1) pte(&f, DATA_VA + PAGE, 0);
        if (fault == 2) pte(&f, DATA_VA + PAGE, (leaf(&f, DATA_VA + PAGE) & ~PTE_W));
        if (fault == 3) pte(&f, DATA_VA + PAGE, (leaf(&f, DATA_VA + PAGE) & ~PTE_U));
        if (fault == 4) pte(&f, DATA_VA + PAGE, MMIO_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
        if (fault == 5) pte(&f, DATA_VA + PAGE, UINT64_C(0x670000000) | PTE_P | PTE_W | PTE_U | PTE_NX);
        SkrX64RunResult r;
        const SkrX64RunStatus status = run(&f, &s,
            form == 4 ? load128 : form == 3 ? store128 : writing ? store : form == 2 ? load64 : load,
            form == 3 ? sizeof store128 : sizeof load, 0, mode, &r);
        const int succeeds = !fault || (fault == 2 && !writing);
        if (succeeds) {
            assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
            if (writing) {
                memcpy(memory + address-DATA_VA, before.fx.xmm[8], width);
                assert(!memcmp(&s.fx, &before.fx, sizeof s.fx));
            } else {
                uint8_t expected[16] = {0}; memcpy(expected, memory+address-DATA_VA, width);
                assert(!memcmp(s.fx.xmm[8], expected, 16));
            }
        } else {
            assert(status == (fault <= 3 ? SKR_X64_RUN_INTERRUPT_FAULT : SKR_X64_RUN_MEMORY_FAULT));
            assert(!r.instructions && s.rip == before.rip && !r.mmio_accesses && !f.mmio_calls);
            assert(!memcmp(&s.fx, &before.fx, sizeof s.fx));
            assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)));
            assert(!(leaf(&f, DATA_VA + PAGE) & (PTE_A | PTE_D)));
        }
        unchanged(&s, &before); assert(!memcmp(f.data, memory, sizeof memory));
    }
    /* Noncanonical base must not be truncated into a valid low address. */
    for (unsigned form = 0; form < 3; ++form) {
        Fixture f; init(&f); SkrX64SystemState s = initial(), before;
        s.registers[12] = UINT64_C(0x0000800000000000); s.registers[13] = 0; before = s;
        SkrX64RunResult r;
        assert(run(&f, &s, form == 2 ? load128 : form ? load64 : load,
                   sizeof load, 0, mode, &r) == SKR_X64_RUN_MEMORY_FAULT);
        assert(!r.instructions && s.rip == before.rip && !memcmp(&s.fx, &before.fx, sizeof s.fx));
        unchanged(&s, &before);
    }
}
static void install_fault_gates(Fixture *f) {
    const uint64_t code_descriptor = UINT64_C(0x00af9b000000ffff);
    const uint64_t stack_descriptor = UINT64_C(0x00cf93000000ffff);
    put64(f->meta + KERNEL_CS, code_descriptor);
    put64(f->meta + KERNEL_SS, stack_descriptor);
    put64(f->meta + (USER_CS & ~3u), code_descriptor | (UINT64_C(3) << 45));
    put64(f->meta + (USER_SS & ~3u), stack_descriptor | (UINT64_C(3) << 45));
    const uint64_t tss = META_VA + TSS_OFFSET;
    put64(f->meta + TSS_SELECTOR, 0x67 | ((tss & 0xffffff) << 16) | (UINT64_C(0x8b) << 40) |
          ((tss & UINT64_C(0xff000000)) << 32));
    put64(f->meta + TSS_SELECTOR + 8, tss >> 32);
    put64(f->meta + TSS_OFFSET + 4, STACK_VA + PAGE - 16);
    const uint64_t handler = CODE_VA + HANDLER_OFFSET;
    f->code[HANDLER_OFFSET] = 0xf4;
    for (unsigned vector = 6; vector <= 7; ++vector) {
        put64(f->meta + IDT_OFFSET + vector * 16, (handler & 0xffff) | ((uint64_t)KERNEL_CS << 16) |
              (UINT64_C(0x8e) << 40) | ((handler & UINT64_C(0xffff0000)) << 32));
        put64(f->meta + IDT_OFFSET + vector * 16 + 8, handler >> 32);
    }
}
static void verify_controls(SkrX64RunMode mode) {
    const uint8_t store[] = {0x66,0x0f,0xd6,0x0f}; /* [rdi],xmm1 */
    const uint8_t unpack[] = {0x66,0x0f,0x62,0xc8};
    const uint8_t movd_register[] = {0x66,0x0f,0x6e,0xca};
    const uint8_t movq_memory[] = {0xf3,0x0f,0x7e,0x07};
    const uint8_t movq_register[] = {0xf3,0x0f,0x7e,0xca};
    const uint8_t pand[] = {0x66,0x0f,0xdb,0xca};
    const uint8_t unpackq[] = {0x66,0x0f,0x6c,0xca};
    const uint8_t store128[] = {0x0f,0x11,0x07};
    const uint8_t *forms[] = {physical_movd, store, unpack, movd_register, movq_memory, movq_register, pand,
                              physical_movq_gpr, unpackq, store128, physical_movdqu};
    const size_t sizes[] = {sizeof physical_movd, sizeof store, sizeof unpack, sizeof movd_register,
                            sizeof movq_memory, sizeof movq_register, sizeof pand,
                            sizeof physical_movq_gpr, sizeof unpackq, sizeof store128, sizeof physical_movdqu};
    for (unsigned form = 0; form < sizeof forms/sizeof forms[0]; ++form) for (unsigned bits = 1; bits < 8; ++bits) {
        Fixture f; init(&f); install_fault_gates(&f);
        SkrX64SystemState s = initial();
        s.registers[4] = DATA_VA - 0x64; s.registers[7] = DATA_VA;
        s.registers[0] = DATA_VA - 0x20;
        const SkrX64SystemState before = s;
        pte(&f, DATA_VA, MMIO_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
        if (bits & 1) f.paging.cr0_extra_flags |= SKR_X64_CR0_EM;
        if (bits & 2) f.paging.cr0_extra_flags |= SKR_X64_CR0_TS;
        if (bits & 4) f.paging.cr4 &= ~SKR_X64_CR4_OSFXSR;
        const unsigned vector = bits & (1 | 4) ? 6 : 7;
        SkrX64RunResult r;
        assert(run(&f, &s, forms[form], sizes[form], 1, mode, &r) == SKR_X64_RUN_HALTED);
        assert(r.exception_entries == 1 && r.interrupt_vector == vector && r.instructions == 1);
        assert(s.cs == KERNEL_CS && s.rip == CODE_VA + HANDLER_OFFSET + 1 && s.halted);
        assert(!r.mmio_accesses && !f.mmio_calls && !(leaf(&f, DATA_VA) & (PTE_A | PTE_D)));
        assert(!memcmp(&s.fx, &before.fx, sizeof s.fx));
        const size_t at = PAGE - 16 - 5 * 8;
        assert(get64(f.stack + at) == before.rip && get64(f.stack + at + 8) == USER_CS);
        assert(get64(f.stack + at + 16) == (before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF));
        assert(get64(f.stack + at + 24) == before.registers[4]);
        assert(get64(f.stack + at + 32) == USER_SS);
        assert(f.stack[at - 1] == 0x5a && f.stack[at + 40] == 0x5a);
    }
}
static void verify_refusals(SkrX64RunMode mode) {
    const struct { uint8_t code[9]; size_t size; } forms[] = {
        {{0x0f,0x6e,0xc0},3}, {{0x66,0x48,0x0f,0x6e,0x00},5},
        {{0x66,0x0f,0x7e,0xc0},4}, {{0x66,0x0f,0x62,0x00},4},
        {{0x66,0x0f,0xd6,0xc0},4}, {{0xf2,0x0f,0x7e,0xc0},4},
        {{0x66,0x48,0x0f,0x62,0xc0},5}, {{0x66,0x48,0x0f,0xd6,0x00},5},
        {{0xf0,0x66,0x0f,0x6e,0xc0},5}, {{0xf0,0x66,0x0f,0xd6,0x00},5},
        {{0xf2,0x66,0x0f,0x6e,0xc0},5}, {{0xf3,0x66,0x0f,0x6e,0xc0},5},
        {{0x67,0x66,0x0f,0x6e,0x00},5}, {{0x64,0x66,0x0f,0x6e,0x00},5},
        {{0x65,0x66,0x0f,0xd6,0x00},5}, {{0x66,0x66,0x0f,0x6e,0xc0},5},
        {{0xc5,0xf9,0x6e,0xc0},4}, {{0x66,0x0f,0x6f,0xc0},4},
        {{0xf0,0xf3,0x0f,0x7e,0x00},5}, {{0x66,0xf3,0x0f,0x7e,0x00},5},
        {{0xf3,0x66,0x0f,0x7e,0x00},5}, {{0xf3,0x48,0x0f,0x7e,0x00},5},
        {{0x67,0xf3,0x0f,0x7e,0x00},5}, {{0x64,0xf3,0x0f,0x7e,0x00},5},
        {{0x65,0xf3,0x0f,0x7e,0x00},5}, {{0xf3,0xf3,0x0f,0x7e,0x00},5},
        {{0xf3,0x0f,0xa2},3}, {{0xf3,0x0f,0x31},3}, {{0xf3,0x0f,0x62,0xc0},4},
        {{0x0f,0x7e,0xc0},3}, {{0x66,0x0f,0xdb,0x00},4},
        {{0x66,0x48,0x0f,0xdb,0xc0},5}, {{0xf3,0x0f,0xdb,0xc0},4},
        {{0x66,0x48,0x0f,0x6c,0xc0},5}, {{0x66,0x0f,0x6c,0x00},4},
        {{0x0f,0x11,0xc0},3}, {{0x66,0x0f,0x11,0x00},4},
        {{0xf3,0x0f,0x11,0x00},4}, {{0xf2,0x0f,0x11,0x00},4},
        {{0x48,0x0f,0x11,0x00},4}, {{0x67,0x0f,0x11,0x00},4},
        {{0x64,0x0f,0x11,0x00},4}, {{0xf0,0x0f,0x11,0x00},4},
        {{0x0f,0x6f,0x00},3}, {{0x66,0x0f,0x6f,0x00},4}, {{0xf2,0x0f,0x6f,0x00},4},
        {{0xf3,0x0f,0x6f,0xc0},4}, {{0xf3,0x0f,0x7f,0x00},4},
        {{0xf0,0xf3,0x0f,0x6f,0x00},5}, {{0x66,0xf3,0x0f,0x6f,0x00},5},
        {{0xf3,0x66,0x0f,0x6f,0x00},5}, {{0xf3,0x48,0x0f,0x6f,0x00},5},
        {{0x67,0xf3,0x0f,0x6f,0x00},5}, {{0x64,0xf3,0x0f,0x6f,0x00},5},
        {{0x65,0xf3,0x0f,0x6f,0x00},5}, {{0xf3,0xf3,0x0f,0x6f,0x00},5}
    };
    for (unsigned i = 0; i < sizeof forms/sizeof forms[0]; ++i) {
        Fixture f; init(&f); SkrX64SystemState s = initial(), before = s;
        SkrX64RunResult r;
        assert(run(&f, &s, forms[i].code, forms[i].size, 0, mode, &r) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!r.instructions && s.rip == before.rip && !r.mmio_accesses && !f.mmio_calls);
        assert(!memcmp(&s.fx, &before.fx, sizeof s.fx)); unchanged(&s, &before);
    }
    /* Truncated instruction fetch must not update XMM. */
    const uint8_t store128_rip[] = {0x0f,0x11,0x05,0xb2,0xb0,0x11,0x00};
    const uint8_t *witnesses[] = {physical_movd, physical_movq, physical_movq_gpr, store128_rip, physical_movdqu};
    const size_t lengths[] = {sizeof physical_movd, sizeof physical_movq,
                              sizeof physical_movq_gpr, sizeof store128_rip, sizeof physical_movdqu};
    for (unsigned w = 0; w < sizeof witnesses/sizeof witnesses[0]; ++w) {
        for (size_t n = 1; n < lengths[w]; ++n) {
            Fixture f; init(&f); SkrX64SystemState s = initial();
            s.rip = CODE_VA + PAGE - n; SkrX64SystemState before = s;
            pte(&f, CODE_VA + PAGE, 0); SkrX64RunResult r;
            assert(run(&f, &s, witnesses[w], n, 0, mode, &r) == SKR_X64_RUN_INTERRUPT_FAULT);
            assert(!r.instructions && s.rip == before.rip && !memcmp(&s.fx, &before.fx, sizeof s.fx));
            unchanged(&s, &before);
        }
        SkrX64RunResult r;
        assert(skr_x64_run_code(witnesses[w], lengths[w], WITNESS_PC, WITNESS_PC,
                   1, mode, &r) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    }
    Fixture f; init(&f);
    const SkrX64CpuidResult identity = skr_x64_cpuid(&f.paging, 1, 0);
    assert(!(identity.edx & ((1u << 25) | (1u << 26))));
}
static void verify_all(SkrX64RunMode mode) {
    verify_exact_witness(mode);
    verify_movq_witness(mode);
    verify_pointer_list_witness(mode);
    verify_movdqu_witness(mode);
    verify_register_forms(mode);
    verify_adjacent_chain(mode);
    verify_memory_transactions(mode);
    verify_controls(mode);
    verify_refusals(mode);
}
#endif

int main(void) {
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    verify_all(SKR_X64_RUN_REFERENCE);
    puts("Diagnostic SSE startup: exact S15/S16/S17/S18 witnesses, XMM, controls and transactions PASS (USIR)");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_all(SKR_X64_RUN_NATIVE);
        puts("Diagnostic MOVD/PUNPCKLDQ/MOVQ/PAND: PASS (native AArch64)");
    }
#else
    const uint8_t unpack[] = {0x66,0x0f,0x62,0xc8};
    const uint8_t store[] = {0x66,0x0f,0xd6,0x0f};
    const uint8_t pand[] = {0x66,0x0f,0xdb,0xc1};
    const uint8_t unpackq[] = {0x66,0x0f,0x6c,0xc1};
    const uint8_t store128[] = {0x0f,0x11,0x07};
    const uint8_t *forms[] = {physical_movd, unpack, store, physical_movq, pand, physical_movq_gpr,
                              unpackq, store128, physical_movdqu};
    const size_t sizes[] = {sizeof physical_movd, sizeof unpack, sizeof store, sizeof physical_movq, sizeof pand,
                            sizeof physical_movq_gpr, sizeof unpackq, sizeof store128, sizeof physical_movdqu};
    for (unsigned i = 0; i < sizeof forms/sizeof forms[0]; ++i) {
        assert(skr_x64_decode_system(forms[i], sizes[i], WITNESS_PC).opcode == SKR_X64_SYSTEM_NONE);
        SkrX64RunResult r;
        assert(skr_x64_run_code(forms[i], sizes[i], WITNESS_PC, WITNESS_PC, 1,
                   SKR_X64_RUN_REFERENCE, &r) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    }
    puts("Default profile: diagnostic SSE forms remain unavailable PASS");
#endif
    return 0;
}
