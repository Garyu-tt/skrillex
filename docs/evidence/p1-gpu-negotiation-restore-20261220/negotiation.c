/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Synthetic MMIO negotiation only. No host renderer, guest OS or device I/O. */
#include <inttypes.h>
#define __real_skr_machine_map_mmio audit_mapping
#include "cold_fixture.h"
#undef __real_skr_machine_map_mmio

typedef struct Access { unsigned write, offset, value; } Access;
#define R(off,v) {0,off,v}
#define W(off,v) {1,off,v}
static const Access plan[] = {
    R(0,SKR_VIRTIO_MMIO_MAGIC), R(4,2), R(8,16), R(12,SKR_VIRTIO_MMIO_VENDOR),
    R(0x100,1), W(0x70,0), R(0x70,0), R(0x100,0),
    W(0x70,1), R(0x70,1), W(0x70,3), R(0x70,3),
    W(0x14,0), R(0x10,1), W(0x14,1), R(0x10,1),
    W(0x24,0), W(0x20,1), W(0x24,1), W(0x20,1),
    W(0x70,11), R(0x70,11), R(0xfc,0), R(0x60,0),
    R(0x100,0), R(0x108,1), R(0x10c,2)
};
#undef R
#undef W
#define COUNT(a) (sizeof(a)/sizeof((a)[0]))
#define BOTH (SKR_VIRTIO_MMIO_F_VERSION_1 | SKR_VIRTIO_GPU_F_VIRGL)
typedef struct Phase {
    unsigned n, status, device_sel, driver_sel;
    uint64_t features;
} Phase;
static const Phase phases[] = {
    {8,0,0,0,0}, {10,1,0,0,0}, {12,3,0,0,0}, {16,3,1,0,0},
    {18,3,1,0,SKR_VIRTIO_GPU_F_VIRGL}, {20,3,1,1,BOTH},
    {22,11,1,1,BOTH}, {27,11,1,1,BOTH}
};
enum { LAST=COUNT(phases)-1, RECORD=7, STEPS=COUNT(plan), RAM_AT=24+RECORD*STEPS };
enum { HISTORY_CASES=12 };
_Static_assert(STEPS==27,"review the negotiation protocol");
typedef struct Audit {
    Trial *owner;
    SkrMachineMmioRead bus_read;
    SkrMachineMmioWrite bus_write;
    unsigned count, invalid;
    uint8_t transcript[STEPS*RECORD];
} Audit;

static void pack(uint8_t *p, Access op) {
    p[0]=(uint8_t)op.write;
    gpu_put(p+1,2,op.offset);
    gpu_put(p+3,4,op.value);
}
static void record_access(Audit *a,int ok,unsigned write,uint64_t off,const uint8_t *p,size_t width) {
    if (!ok || width!=4 || off>=SKR_VIRTIO_MMIO_BYTES || a->count>=STEPS) {
        a->invalid=1;
        return;
    }
    pack(a->transcript+RECORD*a->count++,(Access){write,(unsigned)off,(uint32_t)gpu_get(p,4)});
}
static int audit_read(void *opaque,uint64_t off,uint8_t *p,size_t n) {
    Audit *a=opaque;
    int ok=observed_read(a->owner,off,p,n);
    record_access(a,ok,0,off,p,n);
    return ok;
}
static int audit_write(void *opaque,uint64_t off,const uint8_t *p,size_t n) {
    Audit *a=opaque;
    int ok=observed_write(a->owner,off,p,n);
    record_access(a,ok,1,off,p,n);
    return ok;
}
/* The old wrapper stores the transport callbacks, then passes its observer
 * here. Keep rejected as well as successful accesses in the evidence. */
static Audit *building;
SkrMachineStatus __real_skr_machine_map_mmio(SkrMachine *,uint64_t,size_t,unsigned,
                                             void *,SkrMachineMmioRead,SkrMachineMmioWrite);
SkrMachineStatus audit_mapping(SkrMachine *m,uint64_t base,size_t n,unsigned perms,
                               void *p,SkrMachineMmioRead r,SkrMachineMmioWrite w) {
    CHECK(building && !building->owner && p==mapping && r==observed_read && w==observed_write);
    building->owner=mapping;
    building->bus_read=mapping->read;
    building->bus_write=mapping->write;
    return __real_skr_machine_map_mmio(m,base,n,perms,building,audit_read,audit_write);
}
static Trial *start(Audit *a,const uint8_t *ram) {
    CHECK(!building);
    *a=(Audit){0};
    building=a;
    Trial *t=fresh(ram);
    building=NULL;
    CHECK(t==a->owner);
    for (unsigned j=0;j<POLLS;++j) {
        CHECK(!skr_virtio_mmio_poll(&t->f.transport));
        ++t->polls;
    }
    CHECK(cold(t) && !t->mock.capset_reads);
    return t;
}
static void advance(Audit *a,unsigned end_step) {
    GpuFixture *f=&a->owner->f;
    CHECK(a->count<=end_step && end_step<=STEPS);
    for (unsigned i=a->count;i<end_step;++i) {
        Access op=plan[i];
        if (op.write) gpu_mmio(f,op.offset,op.value);
        else CHECK(gpu_mmio_read(f,op.offset)==op.value);
        CHECK(!a->invalid && a->count==i+1);
    }
}
static int canonical(const uint8_t *t,unsigned n) {
    if (n>STEPS) return 0;
    uint8_t exact[STEPS*RECORD]={0};
    for (unsigned i=0;i<n;++i) pack(exact+RECORD*i,plan[i]);
    return !memcmp(exact,t,sizeof exact);
}

static int counters(const SkrVirtioGpu *d,int finished) {
    const SkrVirtioGpuStats *s=&d->stats;
    if (d->failed || d->last_backend_error || s->commands!=(finished?4u:0u) ||
        s->rejected || s->backend_failures || s->fence_waits!=(finished?1u:0u) ||
        s->copied_from_guest || s->copied_to_guest) return 0;
#ifdef SKR_DIAGNOSTIC_GPU_SUBMITS
    SkrVirtioGpuSubmitStats c;
    if (!skr_virtio_gpu_submit_stats(d,&c) || c.completed || c.nonempty || c.payload_bytes ||
        c.resets!=1 || c.overflow) return 0;
#endif
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    SkrVirtioGpuBackingStats b;
    if (!skr_virtio_gpu_backing_stats(d,&b) || b.shadow_bytes || b.sg_bytes || b.total_bytes ||
        b.peak_shadow_bytes || b.peak_sg_bytes || b.peak_total_bytes || b.peak_requested_bytes ||
        b.max_control_bytes!=(finished?32u:0u) || b.max_attach_bytes || b.max_shadow_request ||
        b.max_sg_request || b.attempts || b.completed || b.resets!=1 || b.last_rejection ||
        b.backend_error || b.quarantined || b.overflow) return 0;
    for (unsigned i=0;i<SKR_GPU_BACKING_REJECT_COUNT;++i) if (b.rejected[i]) return 0;
#ifdef SKR_VIRTIO_GPU_SG_LIMIT_BYTES
    if (b.sg_limit_bytes!=33554432) return 0;
#endif
#endif
    return 1;
}
static int ready_to_save(const Audit *a,unsigned stage) {
    if (!a || !a->owner || stage>LAST || a->invalid || a->count!=phases[stage].n ||
        !canonical(a->transcript,a->count)) return 0;
    Phase p=phases[stage];
    const Trial *t=a->owner;
    const GpuFixture *f=&t->f;
    const SkrMachine *machine=&f->machine;
    const SkrMachineRegion *ram=machine->regions,*io=ram+1;
    const SkrVirtioGpu *d=&f->gpu;
    const SkrVirtioMmio *m=&f->transport;
    const SkrVirtioMmioEndpoint *e=&m->endpoint;
    const SkrVirglPresenter *sink=&t->metadata.presenter;
    if (machine->region_count!=2 || ram->base!=GPU_RAM || ram->last!=GPU_RAM+GPU_RAM_SIZE-1 ||
        ram->ram!=f->ram || ram->context || ram->read || ram->write ||
        ram->permissions!=(SKR_MACHINE_READ|SKR_MACHINE_WRITE) || io->permissions!=ram->permissions ||
        io->ram || io->base!=GPU_MMIO || io->last!=GPU_MMIO+SKR_VIRTIO_MMIO_BYTES-1 ||
        io->context!=a || io->read!=audit_read || io->write!=audit_write ||
        !t->read || t->read!=a->bus_read || !t->write || t->write!=a->bus_write ||
        t->touched!=1 || t->io_busy || t->polls!=POLLS || t->reported_failures ||
        t->n!=1 || t->irq[0]!='0' || t->irq[1] || !quiet_pic(&t->pic) ||
        t->mock.capset_reads || t->mock.requested_version || !host_quiet(t,1) ||
        t->metadata.renderer_context || t->metadata.resume_renderer || sink->context ||
        sink->num_scanouts || sink->set_scanout || sink->present || sink->cursor ||
        sink->release || sink->reset || d->machine!=machine || d->transport!=m ||
        m->machine!=machine || m->block || m->set_irq!=irq9 || m->irq_context!=t ||
        e->context!=d || e->device_id!=16 || e->queue_count!=2 || e->config_bytes!=16 ||
        e->offered_features!=SKR_VIRTIO_GPU_F_VIRGL || e->required_features ||
        e->read_config!=config_read || e->write_config!=config_write ||
        e->request!=request || e->reset!=reset || m->queue_selector || m->interrupts ||
        m->config_generation || m->status!=p.status || m->driver_features!=p.features ||
        m->device_feature_selector!=p.device_sel || m->driver_feature_selector!=p.driver_sel ||
        f->published[0] || f->published[1] || !counters(d,0)) return 0;
    for (unsigned i=0;i<SKR_VIRTIO_MMIO_MAX_QUEUES;++i) {
        const SkrVirtioMmioQueue *q=&m->queues[i];
        if (q->ready || q->queue.machine || q->queue.completed ||
            !empty_layout(q->layout) || !empty_layout(q->queue.layout)) return 0;
    }
    for (unsigned i=0;i<SKR_VIRTIO_GPU_MAX_SCANOUTS;++i) {
        SkrVirtioGpuRect r=sink->displays[i];
        if (r.x || r.y || r.width || r.height) return 0;
    }
    for (unsigned i=2;i<SKR_VIRTIO_GPU_MAX_CAPSETS;++i) {
        SkrVirtioGpuCapset c=d->capsets[i];
        if (c.id || c.max_version || c.max_size) return 0;
    }
    return contract(t,0) && d->backend.capset==caps && empty_core(d);
}

/* LE byte image, no C struct representations or host pointers. A separate
 * digest is held by the test. The cut is accepted only in the same profile. */
enum { PROFILE=0
#ifdef SKR_DIAGNOSTIC_GPU_SUBMITS
    +1
#endif
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    +2
#endif
#ifdef SKR_VIRTIO_GPU_SG_LIMIT_BYTES
    +4
#endif
};
typedef struct Image { uint8_t bytes[RAM_AT+GPU_RAM_SIZE]; } Image;
static int save(const Audit *a,unsigned stage,Image *out,uint32_t digest[8]) {
    if (!ready_to_save(a,stage)) return 0;
    uint8_t *p=out->bytes;
    memcpy(p,"VGPUNEG1",8);
    gpu_put(p+8,4,PROFILE);
    gpu_put(p+12,4,stage);
    gpu_put(p+16,8,a->owner->polls);
    memcpy(p+24,a->transcript,sizeof a->transcript);
    memcpy(p+RAM_AT,a->owner->f.ram,GPU_RAM_SIZE);
    sha256(p,sizeof out->bytes,digest);
    return 1;
}
static int restore(Audit *a,const Image *in,unsigned stage,const uint32_t expected[8]) {
    if (!a || a->owner || !in || !expected || stage>LAST) return 0;
    const uint8_t *p=in->bytes;
    uint32_t digest[8];
    sha256(p,sizeof in->bytes,digest);
    if (memcmp(expected,digest,sizeof digest) || memcmp(p,"VGPUNEG1",8) ||
        gpu_get(p+8,4)!=PROFILE || gpu_get(p+12,4)!=stage || gpu_get(p+16,8)!=POLLS ||
        !canonical(p+24,phases[stage].n)) return 0;
    Trial *t=start(a,p+RAM_AT);
    /* Never execute offsets or values from an image. Replay the fixed script
     * only into a pristine destination. Account for the reset exactly once. */
    advance(a,phases[stage].n);
    if (ready_to_save(a,stage) && !memcmp(t->f.ram,p+RAM_AT,GPU_RAM_SIZE)) return 1;
    close_trial(t);
    *a=(Audit){0};
    return 0;
}

typedef struct Result {
    uint8_t states[4][32]; /* digest after each command, before buffers are reused */
    char irq[16];
} Result;
static void response(Trial *t,Result *r,unsigned i) {
    check_irq(t);
    CHECK(t->pic.accepted==i+1 && empty_core(&t->f.gpu));
    uint32_t words[8];
    sha256(t->f.ram,GPU_RAM_SIZE,words);
    for (unsigned j=0;j<8;++j)
        for (unsigned b=0;b<4;++b)
            r->states[i][4*j+b]=(uint8_t)(words[j]>>(24-8*b));
}
static void setup_queue(Audit *a,unsigned q) {
    GpuFixture *f=&a->owner->f;
    uint64_t base=GPU_RAM+q*0x1000;
    /* The guest initializes both split rings only after the cut. */
    CHECK(q<2);
    memset(f->ram+q*0x1000,0,0x1000);
    gpu_mmio(f,0x30,q);
    CHECK(!ready_to_save(a,LAST));
    CHECK(!gpu_mmio_read(f,0x44) && gpu_mmio_read(f,0x34)>=GPU_QUEUE_SIZE);
    gpu_mmio(f,0x38,GPU_QUEUE_SIZE);
    gpu_address(f,0x80,base);
    gpu_address(f,0x90,base+0x200);
    gpu_address(f,0xa0,base+0x400);
    gpu_mmio(f,0x44,1);
    CHECK(gpu_mmio_read(f,0x44)==1 && f->transport.queues[q].queue.machine==&f->machine);
}
static void finish_driver(Audit *a,Result *r) {
    Trial *t=a->owner;
    GpuFixture *f=&t->f;
    CHECK(ready_to_save(a,LAST));
    for (unsigned q=0;q<2;++q) setup_queue(a,q);
    gpu_mmio(f,0x70,15);
    CHECK(gpu_mmio_read(f,0x70)==15 && !skr_virtio_mmio_poll(&f->transport));
    ++t->polls;
    CHECK(!skr_virtio_mmio_irq_pending(&f->transport) && counters(&f->gpu,0) && quiet_pic(&t->pic));
    uint8_t cmd[56];
    gpu_header(cmd,24,GET_DISPLAY,0);
    CHECK(gpu_send(f,cmd,24,408)==OK_DISPLAY);
    CHECK(gpu_get(f->ram+GPU_RESPONSE+32,4)==1280 && gpu_get(f->ram+GPU_RESPONSE+36,4)==720 &&
          gpu_get(f->ram+GPU_RESPONSE+40,4)==1);
    response(t,r,0);
    for (unsigned i=0;i<2;++i) {
        gpu_header(cmd,32,GET_CAPSET,0);
        gpu_put(cmd+24,4,2);
        gpu_put(cmd+28,4,2*i);
        CHECK(gpu_send(f,cmd,32,40)==OK_CAPSET);
        CHECK(t->mock.capset_reads==i+1 && t->mock.requested_version==2*i);
        for (unsigned j=24;j<40;++j) CHECK(f->ram[GPU_RESPONSE+j]==2);
        response(t,r,i+1);
    }
    gpu_header(cmd,56,MOVE_CURSOR,0);
    gpu_put(cmd+28,4,90);
    gpu_put(cmd+32,4,70);
    gpu_prepare(f,1,cmd,56,0);
    CHECK(!gpu_complete(f,1));
    response(t,r,3);
    CHECK(!skr_virtio_mmio_poll(&f->transport));
    ++t->polls;
    CHECK(!strcmp(t->irq,"010101010") && t->polls==POLLS+2 && t->pic.accepted==4 &&
          !t->pic.line_level && !t->pic.master.irr && !t->pic.slave.irr &&
          !f->transport.interrupts && f->transport.status==15 &&
          f->transport.driver_features==BOTH && !f->transport.config_generation &&
          f->transport.queues[0].queue.completed==3 && f->transport.queues[1].queue.completed==1 &&
          t->mock.resets==1 && t->mock.cursors==1 && t->mock.finishes==1 &&
          !t->mock.creates && !t->mock.attaches && !t->mock.submits &&
          empty_core(&f->gpu) && counters(&f->gpu,1) && !ready_to_save(a,LAST));
    memcpy(r->irq,t->irq,sizeof r->irq);
}

static unsigned bad_states(Audit *a) {
    unsigned n=0;
    Trial *t=a->owner;
    SkrVirtioMmio *m=&t->f.transport;
    SkrVirtioGpu *d=&t->f.gpu;
    GpuState *state=d->state;
    CHECK(ready_to_save(a,LAST));
#define CHANGE(x) do { ++(x); CHECK(!ready_to_save(a,LAST)); --(x); \
                       CHECK(ready_to_save(a,LAST)); ++n; } while (0)
    CHANGE(a->invalid); CHANGE(a->count); CHANGE(a->transcript[0]);
    CHANGE(t->io_busy); CHANGE(t->reported_failures); CHANGE(t->polls);
    CHANGE(t->callback_active); CHANGE(t->guest_contexts); CHANGE(t->pending_fences);
    CHANGE(t->cached_imports); CHANGE(t->presentations); CHANGE(t->capture_pending);
    CHANGE(t->metadata.resource_count); CHANGE(t->metadata.sequence);
    CHANGE(t->metadata.presenter.num_scanouts); CHANGE(t->metadata.cursors[0].resource_id);
    CHANGE(t->mock.capset_reads); CHANGE(t->mock.resets); CHANGE(t->mock.finishes);
    CHANGE(t->f.machine.regions[1].base); CHANGE(t->f.machine.regions[0].permissions);
    CHANGE(t->pic.accepted); CHANGE(t->pic.slave.isr); CHANGE(t->pic.slave.irr);
    CHANGE(t->pic.line_level); CHANGE(t->pic.elcr); CHANGE(t->pic.master.imr);
    CHANGE(m->endpoint.offered_features); CHANGE(m->endpoint.required_features);
    CHANGE(m->status); CHANGE(m->driver_features); CHANGE(m->config_generation);
    CHANGE(m->interrupts); CHANGE(m->device_feature_selector); CHANGE(m->driver_feature_selector);
    CHANGE(m->queue_selector); CHANGE(m->queues[0].layout.size); CHANGE(m->queues[1].ready);
    CHANGE(m->queues[1].queue.completed); CHANGE(m->queues[0].queue.layout.descriptors);
    CHANGE(t->f.published[1]); CHANGE(d->capsets[0].max_size); CHANGE(d->displays[0].width);
    CHANGE(d->enabled); CHANGE(d->events); CHANGE(d->limits.contexts); CHANGE(d->failed);
    CHANGE(d->stats.commands); CHANGE(d->stats.fence_waits); CHANGE(d->stats.rejected);
    CHANGE(state->contexts[0]); CHANGE(state->resources[0].create.id);
    CHANGE(state->resources[0].entry_count); CHANGE(state->estimated_size); CHANGE(state->backing_size);
#ifdef SKR_DIAGNOSTIC_GPU_SUBMITS
    CHANGE(state->submits.resets); CHANGE(state->submits.completed); CHANGE(state->submits.nonempty);
    CHANGE(state->submits.payload_bytes); CHANGE(state->submits.overflow);
#endif
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    CHANGE(state->backing.resets); CHANGE(state->backing.attempts);
    CHANGE(state->backing.max_control_bytes); CHANGE(state->backing.peak_total_bytes);
    CHANGE(state->backing.rejected[SKR_GPU_BACKING_BACKEND]); CHANGE(state->backing.overflow);
#endif
#undef CHANGE
    t->evidence_known=0; CHECK(!ready_to_save(a,LAST)); t->evidence_known=1;
    d->backend.capset=drift; CHECK(!ready_to_save(a,LAST)); d->backend.capset=caps;
    m->queues[0].queue.machine=&t->f.machine;
    CHECK(!ready_to_save(a,LAST)); m->queues[0].queue.machine=NULL;
    CHECK(ready_to_save(a,LAST));
    return n+3;
}

static void bad_history(unsigned which,const uint8_t *ram) {
    Audit a;
    Trial *t=start(&a,ram);
    GpuFixture *f=&t->f;
    switch (which) {
    case 0: /* QueueSel=0 is invisible in a final register dump. */
        advance(&a,STEPS);
        gpu_mmio(f,0x30,0);
        CHECK(!f->transport.queue_selector && !f->gpu.stats.commands);
        break;
    case 1:
        advance(&a,STEPS);
        CHECK(skr_machine_write_le(&f->machine,GPU_MMIO+0x70,4,15)==SKR_MACHINE_DEVICE_FAULT);
        CHECK(f->transport.status==11 && !f->transport.interrupts);
        break;
    case 2:
        advance(&a,STEPS);
        gpu_mmio(f,0x14,0); gpu_mmio(f,0x14,1);
        CHECK(f->transport.device_feature_selector==1);
        break;
    case 3: /* Same final registers and number of successful accesses. */
        CHECK(gpu_mmio_read(f,4)==2 && gpu_mmio_read(f,0)==SKR_VIRTIO_MMIO_MAGIC);
        advance(&a,STEPS);
        CHECK(a.count==STEPS && !a.invalid && !canonical(a.transcript,STEPS));
        break;
    case 4:
        advance(&a,18);
        gpu_mmio(f,0x70,11); /* omitted VERSION_1 */
        CHECK(gpu_mmio_read(f,0x70)==3);
        break;
    case 5:
        advance(&a,17);
        gpu_mmio(f,0x20,3); /* extra feature */
        gpu_mmio(f,0x24,1); gpu_mmio(f,0x20,1); gpu_mmio(f,0x70,11);
        CHECK(gpu_mmio_read(f,0x70)==3);
        break;
    case 6:
        advance(&a,STEPS);
        gpu_mmio(f,0x70,0);
        CHECK(t->mock.resets==2 && !f->gpu.stats.commands && !f->transport.status);
        break;
    case 7:
        advance(&a,STEPS);
        CHECK(skr_virtio_gpu_set_display(&f->gpu,0,(SkrVirtioGpuRect){0,0,1280,720},1));
        CHECK(f->transport.config_generation==1 && !f->transport.interrupts);
        break;
    case 8:
        advance(&a,STEPS);
        gpu_mmio(f,0x50,0); /* no command dispatched */
        CHECK(!f->gpu.stats.commands);
        break;
    case 9:
        advance(&a,STEPS);
        CHECK(skr_machine_write_le(&f->machine,GPU_MMIO+0x20,4,1)==SKR_MACHINE_DEVICE_FAULT);
        CHECK(f->transport.driver_features==BOTH);
        break;
    case 10: /* Valid transport negotiation, different GPU feature set. */
        advance(&a,17);
        gpu_mmio(f,0x20,0);
        advance(&a,STEPS);
        CHECK(f->transport.status==11 && f->transport.driver_features==SKR_VIRTIO_MMIO_F_VERSION_1);
        break;
    case 11:
        advance(&a,STEPS);
        setup_queue(&a,0);
        CHECK(skr_machine_write_le(&f->machine,GPU_MMIO+0x70,4,15)==SKR_MACHINE_DEVICE_FAULT);
        CHECK(f->transport.status==11 && !f->gpu.stats.commands);
        break;
    default: CHECK(0);
    }
    for (unsigned j=0;j<=LAST;++j) CHECK(!ready_to_save(&a,j));
    close_trial(t);
}

static unsigned damaged_images(Image *img,const uint32_t seal[8]) {
    Audit dest={0};
    uint32_t changed[8];
    /* A fresh digest cannot make a malformed protocol valid. */
    const unsigned offsets[]={0,8,12,16,24,25,27,24+RECORD*17+3,24+RECORD*26};
    for (unsigned j=0;j<COUNT(offsets);++j) {
        img->bytes[offsets[j]]^=1;
        sha256(img->bytes,sizeof img->bytes,changed);
        CHECK(!restore(&dest,img,LAST,changed) && !dest.owner);
        img->bytes[offsets[j]]^=1;
    }
    img->bytes[RAM_AT+100]^=1;
    CHECK(!restore(&dest,img,LAST,seal) && !dest.owner);
    img->bytes[RAM_AT+100]^=1;
    CHECK(!restore(&dest,img,LAST-1,seal) && !dest.owner);
    CHECK(!restore(&dest,img,LAST,NULL) && !dest.owner);
    return COUNT(offsets)+3;
}

int main(void) {
    static uint8_t ram[GPU_RAM_SIZE];
    static Image image,again;
    for (unsigned i=0;i<GPU_RAM_SIZE;++i) ram[i]=(uint8_t)(7+13*i);
    Audit control;
    Trial *direct=start(&control,ram);
    advance(&control,STEPS);
    Result expected;
    finish_driver(&control,&expected);
    unsigned state_refusals=0, image_refusals=0;
    for (unsigned stage=0;stage<=LAST;++stage) {
        Audit source,dest={0};
        Trial *left=start(&source,ram);
        advance(&source,phases[stage].n);
        if (stage==LAST) state_refusals=bad_states(&source);
        uint32_t seal[8],check[8];
        CHECK(save(&source,stage,&image,seal));
        if (stage==LAST) image_refusals=damaged_images(&image,seal);
        CHECK(!restore(&source,&image,stage,seal));
        CHECK(restore(&dest,&image,stage,seal));
        Trial *right=dest.owner;
        CHECK(left!=right && left->f.ram!=right->f.ram &&
              left->f.gpu.state!=right->f.gpu.state && right->f.gpu.state!=direct->f.gpu.state);
        CHECK(save(&dest,stage,&again,check));
        CHECK(!memcmp(seal,check,sizeof seal) && !memcmp(image.bytes,again.bytes,sizeof image.bytes));
        close_trial(left); /* The resumed device must survive destruction of the source. */
        advance(&dest,STEPS);
        Result actual;
        finish_driver(&dest,&actual);
        CHECK(!memcmp(actual.states,expected.states,sizeof actual.states) &&
              !strcmp(actual.irq,expected.irq) && !memcmp(right->f.ram,direct->f.ram,GPU_RAM_SIZE));
        close_trial(right);
    }
    for (unsigned i=0;i<HISTORY_CASES;++i) bad_history(i,ram);
    printf("stages=%u accesses=%u status=11 selectors=1,1 features=%016" PRIx64
           " resets=1 queue_bindings=0 cut_commands=0 cut_IRQ9=0\n",
           (unsigned)COUNT(phases),STEPS,BOTH);
    printf("state_refusals=%u image_refusals=%u occupied_destination_refusals=%u history_refusals=%u\n",
           state_refusals,image_refusals,(unsigned)COUNT(phases),HISTORY_CASES);
    printf("polls=5 replies=4 controlq=3 cursorq=1 IRQ9=%s accepts=4 submits=0 "
           "RAM=%u sha256=",expected.irq,GPU_RAM_SIZE);
    for (unsigned j=0;j<32;++j) printf("%02x",expected.states[3][j]);
    puts(" PASS");
    close_trial(direct);
    return 0;
}
