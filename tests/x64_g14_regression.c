/* SPDX-License-Identifier: GPL-3.0-or-later */
/* G14: decoder gaps found by scanning the unchanged Ubuntu client and Xorg/Mesa
 * closures after the G13 stop (neg qword [rdx+0x28] in libfreetype.so.6.20.1).
 * Expected values come from real x86-64 hardware: x64_g14_oracle.c. */
#define main original_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main
#include "x64_g14_cases.h"
#include "x64_g14_vectors.h"

#define OPERAND_VA (DATA_VA + 0x100)

static void load(Fixture *f, SkrX64SystemState *s, const G14State *in) {
    s->registers[0] = in->rax;
    s->registers[1] = in->rcx;
    s->registers[2] = in->rdx;
    s->registers[3] = OPERAND_VA;
    s->registers[8] = in->r8;
    s->rflags = (s->rflags & ~UINT64_C(0x8d5)) | (in->rflags & 0x8d5);
    for (unsigned m = 0; m < 2; ++m) {
        put64(s->x87.physical_registers[m], in->mm[m]);
        s->x87.physical_registers[m][8] = 0xff;
        s->x87.physical_registers[m][9] = 0x3f;
        put64(s->fx.xmm[0] + 8 * m, in->xmm[m]);
        put64(f->data + 0x100 + 8 * m, in->mem[m]);
    }
}

static unsigned long native_cases;

static unsigned check_forms(SkrX64RunMode mode) {
    unsigned failures = 0;
    for (size_t n = 0; n < G14_FORMS; ++n) {
        const G14Form *form = &g14_forms[n];
        for (unsigned i = 0; i < G14_INPUTS; ++i) {
            const G14State in = g14_input(i);
            Fixture f;
            init(&f);
            SkrX64SystemState s = initial();
            load(&f, &s, &in);
            const SkrX64SystemState before = s;
            SkrX64RunResult r = {0};
            const SkrX64RunStatus status = run(&f, &s, form->bytes, form->n, 0, mode, &r);
            native_cases += r.native_blocks == 1;
            G14State out = {.rax = s.registers[0], .rcx = s.registers[1], .rdx = s.registers[2],
                            .r8 = s.registers[8], .rflags = s.rflags};
            for (unsigned m = 0; m < 2; ++m) {
                out.mm[m] = get64(s.x87.physical_registers[m]);
                out.xmm[m] = get64(s.fx.xmm[0] + 8 * m);
                out.mem[m] = get64(f.data + 0x100 + 8 * m);
            }
            const uint64_t defined = g14_defined(form, &in);
            int bad = status != SKR_X64_RUN_BUDGET_EXHAUSTED || r.instructions != 1 ||
                      s.rip != WITNESS_PC + form->n ||
                      g14_hash(&out, defined) != g14_expected[n][i];
            /* Nothing outside the tracked state may move. */
            for (unsigned reg = 3; reg < 16; ++reg)
                if (reg != 8 && s.registers[reg] != before.registers[reg]) bad |= 2;
            if ((s.rflags ^ before.rflags) & ~UINT64_C(0x8d5)) bad |= 4;
            if (memcmp(s.fx.xmm + 1, before.fx.xmm + 1, sizeof s.fx.xmm - 16)) bad |= 8;
            if (form->kind == G14_MMX) {
                if (s.x87.tag != 0 || (s.x87.status & 0x3800u)) bad |= 16;
            } else if (memcmp(&s.x87, &before.x87, sizeof s.x87)) {
                bad |= 32;
            }
            if (bad) {
                if (failures++ < 12)
                    fprintf(stderr, "G14 form %zu (%02x %02x %02x %02x) input %u mode %d: bad=%d "
                            "status=%s rax=%" PRIx64 " rdx=%" PRIx64 " r8=%" PRIx64 " flags=%" PRIx64
                            " mm=%" PRIx64 ",%" PRIx64 " mem=%" PRIx64 "\n",
                            n, form->bytes[0], form->bytes[1], form->bytes[2], form->bytes[3], i,
                            (int)mode, bad, skr_x64_run_status_name(status), out.rax, out.rdx, out.r8,
                            out.rflags & defined, out.mm[0], out.mm[1], out.mem[0]);
                break; /* one report per form */
            }
        }
    }
    return failures;
}

/* A write to a read-only page must fault before any guest state changes. */
static void check_write_faults(SkrX64RunMode mode) {
    static const struct { uint8_t bytes[5]; unsigned n; } writes[] = {
        {{0xf6,0x1b}, 2}, {{0x48,0xf7,0x1b}, 3}, {{0x48,0xf7,0x13}, 3}, {{0x66,0xc1,0x03,0x08}, 4},
        {{0x48,0xd3,0x0b}, 3}, {{0xf0,0x66,0x0f,0xb1,0x13}, 5}, {{0x0f,0x2b,0x03}, 3}};
    for (size_t n = 0; n < sizeof writes / sizeof writes[0]; ++n) {
        Fixture f;
        init(&f);
        SkrX64SystemState s = initial();
        s.registers[3] = CODE_VA + 0x800;
        s.registers[1] = 3;
        const SkrX64SystemState before = s;
        SkrX64RunResult r = {0};
        const SkrX64RunStatus status =
            run(&f, &s, writes[n].bytes, writes[n].n, 0, mode, &r);
        assert(status != SKR_X64_RUN_BUDGET_EXHAUSTED && !r.instructions);
        assert(s.rip == before.rip && s.rflags == before.rflags);
        assert(!memcmp(s.registers, before.registers, sizeof s.registers));
        for (unsigned b = 0; b < 16; ++b) assert(f.code[0x800 + b] == 0x90);
    }
}

/* PREFETCH is a hint: an unmapped address must not fault. */
static void check_prefetch_unmapped(SkrX64RunMode mode) {
    for (unsigned hint = 0; hint < 4; ++hint) {
        const uint8_t code[] = {0x0f, 0x18, (uint8_t)(0x03 | (hint << 3))};
        Fixture f;
        init(&f);
        SkrX64SystemState s = initial();
        s.registers[3] = UINT64_C(0xdead0000);
        const SkrX64SystemState before = s;
        SkrX64RunResult r = {0};
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(s.rip == WITNESS_PC + sizeof code);
        assert(!memcmp(s.registers, before.registers, sizeof s.registers));
        assert(s.rflags == before.rflags);
    }
}

static void check_jrcxz(SkrX64RunMode mode) {
    static const uint64_t values[] = {0, 1, UINT64_C(0x100000000), UINT64_MAX};
    static const uint8_t displacements[] = {0x00, 0x05, 0x7f, 0xfe, 0xc0};
    for (size_t v = 0; v < sizeof values / sizeof values[0]; ++v)
        for (size_t d = 0; d < sizeof displacements; ++d) {
            const uint8_t code[] = {0xe3, displacements[d]};
            Fixture f;
            init(&f);
            SkrX64SystemState s = initial();
            s.registers[1] = values[v];
            const SkrX64SystemState before = s;
            SkrX64RunResult r = {0};
            assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            const uint64_t taken = values[v] ? 0 : (uint64_t)(int64_t)(int8_t)displacements[d];
            assert(s.rip == WITNESS_PC + 2 + taken);
            assert(!memcmp(s.registers, before.registers, sizeof s.registers));
            assert(s.rflags == before.rflags);
        }
}

/* Still outside the subset: LOCK on forms that G14 did not add. */
static void check_rejected(SkrX64RunMode mode) {
    static const struct { uint8_t bytes[5]; unsigned n; } rejected[] = {
        {{0xf0,0x0f,0xd7,0xc1}, 4}, {{0xf0,0x0f,0x70,0xc1,0x00}, 5}, {{0xf0,0x0f,0x2b,0x03}, 4},
        {{0xf0,0x0f,0x18,0x03}, 4}, {{0xf0,0xe3,0x00}, 3}, {{0xf0,0x66,0x6b,0xc2,0x02}, 5},
        {{0x0f,0x2b,0x43,0x08}, 4}}; /* misaligned MOVNTPS is #GP */
    for (size_t n = 0; n < sizeof rejected / sizeof rejected[0]; ++n) {
        Fixture f;
        init(&f);
        SkrX64SystemState s = initial();
        s.registers[3] = OPERAND_VA;
        const SkrX64SystemState before = s;
        SkrX64RunResult r = {0};
        const SkrX64RunStatus status =
            run(&f, &s, rejected[n].bytes, rejected[n].n, 0, mode, &r);
        if (status == SKR_X64_RUN_BUDGET_EXHAUSTED)
            fprintf(stderr, "LOCK form %zu was executed in mode %d\n", n, (int)mode);
        assert(status != SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(!memcmp(s.registers, before.registers, sizeof s.registers));
    }
}

int main(void) {
    const SkrX64RunMode modes[] = {SKR_X64_RUN_REFERENCE, SKR_X64_RUN_NATIVE};
    unsigned failures = 0;
    for (unsigned m = 0; m < 2; ++m) {
#ifndef __aarch64__
        if (modes[m] == SKR_X64_RUN_NATIVE) continue;
#endif
        failures += check_forms(modes[m]);
        check_write_faults(modes[m]);
        check_prefetch_unmapped(modes[m]);
        check_jrcxz(modes[m]);
        check_rejected(modes[m]);
    }
    if (failures) {
        fprintf(stderr, "G14: %u failing form/mode pairs\n", failures);
        return 1;
    }
    printf("x64_g14_regression: ok (%zu forms x %u inputs, native blocks %lu)\n",
           G14_FORMS, G14_INPUTS, native_cases);
    return 0;
}
