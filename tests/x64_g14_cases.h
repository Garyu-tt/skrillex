/* SPDX-License-Identifier: GPL-3.0-or-later */
/* G14 forms: shared by the x86-64 hardware oracle and the translator test.
 * Memory operands always use [rbx] or [rbx+8]. */
#ifndef X64_G14_CASES_H
#define X64_G14_CASES_H
#include <stddef.h>
#include <stdint.h>

enum { G14_NONE, G14_NEG, G14_ROTATE_CL, G14_ROTATE_IMM, G14_ROTATE_ONE, G14_IMUL,
       G14_CMPXCHG, G14_MMX };

typedef struct G14Form {
    uint8_t bytes[8];
    uint8_t n, kind, width, imm; /* width in bytes of the integer operand */
} G14Form;

#define F1(k,w,i,...) {{__VA_ARGS__}, (uint8_t)sizeof((uint8_t[]){__VA_ARGS__}), k, w, i}
/* rol (modrm 03/c2) and ror (modrm 0b/ca) with one immediate count. */
#define RI(i) \
    F1(G14_ROTATE_IMM,1,i, 0xc0,0x03,i), F1(G14_ROTATE_IMM,1,i, 0xc0,0x0b,i), \
    F1(G14_ROTATE_IMM,2,i, 0x66,0xc1,0x03,i), F1(G14_ROTATE_IMM,2,i, 0x66,0xc1,0x0b,i), \
    F1(G14_ROTATE_IMM,4,i, 0xc1,0x03,i), F1(G14_ROTATE_IMM,4,i, 0xc1,0x0b,i), \
    F1(G14_ROTATE_IMM,8,i, 0x48,0xc1,0x03,i), F1(G14_ROTATE_IMM,8,i, 0x48,0xc1,0x0b,i)

static const G14Form g14_forms[] = {
    /* neg */
    F1(G14_NEG,1,0, 0xf6,0x1b), F1(G14_NEG,2,0, 0x66,0xf7,0x1b), F1(G14_NEG,4,0, 0xf7,0x1b),
    F1(G14_NEG,8,0, 0x48,0xf7,0x1b), F1(G14_NEG,8,0, 0x48,0xf7,0x5b,0x08),
    F1(G14_NEG,1,0, 0xf6,0xda), F1(G14_NEG,2,0, 0x66,0xf7,0xda),
    /* not */
    F1(G14_NONE,1,0, 0xf6,0x13), F1(G14_NONE,2,0, 0x66,0xf7,0x13), F1(G14_NONE,4,0, 0xf7,0x13),
    F1(G14_NONE,8,0, 0x48,0xf7,0x13), F1(G14_NONE,1,0, 0xf6,0xd0), F1(G14_NONE,1,0, 0xf6,0xd4),
    F1(G14_NONE,1,0, 0x41,0xf6,0xd0), F1(G14_NONE,2,0, 0x66,0xf7,0xd0),
    F1(G14_NONE,2,0, 0x66,0x41,0xf7,0xd0),
    /* rotate memory */
    RI(0x00), RI(0x01), RI(0x07), RI(0x08), RI(0x10), RI(0x11), RI(0x1f), RI(0x20), RI(0x3f),
    RI(0x41),
    F1(G14_ROTATE_ONE,1,0, 0xd0,0x03), F1(G14_ROTATE_ONE,1,0, 0xd0,0x0b),
    F1(G14_ROTATE_ONE,2,0, 0x66,0xd1,0x03), F1(G14_ROTATE_ONE,2,0, 0x66,0xd1,0x0b),
    F1(G14_ROTATE_ONE,4,0, 0xd1,0x03), F1(G14_ROTATE_ONE,8,0, 0x48,0xd1,0x0b),
    F1(G14_ROTATE_CL,1,0, 0xd2,0x03), F1(G14_ROTATE_CL,1,0, 0xd2,0x0b),
    F1(G14_ROTATE_CL,2,0, 0x66,0xd3,0x03), F1(G14_ROTATE_CL,2,0, 0x66,0xd3,0x0b),
    F1(G14_ROTATE_CL,4,0, 0xd3,0x03), F1(G14_ROTATE_CL,4,0, 0xd3,0x0b),
    F1(G14_ROTATE_CL,8,0, 0x48,0xd3,0x03), F1(G14_ROTATE_CL,8,0, 0x48,0xd3,0x0b),
    F1(G14_ROTATE_CL,2,0, 0x66,0xd3,0xc2), F1(G14_ROTATE_CL,2,0, 0x66,0xd3,0xca),
    /* 66 with REX.W: the operand stays 64-bit. */
    F1(G14_ROTATE_CL,8,0, 0x66,0x48,0xd3,0xca), F1(G14_ROTATE_CL,8,0, 0x66,0x48,0xd3,0x0b),
    F1(G14_ROTATE_IMM,8,0x21, 0x66,0x48,0xc1,0x03,0x21), F1(G14_NEG,8,0, 0x66,0x48,0xf7,0x1b),
    /* imul r16, r/m16, imm */
    F1(G14_IMUL,2,0, 0x66,0x6b,0xc2,0x02), F1(G14_IMUL,2,0, 0x66,0x6b,0xc2,0xfd),
    F1(G14_IMUL,2,0, 0x66,0x69,0xc2,0x03,0x00), F1(G14_IMUL,2,0, 0x66,0x69,0xc2,0x34,0x92),
    F1(G14_IMUL,2,0, 0x66,0x6b,0x03,0x7f), F1(G14_IMUL,2,0, 0x66,0x69,0x03,0x00,0x80),
    F1(G14_IMUL,2,0, 0x66,0x44,0x6b,0xc2,0x05),
    /* lock cmpxchg m16 */
    F1(G14_CMPXCHG,2,0, 0xf0,0x66,0x0f,0xb1,0x13), F1(G14_CMPXCHG,2,0, 0x66,0xf0,0x0f,0xb1,0x13),
    /* prefetch */
    F1(G14_NONE,1,0, 0x0f,0x18,0x03), F1(G14_NONE,1,0, 0x0f,0x18,0x0b),
    F1(G14_NONE,1,0, 0x0f,0x18,0x13), F1(G14_NONE,1,0, 0x0f,0x18,0x1b),
    /* movntps [rbx], xmm0 */
    F1(G14_NONE,1,0, 0x0f,0x2b,0x03),
    /* MMX */
    F1(G14_MMX,8,0, 0x0f,0x70,0xc1,0x00), F1(G14_MMX,8,0, 0x0f,0x70,0xc1,0x1b),
    F1(G14_MMX,8,0, 0x0f,0x70,0xc1,0x4e), F1(G14_MMX,8,0, 0x0f,0x70,0xc1,0xe4),
    F1(G14_MMX,8,0, 0x0f,0x70,0xc1,0xff), F1(G14_MMX,8,0, 0x0f,0x70,0xc0,0x93),
    F1(G14_MMX,8,0, 0x0f,0x70,0x03,0x72), F1(G14_MMX,8,0, 0x0f,0x70,0x4b,0x08,0x2d),
    F1(G14_MMX,8,0, 0x0f,0xe4,0xc1), F1(G14_MMX,8,0, 0x0f,0xe4,0x03),
    F1(G14_MMX,8,0, 0x0f,0xd7,0xc1), F1(G14_MMX,8,0, 0x0f,0xd7,0xd0),
    F1(G14_MMX,8,0, 0x44,0x0f,0xd7,0xc1),
    F1(G14_MMX,8,0, 0xf3,0x0f,0xd6,0xc1), F1(G14_MMX,8,0, 0xf2,0x0f,0xd6,0xc0),
};
#define G14_FORMS (sizeof g14_forms / sizeof g14_forms[0])

typedef struct G14State {
    uint64_t rax, rcx, rdx, r8, rflags, mm[2], xmm[2], mem[2];
} G14State;

#define G14_INPUTS 24u
static inline uint64_t g14_mix(uint64_t x) {
    x += UINT64_C(0x9e3779b97f4a7c15);
    x = (x ^ (x >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    x = (x ^ (x >> 27)) * UINT64_C(0x94d049bb133111eb);
    return x ^ (x >> 31);
}
static inline G14State g14_input(unsigned i) {
    static const uint8_t counts[G14_INPUTS] = {0,1,2,7,8,9,15,16,17,31,32,33,63,64,65,96,
                                              128,255,1,1,8,16,32,4};
    static const uint64_t edges[8] = {0, 1, UINT64_MAX, UINT64_C(0x8000000000000000),
        UINT64_C(0x8080808080808080), UINT64_C(0x7fff7fff80008000),
        UINT64_C(0x0000000100000080), UINT64_C(0x0001020304050607)};
    G14State s;
    uint64_t *word = (uint64_t *)&s;
    for (unsigned k = 0; k < sizeof s / 8; ++k)
        word[k] = i < 8 ? edges[(i + k) % 8] : g14_mix((uint64_t)i * 64 + k);
    s.rcx = (s.rcx & ~UINT64_C(0xff)) | counts[i];
    if (i % 3 == 0) s.rax = (s.rax & ~UINT64_C(0xffff)) | (s.mem[0] & 0xffff);
    /* Status flags only; bit 1 is architecturally one. */
    s.rflags = 2u | (g14_mix(i + 1000) & UINT64_C(0x8d5));
    return s;
}

/* Status flags whose value the architecture defines for this case. */
static inline uint64_t g14_defined(const G14Form *f, const G14State *in) {
    const uint64_t status = 0x8d5, of = 0x800;
    if (f->kind == G14_IMUL) return 0x801;
    if (f->kind >= G14_ROTATE_CL && f->kind <= G14_ROTATE_ONE) {
        const unsigned mask = f->width == 8 ? 63u : 31u;
        const unsigned count = (f->kind == G14_ROTATE_CL ? (unsigned)in->rcx :
                                f->kind == G14_ROTATE_IMM ? f->imm : 1u) & mask;
        return count <= 1 ? status : status & ~of;
    }
    return status;
}

static inline uint64_t g14_hash(const G14State *s, uint64_t defined) {
    G14State copy = *s;
    copy.rflags &= defined;
    const uint64_t *word = (const uint64_t *)&copy;
    uint64_t h = 0;
    for (unsigned k = 0; k < sizeof copy / 8; ++k) h = g14_mix(h ^ word[k]);
    return h;
}
#endif
