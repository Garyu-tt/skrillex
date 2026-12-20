/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * One synthetic pre-driver cut. Only the portable VirtIO model and its
 * contract double are linked. The production VirGL/EGL adapter is absent.
 */
#include "replay_gpu.h"
#include "virtio_gpu_virgl.h" /* data layout only */
#define main original_contract_double_entry
#define attach mock_attach
#include "virtio_gpu_regression.c"
#undef attach
#undef main
#include "virtio_gpu.c" /* white-box inspection of caller-owned test state */
#include "linux_direct_sha256.h"

#ifdef NDEBUG
#error Assertions in the shared fixture must be enabled
#endif
#define CHECK(test) do { if (!(test)) { fprintf(stderr,"line %d: %s\n",__LINE__,#test); exit(1); } } while (0)
enum { POLLS = 3, IRQ_BIT = 1u << REPLAY_GPU_IRQ, SLAVE_BIT = 1u << (REPLAY_GPU_IRQ-8) };

typedef struct Trial {
    GpuFixture f;
    Mock mock;
    SkrX64Pic8259 pic;
    unsigned io_busy, touched;
    uint64_t polls, reported_failures;
    SkrMachineMmioRead read;
    SkrMachineMmioWrite write;
    char irq[16]; unsigned n;
    /* Additional synthetic rejection signals. No renderer is instantiated. */
    SkrVirglAdapter metadata;
    unsigned evidence_known, guest_contexts, pending_fences, cached_imports, presentations;
    unsigned host_error, capture_pending, callback_active;
} Trial;

/* Sticky first-access evidence at bus dispatch. Failed accesses count too.
 * A selector can be changed back and a status can be reset. Polling an
 * inactive device through the host service is not guest MMIO. */
static Trial *mapping;
static int observed_read(void *opaque,uint64_t off,uint8_t *p,size_t width) {
    Trial *t=opaque;
    t->touched=1; ++t->io_busy;
    int ok=t->read(&t->f.transport,off,p,width);
    --t->io_busy;
    return ok;
}
static int observed_write(void *opaque,uint64_t off,const uint8_t *p,size_t width) {
    Trial *t=opaque;
    t->touched=1; ++t->io_busy;
    int ok=t->write(&t->f.transport,off,p,width);
    --t->io_busy;
    return ok;
}
SkrMachineStatus __real_skr_machine_map_mmio(SkrMachine *,uint64_t,size_t,unsigned,
                                              void *,SkrMachineMmioRead,SkrMachineMmioWrite);
SkrMachineStatus __wrap_skr_machine_map_mmio(SkrMachine *m,uint64_t addr,size_t n,unsigned perms,
                                             void *owner,SkrMachineMmioRead r,SkrMachineMmioWrite w) {
    CHECK(mapping && m==&mapping->f.machine && owner==&mapping->f.transport &&
          addr==GPU_MMIO && n==SKR_VIRTIO_MMIO_BYTES && r && w);
    mapping->read=r; mapping->write=w;
    return __real_skr_machine_map_mmio(m,addr,n,perms,mapping,observed_read,observed_write);
}

static void irq9(void *opaque,unsigned level) {
    Trial *t=opaque;
    CHECK(level<=1 && t->n+1<sizeof t->irq);
    t->irq[t->n++]=(char)('0'+level); t->irq[t->n]=0;
    CHECK(skr_x64_pic8259_set_irq(&t->pic,REPLAY_GPU_IRQ,level));
}
static void pic_out(Trial *t,uint16_t port,uint32_t value) {
    CHECK(skr_x64_pic8259_port_io(&t->pic,port,1,1,&value)==SKR_MACHINE_OK);
}
static int idle_chip(const SkrX64Pic8259Chip *c,unsigned mask,unsigned base) {
    return c->imr==mask && c->vector_base==base && c->lowest_priority==7 &&
           !(c->irr || c->isr || c->init_step || c->expect_icw4 || c->single ||
             c->auto_eoi || c->read_isr);
}
static int quiet_pic(const SkrX64Pic8259 *p) {
    return !p->line_level && !p->accepted && p->elcr==IRQ_BIT &&
           idle_chip(&p->master,0xfb,0x08) && idle_chip(&p->slave,0xfd,0x70);
}
static Trial *fresh(const uint8_t *synthetic_ram) {
    Trial *t=calloc(1,sizeof *t); CHECK(t);
    GpuFixture *f=&t->f;
    if (synthetic_ram) memcpy(f->ram,synthetic_ram,GPU_RAM_SIZE);
    CHECK(skr_machine_map_ram(&f->machine,GPU_RAM,f->ram,GPU_RAM_SIZE,
                              SKR_MACHINE_READ|SKR_MACHINE_WRITE)==SKR_MACHINE_OK);
    skr_x64_pic8259_init(&t->pic);
    pic_out(t,SKR_X64_PIC8259_MASTER_DATA,0xfb);
    pic_out(t,SKR_X64_PIC8259_SLAVE_DATA,0xfd);
    pic_out(t,SKR_X64_PIC8259_SLAVE_ELCR,SLAVE_BIT);
    t->mock.fixture=f;
    t->evidence_known=1; t->metadata.timeout_ms=5000;
    /* Match replay_gpu_attach order. set_display runs before transport map. */
    CHECK(skr_virtio_gpu_init(&f->gpu,&f->machine,&f->transport,backend(&t->mock),
                              skr_virtio_gpu_default_limits(),1));
    CHECK(skr_virtio_gpu_set_display(&f->gpu,0,(SkrVirtioGpuRect){0,0,1280,720},1));
    mapping=t;
    CHECK(skr_virtio_mmio_map_device(&f->transport,&f->machine,GPU_MMIO,
                                     skr_virtio_gpu_endpoint(&f->gpu))==SKR_MACHINE_OK);
    mapping=NULL;
    /* Connecting drives the line low. Reject prior IRQ evidence before that. */
    CHECK(quiet_pic(&t->pic));
    skr_virtio_mmio_connect_irq(&f->transport,irq9,t);
    return t;
}
static void close_trial(Trial *t) {
    skr_virtio_mmio_connect_irq(&t->f.transport,NULL,NULL);
    skr_virtio_gpu_cleanup(&t->f.gpu);
    free(t);
}

static int empty_layout(SkrVirtioSplitLayout l) {
    return !(l.descriptors || l.available || l.used || l.size);
}
static int empty_core(const SkrVirtioGpu *d) {
    const GpuState *s=d->state;
    if (!s || !s->resources || !s->contexts || s->backing_size || s->estimated_size) return 0;
    for (unsigned i=0;i<d->limits.contexts;++i) if (s->contexts[i]) return 0;
    for (unsigned i=0;i<d->limits.resources;++i) {
        const Resource *r=&s->resources[i];
        const SkrVirtioGpuResourceCreate *c=&r->create;
        if (c->id || c->target || c->format || c->bind || c->width || c->height ||
            c->depth || c->array_size || c->last_level || c->samples || c->flags ||
            r->contexts || r->entries || r->entry_count || r->shadow ||
            r->backing_size || r->estimated_size) return 0;
    }
    return 1;
}
static int host_quiet(const Trial *t) {
    const SkrVirglAdapter *v=&t->metadata;
    const Mock *m=&t->mock;
    if (t->evidence_known!=1 || t->guest_contexts || t->pending_fences || t->cached_imports ||
        t->presentations || t->host_error || t->capture_pending || t->callback_active ||
        v->resources || v->resource_count || v->backings || v->sequence || v->waiting ||
        v->completed || v->restore_error || v->timeout_ms!=5000 ||
        m->fixture!=&t->f || m->creates || m->attaches || m->submits || m->finishes || m->resets || m->cursors ||
        m->scanouts || m->timeout || m->fail_create || m->mutate_query || m->check_private) return 0;
    for (unsigned i=0;i<SKR_VIRTIO_GPU_MAX_SCANOUTS;++i) {
        const SkrVirtioGpuCursor *c=&v->cursors[i];
        const SkrVirtioGpuRect *r=&v->scanouts[i].source;
        if (v->scanouts[i].resource_id || r->x || r->y || r->width || r->height ||
            c->scanout || c->resource_id || c->x || c->y || c->hot_x || c->hot_y || c->update)
            return 0;
    }
    for (unsigned i=0;i<16;++i) if (m->shadow[i] || m->sizes[i] || m->uploaded[i]) return 0;
    return 1;
}

static SkrVirtioGpuResult drift(void *opaque,uint32_t id,uint32_t v,uint8_t *p,size_t n);
static int contract(const Trial *t) {
    const SkrVirtioGpu *d=&t->f.gpu;
    SkrVirtioGpuLimits l=skr_virtio_gpu_default_limits();
#define SAME(x) (l.x==d->limits.x)
    if (!(SAME(resources) && SAME(contexts) && SAME(backing_entries) && SAME(command_bytes) &&
          SAME(capset_bytes) && SAME(backing_bytes) && SAME(total_backing_bytes) &&
          SAME(resource_bytes) && SAME(total_resource_bytes))) return 0;
#undef SAME
    const SkrVirtioGpuBackend *b=&d->backend;
    if (b->num_capsets!=2 || b->context!=&t->mock || b->capset_info!=info ||
        (b->capset!=caps && b->capset!=drift) || b->context_create!=ctx_create ||
        b->context_destroy!=ctx_destroy || b->context_resource!=ctx_resource ||
        b->resource_create!=create || b->resource_unref!=detach || b->attach_backing!=mock_attach ||
        b->detach_backing!=detach || b->transfer!=transfer || b->submit!=submit ||
        b->finish!=finish || b->reset!=reset_backend || b->scanout!=scanout ||
        b->flush!=flush || b->cursor!=cursor ||
        d->num_scanouts!=1 || d->enabled!=1 || d->events!=1) return 0;
    const SkrVirtioGpuRect *r=&d->displays[0];
    if (r->x || r->y || r->width!=1280 || r->height!=720) return 0;
    for (unsigned i=1;i<SKR_VIRTIO_GPU_MAX_SCANOUTS;++i) {
        r=&d->displays[i];
        if (r->x || r->y || r->width || r->height) return 0;
    }
    /* Compare each supported synthetic capability payload, not just its id. */
    for (uint32_t i=0;i<2;++i) {
        const SkrVirtioGpuCapset *c=&d->capsets[i];
        if (c->id!=i+1 || c->max_version!=i+1 || c->max_size!=16) return 0;
        for (uint32_t version=1;version<=c->max_version;++version) {
            uint8_t cap[16]={0};
            if (d->backend.capset(d->backend.context,c->id,version,cap,sizeof cap)!=SKR_VIRTIO_GPU_OK)
                return 0;
            for (size_t j=0;j<sizeof cap;++j) if (cap[j]!=i+1) return 0;
        }
    }
    return 1;
}

static int cold(const Trial *t) {
    const GpuFixture *f=&t->f;
    const SkrVirtioGpu *d=&f->gpu;
    const SkrVirtioMmio *m=&f->transport;
    const SkrVirtioGpuStats *s=&d->stats;
    const SkrVirtioMmioEndpoint *e=&m->endpoint;
    if (t->touched || t->io_busy || t->reported_failures || t->polls!=POLLS ||
        !t->read || !t->write || !host_quiet(t) || d->machine!=&f->machine || d->transport!=m ||
        m->machine!=&f->machine || m->block || m->set_irq!=irq9 || m->irq_context!=t ||
        e->context!=d || e->device_id!=16 || e->queue_count!=2 || e->config_bytes!=16 ||
        e->offered_features!=SKR_VIRTIO_GPU_F_VIRGL || e->required_features ||
        e->read_config!=config_read || e->write_config!=config_write ||
        e->reset!=reset || e->request!=request ||
        m->status || m->driver_features || m->device_feature_selector ||
        m->driver_feature_selector || m->queue_selector || m->interrupts || m->config_generation ||
        t->n!=1 || strcmp(t->irq,"0") || !quiet_pic(&t->pic) ||
        f->published[0] || f->published[1] ||
        d->failed || d->last_backend_error || s->commands || s->rejected || s->backend_failures ||
        s->fence_waits || s->copied_from_guest || s->copied_to_guest) return 0;
    for (unsigned i=0;i<SKR_VIRTIO_MMIO_MAX_QUEUES;++i) {
        const SkrVirtioMmioQueue *q=&m->queues[i];
        if (q->ready || q->queue.machine || q->queue.completed ||
            !empty_layout(q->layout) || !empty_layout(q->queue.layout)) return 0;
    }
#ifdef SKR_DIAGNOSTIC_GPU_SUBMITS
    SkrVirtioGpuSubmitStats c;
    if (!skr_virtio_gpu_submit_stats(d,&c) || c.completed || c.nonempty || c.payload_bytes ||
        c.resets || c.overflow) return 0;
#endif
    return contract(t) && empty_core(d);
}

/* This cut has no mutable modeled GPU data to serialize. Preserve the host
 * poll counter separately. All other admitted values are fixed by cold(). */
typedef struct Cut {
    uint8_t ram[GPU_RAM_SIZE], polls[8];
} Cut;
static void capture_cold(Trial *t,Cut *c) {
    CHECK(cold(t));
    memcpy(c->ram,t->f.ram,sizeof c->ram);
    gpu_put(c->polls,8,t->polls);
}
static Trial *restore_cold(const Cut *c,const uint32_t expected_ram[8]) {
    uint32_t words[8]; sha256(c->ram,sizeof c->ram,words);
    if (gpu_get(c->polls,8)!=POLLS || memcmp(words,expected_ram,sizeof words)) return NULL;
    Trial *t=fresh(c->ram);
    CHECK(!t->polls);
    t->polls=gpu_get(c->polls,8);
    if (cold(t)) return t;
    close_trial(t);
    return NULL;
}
static void check_irq(Trial *t) {
    uint8_t vector;
    CHECK(gpu_mmio_read(&t->f,0x60)==1 && skr_virtio_mmio_irq_pending(&t->f.transport));
    CHECK(skr_x64_pic8259_peek(&t->pic,&vector) && vector==0x71);
    CHECK(skr_x64_pic8259_accept(&t->pic,vector));
    CHECK(t->pic.master.isr==4 && t->pic.slave.isr==SLAVE_BIT);
    gpu_mmio(&t->f,0x64,1);
    pic_out(t,SKR_X64_PIC8259_SLAVE_COMMAND,0x20);
    pic_out(t,SKR_X64_PIC8259_MASTER_COMMAND,0x20);
    CHECK(!(t->pic.line_level || t->pic.master.isr || t->pic.slave.isr));
    CHECK(!skr_virtio_mmio_irq_pending(&t->f.transport) && !skr_x64_pic8259_peek(&t->pic,&vector));
}
static void first_driver(Trial *t) {
    GpuFixture *f=&t->f;
    CHECK(cold(t));
    CHECK(gpu_mmio_read(f,8)==16 && gpu_mmio_read(f,0x100)==1 && !gpu_mmio_read(f,0xfc));
    CHECK(t->touched && !cold(t));
    for (unsigned q=0;q<2;++q) gpu_put(f->ram+q*0x1000u+0x200,4,0);
    gpu_negotiate(f,1);
    CHECK(f->transport.driver_features==(SKR_VIRTIO_MMIO_F_VERSION_1|SKR_VIRTIO_GPU_F_VIRGL));
    uint8_t p[56];
    gpu_header(p,24,GET_DISPLAY,0); CHECK(gpu_send(f,p,24,408)==OK_DISPLAY);
    CHECK(gpu_get(f->ram+GPU_RESPONSE+32,4)==1280 && gpu_get(f->ram+GPU_RESPONSE+36,4)==720 &&
          gpu_get(f->ram+GPU_RESPONSE+40,4)==1);
    check_irq(t);
    gpu_header(p,32,GET_CAPSET,0); gpu_put(p+24,4,2); gpu_put(p+28,4,2);
    CHECK(gpu_send(f,p,32,40)==OK_CAPSET);
    for (unsigned i=24;i<40;++i) CHECK(f->ram[GPU_RESPONSE+i]==2);
    check_irq(t);
    gpu_header(p,56,MOVE_CURSOR,0); gpu_put(p+28,4,90); gpu_put(p+32,4,70);
    gpu_prepare(f,1,p,56,0); CHECK(gpu_complete(f,1)==0 && t->mock.cursors==1);
    check_irq(t);
    CHECK(!strcmp(t->irq,"0101010") && t->pic.accepted==3 &&
          f->gpu.stats.commands==3 && f->gpu.stats.fence_waits==1);
    CHECK(t->mock.resets==1 && t->mock.finishes==1 && !f->gpu.stats.rejected);
    CHECK(f->transport.queues[0].queue.completed==2 && f->transport.queues[1].queue.completed==1);
    CHECK(!skr_virtio_mmio_poll(&f->transport)); ++t->polls;
    CHECK(t->polls==4 && !cold(t));
}
static SkrVirtioGpuResult drift(void *opaque,uint32_t id,uint32_t v,uint8_t *p,size_t n) {
    SkrVirtioGpuResult result=caps(opaque,id,v,p,n);
    if (id==2 && v==1) p[7]^=1;
    return result;
}

static unsigned negatives(Trial *t) {
    unsigned n=0;
    SkrVirtioMmio *m=&t->f.transport;
    SkrVirtioGpu *d=&t->f.gpu;
    GpuState *state=d->state;
#define CHANGE(x,bad) do { ++(x); CHECK(!(bad)); --(x); CHECK(cold(t)); ++n; } while (0)
#define ALTER(x) CHANGE(x,cold(t))
    ALTER(t->polls); ALTER(t->reported_failures); ALTER(t->io_busy); ALTER(t->touched);
    ALTER(t->pic.accepted); ALTER(t->pic.master.isr); ALTER(t->pic.slave.vector_base);
    ALTER(t->callback_active); ALTER(t->guest_contexts); ALTER(t->pending_fences);
    ALTER(t->cached_imports); ALTER(t->presentations); ALTER(t->host_error); ALTER(t->capture_pending);
    t->evidence_known=0; CHECK(!cold(t)); t->evidence_known=1; ++n;
    ALTER(t->metadata.sequence); ALTER(t->metadata.waiting); ALTER(t->metadata.completed);
    ALTER(t->metadata.resource_count); ALTER(t->metadata.scanouts[0].resource_id);
    ALTER(t->metadata.cursors[0].x); ALTER(t->metadata.restore_error);
    ALTER(m->driver_features); ALTER(m->status); ALTER(m->config_generation); ALTER(m->interrupts);
    ALTER(m->queue_selector); ALTER(m->device_feature_selector); ALTER(m->driver_feature_selector);
    ALTER(m->queues[0].layout.size); ALTER(m->queues[1].ready); ALTER(m->queues[1].queue.completed);
    ALTER(m->queues[0].queue.layout.used);
    ALTER(d->events); ALTER(d->enabled); ALTER(d->displays[0].height);
    ALTER(d->displays[1].width);
    ALTER(d->capsets[1].max_size); ALTER(d->limits.backing_bytes);
    d->backend.capset=drift; CHECK(!cold(t)); d->backend.capset=caps; ++n;
    ALTER(d->stats.commands); ALTER(d->stats.rejected); ALTER(d->stats.backend_failures);
    ALTER(d->stats.fence_waits); ALTER(d->stats.copied_from_guest); ALTER(d->stats.copied_to_guest);
    ALTER(d->failed); ALTER(d->last_backend_error);
    ALTER(state->contexts[0]); ALTER(state->resources[0].create.id);
    ALTER(state->resources[0].entry_count); ALTER(state->estimated_size); ALTER(state->backing_size);
#ifdef SKR_DIAGNOSTIC_GPU_SUBMITS
    ALTER(state->submits.completed); ALTER(state->submits.nonempty); ALTER(state->submits.payload_bytes);
    ALTER(state->submits.resets); ALTER(state->submits.overflow);
#endif
#undef ALTER
#undef CHANGE
    t->pic.line_level=IRQ_BIT; CHECK(!cold(t)); t->pic.line_level=0;
    t->pic.slave.irr=SLAVE_BIT; CHECK(!cold(t)); t->pic.slave.irr=0;
    t->pic.slave.isr=SLAVE_BIT; CHECK(!cold(t)); t->pic.slave.isr=0;
    CHECK(cold(t));
    return n+3;
}

int main(void) {
    Trial *a=fresh(NULL);
    for (unsigned i=0;i<GPU_RAM_SIZE;++i) a->f.ram[i]=(uint8_t)(7+13*i);
    for (unsigned i=0;i<POLLS;++i) {
        CHECK(!skr_virtio_mmio_poll(&a->f.transport));
        ++a->polls;
    }
    CHECK(cold(a));
    unsigned refusals=negatives(a);
    Cut c; capture_cold(a,&c);
    uint32_t expected_ram[8]; sha256(a->f.ram,GPU_RAM_SIZE,expected_ram);
    c.ram[100]^=1; CHECK(!restore_cold(&c,expected_ram)); c.ram[100]^=1;
    c.polls[7]^=1; CHECK(!restore_cold(&c,expected_ram)); c.polls[7]^=1;
    Trial *b=restore_cold(&c,expected_ram);
    CHECK(b && cold(b) && a->f.gpu.state!=b->f.gpu.state && a->f.ram!=b->f.ram);
    CHECK(!memcmp(a->f.ram,b->f.ram,GPU_RAM_SIZE));
    printf("cut=before_first_guest_access status=0 events=1 generation=0 IRQ9=0 polls=%u "
           "commands=0 isolated_refusals=%u\n",(unsigned)b->polls,refusals);

    Trial *probe=restore_cold(&c,expected_ram); CHECK(probe);
    gpu_mmio(&probe->f,0x14,1); gpu_mmio(&probe->f,0x14,0);
    CHECK(!probe->f.transport.device_feature_selector && probe->touched && !cold(probe));
    CHECK(!probe->f.transport.status && !probe->f.gpu.stats.commands && probe->f.gpu.events==1);
    close_trial(probe);
    Trial *rst=restore_cold(&c,expected_ram); CHECK(rst);
    gpu_mmio(&rst->f,0x70,0);
    CHECK(!rst->f.transport.status && !rst->f.gpu.stats.commands && !rst->f.gpu.events);
    CHECK(rst->mock.resets==1 && !cold(rst));
#ifdef SKR_DIAGNOSTIC_GPU_SUBMITS
    SkrVirtioGpuSubmitStats after;
    CHECK(skr_virtio_gpu_submit_stats(&rst->f.gpu,&after) && after.resets==1 && !after.completed);
#endif
    close_trial(rst);
    Trial *changed=restore_cold(&c,expected_ram); CHECK(changed);
    CHECK(skr_virtio_gpu_set_display(&changed->f.gpu,0,(SkrVirtioGpuRect){0,0,1280,720},1));
    CHECK(!changed->touched && !changed->f.transport.status && !changed->f.transport.interrupts &&
          changed->f.transport.config_generation==1 && !cold(changed));
    close_trial(changed);

    first_driver(a); first_driver(b);
    CHECK(!memcmp(a->f.ram,b->f.ram,GPU_RAM_SIZE));
    CHECK(!strcmp(a->irq,b->irq) && a->polls==b->polls);
    uint32_t words[8]; sha256(b->f.ram,GPU_RAM_SIZE,words);
    printf("polls_after=%u controlq=2 cursorq=1 commands=3 IRQ9=%s PIC_accept_ACK_EOI=3 equal_RAM=%u sha256=",
           (unsigned)b->polls,b->irq,GPU_RAM_SIZE);
    for (unsigned i=0;i<8;++i) printf("%08x",words[i]);
    puts("");

    gpu_create_context(&b->f,1);
    gpu_create_resource(&b->f,1,0,64,16,64,1);
    CHECK(gpu_attach(&b->f,1,GPU_RAM+GPU_BACKING,64)==OK_NODATA);
    CHECK(!empty_core(&b->f.gpu) && !cold(b) && b->mock.shadow[1]);
    gpu_mmio(&b->f,0x70,0);
    CHECK(empty_core(&b->f.gpu) && !b->mock.shadow[1] && !cold(b));
    CHECK(!b->f.transport.status && b->f.gpu.stats.commands==6);
    puts("changed_RAM=refused changed_polls=refused selector_roundtrip=refused reset_only=refused "
         "display_after_map=refused active_backing=refused post_reset=refused PASS");
    close_trial(b); close_trial(a);
    return 0;
}
