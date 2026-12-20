/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Synthetic whole-machine cut. No persisted host handles or executable code. */
#define main previous_cpu_main
#include "p1-synthetic-checkpoint-20261220/checkpoint.c"
#undef main
#undef CHECK
#define RAM DMA_BYTES
#define DATA SECTOR_DATA
#define TABLE BLOCK_TABLE
#define restore restore_block
#include "block_fixture.inc"
#undef restore
#undef TABLE
#undef DATA
#undef RAM

enum { CPU_BYTES=RAM+1236, TOTAL=CPU_BYTES+DMA_BYTES+WIRE,
       IDTP=0x21000, IDT=0x22000, HANDLER=0x11000, TOP=SKR_LINUX_DIRECT16_STACK };
typedef struct Joint {
    State s;
    Trial disk; /* disk.pic is a staging copy only. CPU and IRQ5 use s.d.pic. */
    unsigned n;
    char levels[12];
} Joint;

/* RDI is the guest virtual alias for the shared DMA page. RBX is the
 * guest alias for the block MMIO window. Each index precedes its doorbell. */
#define SUBMIT(n) 0x66,0xc7,0x87,2,1,0,0,(n),0, 0xc7,0x43,0x50,0,0,0,0
static const uint8_t guest[] = {
    0xbb,0,0x10,2,0, 0x0f,1,0x1b,                 /* IDTR */
    0xb0,0xdf, 0xe6,0x21,                          /* unmask IRQ5 only */
    0x0f,0x20,0xe0, 0x0d,0,2,0,0, 0x0f,0x22,0xe0, /* CR4.OSFXSR */
    0xb8,0xee,0xff,0xc0,0x51, 0x66,0x0f,0x6e,0xc8, /* XMM1=51c0ffee */
    0xbb,0,0,0x20,0, 0xbf,0,0x40,0x40,0, 0xb9,0,0,0,0,
    SUBMIT(1), 0xfb,0x90,                           /* IRQ5 pending, STI, NOP */
    0x8b,0x97,0x60,2,0,0,                          /* EDX = sector 0 prefix */
    SUBMIT(2),
    0x8b,0xb7,0x60,6,0,0,                          /* ESI = sector 1 prefix */
    0x66,0x0f,0x7e,0xcd, 0xfa,0xf4                /* EBP = XMM1, CLI, HLT */
};
#undef SUBMIT
static const uint8_t handler[] = {
    0x8b,0x43,0x60, 0x01,0xc1,                     /* ECX += interrupt status */
    0x89,0x43,0x64,                                /* ACK the observed bits */
    0xb0,0x20,0xe6,0x20,0x48,0xcf                 /* EOI, IRETQ */
};

static int equal_pic(const SkrX64Pic8259 *p, const SkrX64Pic8259 *q) {
    uint8_t a[20],b[20];
    pack_chip(a,&p->master); pack_chip(a+10,&p->slave);
    pack_chip(b,&q->master); pack_chip(b+10,&q->slave);
    return !memcmp(a,b,20) && p->elcr==q->elcr && p->line_level==q->line_level &&
        p->accepted==q->accepted;
}
static void route(void *context, unsigned level) {
    Joint *j=context;
    CHECK(level<=1 && j->n+1<sizeof j->levels);
    j->levels[j->n++]=(char)('0'+level);
    CHECK(skr_x64_pic8259_set_irq(&j->s.d.pic,REPLAY_DISK_IRQ,level));
}
static void connect(Joint *j) {
    SkrX64Pic8259 old=j->s.d.pic;
    skr_virtio_mmio_connect_irq(&j->disk.b.transport,route,j);
    CHECK(j->n==1 && equal_pic(&old,&j->s.d.pic));
}

/* The block backend retains its narrow DMA map. The CPU sees the very
 * same RAM bytes and MMIO transport, plus normal low memory and LAPIC. */
static void fresh(Joint *j,int oracle_mode,int load) {
    State *s=&j->s;
    Branch *b=&j->disk.b;
    bind_new(s,!oracle_mode);
    bind(b);
    if (load) CHECK(skr_virtio_mmio_map(&b->transport,&b->machine,MMIO,&b->block)==SKR_MACHINE_OK);
    else start_mmio(b);
    CHECK(skr_machine_map_ram(&s->machine,GPA,b->ram,DMA_BYTES,RW)==SKR_MACHINE_OK);
    CHECK(skr_machine_map_mmio(&s->machine,MMIO,SKR_VIRTIO_MMIO_BYTES,RW,
                               &b->transport,mmio_read,mmio_write)==SKR_MACHINE_OK);
    if (load) return;
    initial_guest(s);
    memcpy(s->ram+ENTRY,guest,sizeof guest);
    memcpy(s->ram+HANDLER,handler,sizeof handler);
    store64(s,0x72008,MMIO|0x83);
    store64(s,0x72010,UINT64_C(0x100000083));
    store64(s,IDTP,0xdf|((uint64_t)IDT<<16));
    store64(s,IDT+16*VECTOR,UINT64_C(0x00018e0000100000)|(HANDLER&65535));
    for (unsigned i=0;i<2;++i) {
        unsigned off=i*STRIDE,head=i*3;
        put(b,GPA+off+HDR+8,8,i);
        memset(b->ram+off+SECTOR_DATA,0xa5,SECTOR);
        b->ram[off+STATUS]=0xff;
        descriptor(b,head,off+HDR,16,NEXT);
        descriptor(b,head+1,off+SECTOR_DATA,SECTOR,NEXT|WRITE);
        descriptor(b,head+2,off+STATUS,1,WRITE);
        put(b,GPA+AVAIL+4+2*i,2,head);
    }
    CHECK(!index_at(b,AVAIL) && !index_at(b,USED));
    connect(j);
}

static void snapshot(Joint *j, Record *r, const Owner *o) {
    Trial *t=&j->disk;
    SkrVirtioMmio *m=&t->b.transport;
    CHECK(m->set_irq==route && m->irq_context==j);
    /* Adapt the earlier serializer only while execution is stopped.
     * These assignments invoke no callbacks and change no line state. */
    t->pic=j->s.d.pic;
    m->set_irq=irq5; m->irq_context=t;
    CHECK(save(t,o,r));
    m->set_irq=route; m->irq_context=j;
}

static void load_joint(Joint *j, Wire *w, const Owner *o) {
    Trial *t=&j->disk;
    w->load=1; transfer(w,&j->s);
    CHECK(w->i==CPU_BYTES);
    bytes(w,t->b.ram,DMA_BYTES);
    const uint8_t *raw=w->p+w->i;
    uint8_t hash[32]; sum(raw,WIRE,hash);
    CHECK(restore_block(t,o,raw,WIRE,hash));
    CHECK(t->drives==1 && equal_pic(&t->pic,&j->s.d.pic));
    connect(j);
    CHECK(j->levels[0]==t->trace[0]);
    Record r; snapshot(j,&r,o);
    CHECK(!memcmp(r.bytes,raw,WIRE));
    SkrX64Pic8259 before=j->s.d.pic;
    idle(t); /* poll and notify an already drained queue */
    CHECK(equal_pic(&before,&j->s.d.pic) && j->n==1);
    CHECK(!t->b.media.reads[0] && !t->b.media.reads[1]);
    /* No instruction may run until the reconstructed machine round-trips. */
    Wire replay={.p=malloc(CPU_BYTES),.n=CPU_BYTES};
    CHECK(replay.p);
    transfer(&replay,&j->s);
    CHECK(replay.i==CPU_BYTES && !memcmp(replay.p,w->p,CPU_BYTES));
    CHECK(!memcmp(t->b.ram,w->p+CPU_BYTES,DMA_BYTES));
    free(replay.p);
}

static void emit(Joint *j, Wire *w, const Owner *o) {
    Record r; snapshot(j,&r,o);
    w->i=0; w->load=0; transfer(w,&j->s);
    CHECK(w->i==CPU_BYTES);
    bytes(w,j->disk.b.ram,DMA_BYTES);
    bytes(w,r.bytes,WIRE);
    CHECK(w->i==TOTAL);
    char h[65]; seal(w,h);
    fprintf(stderr,"%s %u %u %s\n",h,j->disk.b.media.reads[0],j->disk.b.media.reads[1],j->levels);
    CHECK(fwrite(w->p,1,TOTAL,stdout)==TOTAL && !fflush(stdout));
}

static void verify(Joint *j,unsigned n,unsigned resumed) {
    Branch *b=&j->disk.b;
    State *s=&j->s;
    SkrX64Pic8259 *p=&s->d.pic;
    int done=n==35;
    CHECK(s->machine.region_count==4 && s->d.lapic.mapped && s->d.opaque==s &&
          s->d.uart.irq_context==p && s->d.rtc.pic==p && s->machine.regions[0].ram==s->ram);
    unsigned seen=0;
    for (unsigned i=1;i<4;i++) {
        SkrMachineRegion *r=&s->machine.regions[i];
        if (r->base==GPA && r->ram==b->ram && r->permissions==RW) seen|=1;
        if (r->base==MMIO && r->context==&b->transport && r->read==mmio_read &&
            r->write==mmio_write) seen|=2;
        if (r->base==SKR_X64_LAPIC_BASE && r->context==&s->d.lapic) seen|=4;
    }
    CHECK(seen==7 && b->transport.queues[0].queue.machine==&b->machine);
    CHECK(s->retired==n && s->cpu.tsc==n && s->phase==n%8);
    CHECK(s->status==(done ? SKR_X64_RUN_HALTED:SKR_X64_RUN_BUDGET_EXHAUSTED));
    CHECK(s->cpu.halted==(unsigned)done && s->calls==1u+!!resumed);
    CHECK(s->cpu.rip==(done?ENTRY+99:n==15?ENTRY+64:n==17?HANDLER+3:HANDLER+8));
    CHECK(s->cpu.interrupt_shadow==(n==15));
    CHECK(s->cpu.registers[4]==(n==17 || n==19 ? TOP-40:TOP));
    if (n==17 || n==19) {
        CHECK(word(s->ram+TOP-40,8)==ENTRY+65 && word(s->ram+TOP-16,8)==TOP);
        CHECK(s->cpu.registers[0]==1);
    }
    CHECK(b->media.reads[0]==!resumed && b->media.reads[1]==(unsigned)done);
    completed(b,done,IN,1+done);
    CHECK(b->transport.queues[0].queue.completed==1+done);
    CHECK(s->cpu.registers[3]==0x200000 && s->cpu.registers[7]==0x404000);
    CHECK(p->accepted==(unsigned)(done?2:n>=17) && p->master.irr==(n<17?BIT:0));
    CHECK(p->master.isr==(!done && n>=17?BIT:0) && p->line_level==(n<19?BIT:0));
    uint8_t offered=0;
    CHECK(skr_x64_pic8259_peek(p,&offered)==(n==15));
    CHECK(n!=15 || offered==VECTOR);
    CHECK(b->transport.interrupts==(unsigned)(n<19));
    CHECK(!memcmp(b->ram+SECTOR_DATA,b->media.bytes,SECTOR));
    CHECK(!memcmp(s->ram+ENTRY,guest,sizeof guest));
    CHECK(!memcmp(s->ram+HANDLER,handler,sizeof handler));
    CHECK(!memcmp(s->cpu.fx.xmm[1],"\xee\xff\xc0\x51",4));
    if (done) {
        CHECK(s->cpu.registers[1]==2 && s->cpu.registers[4]==TOP && s->cpu.registers[5]==0x51c0ffee);
        CHECK(s->cpu.registers[2]==word(b->media.bytes,4));
        CHECK(s->cpu.registers[6]==word(b->media.bytes+SECTOR,4));
        CHECK(!strcmp(j->levels,resumed?(resumed<19?"1010":"010"):"01010"));
    }
}

static const char *allowed(unsigned n) {
    switch(n) {
    case 15: return "0f1556ee7d6b2086c9fb3c6c2843a52e063f1c00fc2460a767fa4f058772ce3a";
    case 17: return "3262cfd7f2479b2964d30d7f59a245a6a570f8299bf81d1e1873877e7761ca52";
    case 19: return "6ef20643a0f92eb574acb31cff03d0580d9c703e102c732c627a354d5d08575f";
    default: return NULL;
    }
}
int main(int argc,char **argv) {
    CHECK(argc==3);
    int ref=!strcmp(argv[1],"oracle"),load=!strcmp(argv[1],"resume");
    CHECK(ref || load || !strcmp(argv[1],"pause"));
    CHECK(strlen(argv[2])==2 && strspn(argv[2],"0123456789")==2);
    unsigned n=(unsigned)atoi(argv[2]);
    CHECK(allowed(n) || (!load && n==35));
    Wire w={.p=malloc(TOTAL+1),.n=TOTAL};
    CHECK(w.p);
    if (load) {
        w.i=fread(w.p,1,TOTAL+1,stdin);
        char hash[65]; seal(&w,hash);
        if (w.i!=TOTAL || ferror(stdin) || !feof(stdin) || strcmp(hash,allowed(n))) {
            free(w.p); fputs("rejected\n",stderr); return 2;
        }
        w.i=0;
    }
    Owner o=fixture(8,0);
    Joint j={0};
    fresh(&j,ref,load);
    if (load) load_joint(&j,&w,&o);
    unsigned target=load?35:n;
    if (ref) oracle(&j.s,target==35?LIMIT:target);
    else execute(&j.s,target==35?LIMIT:target);
    verify(&j,target,load?n:0);
    emit(&j,&w,&o);
    free(w.p); free(j.s.ram);
    return 0;
}
