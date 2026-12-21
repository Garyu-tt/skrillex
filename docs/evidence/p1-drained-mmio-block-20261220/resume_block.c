/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Single-threaded white-box experiment. Reuse the earlier synthetic media,
 * descriptor builder and uninterrupted MMIO path. No emulator/host image.
 */
#define main earlier_rebind_test
#include "rebind_block.c"
#undef main
#include "replay_disk.h"            /* fixed base and IRQ only */
#include "virtio_mmio.c"            /* inspect transport-owned callbacks */
#include "linux_direct_sha256.h"

_Static_assert(REPLAY_DISK_BASE == MMIO && REPLAY_DISK_IRQ == 5, "unexpected block route");
enum { BIT = 1u << REPLAY_DISK_IRQ, VECTOR = 8+REPLAY_DISK_IRQ, RW = SKR_MACHINE_READ|SKR_MACHINE_WRITE };
#define RO SKR_VIRTIO_BLOCK_F_RO
#define FEATURES (SKR_VIRTIO_MMIO_F_VERSION_1 | RO)
typedef struct Trial {
    Branch b;
    SkrX64Pic8259 pic;
    unsigned drives;
    char trace[24];
} Trial;

/* The caller supplies independent evidence for the stopped generation, the
 * medium, the scheduling policy and the exact record. No ABI bytes on wire. */
typedef struct Owner {
    uint64_t epoch;
    unsigned polling, stopped;
    uint8_t medium[32];
} Owner;
enum {
    TAG=0, EPOCH=8, MMIO_BASE=16, RAM_BASE=24, RAM_SIZE=32, MMIO_SIZE=36, IRQ=40,
    SECTOR_SIZE=44, CAPACITY=48, DEVICE=56, COUNT=60, CONFIG=62, OFFER=64, REQUIRE=72,
    NEGOTIATED=80, DEV_SEL=88, DRV_SEL=92, QUEUE_SEL=96, DEVICE_STATUS=100,
    INTERRUPTS=104, GENERATION=108, READY=112, SIZE=116, CURSOR=118, TABLE=120,
    AVAILABLE=128, USED_RING=136, MASTER=144, SLAVE=154, LEVEL=164, ELCR=166,
    ACCEPTED=168, POLLING=176, RAM_HASH=180, MEDIA_HASH=212, WIRE=244
};
typedef struct Record { uint8_t bytes[WIRE]; } Record;

static void sum(const uint8_t *data, size_t n, uint8_t dst[32]) {
    uint32_t words[8];
    sha256(data,n,words);
    for (unsigned i=0;i<32;i++) dst[i]=(uint8_t)(words[i/4] >> (24-8*(i%4)));
}
static int same_digest(const uint8_t *data, size_t n, const uint8_t expected[32]) {
    uint8_t h[32]; sum(data,n,h);
    return !memcmp(h,expected,32);
}
static uint64_t word(const uint8_t *p, unsigned n) {
    uint64_t x=0;
    for (unsigned i=0;i<n;++i) x |= (uint64_t)p[i] << (8*i);
    return x;
}
static void irq5(void *opaque, unsigned high) {
    Trial *t=opaque;
    CHECK(high<=1 && t->drives+1<sizeof t->trace);
    t->trace[t->drives++]=(char)('0'+high);
    CHECK(skr_x64_pic8259_set_irq(&t->pic,REPLAY_DISK_IRQ,high));
}
static void port(Trial *t, uint16_t p, uint32_t v) {
    CHECK(skr_x64_pic8259_port_io(&t->pic,p,1,1,&v)==SKR_MACHINE_OK);
}
static void pack_chip(uint8_t *p, const SkrX64Pic8259Chip *c) {
    p[0]=c->irr; p[1]=c->isr; p[2]=c->imr; p[3]=c->vector_base; p[4]=c->lowest_priority;
    p[5]=c->init_step; p[6]=c->expect_icw4; p[7]=c->single; p[8]=c->auto_eoi; p[9]=c->read_isr;
}
static SkrX64Pic8259Chip unpack_chip(const uint8_t *p) {
    return (SkrX64Pic8259Chip){.irr=p[0],.isr=p[1],.imr=p[2],.vector_base=p[3],
        .lowest_priority=p[4],.init_step=p[5],.expect_icw4=p[6],.single=p[7],
        .auto_eoi=p[8],.read_isr=p[9]};
}
static int allowed_pic(const SkrX64Pic8259 *p, unsigned high) {
    /* Only IRQ5 is unmasked. A latched edge may survive a low line.
     * With level-triggering IRR tracks the asserted line outside service. */
    const SkrX64Pic8259Chip *m=&p->master;
    uint8_t a[10], b[10];
    pack_chip(a,m); pack_chip(b,&p->slave);
    const uint8_t master[10]={m->irr,m->isr,0xdf,8,7};
    const uint8_t slave[10]={0,0,0xff,0x70,7};
    return !memcmp(a,master,10) && !memcmp(b,slave,10) && !(m->irr & ~BIT) && !(m->isr & ~BIT) &&
        (!m->isr || p->accepted) && p->line_level==(high ? BIT : 0) &&
        (!p->elcr || (p->elcr==BIT && m->irr==(high && !m->isr ? BIT : 0)));
}
static int empty_queue(const SkrVirtioMmioQueue *q) {
    const SkrVirtioSplitLayout z={0};
    return !q->ready && !q->queue.machine && !q->queue.completed &&
        layout_equal(q->layout,z) && layout_equal(q->queue.layout,z);
}
static int owners(const Trial *t, const Owner *o) {
    const Branch *b=&t->b;
    const SkrMachineRegion *ram=&b->machine.regions[0], *io=&b->machine.regions[1];
    const SkrVirtioMmio *m=&b->transport;
    const SkrVirtioMmioEndpoint *e=&m->endpoint;
    for (unsigned j=1;j<SKR_VIRTIO_MMIO_MAX_QUEUES;++j)
        if (!empty_queue(&m->queues[j])) return 0;
    return o->epoch && o->polling<=1 && o->stopped==1 &&
        b->machine.region_count==2 && ram->base==GPA && ram->last==GPA+RAM-1 &&
        ram->permissions==RW && ram->ram==b->ram && !ram->read && !ram->write && !ram->context &&
        io->base==MMIO && io->last==MMIO+SKR_VIRTIO_MMIO_BYTES-1 && io->permissions==RW &&
        !io->ram && io->context==m && io->read==mmio_read && io->write==mmio_write &&
        m->machine==&b->machine && m->block==&b->block && e->context==m->block &&
        e->device_id==2 && e->queue_count==1 && e->config_bytes==8 &&
        e->offered_features==RO && e->required_features==RO && e->request==block_request &&
        e->read_config==block_config && !e->write_config && !e->reset &&
        !b->block.image && b->block.size==sizeof b->media.bytes &&
        b->block.io.context==&b->media && b->block.io.read==read_sector &&
        !b->block.io.write && !b->block.io.flush &&
        same_digest(b->media.bytes,sizeof b->media.bytes,o->medium);
}
static int pristine(const Trial *t) {
    const SkrVirtioMmio *m=&t->b.transport;
    const SkrX64Pic8259 *p=&t->pic;
    uint8_t chips[20]={0};
    pack_chip(chips,&p->master); pack_chip(chips+10,&p->slave);
    return !m->driver_features && !m->device_feature_selector && !m->driver_feature_selector &&
        !m->queue_selector && !m->status && !m->interrupts && !m->config_generation &&
        empty_queue(&m->queues[0]) && !m->set_irq && !m->irq_context && !t->drives &&
        !t->b.media.reads[0] && !t->b.media.reads[1] &&
        !memcmp(chips,(uint8_t[20]){0},20) && !p->line_level && !p->elcr && !p->accepted;
}

/* Source and destination use the same narrow, stopped profile. The public
 * split helper validates spans, DMA permissions, flags and both indices.
 * Selectors are arbitrary 32-bit writes in this transport. */
static int stage(const Owner *o, SkrVirtioMmio *m, const SkrX64Pic8259 *pic) {
    SkrVirtioMmioQueue *q=&m->queues[0];
    if (m->status!=15 || m->driver_features!=FEATURES || m->interrupts>3 ||
        !allowed_pic(pic,m->interrupts!=0) || q->ready!=1 ||
        skr_virtio_split_rebind_idle(&q->queue,m->machine,q->layout,
                                      q->queue.completed)!=SKR_VIRTIO_SPLIT_OK) return 0;
    const uint8_t *used;
    return skr_machine_ram_span(m->machine,q->layout.used,2,SKR_MACHINE_READ,&used)==SKR_MACHINE_OK &&
           (!(used[0]&1) || o->polling);
}

static int save(const Trial *t, const Owner *o, Record *out) {
    if (!owners(t,o)) return 0;
    SkrVirtioMmio m=t->b.transport;
    const SkrVirtioMmioQueue *q=&m.queues[0];
    const SkrX64Pic8259 *p=&t->pic;
    if (m.set_irq!=irq5 || m.irq_context!=t || q->queue.machine!=m.machine ||
        !layout_equal(q->queue.layout,q->layout) || !stage(o,&m,p)) return 0;
    uint8_t *w=out->bytes;
    memcpy(w+TAG,"SKRBMM01",8);
#define PUT(k,n,v) write_le(w+(k),(n),(v))
    PUT(EPOCH,8,o->epoch); PUT(MMIO_BASE,8,MMIO); PUT(RAM_BASE,8,GPA);
    PUT(RAM_SIZE,4,RAM); PUT(MMIO_SIZE,4,SKR_VIRTIO_MMIO_BYTES);
    PUT(IRQ,4,REPLAY_DISK_IRQ); PUT(SECTOR_SIZE,4,SECTOR);
    PUT(CAPACITY,8,skr_virtio_block_capacity(m.block)); PUT(DEVICE,4,m.endpoint.device_id);
    PUT(COUNT,2,m.endpoint.queue_count); PUT(CONFIG,2,m.endpoint.config_bytes);
    PUT(OFFER,8,m.endpoint.offered_features); PUT(REQUIRE,8,m.endpoint.required_features);
    PUT(NEGOTIATED,8,m.driver_features); PUT(DEV_SEL,4,m.device_feature_selector);
    PUT(DRV_SEL,4,m.driver_feature_selector); PUT(QUEUE_SEL,4,m.queue_selector);
    PUT(DEVICE_STATUS,4,m.status); PUT(INTERRUPTS,4,m.interrupts);
    PUT(GENERATION,4,m.config_generation); PUT(READY,4,q->ready);
    PUT(SIZE,2,q->layout.size); PUT(CURSOR,2,q->queue.completed);
    PUT(TABLE,8,q->layout.descriptors); PUT(AVAILABLE,8,q->layout.available); PUT(USED_RING,8,q->layout.used);
    pack_chip(w+MASTER,&p->master); pack_chip(w+SLAVE,&p->slave);
    PUT(LEVEL,2,p->line_level); PUT(ELCR,2,p->elcr); PUT(ACCEPTED,8,p->accepted); PUT(POLLING,4,o->polling);
#undef PUT
    sum(t->b.ram,RAM,w+RAM_HASH);
    memcpy(w+MEDIA_HASH,o->medium,32);
    return 1;
}

/* RAM was independently loaded in a fresh machine. Initially there is no
 * interrupt callback. All potentially failing work precedes publication.
 * The quiescent caller owns distinct record, evidence and destination. */
static int restore(Trial *t, const Owner *o, const uint8_t *w, size_t size,
                   const uint8_t seal[32]) {
    if (!t || !o || !w || !seal || size!=WIRE || !same_digest(w,size,seal) ||
        !owners(t,o) || !pristine(t)) return 0;
    SkrVirtioMmio m=t->b.transport;
#define GET(k,n) word(w+(k),(n))
    if (memcmp(w+TAG,"SKRBMM01",8) || GET(EPOCH,8)!=o->epoch ||
        GET(MMIO_BASE,8)!=MMIO || GET(RAM_BASE,8)!=GPA ||
        GET(RAM_SIZE,4)!=RAM || GET(MMIO_SIZE,4)!=SKR_VIRTIO_MMIO_BYTES ||
        GET(IRQ,4)!=REPLAY_DISK_IRQ || GET(SECTOR_SIZE,4)!=SECTOR ||
        GET(CAPACITY,8)!=skr_virtio_block_capacity(m.block) || GET(DEVICE,4)!=m.endpoint.device_id ||
        GET(COUNT,2)!=m.endpoint.queue_count || GET(CONFIG,2)!=m.endpoint.config_bytes ||
        GET(OFFER,8)!=m.endpoint.offered_features || GET(REQUIRE,8)!=m.endpoint.required_features ||
        GET(READY,4)!=1 || GET(POLLING,4)!=o->polling ||
        !same_digest(t->b.ram,RAM,w+RAM_HASH) || memcmp(w+MEDIA_HASH,o->medium,32)) return 0;
    m.driver_features=GET(NEGOTIATED,8);
    m.device_feature_selector=(uint32_t)GET(DEV_SEL,4);
    m.driver_feature_selector=(uint32_t)GET(DRV_SEL,4);
    m.queue_selector=(uint32_t)GET(QUEUE_SEL,4);
    m.status=(uint32_t)GET(DEVICE_STATUS,4);
    m.interrupts=(uint32_t)GET(INTERRUPTS,4);
    m.config_generation=(uint32_t)GET(GENERATION,4);
    SkrVirtioMmioQueue *q=&m.queues[0];
    q->ready=1;
    q->layout=(SkrVirtioSplitLayout){GET(TABLE,8),GET(AVAILABLE,8),GET(USED_RING,8),(uint16_t)GET(SIZE,2)};
    q->queue.completed=(uint16_t)GET(CURSOR,2);
    SkrX64Pic8259 pic={.master=unpack_chip(w+MASTER),.slave=unpack_chip(w+SLAVE),
        .line_level=(uint16_t)GET(LEVEL,2),.elcr=(uint16_t)GET(ELCR,2),.accepted=GET(ACCEPTED,8)};
#undef GET
    if (!stage(o,&m,&pic)) return 0;
    t->b.transport=m;
    t->pic=pic;
    skr_virtio_mmio_connect_irq(&t->b.transport,irq5,t);
    return 1;
}

/* Everything below is the comparison and rejection harness. */
static Owner fixture(uint64_t epoch, unsigned polling) {
    Branch medium;
    bind(&medium);
    Owner o={.epoch=epoch,.polling=polling,.stopped=1};
    sum(medium.media.bytes,sizeof medium.media.bytes,o.medium);
    return o;
}
static void source(Trial *t, unsigned level) {
    memset(t,0,sizeof *t);
    bind(&t->b); start_mmio(&t->b);
    skr_x64_pic8259_init(&t->pic);
    port(t,SKR_X64_PIC8259_MASTER_DATA,0xdf);
    port(t,SKR_X64_PIC8259_MASTER_ELCR,level ? BIT : 0);
    skr_virtio_mmio_connect_irq(&t->b.transport,irq5,t);
    CHECK(allowed_pic(&t->pic,0));
}
static void target(Trial *t, const Trial *original) {
    memset(t,0,sizeof *t);
    bind(&t->b);
    CHECK(skr_virtio_mmio_map(&t->b.transport,&t->b.machine,MMIO,&t->b.block)==SKR_MACHINE_OK);
    memcpy(t->b.ram,original->b.ram,RAM);
    CHECK(t->b.media.bytes!=original->b.media.bytes && t->b.ram!=original->b.ram);
}
static unsigned pending(Trial *t) {
    uint8_t vec=0;
    int yes=skr_x64_pic8259_peek(&t->pic,&vec);
    CHECK(!yes || vec==VECTOR);
    return (unsigned)yes;
}
static void accept(Trial *t) {
    CHECK(pending(t) && skr_x64_pic8259_accept(&t->pic,VECTOR));
    CHECK(!pending(t) && t->pic.master.isr==BIT);
}
static void finish_irq(Trial *t) {
    uint32_t bits=(uint32_t)get(&t->b,MMIO+REG_INTERRUPT_STATUS,4);
    if (pending(t)) accept(t);
    if (bits==3) {
        unsigned drives=t->drives;
        reg(&t->b,REG_INTERRUPT_ACK,1);
        CHECK(get(&t->b,MMIO+REG_INTERRUPT_STATUS,4)==2 && t->drives==drives);
        CHECK(skr_virtio_mmio_irq_pending(&t->b.transport) && t->pic.line_level==BIT);
        bits=2;
    }
    if (bits) reg(&t->b,REG_INTERRUPT_ACK,bits);
    if (t->pic.master.isr) port(t,SKR_X64_PIC8259_MASTER_COMMAND,0x20);
    CHECK(!pending(t) && !t->pic.master.isr && !t->pic.line_level && !t->pic.master.irr);
    CHECK(!skr_virtio_mmio_irq_pending(&t->b.transport));
}
static void equal(Trial *a, Trial *b, const Owner *o) {
    Record x,y;
    CHECK(save(a,o,&x) && save(b,o,&y) && !memcmp(x.bytes,y.bytes,WIRE));
    CHECK(!memcmp(a->b.ram,b->b.ram,RAM));
    CHECK(!memcmp(a->b.media.bytes,b->b.media.bytes,sizeof a->b.media.bytes));
    const unsigned regs[]={REG_MAGIC,REG_VERSION,REG_DEVICE_ID,REG_VENDOR_ID,REG_DEVICE_FEATURES,
        REG_QUEUE_NUM_MAX,REG_QUEUE_READY,REG_INTERRUPT_STATUS,REG_STATUS,REG_SHM_LEN_LOW,
        REG_SHM_LEN_HIGH,REG_CONFIG_GENERATION,REG_CONFIG,REG_CONFIG+4};
    for (unsigned j=0;j<sizeof regs/sizeof *regs;j++)
        CHECK(get(&a->b,MMIO+regs[j],4)==get(&b->b,MMIO+regs[j],4));
    CHECK(pending(a)==pending(b));
}
static void idle(Trial *t) {
    unsigned char before[sizeof *t]; memcpy(before,t,sizeof *t);
    CHECK(skr_virtio_mmio_poll(&t->b.transport)==0);
    reg(&t->b,REG_QUEUE_NOTIFY,0);
    CHECK(skr_virtio_mmio_poll(&t->b.transport)==0);
    CHECK(!memcmp(before,t,sizeof *t));
}
static void resume(Trial *t) {
    finish_irq(t);
    reg(&t->b,REG_QUEUE_SEL,0);
    CHECK(get(&t->b,MMIO+REG_QUEUE_READY,4)==1);
    /* Re-enable the identical layout via MMIO. The live binding must survive. */
    reg(&t->b,REG_QUEUE_READY,0); reg(&t->b,REG_QUEUE_READY,1);
    idle(t);
    uint32_t generation=t->b.transport.config_generation;
    skr_virtio_mmio_config_changed(&t->b.transport);
    CHECK(get(&t->b,MMIO+REG_CONFIG_GENERATION,4)==(uint32_t)(generation+1));
    CHECK(get(&t->b,MMIO+REG_INTERRUPT_STATUS,4)==2 && pending(t));
    finish_irq(t);
}
static void step(Trial *t, unsigned sector, unsigned operation, unsigned suppress) {
    Branch *b=&t->b;
    uint16_t next=(uint16_t)(index_at(b,AVAIL)+1);
    submit(b,sector,operation,suppress);
    if (get(b,GPA+USED,2)&1) CHECK(skr_virtio_mmio_poll(&b->transport)==1);
    else reg(b,REG_QUEUE_NOTIFY,0);
    completed(b,sector,operation,next);
    CHECK(get(b,MMIO+REG_INTERRUPT_STATUS,4)==!suppress && pending(t)==!suppress);
    finish_irq(t);
    idle(t);
}
enum { WAITING, ACCEPTED_HIGH, ACK_EARLY, ACK_IN_SERVICE };
static void run(unsigned count, unsigned mask, unsigned level, unsigned state,
                uint32_t sel, unsigned polling) {
    Owner o=fixture(1000+count,polling);
    Trial a,b;
    source(&a,level);
    for (unsigned i=1;i<count;i++) original_step(&a.b,0,IN,1);
    submit(&a.b,0,IN,!(mask&1)); reg(&a.b,REG_QUEUE_NOTIFY,0);
    completed(&a.b,0,IN,(uint16_t)count);
    CHECK(a.b.media.reads[0]==count && !a.b.media.reads[1]);
    if (mask&2) for (unsigned j=0;j<257;j++) skr_virtio_mmio_config_changed(&a.b.transport);
    CHECK(a.b.transport.interrupts==mask);
    if (state==ACCEPTED_HIGH || state==ACK_IN_SERVICE) accept(&a);
    if (state==ACK_EARLY || state==ACK_IN_SERVICE) reg(&a.b,REG_INTERRUPT_ACK,mask);
    if (polling) put(&a.b,GPA+USED,2,1); /* explicitly model a suppress-notify backend */
    reg(&a.b,REG_DEVICE_FEATURES_SEL,sel);
    reg(&a.b,REG_DRIVER_FEATURES_SEL,sel ^ 1u);
    reg(&a.b,REG_QUEUE_SEL,sel);
    CHECK(get(&a.b,MMIO+REG_DEVICE_FEATURES,4)==(sel==0 ? RO : sel==1 ? 1 : 0));
    CHECK(get(&a.b,MMIO+REG_QUEUE_READY,4)==(sel==0));
    Record cut;
    CHECK(save(&a,&o,&cut));
    uint8_t seal[32]; sum(cut.bytes,WIRE,seal);
    target(&b,&a);
    unsigned char before[sizeof a]; memcpy(before,&a,sizeof a);
    CHECK(restore(&b,&o,cut.bytes,WIRE,seal));
    CHECK(b.drives==1 && b.trace[0]==(a.pic.line_level ? '1' : '0'));
    CHECK(!b.b.media.reads[0] && !b.b.media.reads[1]);
    equal(&a,&b,&o);
    idle(&b);
    CHECK(!memcmp(before,&a,sizeof a));
    unsigned mark=a.drives;
    resume(&b);
    CHECK(!b.b.media.reads[0] && !b.b.media.reads[1] && !memcmp(a.b.ram,b.b.ram,RAM));
    CHECK(!memcmp(before,&a,sizeof a));
    resume(&a); equal(&a,&b,&o);
    step(&b,1,IN,0);
    CHECK(b.b.media.reads[1]==1 && !b.b.media.reads[0] && !a.b.media.reads[1]);
    step(&a,1,IN,0); equal(&a,&b,&o);
    step(&b,0,OUT,1); step(&a,0,OUT,1); equal(&a,&b,&o);
    CHECK(a.b.media.reads[0]==count && a.b.media.reads[1]==1 &&
          !b.b.media.reads[0] && b.b.media.reads[1]==1);
    CHECK(!strcmp(a.trace+mark,b.trace+1));
    CHECK(index_at(&b.b,USED)==(uint16_t)(count+2));
    printf("cut=%u mode=%s irq=%u irr=%u isr=%u gen=%u selector=%08x poll=%u "
           "drive=%s accepted=%llu next=%u reads=0,1 equal_RAM=4096\n",count,
           level?"level":"edge",cut.bytes[INTERRUPTS],cut.bytes[MASTER],cut.bytes[MASTER+1],
           (unsigned)word(cut.bytes+GENERATION,4),sel,polling,b.trace,
           (unsigned long long)b.pic.accepted,index_at(&b.b,USED));
    reg(&a.b,REG_STATUS,0); reg(&b.b,REG_STATUS,0);
    CHECK(!get(&b.b,MMIO+REG_QUEUE_READY,4) && !get(&b.b,MMIO+REG_STATUS,4) &&
          !b.b.transport.driver_features && !b.b.transport.config_generation &&
          empty_queue(&b.b.transport.queues[0]) && !memcmp(a.b.ram,b.b.ram,RAM));
}

static unsigned refused, export_refused;
static void reject(Trial *b, const Owner *o, const Record *c, size_t n, const uint8_t h[32]) {
    uint8_t original[sizeof *b];
    memcpy(original,b,sizeof *b);
    CHECK(!restore(b,o,c->bytes,n,h) && !memcmp(original,b,sizeof *b));
    ++refused;
}
static void semantic(Trial *b, const Owner *o, const Record *c) {
    /* Exercise structural guards independently from the outer digest. */
    uint8_t hash[32]; sum(c->bytes,WIRE,hash);
    reject(b,o,c,WIRE,hash);
}
static void no_save(Trial *a, const Owner *o) {
    Record x,guard;
    memset(guard.bytes,0x55,WIRE); x=guard;
    uint8_t before[sizeof *a]; memcpy(before,a,sizeof *a);
    CHECK(!save(a,o,&x) && !memcmp(x.bytes,guard.bytes,WIRE) && !memcmp(before,a,sizeof *a));
    ++export_refused;
}
static size_t never_write(void *p,uint64_t pos,const uint8_t *data,size_t n) {
    (void)p;(void)pos;(void)data;(void)n; CHECK(0); return 0;
}
static int never_flush(void *p) { (void)p; CHECK(0); return 0; }

static void negative(void) {
    Owner o=fixture(9,0);
    Trial a,b;
    source(&a,1);
    submit(&a.b,0,IN,0); reg(&a.b,REG_QUEUE_NOTIFY,0);
    skr_virtio_mmio_config_changed(&a.b.transport);
    Record good,bad;
    CHECK(save(&a,&o,&good));
    uint8_t h[32]; sum(good.bytes,WIRE,h);
    target(&b,&a);
    for (unsigned i=0;i<WIRE;i++) {
        bad=good; bad.bytes[i]^=1; reject(&b,&o,&bad,WIRE,h);
        reject(&b,&o,&good,i,h);
    }
    reject(&b,&o,&good,WIRE+1,h);
    unsigned n=refused;
    const unsigned fields[]={TAG,EPOCH,MMIO_BASE,RAM_BASE,RAM_SIZE,MMIO_SIZE,IRQ,SECTOR_SIZE,
        CAPACITY,DEVICE,COUNT,CONFIG,OFFER,REQUIRE,NEGOTIATED,NEGOTIATED+4,DEVICE_STATUS,
        READY,SIZE,CURSOR,TABLE,AVAILABLE,USED_RING,MASTER,MASTER+1,MASTER+2,MASTER+3,
        SLAVE,SLAVE+1,SLAVE+2,LEVEL,ELCR,POLLING,RAM_HASH,MEDIA_HASH};
    for (unsigned i=0;i<sizeof fields/sizeof *fields;i++) {
        bad=good; bad.bytes[fields[i]]^=1;
        semantic(&b,&o,&bad);
    }
#define BAD(k,width,x) do { bad=good; write_le(bad.bytes+(k),width,x); semantic(&b,&o,&bad); } while (0)
    BAD(INTERRUPTS,4,4); BAD(INTERRUPTS,4,0); BAD(DEVICE_STATUS,4,15|SKR_VIRTIO_MMIO_FAILED);
    BAD(DEVICE_STATUS,4,15|SKR_VIRTIO_MMIO_NEEDS_RESET); BAD(NEGOTIATED,8,FEATURES|SKR_VIRTIO_BLOCK_F_FLUSH);
    BAD(NEGOTIATED,8,SKR_VIRTIO_MMIO_F_VERSION_1); BAD(NEGOTIATED,8,RO);
    BAD(READY,4,257); BAD(SIZE,2,0); BAD(SIZE,2,512);
    BAD(TABLE,8,UINT64_MAX-15); BAD(AVAILABLE,8,GPA+DESC); BAD(USED_RING,8,GPA+AVAIL);
    BAD(USED_RING,8,MMIO); BAD(TABLE,8,MMIO); BAD(TABLE,8,GPA+RAM);
    BAD(MASTER+1,1,BIT); BAD(MASTER,1,0); BAD(ELCR,2,0xffff);
#undef BAD
    Owner other=o;
    other.epoch++; semantic(&b,&other,&good);
    other=o; other.stopped=0; semantic(&b,&other,&good); no_save(&a,&other);
    other=o; other.polling=1; semantic(&b,&other,&good);
    other=o; other.medium[0]^=1; semantic(&b,&other,&good); no_save(&a,&other);
    b.b.media.bytes[1023]^=1; semantic(&b,&o,&good);
    target(&b,&a); b.b.ram[RAM-1]^=1; semantic(&b,&o,&good);
    unsigned structural=refused-n;
    n=refused;
#define DEST(change) do { target(&b,&a); change; semantic(&b,&o,&good); } while (0)
    DEST(b.b.block.io.context=&a.b.media);
    DEST(b.b.block.io.read=NULL);
    DEST(b.b.block.io.write=never_write; b.b.block.io.flush=never_flush);
    DEST(b.b.block.size=SECTOR);
    DEST(b.b.block.image=a.b.media.bytes);
    DEST(b.b.transport.machine=&a.b.machine);
    DEST(b.b.transport.block=&a.b.block);
    DEST(b.b.transport.endpoint.context=&a.b.block);
    DEST(b.b.transport.endpoint.request=NULL);
    DEST(b.b.transport.endpoint.offered_features|=SKR_VIRTIO_BLOCK_F_FLUSH);
    DEST(b.b.transport.endpoint.required_features=0);
    DEST(b.b.transport.endpoint.queue_count=2);
    DEST(b.b.transport.driver_feature_selector=1);
    DEST(b.b.transport.queues[0].queue.completed=1);
    DEST(b.b.transport.queues[1].layout.size=1);
    DEST(b.b.machine.regions[0].ram=a.b.ram);
    DEST(b.b.machine.regions[0].permissions=SKR_MACHINE_READ);
    DEST(b.b.machine.regions[1].context=&a.b.transport);
    DEST(b.b.media.reads[0]=1);
    DEST(b.pic.master.irr=BIT);
    DEST(skr_virtio_mmio_connect_irq(&b.b.transport,irq5,&b));
#undef DEST
    unsigned owner_count=refused-n;
    n=refused;
    /* Rebind must independently reject bad headers even if their bytes match
     * an internally consistent test manifest. */
    const unsigned pairs[][2]={{AVAIL,2},{USED,2},{USED+2,0},{AVAIL+2,2},
                               {AVAIL+2,QSIZE+2},{USED,1}};
    for (unsigned i=0;i<sizeof pairs/sizeof *pairs;i++) {
        target(&b,&a);
        put(&b.b,GPA+pairs[i][0],2,pairs[i][1]);
        bad=good; sum(b.b.ram,RAM,bad.bytes+RAM_HASH);
        semantic(&b,&o,&bad);
    }
    target(&b,&a);
    CHECK(restore(&b,&o,good.bytes,WIRE,h));
    reject(&b,&o,&good,WIRE,h); /* destination may only be published once */
    unsigned ring_count=refused-n-1;
    b.b.transport.queues[0].queue.layout.size=4; no_save(&b,&o);
    b.b.transport.queues[0].queue.layout=layout;
    b.b.transport.queues[0].queue.machine=&a.b.machine; no_save(&b,&o);
    b.b.transport.queues[0].queue.machine=&b.b.machine;
    b.b.transport.irq_context=&a; no_save(&b,&o);
    b.b.transport.irq_context=&b;
    b.b.media.bytes[0]^=1; no_save(&b,&o);
    b.b.media.bytes[0]^=1;
    put(&b.b,GPA+USED,2,1); no_save(&b,&o);
    put(&b.b,GPA+USED,2,0);
    CHECK(save(&b,&o,&bad) && !memcmp(bad.bytes,good.bytes,WIRE));
    finish_irq(&b);
    submit(&b.b,1,IN,0); no_save(&b,&o);
    reg(&b.b,REG_QUEUE_NOTIFY,0);
    completed(&b.b,1,IN,2); idle(&b);
    CHECK(!b.b.media.reads[0] && b.b.media.reads[1]==1);
    printf("refused_import=%u bytes_changed=%u wrong_length=%u structure=%u owner=%u "
           "ring=%u repeat=1 refused_export=%u preserved_on_refusal=1 pending_once=1\n",
           refused,WIRE,WIRE+1,structural,owner_count,ring_count,export_refused);
}
static void order_control(void) {
    for (unsigned level=0;level<=1;level++) {
        Trial a,b;
        source(&a,level); submit(&a.b,0,IN,0); reg(&a.b,REG_QUEUE_NOTIFY,0);
        if (!level) accept(&a);
        target(&b,&a);
        b.pic=a.pic; /* same-process negative control only */
        skr_virtio_mmio_connect_irq(&b.b.transport,irq5,&b);
        CHECK(!b.pic.line_level && !pending(&b));
        if (level) CHECK(pending(&a) && !b.pic.master.irr);
        CHECK(skr_x64_pic8259_set_irq(&b.pic,REPLAY_DISK_IRQ,1));
        if (!level) {
            CHECK(!a.pic.master.irr && b.pic.master.irr==BIT);
            CHECK(skr_x64_pic8259_set_irq(&b.pic,REPLAY_DISK_IRQ,0));
            port(&b,SKR_X64_PIC8259_MASTER_COMMAND,0x20);
            CHECK(pending(&b)); /* extra edge after EOI */
        }
    }
    puts("early_connect_control=lost_level_pending,extra_edge_after_EOI");
}

/* A full turn can reproduce every guest byte, even the used elements. The
 * generation must come from an independent checkpoint owner. */
static void wrapped_twins(void) {
    Trial a,b;
    source(&a,0);
    Owner first=fixture(42,0), last=fixture(43,0);
    for (unsigned i=0;i<QSIZE;i++) original_step(&a.b,0,IN,1);
    Record x,y;
    uint8_t ram[RAM], hx[32], hy[32];
    memcpy(ram,a.b.ram,RAM);
    CHECK(save(&a,&first,&x));
    for (unsigned i=0;i<65536;i++) original_step(&a.b,0,IN,1);
    CHECK(a.b.media.reads[0]==65536+QSIZE && !memcmp(ram,a.b.ram,RAM));
    CHECK(save(&a,&last,&y));
    CHECK(!memcmp(x.bytes,y.bytes,EPOCH) && !memcmp(x.bytes+EPOCH+8,y.bytes+EPOCH+8,WIRE-EPOCH-8));
    sum(x.bytes,WIRE,hx); sum(y.bytes,WIRE,hy);
    CHECK(memcmp(hx,hy,32));
    target(&b,&a);
    unsigned n=refused;
    reject(&b,&last,&x,WIRE,hx); /* valid old record, wrong trusted epoch */
    reject(&b,&last,&x,WIRE,hy); /* old record, new seal */
    CHECK(refused==n+2 && restore(&b,&last,y.bytes,WIRE,hy));
    idle(&b); CHECK(!b.b.media.reads[0] && !b.b.media.reads[1]);
    printf("twin_cursors=%u elapsed_completions=65536 identical_RAM=4096 stale_refusals=2 "
           "restored_old_reads=0\n",QSIZE);
}
int main(void) {
    printf("record_bytes=%u ram_bytes=%u synthetic_media_bytes=%u irq=5\n",WIRE,RAM,2*SECTOR);
    run(1,0,0,WAITING,0,0);
    run(1,1,0,WAITING,1,0);
    run(1,2,1,WAITING,UINT32_MAX,0);
    run(1,3,1,WAITING,0,0);
    run(1,3,0,ACK_EARLY,UINT32_MAX,0);
    run(1,3,1,ACK_IN_SERVICE,1,0);
    run(65535,3,0,ACCEPTED_HIGH,0,0);
    run(65536,3,1,ACCEPTED_HIGH,0x80000000u,1);
    negative(); wrapped_twins(); order_control(); transport_control();
    printf("total_refused_import=%u total_refused_export=%u\n",refused,export_refused);
    puts("PASS");
    return 0;
}
