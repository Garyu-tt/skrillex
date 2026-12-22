/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "record.h"
#if defined(SKR_DIAGNOSTIC_GPU_SUBMITS) || defined(SKR_DIAGNOSTIC_GPU_BACKING) || defined(SKR_VIRTIO_GPU_SG_LIMIT_BYTES)
#error This single-profile image excludes private diagnostic counters
#endif
#define PUTREG(k,v) {1,k,v}
#define BIND(q,b) PUTREG(0x30,q),PUTREG(0x38,8),PUTREG(0x80,b),PUTREG(0x84,2), \
    PUTREG(0x90,b+0x200),PUTREG(0x94,2),PUTREG(0xa0,b+0x400),PUTREG(0xa4,2),PUTREG(0x44,1)
#define COMMAND PUTREG(0x50,0),{0,0x60,1},PUTREG(0x64,1)
static const Access post[]={
    BIND(0,0),BIND(1,0x1000),PUTREG(0x70,15),COMMAND,{0,0x60,0},COMMAND
};
enum { SETUP=19, FIRST_END=23 };
static unsigned count_post,restored;
static uint8_t logged[sizeof post/sizeof *post*RECORD];
static void after_access(int ok,unsigned wr,uint64_t off,const uint8_t *p,size_t width) {
    CHECK(ok && width==4 && off<SKR_VIRTIO_MMIO_BYTES && count_post<COUNT(post));
    Access op=post[count_post];
    CHECK(op.offset==off && op.write==wr && op.value==gpu_get(p,4));
    pack(logged+(count_post++)*RECORD,(Access){wr,(unsigned)off,op.value});
}
static int exact_stats(const SkrVirtioGpu *d,unsigned commands) {
    SkrVirtioGpuStats s=d->stats;
    return s.commands==commands && !s.rejected && !s.backend_failures && !s.fence_waits &&
           !s.copied_from_guest && !s.copied_to_guest && !d->failed && !d->last_backend_error;
}
static int drained(const SkrVirtioMmio *m,unsigned i) {
    const SkrVirtioMmioQueue *q=&m->queues[i];
    uint64_t base=GPU_RAM+i*0x1000;
    if (q->ready!=1 || q->queue.machine!=m->machine || q->queue.completed!=!i ||
        q->layout.size!=8 || q->layout.descriptors!=base || q->layout.available!=base+0x200 ||
        q->layout.used!=base+0x400 || q->queue.layout.size!=8 ||
        q->queue.layout.descriptors!=base || q->queue.layout.available!=base+0x200 ||
        q->queue.layout.used!=base+0x400) return 0;
    SkrVirtioSplit tmp={0};
    uint64_t flags=1;
    return skr_machine_read_le(m->machine,base+0x200,2,&flags)==SKR_MACHINE_OK && !flags &&
           skr_machine_read_le(m->machine,base+0x400,2,&flags)==SKR_MACHINE_OK && !flags &&
           skr_virtio_split_rebind_idle(&tmp,m->machine,q->layout,!i)==SKR_VIRTIO_SPLIT_OK;
}
#include "admission.inc"

void binding(const SkrMachine *m,const SkrX64Pic8259 *p) {
    CHECK(m->region_count==6 && cpu_pic==p);
    unsigned matched=0;
    for (unsigned i=0;i<m->region_count;i++) {
        const SkrMachineRegion *r=&m->regions[i];
        if (r->permissions!=3) continue;
        if (r->base==GPU_RAM && r->last==GPU_RAM+GPU_RAM_SIZE-1 && r->ram==audit.owner->f.ram &&
            !r->context && !r->read && !r->write) matched|=1;
        if (r->base==GPU_MMIO && r->last==GPU_MMIO+SKR_VIRTIO_MMIO_BYTES-1 &&
            r->context==&audit && r->read==audit_read && r->write==audit_write && !r->ram) matched|=2;
    }
    CHECK(matched==3);
}
static int cut_ok(void) {
    Trial *t=audit.owner;
    uint8_t *p=t->f.ram;
    return after_ready(&audit,LAST) && count_post==FIRST_END &&
        !memcmp(t->irq,restored?"0":"010",t->n+1) &&
        gpu_get(p+GPU_BACKING,4)==MARK && gpu_get(p+GPU_COMMAND,4)==GET_DISPLAY &&
        gpu_get(p+GPU_RESPONSE,4)==OK_DISPLAY && gpu_get(p+GPU_RESPONSE+32,4)==1280 &&
        gpu_get(p+GPU_RESPONSE+36,4)==720 && gpu_get(p+0x408,4)==408 &&
        !ready_to_save(&audit,LAST);
}
static void reject_live(void) {
    Trial *t=audit.owner;
    SkrVirtioMmio *m=&t->f.transport;
    CHECK(cut_ok());
#define BAD(x) do { (x)^=1; CHECK(!cut_ok()); (x)^=1; CHECK(cut_ok()); } while(0)
    BAD(t->pending_fences); BAD(t->metadata.resource_count); BAD(t->guest_contexts);
    BAD(t->io_busy); BAD(t->mock.submits); BAD(t->f.gpu.stats.commands);
    BAD(m->queues[0].ready); BAD(m->queues[1].queue.completed); BAD(m->interrupts);
    BAD(m->queues[0].layout.used); BAD(t->f.ram[0x402]); BAD(t->f.ram[0x1202]);
    BAD(t->f.ram[0x200]); BAD(t->f.ram[0x1400]); BAD(audit.transcript[1]);
#undef BAD
}
void gpu_resume(const uint8_t *raw) {
    Trial *t=audit.owner;
    GpuFixture *f=&t->f;
    const uint8_t *h=raw+HISTORY_AT;
    CHECK(!restored && !count_post);
    advance(&audit,STEPS);
    CHECK(ready_to_save(&audit,LAST));
    /* Only configure on a new, empty allocation. QueueReady zeros used.idx. */
    for (unsigned i=0;i<SETUP;i++) gpu_mmio(f,post[i].offset,post[i].value);
    CHECK(count_post==SETUP && exact_stats(&f->gpu,0) && t->n==1 && t->irq[0]=='0');
    memcpy(f->ram,raw+GPU_AT,GPU_RAM_SIZE);
    rebind(&f->transport,raw+GQ_AT,2);
    CHECK(!skr_virtio_mmio_poll(&f->transport) && exact_stats(&f->gpu,0));
    CHECK(!memcmp(f->ram,raw+GPU_AT,GPU_RAM_SIZE));
    CHECK(gpu_get(h+48,8)==1 && !memcmp(h+56,(uint8_t[40]){0},40));
    f->gpu.stats.commands=gpu_get(h+48,8);
    /* Import four authenticated audit records. Never submit that request. */
    for (unsigned i=SETUP;i<FIRST_END;i++) {
        uint8_t v[RECORD]; pack(v,post[i]);
        CHECK(!memcmp(h+109+(STEPS+i)*RECORD,v,RECORD));
        memcpy(logged+count_post++*RECORD,v,RECORD);
    }
    restored=1;
    CHECK(cut_ok());
}

void gpu_record(uint8_t *raw,unsigned n,unsigned load) {
    Trial *t=audit.owner;
    GpuFixture *f=&t->f;
    SkrVirtioMmio *m=&f->transport;
    unsigned second=n>=127,high=second && n<132;
    unsigned accesses=FIRST_END+second+(n>=131)+(n>=132);
    unsigned total=1+second;
    CHECK(load==restored && count_post==accesses && audit.invalid && audit.count==STEPS);
    CHECK(canonical(audit.transcript,STEPS) && exact_stats(&f->gpu,total));
    CHECK(host_quiet(t,1) && contract(t,0) && empty_core(&f->gpu) && !t->io_busy);
    CHECK(t->n==3u+2*second-high-2*load && !strcmp(t->irq,
        load?(second?(high?"01":"010"):"0"):(second?(high?"0101":"01010"):"010")));
    CHECK(!t->pic.accepted && t->pic.line_level==(high?IRQ_BIT:0));
    CHECK(m->status==15 && m->driver_features==BOTH && m->interrupts==high &&
          m->queue_selector==1 && m->queues[0].queue.completed==total &&
          !m->queues[1].queue.completed && !m->config_generation);
    CHECK(gpu_get(f->ram+0x402,2)==total && gpu_get(f->ram+0x202,2)==(n>=126?2u:1u));
    CHECK(gpu_get(f->ram+0x408,4)==408);
    if (second) {
        CHECK(gpu_get(f->ram+0x410,4)==40 && gpu_get(f->ram+GPU_RESPONSE,4)==OK_CAPSET_INFO);
        CHECK(gpu_get(f->ram+GPU_RESPONSE+24,4)==2 && gpu_get(f->ram+GPU_RESPONSE+28,4)==2 &&
              gpu_get(f->ram+GPU_RESPONSE+32,4)==16);
    }
    if (n==CUT) {
        Image old; uint32_t hash[8];
        CHECK(!save(&audit,LAST,&old,hash));
        reject_live();
    }
    if (n==126) {
        SkrVirtioSplit q={0};
        CHECK(skr_virtio_split_rebind_idle(&q,m->machine,m->queues[0].layout,1)==SKR_VIRTIO_SPLIT_RETRY);
        CHECK(!cut_ok() && !q.machine);
    }
    memcpy(raw+GPU_AT,f->ram,GPU_RAM_SIZE);
    qrecord(raw+GQ_AT,m);
    uint8_t *h=raw+HISTORY_AT;
    gpu_put(h+48,8,f->gpu.stats.commands); /* Remaining five counters are checked zero. */
    gpu_put(h+96,8,t->polls);
    if (restored) memcpy(h+104,"01",2);
    memcpy(h+104+2*restored,t->irq,t->n);
    memcpy(h+109,audit.transcript,sizeof audit.transcript);
    memcpy(h+109+sizeof audit.transcript,logged,sizeof logged);
    _Static_assert(109+sizeof audit.transcript+sizeof logged==PROOF,"history size");
}
