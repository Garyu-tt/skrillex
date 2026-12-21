/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Native AMD64 Linux oracle. Only local scratch data and executable .text. */
#define _GNU_SOURCE
#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#if !defined(__x86_64__) || !defined(__LP64__) || !defined(__linux__)
#error Linux AMD64 LP64 required
#endif

enum { DX, CX, R10, R9, R12, AX, NREG };
enum { CF = 1, OF = 1 << 11, MASK = CF | OF };
typedef struct {
    uint64_t before[NREG], seed, incoming, after[NREG], outgoing;
} Frame;
_Static_assert(offsetof(Frame, seed) == 48 && offsetof(Frame, incoming) == 56 &&
               offsetof(Frame, after) == 64 && offsetof(Frame, outgoing) == 112, "frame");

/* SysV ABI. R12 is callee-saved. Doubling a 32-bit seed sets the four
 * independent input CF/OF combinations without changing the operands. */
#define STUB(name, bytes) \
    extern void run_##name(Frame *); \
    extern const unsigned char code_##name[], stop_##name[]; \
    __asm__(".pushsection .text\n.p2align 4\n" \
            ".globl run_" #name ", code_" #name ", stop_" #name "\n" \
            ".hidden run_" #name ", code_" #name ", stop_" #name "\n" \
            ".type run_" #name ",@function\nrun_" #name ":\n" \
            "endbr64\npushq %r12\n" \
            "movq 0(%rdi),%rdx\nmovq 8(%rdi),%rcx\n" \
            "movq 16(%rdi),%r10\nmovq 24(%rdi),%r9\n" \
            "movq 32(%rdi),%r12\nmovq 40(%rdi),%rax\n" \
            "movl 48(%rdi),%r11d\naddl %r11d,%r11d\n" \
            "pushfq\npopq 56(%rdi)\n" \
            "code_" #name ":\n.byte " bytes "\nstop_" #name ":\n" \
            "pushfq\npopq 112(%rdi)\n" \
            "movq %rdx,64(%rdi)\nmovq %rcx,72(%rdi)\n" \
            "movq %r10,80(%rdi)\nmovq %r9,88(%rdi)\n" \
            "movq %r12,96(%rdi)\nmovq %rax,104(%rdi)\n" \
            "popq %r12\nret\n.size run_" #name ",.-run_" #name "\n.popsection\n")

STUB(g09,       "0x66,0x41,0x0f,0xaf,0x14,0x04");
STUB(mem_rxb,   "0x66,0x47,0x0f,0xaf,0x14,0x0c");
STUB(dx_cx,     "0x66,0x0f,0xaf,0xd1");
STUB(dx_r9,     "0x66,0x41,0x0f,0xaf,0xd1");
STUB(r10_cx,    "0x66,0x44,0x0f,0xaf,0xd1");
STUB(r10_r9,    "0x66,0x45,0x0f,0xaf,0xd1");
STUB(dx_dx,     "0x66,0x0f,0xaf,0xd2");
STUB(r10_r10,   "0x66,0x45,0x0f,0xaf,0xd2");

typedef struct {
    const char *name;
    void (*run)(Frame *);
    const unsigned char *code, *stop;
    unsigned dst, src, memory;
} Form;
#define FORM(n,d,s,m) {#n, run_##n, code_##n, stop_##n, d, s, m}
static const Form forms[] = {
    FORM(g09, DX, AX, 1), FORM(mem_rxb, R10, R9, 1),
    FORM(dx_cx, DX, CX, 0), FORM(dx_r9, DX, R9, 0),
    FORM(r10_cx, R10, CX, 0), FORM(r10_r9, R10, R9, 0),
    FORM(dx_dx, DX, DX, 0), FORM(r10_r10, R10, R10, 0)
};
#define LEN(a) (sizeof(a) / sizeof((a)[0]))
static const unsigned regnum[NREG] = {2,1,10,9,12,0};
static const uint8_t exact[] = {0x66,0x41,0x0f,0xaf,0x14,0x04};

static void check(int ok, const char *what) {
    if (!ok) { fprintf(stderr, "FAIL %s\n", what); exit(1); }
}
static void verify_code(const Form *f) {
    unsigned d=regnum[f->dst], s=regnum[f->src];
    unsigned rex=((d >> 3) << 2) | (f->memory ? (s >> 3)*2+1 : s >> 3);
    uint8_t code[6]={0x66};
    size_t n=1;
    if (rex) code[n++]=(uint8_t)(0x40 | rex); /* W clear */
    code[n++]=0x0f;
    code[n++]=0xaf;
    code[n++]=(uint8_t)(((d & 7) << 3) | (f->memory ? 4 : 0xc0 | (s & 7)));
    if (f->memory) code[n++]=(uint8_t)(((s & 7) << 3) | (regnum[R12] & 7));
    check((uintptr_t)f->stop-(uintptr_t)f->code==n && !memcmp(code,f->code,n),f->name);
    if (f==forms) check(n==sizeof exact && !memcmp(exact,f->code,n),"G09 witness");
}
static uint64_t prng(void) {
    static uint64_t x=UINT64_C(0x71b904e2d951f3c7);
    x^=x<<13; x^=x>>7; x^=x<<17;
    return x;
}
static int32_t sx(uint16_t x) {
    return (int32_t)x - ((x & 0x8000) ? 65536 : 0);
}
static uint64_t put16(uint64_t old, uint16_t value) {
    return (old & ~UINT64_C(0xffff)) | value;
}
typedef struct { uint64_t total, overflow; } Counts;
static Counts counts[LEN(forms)];
static uint64_t seeded[4];

static void pair(uint16_t x, uint16_t y, uint8_t *addr, int memory_only) {
    static const unsigned incoming[] = {0,OF,MASK,CF};
    uint8_t lo=addr[0], hi=addr[1];
    addr[0]=(uint8_t)y;
    addr[1]=(uint8_t)(y >> 8);
    for (size_t i=0; i<LEN(forms); ++i) {
        const Form *f=&forms[i];
        if (memory_only && !f->memory) continue;
        Frame a={0};
        for (unsigned j=0; j<NREG; ++j) a.before[j]=prng();
        a.before[f->dst]=put16(a.before[f->dst] | UINT64_C(0x8000000000000000),x);
        if (f->memory) {
            uint64_t index=(prng() & 63)-32; /* both signs, modulo 2^64 */
            a.before[f->src]=index;
            a.before[R12]=(uintptr_t)addr-index;
        } else if (f->dst!=f->src) a.before[f->src]=put16(a.before[f->src],y);

        /* The signed 16 by 16 product fits int32_t, including (-32768)^2. */
        int32_t product=sx(x)*sx(f->dst==f->src ? x : y);
        int overflow=product<INT16_MIN || product>INT16_MAX;
        uint64_t expected[NREG];
        memcpy(expected,a.before,sizeof expected);
        expected[f->dst]=put16(expected[f->dst],(uint16_t)product);
        for (unsigned j=0; j<4; ++j) {
            a.seed=(uint64_t)j << 30;
            f->run(&a);
            if ((a.incoming & MASK)!=incoming[j] ||
                (a.outgoing & MASK)!=(overflow ? MASK : 0) ||
                memcmp(a.after,expected,sizeof expected) ||
                addr[0]!=(uint8_t)y || addr[1]!=(uint8_t)(y >> 8)) {
                fprintf(stderr,"FAIL form=%s x=%u y=%u seed=%u\n",f->name,
                        (unsigned)x,(unsigned)y,j);
                exit(1);
            }
            ++seeded[j]; ++counts[i].total; counts[i].overflow+=(unsigned)overflow;
        }
    }
    addr[0]=lo; addr[1]=hi;
}

int main(void) {
    const int edge[]={-32768,-32767,-16385,-16384,-257,-182,-181,-3,-2,-1,
                       0,1,2,3,181,182,256,16383,16384,32767};
    for (size_t i=0; i<LEN(forms); ++i) verify_code(&forms[i]);
    check(sysconf(_SC_PAGESIZE)==4096,"4 KiB pages");
    enum { PAGE=4096, LOCATIONS=18 };
    uint8_t *map=mmap(NULL,4*PAGE,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    check(map!=MAP_FAILED,"scratch mapping");
    uint8_t *ram=map+PAGE;
    check(!mprotect(ram,2*PAGE,PROT_READ|PROT_WRITE),"scratch access");
    memset(ram,0xa5,2*PAGE);
    size_t loc[LOCATIONS];
    for (size_t k=0; k<16; ++k) loc[k]=k;
    loc[16]=PAGE-1;
    loc[17]=2*PAGE-2;
    for (size_t i=0; i<LEN(edge); ++i)
        for (size_t j=0; j<LEN(edge); ++j)
            for (size_t k=0; k<LOCATIONS; ++k)
                pair((uint16_t)edge[i],(uint16_t)edge[j],ram+loc[k],k!=0);
    for (unsigned i=0; i<65536; ++i) {
        /* Odd multiplication and XOR-shift are bijective on these bit vectors. */
        uint16_t y=(uint16_t)(i*40503u+17u);
        y^=(uint16_t)(y >> 7);
        pair((uint16_t)i,y,ram+loc[i%LOCATIONS],0);
    }
    for (unsigned i=0; i<65536; ++i) {
        uint16_t x=(uint16_t)prng();
        uint16_t y=(uint16_t)prng();
        pair(x,y,ram+loc[i%LOCATIONS],0);
    }
    for (size_t k=0; k<2*PAGE; ++k) check(ram[k]==0xa5,"changed scratch data");
    check(!munmap(map,4*PAGE),"unmap");

    uint64_t total=0, over=0, alias=0, mem=0;
    for (size_t i=0; i<LEN(forms); ++i) {
        uint64_t n=4*(131072+LEN(edge)*LEN(edge)*(forms[i].memory ? LOCATIONS : 1));
        check(counts[i].total==n && counts[i].overflow && counts[i].overflow<n,forms[i].name);
        total+=n; over+=counts[i].overflow;
        if (forms[i].memory) mem+=n;
        if (forms[i].dst==forms[i].src) alias+=n;
    }
    for (unsigned j=0; j<4; ++j) check(seeded[j]==total/4,"flag distribution");
    printf("imul16 AMD64 PASS forms=%zu total=%" PRIu64 " memory=%" PRIu64
           " reg=%" PRIu64 " alias=%" PRIu64 " overflow=%" PRIu64 " fit=%" PRIu64 "\n",
           LEN(forms),total,mem,total-mem,alias,over,total-over);
    printf("G09 bytes=66410faf1404 cases=%" PRIu64 " overflow=%" PRIu64
           " fit=%" PRIu64 " alignments=16 cross_page=1 guarded_end=1 flag_pairs=4\n",
           counts[0].total,counts[0].overflow,counts[0].total-counts[0].overflow);
    return 0;
}
