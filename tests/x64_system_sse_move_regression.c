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
static const uint8_t physical_punpcklbw[] = {0x66,0x0f,0x60,0xc0};
static const uint8_t physical_punpcklwd[] = {0x66,0x0f,0x61,0xc0};
static const uint8_t physical_pshufd[] = {0x66,0x0f,0x70,0xc0,0x00};
static const uint8_t physical_movq_extract[] = {0x66,0x48,0x0f,0x7e,0xc6};
static const uint8_t physical_movaps[] = {0x0f,0x29,0x02};
static const uint8_t physical_movdqa[] = {0x66,0x0f,0x6f,0x05,0x09,0x6f,0x12,0x00};
static const uint8_t physical_movups_load[] = {0x0f,0x10,0x06};
static const uint8_t physical_pxor[] = {0x66,0x0f,0xef,0xc0};
static const uint8_t physical_pcmpeqb[] = {0x66,0x0f,0x74,0xe0};
static const uint8_t physical_pmovmskb[] = {0x66,0x0f,0xd7,0xd4};
static const uint8_t physical_movlpd[] = {0x66,0x0f,0x12,0x0f};
static const uint8_t physical_movhpd[] = {0x66,0x0f,0x16,0x4f,0x08};
static const uint8_t physical_psubb[] = {0x66,0x0f,0xf8,0xc8};
static const uint8_t physical_pslldq[] = {0x66,0x0f,0x73,0xfa,0x04};
static const uint8_t observed_movdqa_register[] = {0x66,0x0f,0x6f,0xe2};
static const uint8_t observed_psrldq[] = {0x66,0x0f,0x73,0xdb,0x07};
static const uint8_t observed_por[] = {0x66,0x0f,0xeb,0xd3};
static const uint8_t physical_pcmpeqb_memory[] = {0x66,0x0f,0x74,0x0f};
static const uint8_t observed_pcmpeqd[] = {0x66,0x0f,0x76,0xc0};
static const uint8_t pinned_movhps[] = {0x41,0x0f,0x16,0x40,0x08};
/* Official Alpine 3.25.1 musl loader, file/virtual offset 0x392d2.
 * SHA256 cc3e02006173e4d7c11c5d37deded8749cfe7786f71a70a5c87fa6f509714647. */
static const uint8_t alpine_movhlps[] = {0x0f,0x12,0xd0};
static const uint8_t related_movlps[] = {0x47,0x0f,0x12,0x44,0xac,0x07};
/* Actual next Alpine loader stop after MOVHLPS, file/virtual offset 0x392ec. */
static const uint8_t alpine_paddq[] = {0x66,0x0f,0xd4,0xc8};
/* Actual block-gate stop at 0x23d57; the shifts are pinned fall-through bytes. */
static const uint8_t alpine_shufps[] = {0x0f,0xc6,0xc2,0x00};
static const uint8_t pinned_pslld[] = {0x66,0x0f,0x72,0xf2,0x18};
static const uint8_t pinned_psrld[] = {0x66,0x0f,0x72,0xd0,0x08};
/* Actual Alpine apk startup stop after the vector fixes, RIP 0x7f5200ee941d.
 * These bytes match OpenSSL's CPUID initializer in libcrypto.so.3 at 0x18141d;
 * the same sequence exists in legacy.so, so ELF attribution is not unique. */
static const uint8_t alpine_movd_extract[] = {0x66,0x0f,0x7e,0xc0};
/* Actual Alpine 3.25.1 /bin/busybox shell stop, file offset 0x4cf2d.
 * SHA256 3ea1250fe9c1b8f11a9e5ca133d0c1b7820d0247566787d6c91ec02a8c19c21b. */
static const uint8_t alpine_movaps_load[] = {0x0f,0x28,0x05,0xcc,0x41,0x05,0x00};
static const uint8_t movaps_load_rdx[] = {0x0f,0x28,0x02};
/* Actual unchanged Alpine libcrypto.so.3 network stop, file/vaddr 0x31216f.
 * SHA256 562391bace1db9f892b4c99fbba2d682b0035eb0374fe7e90e073c7189297c19. */
static const uint8_t alpine_xorps[] = {0x0f,0x57,0xc0};
static const uint8_t xorps_memory_rdx[] = {0x0f,0x57,0x02};
/* Actual next network stop in the same original libcrypto ELF, VA 0x9ceee.
 * The qword shifts and ORPS are pinned adjacent bytes, not yet guest stops. */
static const uint8_t alpine_movaps_register[] = {0x0f,0x28,0xd8};
static const uint8_t movaps_reverse_register[] = {0x4d,0x0f,0x29,0xc1};
static const uint8_t movaps_w_load[] = {0x48,0x0f,0x28,0x02};
static const uint8_t movaps_w_store[] = {0x48,0x0f,0x29,0x02};
static const uint8_t pinned_psrlq[] = {0x66,0x0f,0x73,0xd3,0x09};
static const uint8_t pinned_psllq[] = {0x66,0x0f,0x73,0xf4,0x37};
static const uint8_t pinned_orps[] = {0x0f,0x56,0xcb};
static const uint8_t orps_memory_rdx[] = {0x0f,0x56,0x02};
/* Actual unchanged Alpine OpenSSL network07 stop, RIP 0x7fb4ded5fb28.
 * libcrypto.so.3 file/VA 0xafb28, SHA256
 * 562391bace1db9f892b4c99fbba2d682b0035eb0374fe7e90e073c7189297c19. */
static const uint8_t alpine_movdqa_store[] = {0x66,0x0f,0x7f,0x04,0x04};
static const uint8_t movdqa_store_rdx[] = {0x66,0x0f,0x7f,0x02};
static const uint8_t movdqa_w_store_rdx[] = {0x66,0x48,0x0f,0x7f,0x02};
/* Original Ubuntu 24.04 ld-linux-x86-64.so.2, file/VA 0x1e2d0.
 * SHA256 cd4df4f3c7b83673d61189bf2eaebd33ca4f2853ab9772b8a25e025ef99b1e81.
 * This is a page-offset candidate for the redacted full-OS stop, not yet
 * a unique live mapping attribution. See the accompanying evidence. */
static const uint8_t ubuntu_shufpd[] = {0x66,0x0f,0xc6,0xca,0x01};
static const uint8_t shufpd_memory_rdx[] = {0x66,0x0f,0xc6,0x0a,0x01};
static const uint8_t shufpd_memory_rip[] = {0x66,0x0f,0xc6,0x0d,0,0,0,0,0x03};
#define CODE_VA UINT64_C(0x4a8000)
#define WITNESS_PC (CODE_VA + 0x45)

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#include "fixtures/p0_busybox_strcmp.h"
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
        c.idt.limit = 14 * 16 - 1;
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
static void verify_openssl_movdqa_store(SkrX64RunMode mode) {
    Fixture f; init(&f); SkrX64SystemState s = initial();
    const uint64_t pc = UINT64_C(0x7fb4ded5fb28), base = pc & ~(uint64_t)(PAGE - 1);
    const uint64_t address = UINT64_C(0x7ffea25a6400);
    const uint64_t maps[] = {base, base + PAGE, address};
    for (unsigned m = 0; m < sizeof maps / sizeof maps[0]; ++m)
        for (unsigned level = 0; level < 3; ++level)
            put64(f.tables + table_offset(level, maps[m]),
                  (TABLE_PA + (level + 1) * PAGE) | PTE_P | PTE_W | PTE_U);
    pte(&f, base, CODE_PA | PTE_P | PTE_U);
    pte(&f, base + PAGE, (CODE_PA + PAGE) | PTE_P | PTE_U);
    pte(&f, address, DATA_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
    /* Captured complete GPR/XMM/RFLAGS/MXCSR and destination bytes.
     * Page tables, descriptors, CR0/CR4 and x87 metadata are scaffolding. */
    const uint64_t regs[] = {0,UINT64_C(0x7fb4de9211f0),UINT64_C(0x971d2d5a143c17d1),
        UINT64_C(0x123b29e47a0651d7),address,UINT64_C(0xb428c808d2507a7e),address,
        UINT64_C(0x7fb4de9218c0),UINT64_C(0x357c4e435a600c51),0x40,
        UINT64_C(0x09d61241a7e6f70c),UINT64_C(0xffbf0c10966be41a),
        UINT64_C(0x7fb4de935030),UINT64_C(0x6210ec7cc664b271),0x3c,0x10};
    memcpy(s.registers, regs, sizeof regs); s.rip = pc;
    s.rflags = 0x246; s.defined_flags = 0x7b; s.fx.mxcsr = 0x1f80;
    memset(s.fx.xmm, 0, sizeof s.fx.xmm);
    const uint8_t old_bytes[64] = {
        0x1e,0xb3,0xf7,0x7d,0x86,0xcd,0x9d,0xcb,0x92,0x20,0x22,0xae,0x41,0xa9,0x07,0x61,
        0x08,0x63,0xa9,0x95,0x21,0x93,0xcd,0xa9,0x8f,0xa4,0x0a,0x07,0xb0,0x16,0xed,0xe5,
        0x71,0x3e,0xa8,0x3e,0x70,0x40,0x71,0x19,0xae,0xb8,0x50,0xed,0x00,0xe0,0xce,0x8c,
        0xd0,0xfe,0x21,0x39,0xb0,0x1b,0xa1,0x0f,0x22,0xde,0x78,0x13,0x12,0xe7,0x83,0x50};
    memcpy(s.fx.xmm[1], old_bytes, 16); memcpy(s.fx.xmm[3], old_bytes + 16, 16);
    memset(s.fx.xmm[4], 0xff, 16);
    memcpy(f.data + (address & (PAGE - 1)), old_bytes, sizeof old_bytes);
    uint8_t expected[sizeof f.data]; memcpy(expected, f.data, sizeof expected);
    memset(expected + (address & (PAGE - 1)), 0, 16);
    const SkrX64SystemState before = s;
    memcpy(f.code + pc - base, alpine_movdqa_store, sizeof alpine_movdqa_store);
    SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
    const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
        base, sizeof f.code, &s, 1, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "Alpine MOVDQA store witness: status=%s retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), r.instructions, s.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    assert(s.rip == pc + sizeof alpine_movdqa_store && r.memory_address == address && r.memory_width == 16);
    assert(!r.mmio_accesses && !f.mmio_calls && !memcmp(f.data, expected, sizeof expected));
    assert(!memcmp(&s.fx, &before.fx, sizeof s.fx)); unchanged(&s, &before);
    assert((leaf(&f, address) & (PTE_A | PTE_D)) == (PTE_A | PTE_D));

    /* Every source XMM, REX.R/B/X and ignored W, SIB/RIP-relative/base-register, both CPLs,
     * and exactly the last aligned 16 bytes before an unmapped page. */
    for (unsigned src = 0; src < 16; ++src) for (unsigned user = 0; user < 2; ++user)
    for (unsigned address_form = 0; address_form < 3; ++address_form)
    for (unsigned last = 0; last < 2; ++last) for (unsigned w = 0; w < 2; ++w) {
        init(&f); s = initial();
        if (!user) { s.cs = KERNEL_CS; s.ss = KERNEL_SS; }
        const uint64_t target = DATA_VA + (last ? PAGE - 16 : 0x120);
        pte(&f, DATA_VA + PAGE, 0);
        const unsigned rip_relative = address_form == 1;
        uint8_t code[] = {0x66,(uint8_t)((address_form ? 0x40 : 0x43) | (src >= 8 ? 4 : 0) | (w ? 8 : 0)),
            0x0f,0x7f,(uint8_t)((rip_relative ? 0x05 : address_form == 2 ? 0 : 0x44) | ((src & 7) << 3)),0xac,0x07,0,0};
        const size_t length = rip_relative ? 9 : address_form == 2 ? 5 : 7;
        if (rip_relative) {
            const uint32_t displacement = (uint32_t)(target - (s.rip + length));
            for (unsigned b = 0; b < 4; ++b) code[5+b] = (uint8_t)(displacement >> (8*b));
        } else if (address_form == 2) s.registers[0] = target;
        else { s.registers[12] = target - 7 - 12; s.registers[13] = 3; }
        const SkrX64SystemState old = s;
        memcpy(expected, f.data, sizeof expected);
        memcpy(expected + target - DATA_VA, old.fx.xmm[src], 16);
        assert(run(&f, &s, code, length, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.rip == old.rip + length && r.memory_address == target && r.memory_width == 16);
        assert(!memcmp(f.data, expected, sizeof expected) && !memcmp(&s.fx, &old.fx, sizeof s.fx));
        assert(!r.mmio_accesses && !f.mmio_calls && !leaf(&f, DATA_VA + PAGE));
        assert((leaf(&f, target) & (PTE_A | PTE_D)) == (PTE_A | PTE_D)); unchanged(&s, &old);
    }
    /* The aligned 16-byte span cannot cross an ordinary page. Faulting page,
     * permissions, MMIO and missing host RAM must still refuse the whole store. */
    for (unsigned user = 0; user < 2; ++user) for (unsigned fault = 1; fault <= 5; ++fault) {
        init(&f); s = initial();
        if (!user) { s.cs = KERNEL_CS; s.ss = KERNEL_SS; }
        const uint64_t target = DATA_VA + PAGE; s.registers[2] = target;
        if (fault == 1) pte(&f, target, 0);
        if (fault == 2) pte(&f, target, leaf(&f, target) & ~PTE_W);
        if (fault == 3) pte(&f, target, leaf(&f, target) & ~PTE_U);
        if (fault == 4) pte(&f, target, MMIO_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
        if (fault == 5) pte(&f, target, UINT64_C(0x670000000) | PTE_P | PTE_W | PTE_U | PTE_NX);
        memcpy(expected, f.data, sizeof expected); const SkrX64SystemState old = s;
        const SkrX64RunStatus result = run(&f, &s, movdqa_store_rdx, sizeof movdqa_store_rdx, 0, mode, &r);
        if (fault == 3 && !user) {
            assert(result == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
            memcpy(expected + target - DATA_VA, old.fx.xmm[0], 16);
        } else {
            assert(result == (fault <= 3 ? SKR_X64_RUN_INTERRUPT_FAULT : SKR_X64_RUN_MEMORY_FAULT));
            assert(!r.instructions && !r.exception_entries && s.rip == old.rip);
            assert(!(leaf(&f, target) & (PTE_A | PTE_D)));
            if (fault <= 3) {
                assert(r.mmu_status == SKR_X64_MMU_PAGE_FAULT && s.cr2 == target);
                assert(r.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | (user ? SKR_X64_MMU_PF_USER : 0) |
                    (fault == 1 ? 0 : SKR_X64_MMU_PF_PRESENT)));
            }
        }
        assert(r.memory_address == target && r.memory_width == 16 && !r.mmio_accesses && !f.mmio_calls);
        assert(!memcmp(f.data, expected, sizeof expected) && !memcmp(&s.fx, &old.fx, sizeof s.fx));
        unchanged(&s, &old);
    }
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
        s = before; code[0] = 0x66; code[1] |= 8; code[3] = 0x7e;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        SkrX64SystemState extracted = before;
        extracted.registers[src] = get64(before.fx.xmm[dst]);
        assert(!memcmp(&s.fx, &before.fx, sizeof s.fx)); unchanged(&s, &extracted);
        for (unsigned word = 0; word < 2; ++word) {
            s = before; code[1] &= (uint8_t)~8u; code[3] = (uint8_t)(0x60 + word);
            assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            if (!word) for (unsigned i = 0; i < 8; ++i) {
                expected[2*i] = before.fx.xmm[dst][i]; expected[2*i+1] = before.fx.xmm[src][i];
            }
            else for (unsigned i = 0; i < 4; ++i) {
                memcpy(expected + 4*i, before.fx.xmm[dst] + 2*i, 2);
                memcpy(expected + 4*i + 2, before.fx.xmm[src] + 2*i, 2);
            }
            assert(!memcmp(s.fx.xmm[dst], expected, 16));
            for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
            unchanged(&s, &before);
        }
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
static void verify_alpine_movaps_load(SkrX64RunMode mode) {
    Fixture f; init(&f); SkrX64SystemState s = initial();
    const uint64_t pc = UINT64_C(0x5572771fdf2d), base = pc & ~(uint64_t)(PAGE - 1);
    const uint64_t address = UINT64_C(0x557277252100);
    assert(pc + sizeof alpine_movaps_load + UINT64_C(0x541cc) == address);
    const uint64_t maps[] = {base, base + PAGE, address};
    for (unsigned m = 0; m < sizeof maps / sizeof maps[0]; ++m)
        for (unsigned level = 0; level < 3; ++level)
            put64(f.tables + table_offset(level, maps[m]),
                  (TABLE_PA + (level + 1) * PAGE) | PTE_P | PTE_W | PTE_U);
    pte(&f, base, CODE_PA | PTE_P | PTE_U);
    pte(&f, base + PAGE, (CODE_PA + PAGE) | PTE_P | PTE_U);
    pte(&f, address, DATA_PA | PTE_P | PTE_U | PTE_NX);
    /* Captured RIP/RSP/RCX/RFLAGS/XMM0 and original ELF constant. Other
     * registers, XMMs, paging, CR0/CR4 and descriptor setup are test scaffolding. */
    s.rip = pc; s.registers[4] = UINT64_C(0x7fff2b52cf40);
    s.registers[1] = UINT64_C(0x7f9af461f0e8); s.rflags = 0x246;
    const uint8_t old_xmm0[16] = {0,0,0,0,0,0,0,0,0x9b,0,0x92,0x65,0,0,0,0};
    memcpy(s.fx.xmm[0], old_xmm0, sizeof old_xmm0);
    uint8_t value[16]; memset(value, 2, sizeof value);
    memcpy(f.data + (address & (PAGE - 1)), value, sizeof value);
    uint8_t memory[sizeof f.data]; memcpy(memory, f.data, sizeof memory);
    const SkrX64SystemState before = s;
    memcpy(f.code + pc - base, alpine_movaps_load, sizeof alpine_movaps_load);
    SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
    const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
        base, sizeof f.code, &s, 1, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "Alpine MOVAPS load witness: status=%s (%d) retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), (int)status, r.instructions, s.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    assert(s.rip == pc + sizeof alpine_movaps_load && r.memory_address == address && r.memory_width == 16);
    assert(!r.mmio_accesses && !f.mmio_calls && !memcmp(s.fx.xmm[0], value, sizeof value));
    assert(!memcmp(s.fx.xmm + 1, before.fx.xmm + 1, sizeof s.fx.xmm - 16));
    assert((leaf(&f, address) & (PTE_A | PTE_D)) == PTE_A);
    assert(!memcmp(memory, f.data, sizeof memory)); unchanged(&s, &before);
    /* Every XMM destination, REX.R/B/X addressing, CPL0/CPL3 and the final
     * aligned 16 bytes before an unmapped page. Loads must not demand write permission. */
    for (unsigned dst = 0; dst < 16; ++dst) for (unsigned user = 0; user < 2; ++user)
    for (unsigned last = 0; last < 2; ++last) {
        init(&f); s = initial();
        if (!user) { s.cs = KERNEL_CS; s.ss = KERNEL_SS; }
        const uint64_t target = DATA_VA + (last ? PAGE - 16 : 0x120);
        pte(&f, DATA_VA, DATA_PA | PTE_P | PTE_U | PTE_NX);
        pte(&f, DATA_VA + PAGE, 0);
        s.registers[12] = target - 7 - 12; s.registers[13] = 3;
        const SkrX64SystemState old = s;
        for (unsigned b = 0; b < sizeof value; ++b) value[b] = (uint8_t)(17 * b + dst);
        memcpy(f.data + target - DATA_VA, value, sizeof value);
        const uint8_t code[] = {(uint8_t)(0x43 | (dst >= 8 ? 4 : 0)),0x0f,0x28,
                                (uint8_t)(0x44 | ((dst & 7) << 3)),0xac,0x07};
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.rip == old.rip + sizeof code);
        assert(r.memory_address == target && r.memory_width == 16 && !r.mmio_accesses && !f.mmio_calls);
        assert(!memcmp(s.fx.xmm[dst], value, sizeof value));
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], old.fx.xmm[i], 16));
        assert((leaf(&f, target) & (PTE_A | PTE_D)) == PTE_A);
        assert(!leaf(&f, DATA_VA + PAGE)); unchanged(&s, &old);
    }
}
static void verify_alpine_xorps(SkrX64RunMode mode) {
    Fixture f; init(&f); SkrX64SystemState s = initial();
    const uint64_t pc = UINT64_C(0x7fc82c50b16f), base = pc & ~(uint64_t)(PAGE - 1);
    for (unsigned level = 0; level < 3; ++level)
        put64(f.tables + table_offset(level, pc),
              (TABLE_PA + (level + 1) * PAGE) | PTE_P | PTE_W | PTE_U);
    pte(&f, base, CODE_PA | PTE_P | PTE_U);
    /* Actual RIP, all GPR/XMM values, RFLAGS/definedness and MXCSR. Paging,
     * CR0/CR4, descriptor and unrecorded x87 metadata are test scaffolding. */
    const uint64_t registers[] = {0,8,0x30,UINT64_C(0x7fc82bf1f660),
        UINT64_C(0x7fff5dfdae00),UINT64_C(0x7fc82bfa1410),UINT64_C(0x7fc82bf0f350),
        UINT64_C(0x7fc82bf1f660),0,UINT64_C(0x7fc82c5ab660),5,0x246,0x1d,0,0x30,0x1d};
    memcpy(s.registers, registers, sizeof registers); s.rip = pc;
    s.rflags = 0x246; s.defined_flags = 0x7b; s.fx.mxcsr = 0x1f80;
    memset(s.fx.xmm, 0, sizeof s.fx.xmm);
    put64(s.fx.xmm[0], UINT64_C(0x56278391f7c0));
    put64(s.fx.xmm[0] + 8, UINT64_C(0x56278391f7c0));
    for (unsigned i = 1; i < 3; ++i) {
        put64(s.fx.xmm[i], UINT64_C(0x56278391f810));
        put64(s.fx.xmm[i] + 8, UINT64_C(0x56278391f810));
    }
    put64(s.fx.xmm[3], 15); put64(s.fx.xmm[4], 0x15f); put64(s.fx.xmm[5], 0x7e);
    const SkrX64SystemState before = s;
    memcpy(f.code + pc - base, alpine_xorps, sizeof alpine_xorps);
    SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
    const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
        base, PAGE, &s, 1, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "Alpine XORPS witness: status=%s retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), r.instructions, s.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    assert(s.rip == pc + sizeof alpine_xorps && !r.mmio_accesses && !f.mmio_calls);
    const uint8_t zero[16] = {0}; assert(!memcmp(s.fx.xmm[0], zero, sizeof zero));
    assert(!memcmp(s.fx.xmm + 1, before.fx.xmm + 1, sizeof s.fx.xmm - 16));
    unchanged(&s, &before);

    /* Every register pair including self-XOR, REX.R/B and ignored REX.W/X.
     * All bit patterns are integer payloads; floating-point controls and flags
     * (including undefined flags) must not be interpreted or rewritten. */
    for (unsigned use_or = 0; use_or < 2; ++use_or)
    for (unsigned dst = 0; dst < 16; ++dst) for (unsigned src = 0; src < 16; ++src)
    for (unsigned ignored = 0; ignored < 4; ++ignored) {
        init(&f); s = initial();
        s.defined_flags = ignored ? 0x21 : SKR_X64_SYSTEM_DEFINED_FLAGS;
        /* Undefined flag bits have zero values in the existing concrete-frame API. */
        if (ignored) s.rflags = 0xa03;
        s.fx.mxcsr = 0; /* Unmasked FP exceptions still cannot affect XOR. */
        put64(s.fx.xmm[src], UINT64_C(0x7f80000180000000));
        const SkrX64SystemState old = s;
        const uint8_t code[] = {(uint8_t)(0x40 | (dst >= 8 ? 4 : 0) | (src >= 8 ? 1 : 0) |
                                (ignored & 1 ? 8 : 0) | (ignored & 2 ? 2 : 0)),
                                0x0f,(uint8_t)(use_or ? 0x56 : 0x57),(uint8_t)(0xc0 | ((dst & 7) << 3) | (src & 7))};
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.rip == old.rip + sizeof code);
        for (unsigned b = 0; b < 16; ++b)
            assert(s.fx.xmm[dst][b] == (uint8_t)(use_or ?
                old.fx.xmm[dst][b] | old.fx.xmm[src][b] : old.fx.xmm[dst][b] ^ old.fx.xmm[src][b]));
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], old.fx.xmm[i], 16));
        unchanged(&s, &old);
    }
    for (unsigned use_or = 0; use_or < 2; ++use_or)
    for (unsigned dst = 0; dst < 16; ++dst) for (unsigned user = 0; user < 2; ++user)
    for (unsigned rip_relative = 0; rip_relative < 2; ++rip_relative)
    for (unsigned rex_w = 0; rex_w < 2; ++rex_w) {
        init(&f); s = initial();
        if (!user) { s.cs = KERNEL_CS; s.ss = KERNEL_SS; }
        const uint64_t target = DATA_VA + PAGE - 16;
        pte(&f, DATA_VA, DATA_PA | PTE_P | PTE_U | PTE_NX); pte(&f, DATA_VA + PAGE, 0);
        s.registers[12] = target - 7 - 12; s.registers[13] = 3;
        uint8_t code[] = {(uint8_t)(0x43 | (dst >= 8 ? 4 : 0) | (rex_w ? 8 : 0)),
                          0x0f,(uint8_t)(use_or ? 0x56 : 0x57),(uint8_t)(0x44 | ((dst & 7) << 3)),0xac,7,0,0};
        size_t length = 6;
        if (rip_relative) {
            length = sizeof code; code[0] &= (uint8_t)~3u;
            code[3] = (uint8_t)(5 | ((dst & 7) << 3));
            const uint32_t displacement = (uint32_t)(target - s.rip - length);
            for (unsigned b = 0; b < 4; ++b) code[4 + b] = (uint8_t)(displacement >> (8 * b));
        }
        for (unsigned b = 0; b < 16; ++b) f.data[PAGE - 16 + b] = (uint8_t)(23 * b + dst);
        uint8_t memory[sizeof f.data]; memcpy(memory, f.data, sizeof memory);
        const SkrX64SystemState old = s;
        assert(run(&f, &s, code, length, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.rip == old.rip + length);
        assert(r.memory_address == target && r.memory_width == 16 && !r.mmio_accesses && !f.mmio_calls);
        for (unsigned b = 0; b < 16; ++b)
            assert(s.fx.xmm[dst][b] == (uint8_t)(use_or ?
                old.fx.xmm[dst][b] | memory[PAGE - 16 + b] : old.fx.xmm[dst][b] ^ memory[PAGE - 16 + b]));
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], old.fx.xmm[i], 16));
        assert(!memcmp(f.data, memory, sizeof memory));
        assert((leaf(&f, target) & (PTE_A | PTE_D)) == PTE_A && !leaf(&f, target + 16));
        unchanged(&s, &old);
    }
}
static void verify_openssl_movaps_register(SkrX64RunMode mode) {
    Fixture f; init(&f); SkrX64SystemState s = initial();
    const uint64_t pc = UINT64_C(0x7f572d105eee), base = pc & ~(uint64_t)(PAGE - 1);
    for (unsigned level = 0; level < 3; ++level)
        put64(f.tables + table_offset(level, pc),
              (TABLE_PA + (level + 1) * PAGE) | PTE_P | PTE_W | PTE_U);
    pte(&f, base, CODE_PA | PTE_P | PTE_U);
    /* Actual complete GPR/XMM/flags/MXCSR witness. Paging, control registers,
     * descriptors and unrecorded x87 metadata remain explicit scaffolding. */
    const uint64_t registers[] = {UINT64_C(0x7ffe580755b0),0x99f2,UINT64_C(0x7ffe580755f0),
        UINT64_C(0x7f572cce6ac0),UINT64_C(0x7ffe580755b0),UINT64_C(0x7f572ccbf330),4,
        UINT64_C(0x7f572cce6ac0),5,9,1,UINT64_C(0x7f572ccbf3a8),
        UINT64_C(0x7ffe580755b0),0x11,UINT64_C(0x7f572ccbf330),UINT64_C(0x7f572cd14f50)};
    memcpy(s.registers, registers, sizeof registers); s.rip = pc;
    s.rflags = 0x246; s.defined_flags = 0x7f; s.fx.mxcsr = 0x1f80;
    memset(s.fx.xmm, 0, sizeof s.fx.xmm);
    put64(s.fx.xmm[0], UINT64_C(0xd32890bfd4b0af53));
    put64(s.fx.xmm[1], UINT64_C(0x559f6d308ea0));
    put64(s.fx.xmm[1]+8, UINT64_C(0x559f6d308ea0));
    put64(s.fx.xmm[2], UINT64_C(0x559f6d308e78));
    put64(s.fx.xmm[2]+8, UINT64_C(0x559f6d308e78));
    put64(s.fx.xmm[3], 15); put64(s.fx.xmm[4], 0x15f); put64(s.fx.xmm[5], 0x7e);
    const SkrX64SystemState before = s;
    memcpy(f.code + pc - base, alpine_movaps_register, sizeof alpine_movaps_register);
    SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
    const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
        base, PAGE, &s, 1, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "Alpine MOVAPS register witness: status=%s retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), r.instructions, s.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    assert(s.rip == pc + sizeof alpine_movaps_register && !r.mmio_accesses && !f.mmio_calls);
    assert(!memcmp(s.fx.xmm[3], before.fx.xmm[0], 16));
    for (unsigned i = 0; i < 16; ++i) if (i != 3) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
    unchanged(&s, &before);

    /* Both encodings, every pair, self-copy, all REX extension bits, ignored
     * W/X and CPL0/CPL3. NaN payloads must not be interpreted as FP data. */
    for (unsigned reverse = 0; reverse < 2; ++reverse)
    for (unsigned dst = 0; dst < 16; ++dst) for (unsigned src = 0; src < 16; ++src)
    for (unsigned ignored = 0; ignored < 4; ++ignored) for (unsigned user = 0; user < 2; ++user) {
        init(&f); s = initial();
        if (!user) { s.cs = KERNEL_CS; s.ss = KERNEL_SS; }
        s.fx.mxcsr = 0;
        put64(s.fx.xmm[src], UINT64_C(0x7f80000180000000));
        const unsigned reg = reverse ? src : dst, rm = reverse ? dst : src;
        const uint8_t code[] = {(uint8_t)(0x40 | (reg >= 8 ? 4 : 0) | (rm >= 8 ? 1 : 0) |
                                (ignored & 1 ? 8 : 0) | (ignored & 2 ? 2 : 0)),
                                0x0f,(uint8_t)(reverse ? 0x29 : 0x28),
                                (uint8_t)(0xc0 | ((reg & 7) << 3) | (rm & 7))};
        const SkrX64SystemState old = s;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.rip == old.rip + sizeof code);
        assert(!memcmp(s.fx.xmm[dst], old.fx.xmm[src], 16));
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], old.fx.xmm[i], 16));
        assert(!r.mmio_accesses && !f.mmio_calls); unchanged(&s, &old);
    }
    /* Ignored REX.W also applies to the already supported memory forms. */
    for (unsigned store = 0; store < 2; ++store) for (unsigned reg = 0; reg < 16; ++reg)
    for (unsigned user = 0; user < 2; ++user) {
        init(&f); s = initial();
        if (!user) { s.cs = KERNEL_CS; s.ss = KERNEL_SS; }
        const uint64_t target = DATA_VA + PAGE - 16;
        pte(&f, DATA_VA, DATA_PA | PTE_P | PTE_U | PTE_NX | (store ? PTE_W : 0));
        pte(&f, DATA_VA + PAGE, 0);
        s.registers[12] = target - 7 - 12; s.registers[13] = 3;
        const uint8_t code[] = {(uint8_t)(0x4b | (reg >= 8 ? 4 : 0)),0x0f,
                               (uint8_t)(store ? 0x29 : 0x28),(uint8_t)(0x44 | ((reg & 7) << 3)),0xac,7};
        for (unsigned b = 0; b < 16; ++b) f.data[PAGE-16+b] = (uint8_t)(31*b+reg);
        uint8_t memory[sizeof f.data]; memcpy(memory, f.data, sizeof memory);
        const SkrX64SystemState old = s;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        if (store) { memcpy(memory+PAGE-16, old.fx.xmm[reg], 16); assert(!memcmp(&s.fx, &old.fx, sizeof s.fx)); }
        else {
            assert(!memcmp(s.fx.xmm[reg], memory+PAGE-16, 16));
            for (unsigned i = 0; i < 16; ++i) if (i != reg) assert(!memcmp(s.fx.xmm[i], old.fx.xmm[i], 16));
        }
        assert(!memcmp(f.data,memory,sizeof memory) && !leaf(&f,target+16));
        assert((leaf(&f,target)&(PTE_A|PTE_D))==(PTE_A|(store?PTE_D:0)));
        unchanged(&s,&old);
    }
}
static void verify_openssl_qword_continuation(SkrX64RunMode mode) {
    for (unsigned left = 0; left < 2; ++left) for (unsigned reg = 0; reg < 16; ++reg)
    for (unsigned count = 0; count < 256; ++count) {
        Fixture f; init(&f); SkrX64SystemState s = initial();
        /* Distinct lane patterns detect accidental 128-bit shifts/carry. */
        put64(s.fx.xmm[reg], UINT64_C(0x8123456789abcdef));
        put64(s.fx.xmm[reg]+8, UINT64_C(0x5afecdb012345681));
        if (count & 1) { s.cs=KERNEL_CS; s.ss=KERNEL_SS; }
        const SkrX64SystemState old = s;
        const uint8_t code[] = {0x66,(uint8_t)(reg>=8?0x41:0x40),0x0f,0x73,
                                (uint8_t)((left?0xf0:0xd0)|(reg&7)),(uint8_t)count};
        SkrX64RunResult r;
        assert(run(&f,&s,code,sizeof code,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        /* Independent per-bit oracle, including counts 0,63,64,127,128,255. */
        uint8_t expected[16]={0};
        for (unsigned lane=0;lane<2;++lane) for (unsigned bit=0;bit<64;++bit) {
            const int from=left?(int)bit-(int)count:(int)bit+(int)count;
            if (from>=0 && from<64 && (old.fx.xmm[reg][lane*8+(unsigned)from/8]&(1u<<((unsigned)from%8))))
                expected[lane*8+bit/8]|=(uint8_t)(1u<<(bit%8));
        }
        assert(!memcmp(s.fx.xmm[reg],expected,16));
        for(unsigned i=0;i<16;++i)if(i!=reg)assert(!memcmp(s.fx.xmm[i],old.fx.xmm[i],16));
        assert(r.instructions==1 && s.rip==old.rip+sizeof code);unchanged(&s,&old);
    }
    /* Exact original ELF continuation through its first store. The stack
     * contents were not captured, so this data/address fixture is synthetic. */
    const uint8_t code[]={0x0f,0x28,0xd8,0xf3,0x0f,0x7e,0x40,0x08,0x48,0x83,0xc0,0x08,
        0x66,0x0f,0x73,0xd3,0x09,0x0f,0x28,0xe0,0x66,0x0f,0x73,0xf4,0x37,0x0f,0x28,0xcc,
        0x0f,0x56,0xcb,0x66,0x0f,0xd6,0x48,0xf8};
    Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[0]=DATA_VA+0x100;
    s.rflags=0x246;put64(s.fx.xmm[0],UINT64_C(0xd32890bfd4b0af53));put64(s.fx.xmm[0]+8,0);
    const uint64_t next=UINT64_C(0x9123456789abcdef);
    put64(f.data+0x108,next);uint8_t memory[sizeof f.data];memcpy(memory,f.data,sizeof memory);
    const SkrX64SystemState old=s;memcpy(f.code+WITNESS_PC-CODE_VA,code,sizeof code);
    SkrX64SystemConfig c=config(&f,0);SkrX64RunResult r;
    assert(skr_x64_run_system(&f.machine,&f.paging,&c,CODE_VA,sizeof f.code,&s,9,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    const uint64_t right=UINT64_C(0xd32890bfd4b0af53)>>9,left=next<<55,value=right|left;
    put64(memory+0x100,value);
    assert(r.instructions==9 && s.rip==old.rip+sizeof code && !memcmp(f.data,memory,sizeof memory));
    assert(s.registers[0]==old.registers[0]+8 && !memcmp(s.registers+1,old.registers+1,sizeof s.registers-8));
    assert(get64(s.fx.xmm[0])==next && get64(s.fx.xmm[1])==value && get64(s.fx.xmm[3])==right && get64(s.fx.xmm[4])==left);
    for(unsigned i=0;i<16;++i)if(i==0||i==1||i==3||i==4)assert(get64(s.fx.xmm[i]+8)==0);else assert(!memcmp(s.fx.xmm[i],old.fx.xmm[i],16));
    assert(s.rflags==0x202 && s.defined_flags==old.defined_flags && s.fx.mxcsr==old.fx.mxcsr);
    assert(!memcmp(&s.x87,&old.x87,sizeof s.x87) && !r.mmio_accesses && !f.mmio_calls);
}
static void verify_movdqa_witness(SkrX64RunMode mode) {
    Fixture f; init(&f); SkrX64SystemState s = initial();
    const uint64_t base = UINT64_C(0x47b000), pc = UINT64_C(0x47b99f);
    const uint64_t source = UINT64_C(0x5a28b0), destination = UINT64_C(0x5eee80);
    pte(&f, base, CODE_PA | PTE_P | PTE_U);
    pte(&f, base + PAGE, (CODE_PA + PAGE) | PTE_P | PTE_U);
    pte(&f, UINT64_C(0x5a2000), DATA_PA | PTE_P | PTE_U | PTE_NX);
    pte(&f, UINT64_C(0x5ee000), (DATA_PA + PAGE) | PTE_P | PTE_W | PTE_U | PTE_NX);
    /* Physical S20 GPRs; exact pinned constant is { UINT64_MAX, 0 }. */
    const uint64_t registers[] = {0,0x5eee70,1,0x5ee180,UINT64_C(0x7ffe16955f00),2,0x88,0x5edfe0,
                                  0x5ebbb8,0,0x53053053,0x246,1,1,0x5ef260,0};
    memcpy(s.registers, registers, sizeof registers); s.rip = pc;
    uint8_t value[16] = {0}; put64(value, UINT64_MAX);
    memcpy(f.data + 0x8b0, value, sizeof value);
    uint8_t memory[sizeof f.data]; memcpy(memory, f.data, sizeof memory);
    const SkrX64SystemState before = s;
    memcpy(f.code + pc - base, physical_movdqa, sizeof physical_movdqa);
    SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
    const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
        base, sizeof f.code, &s, 1, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "physical S20 MOVDQA witness: status=%s (%d) retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), (int)status, r.instructions, s.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    assert(s.rip == pc + sizeof physical_movdqa && r.memory_address == source && r.memory_width == 16);
    assert(!r.mmio_accesses && !memcmp(s.fx.xmm[0], value, sizeof value));
    assert((leaf(&f, source) & (PTE_A | PTE_D)) == PTE_A);
    assert(!memcmp(f.data, memory, sizeof memory)); unchanged(&s, &before);
    for (unsigned i = 1; i < 16; ++i) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
    /* Exact next seven instructions, including the branch selected by RSI=0x88. */
    const uint8_t chain[] = {0x48,0x89,0xd0, 0x48,0xc1,0xe0,0x04, 0x48,0x8d,0x7e,0x01,
        0x48,0x01,0xc8, 0x0f,0x11,0x00, 0x48,0x83,0xff,0x01, 0x0f,0x87,0x06,0xff,0xff,0xff};
    memcpy(f.code + s.rip - base, chain, sizeof chain);
    assert(skr_x64_run_system(&f.machine, &f.paging, &c, base, sizeof f.code,
        &s, 7, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 7 && s.rip == UINT64_C(0x47b8c8));
    assert(s.registers[0] == destination && s.registers[7] == 0x89);
    memcpy(memory + PAGE + 0xe80, value, sizeof value);
    assert(!memcmp(f.data, memory, sizeof memory));
    assert(!memcmp(s.fx.xmm[0], value, sizeof value) && !memcmp(&s.x87, &before.x87, sizeof s.x87));
    for (unsigned i = 1; i < 16; ++i) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
    for (unsigned dst = 0; dst < 16; ++dst) {
        init(&f); s = initial(); s.registers[7] = DATA_VA + 0x120;
        const SkrX64SystemState old = s;
        for (unsigned i = 0; i < 16; ++i) value[i] = (uint8_t)(0xf1 - 7*i);
        memcpy(f.data + 0x120, value, sizeof value);
        const uint8_t code[] = {0x66, (uint8_t)(dst >= 8 ? 0x44 : 0x40), 0x0f,0x6f,
                                (uint8_t)(((dst & 7) << 3) | 7)};
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && r.memory_width == 16 && !memcmp(s.fx.xmm[dst], value, 16));
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], old.fx.xmm[i], 16));
        unchanged(&s, &old);
    }
}
static void verify_movups_load_witness(SkrX64RunMode mode) {
    /* Exact pinned bytes [0x416180,0x4162a0), covering the physical 64-byte
     * path. Longer-copy branches and the alternate entry are not exercised. */
    static const uint8_t routine[] = {
        0x48,0x89,0xf8,0x48,0x01,0xd0,0xeb,0x0b,0x0f,0x1f,0x84,0x00,
        0x00,0x00,0x00,0x00,0x48,0x89,0xf8,0x48,0x83,0xfa,0x10,0x0f,
        0x82,0x83,0x00,0x00,0x00,0x0f,0x10,0x06,0x48,0x83,0xfa,0x20,
        0x0f,0x87,0xe3,0x00,0x00,0x00,0x0f,0x10,0x4c,0x16,0xf0,0x0f,
        0x11,0x07,0x0f,0x11,0x4c,0x17,0xf0,0xc3,0x0f,0x1f,0x84,0x00,
        0x00,0x00,0x00,0x00,0x48,0x89,0xf8,0x48,0x01,0xd0,0xeb,0x3b,
        0x66,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,
        0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x66,
        0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x66,0x2e,
        0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x66,0x2e,0x0f,
        0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x90,0x48,0x89,0xf8,0x48,
        0x83,0xfa,0x10,0x72,0x17,0x0f,0x10,0x06,0x48,0x83,0xfa,0x20,
        0x77,0x6e,0x0f,0x10,0x4c,0x16,0xf0,0x0f,0x11,0x07,0x0f,0x11,
        0x4c,0x17,0xf0,0xc3,0x83,0xfa,0x08,0x73,0x2b,0x83,0xfa,0x04,
        0x73,0x16,0x83,0xfa,0x01,0x7c,0x10,0x8a,0x0e,0x74,0x0a,0x0f,
        0xb7,0x74,0x16,0xfe,0x66,0x89,0x74,0x17,0xfe,0x88,0x0f,0xc3,
        0x8b,0x4c,0x16,0xfc,0x8b,0x36,0x89,0x4c,0x17,0xfc,0x89,0x37,
        0xc3,0x0f,0x1f,0x00,0x48,0x8b,0x4c,0x16,0xf8,0x48,0x8b,0x36,
        0x48,0x89,0x37,0x48,0x89,0x4c,0x17,0xf8,0xc3,0x0f,0x10,0x54,
        0x16,0xf0,0x0f,0x10,0x5c,0x16,0xe0,0x0f,0x11,0x07,0x0f,0x11,
        0x4f,0x10,0x0f,0x11,0x54,0x17,0xf0,0x0f,0x11,0x5c,0x17,0xe0,
        0xc3,0x0f,0x1f,0x00,0x48,0x3b,0x15,0x01,0x8a,0x1d,0x00,0x0f,
        0x87,0x73,0x01,0x00,0x00,0x48,0x81,0xfa,0x80,0x00,0x00,0x00,
        0x77,0x4a,0x0f,0x10,0x4e,0x10,0x48,0x83,0xfa,0x40,0x76,0xc1,
    };
    Fixture f; init(&f); SkrX64SystemState s = initial();
    const uint64_t base = UINT64_C(0x416000), entry = base + 0x180, pc = base + 0x19d;
    const uint64_t source = UINT64_C(0x5e5660), destination = UINT64_C(0x38661378);
    const uint64_t stack = UINT64_C(0x7ffe16955ef8), returned = base + 0x1f00;
    /* Share the fixture's table pages across these distinct virtual paths.
     * Their leaf indices are distinct, including destination and high stack. */
    const uint64_t mapped[] = {base, base + PAGE, source, destination, stack};
    for (unsigned i = 0; i < sizeof mapped/sizeof mapped[0]; ++i)
        for (unsigned l = 0; l < 3; ++l)
            put64(f.tables + table_offset(l, mapped[i]),
                  (TABLE_PA + (l + 1) * PAGE) | PTE_P | PTE_W | PTE_U);
    pte(&f, base, CODE_PA | PTE_P | PTE_U);
    pte(&f, base + PAGE, (CODE_PA + PAGE) | PTE_P | PTE_U);
    pte(&f, source, DATA_PA | PTE_P | PTE_U | PTE_NX);
    pte(&f, destination, (DATA_PA + PAGE) | PTE_P | PTE_W | PTE_U | PTE_NX);
    pte(&f, stack, STACK_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
    /* Physical S21 GPRs. The payload and return sentinel are test fixtures;
     * physical memory contents and the caller return address were not logged. */
    const uint64_t registers[] = {0x386613b8,0x5eee70,0x40,0x5ee180,stack,0x40,source,destination,
                                  0x5ebbb8,0x82,0x53053053,0x246,1,1,0x5ef260,0};
    memcpy(s.registers, registers, sizeof registers); s.rip = pc;
    uint8_t value[64]; for (unsigned i = 0; i < sizeof value; ++i) value[i] = (uint8_t)(19*i + 0x57);
    memcpy(f.data + 0x660, value, sizeof value);
    uint8_t memory[sizeof f.data]; memcpy(memory, f.data, sizeof memory);
    put64(f.stack + (stack & (PAGE - 1)), returned);
    const SkrX64SystemState before = s;
    memcpy(f.code + entry - base, routine, sizeof routine);
    assert(!memcmp(f.code + pc - base, physical_movups_load, sizeof physical_movups_load));
    SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
    const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
        base, sizeof f.code, &s, 1, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "physical S21 MOVUPS load witness: status=%s (%d) retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), (int)status, r.instructions, s.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    assert(s.rip == pc + sizeof physical_movups_load && r.memory_address == source && r.memory_width == 16);
    assert(!r.mmio_accesses && !memcmp(s.fx.xmm[0], value, 16));
    assert((leaf(&f, source) & (PTE_A | PTE_D)) == PTE_A);
    assert(!memcmp(f.data, memory, sizeof memory)); unchanged(&s, &before);
    for (unsigned i = 1; i < 16; ++i) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
    /* RDX=64 selects JA 41628d, then JBE 416261. All four loads precede
     * the stores; the fourteen remaining instructions include RET 41627c. */
    assert(skr_x64_run_system(&f.machine, &f.paging, &c, base, sizeof f.code,
        &s, 14, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 14 && s.rip == returned && s.registers[4] == stack + 8);
    for (unsigned i = 0; i < 16; ++i) if (i != 4) assert(s.registers[i] == before.registers[i]);
    memcpy(memory + PAGE + 0x378, value, sizeof value);
    assert(!memcmp(f.data, memory, sizeof memory));
    assert((leaf(&f, source) & (PTE_A | PTE_D)) == PTE_A);
    assert((leaf(&f, destination) & (PTE_A | PTE_D)) == (PTE_A | PTE_D));
    assert(!memcmp(s.fx.xmm[0], value, 16) && !memcmp(s.fx.xmm[1], value + 16, 16));
    assert(!memcmp(s.fx.xmm[2], value + 48, 16) && !memcmp(s.fx.xmm[3], value + 32, 16));
    assert(!memcmp(&s.x87, &before.x87, sizeof s.x87));
    assert(s.fx.mxcsr == before.fx.mxcsr && s.fx.ip_high == before.fx.ip_high &&
           s.fx.operand_high == before.fx.operand_high && s.fx.initialized == before.fx.initialized);
    for (unsigned i = 4; i < 16; ++i) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
    /* Re-run only the same 64-byte branch with aligned, unaligned, page-
     * crossing and overlapping operands. The entry returns destination+64. */
    const unsigned offsets[][2] = {{0x100,0x500},{0x101,0x507},{PAGE-17,0x900},
                                   {0x800,PAGE-7},{0x221,0x228},{0x228,0x221},{0x223,0x223}};
    for (unsigned n = 0; n < sizeof offsets/sizeof offsets[0]; ++n) {
        init(&f); s = initial();
        pte(&f, base, CODE_PA | PTE_P | PTE_U);
        pte(&f, base + PAGE, (CODE_PA + PAGE) | PTE_P | PTE_U);
        pte(&f, STACK_VA, STACK_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
        memcpy(f.code + entry - base, routine, sizeof routine);
        f.code[returned - base] = 0x0f; f.code[returned - base + 1] = 0x0b;
        s.rip = entry; s.registers[2] = 64;
        s.registers[6] = DATA_VA + offsets[n][0]; s.registers[7] = DATA_VA + offsets[n][1];
        s.registers[4] = STACK_VA + PAGE - 8; put64(f.stack + PAGE - 8, returned);
        for (size_t i = 0; i < sizeof f.data; ++i) f.data[i] = (uint8_t)(13*i + 0x39);
        memcpy(memory, f.data, sizeof memory);
        memmove(memory + offsets[n][1], memory + offsets[n][0], 64);
        c = config(&f, 0);
        assert(skr_x64_run_system(&f.machine, &f.paging, &c, base, sizeof f.code,
            &s, 64, mode, &r) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(r.instructions == 20 && s.rip == returned && s.registers[4] == STACK_VA + PAGE);
        assert(s.registers[0] == DATA_VA + offsets[n][1] + 64);
        assert(!memcmp(f.data, memory, sizeof memory) && !r.mmio_accesses && !f.mmio_calls);
    }
    for (unsigned dst = 0; dst < 16; ++dst) {
        init(&f); s = initial(); s.registers[7] = DATA_VA + 0x121;
        const SkrX64SystemState old = s;
        memcpy(f.data + 0x121, value, 16);
        const uint8_t code[] = {(uint8_t)(dst >= 8 ? 0x44 : 0x40), 0x0f,0x10,
                                (uint8_t)(((dst & 7) << 3) | 7)};
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && r.memory_width == 16 && !memcmp(s.fx.xmm[dst], value, 16));
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], old.fx.xmm[i], 16));
        unchanged(&s, &old);
    }
}
static void verify_strlen_witness(SkrX64RunMode mode) {
    /* Pinned first-block path [0x4bd2b0,0x4bd2ea). The actual ELF input
     * begins with NUL; memory comparisons and the long scan are not reached. */
    static const uint8_t routine[] = {
        0x66,0x0f,0xef,0xc0,0x66,0x0f,0xef,0xc9,0x66,0x0f,0xef,0xd2,
        0x66,0x0f,0xef,0xdb,0x48,0x89,0xf8,0x48,0x89,0xf9,0x48,0x81,
        0xe1,0xff,0x0f,0x00,0x00,0x48,0x81,0xf9,0xcf,0x0f,0x00,0x00,
        0x77,0x6a,0xf3,0x0f,0x6f,0x20,0x66,0x0f,0x74,0xe0,0x66,0x0f,
        0xd7,0xd4,0x85,0xd2,0x74,0x04,0x0f,0xbc,0xc2,0xc3
    };
    static const uint8_t value[] = {0,8,4,0,0x62,0x61,0x64,0x20,0x62,0x79,0x74,0x65,0x20,0x63,0x6f,0x75};
    Fixture f; init(&f); SkrX64SystemState s = initial();
    const uint64_t base = UINT64_C(0x4bd000), pc = base + 0x2b0, returned = base + 0x1f00;
    const uint64_t source = UINT64_C(0x5bd759), stack = UINT64_C(0x7ffe16955e88);
    const uint64_t mapped[] = {base, base + PAGE, source, stack};
    for (unsigned i = 0; i < sizeof mapped/sizeof mapped[0]; ++i)
        for (unsigned l = 0; l < 3; ++l)
            put64(f.tables + table_offset(l, mapped[i]),
                  (TABLE_PA + (l + 1) * PAGE) | PTE_P | PTE_W | PTE_U);
    pte(&f, base, CODE_PA | PTE_P | PTE_U);
    pte(&f, base + PAGE, (CODE_PA + PAGE) | PTE_P | PTE_U);
    pte(&f, source, DATA_PA | PTE_P | PTE_U | PTE_NX);
    pte(&f, stack, STACK_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
    /* All physical S22 GPRs. The sixteen source bytes are the pinned ELF
     * constant; only the caller's return sentinel is synthetic. */
    const uint64_t registers[] = {0xb,0,1,2,stack,0,source,source,0x1000000,0,0x1000,0x202,
                                  1,0x4006e0,source,0};
    memcpy(s.registers, registers, sizeof registers); s.rip = pc;
    memcpy(f.data + 0x759, value, sizeof value); put64(f.stack + (stack & (PAGE - 1)), returned);
    uint8_t memory[sizeof f.data]; memcpy(memory, f.data, sizeof memory);
    memcpy(f.code + pc - base, routine, sizeof routine);
    const SkrX64SystemState before = s; SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
    const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
        base, sizeof f.code, &s, 1, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "physical S22 PXOR witness: status=%s (%d) retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), (int)status, r.instructions, s.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1 && s.rip == pc + 4);
    const uint8_t zero[16] = {0}; assert(!memcmp(s.fx.xmm[0], zero, 16));
    unchanged(&s, &before);
    for (unsigned i = 1; i < 16; ++i) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
    /* Both conditional branches fall through. Mask bits 0 and 3 are set,
     * so BSF returns zero and RET reaches the fixture caller. */
    assert(skr_x64_run_system(&f.machine, &f.paging, &c, base, sizeof f.code,
        &s, 15, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 15 && s.rip == returned && s.registers[4] == stack + 8);
    assert(s.registers[0] == 0 && s.registers[1] == 0x759 && s.registers[2] == 9);
    for (unsigned i = 3; i < 16; ++i) if (i != 4) assert(s.registers[i] == before.registers[i]);
    for (unsigned i = 0; i < 4; ++i) assert(!memcmp(s.fx.xmm[i], zero, 16));
    const uint8_t comparison[16] = {0xff,0,0,0xff};
    assert(!memcmp(s.fx.xmm[4], comparison, 16));
    for (unsigned i = 5; i < 16; ++i) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
    assert(!memcmp(&s.x87, &before.x87, sizeof s.x87));
    assert(s.fx.mxcsr == before.fx.mxcsr && s.fx.ip_high == before.fx.ip_high &&
           s.fx.operand_high == before.fx.operand_high && s.fx.initialized == before.fx.initialized);
    assert(!memcmp(f.data, memory, sizeof memory) && !r.mmio_accesses && !f.mmio_calls);
    assert((leaf(&f, source) & (PTE_A | PTE_D)) == PTE_A);
    /* Every first-block terminator, at aligned/unaligned addresses and the
     * last offset admitted by this branch. No long-string path is exercised. */
    const unsigned offsets[] = {0x120,0x129,PAGE-49};
    for (unsigned o = 0; o < sizeof offsets/sizeof offsets[0]; ++o)
    for (unsigned length = 0; length < 16; ++length) {
        init(&f); s = initial();
        pte(&f, base, CODE_PA | PTE_P | PTE_U);
        pte(&f, base + PAGE, (CODE_PA + PAGE) | PTE_P | PTE_U);
        pte(&f, DATA_VA, DATA_PA | PTE_P | PTE_U | PTE_NX);
        pte(&f, STACK_VA, STACK_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
        memcpy(f.code + pc - base, routine, sizeof routine);
        f.code[returned - base] = 0x0f; f.code[returned - base + 1] = 0x0b;
        s.rip = pc; s.registers[7] = DATA_VA + offsets[o]; s.registers[4] = STACK_VA + PAGE - 8;
        put64(f.stack + PAGE - 8, returned); f.data[offsets[o] + length] = 0;
        memcpy(memory, f.data, sizeof memory); c = config(&f, 0);
        assert(skr_x64_run_system(&f.machine, &f.paging, &c, base, sizeof f.code,
            &s, 64, mode, &r) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(r.instructions == 16 && s.rip == returned && s.registers[4] == STACK_VA + PAGE);
        assert(s.registers[0] == length && s.registers[2] == (UINT64_C(1) << length));
        assert(!memcmp(f.data, memory, sizeof memory) && !r.mmio_accesses && !f.mmio_calls);
    }
}
static void verify_byte_vector_forms(SkrX64RunMode mode) {
    for (unsigned form = 0; form < 6; ++form)
    for (unsigned dst = 0; dst < 16; ++dst) for (unsigned src = 0; src < 16; ++src) {
        Fixture f; init(&f); SkrX64SystemState s = initial();
        if (form == 1 && dst != src)
            for (unsigned i = 0; i < 16; i += 3) s.fx.xmm[src][i] = s.fx.xmm[dst][i];
        SkrX64SystemState before = s;
        const uint8_t code[] = {0x66,(uint8_t)(0x40 | (dst >= 8 ? 4 : 0) | (src >= 8 ? 1 : 0)),
            0x0f,(uint8_t)(form == 0 ? 0xef : form == 1 ? 0x74 : form == 2 ? 0xd7 :
                          form == 3 ? 0xf8 : form == 4 ? 0xeb : 0x6f),
            (uint8_t)(0xc0 | ((dst & 7) << 3) | (src & 7))};
        SkrX64RunResult r;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.rip == before.rip + sizeof code);
        if (form == 2) {
            uint32_t mask = 0;
            for (unsigned i = 0; i < 16; ++i) if (before.fx.xmm[src][i] & 0x80) mask |= 1u << i;
            before.registers[dst] = mask; /* r32 writes clear all high GPR bits, also ESP. */
            assert(!memcmp(&s.fx, &before.fx, sizeof s.fx));
        } else {
            uint8_t expected[16];
            for (unsigned i = 0; i < 16; ++i)
                expected[i] = form == 1 ? (before.fx.xmm[dst][i] == before.fx.xmm[src][i] ? 0xff : 0) :
                              form == 3 ? (uint8_t)(before.fx.xmm[dst][i] - before.fx.xmm[src][i]) :
                              form == 4 ? (uint8_t)(before.fx.xmm[dst][i] | before.fx.xmm[src][i]) :
                              form == 5 ? before.fx.xmm[src][i] :
                                          (uint8_t)(before.fx.xmm[dst][i] ^ before.fx.xmm[src][i]);
            assert(!memcmp(s.fx.xmm[dst], expected, 16));
            for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
        }
        unchanged(&s, &before);
    }
    /* Every bit position plus empty/full/alternating masks. Non-sign bits
     * vary independently, and an extended XMM source is used throughout. */
    for (unsigned pattern = 0; pattern < 20; ++pattern) {
        const uint32_t mask = pattern == 0 ? 0 : pattern == 1 ? 0xffff :
                              pattern == 2 ? 0xaaaa : pattern == 3 ? 0x5555 : 1u << (pattern - 4);
        Fixture f; init(&f); SkrX64SystemState s = initial();
        for (unsigned i = 0; i < 16; ++i)
            s.fx.xmm[15][i] = (uint8_t)(((13*i + 5) & 0x7f) | ((mask & (1u << i)) ? 0x80 : 0));
        SkrX64SystemState before = s; before.registers[0] = mask;
        const uint8_t code[] = {0x66,0x41,0x0f,0xd7,0xc7}; /* eax,xmm15 */
        SkrX64RunResult r;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.registers[0] == mask && !memcmp(&s.fx, &before.fx, sizeof s.fx));
        unchanged(&s, &before);
    }
}
static void verify_strcmp_witness(SkrX64RunMode mode) {
    /* Exact selected strcmp fragments; unrelated alignment/long loops are
     * not copied into the executable fixture. */
    static const uint8_t entry[] = {
        0x66,0x0f,0x12,0x0f,0x66,0x0f,0x12,0x16,0x66,0x0f,0x16,0x4f,
        0x08,0x66,0x0f,0x16,0x56,0x08,0x66,0x0f,0xef,0xc0,0x66,0x0f,
        0x74,0xc1,0x66,0x0f,0x74,0xca,0x66,0x0f,0xf8,0xc8,0x66,0x0f,
        0xd7,0xd1,0x81,0xea,0xff,0xff,0x00,0x00,0x0f,0x85,0xc8,0x13,
        0x00,0x00,0x48,0x83,0xc6,0x10,0x48,0x83,0xc7,0x10,0x48,0x83,
        0xe6,0xf0,0x48,0x83,0xe7,0xf0,0xba,0xff,0xff,0x00,0x00,0x45,
        0x31,0xc0,0x83,0xe1,0x0f,0x83,0xe0,0x0f,0x39,0xc1,0x74,0x26,
        0x77,0x07,0x41,0x89,0xd0,0x91,0x48,0x87,0xf7,0x4c,0x8d,0x48,
        0x0f,0x49,0x29,0xc9,0x4c,0x8d,0x15,0x7f,0xea,0x0e,0x00,0x4f,
        0x63,0x0c,0x8a,0x4f,0x8d,0x14,0x0a,0x41,0xff,0xe2,
    };
    static const uint8_t align_four[] = {
        0x66,0x0f,0xef,0xc0,0x66,0x0f,0x6f,0x17,0x66,0x0f,0x6f,0x0e,
        0x66,0x0f,0x74,0xc1,0x66,0x0f,0x73,0xfa,0x04,0x66,0x0f,0x74,
        0xd1,0x66,0x0f,0xf8,0xd0,0x66,0x44,0x0f,0xd7,0xca,0xd3,0xea,
        0x41,0xd3,0xe9,0x44,0x29,0xca,0x0f,0x85,0xd5,0x04,0x00,0x00,
    };
    static const uint8_t finish[] = {
        0x48,0x8d,0x3c,0x07,0x48,0x8d,0x34,0x0e,0x45,0x85,0xc0,0x74,
        0x0e,0x48,0x87,0xf7,0x66,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,
        0x00,0x00,0x00,0x48,0x0f,0xbc,0xd2,0x0f,0xb6,0x0c,0x16,0x0f,
        0xb6,0x04,0x17,0x29,0xc8,0xc3,
    };
    static const uint8_t vdso[] = {
        0x00,0x5f,0x5f,0x76,0x64,0x73,0x6f,0x5f,0x63,0x6c,0x6f,0x63,
        0x6b,0x5f,0x67,0x65,0x74,0x74,0x69,0x6d,0x65,0x00,0x5f,0x5f,
        0x76,0x64,0x73,0x6f,0x5f,0x63,0x6c,0x6f,
    };
    static const uint8_t constant[] = {
        0x66,0x6f,0x2e,0x68,0x00,0x5f,0x5f,0x76,0x64,0x73,0x6f,0x5f,
        0x63,0x6c,0x6f,0x63,0x6b,0x5f,0x67,0x65,0x74,0x74,0x69,0x6d,
        0x65,0x00,0x5f,0x5f,0x76,0x64,0x73,0x6f,
    };

    const uint64_t base = UINT64_C(0x4b9000), pc = UINT64_C(0x4b9fe6), returned = base + 0x2f00;
    const uint64_t left = UINT64_C(0x7f2cb8e88341), right = UINT64_C(0x5be945);
    const uint64_t stack = UINT64_C(0x7ffe16955ca8), table = UINT64_C(0x5a8ad0);
    /* Case zero uses captured GPRs and artifact-derived bytes. The dynamic
     * vDSO mapping is inferred from the matching kernel image, not captured
     * guest RAM. Other cases introduce a mismatch or an earlier terminator. */
    for (unsigned variant = 0; variant < 23; ++variant) {
        Fixture f; init(&f); SkrX64SystemState s = initial();
        uint8_t code[3 * PAGE], jump[PAGE] = {0};
        memset(code, 0x90, sizeof code);
        const uint64_t code_pa = CODE_PA + sizeof f.code, jump_pa = DATA_PA + sizeof f.data;
        assert(skr_machine_map_ram(&f.machine, code_pa, code, sizeof code,
                   SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
        assert(skr_machine_map_ram(&f.machine, jump_pa, jump, sizeof jump,
                   SKR_MACHINE_READ) == SKR_MACHINE_OK);
        const uint64_t mapped[] = {base, base + PAGE, base + 2*PAGE, left, right, stack, table};
        for (unsigned i = 0; i < sizeof mapped/sizeof mapped[0]; ++i)
            for (unsigned l = 0; l < 3; ++l)
                put64(f.tables + table_offset(l, mapped[i]),
                      (TABLE_PA + (l + 1) * PAGE) | PTE_P | PTE_W | PTE_U);
        for (unsigned i = 0; i < 3; ++i) pte(&f, base + i*PAGE, (code_pa + i*PAGE) | PTE_P | PTE_U);
        pte(&f, left, DATA_PA | PTE_P | PTE_U | PTE_NX);
        pte(&f, right, (DATA_PA + PAGE) | PTE_P | PTE_U | PTE_NX);
        pte(&f, table, jump_pa | PTE_P | PTE_U | PTE_NX);
        pte(&f, stack, STACK_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
        memcpy(code + pc - base, entry, sizeof entry);
        memcpy(code + UINT64_C(0x4baec0) - base, align_four, sizeof align_four);
        memcpy(code + UINT64_C(0x4bb3c5) - base, finish, sizeof finish);
        code[returned - base] = 0x0f; code[returned - base + 1] = 0x0b;
        /* Exact signed jump-table entry 11: 0x5a8ad0 + signext(fff123f0) = 0x4baec0. */
        const uint8_t slot[] = {0xf0,0x23,0xf1,0xff};
        memcpy(jump + 0xadc + 8*4, slot, sizeof slot); /* table offset 0xad0 + 11*4 */
        memcpy(f.data + 0x340, vdso, sizeof vdso);
        memcpy(f.data + PAGE + 0x940, constant, sizeof constant);
        if (variant && variant <= 21) f.data[0x341 + variant - 1] ^= 0x80;
        if (variant == 22) f.data[0x341] = 0;
        uint8_t memory[sizeof f.data]; memcpy(memory, f.data, sizeof memory);
        const uint64_t registers[] = {1,5,0xc,UINT64_C(0x7f2cb8e882a8),stack,0,right,left,
            0,UINT64_C(0x7f2cb8e882a8),right,0x38662020,0x38662020,0x5e8140,
            UINT64_C(0x7f2cb8e88198),UINT64_C(0x7f2cb8e88320)};
        memcpy(s.registers, registers, sizeof registers); s.rip = pc;
        put64(f.stack + (stack & (PAGE - 1)), returned);
        const SkrX64SystemState before = s; SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
        if (!variant) {
            const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
                base, sizeof code, &s, 1, mode, &r);
            if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
                fprintf(stderr, "physical S23 MOVLPD witness: status=%s (%d) retired=%zu rip=%016" PRIx64 "\n",
                        skr_x64_run_status_name(status), (int)status, r.instructions, s.rip);
            assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1 && s.rip == pc + 4);
            uint8_t expected[16]; memcpy(expected, before.fx.xmm[1], 16); memcpy(expected, vdso + 1, 8);
            assert(r.memory_address == left && r.memory_width == 8 && !memcmp(s.fx.xmm[1], expected, 16));
            for (unsigned i = 0; i < 16; ++i) if (i != 1) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
            unchanged(&s, &before);
        }
        const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
            base, sizeof code, &s, 128, mode, &r);
        if (status != SKR_X64_RUN_UNSUPPORTED_GUEST || s.rip != returned)
            fprintf(stderr, "S23 strcmp variant %u: status=%s retired=%zu rip=%016" PRIx64 "\n",
                    variant, skr_x64_run_status_name(status), r.instructions, s.rip);
        assert(status == SKR_X64_RUN_UNSUPPORTED_GUEST && s.rip == returned);
        assert(r.instructions == (!variant ? 48 : variant <= 16 || variant == 22 ? 16 : 49));
        const uint32_t expected_return = variant == 22 ? (uint32_t)(0u - vdso[1]) : variant ? 128 : 0;
        assert(s.registers[0] == expected_return && s.registers[4] == stack + 8);
        if (!variant) {
            assert(s.registers[1] == 0 && s.registers[2] == 4);
            assert(s.registers[6] == right + 16 && s.registers[7] == left + 16);
        }
        assert(!memcmp(f.data, memory, sizeof memory) && !r.mmio_accesses && !f.mmio_calls);
        assert((leaf(&f, left) & (PTE_A | PTE_D)) == PTE_A);
        assert((leaf(&f, right) & (PTE_A | PTE_D)) == PTE_A);
        assert(!memcmp(&s.x87, &before.x87, sizeof s.x87));
        assert(s.fx.mxcsr == before.fx.mxcsr && s.fx.ip_high == before.fx.ip_high &&
               s.fx.operand_high == before.fx.operand_high && s.fx.initialized == before.fx.initialized);
        for (unsigned i = 3; i < 16; ++i) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
    }
}
/* A complete pinned strcmp fixture is shared only by the S25 checkpoint and
 * the six-by-six startup symbol-name matrix. Other bytes are test scaffolding. */
static void init_pinned_strcmp(Fixture *f, uint8_t code[3 * PAGE], uint8_t jump[PAGE]) {
    init(f); memset(code, 0x90, 3 * PAGE); memset(jump, 0, PAGE);
    const uint64_t base = UINT64_C(0x4b9000), returned = base + 0x2f00;
    const uint64_t left = UINT64_C(0x7f2cb8e88000), right = UINT64_C(0x5be000);
    const uint64_t stack = UINT64_C(0x7ffe16955000), table = UINT64_C(0x5a8ad0);
    const uint64_t code_pa = CODE_PA + sizeof f->code, jump_pa = DATA_PA + sizeof f->data;
    assert(skr_machine_map_ram(&f->machine, code_pa, code, 3 * PAGE,
               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, jump_pa, jump, PAGE,
               SKR_MACHINE_READ) == SKR_MACHINE_OK);
    const uint64_t mapped[] = {base, base + PAGE, base + 2*PAGE, left, right, stack, table};
    for (unsigned i = 0; i < sizeof mapped/sizeof mapped[0]; ++i)
        for (unsigned l = 0; l < 3; ++l)
            put64(f->tables + table_offset(l, mapped[i]),
                  (TABLE_PA + (l + 1) * PAGE) | PTE_P | PTE_W | PTE_U);
    for (unsigned i = 0; i < 3; ++i) pte(f, base + i*PAGE, (code_pa + i*PAGE) | PTE_P | PTE_U);
    pte(f, left, DATA_PA | PTE_P | PTE_U | PTE_NX);
    pte(f, right, (DATA_PA + PAGE) | PTE_P | PTE_U | PTE_NX);
    pte(f, table, jump_pa | PTE_P | PTE_U | PTE_NX);
    pte(f, stack, STACK_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
    memcpy(code + 0xfd0, pinned_strcmp_code, sizeof pinned_strcmp_code);
    memcpy(jump + 0xad0, pinned_strcmp_jump, sizeof pinned_strcmp_jump);
    memcpy(f->data + 0x320, pinned_vdso_dynstr, sizeof pinned_vdso_dynstr);
    memcpy(f->data + PAGE + 0x940, pinned_busybox_vdso_names, sizeof pinned_busybox_vdso_names);
    code[returned - base] = 0x0f; code[returned - base + 1] = 0x0b;
}
static void verify_pcmpeqb_memory_witness(SkrX64RunMode mode) {
    /* All 16 GPRs, flags, initialized/MXCSR, all 16 XMMs and these RAM
     * windows are S25 physical telemetry. x87, other FX metadata, paging,
     * stack return slot and return sentinel remain synthetic test state. */
    static const uint8_t left_bytes[] = {
        0x63,0x6b,0x5f,0x67,0x65,0x74,0x72,0x65,0x73,0x00,0x5f,0x5f,
        0x76,0x64,0x73,0x6f,0x5f,0x67,0x65,0x74,0x63,0x70,0x75,0x00,
        0x5f,0x5f,0x76,0x64,0x73,0x6f,0x5f,0x67,0x65,0x74,0x72,0x61,
        0x6e,0x64,0x6f,0x6d,0x00,0x6c,0x69,0x6e,0x75,0x78,0x2d,0x76,
        0x64,0x73,0x6f,0x2e,0x73,0x6f,0x2e,0x31,0x00,0x4c,0x49,0x4e,
        0x55,0x58,0x5f,0x32,
    };
    static const uint8_t right_bytes[] = {
        0x76,0x64,0x73,0x6f,0x5f,0x74,0x69,0x6d,0x65,0x00,0x5f,0x5f,
        0x76,0x64,0x73,0x6f,0x5f,0x67,0x65,0x74,0x63,0x70,0x75,0x00,
        0x5f,0x5f,0x76,0x64,0x73,0x6f,0x5f,0x63,0x6c,0x6f,0x63,0x6b,
        0x5f,0x67,0x65,0x74,0x72,0x65,0x73,0x00,0x5f,0x5f,0x76,0x64,
        0x73,0x6f,0x5f,0x67,0x65,0x74,0x72,0x61,0x6e,0x64,0x6f,0x6d,
        0x00,0x4c,0x44,0x5f,
    };
    static const uint8_t xmm[16][16] = {
        {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xff,0x00,0x00,0x00,0x00,0x00,0x00},
        {0x76,0x64,0x73,0x6f,0x5f,0x74,0x69,0x6d,0x65,0x00,0x5f,0x5f,0x76,0x64,0x73,0x6f},
        {0x76,0x64,0x73,0x6f,0x5f,0x74,0x69,0x6d,0x65,0x00,0x5f,0x5f,0x76,0x64,0x73,0x6f},
        {0x76,0x64,0x73,0x6f,0x5f,0x74,0x69,0x6d,0x65,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
        {0x00,0x5f,0x5f,0x76,0x64,0x73,0x6f,0x5f,0x63,0x6c,0x6f,0x63,0x6b,0x5f,0x67,0x65},
    };
    const uint64_t base = UINT64_C(0x4b9000), pc = UINT64_C(0x4ba06c), returned = base + 0x2f00;
    const uint64_t left = UINT64_C(0x7f2cb8e88360), right = UINT64_C(0x5be970);
    const uint64_t stack = UINT64_C(0x7ffe16955ca8);
    Fixture f; uint8_t code[3 * PAGE], jump[PAGE]; init_pinned_strcmp(&f, code, jump);
    assert(!memcmp(f.data + 0x360, left_bytes, sizeof left_bytes));
    assert(!memcmp(f.data + PAGE + 0x970, right_bytes, sizeof right_bytes));
    memcpy(f.data + 0x360, left_bytes, sizeof left_bytes);
    memcpy(f.data + PAGE + 0x970, right_bytes, sizeof right_bytes);
    uint8_t memory[sizeof f.data]; memcpy(memory, f.data, sizeof memory);
    SkrX64SystemState s = initial();
    const uint64_t registers[] = {0xa,0xa,0xffff,UINT64_C(0x7f2cb8e882d8),stack,0,right,left,
        0,UINT64_C(0x7f2cb8e882d8),0x5be97a,0x38662020,0x38662020,0x5e8140,
        UINT64_C(0x7f2cb8e88198),UINT64_C(0x7f2cb8e88320)};
    memcpy(s.registers, registers, sizeof registers); s.rip = pc;
    s.rflags = 0x246; s.defined_flags = 0x7f; s.fx.initialized = 1; s.fx.mxcsr = 0x1f80;
    memcpy(s.fx.xmm, xmm, sizeof xmm); put64(f.stack + (stack & (PAGE - 1)), returned);
    const SkrX64SystemState before = s; SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
    const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
        base, sizeof code, &s, 1, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "physical S25 PCMPEQB memory witness: status=%s (%d) retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), (int)status, r.instructions, s.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1 && s.rip == pc + 4);
    static const uint8_t compared[] = {0,0,0,0,0,0xff,0,0,0,0xff,0xff,0xff,0xff,0xff,0xff,0xff};
    assert(!memcmp(s.fx.xmm[1], compared, sizeof compared)); unchanged(&s, &before);
    for (unsigned i = 0; i < 16; ++i) if (i != 1) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
    assert(r.memory_address == left && r.memory_width == 16 && !r.mmio_accesses);
    assert(skr_x64_run_system(&f.machine, &f.paging, &c, base, sizeof code,
        &s, 6, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 6 && s.rip == UINT64_C(0x4ba087));
    assert(s.registers[2] == 0 && s.registers[9] == 0x3f);
    assert(skr_x64_run_system(&f.machine, &f.paging, &c, base, sizeof code,
        &s, 64, mode, &r) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(s.rip == returned && r.instructions == 22 && s.registers[0] == 0 && s.registers[4] == stack + 8);
    assert(s.registers[1] == 0 && s.registers[2] == 7 && s.registers[6] == right + 16 && s.registers[7] == left + 16);
    assert(!memcmp(f.data, memory, sizeof memory) && !r.mmio_accesses && !f.mmio_calls);
    assert((leaf(&f, left) & (PTE_A | PTE_D)) == PTE_A && (leaf(&f, right) & (PTE_A | PTE_D)) == PTE_A);
    assert(!memcmp(&s.x87, &before.x87, sizeof s.x87));
    assert(s.fx.mxcsr == before.fx.mxcsr && s.fx.ip_high == before.fx.ip_high &&
           s.fx.operand_high == before.fx.operand_high && s.fx.initialized == before.fx.initialized);
    for (unsigned i = 3; i < 16; ++i) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
}
static void verify_pinned_vdso_names(SkrX64RunMode mode) {
    const unsigned dynamic[] = {0x321,0x335,0x341,0x356,0x36a,0x378};
    const unsigned constant[] = {0x945,0x95a,0x96e,0x97a,0x988,0x99c};
    const uint64_t base = UINT64_C(0x4b9000), returned = base + 0x2f00;
    const uint64_t stack = UINT64_C(0x7ffe16955ca8);
    for (unsigned a = 0; a < 6; ++a) for (unsigned b = 0; b < 6; ++b) {
        Fixture f; uint8_t code[3 * PAGE], jump[PAGE]; init_pinned_strcmp(&f, code, jump);
        SkrX64SystemState s = initial(); s.rip = UINT64_C(0x4b9fd0);
        s.registers[4] = stack; s.registers[7] = UINT64_C(0x7f2cb8e88000) + dynamic[a];
        s.registers[6] = UINT64_C(0x5be000) + constant[b];
        put64(f.stack + (stack & (PAGE - 1)), returned);
        uint8_t memory[sizeof f.data]; memcpy(memory, f.data, sizeof memory);
        const uint8_t *left = memory + dynamic[a], *right = memory + PAGE + constant[b];
        unsigned at = 0; while (left[at] && left[at] == right[at]) ++at;
        const uint32_t expected = (uint32_t)((int)left[at] - (int)right[at]);
        const SkrX64SystemState before = s; SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
        const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
            base, sizeof code, &s, 1024, mode, &r);
        if (status != SKR_X64_RUN_UNSUPPORTED_GUEST || s.rip != returned || s.registers[0] != expected)
            fprintf(stderr, "pinned vDSO strcmp pair %u/%u: status=%s rip=%016" PRIx64
                    " actual=%016" PRIx64 " expected=%08" PRIx32 "\n",
                    a,b,skr_x64_run_status_name(status),s.rip,s.registers[0],expected);
        assert(status == SKR_X64_RUN_UNSUPPORTED_GUEST && s.rip == returned);
        assert(s.registers[0] == expected && s.registers[4] == stack + 8);
        const unsigned saved[] = {3,5,12,13,14,15};
        for (unsigned i = 0; i < sizeof saved/sizeof saved[0]; ++i)
            assert(s.registers[saved[i]] == before.registers[saved[i]]);
        assert(!memcmp(f.data, memory, sizeof memory) && !r.mmio_accesses && !f.mmio_calls);
        assert(!(leaf(&f, before.registers[6]) & PTE_D) && !(leaf(&f, before.registers[7]) & PTE_D));
        assert(!memcmp(&s.x87, &before.x87, sizeof s.x87));
        assert(s.fx.mxcsr == before.fx.mxcsr && s.fx.initialized == before.fx.initialized);
    }
}
static void verify_pcmpeqb_memory_lanes(SkrX64RunMode mode) {
    for (unsigned dst = 0; dst < 16; ++dst) for (unsigned pattern = 0; pattern < 20; ++pattern) {
        Fixture f; init(&f); SkrX64SystemState s = initial();
        const uint32_t mask = pattern == 0 ? 0 : pattern == 1 ? 0xffff :
                              pattern == 2 ? 0xaaaa : pattern == 3 ? 0x5555 : 1u << (pattern - 4);
        s.registers[7] = DATA_VA + PAGE - 16; pte(&f, DATA_VA + PAGE, 0);
        pte(&f, DATA_VA, leaf(&f, DATA_VA) & ~PTE_W);
        for (unsigned i = 0; i < 16; ++i)
            f.data[PAGE - 16 + i] = s.fx.xmm[dst][i] ^ ((mask & (1u << i)) ? 0 : 0x80);
        const SkrX64SystemState before = s;
        const uint8_t code[] = {0x66,(uint8_t)(dst >= 8 ? 0x44 : 0x40),0x0f,0x74,
                                (uint8_t)(((dst & 7) << 3) | 7)};
        SkrX64RunResult r;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        for (unsigned i = 0; i < 16; ++i) assert(s.fx.xmm[dst][i] == ((mask & (1u << i)) ? 0xff : 0));
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
        assert(r.instructions == 1 && r.memory_width == 16 && !r.mmio_accesses && !f.mmio_calls);
        assert((leaf(&f, DATA_VA) & (PTE_A | PTE_D)) == PTE_A); unchanged(&s, &before);
    }
}
static void verify_pcmpeqd_witness(SkrX64RunMode mode) {
    /* Exact S26 checkpoint and the next MOVAPS/CALL. The call's callee is
     * not substituted or executed; its entry is the explicit endpoint. */
    static const uint8_t chain[] = {
        0x66,0x0f,0x76,0xc0,0x0f,0x29,0x05,0x5b,0x11,0x19,0x00,0xe8,0xe6,0xfa,0xff,0xff,
    };
    static const uint8_t captured_object[] = {
        0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x59,0xd7,0x5b,0x00,0x00,0x00,0x00,0x00,
        0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x20,0x20,0x66,0x38,0x00,0x00,0x00,0x00,
        0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x80,0xe1,0x5e,0x00,0x00,0x00,0x00,0x00,
        0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x40,0xe6,0x5e,0x00,0x00,0x00,0x00,0x00,
    };
    const uint64_t base = UINT64_C(0x45a000), pc = UINT64_C(0x45b2ba);
    const uint64_t target = UINT64_C(0x5ec420), object = UINT64_C(0x5ee180);
    const uint64_t stack = UINT64_C(0x7ffe16955ed0);
    Fixture f; init(&f); SkrX64SystemState s = initial();
    const uint64_t mapped[] = {base, base + PAGE, target, object, stack};
    for (unsigned i = 0; i < sizeof mapped/sizeof mapped[0]; ++i)
        for (unsigned l = 0; l < 3; ++l)
            put64(f.tables + table_offset(l, mapped[i]),
                  (TABLE_PA + (l + 1) * PAGE) | PTE_P | PTE_W | PTE_U);
    pte(&f, base, CODE_PA | PTE_P | PTE_U);
    pte(&f, base + PAGE, (CODE_PA + PAGE) | PTE_P | PTE_U);
    pte(&f, target, DATA_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
    pte(&f, object, (DATA_PA + PAGE) | PTE_P | PTE_U | PTE_NX);
    pte(&f, stack, STACK_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
    memcpy(f.code + pc - base, chain, sizeof chain);
    memcpy(f.data + PAGE + 0x180, captured_object, sizeof captured_object);
    uint8_t memory[sizeof f.data], stack_memory[sizeof f.stack];
    memcpy(memory, f.data, sizeof memory); memcpy(stack_memory, f.stack, sizeof stack_memory);
    const uint64_t registers[] = {1,0x5ea920,0,0x5be9b5,stack,0x5e5660,0x1540,object,
        0x5ebe60,0,0x5ed748,0,0x79a0,6,UINT64_C(0x7ffe16955ef8),UINT64_C(0x7ffe16955f00)};
    memcpy(s.registers, registers, sizeof registers); s.rip = pc;
    s.rflags = 0x246; s.defined_flags = 0x7b; s.fx.initialized = 1; s.fx.mxcsr = 0x1f80;
    memset(s.fx.xmm, 0, sizeof s.fx.xmm); memset(s.fx.xmm[4] + 6, 0xff, 10);
    const SkrX64SystemState before = s; SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
    const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
        base, sizeof f.code, &s, 1, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "physical S26 PCMPEQD witness: status=%s (%d) retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), (int)status, r.instructions, s.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1 && s.rip == pc + 4);
    uint8_t ones[16]; memset(ones, 0xff, sizeof ones);
    assert(!memcmp(s.fx.xmm[0], ones, 16) && !memcmp(s.fx.xmm + 1, before.fx.xmm + 1, sizeof s.fx.xmm - 16));
    unchanged(&s, &before); assert(!memcmp(f.data, memory, sizeof memory));
    assert(skr_x64_run_system(&f.machine, &f.paging, &c, base, sizeof f.code,
        &s, 2, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 2 && s.rip == UINT64_C(0x45adb0));
    memcpy(memory + 0x420, ones, sizeof ones);
    put64(stack_memory + ((stack - 8) & (PAGE - 1)), pc + sizeof chain);
    assert(!memcmp(f.data, memory, sizeof memory) && !memcmp(f.stack, stack_memory, sizeof stack_memory));
    SkrX64SystemState expected = before; expected.registers[4] -= 8; unchanged(&s, &expected);
    assert(!memcmp(s.fx.xmm[0], ones, 16) && !memcmp(s.fx.xmm + 1, before.fx.xmm + 1, sizeof s.fx.xmm - 16));
    assert((leaf(&f, target) & (PTE_A | PTE_D)) == (PTE_A | PTE_D));
    assert(!(leaf(&f, object) & (PTE_A | PTE_D)) && !r.mmio_accesses && !f.mmio_calls);
}
static void verify_pcmpeqd_lanes(SkrX64RunMode mode) {
    for (unsigned dst = 0; dst < 16; ++dst) for (unsigned src = 0; src < 16; ++src)
    for (unsigned pattern = 0; pattern < 18; ++pattern) {
        Fixture f; init(&f); SkrX64SystemState s = initial();
        memcpy(s.fx.xmm[src], s.fx.xmm[dst], 16);
        if (pattern && pattern <= 16) s.fx.xmm[src][pattern - 1] ^= 0x80;
        if (pattern == 17) for (unsigned lane = 0; lane < 4; ++lane) s.fx.xmm[src][5 * lane] ^= 1;
        const SkrX64SystemState before = s;
        const uint8_t code[] = {0x66,(uint8_t)(0x40 | (dst >= 8 ? 4 : 0) | (src >= 8 ? 1 : 0)),
                                0x0f,0x76,(uint8_t)(0xc0 | ((dst & 7) << 3) | (src & 7))};
        SkrX64RunResult r;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        for (unsigned lane = 0; lane < 4; ++lane) {
            uint32_t a = 0, b = 0;
            for (unsigned byte = 0; byte < 4; ++byte) {
                a |= (uint32_t)before.fx.xmm[dst][4 * lane + byte] << (8 * byte);
                b |= (uint32_t)before.fx.xmm[src][4 * lane + byte] << (8 * byte);
            }
            for (unsigned byte = 0; byte < 4; ++byte)
                assert(s.fx.xmm[dst][4 * lane + byte] == (a == b ? 0xff : 0));
        }
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
        assert(r.instructions == 1 && s.rip == before.rip + sizeof code);
        unchanged(&s, &before);
    }
}
static void verify_pinned_load_sort(SkrX64RunMode mode) {
    static const uint8_t routine[] = {
        0x4c,0x8d,0x5e,0xff,0x49,0x89,0xf9,0x45,0x31,0xd2,0x66,0x0f,
        0x1f,0x44,0x00,0x00,0x4d,0x89,0xd0,0x49,0x83,0xc2,0x01,0x49,
        0x8b,0x09,0x49,0x39,0xf2,0x73,0x79,0x4c,0x89,0xd0,0x66,0x66,
        0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x0f,0x1f,0x00,
        0x48,0x89,0xc2,0x48,0xc1,0xe2,0x05,0x48,0x8b,0x14,0x17,0x48,
        0x39,0xca,0x73,0x06,0x48,0x89,0xd1,0x49,0x89,0xc0,0x48,0x83,
        0xc0,0x01,0x48,0x39,0xc6,0x75,0xe1,0x49,0xc1,0xe0,0x05,0x49,
        0x01,0xf8,0x49,0x8b,0x08,0xf3,0x41,0x0f,0x6f,0x11,0x66,0x48,
        0x0f,0x6e,0xc1,0xf3,0x41,0x0f,0x6f,0x48,0x10,0x49,0x83,0xc1,
        0x20,0x41,0x0f,0x16,0x40,0x08,0x41,0x0f,0x11,0x10,0xf3,0x41,
        0x0f,0x6f,0x51,0xf0,0x41,0x0f,0x11,0x50,0x10,0x41,0x0f,0x11,
        0x41,0xe0,0x41,0x0f,0x11,0x49,0xf0,0x4d,0x39,0xda,0x72,0x80,
        0xc3,0x0f,0x1f,0x80,0x00,0x00,0x00,0x00,0x4d,0x89,0xc8,0xeb,
        0xbc,
    };
    /* p_vaddr and p_vaddr+p_memsz of the four pinned PT_LOAD headers.
     * l_addr=0 and the link-map address are captured; no PT_GNU_EH_FRAME
     * exists in this ELF, so the helper records an FDE pointer of zero.
     * Allocation address, stack and alternate permutations are synthetic. */
    const uint64_t record[4][4] = {
        {0x400000,0x4006e0,0x5ee180,0}, {0x401000,0x58c285,0x5ee180,0},
        {0x58d000,0x5e4040,0x5ee180,0}, {0x5e5660,0x5f61c8,0x5ee180,0},
    };
    const unsigned offsets[] = {0x180,0x181,PAGE-45};
    const uint64_t base = UINT64_C(0x45a000), entry = base + 0xd10, returned = base + 0xf00;
    for (unsigned a = 0; a < 4; ++a) for (unsigned b = 0; b < 4; ++b) if (b != a)
    for (unsigned c = 0; c < 4; ++c) if (c != a && c != b)
    for (unsigned at = 0; at < sizeof offsets/sizeof offsets[0]; ++at) {
        const unsigned order[] = {a,b,c,6-a-b-c};
        Fixture f; init(&f); SkrX64SystemState s = initial();
        for (unsigned i = 0; i < CODE_PAGES; ++i) pte(&f, base + i*PAGE, (CODE_PA + i*PAGE) | PTE_P | PTE_U);
        memcpy(f.code + entry - base, routine, sizeof routine);
        f.code[returned - base] = 0x0f; f.code[returned - base + 1] = 0x0b;
        pte(&f, STACK_VA, STACK_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
        s.rip = entry; s.registers[7] = DATA_VA + offsets[at]; s.registers[6] = 4;
        s.registers[4] = STACK_VA + PAGE - 8; put64(f.stack + PAGE - 8, returned);
        uint8_t expected[sizeof f.data]; memcpy(expected, f.data, sizeof expected);
        for (unsigned i = 0; i < 4; ++i) for (unsigned q = 0; q < 4; ++q) {
            put64(f.data + offsets[at] + i*32 + q*8, record[order[i]][q]);
            put64(expected + offsets[at] + i*32 + q*8, record[i][q]);
        }
        const SkrX64SystemState before = s; SkrX64SystemConfig cfg = config(&f, 0); SkrX64RunResult r;
        const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &cfg,
            base, sizeof f.code, &s, 1024, mode, &r);
        if (status != SKR_X64_RUN_UNSUPPORTED_GUEST || s.rip != returned)
            fprintf(stderr, "PT_LOAD sort %u%u%u%u offset=%u: status=%s retired=%zu rip=%016" PRIx64 "\n",
                    a,b,c,order[3],offsets[at],skr_x64_run_status_name(status),r.instructions,s.rip);
        assert(status == SKR_X64_RUN_UNSUPPORTED_GUEST && s.rip == returned);
        assert(!memcmp(f.data, expected, sizeof expected) && s.registers[4] == STACK_VA + PAGE);
        const unsigned saved[] = {3,5,12,13,14,15};
        for (unsigned i = 0; i < sizeof saved/sizeof saved[0]; ++i) assert(s.registers[saved[i]] == before.registers[saved[i]]);
        assert(!r.mmio_accesses && !f.mmio_calls && !memcmp(&s.x87, &before.x87, sizeof s.x87));
        assert(s.fx.mxcsr == before.fx.mxcsr && s.fx.initialized == before.fx.initialized);
        for (unsigned i = 3; i < 16; ++i) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
    }
}
static void verify_ubuntu_loader_block(SkrX64RunMode mode) {
    /* Unmodified 29-instruction auxiliary-vector publication block from
     * ld-linux, file/VA [0x1e292,0x1e352). Only its load address is relocated.
     * Synthetic stack/auxv bytes do not contain guest entropy or pointers. */
    static const uint8_t block[] = {
        0xf3,0x0f,0x7e,0x85,0x70,0xfe,0xff,0xff,0xf3,0x0f,0x6f,0x8d,
        0x08,0xff,0xff,0xff,0xf3,0x0f,0x6f,0x95,0x28,0xff,0xff,0xff,
        0x48,0x8b,0xb5,0x58,0xfe,0xff,0xff,0x8b,0x95,0x68,0xfe,0xff,
        0xff,0x48,0x8b,0x8d,0x88,0xfe,0xff,0xff,0x0f,0x16,0x45,0xd8,
        0x44,0x8b,0xad,0xf8,0xfe,0xff,0xff,0x4c,0x8b,0xa5,0xb8,0xfe,
        0xff,0xff,0x66,0x0f,0xc6,0xca,0x01,0x48,0x8b,0x85,0xc0,0xfe,
        0xff,0xff,0x48,0x8b,0x9d,0x30,0xff,0xff,0xff,0x44,0x8b,0x9d,
        0xc8,0xfe,0xff,0xff,0x44,0x0f,0xb7,0x95,0xd0,0xfe,0xff,0xff,
        0x4c,0x8b,0x8d,0x08,0xff,0xff,0xff,0x48,0x8b,0xbd,0x48,0xff,
        0xff,0xff,0x48,0x89,0x1d,0xd9,0x9a,0x01,0x00,0x4c,0x89,0x25,
        0x9a,0x97,0x01,0x00,0x48,0x89,0x05,0xeb,0x97,0x01,0x00,0x44,
        0x89,0x1d,0xc4,0x97,0x01,0x00,0x66,0x44,0x89,0x15,0xd4,0x97,
        0x01,0x00,0x48,0x89,0x3d,0x6d,0x9a,0x01,0x00,0x0f,0x11,0x0d,
        0x9e,0x9a,0x01,0x00,0x0f,0x11,0x05,0x7f,0x97,0x01,0x00,0x44,
        0x89,0x2d,0x08,0x97,0x01,0x00,0x4c,0x89,0x0d,0xf1,0x96,0x01,
        0x00,0x41,0x89,0x50,0x08,0x49,0x89,0x30,0x49,0x89,0x48,0x10,
    };
    Fixture f; init(&f); SkrX64SystemState s = initial();
    const unsigned frame = 0x600, tuple = 0x800;
    const uint64_t globals_va = CODE_VA + (0x37000 - 0x1e000);
    pte(&f, globals_va, (DATA_PA + PAGE) | PTE_P | PTE_W | PTE_U | PTE_NX);
    for (unsigned i = 0; i < PAGE; ++i) f.data[i] = (uint8_t)(i * 13 + 19);
    s.rip = CODE_VA + 0x292;
    s.registers[5] = DATA_VA + frame;
    s.registers[8] = DATA_VA + tuple;
    const SkrX64SystemState before = s;
    uint8_t expected[sizeof f.data]; memcpy(expected, f.data, sizeof expected);
    SkrX64SystemState expected_state = before;
    memcpy(expected_state.fx.xmm[0], f.data + frame - 0x190, 8);
    memcpy(expected_state.fx.xmm[0] + 8, f.data + frame - 0x28, 8);
    memcpy(expected_state.fx.xmm[1], f.data + frame - 0xf0, 8);
    memcpy(expected_state.fx.xmm[1] + 8, f.data + frame - 0xd8, 8);
    memcpy(expected_state.fx.xmm[2], f.data + frame - 0xd8, 16);
    const struct { unsigned reg, offset, width; } loads[] = {
        {6,0x1a8,8}, {2,0x198,4}, {1,0x178,8}, {13,0x108,4},
        {12,0x148,8}, {0,0x140,8}, {3,0xd0,8}, {11,0x138,4},
        {10,0x130,2}, {9,0xf8,8}, {7,0xb8,8}
    };
    for (unsigned i = 0; i < sizeof loads / sizeof loads[0]; ++i) {
        uint64_t value = 0;
        for (unsigned j = 0; j < loads[i].width; ++j)
            value |= (uint64_t)f.data[frame - loads[i].offset + j] << (8 * j);
        expected_state.registers[loads[i].reg] = value;
    }
    const struct { unsigned destination, offset, width; } stores[] = {
        {0xde0,0xd0,8}, {0xaa8,0x148,8}, {0xb00,0x140,8},
        {0xae0,0x138,4}, {0xaf8,0x130,2}, {0xd98,0xb8,8},
        {0xa48,0x108,4}, {0xa38,0xf8,8}
    };
    for (unsigned i = 0; i < sizeof stores / sizeof stores[0]; ++i)
        memcpy(expected + PAGE + stores[i].destination,
               f.data + frame - stores[i].offset, stores[i].width);
    memcpy(expected + PAGE + 0xdd0, expected_state.fx.xmm[1], 16);
    memcpy(expected + PAGE + 0xab8, expected_state.fx.xmm[0], 16);
    memcpy(expected + tuple + 8, f.data + frame - 0x198, 4);
    memcpy(expected + tuple, f.data + frame - 0x1a8, 8);
    memcpy(expected + tuple + 16, f.data + frame - 0x178, 8);

    memcpy(f.code + 0x292, block, sizeof block);
    SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
    assert(skr_x64_run_system(&f.machine, &f.paging, &c, CODE_VA, sizeof f.code,
        &s, 9, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 9 && s.rip == CODE_VA + 0x2d0);
    const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
        CODE_VA, sizeof f.code, &s, 20, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "Ubuntu loader SHUFPD block: status=%s retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), r.instructions, s.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 20 && s.rip == CODE_VA + 0x352);
    assert(!memcmp(f.data, expected, sizeof expected));
    assert(!memcmp(s.registers, expected_state.registers, sizeof s.registers));
    assert(!memcmp(&s.fx, &expected_state.fx, sizeof s.fx));
    assert(!memcmp(&s.x87, &before.x87, sizeof s.x87));
    assert(s.rflags == before.rflags && s.defined_flags == before.defined_flags);
    assert(!r.mmio_accesses && !f.mmio_calls);
}

static void verify_ubuntu_shufpd(SkrX64RunMode mode) {
    /* Four independent lane selections for every source/destination pair.
     * The high-half values include sNaN payloads: this is bitwise movement,
     * so guest MXCSR and all exception flags must remain unchanged. */
    const uint64_t left[] = {UINT64_C(0x8000000000000000), UINT64_C(0x7ff0000000000023)};
    const uint64_t right[] = {UINT64_C(0x123456789abcdef0), UINT64_C(0xfff0000000000045)};
    for (unsigned dst = 0; dst < 16; ++dst)
    for (unsigned src = 0; src < 16; ++src)
    for (unsigned select = 0; select < 4; ++select) {
        Fixture f; init(&f); SkrX64SystemState s = initial();
        put64(s.fx.xmm[src], right[0]); put64(s.fx.xmm[src] + 8, right[1]);
        put64(s.fx.xmm[dst], left[0]); put64(s.fx.xmm[dst] + 8, left[1]);
        const SkrX64SystemState before = s;
        const uint8_t code[] = {0x66, (uint8_t)(0x40 | (dst >= 8 ? 4 : 0) | (src >= 8 ? 1 : 0)),
            0x0f,0xc6,(uint8_t)(0xc0 | ((dst & 7) << 3) | (src & 7)),(uint8_t)select};
        SkrX64RunResult r;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(get64(s.fx.xmm[dst]) == left[select & 1]);
        assert(get64(s.fx.xmm[dst] + 8) == (src == dst ? left : right)[select >> 1]);
        for (unsigned reg = 0; reg < 16; ++reg)
            if (reg != dst) assert(!memcmp(s.fx.xmm[reg], before.fx.xmm[reg], 16));
        unchanged(&s, &before);
        assert(r.instructions == 1 && s.rip == before.rip + sizeof code);
        assert(!r.memory_width && !r.mmio_accesses && !f.mmio_calls);
    }
    /* Every ignored immediate bit, self-source and REX.W/X combinations. */
    for (unsigned select = 0; select < 256; ++select)
    for (unsigned alias = 0; alias < 2; ++alias)
    for (unsigned ignored_rex = 0; ignored_rex < 4; ++ignored_rex) {
        Fixture f; init(&f); SkrX64SystemState s = initial();
        const unsigned dst = 9, src = alias ? 9 : 10;
        put64(s.fx.xmm[src], right[0]); put64(s.fx.xmm[src] + 8, right[1]);
        put64(s.fx.xmm[dst], left[0]); put64(s.fx.xmm[dst] + 8, left[1]);
        const SkrX64SystemState before = s;
        const uint8_t code[] = {0x66,(uint8_t)(0x45 | ((ignored_rex & 1) ? 8 : 0) |
            ((ignored_rex & 2) ? 2 : 0)),0x0f,0xc6,
            (uint8_t)(0xc0 | ((dst & 7) << 3) | (src & 7)),(uint8_t)select};
        SkrX64RunResult r;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(get64(s.fx.xmm[dst]) == left[select & 1]);
        assert(get64(s.fx.xmm[dst] + 8) == (alias ? left : right)[(select >> 1) & 1]);
        for (unsigned reg = 0; reg < 16; ++reg)
            if (reg != dst) assert(!memcmp(s.fx.xmm[reg], before.fx.xmm[reg], 16));
        unchanged(&s, &before);
        assert(r.instructions == 1 && s.rip == before.rip + sizeof code);
        assert(!r.memory_width && !r.mmio_accesses && !f.mmio_calls);
    }
}

static void verify_shufpd_memory(SkrX64RunMode mode) {
    const uint64_t left[] = {UINT64_C(0x8000000000000000), UINT64_C(0x7ff0000000000023)};
    const uint64_t right[] = {UINT64_C(0x123456789abcdef0), UINT64_C(0xfff0000000000045)};
    for (unsigned select = 0; select < 256; ++select)
    for (unsigned form = 0; form < 4; ++form) {
        Fixture f; init(&f); SkrX64SystemState s = initial();
        const unsigned dst = select >> 4;
        const unsigned offset = select & 0x80 ? PAGE - 16 : 0x100;
        const uint64_t page = form == 3 ? CODE_VA - PAGE : DATA_VA;
        const uint64_t address = page + offset;
        if (form == 3) pte(&f, page, DATA_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
        put64(f.data + offset, right[0]); put64(f.data + offset + 8, right[1]);
        put64(s.fx.xmm[dst], left[0]); put64(s.fx.xmm[dst] + 8, left[1]);
        s.registers[2] = address;
        s.registers[12] = address; s.registers[13] = 8;
        const SkrX64SystemState before = s;
        uint8_t memory[sizeof f.data]; memcpy(memory, f.data, sizeof memory);
        uint8_t code[16] = {0x66,(uint8_t)(0x40 | (dst >= 8 ? 4 : 0) |
            (select & 4 ? 8 : 0) | (form == 1 ? 3 : 0)),0x0f,0xc6};
        size_t n = 4;
        code[n++] = (uint8_t)(((dst & 7) << 3) | (form == 0 ? 2 : form == 1 ? 0x44 : 5));
        if (form == 1) { code[n++] = 0xac; code[n++] = 0xe0; } /* [r12+r13*4-32] */
        if (form >= 2) {
            const uint32_t displacement = (uint32_t)(address - (s.rip + n + 4 + 1));
            for (unsigned i = 0; i < 4; ++i) code[n++] = (uint8_t)(displacement >> (8 * i));
        }
        code[n++] = (uint8_t)select;
        SkrX64RunResult r;
        assert(run(&f, &s, code, n, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(get64(s.fx.xmm[dst]) == left[select & 1]);
        assert(get64(s.fx.xmm[dst] + 8) == right[(select >> 1) & 1]);
        for (unsigned reg = 0; reg < 16; ++reg)
            if (reg != dst) assert(!memcmp(s.fx.xmm[reg], before.fx.xmm[reg], 16));
        unchanged(&s, &before);
        assert(r.instructions == 1 && s.rip == before.rip + n);
        assert(r.memory_address == address && r.memory_width == 16);
        assert((leaf(&f, page) & (PTE_A | PTE_D)) == PTE_A);
        assert(!memcmp(f.data, memory, sizeof memory) && !r.mmio_accesses && !f.mmio_calls);
    }
    /* A full m128 read is required even if imm8 selects the available low
     * qword. Denied backing must not commit XMM or data-page A/D changes. */
    for (unsigned fault = 0; fault < 6; ++fault) {
        Fixture f; init(&f); SkrX64SystemState s = initial();
        const uint64_t short_pa = UINT64_C(0x670000000);
        uint8_t short_payload[8] = {1,2,3,4,5,6,7,8};
        s.registers[2] = DATA_VA;
        if (fault == 0) pte(&f, DATA_VA, 0);
        if (fault == 1) pte(&f, DATA_VA, leaf(&f, DATA_VA) & ~PTE_U);
        if (fault == 2) pte(&f, DATA_VA, leaf(&f, DATA_VA) & ~PTE_W);
        if (fault == 3) pte(&f, DATA_VA, MMIO_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
        if (fault == 4) {
            assert(skr_machine_map_ram(&f.machine, short_pa, short_payload, sizeof short_payload,
                SKR_MACHINE_READ) == SKR_MACHINE_OK);
            pte(&f, DATA_VA, short_pa | PTE_P | PTE_W | PTE_U | PTE_NX);
        }
        if (fault == 5) pte(&f, DATA_VA, short_pa | PTE_P | PTE_W | PTE_U | PTE_NX);
        const SkrX64SystemState before = s; SkrX64RunResult r;
        uint8_t memory[sizeof f.data]; memcpy(memory, f.data, sizeof memory);
        const SkrX64RunStatus status = run(&f, &s, shufpd_memory_rdx,
            sizeof shufpd_memory_rdx, 0, mode, &r);
        if (fault == 2) {
            assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
            assert(get64(s.fx.xmm[1]) == get64(before.fx.xmm[1] + 8));
            assert(get64(s.fx.xmm[1] + 8) == get64(f.data));
            assert((leaf(&f, DATA_VA) & (PTE_A | PTE_D)) == PTE_A);
        } else {
            assert(status == (fault < 2 ? SKR_X64_RUN_INTERRUPT_FAULT : SKR_X64_RUN_MEMORY_FAULT));
            assert(!r.instructions && s.rip == before.rip);
            assert(!memcmp(&s.fx, &before.fx, sizeof s.fx));
            assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)));
            if (fault < 2) {
                assert(s.cr2 == DATA_VA && r.mmu_status == SKR_X64_MMU_PAGE_FAULT);
                assert(r.mmu.page_fault_error == (SKR_X64_MMU_PF_USER |
                    (fault == 1 ? SKR_X64_MMU_PF_PRESENT : 0)));
            }
        }
        unchanged(&s, &before);
        assert(r.memory_address == DATA_VA && r.memory_width == 16);
        assert(!memcmp(f.data, memory, sizeof memory) && !r.mmio_accesses && !f.mmio_calls);
    }
}

static void verify_alpine_shuffle_shift(SkrX64RunMode mode) {
    /* Exact six-instruction musl copy-loop tail, offset 0x23d57..0x23d71.
     * SHUFPS was the observed stop; PSLLD/PSRLD are verified continuations. */
    const uint8_t tail[] = {
        0x0f,0xc6,0xc2,0x00,0x0f,0xc6,0xc2,0x98,0x66,0x0f,0x72,0xf2,0x18,
        0x66,0x0f,0x72,0xd0,0x08,0x66,0x0f,0xeb,0xc2,0x0f,0x11,0x42,0xf0
    };
    Fixture f; init(&f); SkrX64SystemState s = initial();
    const uint8_t original0[] = {'t','m','p','f','t','m','p','f','t','m','p','f','t','m','p','f'};
    const uint8_t original2[] = {'s',' ','/','d','e','v',' ','d','e','v','t','m','p','f','s',' '};
    memcpy(s.fx.xmm[0], original0, 16); memcpy(s.fx.xmm[2], original2, 16);
    s.registers[2] = DATA_VA + 0x110;
    const SkrX64SystemState before = s;
    SkrX64RunResult r;
    const SkrX64RunStatus status = run(&f, &s, tail, sizeof tail, 0, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "Alpine SHUFPS witness: status=%s retired=%zu\n",
                skr_x64_run_status_name(status), r.instructions);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    assert(s.rip == before.rip + sizeof alpine_shufps);
    SkrX64SystemState expected = before;
    memcpy(expected.fx.xmm[0] + 8, original2, 4); memcpy(expected.fx.xmm[0] + 12, original2, 4);
    assert(!memcmp(&s.fx, &expected.fx, sizeof s.fx)); unchanged(&s, &before);
    assert(!r.memory_width && !r.mmio_accesses && !f.mmio_calls);
    SkrX64SystemConfig c = config(&f, 0);
    assert(skr_x64_run_system(&f.machine, &f.paging, &c, CODE_VA, sizeof f.code,
        &s, 5, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    const uint8_t copied[] = {'m','p','f','s',' ','/','d','e','v',' ','d','e','v','t','m','p'};
    const uint8_t shifted[] = {0,0,0,'s',0,0,0,'e',0,0,0,'e',0,0,0,'p'};
    memcpy(expected.fx.xmm[0], copied, 16); memcpy(expected.fx.xmm[2], shifted, 16);
    assert(!memcmp(&s.fx, &expected.fx, sizeof s.fx)); unchanged(&s, &before);
    assert(r.instructions == 5 && s.rip == before.rip + sizeof tail);
    assert(r.memory_address == DATA_VA + 0x100 && r.memory_width == 16);
    assert(!memcmp(f.data + 0x100, copied, 16) && f.data[0xff] == 0xa5 && f.data[0x110] == 0xa5);
    assert(!r.mmio_accesses && !f.mmio_calls);

    /* Every control byte and register pair, plus each control with dst==src. */
    for (unsigned select = 0; select < 256; ++select) for (unsigned alias = 0; alias < 2; ++alias) {
        init(&f); s = initial(); const SkrX64SystemState old = s;
        const unsigned dst = select & 15, src = alias ? dst : select >> 4;
        const uint8_t code[] = {
            (uint8_t)(0x40 | (dst >= 8 ? 4 : 0) | (src >= 8 ? 1 : 0)),
            0x0f,0xc6,(uint8_t)(0xc0 | ((dst & 7) << 3) | (src & 7)),(uint8_t)select
        };
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        expected = old;
        for (unsigned lane = 0; lane < 4; ++lane)
            memcpy(expected.fx.xmm[dst] + 4 * lane,
                   old.fx.xmm[lane < 2 ? dst : src] + 4 * ((select >> (2 * lane)) & 3), 4);
        assert(!memcmp(&s.fx, &expected.fx, sizeof s.fx)); unchanged(&s, &old);
        assert(r.instructions == 1 && s.rip == old.rip + sizeof code);
        assert(!r.memory_width && !r.mmio_accesses && !f.mmio_calls);
    }
    for (unsigned right = 0; right < 2; ++right)
    for (unsigned dst = 0; dst < 16; ++dst) for (unsigned count = 0; count < 256; ++count) {
        init(&f); s = initial();
        put64(s.fx.xmm[dst], UINT64_C(0x80000001ffffffff));
        put64(s.fx.xmm[dst] + 8, UINT64_C(0x010203047fffffff));
        const SkrX64SystemState old = s;
        const uint8_t code[] = {0x66,(uint8_t)(dst >= 8 ? 0x41 : 0x40),0x0f,0x72,
            (uint8_t)((right ? 0xd0 : 0xf0) | (dst & 7)),(uint8_t)count};
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        expected = old;
        for (unsigned lane = 0; lane < 4; ++lane) {
            const uint32_t word = (uint32_t)(get64(old.fx.xmm[dst] + (lane / 2) * 8) >> ((lane & 1) * 32));
            const uint32_t shifted_word = count < 32 ? (right ? word >> count : word << count) : 0;
            for (unsigned b = 0; b < 4; ++b) expected.fx.xmm[dst][4 * lane + b] = (uint8_t)(shifted_word >> (8 * b));
        }
        assert(!memcmp(&s.fx, &expected.fx, sizeof s.fx)); unchanged(&s, &old);
        assert(r.instructions == 1 && s.rip == old.rip + sizeof code);
        assert(!r.memory_width && !r.mmio_accesses && !f.mmio_calls);
    }
}
static void verify_alpine_movd_extract(SkrX64RunMode mode) {
    Fixture f; init(&f); SkrX64SystemState s = initial();
    /* Only the opcode and XMM0 value are captured guest state here. The other
     * registers, paging and nonzero upper RAX bits are regression scaffolding. */
    memset(s.fx.xmm[0], 0, sizeof s.fx.xmm[0]);
    s.fx.xmm[0][1] = 6;
    const SkrX64SystemState before = s;
    SkrX64RunResult r;
    const SkrX64RunStatus status = run(&f, &s, alpine_movd_extract,
        sizeof alpine_movd_extract, 0, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "Alpine MOVD extract witness: status=%s retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), r.instructions, s.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    assert(s.rip == before.rip + sizeof alpine_movd_extract);
    SkrX64SystemState expected = before; expected.registers[0] = 0x600;
    unchanged(&s, &expected); assert(!memcmp(&s.fx, &before.fx, sizeof s.fx));
    assert(!r.memory_width && !r.mmio_accesses && !f.mmio_calls);

    static const uint32_t values[] = {0, 1, UINT32_C(0x80000000), UINT32_MAX};
    for (unsigned src = 0; src < 16; ++src) for (unsigned dst = 0; dst < 16; ++dst)
        for (unsigned x = 0; x < 2; ++x) for (unsigned v = 0; v < sizeof values/sizeof values[0]; ++v) {
            init(&f); s = initial();
            put64(s.fx.xmm[src], UINT64_C(0xfedcba9800000000) | values[v]);
            s.registers[dst] = UINT64_C(0xfedcba9876543210);
            const SkrX64SystemState input = s;
            const uint8_t code[] = {0x66,
                (uint8_t)(0x40 | (src >= 8 ? 4 : 0) | (dst >= 8 ? 1 : 0) | (x ? 2 : 0)),
                0x0f,0x7e,(uint8_t)(0xc0 | ((src & 7) << 3) | (dst & 7))};
            assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(r.instructions == 1 && s.rip == input.rip + sizeof code);
            expected = input; expected.registers[dst] = values[v];
            /* A 32-bit GPR write clears bits 63:32, including when dst is ESP.
             * REX.R selects XMM8..15, REX.B selects R8D..15D, REX.X is ignored. */
            unchanged(&s, &expected); assert(!memcmp(&s.fx, &input.fx, sizeof s.fx));
            assert(!r.memory_width && !r.mmio_accesses && !f.mmio_calls);
            assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)));
        }
}
static void verify_alpine_paddq(SkrX64RunMode mode) {
    Fixture f; init(&f); SkrX64SystemState s = initial();
    put64(s.fx.xmm[0], 8); put64(s.fx.xmm[0] + 8, 8);
    put64(s.fx.xmm[1], 8); put64(s.fx.xmm[1] + 8, 0);
    s.rflags = 0x293;
    const SkrX64SystemState before = s;
    SkrX64RunResult r;
    const SkrX64RunStatus status = run(&f, &s, alpine_paddq, sizeof alpine_paddq, 0, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "Alpine PADDQ witness: status=%s retired=%zu\n",
                skr_x64_run_status_name(status), r.instructions);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    assert(s.rip == before.rip + sizeof alpine_paddq);
    SkrX64SystemState expected = before;
    put64(expected.fx.xmm[1], 16); put64(expected.fx.xmm[1] + 8, 8);
    assert(!memcmp(&s.fx, &expected.fx, sizeof s.fx)); unchanged(&s, &before);

    const uint64_t values[] = {0, 1, UINT64_MAX, UINT64_C(0x8000000000000000)};
    for (unsigned dst = 0; dst < 16; ++dst) for (unsigned src = 0; src < 16; ++src)
    for (unsigned pattern = 0; pattern < 4; ++pattern) {
        init(&f); s = initial();
        put64(s.fx.xmm[dst], values[pattern]);
        put64(s.fx.xmm[dst] + 8, UINT64_C(0x7fffffffffffffff));
        if (src != dst) {
            put64(s.fx.xmm[src], values[3 - pattern]);
            put64(s.fx.xmm[src] + 8, pattern + 1);
        }
        const SkrX64SystemState old = s;
        const uint8_t code[] = {0x66,
            (uint8_t)(0x40 | (dst >= 8 ? 4 : 0) | (src >= 8 ? 1 : 0)),
            0x0f,0xd4,(uint8_t)(0xc0 | ((dst & 7) << 3) | (src & 7))};
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        expected = old;
        put64(expected.fx.xmm[dst], get64(old.fx.xmm[dst]) + get64(old.fx.xmm[src]));
        put64(expected.fx.xmm[dst] + 8, get64(old.fx.xmm[dst] + 8) + get64(old.fx.xmm[src] + 8));
        assert(!memcmp(&s.fx, &expected.fx, sizeof s.fx)); unchanged(&s, &old);
        assert(r.instructions == 1 && s.rip == old.rip + sizeof code);
        assert(!r.memory_width && !r.mmio_accesses && !f.mmio_calls);
        assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)));
    }
}
static void verify_alpine_movhlps(SkrX64RunMode mode) {
    Fixture f; init(&f); SkrX64SystemState s = initial();
    put64(s.fx.xmm[0], 8); put64(s.fx.xmm[0] + 8, 8);
    put64(s.fx.xmm[2], UINT64_C(0x000055670ec4b130));
    put64(s.fx.xmm[2] + 8, UINT64_C(0x000055670ec4b130));
    s.rflags = 0x293;
    const SkrX64SystemState before = s;
    SkrX64RunResult r;
    const SkrX64RunStatus status = run(&f, &s, alpine_movhlps, sizeof alpine_movhlps, 0, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "Alpine MOVHLPS witness: status=%s retired=%zu\n",
                skr_x64_run_status_name(status), r.instructions);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    assert(s.rip == before.rip + sizeof alpine_movhlps);
    SkrX64SystemState expected = before;
    put64(expected.fx.xmm[2], 8);
    assert(!memcmp(&s.fx, &expected.fx, sizeof s.fx)); unchanged(&s, &before);
    assert(!r.memory_width && !r.mmio_accesses && !f.mmio_calls);

    /* Different old halves expose reversal/zeroing errors; cover every XMM
     * pair, self-copy and REX.R/B. REX.X is ignored for register operands. */
    for (unsigned dst = 0; dst < 16; ++dst) for (unsigned src = 0; src < 16; ++src)
    for (unsigned rex_x = 0; rex_x < 2; ++rex_x) {
        init(&f); s = initial(); const SkrX64SystemState old = s;
        const uint8_t code[] = {
            (uint8_t)(0x40 | (dst >= 8 ? 4 : 0) | (src >= 8 ? 1 : 0) | (rex_x ? 2 : 0)),
            0x0f,0x12,(uint8_t)(0xc0 | ((dst & 7) << 3) | (src & 7))
        };
        const SkrX64SystemInstruction decoded = skr_x64_decode_system(code, sizeof code, s.rip);
        assert(decoded.opcode != SKR_X64_SYSTEM_NONE && !decoded.incomplete);
        assert(decoded.length == sizeof code && decoded.register_index == dst && decoded.immediate == src);
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        expected = old; memcpy(expected.fx.xmm[dst], old.fx.xmm[src] + 8, 8);
        assert(!memcmp(&s.fx, &expected.fx, sizeof s.fx)); unchanged(&s, &old);
        assert(r.instructions == 1 && s.rip == old.rip + sizeof code);
        assert(!r.memory_width && !r.mmio_accesses && !f.mmio_calls);
        assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)));
    }
    for (unsigned negative = 0; negative < 2; ++negative) {
        init(&f); s = initial(); const SkrX64SystemState old = s;
        const uint64_t base = negative ? CODE_VA - PAGE : DATA_VA;
        const uint64_t address = base + 0x129;
        if (negative) pte(&f, base, DATA_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
        const uint8_t value[] = {0x81,0x72,0x63,0x54,0x45,0x36,0x27,0x18};
        memcpy(f.data + 0x129, value, sizeof value);
        uint8_t code[] = {0x0f,0x12,0x15,0,0,0,0}; /* movlps xmm2,[rip+disp32] */
        const uint32_t displacement = (uint32_t)(address - (s.rip + sizeof code));
        for (unsigned i = 0; i < 4; ++i) code[3 + i] = (uint8_t)(displacement >> (8 * i));
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        expected = old; memcpy(expected.fx.xmm[2], value, sizeof value);
        assert(!memcmp(&s.fx, &expected.fx, sizeof s.fx)); unchanged(&s, &old);
        assert(r.instructions == 1 && s.rip == old.rip + sizeof code);
        assert(r.memory_address == address && r.memory_width == 8 && !r.mmio_accesses && !f.mmio_calls);
        assert((leaf(&f, base) & (PTE_A | PTE_D)) == PTE_A);
        assert(!memcmp(f.data + 0x129, value, sizeof value));
    }
}
static void verify_half_loads_and_shift(SkrX64RunMode mode) {
    const uint8_t value[] = {0xfe,0xdc,0xba,0x98,0x76,0x54,0x32,0x10};
    for (unsigned form = 0; form < 4; ++form) for (unsigned dst = 0; dst < 16; ++dst) {
        Fixture f; init(&f); SkrX64SystemState s = initial();
        const unsigned high = form == 1 || form == 2;
        const unsigned offset = dst & 1 ? PAGE - 8 : 0x121;
        s.registers[7] = DATA_VA + offset;
        if (dst & 1) pte(&f, DATA_VA + PAGE, 0); /* Exact eight-byte read, no overread. */
        memcpy(f.data + offset, value, sizeof value); const SkrX64SystemState before = s;
        const uint8_t code[] = {0x66,(uint8_t)(dst >= 8 ? 0x44 : 0x40),0x0f,
            (uint8_t)(high ? 0x16 : 0x12),(uint8_t)(((dst & 7) << 3) | 7)};
        SkrX64RunResult r;
        assert(run(&f, &s, code + (form >= 2), sizeof code - (form >= 2), 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        uint8_t expected[16]; memcpy(expected, before.fx.xmm[dst], 16); memcpy(expected + high*8, value, 8);
        assert(r.instructions == 1 && r.memory_width == 8 && !memcmp(s.fx.xmm[dst], expected, 16));
        assert(r.memory_address == DATA_VA + offset && s.rip == before.rip + sizeof code - (form >= 2));
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
        unchanged(&s, &before);
        assert((leaf(&f, DATA_VA) & (PTE_A | PTE_D)) == PTE_A && !r.mmio_accesses && !f.mmio_calls);
    }
    for (unsigned right = 0; right < 2; ++right)
    for (unsigned dst = 0; dst < 16; ++dst) for (unsigned count = 0; count < 256; ++count) {
        Fixture f; init(&f); SkrX64SystemState s = initial(), before = s;
        const uint8_t code[] = {0x66,(uint8_t)(dst >= 8 ? 0x41 : 0x40),0x0f,0x73,
                                (uint8_t)((right ? 0xd8 : 0xf8) | (dst & 7)),(uint8_t)count};
        SkrX64RunResult r;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        for (unsigned i = 0; i < 16; ++i)
            assert(s.fx.xmm[dst][i] == (right ? (i + count < 16 ? before.fx.xmm[dst][i + count] : 0) :
                                              (count <= i ? before.fx.xmm[dst][i - count] : 0)));
        assert(r.instructions == 1 && s.rip == before.rip + sizeof code);
        for (unsigned i = 0; i < 16; ++i) if (i != dst) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
        unchanged(&s, &before);
    }
}
static void verify_strcmp_shift_witness(SkrX64RunMode mode) {
    /* Exact preceding loads/setup and observed continuation, plus return tail. */
    static const uint8_t entry[] = {
        0x66,0x0f,0x6f,0x1f,0x66,0x0f,0xef,0xc0,0x48,0xc7,0xc1,0x10,
        0x00,0x00,0x00,0x41,0xb9,0x07,0x00,0x00,0x00,0x4c,0x8d,0x57,
        0x07,0x49,0x81,0xe2,0xff,0x0f,0x00,0x00,0x49,0x81,0xea,0x00,
        0x10,0x00,0x00,0x66,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,
        0x49,0x83,0xc2,0x10,0x0f,0x8f,0x96,0x00,0x00,0x00,0x66,0x0f,
        0x6f,0x0c,0x0e,0x66,0x0f,0x6f,0x14,0x0f,0x66,0x0f,0x6f,0xe2,
        0x66,0x0f,0x73,0xdb,0x07,0x66,0x0f,0x73,0xfa,0x09,0x66,0x0f,
        0xeb,0xd3,0x66,0x0f,0x74,0xc1,0x66,0x0f,0x74,0xca,0x66,0x0f,
        0xf8,0xc8,0x66,0x0f,0xd7,0xd1,0x81,0xea,0xff,0xff,0x00,0x00,
        0x0f,0x85,0x9e,0x0a,0x00,0x00,
    };
    static const uint8_t finish[] = {
        0x49,0x8d,0x44,0x09,0xf0,0x48,0x8d,0x3c,0x07,0x48,0x8d,0x34,
        0x0e,0x45,0x85,0xc0,0x74,0x0e,0x48,0x87,0xf7,0x66,0x66,0x2e,
        0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x48,0x0f,0xbc,0xd2,
        0x0f,0xb6,0x0c,0x16,0x0f,0xb6,0x04,0x17,0x29,0xc8,0xc3,
    };
    static const uint8_t left_bytes[] = {
        0x66,0x64,0x61,0x79,0x00,0x5f,0x5f,0x76,0x64,0x73,0x6f,0x5f,
        0x74,0x69,0x6d,0x65,0x00,0x5f,0x5f,0x76,0x64,0x73,0x6f,0x5f,
        0x63,0x6c,0x6f,0x63,0x6b,0x5f,0x67,0x65,0x74,0x74,0x69,0x6d,
        0x65,0x00,0x5f,0x5f,0x76,0x64,0x73,0x6f,0x5f,0x63,0x6c,0x6f,
        0x63,0x6b,0x5f,0x67,0x65,0x74,0x72,0x65,0x73,0x00,0x5f,0x5f,
        0x76,0x64,0x73,0x6f,
    };
    static const uint8_t right_bytes[] = {
        0x5f,0x67,0x65,0x74,0x74,0x69,0x6d,0x65,0x6f,0x66,0x64,0x61,
        0x79,0x00,0x5f,0x5f,0x76,0x64,0x73,0x6f,0x5f,0x74,0x69,0x6d,
        0x65,0x00,0x5f,0x5f,0x76,0x64,0x73,0x6f,0x5f,0x67,0x65,0x74,
        0x63,0x70,0x75,0x00,0x5f,0x5f,0x76,0x64,0x73,0x6f,0x5f,0x63,
        0x6c,0x6f,0x63,0x6b,0x5f,0x67,0x65,0x74,0x72,0x65,0x73,0x00,
        0x5f,0x5f,0x76,0x64,
    };

    const uint64_t base = UINT64_C(0x4ba000), setup = base + 0x8b0, pc = base + 0x8f4;
    const uint64_t returned = base + 0x1f00, left = UINT64_C(0x7f2cb8e88330);
    const uint64_t right = UINT64_C(0x5be960), stack = UINT64_C(0x7ffe16955ca8);
    /* Case zero uses captured GPRs and both captured RAM windows. XMM0..3
     * are reconstructed by executing the exact preceding loads/PXOR; other
     * flags/XMM values, paging and return sentinel remain synthetic state. */
    for (unsigned variant = 0; variant < 19; ++variant) {
        Fixture f; init(&f); SkrX64SystemState s = initial();
        const uint64_t mapped[] = {base, base + PAGE, left, right, stack};
        for (unsigned i = 0; i < sizeof mapped/sizeof mapped[0]; ++i)
            for (unsigned l = 0; l < 3; ++l)
                put64(f.tables + table_offset(l, mapped[i]),
                      (TABLE_PA + (l + 1) * PAGE) | PTE_P | PTE_W | PTE_U);
        pte(&f, base, CODE_PA | PTE_P | PTE_U);
        pte(&f, base + PAGE, (CODE_PA + PAGE) | PTE_P | PTE_U);
        pte(&f, left, DATA_PA | PTE_P | PTE_U | PTE_NX);
        pte(&f, right, (DATA_PA + PAGE) | PTE_P | PTE_U | PTE_NX);
        pte(&f, stack, STACK_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
        memcpy(f.code + setup - base, entry, sizeof entry);
        memcpy(f.code + UINT64_C(0x4bb3c0) - base, finish, sizeof finish);
        f.code[returned - base] = 0x0f; f.code[returned - base + 1] = 0x0b;
        memcpy(f.data + 0x330, left_bytes, sizeof left_bytes);
        memcpy(f.data + PAGE + 0x960, right_bytes, sizeof right_bytes);
        if (variant && variant <= 9) f.data[PAGE + 0x970 + variant - 1] ^= 0x80;
        if (variant > 9) f.data[PAGE + 0x970 + variant - 10] = 0;
        uint8_t memory[sizeof f.data]; memcpy(memory, f.data, sizeof memory);
        const uint64_t registers[] = {5,0x10,0,UINT64_C(0x7f2cb8e88260),stack,0,right,left,
            0,7,UINT64_C(0xfffffffffffff347),0x38662020,0x38662020,0x5e8140,
            UINT64_C(0x7f2cb8e88198),UINT64_C(0x7f2cb8e88320)};
        memcpy(s.registers, registers, sizeof registers); s.rip = setup;
        put64(f.stack + (stack & (PAGE - 1)), returned);
        SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
        /* These twelve pre-witness instructions are all supported by baseline. */
        assert(skr_x64_run_system(&f.machine, &f.paging, &c, base, sizeof f.code,
            &s, 12, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 12 && s.rip == pc && !memcmp(s.registers, registers, sizeof registers));
        const SkrX64SystemState before = s;
        if (!variant) {
            const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
                base, sizeof f.code, &s, 1, mode, &r);
            if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
                fprintf(stderr, "S24 MOVDQA register witness: status=%s (%d) retired=%zu rip=%016" PRIx64 "\n",
                        skr_x64_run_status_name(status), (int)status, r.instructions, s.rip);
            assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1 && s.rip == pc + 4);
            assert(!memcmp(s.fx.xmm[4], before.fx.xmm[2], 16)); unchanged(&s, &before);
            for (unsigned i = 0; i < 16; ++i) if (i != 4) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
            assert(skr_x64_run_system(&f.machine, &f.paging, &c, base, sizeof f.code,
                &s, 7, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(r.instructions == 7 && s.rip == base + 0x916 && s.registers[2] == 0xfdff);
            assert(!memcmp(s.fx.xmm[2], right_bytes + 16, 16));
            assert(!memcmp(s.fx.xmm[4], before.fx.xmm[2], 16));
        }
        const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
            base, sizeof f.code, &s, 64, mode, &r);
        if (status != SKR_X64_RUN_UNSUPPORTED_GUEST || s.rip != returned)
            fprintf(stderr, "S24 strcmp variant %u: status=%s retired=%zu rip=%016" PRIx64 "\n",
                    variant, skr_x64_run_status_name(status), r.instructions, s.rip);
        assert(status == SKR_X64_RUN_UNSUPPORTED_GUEST && s.rip == returned);
        assert(r.instructions == (!variant ? 12 : 20) && s.registers[4] == stack + 8);
        const uint32_t expected = !variant ? 0 : variant <= 9 ? UINT32_C(0xffffff80) : right_bytes[variant + 6];
        assert(s.registers[0] == expected);
        if (!variant) {
            assert(s.registers[1] == 0 && s.registers[2] == 9);
            assert(s.registers[6] == right + 16 && s.registers[7] == left + 7);
        }
        assert(!memcmp(f.data, memory, sizeof memory) && !r.mmio_accesses && !f.mmio_calls);
        assert((leaf(&f, left) & (PTE_A | PTE_D)) == PTE_A);
        assert((leaf(&f, right) & (PTE_A | PTE_D)) == PTE_A);
        assert(!memcmp(&s.x87, &before.x87, sizeof s.x87));
        assert(s.fx.mxcsr == before.fx.mxcsr && s.fx.ip_high == before.fx.ip_high &&
               s.fx.operand_high == before.fx.operand_high && s.fx.initialized == before.fx.initialized);
        for (unsigned i = 5; i < 16; ++i) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
    }
}
static void verify_memset_witness(SkrX64RunMode mode) {
    Fixture f; init(&f); SkrX64SystemState s = initial();
    const uint64_t base = UINT64_C(0x418000), pc = UINT64_C(0x4189a7);
    pte(&f, base, CODE_PA | PTE_P | PTE_U);
    pte(&f, base + PAGE, (CODE_PA + PAGE) | PTE_P | PTE_U);
    s.rip = pc; memset(s.fx.xmm[0], 0, 16);
    s.fx.xmm[0][0] = 0x9b; s.fx.xmm[0][1] = 0x31;
    s.fx.xmm[0][2] = 0xf0; s.fx.xmm[0][3] = 0x78;
    const SkrX64SystemState before = s;
    memcpy(f.code + pc - base, physical_punpcklbw, sizeof physical_punpcklbw);
    SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
    const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
        base, sizeof f.code, &s, 1, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "physical S19 PUNPCKLBW witness: status=%s (%d) retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), (int)status, r.instructions, s.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    uint8_t expected[16];
    for (unsigned i = 0; i < 8; ++i) expected[2*i] = expected[2*i+1] = before.fx.xmm[0][i];
    assert(s.rip == pc + 4 && !memcmp(s.fx.xmm[0], expected, 16)); unchanged(&s, &before);
    memcpy(f.code + s.rip - base, physical_punpcklwd, sizeof physical_punpcklwd);
    memcpy(f.code + s.rip - base + sizeof physical_punpcklwd, physical_pshufd, sizeof physical_pshufd);
    assert(skr_x64_run_system(&f.machine, &f.paging, &c, base, sizeof f.code,
        &s, 2, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    memset(expected, 0x9b, sizeof expected);
    assert(r.instructions == 2 && s.rip == UINT64_C(0x4189b4) && !memcmp(s.fx.xmm[0], expected, 16));
    unchanged(&s, &before);
    for (unsigned i = 1; i < 16; ++i) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
}
static void verify_shuffle_controls(SkrX64RunMode mode) {
    for (unsigned alias = 0; alias < 2; ++alias) for (unsigned control = 0; control < 256; ++control) {
        Fixture f; init(&f); SkrX64SystemState s = initial(), before = s;
        const unsigned src = alias ? 8 : 9;
        const uint8_t code[] = {0x66,0x45,0x0f,0x70,(uint8_t)(alias ? 0xc0 : 0xc1),(uint8_t)control};
        SkrX64RunResult r;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        uint8_t expected[16];
        for (unsigned lane = 0; lane < 4; ++lane)
            memcpy(expected + lane*4, before.fx.xmm[src] + ((control >> (lane*2)) & 3)*4, 4);
        assert(r.instructions == 1 && s.rip == WITNESS_PC + sizeof code);
        assert(!memcmp(s.fx.xmm[8], expected, 16)); unchanged(&s, &before);
        for (unsigned i = 0; i < 16; ++i) if (i != 8) assert(!memcmp(s.fx.xmm[i], before.fx.xmm[i], 16));
    }
}
static void verify_memset_paths(SkrX64RunMode mode) {
    /* Exact pinned bytes [0x4189a0,0x418af9). The observed primary entry
     * bypasses the ERMS/non-temporal alternative at 0x418a00. */
    static const uint8_t routine[] = {
        0x66,0x0f,0x6e,0xc6,0x48,0x89,0xf8,0x66,0x0f,0x60,0xc0,0x66,
        0x0f,0x61,0xc0,0x66,0x0f,0x70,0xc0,0x00,0x48,0x83,0xfa,0x10,
        0x0f,0x82,0x02,0x01,0x00,0x00,0x48,0x83,0xfa,0x20,0x0f,0x87,
        0x81,0x00,0x00,0x00,0x0f,0x11,0x44,0x17,0xf0,0x0f,0x11,0x07,
        0xc3,0x66,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,
        0x66,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,
        0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x66,
        0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x0f,0x1f,0x00,
        0x66,0x0f,0x6e,0xc6,0x48,0x89,0xf8,0x66,0x0f,0x60,0xc0,0x66,
        0x0f,0x61,0xc0,0x66,0x0f,0x70,0xc0,0x00,0x48,0x83,0xfa,0x10,
        0x0f,0x82,0xa2,0x00,0x00,0x00,0x48,0x83,0xfa,0x20,0x77,0x1c,
        0x0f,0x11,0x07,0x0f,0x11,0x44,0x17,0xf0,0xc3,0x0f,0x1f,0x00,
        0x0f,0x11,0x47,0xe0,0x0f,0x11,0x47,0xf0,0xc3,0x0f,0x1f,0x80,
        0x00,0x00,0x00,0x00,0x48,0x3b,0x15,0x39,0x62,0x1d,0x00,0x77,
        0x5f,0x0f,0x11,0x07,0x0f,0x11,0x47,0x10,0x48,0x01,0xd7,0x48,
        0x83,0xfa,0x40,0x76,0xd7,0x0f,0x11,0x40,0x20,0x0f,0x11,0x40,
        0x30,0x48,0x83,0xc7,0xc0,0x48,0x81,0xfa,0x80,0x00,0x00,0x00,
        0x76,0x2a,0x48,0x8d,0x50,0x40,0x48,0x83,0xe2,0xf0,0x66,0x2e,
        0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x0f,0x29,0x02,0x0f,
        0x29,0x42,0x10,0x0f,0x29,0x42,0x20,0x0f,0x29,0x42,0x30,0x48,
        0x83,0xea,0xc0,0x48,0x39,0xfa,0x72,0xe8,0x0f,0x11,0x07,0x0f,
        0x11,0x47,0x10,0x0f,0x11,0x47,0x20,0x0f,0x11,0x47,0x30,0xc3,
        0x48,0x3b,0x15,0x81,0xd3,0x1d,0x00,0x73,0x4f,0x40,0x0f,0xb6,
        0xc6,0x48,0x89,0xd1,0x48,0x89,0xfa,0xf3,0xaa,0x48,0x92,0xc3,
        0x66,0x48,0x0f,0x7e,0xc6,0x83,0xfa,0x08,0x7d,0x16,0x83,0xfa,
        0x04,0x7d,0x1a,0x83,0xfa,0x01,0x7f,0x1c,0x7c,0x03,0x40,0x88,
        0x37,0xc3,0x66,0x0f,0x1f,0x44,0x00,0x00,0x48,0x89,0x37,0x48,
        0x89,0x74,0x17,0xf8,0xc3,0x89,0x37,0x89,0x74,0x17,0xfc,0xc3,
        0x66,0x89,0x37,0x40,0x88,0x74,0x17,0xff,0xc3,
    };
    const unsigned lengths[] = {0,1,2,3,4,7,8,15,16,17,31,32,33,63,64,65,
                                 127,128,129,191,192,193,255,256,257,511,4097};
    const unsigned offsets[] = {0x100,0x101,0x10f,PAGE-17};
    const uint8_t fills[] = {0,0xa7,0xff};
    const uint64_t base = UINT64_C(0x418000), entry = UINT64_C(0x4189a0), returned = base + 0x1f00;
    for (unsigned l = 0; l < sizeof lengths/sizeof lengths[0]; ++l)
    for (unsigned o = 0; o < sizeof offsets/sizeof offsets[0]; ++o)
    for (unsigned v = 0; v < sizeof fills/sizeof fills[0]; ++v) {
        Fixture f; init(&f); SkrX64SystemState s = initial();
        pte(&f, base, CODE_PA | PTE_P | PTE_U);
        pte(&f, base + PAGE, (CODE_PA + PAGE) | PTE_P | PTE_U);
        memcpy(f.code + entry - base, routine, sizeof routine);
        f.code[returned - base] = 0x0f; f.code[returned - base + 1] = 0x0b; /* UD2 return sentinel */
        s.rip = entry; s.registers[7] = DATA_VA + offsets[o]; s.registers[2] = lengths[l];
        s.registers[6] = UINT64_C(0xa1b2c3d498765400) | fills[v];
        s.registers[4] = DATA_VA + sizeof f.data - 8;
        put64(f.data + sizeof f.data - 8, returned);
        uint8_t expected[sizeof f.data]; memcpy(expected, f.data, sizeof expected);
        memset(expected + offsets[o], fills[v], lengths[l]);
        SkrX64SystemState before = s;
        SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
        const SkrX64RunStatus status = skr_x64_run_system(&f.machine, &f.paging, &c,
            base, sizeof f.code, &s, 1024, mode, &r);
        if (status != SKR_X64_RUN_UNSUPPORTED_GUEST || s.rip != returned)
            fprintf(stderr, "memset length=%u offset=%u: status=%d retired=%zu rip=%016" PRIx64 "\n",
                    lengths[l], offsets[o], (int)status, r.instructions, s.rip);
        assert(status == SKR_X64_RUN_UNSUPPORTED_GUEST && s.rip == returned && r.instructions > 5);
        assert(s.registers[0] == before.registers[7] && s.registers[4] == before.registers[4] + 8);
        assert(!memcmp(f.data, expected, sizeof expected) && !r.mmio_accesses && !f.mmio_calls);
        memset(before.fx.xmm[0], fills[v], 16);
        assert(!memcmp(&s.fx, &before.fx, sizeof s.fx) && !memcmp(&s.x87, &before.x87, sizeof s.x87));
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
    const uint8_t aligned128[] = {0x47,0x0f,0x29,0x44,0xac,0x07};
    const uint8_t aligned_load128[] = {0x66,0x47,0x0f,0x6f,0x44,0xac,0x07};
    const uint8_t movaps_load128[] = {0x47,0x0f,0x28,0x44,0xac,0x07};
    const uint8_t movups_load128[] = {0x47,0x0f,0x10,0x44,0xac,0x07};
    const uint8_t low_half[] = {0x66,0x47,0x0f,0x12,0x44,0xac,0x07};
    const uint8_t high_half[] = {0x66,0x47,0x0f,0x16,0x44,0xac,0x07};
    const uint8_t compare128[] = {0x66,0x47,0x0f,0x74,0x44,0xac,0x07};
    const uint8_t high_single[] = {0x47,0x0f,0x16,0x44,0xac,0x07};
    const uint8_t xor128[] = {0x47,0x0f,0x57,0x44,0xac,0x07};
    const uint8_t or128[] = {0x47,0x0f,0x56,0x44,0xac,0x07};
    const uint8_t movaps_wload128[] = {0x4f,0x0f,0x28,0x44,0xac,0x07};
    const uint8_t movaps_wstore128[] = {0x4f,0x0f,0x29,0x44,0xac,0x07};
    for (unsigned form = 0; form < 18; ++form) for (unsigned fault = 0; fault < 6; ++fault) {
        Fixture f; init(&f); SkrX64SystemState s = initial();
        const unsigned writing = form == 1 || form == 3 || form == 5 || form == 17;
        const unsigned width = form >= 13 ? 16 : form == 8 || form == 9 || form >= 11 ? 8 : form >= 3 ? 16 : form ? 8 : 4;
        const uint64_t address = DATA_VA + PAGE - (form == 5 || form == 6 || form == 10 || form >= 13 ? 0 : writing ? 3 : 1);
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
            form == 17 ? movaps_wstore128 : form == 16 ? movaps_wload128 : form == 15 ? or128 :
            form == 14 ? xor128 : form == 13 ? movaps_load128 : form == 12 ? related_movlps : form == 11 ? high_single : form == 10 ? compare128 : form == 9 ? high_half : form == 8 ? low_half : form == 7 ? movups_load128 :
            form == 6 ? aligned_load128 : form == 5 ? aligned128 : form == 4 ? load128 :
            form == 3 ? store128 : writing ? store : form == 2 ? load64 : load,
            form == 3 || form == 5 || form == 7 || form >= 11 ? sizeof store128 : sizeof load, 0, mode, &r);
        const int succeeds = !fault || (fault == 2 && !writing);
        if (succeeds) {
            assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
            if (writing) {
                memcpy(memory + address-DATA_VA, before.fx.xmm[8], width);
                assert(!memcmp(&s.fx, &before.fx, sizeof s.fx));
            } else {
                uint8_t expected[16] = {0};
                if (form == 14 || form == 15) {
                    for (unsigned i = 0; i < 16; ++i)
                        expected[i] = form == 15 ? before.fx.xmm[8][i] | memory[address-DATA_VA+i] :
                                                  before.fx.xmm[8][i] ^ memory[address-DATA_VA+i];
                } else if (form == 10) {
                    for (unsigned i = 0; i < 16; ++i)
                        expected[i] = before.fx.xmm[8][i] == memory[address-DATA_VA+i] ? 0xff : 0;
                } else {
                    if (form >= 8) memcpy(expected, before.fx.xmm[8], sizeof expected);
                    memcpy(expected + (form == 9 || form == 11 ? 8 : 0), memory+address-DATA_VA, width);
                }
                assert(!memcmp(s.fx.xmm[8], expected, 16));
            }
        } else {
            assert(status == (fault <= 3 ? SKR_X64_RUN_INTERRUPT_FAULT : SKR_X64_RUN_MEMORY_FAULT));
            assert(!r.instructions && s.rip == before.rip && !r.mmio_accesses && !f.mmio_calls);
            assert(!memcmp(&s.fx, &before.fx, sizeof s.fx));
            assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)));
            assert(!(leaf(&f, DATA_VA + PAGE) & (PTE_A | PTE_D)));
            if (form >= 12) {
                assert(r.memory_address == DATA_VA + PAGE && r.memory_width == (form >= 13 ? 16 : 8));
                assert(s.cs == before.cs && s.ss == before.ss && !r.exception_entries);
                if (fault == 1 || fault == 3) {
                    assert(s.cr2 == DATA_VA + PAGE && r.mmu_status == SKR_X64_MMU_PAGE_FAULT);
                    assert(r.mmu.linear_address == DATA_VA + PAGE);
                    assert(r.mmu.page_fault_error == (SKR_X64_MMU_PF_USER |
                        (writing ? SKR_X64_MMU_PF_WRITE : 0) | (fault == 3 ? SKR_X64_MMU_PF_PRESENT : 0)));
                }
            }
        }
        unchanged(&s, &before); assert(!memcmp(f.data, memory, sizeof memory));
    }
    /* Noncanonical base must not be truncated into a valid low address. */
    for (unsigned form = 0; form < 8; ++form) {
        Fixture f; init(&f); SkrX64SystemState s = initial(), before;
        s.registers[12] = UINT64_C(0x0000800000000000); s.registers[13] = 0; before = s;
        SkrX64RunResult r;
        assert(run(&f, &s, form == 7 ? related_movlps : form == 6 ? high_single : form == 5 ? high_half : form == 4 ? low_half :
                   form == 3 ? movups_load128 : form == 2 ? load128 : form ? load64 : load,
                    form == 3 || form >= 6 ? sizeof movups_load128 : sizeof load, 0, mode, &r) ==
                    (form==2?SKR_X64_RUN_INTERRUPT_FAULT:SKR_X64_RUN_MEMORY_FAULT));
        /* MOVDQU now uses the precise shared move path; R12 defaults to DS. */
        if(form==2)assert(r.interrupt_vector==13&&!r.exception_entries&&s.cr2==before.cr2);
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
    const unsigned vectors[] = {6, 7, 13};
    for (unsigned i = 0; i < sizeof vectors/sizeof vectors[0]; ++i) {
        const unsigned vector = vectors[i];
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
    const uint8_t aligned_load[] = {0x66,0x0f,0x6f,0x02};
    const uint8_t aligned_compare[] = {0x66,0x0f,0x74,0x02};
    const uint8_t *forms[] = {physical_movd, store, unpack, movd_register, movq_memory, movq_register, pand,
                              physical_movq_gpr, unpackq, store128, physical_movdqu,
                              physical_punpcklbw, physical_punpcklwd, physical_pshufd,
                              physical_movq_extract, physical_movaps, aligned_load, physical_movups_load,
                              physical_pxor, physical_pcmpeqb, physical_pmovmskb,
                              physical_movlpd, physical_movhpd, physical_psubb, physical_pslldq,
                              observed_movdqa_register, observed_psrldq, observed_por,
                              physical_pcmpeqb_memory, aligned_compare, observed_pcmpeqd, pinned_movhps, alpine_movhlps, related_movlps, alpine_paddq, alpine_shufps, pinned_pslld, pinned_psrld, alpine_movd_extract, alpine_movaps_load, movaps_load_rdx, alpine_xorps, xorps_memory_rdx, alpine_movaps_register, movaps_reverse_register, movaps_w_load, movaps_w_store, pinned_psrlq, pinned_psllq, pinned_orps, orps_memory_rdx, alpine_movdqa_store, movdqa_store_rdx, movdqa_w_store_rdx, ubuntu_shufpd, shufpd_memory_rdx, shufpd_memory_rip};
    const size_t sizes[] = {sizeof physical_movd, sizeof store, sizeof unpack, sizeof movd_register,
                            sizeof movq_memory, sizeof movq_register, sizeof pand,
                            sizeof physical_movq_gpr, sizeof unpackq, sizeof store128, sizeof physical_movdqu,
                            sizeof physical_punpcklbw, sizeof physical_punpcklwd, sizeof physical_pshufd,
                            sizeof physical_movq_extract, sizeof physical_movaps, sizeof aligned_load,
                            sizeof physical_movups_load, sizeof physical_pxor,
                            sizeof physical_pcmpeqb, sizeof physical_pmovmskb,
                            sizeof physical_movlpd, sizeof physical_movhpd, sizeof physical_psubb, sizeof physical_pslldq,
                            sizeof observed_movdqa_register, sizeof observed_psrldq, sizeof observed_por,
                            sizeof physical_pcmpeqb_memory, sizeof aligned_compare, sizeof observed_pcmpeqd, sizeof pinned_movhps, sizeof alpine_movhlps, sizeof related_movlps, sizeof alpine_paddq, sizeof alpine_shufps, sizeof pinned_pslld, sizeof pinned_psrld, sizeof alpine_movd_extract, sizeof alpine_movaps_load, sizeof movaps_load_rdx, sizeof alpine_xorps, sizeof xorps_memory_rdx, sizeof alpine_movaps_register, sizeof movaps_reverse_register, sizeof movaps_w_load, sizeof movaps_w_store, sizeof pinned_psrlq, sizeof pinned_psllq, sizeof pinned_orps, sizeof orps_memory_rdx, sizeof alpine_movdqa_store, sizeof movdqa_store_rdx, sizeof movdqa_w_store_rdx, sizeof ubuntu_shufpd, sizeof shufpd_memory_rdx, sizeof shufpd_memory_rip};
    for (unsigned form = 0; form < sizeof forms/sizeof forms[0]; ++form) for (unsigned bits = 1; bits < 8; ++bits) {
        Fixture f; init(&f); install_fault_gates(&f);
        SkrX64SystemState s = initial();
        s.registers[4] = DATA_VA - 0x64; s.registers[7] = DATA_VA;
        s.registers[0] = DATA_VA - 0x20;
        s.registers[6] = DATA_VA + 1; /* MOVUPS: control fault precedes operand access. */
        s.registers[2] = DATA_VA + 1; /* Aligned SIMD: control fault precedes alignment. */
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
static void verify_aligned_simd_memory(SkrX64RunMode mode) {
    const uint8_t aligned_load[] = {0x66,0x0f,0x6f,0x02};
    const uint8_t aligned_compare[] = {0x66,0x0f,0x74,0x02};
    const uint8_t *aligned_forms[] = {physical_movaps,aligned_load,aligned_compare,movaps_load_rdx,
                                      xorps_memory_rdx,orps_memory_rdx,movaps_w_load,movaps_w_store,movdqa_store_rdx,movdqa_w_store_rdx,shufpd_memory_rdx};
    const size_t aligned_sizes[] = {sizeof physical_movaps,sizeof aligned_load,sizeof aligned_compare,
        sizeof movaps_load_rdx,sizeof xorps_memory_rdx,sizeof orps_memory_rdx,sizeof movaps_w_load,sizeof movaps_w_store,sizeof movdqa_store_rdx,sizeof movdqa_w_store_rdx,sizeof shufpd_memory_rdx};
    for (unsigned form = 0; form < sizeof aligned_forms/sizeof aligned_forms[0]; ++form)
    for (unsigned fault = 0; fault < 4; ++fault)
    for (unsigned offset = 1; offset < (form >= 3 ? 16 : 2); ++offset) {
        Fixture f; init(&f); install_fault_gates(&f); SkrX64SystemState s = initial();
        s.registers[2] = DATA_VA + (fault == 3 ? PAGE - offset : 0x100 + offset);
        s.cr2 = UINT64_C(0xbadc0ffee);
        if (fault == 1) pte(&f, DATA_VA, 0);
        if (fault == 2) pte(&f, DATA_VA, MMIO_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
        if (fault == 3) pte(&f, DATA_VA + PAGE, 0);
        const SkrX64SystemState before = s;
        uint8_t expected[sizeof f.data]; memcpy(expected, f.data, sizeof expected);
        SkrX64RunResult r;
        assert(run(&f, &s, aligned_forms[form],aligned_sizes[form],1,mode,&r)==SKR_X64_RUN_HALTED);
        assert(r.exception_entries == 1 && r.interrupt_vector == 13 && r.instructions == 1);
        assert(s.cs == KERNEL_CS && s.rip == CODE_VA + HANDLER_OFFSET + 1 && s.halted);
        assert(s.cr2 == before.cr2 && !s.page_fault_active && !r.mmio_accesses && !f.mmio_calls);
        assert(r.memory_address == before.registers[2] && r.memory_width == 16);
        assert(!memcmp(&s.fx, &before.fx, sizeof s.fx) && !memcmp(&s.x87, &before.x87, sizeof s.x87));
        assert(!memcmp(f.data, expected, sizeof expected));
        assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)) && !(leaf(&f, DATA_VA + PAGE) & (PTE_A | PTE_D)));
        const size_t at = PAGE - 16 - 6 * 8;
        assert(get64(f.stack + at) == 0 && get64(f.stack + at + 8) == before.rip);
        assert(get64(f.stack + at + 16) == USER_CS);
        assert(get64(f.stack + at + 24) == (before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF));
        assert(get64(f.stack + at + 32) == before.registers[4] && get64(f.stack + at + 40) == USER_SS);
        assert(f.stack[at - 1] == 0x5a && f.stack[at + 48] == 0x5a);
    }
    /* Older transfers retain the fail-closed memory boundary. ORPS/XORPS now
     * share the packed executor's precise noncanonical #GP/#SS handling. */
    const uint8_t stack_store[] = {0x0f,0x29,0x04,0x24};
    const uint8_t stack_load[] = {0x66,0x0f,0x6f,0x04,0x24};
    const uint8_t stack_movaps_load[] = {0x0f,0x28,0x04,0x24};
    const uint8_t stack_xor[] = {0x0f,0x57,0x04,0x24};
    const uint8_t stack_compare[] = {0x66,0x0f,0x74,0x04,0x24};
    const uint8_t stack_or[] = {0x0f,0x56,0x04,0x24};
    const uint8_t stack_wload[] = {0x48,0x0f,0x28,0x04,0x24};
    const uint8_t stack_wstore[] = {0x48,0x0f,0x29,0x04,0x24};
    const uint8_t stack_movdqa[] = {0x66,0x0f,0x7f,0x04,0x24};
    const uint8_t stack_wmovdqa[] = {0x66,0x48,0x0f,0x7f,0x04,0x24};
    const uint8_t stack_shufpd[] = {0x66,0x0f,0xc6,0x0c,0x24,0x01};
    const uint8_t *stack_forms[]={stack_store,stack_load,stack_compare,stack_movaps_load,stack_xor,stack_or,stack_wload,stack_wstore,stack_movdqa,stack_wmovdqa,stack_shufpd};
    const size_t stack_sizes[]={sizeof stack_store,sizeof stack_load,sizeof stack_compare,sizeof stack_movaps_load,
        sizeof stack_xor,sizeof stack_or,sizeof stack_wload,sizeof stack_wstore,sizeof stack_movdqa,sizeof stack_wmovdqa,sizeof stack_shufpd};
    for (unsigned form = 0; form < sizeof stack_forms/sizeof stack_forms[0]; ++form)
    for (unsigned stack = 0; stack < 2; ++stack) for (unsigned unaligned = 0; unaligned < 2; ++unaligned) {
        Fixture f; init(&f); install_fault_gates(&f); SkrX64SystemState s = initial();
        s.registers[stack ? 4 : 2] = UINT64_C(0x0000800000000000) + unaligned;
        const SkrX64SystemState before = s; SkrX64RunResult r;
        const uint8_t *code=stack?stack_forms[form]:aligned_forms[form];
        const size_t size=stack?stack_sizes[form]:aligned_sizes[form];
        if(form==4||form==5) {
            const SkrX64RunStatus status=run(&f,&s,code,size,1,mode,&r);
            assert(status==(stack?SKR_X64_RUN_INTERRUPT_FAULT:SKR_X64_RUN_HALTED));
            assert(r.interrupt_vector==(stack?12u:13u)&&r.exception_entries==(stack?0u:1u));
            assert(!r.mmio_accesses&&!f.mmio_calls&&!memcmp(&s.fx,&before.fx,sizeof s.fx));
            assert(!memcmp(&s.x87,&before.x87,sizeof s.x87));
            for(unsigned reg=0;reg<16;++reg)if(reg!=4)assert(s.registers[reg]==before.registers[reg]);
            if(stack)unchanged(&s,&before);
            continue;
        }
        assert(run(&f, &s, code, size, 1, mode, &r) == SKR_X64_RUN_MEMORY_FAULT);
        assert(!r.instructions && !r.exception_entries && s.rip == before.rip);
        assert(!r.mmio_accesses && !f.mmio_calls && !memcmp(&s.fx, &before.fx, sizeof s.fx));
        unchanged(&s, &before);
    }
}
/* These unprefixed transfer and ALU forms used to be negative SSE witnesses.
 * Their newly qualified MMX meaning must not inherit the XMM OSFXSR gate,
 * touch XMM payloads, or silently extend the XMM numeric opcode range. */
static void verify_mmx_prefix_separation(SkrX64RunMode mode) {
    const uint8_t forms[][3] = {
        {0x0f,0x7f,0x02}, {0x0f,0x6e,0xc0}, {0x0f,0x7e,0xc0},
        {0x0f,0x6f,0x00}, {0x0f,0x6f,0xe2}, {0x0f,0xeb,0xc0},
        {0x0f,0xef,0xc0}, {0x0f,0xf8,0xc0}, {0x0f,0x60,0xc0},
        {0x0f,0x61,0xc0}, {0x0f,0x74,0xc0}, {0x0f,0x74,0x00}, {0x0f,0x76,0xc0}
    };
    for (unsigned i = 0; i < sizeof forms / sizeof forms[0]; ++i) {
        Fixture f; init(&f);
        f.paging.cr4 &= ~SKR_X64_CR4_OSFXSR;
        SkrX64SystemState s = initial();
        s.registers[0] = DATA_VA + 64;
        s.registers[2] = DATA_VA + 128;
        if (i == 11) { f.data[64] = 0x11; f.data[67] = 0x44; f.data[71] = 0x88; }
        for (unsigned r = 0; r < 8; ++r) {
            put64(s.x87.physical_registers[r], UINT64_C(0x8877665544332211) + r);
            s.x87.physical_registers[r][8] = (uint8_t)r;
            s.x87.physical_registers[r][9] = 0x40;
        }
        SkrX64SystemState expected = s;
        uint8_t expected_data[sizeof f.data];
        memcpy(expected_data, f.data, sizeof expected_data);
        expected.x87.tag = 0;
        expected.x87.status &= (uint16_t)~0x3800u;
        unsigned destination = 0;
        uint64_t value = 0;
        if (i == 0) {
            memcpy(expected_data + 128, s.x87.physical_registers[0], 8);
        } else if (i == 2) {
            expected.registers[0] = (uint32_t)get64(s.x87.physical_registers[0]);
        } else {
            if (i == 1) value = (uint32_t)s.registers[0];
            if (i == 3) value = get64(f.data + 64);
            if (i == 4) { destination = 4; value = get64(s.x87.physical_registers[2]); }
            if (i == 5) value = get64(s.x87.physical_registers[0]); /* POR mm0,mm0 */
            if (i == 6 || i == 7) value = 0; /* PXOR/PSUBB mm0,mm0 */
            if (i == 8) value = UINT64_C(0x4444333322221111); /* PUNPCKLBW self */
            if (i == 9) value = UINT64_C(0x4433443322112211); /* PUNPCKLWD self */
            if (i == 10 || i == 12) value = UINT64_MAX; /* PCMPEQB/PCMPEQD self */
            if (i == 11) value = UINT64_C(0xff000000ff0000ff); /* PCMPEQB m64 */
            put64(expected.x87.physical_registers[destination], value);
            expected.x87.physical_registers[destination][8] = 0xff;
            expected.x87.physical_registers[destination][9] = 0xff;
        }
        SkrX64RunResult r;
        assert(run(&f, &s, forms[i], sizeof forms[i], 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.rip == expected.rip + sizeof forms[i]);
        assert(!r.mmio_accesses && !f.mmio_calls);
        unchanged(&s, &expected);
        assert(!memcmp(&s.fx, &expected.fx, sizeof s.fx));
        assert(!memcmp(f.data, expected_data, sizeof f.data));
    }
}

/* PMINUB m128 is now qualified; preserve the old bytes as a positive
 * witness with both signedness-sensitive data and unrelated state checks. */
static void verify_pminub_memory_admission(SkrX64RunMode mode) {
    const uint8_t code[] = {0x66,0x0f,0xda,0x00};
    const uint8_t memory[16] = {255,0,128,3,200,5,129,7,0,255,1,128,12,200,14,0};
    Fixture f; init(&f);
    SkrX64SystemState s = initial(); s.registers[0] = DATA_VA + 64;
    memcpy(f.data + 64, memory, sizeof memory);
    SkrX64SystemState expected = s;
    for (unsigned lane = 0; lane < sizeof memory; ++lane)
        if (memory[lane] < expected.fx.xmm[0][lane]) expected.fx.xmm[0][lane] = memory[lane];
    SkrX64RunResult r;
    assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && s.rip == expected.rip + sizeof code);
    assert(!r.mmio_accesses && !f.mmio_calls);
    unchanged(&s, &expected);
    assert(!memcmp(&s.fx, &expected.fx, sizeof s.fx));
    assert(!memcmp(f.data + 64, memory, sizeof memory));
}

/* Preserve the formerly refused unprefixed immediate shift as an MMX
 * positive control, separate from the 66-prefixed XMM immediate family. */
static void verify_mmx_shift_admission(SkrX64RunMode mode) {
    const uint8_t code[] = {0x0f,0x72,0xf2,0x18};
    Fixture f; init(&f); f.paging.cr4 &= ~SKR_X64_CR4_OSFXSR;
    SkrX64SystemState s = initial();
    put64(s.x87.physical_registers[2], UINT64_C(0x89abcdef01234567));
    SkrX64SystemState expected = s;
    put64(expected.x87.physical_registers[2], UINT64_C(0xef00000067000000));
    expected.x87.physical_registers[2][8] = expected.x87.physical_registers[2][9] = 0xff;
    expected.x87.tag = 0; expected.x87.status &= (uint16_t)~0x3800u;
    SkrX64RunResult r;
    assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && s.rip == expected.rip + sizeof code);
    assert(!r.memory_width && !r.mmio_accesses && !f.mmio_calls);
    unchanged(&s, &expected);
    assert(!memcmp(&s.fx, &expected.fx, sizeof s.fx));
}

static void verify_refusals(SkrX64RunMode mode) {
    /* These six former refusal cases now have exact scalar/packed semantics.
     * Keep positive execution controls here as well as the dedicated suite. */
    const uint8_t move_prefixes[]={0x66,0xf3,0xf2};
    const unsigned move_widths[]={16,4,8};
    for(unsigned family=0;family<3;++family)for(unsigned store=0;store<2;++store){
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[0]=DATA_VA+16;
        const SkrX64SystemState before=s;SkrX64RunResult r;
        const uint8_t code[]={move_prefixes[family],0x0f,(uint8_t)(0x10+store),0x00};
        uint8_t expected[16]={0};memcpy(expected,f.data+16,move_widths[family]);
        assert(run(&f,&s,code,sizeof code,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1&&r.memory_width==move_widths[family]);
        if(store){assert(!memcmp(f.data+16,before.fx.xmm[0],move_widths[family]));assert(!memcmp(&s.fx,&before.fx,sizeof s.fx));}
        else assert(!memcmp(s.fx.xmm[0],expected,16));
        unchanged(&s,&before);
    }
    /* Qualified packed integer forms moved from refusal to positive decode
     * controls; their results and architectural faults have a native-backed suite. */
    const struct { uint8_t code[9]; size_t size; } integer_forms[] = {
        {{0x66,0x0f,0xdb,0x00},4},
        {{0x66,0x48,0x0f,0xdb,0xc0},5},
        {{0x66,0x0f,0xef,0x00},4},
        {{0x66,0x48,0x0f,0xef,0xc0},5},
        {{0x66,0x48,0x0f,0x74,0xc0},5},
        {{0xf0,0x66,0x0f,0xef,0xc0},5},
        {{0x66,0x66,0x0f,0x74,0xc0},5},
        {{0x67,0x66,0x0f,0x74,0xc0},5},
        {{0x66,0x0f,0xf8,0x00},4},
        {{0x66,0x48,0x0f,0xf8,0xc0},5},
        {{0xf0,0x66,0x0f,0xf8,0xc0},5},
        {{0x66,0x0f,0xeb,0x00},4},
        {{0x66,0x48,0x0f,0xeb,0xc0},5},
        {{0xf0,0x66,0x0f,0xeb,0xc0},5},
        {{0x66,0x48,0x0f,0x74,0x00},5},
        {{0xf0,0x66,0x0f,0x74,0x00},5},
        {{0x67,0x66,0x0f,0x74,0x00},5},
        {{0x64,0x66,0x0f,0x74,0x00},5},
        {{0x65,0x66,0x0f,0x74,0x00},5},
        {{0x66,0x66,0x0f,0x74,0x00},5},
        {{0x66,0x0f,0x76,0x00},4},
        {{0x66,0x48,0x0f,0x76,0xc0},5},
        {{0xf0,0x66,0x0f,0x76,0xc0},5},
        {{0x67,0x66,0x0f,0x76,0xc0},5},
        {{0x64,0x66,0x0f,0x76,0xc0},5},
        {{0x65,0x66,0x0f,0x76,0xc0},5},
        {{0x66,0x66,0x0f,0x76,0xc0},5},
        {{0x66,0x0f,0xd4,0x00},4},
        {{0x66,0x48,0x0f,0xd4,0xc8},5},
        {{0xf0,0x66,0x0f,0xd4,0xc8},5},
        {{0x67,0x66,0x0f,0xd4,0xc8},5},
        {{0x64,0x66,0x0f,0xd4,0xc8},5},
        {{0x65,0x66,0x0f,0xd4,0xc8},5},
        {{0x66,0x66,0x0f,0xd4,0xc8},5},
        {{0x66,0x48,0x0f,0x73,0xd3,0x09},6},
        {{0x66,0x44,0x0f,0x73,0xf4,0x37},6},
        {{0xf0,0x66,0x0f,0x73,0xd3,0x09},6},
        {{0x66,0x0f,0xf3,0xd3},4},
        {{0x66,0x0f,0xd3,0xd3},4},
        {{0x66,0x0f,0x62,0x00},4},
        {{0x66,0x48,0x0f,0x62,0xc0},5},
        {{0x66,0x48,0x0f,0x6c,0xc0},5},
        {{0x66,0x0f,0x6c,0x00},4},
        {{0x66,0x0f,0x60,0x00},4},
        {{0x66,0x0f,0x61,0x00},4},
        {{0x66,0x48,0x0f,0x60,0xc0},5},
        {{0x66,0x48,0x0f,0x61,0xc0},5},
        {{0x66,0x44,0x0f,0x73,0xfa,0x04},6},
        {{0x66,0x48,0x0f,0x73,0xfa,0x04},6},
        {{0xf0,0x66,0x0f,0x73,0xfa,0x04},6},
        {{0x66,0x66,0x0f,0x73,0xfa,0x04},6},
        {{0x66,0x44,0x0f,0x73,0xdb,0x07},6},
        {{0x66,0x48,0x0f,0x73,0xdb,0x07},6},
        {{0xf0,0x66,0x0f,0x73,0xdb,0x07},6},
        {{0x66,0x66,0x0f,0x73,0xdb,0x07},6},
        {{0x66,0x0f,0x72,0xe2,0x18},5},
        {{0x66,0x44,0x0f,0x72,0xf2,0x18},6},
        {{0x66,0x48,0x0f,0x72,0xf2,0x18},6},
        {{0xf0,0x66,0x0f,0x72,0xf2,0x18},6},
        {{0x67,0x66,0x0f,0x72,0xf2,0x18},6},
        {{0x64,0x66,0x0f,0x72,0xf2,0x18},6},
        {{0x65,0x66,0x0f,0x72,0xf2,0x18},6},
        {{0x66,0x66,0x0f,0x72,0xf2,0x18},6},
        {{0x66,0x0f,0xf2,0xc0},4},
        {{0x66,0x0f,0xd2,0xc0},4},
        /* Floating logical aliases use the same bitwise XMM executor. */
        {{0x66,0x0f,0x56,0xcb},4}, {{0xf0,0x0f,0x56,0xcb},4},
        {{0x67,0x0f,0x56,0x02},4}, {{0x64,0x0f,0x56,0x02},4},
        {{0x65,0x0f,0x56,0x02},4},
        {{0x66,0x0f,0x57,0xc0},4}, {{0xf0,0x0f,0x57,0xc0},4},
        {{0x67,0x0f,0x57,0x02},4}, {{0x64,0x0f,0x57,0x02},4},
        {{0x65,0x0f,0x57,0x02},4},
    };
    for(unsigned i=0;i<sizeof integer_forms/sizeof integer_forms[0];++i){
        const SkrX64SystemInstruction d=skr_x64_decode_system(integer_forms[i].code,integer_forms[i].size,WITNESS_PC);
        assert(d.length==integer_forms[i].size&&(d.opcode==SKR_X64_SYSTEM_SSE_INTEGER_REGISTER||
            d.opcode==SKR_X64_SYSTEM_SSE_INTEGER_MEMORY||d.opcode==SKR_X64_SYSTEM_SSE_INTEGER_LOCK_UD||
            d.opcode==SKR_X64_SYSTEM_SSE_INTEGER_SHIFT_IMMEDIATE));
    }
    /* Qualified SSE2 permutations now have native-backed result/fault tests. */
    const struct { uint8_t code[9]; size_t size; } permute_forms[] = {
        {{0x66,0x0f,0x70,0x00,0x00},5},
        {{0x66,0x48,0x0f,0x70,0xc0,0x00},6},
        {{0xf0,0x66,0x0f,0x70,0xc0,0x00},6},
        {{0xf2,0x0f,0x70,0xc0,0x00},5},
        {{0xf3,0x0f,0x70,0xc0,0x00},5},
        {{0x0f,0xc6,0x02,0x00},4},
        {{0x48,0x0f,0xc6,0xc2,0x00},5},
        {{0xf0,0x0f,0xc6,0xc2,0x00},5},
        {{0x67,0x0f,0xc6,0xc2,0x00},5},
        {{0x64,0x0f,0xc6,0xc2,0x00},5},
        {{0x65,0x0f,0xc6,0xc2,0x00},5},
        {{0x40,0x40,0x0f,0xc6,0xc2,0x00},6},
    };
    for(unsigned i=0;i<sizeof permute_forms/sizeof permute_forms[0];++i){
        const SkrX64SystemInstruction d=skr_x64_decode_system(permute_forms[i].code,permute_forms[i].size,WITNESS_PC);
        assert(d.length==permute_forms[i].size&&(d.opcode==SKR_X64_SYSTEM_SSE_PERMUTE_REGISTER||
            d.opcode==SKR_X64_SYSTEM_SSE_PERMUTE_MEMORY||d.opcode==SKR_X64_SYSTEM_SSE_PERMUTE_LOCK_UD));
    }
    /* MOVDQU/MOVAPD forms now use the precise shared move executor. */
    const struct { uint8_t code[9]; size_t size; } packed_move_forms[] = {
        {{0xf3,0x0f,0x7f,0x02},4},
        {{0x66,0x0f,0x28,0xd8},4},
        {{0x66,0x0f,0x28,0x02},4},
        {{0xf3,0x0f,0x6f,0xc0},4},
        {{0xf3,0x0f,0x7f,0x00},4},
        {{0xf0,0xf3,0x0f,0x6f,0x00},5},
        {{0xf3,0x48,0x0f,0x6f,0x00},5},
        {{0x67,0xf3,0x0f,0x6f,0x00},5},
        {{0x64,0xf3,0x0f,0x6f,0x00},5},
        {{0x65,0xf3,0x0f,0x6f,0x00},5},
        {{0xf3,0xf3,0x0f,0x6f,0x00},5},
        {{0x66,0x0f,0x29,0x00},4},
        {{0x66,0x0f,0xe7,0x00},4},
    };
    for(unsigned i=0;i<sizeof packed_move_forms/sizeof packed_move_forms[0];++i){
        const SkrX64SystemInstruction d=skr_x64_decode_system(packed_move_forms[i].code,packed_move_forms[i].size,WITNESS_PC);
        assert(d.length==packed_move_forms[i].size&&(d.opcode==SKR_X64_SYSTEM_SSE_MOVE_REGISTER||
            d.opcode==SKR_X64_SYSTEM_SSE_MOVE_LOAD||d.opcode==SKR_X64_SYSTEM_SSE_MOVE_STORE||
            d.opcode==SKR_X64_SYSTEM_SSE_MOVE_LOCK_UD));
    }
    const struct { uint8_t code[9]; size_t size; } forms[] = {
        /* Unqualified XMM register reverse direction, VEX and conflicting
         * prefixes stay closed. MMX transfers have separate positive controls. */
         {{0xf2,0x0f,0x7f,0x02},4},
        {{0x66,0x0f,0x7f,0xc0},4}, {{0xf0,0x66,0x0f,0x7f,0x02},5},
        {{0xf3,0x66,0x0f,0x7f,0x02},5}, {{0x66,0x66,0x0f,0x7f,0x02},5},
        {{0x67,0x66,0x0f,0x7f,0x02},5}, {{0x64,0x66,0x0f,0x7f,0x02},5},
        {{0x65,0x66,0x0f,0x7f,0x02},5}, {{0xc5,0xf9,0x7f,0x02},4},
        /* Wrong qword shift groups/count forms and unqualified prefixes. */
        {{0xf2,0x0f,0x56,0xcb},4}, {{0xf3,0x0f,0x56,0xcb},4},
        {{0xc5,0xf8,0x56,0xcb},4},
         {{0xf0,0x0f,0x29,0xd8},4},
        {{0xf2,0x0f,0x28,0xd8},4}, {{0xf3,0x0f,0x28,0xd8},4},
        {{0x66,0x0f,0x73,0x10,0x09},5}, {{0x66,0x0f,0x73,0x30,0x37},5},
        {{0x66,0x0f,0x73,0xc0,0x09},5}, {{0x66,0x0f,0x73,0xe0,0x37},5},   {{0xf3,0x66,0x0f,0x73,0xf4,0x37},6},
        /* VEX and unqualified repeat prefixes stay unsupported. */
        {{0xf2,0x0f,0x57,0xc0},4}, {{0xf3,0x0f,0x57,0xc0},4},
        {{0xc5,0xf8,0x57,0xc0},4},
        /* VEX and unqualified MOVAPS prefix forms remain outside this subset. */

        {{0xf0,0x0f,0x28,0x02},4}, {{0xf2,0x0f,0x28,0x02},4}, {{0xf3,0x0f,0x28,0x02},4},
        {{0x67,0x0f,0x28,0x02},4}, {{0x64,0x0f,0x28,0x02},4}, {{0x65,0x0f,0x28,0x02},4},
        {{0xc5,0xf8,0x28,0x02},4},
        {{0x66,0x48,0x0f,0x6e,0x00},5},
        {{0xf0,0x66,0x0f,0x7e,0xc0},5}, {{0xf2,0x66,0x0f,0x7e,0xc0},5},
        {{0xf3,0x66,0x0f,0x7e,0xc0},5}, {{0x66,0xf3,0x0f,0x7e,0xc0},5},
        {{0x66,0x66,0x0f,0x7e,0xc0},5}, {{0x67,0x66,0x0f,0x7e,0xc0},5},
        {{0x64,0x66,0x0f,0x7e,0xc0},5}, {{0x65,0x66,0x0f,0x7e,0xc0},5},
        {{0xc5,0xf9,0x7e,0xc0},4},
        {{0x66,0x0f,0xd6,0xc0},4}, {{0xf2,0x0f,0x7e,0xc0},4},  {{0x66,0x48,0x0f,0xd6,0x00},5},
        {{0xf0,0x66,0x0f,0x6e,0xc0},5}, {{0xf0,0x66,0x0f,0xd6,0x00},5},
        {{0xf2,0x66,0x0f,0x6e,0xc0},5}, {{0xf3,0x66,0x0f,0x6e,0xc0},5},
        {{0x67,0x66,0x0f,0x6e,0x00},5}, {{0x64,0x66,0x0f,0x6e,0x00},5},
        {{0x65,0x66,0x0f,0xd6,0x00},5}, {{0x66,0x66,0x0f,0x6e,0xc0},5},
        {{0xc5,0xf9,0x6e,0xc0},4},
        {{0xf0,0xf3,0x0f,0x7e,0x00},5}, {{0x66,0xf3,0x0f,0x7e,0x00},5},
        {{0xf3,0x66,0x0f,0x7e,0x00},5}, {{0xf3,0x48,0x0f,0x7e,0x00},5},
        {{0x67,0xf3,0x0f,0x7e,0x00},5}, {{0x64,0xf3,0x0f,0x7e,0x00},5},
        {{0x65,0xf3,0x0f,0x7e,0x00},5}, {{0xf3,0xf3,0x0f,0x7e,0x00},5},
        {{0xf3,0x0f,0xa2},3}, {{0xf3,0x0f,0x31},3}, {{0xf3,0x0f,0x62,0xc0},4},
        {{0xf3,0x0f,0xdb,0xc0},4},
        {{0x0f,0x11,0xc0},3},
        {{0x48,0x0f,0x11,0x00},4}, {{0x67,0x0f,0x11,0x00},4},
        {{0x64,0x0f,0x11,0x00},4}, {{0xf0,0x0f,0x11,0x00},4},
        {{0xf2,0x0f,0x6f,0x00},4},

         {{0x66,0xf3,0x0f,0x6f,0x00},5},
        {{0xf3,0x66,0x0f,0x6f,0x00},5},


        {{0x0f,0x70,0xc0,0x00},4},
        {{0xf3,0x66,0x0f,0x60,0xc0},5},

        {{0xf3,0x0f,0x29,0x00},4}, {{0xf2,0x0f,0x29,0x00},4},
        {{0x67,0x0f,0x29,0x00},4}, {{0x64,0x0f,0x29,0x00},4}, {{0x65,0x0f,0x29,0x00},4},
        {{0xf0,0x0f,0x29,0x00},4},
        {{0x66,0x48,0x0f,0x6f,0x00},5}, {{0x67,0x66,0x0f,0x6f,0x00},5},
        {{0x64,0x66,0x0f,0x6f,0x00},5}, {{0x65,0x66,0x0f,0x6f,0x00},5},
        {{0xf0,0x66,0x0f,0x6f,0x00},5}, {{0x66,0x66,0x0f,0x6f,0x00},5},
        {{0x0f,0x10,0xc0},3},
        {{0x48,0x0f,0x10,0x00},4}, {{0x67,0x0f,0x10,0x00},4},
        {{0x64,0x0f,0x10,0x00},4}, {{0x65,0x0f,0x10,0x00},4},
        {{0xf0,0x0f,0x10,0x00},4}, {{0x40,0x40,0x0f,0x10,0x00},5},
        {{0x0f,0xd7,0xc0},3},  {{0x66,0x0f,0xd7,0x00},4},
        {{0x66,0x48,0x0f,0xd7,0xc0},5},
        {{0x66,0xf3,0x0f,0xd7,0xc0},5},
        {{0xf2,0x66,0x0f,0xef,0xc0},5},
        {{0x64,0x66,0x0f,0xd7,0xc0},5},
        {{0x0f,0x16,0xc0},3},
        {{0x66,0x0f,0x12,0xc0},4}, {{0x66,0x0f,0x16,0xc0},4},
        /* NP and 66 half stores now have their own positive suite. */
        {{0xf2,0x0f,0x13,0x00},4}, {{0xf2,0x0f,0x17,0x00},4},
        {{0x66,0x48,0x0f,0x12,0x00},5}, {{0x66,0x48,0x0f,0x16,0x00},5},
        {{0xf3,0x0f,0x12,0x00},4}, {{0xf2,0x0f,0x12,0x00},4},
        {{0xf0,0x66,0x0f,0x16,0x00},5}, {{0x67,0x66,0x0f,0x12,0x00},5},
        {{0x64,0x66,0x0f,0x12,0x00},5}, {{0x65,0x66,0x0f,0x16,0x00},5},
        {{0x66,0x66,0x0f,0x16,0x00},5},   {{0xf3,0x66,0x0f,0xf8,0xc0},5},
        {{0x0f,0x73,0xfa,0x04},4}, {{0x66,0x0f,0x73,0x38,0x04},5},
        {{0x66,0x0f,0x73,0x18,0x04},5},
        {{0xf3,0x66,0x0f,0x73,0xfa,0x04},6},
        {{0xf2,0x0f,0x6f,0xe2},4},
        {{0x66,0x48,0x0f,0x6f,0xe2},5}, {{0xf0,0x66,0x0f,0x6f,0xe2},5},
        {{0x66,0x66,0x0f,0x6f,0xe2},5}, {{0x67,0x66,0x0f,0x6f,0xe2},5},
        {{0xf3,0x66,0x0f,0xeb,0xc0},5},
        {{0xf2,0x66,0x0f,0x74,0x00},5},
        {{0xf3,0x66,0x0f,0x74,0x00},5},  {{0xc5,0xf9,0x74,0x00},4},   {{0xf2,0x66,0x0f,0x76,0xc0},5},
        {{0xf3,0x66,0x0f,0x76,0xc0},5},  {{0xc5,0xf9,0x76,0xc0},4},
        {{0x48,0x0f,0x16,0x00},4}, {{0xf3,0x0f,0x16,0x00},4}, {{0xf2,0x0f,0x16,0x00},4},
        {{0xf0,0x0f,0x16,0x00},4}, {{0x67,0x0f,0x16,0x00},4},
        {{0x64,0x0f,0x16,0x00},4}, {{0x65,0x0f,0x16,0x00},4},
        {{0x40,0x40,0x0f,0x16,0x00},5}, {{0xf3,0x0f,0x17,0x00},4},
        {{0x48,0x0f,0x12,0xd0},4}, {{0xf3,0x0f,0x12,0xd0},4}, {{0xf2,0x0f,0x12,0xd0},4},
        {{0xf0,0x0f,0x12,0xd0},4}, {{0x67,0x0f,0x12,0xd0},4},
        {{0x64,0x0f,0x12,0xd0},4}, {{0x65,0x0f,0x12,0xd0},4},
        {{0x40,0x40,0x0f,0x12,0xd0},5}, {{0xc5,0xf8,0x12,0xd0},4},
        {{0x48,0x0f,0x12,0x00},4}, {{0xf0,0x0f,0x12,0x00},4},
        {{0x67,0x0f,0x12,0x00},4}, {{0x64,0x0f,0x12,0x00},4}, {{0x65,0x0f,0x12,0x00},4},
        {{0x40,0x40,0x0f,0x12,0x00},5}, {{0xf3,0x0f,0x13,0x00},4},
        {{0x0f,0xd4,0xc8},3},
        {{0xf3,0x66,0x0f,0xd4,0xc8},5}, {{0xf2,0x66,0x0f,0xd4,0xc8},5},
        {{0xc5,0xf9,0xd4,0xc8},4},
        {{0xf2,0x66,0x0f,0xc6,0x02,0x00},6},
        {{0xf0,0x66,0x0f,0xc6,0xca,0x01},6}, {{0xf2,0x66,0x0f,0xc6,0xca,0x01},6},
        {{0xf3,0x66,0x0f,0xc6,0xca,0x01},6}, {{0x66,0x66,0x0f,0xc6,0xca,0x01},6},
        {{0x67,0x66,0x0f,0xc6,0xca,0x01},6}, {{0x64,0x66,0x0f,0xc6,0xca,0x01},6},
        {{0x65,0x66,0x0f,0xc6,0xca,0x01},6}, {{0x66,0x40,0x40,0x0f,0xc6,0xca,0x01},7},
        {{0xc5,0xf9,0xc6,0xca,0x01},5},

        {{0xf3,0x0f,0xc6,0xc2,0x00},5}, {{0xf2,0x0f,0xc6,0xc2,0x00},5},


        {{0xc5,0xf8,0xc6,0xc2,0x00},5},
        {{0x66,0x0f,0x72,0x32,0x18},5},
        {{0x66,0x0f,0x72,0x12,0x08},5}, {{0x66,0x0f,0x72,0xc2,0x18},5},
        {{0x66,0x0f,0x72,0xca,0x18},5}, {{0x66,0x0f,0x72,0xda,0x18},5},  {{0x66,0x0f,0x72,0xea,0x18},5},
        {{0x66,0x0f,0x72,0xfa,0x18},5},
        {{0xf3,0x66,0x0f,0x72,0xf2,0x18},6}, {{0xf2,0x66,0x0f,0x72,0xf2,0x18},6},
        {{0xc5,0xf9,0x72,0xf2,0x18},5},
    };
    for (unsigned i = 0; i < sizeof forms/sizeof forms[0]; ++i) {
        Fixture f; init(&f); SkrX64SystemState s = initial(), before = s;
        SkrX64RunResult r;
        const SkrX64RunStatus status = run(&f, &s, forms[i].code, forms[i].size, 0, mode, &r);
        if (status != SKR_X64_RUN_UNSUPPORTED_GUEST) {
            fprintf(stderr, "SSE refusal case %u status=%s bytes=", i, skr_x64_run_status_name(status));
            for (size_t byte = 0; byte < forms[i].size; ++byte) fprintf(stderr, "%02x", forms[i].code[byte]);
            fputc('\n', stderr);
        }
        assert(status == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!r.instructions && s.rip == before.rip && !r.mmio_accesses && !f.mmio_calls);
        assert(!memcmp(&s.fx, &before.fx, sizeof s.fx)); unchanged(&s, &before);
    }
    /* Truncated instruction fetch must not update XMM. */
    const uint8_t store128_rip[] = {0x0f,0x11,0x05,0xb2,0xb0,0x11,0x00};
    const uint8_t *witnesses[] = {physical_movd, physical_movq, physical_movq_gpr, store128_rip, physical_movdqu,
                                 physical_punpcklbw, physical_punpcklwd, physical_pshufd,
                                 physical_movq_extract, physical_movaps, physical_movdqa, physical_movups_load,
                                 physical_pxor, physical_pcmpeqb, physical_pmovmskb,
                                 physical_movlpd, physical_movhpd, physical_psubb, physical_pslldq,
                                 observed_movdqa_register, observed_psrldq, observed_por, physical_pcmpeqb_memory, observed_pcmpeqd, pinned_movhps, alpine_movhlps, related_movlps, alpine_paddq, alpine_shufps, pinned_pslld, pinned_psrld, alpine_movd_extract, alpine_movaps_load, movaps_load_rdx, alpine_xorps, xorps_memory_rdx, alpine_movaps_register, movaps_reverse_register, movaps_w_load, movaps_w_store, pinned_psrlq, pinned_psllq, pinned_orps, orps_memory_rdx, alpine_movdqa_store, movdqa_store_rdx, movdqa_w_store_rdx, ubuntu_shufpd, shufpd_memory_rdx, shufpd_memory_rip};
    const size_t lengths[] = {sizeof physical_movd, sizeof physical_movq,
                              sizeof physical_movq_gpr, sizeof store128_rip, sizeof physical_movdqu,
                              sizeof physical_punpcklbw, sizeof physical_punpcklwd, sizeof physical_pshufd,
                              sizeof physical_movq_extract, sizeof physical_movaps, sizeof physical_movdqa,
                              sizeof physical_movups_load, sizeof physical_pxor,
                              sizeof physical_pcmpeqb, sizeof physical_pmovmskb,
                              sizeof physical_movlpd, sizeof physical_movhpd, sizeof physical_psubb, sizeof physical_pslldq,
                              sizeof observed_movdqa_register, sizeof observed_psrldq, sizeof observed_por, sizeof physical_pcmpeqb_memory, sizeof observed_pcmpeqd, sizeof pinned_movhps, sizeof alpine_movhlps, sizeof related_movlps, sizeof alpine_paddq, sizeof alpine_shufps, sizeof pinned_pslld, sizeof pinned_psrld, sizeof alpine_movd_extract, sizeof alpine_movaps_load, sizeof movaps_load_rdx, sizeof alpine_xorps, sizeof xorps_memory_rdx, sizeof alpine_movaps_register, sizeof movaps_reverse_register, sizeof movaps_w_load, sizeof movaps_w_store, sizeof pinned_psrlq, sizeof pinned_psllq, sizeof pinned_orps, sizeof orps_memory_rdx, sizeof alpine_movdqa_store, sizeof movdqa_store_rdx, sizeof movdqa_w_store_rdx, sizeof ubuntu_shufpd, sizeof shufpd_memory_rdx, sizeof shufpd_memory_rip};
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
    const SkrX64SystemInstruction truncated = skr_x64_decode_system(physical_pshufd,
        sizeof physical_pshufd - 1, WITNESS_PC);
    assert(truncated.incomplete && truncated.opcode == SKR_X64_SYSTEM_NONE);
    const SkrX64SystemInstruction truncated_shift = skr_x64_decode_system(physical_pslldq,
        sizeof physical_pslldq - 1, WITNESS_PC);
    assert(truncated_shift.incomplete && truncated_shift.opcode == SKR_X64_SYSTEM_NONE);
    const SkrX64SystemInstruction truncated_right = skr_x64_decode_system(observed_psrldq,
        sizeof observed_psrldq - 1, WITNESS_PC);
    assert(truncated_right.incomplete && truncated_right.opcode == SKR_X64_SYSTEM_NONE);
    const SkrX64CpuidResult identity = skr_x64_cpuid(&f.paging, 1, 0);
    assert(!(identity.edx & ((1u << 25) | (1u << 26))));
}
static void verify_all(SkrX64RunMode mode) {
    verify_ubuntu_loader_block(mode);
    verify_ubuntu_shufpd(mode);
    verify_shufpd_memory(mode);
    verify_openssl_movdqa_store(mode);
    verify_exact_witness(mode);
    verify_alpine_movhlps(mode);
    verify_alpine_paddq(mode);
    verify_alpine_shuffle_shift(mode);
    verify_alpine_movd_extract(mode);
    verify_alpine_movaps_load(mode);
    verify_openssl_movaps_register(mode);
    verify_alpine_xorps(mode);
    verify_openssl_qword_continuation(mode);
    verify_movq_witness(mode);
    verify_pointer_list_witness(mode);
    verify_movdqu_witness(mode);
    verify_memset_witness(mode);
    verify_movdqa_witness(mode);
    verify_movups_load_witness(mode);
    verify_strlen_witness(mode);
    verify_strcmp_witness(mode);
    verify_strcmp_shift_witness(mode);
    verify_pcmpeqb_memory_witness(mode);
    verify_pcmpeqd_witness(mode);
    verify_pcmpeqd_lanes(mode);
    verify_pinned_load_sort(mode);
    verify_pinned_vdso_names(mode);
    verify_pcmpeqb_memory_lanes(mode);
    verify_half_loads_and_shift(mode);
    verify_byte_vector_forms(mode);
    verify_register_forms(mode);
    verify_shuffle_controls(mode);
    verify_memset_paths(mode);
    verify_adjacent_chain(mode);
    verify_memory_transactions(mode);
    verify_controls(mode);
    verify_aligned_simd_memory(mode);
    verify_mmx_prefix_separation(mode);
    verify_pminub_memory_admission(mode);
    verify_mmx_shift_admission(mode);
    verify_refusals(mode);
}
#endif

int main(void) {
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    verify_all(SKR_X64_RUN_REFERENCE);
    puts("SSE startup: physical S15-S26, Alpine and Ubuntu libc/loader blocks, XMM, controls and transactions PASS (USIR)");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_all(SKR_X64_RUN_NATIVE);
        puts("SSE startup: physical S15-S26, Alpine and Ubuntu libc/loader blocks, XMM, controls and transactions PASS (native AArch64)");
    }
#else
    const uint8_t unpack[] = {0x66,0x0f,0x62,0xc8};
    const uint8_t store[] = {0x66,0x0f,0xd6,0x0f};
    const uint8_t pand[] = {0x66,0x0f,0xdb,0xc1};
    const uint8_t unpackq[] = {0x66,0x0f,0x6c,0xc1};
    const uint8_t store128[] = {0x0f,0x11,0x07};
    const uint8_t *forms[] = {physical_movd, unpack, store, physical_movq, pand, physical_movq_gpr,
                              unpackq, store128, physical_movdqu, physical_punpcklbw,
                              physical_punpcklwd, physical_pshufd, physical_movq_extract, physical_movaps,
                              physical_movdqa, physical_movups_load, physical_pxor, physical_pcmpeqb, physical_pmovmskb,
                              physical_movlpd, physical_movhpd, physical_psubb, physical_pslldq,
                              observed_movdqa_register, observed_psrldq, observed_por, physical_pcmpeqb_memory, observed_pcmpeqd, pinned_movhps, alpine_movhlps, related_movlps, alpine_paddq, alpine_shufps, pinned_pslld, pinned_psrld, alpine_movd_extract, alpine_movaps_load, movaps_load_rdx, alpine_xorps, xorps_memory_rdx, alpine_movaps_register, movaps_reverse_register, movaps_w_load, movaps_w_store, pinned_psrlq, pinned_psllq, pinned_orps, orps_memory_rdx, alpine_movdqa_store, movdqa_store_rdx, movdqa_w_store_rdx, ubuntu_shufpd, shufpd_memory_rdx, shufpd_memory_rip};
    const size_t sizes[] = {sizeof physical_movd, sizeof unpack, sizeof store, sizeof physical_movq, sizeof pand,
                            sizeof physical_movq_gpr, sizeof unpackq, sizeof store128, sizeof physical_movdqu,
                            sizeof physical_punpcklbw, sizeof physical_punpcklwd, sizeof physical_pshufd,
                            sizeof physical_movq_extract, sizeof physical_movaps, sizeof physical_movdqa,
                            sizeof physical_movups_load, sizeof physical_pxor,
                            sizeof physical_pcmpeqb, sizeof physical_pmovmskb,
                            sizeof physical_movlpd, sizeof physical_movhpd, sizeof physical_psubb, sizeof physical_pslldq,
                            sizeof observed_movdqa_register, sizeof observed_psrldq, sizeof observed_por, sizeof physical_pcmpeqb_memory, sizeof observed_pcmpeqd, sizeof pinned_movhps, sizeof alpine_movhlps, sizeof related_movlps, sizeof alpine_paddq, sizeof alpine_shufps, sizeof pinned_pslld, sizeof pinned_psrld, sizeof alpine_movd_extract, sizeof alpine_movaps_load, sizeof movaps_load_rdx, sizeof alpine_xorps, sizeof xorps_memory_rdx, sizeof alpine_movaps_register, sizeof movaps_reverse_register, sizeof movaps_w_load, sizeof movaps_w_store, sizeof pinned_psrlq, sizeof pinned_psllq, sizeof pinned_orps, sizeof orps_memory_rdx, sizeof alpine_movdqa_store, sizeof movdqa_store_rdx, sizeof movdqa_w_store_rdx, sizeof ubuntu_shufpd, sizeof shufpd_memory_rdx, sizeof shufpd_memory_rip};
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
