/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Synthetic interrupt nesting with the canonical earlier CPU + RAM codec. */
#define main prior_test_entry
#include "p1-synthetic-checkpoint-20261220/checkpoint.c"
#undef main

enum {
    IDT_BASE = 0x22000, IDT_LIMIT = 0x24f, IDT_PTR = 0x21000,
    RX = 0x11000, TIMER = 0x12000, TOP = SKR_LINUX_DIRECT16_STACK,
    OUTER = TOP-40, INNER = (OUTER & ~15)-40, WIRE_SIZE = RAM+1236
};
#define WRITE(value, port) 0xb0,(value),0xe6,(port)
static const uint8_t startup[] = {
    0xbb,0,0x10,2,0, 0x0f,0x01,0x1b,     /* EBX=IDT_PTR, LIDT [RBX] */
    WRITE(0x11,0x20), WRITE(0x20,0x21), WRITE(4,0x21), WRITE(1,0x21),
    WRITE(0xee,0x21),                      /* master vectors 20..27, IRQ0 & IRQ4 */
    0xba,0xf9,3,0,0, 0xb0,1, 0xee,        /* COM1 IER.RX */
    0xba,0xfc,3,0,0, 0xb0,8, 0xee,        /* MCR.OUT2 -> IRQ4 */
    0xba,0xf8,3,0,0, 0xb0,'A', 0xee,
    0xfb, 0xbf,0,0,2,0,                   /* STI, EDI=DATA under shadow */
    0xfa, 0xb0,'D', 0xee, 0xf4            /* CLI, final marker, HLT */
};
static const uint8_t rx_handler[] = {
    WRITE(0x10,0x43), WRITE(1,0x40),      /* PIT one-shot, low byte, 1 tick */
    0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,
    0xe6,0x80,                             /* synchronous replay clock update */
    0xfb, 0xbe,0x78,0x56,0x34,0x12,       /* STI, ESI=marker under shadow */
    0xfa, 0xec, 0xee,                      /* CLI, drain and echo RX C */
    WRITE(0x20,0x20), 0x48,0xcf           /* master EOI, IRETQ */
};
static const uint8_t pit_handler[] = {
    0x89,0x37, 0xb0,'B', 0xee,             /* [RDI]=ESI, marker B */
    WRITE(0x20,0x20), 0x48,0xcf           /* master EOI, IRETQ */
};
#undef WRITE

static void prepare(State *s) {
    initial_guest(s); /* same page tables, descriptors and single RX byte C */
    memset(s->ram+ENTRY,0,sizeof program);
    memcpy(s->ram+ENTRY,startup,sizeof startup);
    memcpy(s->ram+RX,rx_handler,sizeof rx_handler);
    memcpy(s->ram+TIMER,pit_handler,sizeof pit_handler);
    store64(s,IDT_PTR,IDT_LIMIT|((uint64_t)IDT_BASE<<16));
    store64(s,IDT_BASE+0x240,UINT64_C(0x00018e0000100000)|(RX&65535));
    store64(s,IDT_BASE+0x200,UINT64_C(0x00018e0000100000)|(TIMER&65535));
}

typedef struct Cut {
    unsigned retired, rip, rsp, flags, shadow, irr, isr, accepted, tx;
    const char *sha;
} Cut;

/* Full one-call images of the stock replay oracle. Two additional pinned
 * chained prefixes are defined in admit(). The halted control is output only. */
static const Cut cuts[] = {
    {22, ENTRY+53, TOP,   514, 1,16, 0,0,1,"a0ffa11ee6499f78361626fc6e357c9f0cf76677a9cc43267fdc501a76aa0173"},
    {37, RX+19,    OUTER, 514, 1, 1,16,1,1,"d885bb12ccc20c3a95a1840fe3bf9771e6d5b774063dfe8eaa909d3da721c7a1"},
    {38, RX+24,    OUTER, 514, 0, 1,16,1,1,"9a7d1c0e3ba89e7764ec32798da0ef0671ab593e8c3b6cd4744314101ff3ec76"},
    {41, TIMER+5,  INNER,   2, 0, 0,17,2,2,"25b805dd0542c9b53745257b5831e18752e021c4800b2d637f96edc1d923d25e"},
    {43, TIMER+9,  INNER,   2, 0, 0,16,2,2,"278b25d977867c138f41d9d99abeed53df96815b426beaa34381c6d7764740a2"},
    {46, RX+26,    OUTER,   2, 0, 0,16,2,2,"a2e1c3b81b1dc63e8e318e824cb3ac87e6d6890f2ff5f845a3b53824181ca821"},
    {49, RX+31,    OUTER,   2, 0, 0, 0,2,3,"2065b449683391b0e9dea053b94bce5312316e96c867ed937ebe05adfcf9921d"},
    {54, ENTRY+63, TOP,     2, 0, 0, 0,2,4,"549f7016f9a4c8c8a92d63f5a9a4e1a95592a67602d49fe0c23940d441932890"}
};
static const Cut *find_cut(unsigned n) {
    for (size_t i=0; i<sizeof cuts/sizeof *cuts; ++i)
        if (cuts[i].retired == n) return cuts+i;
    return NULL;
}
static int frame(const State *s, unsigned where, uint64_t ip, uint64_t sp) {
    const uint64_t words[] = {ip,16,0x202,sp,24};
    for (unsigned j=0; j<40; ++j)
        if (s->ram[where+j] != (uint8_t)(words[j/8] >> (8*(j%8)))) return 0;
    return 1;
}
static int consistent(const State *s, const Cut *c, unsigned calls) {
    const SkrX64Pic8259 *p = &s->d.pic;
    const SkrX64SystemState *a = &s->cpu;
    const unsigned rx = c->retired < 46, done = c->retired == 54;
    uint8_t offered = 0;
    const int pending = skr_x64_pic8259_peek(p,&offered);
    return s->calls == calls && calls && calls <= MAX_CALLS && (done || calls < MAX_CALLS) &&
        s->retired == c->retired && a->tsc == c->retired && s->phase == c->retired%8 &&
        a->rip == c->rip && a->registers[4] == c->rsp && a->rflags == c->flags &&
        a->halted == done && a->interrupt_shadow == c->shadow &&
        a->idtr_loaded && a->idtr_base == IDT_BASE && a->idtr_limit == IDT_LIMIT &&
        p->master.irr == c->irr && p->master.isr == c->isr && p->accepted == c->accepted &&
        p->master.imr == 0xee && p->master.vector_base == 0x20 &&
        !p->slave.irr && !p->slave.isr && !p->elcr && p->line_level == rx*16 &&
        (c->irr ? pending && offered == (c->irr==16 ? 0x24 : 0x20) : !pending) &&
        s->d.pit.expirations == (c->retired >= 37) && !s->d.pit.armed &&
        s->d.uart.rx_ready == rx && s->d.uart.irq_level == rx &&
        s->d.uart.tx_total == c->tx && s->length == c->tx && !memcmp(s->transcript,"ABCD",c->tx) &&
        (!c->accepted || frame(s,OUTER,ENTRY+58,TOP)) &&
        (c->accepted<2 || (frame(s,INNER,RX+24,OUTER) &&
                           !memcmp(s->ram+DATA,"\x78\x56\x34\x12",4)));
}

/* Exercise field checks separately from the outer digest gate. Each
 * deliberate inconsistency must be refused without running guest code. */
static unsigned reject_controls(State *s, const Cut *c, unsigned calls) {
    unsigned count = 0;
#define BAD(x) do { (x)^=1; CHECK(!consistent(s,c,calls)); (x)^=1; ++count; } while (0)
    BAD(s->calls); BAD(s->phase); BAD(s->cpu.rip); BAD(s->cpu.registers[4]);
    BAD(s->cpu.rflags); BAD(s->cpu.interrupt_shadow); BAD(s->cpu.idtr_base);
    BAD(s->d.pic.master.irr); BAD(s->d.pic.master.isr); BAD(s->d.pic.accepted);
    BAD(s->d.pic.line_level); BAD(s->d.uart.irq_level); BAD(s->d.uart.rx_ready);
    BAD(s->d.pit.expirations); BAD(s->transcript[0]);
    if (c->accepted) BAD(s->ram[OUTER]);
    if (c->accepted==2) { BAD(s->ram[INNER+24]); BAD(s->ram[DATA]); }
#undef BAD
    CHECK(consistent(s,c,calls));
    return count;
}

static const Cut *admit(Wire *w, unsigned *calls) {
    w->i = fread(w->p,1,w->n,stdin);
    if (!feof(stdin) || ferror(stdin) || w->i != WIRE_SIZE) return NULL;
    char hash[65]; seal(w,hash);
    *calls = w->p[56];
    const Cut *c = find_cut(w->p[64]);
    if (!c || c->retired==54) return NULL;
    /* Two more exact images for 22 -> 37 -> 41 -> halt. */
    if (*calls==2 && c->retired==37)
        return strcmp(hash,"f0daeb1c781935949484c92fd72fc62836c7163cd59ee0fb38d18321473ff316") ? NULL:c;
    if (*calls==3 && c->retired==41)
        return strcmp(hash,"fd07add2db4f11e723d609acdc05ea9823fdb94137d3e1e1c7b4e08efdd8113c") ? NULL:c;
    return *calls==1 && !strcmp(hash,c->sha) ? c:NULL;
}

int main(int argc, char **argv) {
    CHECK(argc==3);
    const int stock = !strcmp(argv[1],"oracle"), load = !strcmp(argv[1],"resume");
    CHECK(stock || load || !strcmp(argv[1],"pause"));
    CHECK(strlen(argv[2])==2 && strspn(argv[2],"0123456789")==2);
    const Cut *dest = find_cut((unsigned)atoi(argv[2]));
    CHECK(dest);
    const uint64_t stop = dest->retired == 54 ? LIMIT : dest->retired;
    State s;
    Wire w = {.p=malloc(WIRE_SIZE+1),.n=WIRE_SIZE+1};
    CHECK(w.p);
    unsigned calls = 0, history = 0, negatives = 0;
    if (load) {
        const Cut *c = admit(&w,&calls);
        if (!c || !(dest->retired==54 ||
                    (c->retired==22 && dest->retired==37 && calls==1) ||
                    (c->retired==37 && dest->retired==41 && calls==2))) {
            fputs("rejected checkpoint or continuation\n",stderr);
            free(w.p);
            return 2;
        }
        bind_new(&s,1);
        w = (Wire){.p=w.p,.n=WIRE_SIZE,.load=1};
        transfer(&w,&s);
        CHECK(w.i==w.n && consistent(&s,c,calls));
        binding_check(&s);
        negatives = reject_controls(&s,c,calls);
        history = c->tx;
    } else {
        bind_new(&s,!stock);
        prepare(&s);
    }
    if (stock) oracle(&s,stop); else execute(&s,stop);
    binding_check(&s);
    CHECK(s.status == (dest->retired==54 ? SKR_X64_RUN_HALTED : SKR_X64_RUN_BUDGET_EXHAUSTED));
    CHECK(consistent(&s,dest,calls+1) && s.emitted_here == dest->tx-history);
    w = (Wire){.p=w.p,.n=WIRE_SIZE};
    transfer(&w,&s);
    char hash[65]; seal(&w,hash);
    CHECK(w.i==WIRE_SIZE && (calls || !strcmp(hash,dest->sha)));
    fprintf(stderr,"%s %u %u\n",hash,s.emitted_here,negatives);
    CHECK(fwrite(w.p,1,w.i,stdout)==w.i && !fflush(stdout));
    free(s.ram); free(w.p);
    return 0;
}
