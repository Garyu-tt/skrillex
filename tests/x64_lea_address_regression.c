/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reuse the paged machine fixture; run only the focused LEA controls below. */
#define main existing_paged_fixture_main
#include "x64_now_supported.h"
#include "x64_paged_regression.c"
#undef main
#include "skrillex/aarch64_emit.h"

#if defined(__linux__) && defined(__x86_64__)
#include <sys/mman.h>
#endif

#define LEA_PC UINT64_C(0x00007fc0d6020045)
#define LEA_ABSENT 16u

typedef struct LeaCase {
    uint8_t code[16];
    size_t length;
    unsigned width, address32, destination, base, index, scale, relative;
    int32_t displacement;
} LeaCase;

static unsigned lea_cases, lea_fetch_cases, lea_refusals;
#if defined(__linux__) && defined(__x86_64__)
static unsigned lea_oracles;
#endif

static void lea_put(uint8_t *p, uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) p[i] = (uint8_t)(value >> (8 * i));
}

static LeaCase lea_encoding(unsigned width, unsigned address32, unsigned destination,
                             unsigned base, unsigned index, unsigned scale,
                             int32_t displacement, unsigned relative, unsigned segment) {
    LeaCase c = {.width = width, .address32 = address32, .destination = destination,
        .base = base, .index = index, .scale = scale, .relative = relative,
        .displacement = displacement};
    assert(index != 4 && destination < 16 && base <= 16 && index <= 16);
    size_t n = 0;
    if (segment) c.code[n++] = (uint8_t)segment;
    if (width == 16) c.code[n++] = 0x66;
    if (address32) c.code[n++] = 0x67;
    unsigned rex = (width == 64 ? 8u : 0u) | ((destination >> 3) << 2);
    if (base < 16) rex |= base >> 3;
    if (index < 16) rex |= (index >> 3) << 1;
    if (rex) c.code[n++] = (uint8_t)(0x40 | rex);
    c.code[n++] = 0x8d;
    const unsigned sib = !relative && (base == 16 || (base & 7u) == 4u || index != 16);
    const unsigned mod = relative || base == 16 ? 0 :
        !displacement && (base & 7u) != 5u ? 0 :
        displacement >= -128 && displacement <= 127 ? 1 : 2;
    c.code[n++] = (uint8_t)((mod << 6) | ((destination & 7u) << 3) |
                            (relative ? 5u : sib ? 4u : base & 7u));
    if (sib) c.code[n++] = (uint8_t)((scale << 6) |
        ((index == 16 ? 4u : index & 7u) << 3) | (base == 16 ? 5u : base & 7u));
    const unsigned bytes = relative || base == 16 || mod == 2 ? 4 : mod == 1 ? 1 : 0;
    lea_put(c.code + n, (uint64_t)(int64_t)displacement, bytes);
    c.length = n + bytes;
    assert(c.length <= 15);
    return c;
}

/* This arithmetic oracle is also checked against actual AMD64 execution.
 * It does not invoke Skrillex's address decoder or effective-address helper. */
static uint64_t lea_expected(const LeaCase *c, const uint64_t registers[16], uint64_t pc) {
    uint64_t result = (uint64_t)(int64_t)c->displacement;
    if (c->relative) result += pc + c->length;
    if (c->base != LEA_ABSENT) result += registers[c->base];
    if (c->index != LEA_ABSENT) result += registers[c->index] << c->scale;
    if (c->address32) result = (uint32_t)result;
    if (c->width == 16) return (registers[c->destination] & ~UINT64_C(0xffff)) | (result & 0xffffu);
    return c->width == 32 ? (uint32_t)result : result;
}

static void lea_registers(uint64_t registers[16], unsigned seed) {
    static const uint64_t values[] = {0,1,UINT32_MAX,UINT64_C(0x80000000),
        UINT64_C(0x100000000),UINT64_MAX,UINT64_C(0x800000000000),UINT64_C(0x98765432fedcba98)};
    for (unsigned r = 0; r < 16; ++r)
        registers[r] = values[(r + seed) % 8] ^ ((uint64_t)r << 36);
}

#if defined(__linux__) && defined(__x86_64__)
static void lea_native_mov(uint8_t *code, size_t *n, unsigned destination, unsigned source) {
    code[(*n)++] = (uint8_t)(0x48 | ((source >> 3) << 2) | (destination >> 3));
    code[(*n)++] = 0x89;
    code[(*n)++] = (uint8_t)(0xc0 | ((source & 7u) << 3) | (destination & 7u));
}

static void lea_native(const LeaCase *c, const uint64_t registers[16]) {
    /* Keep the host stack in an unused register so even guest RSP inputs or
     * destinations are tested. Only LEA runs with that temporary RSP; restore
     * it before any push, pop or return. All callee-saved registers survive. */
    uint8_t code[256] = {0x53,0x55,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x57,
                        0x68,0xd7,0x08,0,0,0x9d,0x9c};
    size_t n = 18;
    unsigned scratch = 1;
    while (scratch == 4 || scratch == c->base || scratch == c->index || scratch == c->destination) ++scratch;
    assert(scratch < 16);
    lea_native_mov(code, &n, scratch, 4);
    for (unsigned reg = 0; reg < 16; ++reg) {
        if (reg != c->base && reg != c->index && reg != c->destination) continue;
        code[n++] = (uint8_t)(0x48 | (reg >> 3));
        code[n++] = (uint8_t)(0xb8 | (reg & 7u));
        lea_put(code + n, registers[reg], 8); n += 8;
    }
    const size_t instruction_offset = n;
    memcpy(code + n, c->code, c->length); n += c->length;
    lea_native_mov(code, &n, 0, c->destination);
    lea_native_mov(code, &n, 4, scratch);
    const uint8_t end[] = {0x9c,0x5a,0x5e,0x59,0x48,0x89,0x01,0x48,0x89,0x51,0x08,
        0x48,0x89,0x71,0x10,0x41,0x5f,0x41,0x5e,0x41,0x5d,0x41,0x5c,0x5d,0x5b,0xc3};
    memcpy(code + n, end, sizeof end); n += sizeof end;
    void *memory = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(memory != MAP_FAILED); memcpy(memory, code, n);
    assert(mprotect(memory, PAGE, PROT_READ | PROT_EXEC) == 0);
    void (*operation)(uint64_t *);
    _Static_assert(sizeof operation == sizeof memory, "native function pointer size");
    memcpy(&operation, &memory, sizeof operation);
    uint64_t observed[3]; operation(observed);
    const uint64_t expected = lea_expected(c, registers, (uintptr_t)memory + instruction_offset);
    if (observed[0] != expected || observed[1] != observed[2])
        fprintf(stderr,"LEA AMD64 witness width=%u address32=%u dst=%u base=%u index=%u result=%016llx expected=%016llx\n",
            c->width,c->address32,c->destination,c->base,c->index,
            (unsigned long long)observed[0],(unsigned long long)expected);
    assert(observed[0] == expected && observed[1] == observed[2]);
    assert(munmap(memory, PAGE) == 0); ++lea_oracles;
}
#else
static void lea_native(const LeaCase *c, const uint64_t registers[16]) { (void)c; (void)registers; }
#endif

static SkrX64SystemState lea_state(uint64_t pc, const uint64_t registers[16]) {
    SkrX64SystemState s = {.rip = pc, .rflags = 0x8d7,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .segments_loaded = 1, .cs = 27, .ss = 35,
        .cr2 = UINT64_C(0x112233445566),
        .segment_bases = {.fs = UINT64_C(0x123400000), .gs = UINT64_C(0xffff800000000000)}};
    memcpy(s.registers, registers, sizeof s.registers);
    return s;
}

static void lea_map_code(Fixture *f, uint64_t pc) {
    const uint64_t base = pc & ~(uint64_t)(PAGE - 1);
    for (unsigned level = 0; level < 3; ++level)
        put_entry(f, level, base, (TABLE_PA + (level + 1) * PAGE) | PTE_PRESENT | PTE_WRITE | PTE_USER);
    put_entry(f, 3, base, CODE_PA0 | PTE_PRESENT | PTE_USER);
    put_entry(f, 3, base + PAGE, CODE_PA1 | PTE_PRESENT | PTE_USER);
}

static SkrX64SystemConfig lea_config(Fixture *f, SkrX64Lapic *lapic) {
    /* Loaded user segments and the real mapped interrupt-controller model
     * satisfy the runner's system-state contract before LEA is evaluated. */
    assert(skr_x64_lapic_map(lapic, &f->machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    lea_put(f->data[0] + 24, UINT64_C(0x00affa000000ffff), 8);
    lea_put(f->data[0] + 32, UINT64_C(0x00cff2000000ffff), 8);
    return (SkrX64SystemConfig){.lapic = lapic,
        .idt = {.cs = 27, .ss = 35, .gdtr_base = DATA_VA,
                .gdtr_limit = 39, .gdtr_loaded = 1}};
}

static void lea_check(const LeaCase *c, const uint64_t registers[16], SkrX64RunMode mode) {
    const uint64_t expected = lea_expected(c, registers, LEA_PC);
    UsirProgram program; usir_program_init(&program); SkrX64LiftResult lift;
    const UsirStatus status = skr_x64_lift_system_block(c->code,c->length,LEA_PC,1,&program,&lift);
    if (status != USIR_STATUS_OK)
        fprintf(stderr,"LEA lift width=%u address32=%u dst=%u base=%u index=%u status=%u opcode=%02x\n",
            c->width,c->address32,c->destination,c->base,c->index,status,c->code[0]);
    assert(status == USIR_STATUS_OK && lift.instruction_count == 1 && lift.bytes_consumed == c->length);
    assert(!lift.memory_access.width && lift.branch_pc == LEA_PC + c->length);
    UsirMachine machine = {.flags = 0x7f,.defined_flags = 0x7f};
    memcpy(machine.registers,registers,16 * sizeof *registers);
    assert(usir_execute(&program,&machine,NULL) == USIR_STATUS_OK);
    for (unsigned reg = 0; reg < 16; ++reg)
        assert(machine.registers[reg] == (reg == c->destination ? expected : registers[reg]));
    assert(machine.flags == 0x7f && machine.defined_flags == 0x7f);
    uint8_t emitted[4096]; SkrAarch64EmitResult emission;
    assert(skr_aarch64_emit_machine(&program,emitted,sizeof emitted,&emission) == SKR_AARCH64_EMIT_OK);
    usir_program_free(&program);

    Fixture f; init_fixture(&f); lea_map_code(&f,LEA_PC);
    SkrX64Lapic lapic = {0};
    const SkrX64SystemConfig config = lea_config(&f, &lapic);
    memcpy(f.code[0] + (LEA_PC & (PAGE - 1)),c->code,c->length);
    SkrX64MmuResult fetch;
    assert(skr_x64_mmu_touch(&f.machine,&f.config,LEA_PC,SKR_X64_MMU_EXECUTE,3,&fetch) == SKR_X64_MMU_OK);
    uint8_t tables[sizeof f.tables]; memcpy(tables,f.tables,sizeof tables);
    uint8_t data[sizeof f.data]; memcpy(data,f.data,sizeof data);
    SkrX64SystemState s = lea_state(LEA_PC,registers), before = s;
    SkrX64RunResult r;
    const SkrX64RunStatus run_status = skr_x64_run_system(&f.machine,&f.config,&config,
        LEA_PC & ~(uint64_t)(PAGE - 1),2 * PAGE,&s,1,mode,&r);
    if (run_status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr,"LEA system mode=%u width=%u addr32=%u status=%s\n",mode,c->width,c->address32,skr_x64_run_status_name(run_status));
    assert(run_status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    assert(s.rip == LEA_PC + c->length && s.rflags == before.rflags && s.defined_flags == before.defined_flags);
    assert(s.cr2 == before.cr2 && !r.exception_entries && !r.mmio_accesses && !r.memory_width);
    assert(!memcmp(tables,f.tables,sizeof tables) && !memcmp(data,f.data,sizeof data));
    for (unsigned reg = 0; reg < 16; ++reg)
        assert(s.registers[reg] == (reg == c->destination ? expected : registers[reg]));
    if (mode == SKR_X64_RUN_NATIVE) assert(r.native_blocks > 0);
    else lea_native(c,registers);
    ++lea_cases;
}

static void lea_matrix(SkrX64RunMode mode) {
    uint64_t registers[16];
    const unsigned widths[] = {16,32,64};
    /* Every destination/base bank, including RSP and aliases; sign/wrap seeds. */
    for (unsigned a = 0; a < 2; ++a)
    for (unsigned w = 0; w < 3; ++w)
    for (unsigned destination = 0; destination < 16; ++destination)
    for (unsigned base = 0; base < 16; ++base) {
        lea_registers(registers,destination + base);
        LeaCase c = lea_encoding(widths[w],a,destination,base,LEA_ABSENT,0,-1,0,0);
        lea_check(&c,registers,mode);
    }
    const unsigned bases[] = {4,5,12,13,LEA_ABSENT}, indexes[] = {1,9,12,LEA_ABSENT};
    for (unsigned a = 0; a < 2; ++a)
    for (unsigned w = 0; w < 3; ++w)
    for (unsigned b = 0; b < sizeof bases / sizeof *bases; ++b)
    for (unsigned i = 0; i < sizeof indexes / sizeof *indexes; ++i)
    for (unsigned scale = 0; scale < 4; ++scale) {
        lea_registers(registers,b + i + scale);
        LeaCase c = lea_encoding(widths[w],a,12,bases[b],indexes[i],scale,
                                  scale & 1 ? INT32_MIN : INT32_MAX,0,0);
        lea_check(&c,registers,mode);
    }
    const uint8_t segments[] = {0,0x26,0x2e,0x36,0x3e,0x64,0x65};
    const uint64_t addresses[] = {DATA_VA,DATA_VA + 2 * PAGE,UINT64_C(0x800000000000),UINT64_MAX};
    for (unsigned a = 0; a < 2; ++a)
    for (unsigned w = 0; w < 3; ++w)
    for (unsigned segment = 0; segment < sizeof segments; ++segment)
    for (unsigned input = 0; input < sizeof addresses / sizeof *addresses; ++input) {
        lea_registers(registers,input); registers[1] = addresses[input];
        LeaCase c = lea_encoding(widths[w],a,2,1,LEA_ABSENT,0,0,0,segments[segment]);
        lea_check(&c,registers,mode);
        c = lea_encoding(widths[w],a,10,LEA_ABSENT,LEA_ABSENT,0,-128,1,segments[segment]);
        lea_check(&c,registers,mode);
    }
    /* REX before a legacy prefix is ineffective; the final contiguous REX
     * wins. REX.B cannot turn mod=00 r/m=101 into R13, nor SIB base=101. */
    static const struct { uint8_t code[9]; size_t size; unsigned width, relative, base; } special[] = {
        {{0x48,0x67,0x8d,0x51,0xff},5,32,0,1},
        {{0x67,0x48,0x66,0x8d,0x51,0xff},6,16,0,1},
        {{0x66,0x67,0x48,0x8d,0x51,0xff},6,64,0,1},
        {{0x67,0x4f,0x40,0x8d,0x51,0xff},6,32,0,1},
        {{0xf2,0x67,0x8d,0x51,0xff},5,32,0,1},
        {{0x67,0xf3,0x8d,0x51,0xff},5,32,0,1},
        {{0x67,0x49,0x8d,0x15,0xff,0xff,0xff,0xff},8,64,1,16},
        {{0x67,0x49,0x8d,0x14,0x25,0xff,0xff,0xff,0xff},9,64,0,16}
    };
    lea_registers(registers,5);
    for (unsigned i = 0; i < sizeof special / sizeof *special; ++i) {
        LeaCase c = {.width=special[i].width,.address32=1,.destination=2,
            .base=special[i].base,.index=16,.relative=special[i].relative,
            .displacement=-1,.length=special[i].size};
        memcpy(c.code,special[i].code,c.length); lea_check(&c,registers,mode);
    }
    LeaCase longest = {.width=32,.address32=1,.destination=2,.base=1,.index=16,.length=15};
    memset(longest.code,0x67,13); longest.code[13]=0x8d; longest.code[14]=0x11;
    lea_check(&longest,registers,mode);
}

static void lea_fetch(SkrX64RunMode mode) {
    LeaCase cases[] = {lea_encoding(32,1,2,1,16,0,-1,0,0),
        lea_encoding(16,1,15,13,12,3,INT32_MIN,0,0x65),
        lea_encoding(64,1,10,16,16,0,-128,1,0x64)};
    uint64_t registers[16]; lea_registers(registers,6);
    for (unsigned sample = 0; sample < sizeof cases / sizeof *cases; ++sample) {
        const LeaCase *c = &cases[sample];
        UsirProgram p; usir_program_init(&p); SkrX64LiftResult lift;
        for (size_t cut = 1; cut < c->length; ++cut) {
            assert(skr_x64_lift_system_block(c->code,cut,CODE_VA,1,&p,&lift) == USIR_STATUS_UNSUPPORTED);
            assert(lift.needs_more && !lift.instruction_count && !lift.bytes_consumed && !p.instruction_count);
            for (unsigned present = 0; present < 2; ++present) {
                Fixture f; init_fixture(&f);
                SkrX64Lapic lapic = {0};
                const SkrX64SystemConfig config = lea_config(&f, &lapic);
                memcpy(f.code[0] + PAGE - cut,c->code,cut);
                memcpy(f.code[1],c->code + cut,c->length - cut);
                put_entry(&f,3,CODE_VA + PAGE,present ? CODE_PA1 | PTE_PRESENT | PTE_USER | PTE_NX : 0);
                SkrX64SystemState s = lea_state(CODE_VA + PAGE - cut,registers), before = s;
                SkrX64RunResult r;
                assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,2 * PAGE,&s,1,mode,&r) == SKR_X64_RUN_INTERRUPT_FAULT);
                assert(!r.instructions && !r.exception_entries && !r.mmio_accesses);
                assert(r.mmu_status == SKR_X64_MMU_PAGE_FAULT && s.cr2 == CODE_VA + PAGE);
                assert(r.mmu.page_fault_error == (SKR_X64_MMU_PF_USER | SKR_X64_MMU_PF_INSTRUCTION |
                    (present ? SKR_X64_MMU_PF_PRESENT : 0)));
                assert(s.rip == before.rip && s.rflags == before.rflags &&
                    !memcmp(s.registers,before.registers,sizeof s.registers)); ++lea_fetch_cases;
            }
        }
        usir_program_free(&p);
        Fixture f; init_fixture(&f);
        SkrX64Lapic lapic = {0};
        const SkrX64SystemConfig config = lea_config(&f, &lapic);
        memcpy(f.code[0] + PAGE - c->length,c->code,c->length);
        put_entry(&f,3,CODE_VA + PAGE,0);
        SkrX64SystemState s = lea_state(CODE_VA + PAGE - c->length,registers);
        const uint64_t expected = lea_expected(c,registers,s.rip);
        SkrX64RunResult r;
        assert(skr_x64_run_system(&f.machine,&f.config,&config,CODE_VA,2 * PAGE,&s,1,mode,&r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.rip == CODE_VA + PAGE && s.registers[c->destination] == expected);
        assert(!r.memory_width && !r.exception_entries); ++lea_fetch_cases;
    }
}

static void lea_rejected(void) {
    static const uint8_t rejected[][5] = {
        {0x67,0x8d,0xd1}, {0xf0,0x67,0x8d,0x11}, {0x67,0x8b,0x11},
        {0x67,0x89,0x11}, {0x67,0x8d,0xc0}
    };
    UsirProgram p; usir_program_init(&p); SkrX64LiftResult r;
    for (unsigned i = 0; i < sizeof rejected / sizeof *rejected; ++i) {
        if (now_supported(rejected[i], sizeof rejected[i])) continue;
        assert(skr_x64_lift_system_block(rejected[i],sizeof rejected[i],LEA_PC,1,&p,&r) == USIR_STATUS_UNSUPPORTED);
        assert(!r.needs_more && !r.instruction_count && !p.instruction_count); ++lea_refusals;
    }
    uint8_t overlong[16]; memset(overlong,0x67,13);
    overlong[13]=0x8d; overlong[14]=0x51; overlong[15]=0xff;
    for (size_t size = 15; size <= 16; ++size) {
        assert(skr_x64_lift_system_block(overlong,size,LEA_PC,1,&p,&r) == USIR_STATUS_UNSUPPORTED);
        assert(!r.needs_more && !r.instruction_count && !p.instruction_count); ++lea_refusals;
    }
    usir_program_free(&p);
}

int main(void) {
    lea_rejected();
    for (unsigned mode = SKR_X64_RUN_REFERENCE; mode <= SKR_X64_RUN_NATIVE; ++mode) {
        if (mode == SKR_X64_RUN_NATIVE && skr_native_code_capability() == SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) continue;
        const unsigned start = lea_cases, fetch_start = lea_fetch_cases;
        lea_matrix((SkrX64RunMode)mode); lea_fetch((SkrX64RunMode)mode);
        printf("LEA address32/64 mode=%u cases=%u fetch=%u: widths16/32/64, aliases, REX/SIB/EIP, ignored segments, no memory effects PASS\n",
            mode,lea_cases-start,lea_fetch_cases-fetch_start);
    }
#if defined(__linux__) && defined(__x86_64__)
    printf("LEA native AMD64 oracle cases=%u refusal/length controls=%u PASS\n",lea_oracles,lea_refusals);
#else
    printf("LEA refusal/length controls=%u PASS; native AMD64 oracle unavailable on this host\n",lea_refusals);
#endif
    return 0;
}
