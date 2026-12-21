/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "queues.h"
enum { HAND9=0x12000, IV9=0x71, VISIBLE=0x600000, LAST_N=122,
       OBS_BYTES=CPU_BYTES+DMA_BYTES+GPU_BYTES+2*Q_BYTES };
#define LE32(v) (uint8_t)(v),(uint8_t)((v)>>8),(uint8_t)((v)>>16),(uint8_t)((v)>>24)
#define LOAD32(addr) 0x8b,4,0x25,LE32(addr)
#define SAVE32(addr) 0x89,4,0x25,LE32(addr)
#define STORE32(addr,v) 0xc7,4,0x25,LE32(addr),LE32(v)
#define REG32(off,v) STORE32(GPU_VA+(off),v)
#define QUEUE(q,b) REG32(0x30,q), REG32(0x38,8), \
    REG32(0x80,b), REG32(0x84,2), REG32(0x90,(b)+0x200), REG32(0x94,2), \
    REG32(0xa0,(b)+0x400), REG32(0xa4,2), REG32(0x44,1)

/* Continue from the original CLI (retired=65), with IF clear. */
static const uint8_t driver[]={
    0xb0,0xdb,0xe6,0x21, 0xb0,0xfd,0xe6,0xa1,      /* unmask cascade and IRQ9 */
    0xba,LE32(0x4d1),0xb0,2,0xee,                    /* IRQ9 level triggered */
    0x8b,0x97,0x60,2,0,0,                             /* restore EDX = sector 0 */
    QUEUE(0,0),QUEUE(1,0x1000),REG32(0x70,15),        /* DRIVER_OK */
    STORE32(VISIBLE,0x2000), STORE32(VISIBLE+4,2), STORE32(VISIBLE+8,24),
    STORE32(VISIBLE+12,0x10001),                      /* READ, NEXT = 1 */
    STORE32(VISIBLE+16,0xa000), STORE32(VISIBLE+20,2), STORE32(VISIBLE+24,408),
    STORE32(VISIBLE+28,2),                            /* WRITE */
    STORE32(VISIBLE+0x2000,0x100),                    /* GET_DISPLAY_INFO */
    STORE32(VISIBLE+0x200,0x10000),                   /* avail index 1, head 0 */
    REG32(0x50,0),                                    /* notify, retired=103 */
    0xfb,0x90                                         /* STI plus shadow NOP */
};
static const uint8_t service[]={
    LOAD32(GPU_VA+0x60),SAVE32(DATA+8),               /* capture status, n=107 */
    SAVE32(GPU_VA+0x64),                              /* ACK the observed bits */
    0xb0,0x20,0xe6,0xa0,0xe6,0x20,                    /* slave then master EOI */
    0x48,0xcf                                         /* IRETQ */
};
static const uint8_t finish[]={
    LOAD32(GPU_VA+0x60),SAVE32(DATA+12),              /* IRQ status now clear */
    LOAD32(VISIBLE+0xa000),SAVE32(DATA+16),
    LOAD32(VISIBLE+0xa020),SAVE32(DATA+20),
    LOAD32(VISIBLE+0xa024),SAVE32(DATA+24),
    0xfa,0xf4
};
enum { CONTINUE_PC=ENTRY+359+sizeof driver };
static void append_driver(State *s) {
    CHECK(s->ram[ENTRY+359]==0xf4);
    memcpy(s->ram+ENTRY+359,driver,sizeof driver);
    memcpy(s->ram+CONTINUE_PC,finish,sizeof finish);
    memcpy(s->ram+HAND9,service,sizeof service);
    store64(s,IDTP,0x71f|((uint64_t)IDT<<16));
    store64(s,IDT+16*IV9,UINT64_C(0x00018e0000100000)|(HAND9&65535));
}

/* One-way record of a stopped observer. Deliberately never import this. */
static void observe(Joint *j,Wire *w,unsigned n,int load) {
    State *s=&j->s;
    SkrX64Pic8259 *pic=&s->d.pic;
    Branch *b=&j->disk.b;
    unsigned high=n<108, pending=n==103, inside=n>=107 && n<112;
    CHECK(n==103 || n==107 || n==108 || n==110 || n==111 || n==112 || n==LAST_N);
    CHECK(s->retired==n && s->calls==1u+load && s->phase==n%8 && s->cpu.tsc==n);
    CHECK(s->status==(n==LAST_N?SKR_X64_RUN_HALTED:SKR_X64_RUN_BUDGET_EXHAUSTED));
    CHECK(s->cpu.halted==(n==LAST_N) && !s->cpu.interrupt_shadow);
    CHECK(!!(s->cpu.rflags&0x200)==(n==112) && s->cpu.idtr_base==IDT && s->cpu.idtr_limit==0x71f);
    CHECK(s->cpu.registers[4]==(inside?TOP-40:TOP));
    CHECK(s->cpu.registers[1]==2 && s->cpu.registers[5]==0x51c0ffee);
    CHECK(!memcmp(s->cpu.fx.xmm[1],"\xee\xff\xc0\x51",4));
    CHECK(s->cpu.registers[2]==word(b->media.bytes,4));
    CHECK(s->cpu.registers[6]==word(b->media.bytes+SECTOR,4));
    CHECK(word(s->ram+DATA,4)==2 && word(s->ram+DATA+4,4)==MARK);
    CHECK(!memcmp(s->ram+HAND9,service,sizeof service) &&
          !memcmp(s->ram+ENTRY+359,driver,sizeof driver) &&
          !memcmp(s->ram+CONTINUE_PC,finish,sizeof finish));
    CHECK(word(s->ram+DATA+8,4)==!pending);
    CHECK(!word(s->ram+DATA+12,4));
    if (pending) CHECK(s->cpu.rip==CONTINUE_PC-2);
    else {
        CHECK(word(s->ram+TOP-40,8)==CONTINUE_PC && word(s->ram+TOP-16,8)==TOP);
        CHECK(word(s->ram+TOP-24,8)&0x200);
        if (inside) CHECK(s->cpu.rip==HAND9+(n==107?14:n==108?21:n==110?25:27));
        else CHECK(s->cpu.rip==CONTINUE_PC+(n==LAST_N?sizeof finish:0));
    }
    if (n==LAST_N) {
        CHECK(word(s->ram+DATA+16,4)==0x1101 && word(s->ram+DATA+20,4)==1280 &&
              word(s->ram+DATA+24,4)==720 && s->cpu.registers[0]==720);
    }
    CHECK(pic->master.imr==0xdb && pic->slave.imr==0xfd && pic->elcr==512);
    CHECK(pic->accepted==(pending?2u:3u) && pic->line_level==(high?512:0));
    CHECK(!pic->master.irr && pic->slave.irr==(pending?2:0));
    CHECK(pic->master.isr==(!pending && n<111?4:0) && pic->slave.isr==(!pending && n<110?2:0));
    uint8_t vec=0;
    CHECK(skr_x64_pic8259_peek(pic,&vec)==(int)pending && (!pending || vec==IV9));
    CHECK(!strcmp(j->levels,load?"1010":"01010"));
    CHECK(b->media.reads[0]==!load && b->media.reads[1]==1);
    completed(b,1,IN,2);
    CHECK(!memcmp(b->ram+SECTOR_DATA,b->media.bytes,SECTOR));
    CHECK(b->transport.queues[0].queue.completed==2 && !b->transport.interrupts);
    CHECK(b->transport.set_irq==route && b->transport.irq_context==j);
    w->i=0; w->load=0; w->n=OBS_BYTES;
    transfer(w,s); CHECK(w->i==CPU_BYTES);
    bytes(w,b->ram,DMA_BYTES);
    qrecord(w->p+w->i,&b->transport);
    observe_gpu(w->p+w->i+Q_BYTES,n);
}
