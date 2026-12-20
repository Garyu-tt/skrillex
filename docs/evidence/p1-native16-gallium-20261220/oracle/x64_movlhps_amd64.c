/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Native Linux x86-64 register-form oracle for legacy MOVLHPS and MOVHLPS.
 * Every case is a static text stub. No code generation, guest or Mesa calls. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if !defined(__linux__) || !defined(__x86_64__) || defined(__ILP32__)
#error "Run on Linux x86-64 LP64"
#endif

typedef struct {
    uint64_t reg[16][2];             /* [low 64, high 64] */
    uint32_t mxcsr, seed;
    uint64_t before, after;
} State;
_Static_assert(offsetof(State, mxcsr) == 256 && offsetof(State, seed) == 260 &&
               offsetof(State, before) == 264 && offsetof(State, after) == 272, "asm layout");

enum { STUBS = 2*3*2*17*64 };
extern const unsigned char half_code[STUBS][16];
extern void half_run(const unsigned char *, const State *, State *);

/* ENDBR64, optional segment, optional 67, optional REX, opcode, ModRM, RET.
 * Mod = 3 throughout. Segment prefixes cannot select a memory operand here. */
__asm__(
".pushsection .text\n"
".balign 16\n"
".globl half_code\n.hidden half_code\n.type half_code,@object\nhalf_code:\n"
".irp op,0x16,0x12\n"
".irp seg,0,0x64,0x65\n"
".irp addr,0,0x67\n"
".irp rex,0,0x40,0x41,0x42,0x43,0x44,0x45,0x46,0x47,"
           "0x48,0x49,0x4a,0x4b,0x4c,0x4d,0x4e,0x4f\n"
".set .Lmod,0xc0\n"
".rept 64\n"
".byte 0xf3,0x0f,0x1e,0xfa\n"
".if \\seg\n.byte \\seg\n.endif\n"
".if \\addr\n.byte \\addr\n.endif\n"
".if \\rex\n.byte \\rex\n.endif\n"
".byte 0x0f,\\op,.Lmod,0xc3\n"
".set .Lmod,.Lmod+1\n"
".balign 16,0x90\n"
".endr\n.endr\n.endr\n.endr\n.endr\n"
".size half_code,.-half_code\n"

/* SysV AMD64. No compiler-generated code between loading and sampling XMM.
 * Neither CALL/RET nor ENDBR64 changes arithmetic flags. Restore caller MXCSR. */
".globl half_run\n.hidden half_run\n.type half_run,@function\nhalf_run:\n"
"endbr64\n"
"subq $8,%rsp\n"
"stmxcsr (%rsp)\n"
"ldmxcsr 256(%rsi)\n"
".irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n"
"movdqu 16*\\n(%rsi),%xmm\\n\n.endr\n"
"movl 260(%rsi),%eax\n"
"addl $1,%eax\n"
"pushfq\npopq 264(%rdx)\n"
"call *%rdi\n"
"pushfq\npopq 272(%rdx)\n"
"stmxcsr 256(%rdx)\n"
".irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n"
"movdqu %xmm\\n,16*\\n(%rdx)\n.endr\n"
"ldmxcsr (%rsp)\n"
"addq $8,%rsp\nret\n"
".size half_run,.-half_run\n.popsection\n");

static uint32_t read_mxcsr(void)
{
    uint32_t v;
    __asm__ volatile ("stmxcsr %0" : "=m"(v));
    return v;
}

static const struct {
    uint64_t low, high, stride;
    uint32_t mxcsr, seed, flags;
} patterns[] = {
    {0x0706050403020100, 0x0f0e0d0c0b0a0908, 0x1010101010101010, 0x1f80, 0, 0},
    {0x7f80000180000000, 0x000000017fc00000, 0x0000000100000001, 0x3f81, 2, 4},
    {0, UINT64_MAX, 0x0101010101010101, 0x5faa, UINT32_MAX, 0x55},
    {0xaaaaaaaa55555555, 0x55555555aaaaaaaa, 0x0011223344556677, 0x7fbf, 0x7fffffff, 0x894},
};

int main(void)
{
    const unsigned char segment[] = {0, 0x64, 0x65};
    unsigned char seen[STUBS] = {0};
    unsigned count[2] = {0}, alias[2] = {0}, exact[2] = {0};
    const uint32_t original = read_mxcsr();
    for (unsigned hl = 0; hl < 2; hl++)
    for (unsigned d = 0; d < 16; d++)
    for (unsigned s = 0; s < 16; s++)
    for (unsigned seg = 0; seg < 3; seg++)
    for (unsigned a = 0; a < 2; a++)
    for (unsigned wx = 0; wx < 5; wx++) {
        /* wx=4 adds the no-REX encoding wherever both registers permit it. */
        if (wx == 4 && (d >= 8 || s >= 8)) continue;
        unsigned rex = wx == 4 ? 0 : 0x40 | ((wx & 2) << 2) | ((d >> 3) << 2) |
                                     ((wx & 1) << 1) | (s >> 3);
        unsigned pair = ((d & 7) << 3) | (s & 7);
        unsigned index = (((hl*3 + seg)*2 + a)*17 + (rex ? rex-0x3f : 0))*64 + pair;
        if (index >= STUBS || seen[index]++) return 2;
        unsigned char want[16] = {0xf3,0x0f,0x1e,0xfa};
        unsigned n = 4;
        if (seg) want[n++] = segment[seg];
        if (a) want[n++] = 0x67;
        if (rex) want[n++] = (unsigned char)rex;
        want[n++] = 0x0f;
        want[n++] = hl ? 0x12 : 0x16;
        want[n++] = (unsigned char)(0xc0 | pair);
        want[n++] = 0xc3;
        if (memcmp(half_code[index], want, n)) return 2;
        for (size_t p = 0; p < sizeof patterns / sizeof *patterns; ++p) {
            State in = {0}, out = {0};
            in.mxcsr = patterns[p].mxcsr;
            in.seed = patterns[p].seed;
            for (unsigned i = 0; i < 16; ++i) {
                uint64_t delta = patterns[p].stride*i;
                in.reg[i][0] = patterns[p].low ^ delta;
                in.reg[i][1] = patterns[p].high ^ delta;
            }
            State expected = in;
            expected.reg[d][hl ? 0 : 1] = in.reg[s][hl ? 1 : 0];
            half_run(half_code[index], &in, &out);
            if (memcmp(out.reg, expected.reg, sizeof out.reg) ||
                out.mxcsr != in.mxcsr || read_mxcsr() != original ||
                (out.before & 0x8d5) != patterns[p].flags || out.before != out.after) {
                fprintf(stderr, "mismatch hl=%u d=%u s=%u seg=%u addr=%u rex=%02x pattern=%zu\n",
                        hl,d,s,seg,a,rex,p);
                return 1;
            }
            ++count[hl];
            alias[hl] += d == s;
            exact[hl] += n == 8 && d == 0 && s == 2;
        }
    }
    for (unsigned i = 0; i < STUBS; ++i) if (seen[i] != 1) return 2;
    for (unsigned i = 0; i < 2; ++i)
        if (count[i] != 26112 || alias[i] != 1728 || exact[i] != 4) return 2;
    printf("Legacy XMM register halves AMD64 PASS movlhps=%u movhlps=%u "
           "alias_each=%u exact_each=%u stubs=%u\n", count[0],count[1],alias[0],exact[0],STUBS);
    return 0;
}
