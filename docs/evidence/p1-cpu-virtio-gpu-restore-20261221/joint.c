/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Public test models, fresh processes, no renderer or operating system. */
#include "join.h"
#include "cpu.inc"

enum { IMAGE_SIZE=TOTAL+GRAPH_BYTES, INSERT=63, DONE=66 };
static const struct { unsigned steps; const char *sha; } cuts[]={
    {8,"db3bfdb901990cc7c4a36c7bdce5f19230edc2237832d85d3c4105a6bc17d066"}, {18,"35545a7fcf33843e9e94f31bfc7b11a00a4f7133bb5e1f7379242c99432b9671"}, {22,"90a0beb68059176e27d3580a50533169e01756c4c7be95c41f70a5a9bd56ced6"}, {27,"feeb318f550104ea65d9c765ae37dcf709ef827365d24536da54fc542791754b"}
};
static const char *expected(unsigned steps) {
    for (size_t i=0;i<sizeof cuts/sizeof cuts[0];i++)
        if (cuts[i].steps==steps) return cuts[i].sha;
    return NULL;
}

/* Insert a store to the GPU-visible RAM, the fixed negotiation, then store
 * EAX (capset count) and reload the marker. Keep both IRQ5 handlers intact. */
static size_t code(uint8_t *p,unsigned steps,size_t *boundary) {
    static const uint8_t mark[]={0xc7,4,0x25,0,0,0x61,0,0xb1,0x1a,0xa1,0x5c};
    static const uint8_t readback[]={
        0x89,4,0x25,0,0,2,0, 0x8b,4,0x25,0,0,0x61,0, 0x89,4,0x25,4,0,2,0};
    CHECK(sizeof guest==99 && guest[INSERT]==0xfb);
    memcpy(p,guest,INSERT);
    memcpy(p+INSERT,mark,sizeof mark);
    size_t i=INSERT+sizeof mark;
    *boundary=i+instructions(p+i,steps);
    i+=instructions(p+i,GRAPH_OPS);
    memcpy(p+i,readback,sizeof readback); i+=sizeof readback;
    memcpy(p+i,guest+INSERT,sizeof guest-INSERT);
    return i+sizeof guest-INSERT;
}

static void check_cpu(Joint *j,unsigned steps,int done,int load) {
    State *s=&j->s; Branch *b=&j->disk.b;
    uint8_t program_bytes[512]; size_t boundary=0;
    size_t length=code(program_bytes,steps,&boundary);
    unsigned n=done ? DONE : 15+steps;
    CHECK(s->d.opaque==s && s->d.uart.irq_context==&s->d.pic && s->d.rtc.pic==&s->d.pic);
    CHECK(s->d.lapic.mapped && s->machine.regions[0].ram==s->ram &&
          b->transport.queues[0].queue.machine==&b->machine);
    CHECK(s->calls==1u+(done && load) && s->retired==n && s->cpu.tsc==n && s->phase==n%8);
    CHECK(!memcmp(s->ram+ENTRY,program_bytes,length) && !memcmp(s->ram+HANDLER,handler,sizeof handler));
    CHECK(s->cpu.rip==ENTRY+(done?length:boundary) && s->cpu.registers[4]==TOP);
    CHECK(!memcmp(s->cpu.fx.xmm[1],"\xee\xff\xc0\x51",4));
    CHECK(b->media.reads[0]==!load && b->media.reads[1]==(unsigned)done);
    completed(b,done,IN,1+done);
    CHECK(!memcmp(b->ram+SECTOR_DATA,b->media.bytes,SECTOR));
    CHECK(b->transport.queues[0].queue.completed==1+done);
    CHECK(b->transport.interrupts==(unsigned)!done);
    CHECK(s->d.pic.accepted==(done?2u:0u) && !s->d.pic.master.isr && !s->d.pic.slave.isr);
    CHECK(s->d.pic.master.irr==(done?0:BIT) && s->d.pic.line_level==(done?0:BIT));
    CHECK(!strcmp(j->levels,load?(done?"1010":"1"):(done?"01010":"01")));
    if (done) {
        CHECK(s->cpu.halted && s->status==SKR_X64_RUN_HALTED);
        CHECK(word(s->ram+DATA,4)==2 && word(s->ram+DATA+4,4)==MARK);
        CHECK(s->cpu.registers[1]==2 && s->cpu.registers[5]==0x51c0ffee);
        CHECK(s->cpu.registers[2]==word(b->media.bytes,4));
        CHECK(s->cpu.registers[6]==word(b->media.bytes+SECTOR,4));
    } else {
        CHECK(!s->cpu.halted && !s->cpu.interrupt_shadow && !word(s->ram+DATA,8));
        CHECK(!(s->cpu.rflags&0x200));
        CHECK(load || s->status==SKR_X64_RUN_BUDGET_EXHAUSTED);
    }
}

static void encode(Joint *j,Wire *w,const Owner *o,unsigned steps,int negative) {
    Record r; snapshot(j,&r,o);
    w->i=0; w->load=0; transfer(w,&j->s);
    CHECK(w->i==CPU_BYTES);
    bytes(w,j->disk.b.ram,DMA_BYTES);
    bytes(w,r.bytes,WIRE);
    CHECK(w->i==TOTAL);
    check_graphics(&j->s.machine,&j->s.d.pic,w->p+TOTAL,steps,negative);
    w->i+=GRAPH_BYTES;
    CHECK(w->n==w->i);
}

int main(int argc,char **argv) {
    CHECK(argc==3);
    int load=!strcmp(argv[1],"resume"), ref=!strcmp(argv[1],"oracle");
    int invalid_map=!strcmp(argv[1],"unaddressable");
    CHECK(load || ref || invalid_map || !strcmp(argv[1],"stop"));
    unsigned steps=(unsigned)atoi(argv[2]);
    CHECK(expected(steps) || (!load && steps==0));
    int done=load || !steps;
    Wire w={.p=malloc(IMAGE_SIZE+1),.n=IMAGE_SIZE};
    CHECK(w.p);
    if (load) {
        w.i=fread(w.p,1,IMAGE_SIZE+1,stdin);
        char hash[65]; seal(&w,hash);
        if (w.i!=IMAGE_SIZE || ferror(stdin) || !feof(stdin) || strcmp(hash,expected(steps))) {
            free(w.p); fputs("rejected\n",stderr); return 2;
        }
        w.i=0;
    }
    Owner o=fixture(8,0);
    Joint j={0};
    fresh(&j,ref || invalid_map,load);
    if (load) load_joint(&j,&w,&o);
    else {
        size_t boundary;
        code(j.s.ram+ENTRY,steps,&boundary);
        store64(&j.s,0x72018,(invalid_map?UINT64_C(0x1900000000):DMA_GPA)|0x83);
    }
    SkrX64Pic8259 before=j.s.d.pic;
    attach_graphics(&j.s.machine,&j.s.d.pic,load?w.p+TOTAL:NULL,steps);
    CHECK(equal_pic(&before,&j.s.d.pic));
    if (invalid_map) {
        CHECK(!steps && replay_paging(1).physical_address_bits==36);
        oracle(&j.s,LIMIT);
        CHECK(j.s.status==SKR_X64_RUN_INTERRUPT_FAULT && j.s.retired==14 &&
              j.s.cpu.rip==ENTRY+INSERT && !j.s.cpu.halted);
        close_graphics(&j.s.machine,0);
        free(j.s.ram); free(w.p);
        fputs("unaddressable retired=14 status=11\n",stderr);
        return 2;
    }
    if (load) {
        Wire check={.p=malloc(IMAGE_SIZE),.n=IMAGE_SIZE};
        CHECK(check.p);
        check_cpu(&j,steps,0,1);
        encode(&j,&check,&o,steps,1);
        CHECK(!memcmp(check.p,w.p,IMAGE_SIZE));
        free(check.p);
    }
    if (ref) oracle(&j.s,done?LIMIT:15+steps);
    else execute(&j.s,done?LIMIT:15+steps);
    check_cpu(&j,steps,done,load);
    encode(&j,&w,&o,done?GRAPH_OPS:steps,0);
    close_graphics(&j.s.machine,done);
    CHECK(fwrite(w.p,1,IMAGE_SIZE,stdout)==IMAGE_SIZE && !fflush(stdout));
    free(j.s.ram); free(w.p);
    return 0;
}
