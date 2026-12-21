/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "record.h"
#include "guest.inc"
#include "seal.h"
static const uint8_t second_query[]={
    STORE32(VISIBLE+8,32), STORE32(VISIBLE+24,40),
    STORE32(VISIBLE+0x2000,0x108), STORE32(VISIBLE+0x2018,1),
    STORE32(VISIBLE+0x200,0x20000), /* re-use head 0 via avail[1] */
    REG32(0x50,0),0xfb,0x90
};
static const uint8_t report[]={
    LOAD32(VISIBLE+0xa000),SAVE32(DATA+28),
    LOAD32(VISIBLE+0xa018),SAVE32(DATA+32),
    LOAD32(VISIBLE+0xa01c),SAVE32(DATA+36),
    LOAD32(VISIBLE+0xa020),SAVE32(DATA+40),0xfa,0xf4
};
enum { AGAIN=CONTINUE_PC+sizeof finish-1, RETURN2=AGAIN+sizeof second_query };
static void start_cpu(Joint *j,int ref) {
    size_t unused;
    fresh(j,ref,0);
    State *s=&j->s;
    code(s->ram+ENTRY,0,&unused);
    append_driver(s);
    store64(s,0x72018,DMA_GPA|0x83);
    CHECK(AGAIN==0x10302 && s->ram[AGAIN]==0xf4);
    memcpy(s->ram+AGAIN,second_query,sizeof second_query);
    memcpy(s->ram+RETURN2,report,sizeof report);
    attach_graphics(&s->machine,&s->d.pic,NULL,0);
}

static int before_cpu(const State *s) {
    const SkrX64Pic8259 *p=&s->d.pic;
    uint8_t a[10],b[10]; pack_chip(a,&p->master); pack_chip(b,&p->slave);
    return s->cpu.rip==AGAIN && s->calls==1 && s->retired==CUT && s->cpu.tsc==CUT &&
        s->phase==CUT%8 && !s->cpu.halted && !s->cpu.interrupt_shadow &&
        !(s->cpu.rflags&0x200) && s->cpu.registers[4]==TOP && p->accepted==3 &&
        p->elcr==512 && !p->line_level &&
        !memcmp(a,(uint8_t[10]){0,0,0xdb,8,7},10) &&
        !memcmp(b,(uint8_t[10]){0,0,0xfd,0x70,7},10);
}

static void import_cpu(Joint *j,Wire *w) {
    State *s=&j->s; Branch *b=&j->disk.b;
    bind_new(s,1); bind(b); start_mmio(b);
    CHECK(skr_machine_map_ram(&s->machine,GPA,b->ram,DMA_BYTES,RW)==SKR_MACHINE_OK);
    CHECK(skr_machine_map_mmio(&s->machine,MMIO,SKR_VIRTIO_MMIO_BYTES,RW,
                               &b->transport,mmio_read,mmio_write)==SKR_MACHINE_OK);
    w->i=0; w->load=1; transfer(w,s); CHECK(w->i==CPU_BYTES && before_cpu(s));
    bytes(w,b->ram,DMA_BYTES);
    rebind(&b->transport,w->p+DQ_AT,1);
    SkrX64Pic8259 pic=s->d.pic;
    connect(j);
    CHECK(!skr_virtio_mmio_poll(&b->transport) && j->n==1 && j->levels[0]=='0');
    attach_graphics(&s->machine,&s->d.pic,NULL,0);
    gpu_resume(w->p);
    CHECK(equal_pic(&s->d.pic,&pic) && !b->media.reads[0] && !b->media.reads[1]);
}
static void record(Joint *j,Wire *w,unsigned n,unsigned load) {
    State *s=&j->s; Branch *b=&j->disk.b; SkrX64Pic8259 *pic=&s->d.pic;
    unsigned inside=n>=131 && n<136;
    CHECK(s->retired==n && s->cpu.tsc==n && s->phase==n%8 && s->calls==1u+(load && n>CUT));
    CHECK(s->cpu.halted==(n==END) && !s->cpu.interrupt_shadow);
    CHECK(!!(s->cpu.rflags&0x200)==(n==136));
    CHECK(s->cpu.registers[4]==(inside?TOP-40:TOP) && s->cpu.registers[1]==2);
    CHECK(!memcmp(s->cpu.fx.xmm[1],"\xee\xff\xc0\x51",4));
    CHECK(s->cpu.registers[2]==word(b->media.bytes,4));
    CHECK(s->cpu.registers[6]==word(b->media.bytes+SECTOR,4));
    CHECK(!memcmp(s->ram+AGAIN,second_query,sizeof second_query) &&
          !memcmp(s->ram+RETURN2,report,sizeof report) && !memcmp(s->ram+HAND9,service,sizeof service));
    CHECK(word(s->ram+DATA+8,4)==1 && !word(s->ram+DATA+12,4));
    CHECK(word(s->ram+DATA+16,4)==0x1101 && word(s->ram+DATA+20,4)==1280 &&
          word(s->ram+DATA+24,4)==720);
    if (n==END) {
        CHECK(word(s->ram+DATA+28,4)==0x1102 && word(s->ram+DATA+32,4)==2 &&
              word(s->ram+DATA+36,4)==2 && word(s->ram+DATA+40,4)==16 &&
              s->cpu.rip==RETURN2+sizeof report);
    }
    if (n>=131) CHECK(word(s->ram+TOP-40,8)==RETURN2 && word(s->ram+TOP-16,8)==TOP);
    CHECK(pic->master.imr==0xdb && pic->slave.imr==0xfd && pic->elcr==512);
    CHECK(pic->accepted==3u+(n>=131) && pic->line_level==(n>=127 && n<132?512:0));
    CHECK(!pic->master.irr && pic->slave.irr==(n==127?2:0));
    CHECK(pic->master.isr==(inside && n<135?4:0) && pic->slave.isr==(inside && n<134?2:0));
    uint8_t vec=0;
    CHECK(skr_x64_pic8259_peek(pic,&vec)==(n==127) && (n!=127 || vec==IV9));
    if (n==CUT) {
        CHECK(before_cpu(s) && !allowed_pic(pic,0)); /* old IRQ5-only rule */
        pic->master.isr^=4; CHECK(!before_cpu(s)); pic->master.isr^=4;
        pic->slave.irr^=2; CHECK(!before_cpu(s)); pic->slave.irr^=2;
    }
    CHECK(!strcmp(j->levels,load?"0":"01010"));
    CHECK(b->media.reads[0]==!load && b->media.reads[1]==!load);
    completed(b,1,IN,2);
    CHECK(!memcmp(b->ram+SECTOR_DATA,b->media.bytes,SECTOR));
    CHECK(b->transport.queues[0].queue.completed==2 && !b->transport.interrupts);
    CHECK(b->transport.set_irq==route && b->transport.irq_context==j);
    Owner owner=fixture(10,0);
    CHECK(owners(&j->disk,&owner) && b->transport.status==15 && b->transport.driver_features==FEATURES);
    CHECK(s->machine.region_count==6 && s->d.opaque==s && s->d.uart.irq_context==pic &&
          s->d.rtc.pic==pic && s->d.lapic.mapped && s->machine.regions[0].ram==s->ram);
    binding(&s->machine,pic);
    CHECK(b->transport.machine==&b->machine && layout_equal(b->transport.queues[0].layout,layout));
    if (n==CUT) {
        SkrVirtioMmio tmp=b->transport;
        CHECK(!stage(&owner,&tmp,pic));
        SkrVirtioSplit ring={0};
        CHECK(skr_virtio_split_rebind_idle(&ring,&b->machine,layout,2)==SKR_VIRTIO_SPLIT_OK);
    }
    w->i=0; w->load=0;
    transfer(w,s); CHECK(w->i==CPU_BYTES);
    bytes(w,b->ram,DMA_BYTES); CHECK(w->i==DQ_AT);
    qrecord(w->p+DQ_AT,&b->transport);
    uint8_t *h=w->p+HISTORY_AT;
    memset(h,0,PROOF);
    memcpy(h,"IRQ9D001",8);
    write_le(h+8,8,owner.epoch);
    memcpy(h+16,owner.medium,32);
    gpu_record(w->p,n,load);
    w->i=TOTAL_Q;
}
int main(int argc,char **argv) {
    CHECK(argc==3);
    int load=!strcmp(argv[1],"resume"),ref=!strcmp(argv[1],"oracle");
    CHECK(load || ref || !strcmp(argv[1],"direct"));
    unsigned n=(unsigned)atoi(argv[2]);
    CHECK(n==CUT || n==126 || n==127 || n==131 || n==132 || n==134 || n==135 || n==136 || n==END);
    Joint j={0};
    Wire w={.p=malloc(TOTAL_Q+1),.n=TOTAL_Q};
    CHECK(w.p);
    if (load) {
        w.i=fread(w.p,1,TOTAL_Q+1,stdin);
        char digest[65]; seal(&w,digest);
        if (w.i!=TOTAL_Q || ferror(stdin) || !feof(stdin) || strcmp(digest,CUT_HASH)) {
            free(w.p); fputs("rejected\n",stderr); return 2;
        }
        import_cpu(&j,&w);
        Wire copy={.p=malloc(TOTAL_Q),.n=TOTAL_Q}; CHECK(copy.p);
        record(&j,&copy,CUT,1);
        CHECK(!memcmp(w.p,copy.p,TOTAL_Q));
        free(copy.p);
    } else start_cpu(&j,ref);
    if (!load || n>CUT) {
        uint64_t limit=n==END?LIMIT:n;
        if (ref) oracle(&j.s,limit); else execute(&j.s,limit);
        CHECK(j.s.status==(n==END?SKR_X64_RUN_HALTED:SKR_X64_RUN_BUDGET_EXHAUSTED));
    }
    record(&j,&w,n,load);
    close_graphics(&j.s.machine,0);
    CHECK(fwrite(w.p,1,TOTAL_Q,stdout)==TOTAL_Q && !fflush(stdout));
    free(j.s.ram); free(w.p);
    return 0;
}
