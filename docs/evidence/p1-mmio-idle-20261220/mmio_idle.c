/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * White-box test for one synthetic device at one known, drained boundary.
 * Keep the fixture-only import alongside the transport's implementation in
 * this translation unit. There is deliberately no public import interface.
 */
#define main lower_layer_witness_entry
#include "rebind_block.c"
#undef main
#include "virtio_mmio.c"
#include "linux_direct_sha256.h"

#define SESSION UINT64_C(0x736b722d6d6d3031)
#define NEGOTIATED (SKR_VIRTIO_MMIO_F_VERSION_1 | SKR_VIRTIO_BLOCK_F_RO)
enum Field {
    FORMAT, RUN, POINT, BASE, LENGTH, REGION, TYPE, QUEUES, CONFIG_BYTES,
    OFFERED, REQUIRED, FEATURES, DEVICE_SEL, DRIVER_SEL, QUEUE_SEL,
    STATE, GENERATION, IRQS, READY, DESCRIPTORS, AVAILABLE, RETURNED, COUNT,
    CURSOR, CAPACITY, NFIELDS
};

/* No native struct dumps. Each scalar is a little-endian word. The only
 * other bytes are the immutable medium digest and the synthetic guest RAM. */
typedef struct Image {
    uint8_t fields[NFIELDS][8], media[32], ram[RAM];
} Image;
_Static_assert(sizeof(Image)==8*NFIELDS+32+RAM, "unexpected wire padding");
typedef struct Ticket {
    uint64_t session, point;
    uint8_t digest[32];
    int consumed;
} Ticket;
typedef struct Line {
    char trace[16];
    unsigned count;
} Line;

static void level(void *ctx, unsigned value) {
    Line *line=ctx;
    CHECK(value<=1 && line->count+1<sizeof line->trace);
    CHECK(!line->count || line->trace[line->count-1]!=(char)('0'+value));
    line->trace[line->count++]=(char)('0'+value);
    line->trace[line->count]=0;
}

static void hash_bytes(const void *src, size_t n, uint8_t out[32]) {
    uint32_t words[8]; sha256(src,n,words);
    for (unsigned i=0;i<32;++i) out[i]=(uint8_t)(words[i/4]>>(24-8*(i%4)));
}
static void set(Image *im, enum Field k, uint64_t x) {
    write_le(im->fields[k],8,x);
}
static uint64_t field(const Image *im, enum Field k) {
    const uint8_t *p=im->fields[k];
    return read_word(p) | ((uint64_t)read_word(p+4)<<32);
}

static Ticket capture(const Branch *a, Image *im) {
    const SkrVirtioMmio *d=&a->transport;
    const SkrVirtioMmioQueue *q=&d->queues[0];
    CHECK(d->machine==&a->machine && d->block==&a->block && d->endpoint.context==&a->block);
    CHECK(q->queue.machine==d->machine && layout_equal(q->queue.layout,q->layout));
    CHECK(q->ready && device_healthy(d) && all_queues_ready(d) && queue_is_disjoint(d,0));
    CHECK(q->queue.completed==index_at(a,AVAIL) && q->queue.completed==index_at(a,USED));
    CHECK(d->driver_features==device_features(d) && d->driver_features==NEGOTIATED);
    CHECK(a->media.reads[0]==1 && !a->media.reads[1] && skr_virtio_mmio_irq_pending(d));
    const uint64_t scalars[NFIELDS] = {
        [FORMAT]=1, [RUN]=SESSION, [POINT]=1, [BASE]=GPA, [LENGTH]=RAM, [REGION]=MMIO,
        [TYPE]=d->endpoint.device_id, [QUEUES]=d->endpoint.queue_count,
        [CONFIG_BYTES]=d->endpoint.config_bytes, [OFFERED]=d->endpoint.offered_features,
        [REQUIRED]=d->endpoint.required_features, [FEATURES]=d->driver_features,
        [DEVICE_SEL]=d->device_feature_selector, [DRIVER_SEL]=d->driver_feature_selector,
        [QUEUE_SEL]=d->queue_selector, [STATE]=d->status, [GENERATION]=d->config_generation,
        [IRQS]=d->interrupts, [READY]=q->ready, [DESCRIPTORS]=q->layout.descriptors,
        [AVAILABLE]=q->layout.available, [RETURNED]=q->layout.used, [COUNT]=q->layout.size,
        [CURSOR]=q->queue.completed, [CAPACITY]=skr_virtio_block_capacity(d->block)
    };
    for (unsigned k=0;k<NFIELDS;++k) set(im,k,scalars[k]);
    hash_bytes(a->media.bytes,sizeof a->media.bytes,im->media);
    memcpy(im->ram,a->ram,RAM);
    Ticket t={.session=SESSION,.point=1};
    hash_bytes(im,sizeof *im,t.digest);
    return t;
}

enum Verdict { ACCEPT, SESSION_MISMATCH, IMAGE_MISMATCH, UNSUPPORTED, DESTINATION, MEDIA_MISMATCH,
               RAM_MISMATCH, NOT_DRAINED, INVALID_RING, MAP_FAILED };

/* This is intentionally narrower than a general MMIO state validator. The
 * saved queue selector 7 is a legal probe of an unavailable queue. Queue 0
 * remains the only configured queue and is serviced independently of it. */
static int exact_cut(const Image *im) {
    const uint64_t allowed[NFIELDS] = {
        [FORMAT]=1,[RUN]=SESSION,[POINT]=1,[BASE]=GPA,[LENGTH]=RAM,[REGION]=MMIO,
        [TYPE]=2,[QUEUES]=1,[CONFIG_BYTES]=8,
        [OFFERED]=SKR_VIRTIO_BLOCK_F_RO,[REQUIRED]=SKR_VIRTIO_BLOCK_F_RO,[FEATURES]=NEGOTIATED,
        [DEVICE_SEL]=1,[DRIVER_SEL]=1,[QUEUE_SEL]=7,[STATE]=15,[GENERATION]=3,[IRQS]=3,
        [READY]=1,[DESCRIPTORS]=layout.descriptors,[AVAILABLE]=layout.available,
        [RETURNED]=layout.used,[COUNT]=layout.size,[CURSOR]=1,[CAPACITY]=2
    };
    for (unsigned k=0;k<NFIELDS;++k) if (field(im,k)!=allowed[k]) return 0;
    return 1;
}

/* Model a future internal transport operation under exclusive ownership.
 * The caller has already staged private RAM. Only the matching one-use
 * ticket is trusted, never a digest or epoch obtained from the input itself.
 * Admission completes before the map. No QueueReady write, reset or poll. */
static enum Verdict attach(Branch *b, const Image *im, Ticket *t, Line *sink) {
    if (t->consumed || t->session!=SESSION || t->point!=1 ||
        field(im,RUN)!=t->session || field(im,POINT)!=t->point) return SESSION_MISMATCH;
    uint8_t digest[32];
    hash_bytes(im,sizeof *im,digest);
    if (memcmp(t->digest,digest,sizeof digest)) return IMAGE_MISMATCH;
    if (!exact_cut(im)) return UNSUPPORTED;
    const SkrMachineRegion *region=&b->machine.regions[0];
    if (b->machine.region_count!=1 || region->base!=GPA || region->last!=GPA+RAM-1 ||
        region->permissions!=(SKR_MACHINE_READ|SKR_MACHINE_WRITE) || region->ram!=b->ram ||
        b->transport.machine || sink->count || b->media.reads[0] || b->media.reads[1])
        return DESTINATION;
    hash_bytes(b->media.bytes,sizeof b->media.bytes,digest);
    if (memcmp(digest,im->media,sizeof digest) || b->block.image ||
        b->block.io.context!=&b->media || b->block.io.read!=read_sector ||
        b->block.io.write || b->block.io.flush || b->block.size!=sizeof b->media.bytes ||
        skr_virtio_block_capacity(&b->block)!=field(im,CAPACITY) ||
        skr_virtio_block_features(&b->block)!=field(im,OFFERED)) return MEDIA_MISMATCH;
    if (memcmp(b->ram,im->ram,RAM)) return RAM_MISMATCH;

    const SkrVirtioSplitLayout l={field(im,DESCRIPTORS),field(im,AVAILABLE),field(im,RETURNED),
                                 (uint16_t)field(im,COUNT)};
    SkrVirtioSplit rebound={0};
    SkrVirtioSplitStatus st=skr_virtio_split_rebind_idle(&rebound,&b->machine,l,
                                                        (uint16_t)field(im,CURSOR));
    if (st==SKR_VIRTIO_SPLIT_RETRY) return NOT_DRAINED;
    if (st!=SKR_VIRTIO_SPLIT_OK) return INVALID_RING;
    SkrVirtioMmio *d=&b->transport;
    if (skr_virtio_mmio_map(d,&b->machine,field(im,REGION),&b->block)!=SKR_MACHINE_OK)
        return MAP_FAILED;

    /* Fresh map owns the callbacks and block. The test-local transport
     * adapter installs only validated scalar state and the new split queue. */
    d->driver_features=field(im,FEATURES);
    d->device_feature_selector=(uint32_t)field(im,DEVICE_SEL);
    d->driver_feature_selector=(uint32_t)field(im,DRIVER_SEL);
    d->queue_selector=(uint32_t)field(im,QUEUE_SEL);
    d->status=(uint32_t)field(im,STATE);
    d->config_generation=(uint32_t)field(im,GENERATION);
    d->interrupts=(uint32_t)field(im,IRQS);
    d->queues[0]=(SkrVirtioMmioQueue){.queue=rebound,.layout=l,.ready=(int)field(im,READY)};
    t->consumed=1;
    skr_virtio_mmio_connect_irq(d,level,sink);
    return ACCEPT;
}

static void verify_pair(const Branch *a, const Branch *b, const Line *x, const Line *y,
                        unsigned pending, unsigned generation) {
    CHECK(!memcmp(a->ram,b->ram,RAM));
    CHECK(!memcmp(a->media.bytes,b->media.bytes,sizeof a->media.bytes));
    CHECK(a->media.reads[0]==1 && b->media.reads[0]==0 &&
          a->media.reads[1]==b->media.reads[1]);
    CHECK(x->count==y->count+1 && x->trace[0]=='0' && !strcmp(x->trace+1,y->trace));
    const Branch *both[]={a,b};
    for (unsigned i=0;i<2;++i) {
        const Branch *v=both[i];
        const SkrVirtioMmio *d=&v->transport;
        CHECK(d->machine==&v->machine && d->block==&v->block && d->endpoint.context==d->block);
        CHECK(d->queues[0].queue.machine==&v->machine && d->queues[0].ready);
        CHECK(d->queues[0].queue.completed==index_at(v,USED));
        CHECK(d->irq_context==(i ? y : x) && d->set_irq==level);
        CHECK(d->driver_features==NEGOTIATED && device_features(d)==NEGOTIATED);
        CHECK(d->device_feature_selector==1 && d->driver_feature_selector==1);
        CHECK(get(v,MMIO+REG_DEVICE_FEATURES,4)==1 && get(v,MMIO+REG_STATUS,4)==15);
        CHECK(get(v,MMIO+REG_INTERRUPT_STATUS,4)==pending);
        CHECK(get(v,MMIO+REG_CONFIG_GENERATION,4)==generation);
        CHECK(!!skr_virtio_mmio_irq_pending(d)==!!pending);
        CHECK(get(v,MMIO+REG_CONFIG,4)==2 && get(v,MMIO+REG_CONFIG+4,4)==0);
    }
    CHECK(y->count && y->trace[y->count-1]==(pending ? '1' : '0'));
}

static void refusal_case(Branch *b, const Image *im, Ticket *t, enum Verdict wanted) {
    unsigned char before[sizeof *b];
    memcpy(before,b,sizeof before);
    Line sink={0};
    int used=t->consumed;
    CHECK(attach(b,im,t,&sink)==wanted);
    CHECK(!memcmp(before,b,sizeof before) && !sink.count && t->consumed==used);
}

/* A deliberately inconsistent test-only ticket isolates semantic checks from
 * the ordinary whole-image digest check. Never installed as the live ticket. */
static void inconsistent(const Image *im, Ticket t, enum Verdict expected) {
    Branch scratch; bind(&scratch); memcpy(scratch.ram,im->ram,RAM);
    hash_bytes(im,sizeof *im,t.digest);
    refusal_case(&scratch,im,&t,expected);
}

static void negative_controls(const Image *saved, Ticket ticket) {
    Branch scratch; bind(&scratch); memcpy(scratch.ram,saved->ram,RAM);
    Image im=*saved;
    Ticket wrong=ticket; wrong.session++;
    refusal_case(&scratch,&im,&wrong,SESSION_MISMATCH);
    wrong=ticket; wrong.point++;
    refusal_case(&scratch,&im,&wrong,SESSION_MISMATCH);
    im.ram[DATA]^=1; refusal_case(&scratch,&im,&ticket,IMAGE_MISMATCH); im=*saved;
    scratch.media.bytes[SECTOR]^=1; refusal_case(&scratch,&im,&ticket,MEDIA_MISMATCH);
    scratch.media.bytes[SECTOR]^=1;
    scratch.ram[DATA]^=1; refusal_case(&scratch,&im,&ticket,RAM_MISMATCH);
    scratch.ram[DATA]^=1;
    scratch.block.io.context=NULL; refusal_case(&scratch,&im,&ticket,MEDIA_MISMATCH);
    scratch.block.io.context=&scratch.media;
    scratch.media.reads[0]++; refusal_case(&scratch,&im,&ticket,DESTINATION);
    for (unsigned k=0;k<NFIELDS;++k) {
        im=*saved; set(&im,k,field(saved,k)^1);
        inconsistent(&im,ticket,(k==RUN || k==POINT) ? SESSION_MISMATCH : UNSUPPORTED);
    }
    im=*saved; im.ram[AVAIL+2]=2; inconsistent(&im,ticket,NOT_DRAINED);
    im=*saved; im.ram[USED+2]=0; inconsistent(&im,ticket,INVALID_RING);
    im=*saved; im.ram[USED]=2; inconsistent(&im,ticket,INVALID_RING);
    printf("refused_before_publish=%u individual_scalar_mutations=%u\n",10+NFIELDS,NFIELDS);
}

int main(void) {
    /* Independently pin this deterministic, fully synthetic cut. The live
     * ticket remains local to this invocation and is consumed only once. */
    static const uint8_t expected[32]={
        0x5d,0x18,0x9d,0x4e,0x62,0x27,0xbe,0xb3,0x71,0xa5,0x65,0x9e,0x76,0x5d,0xd1,0x7c,
        0x86,0x37,0xdd,0x17,0x79,0xcc,0xf9,0x1b,0xed,0x59,0xa1,0xe9,0x37,0x10,0xcd,0xc0
    };
    Branch a,b;
    Line control={0},restored={0};
    bind(&a); start_mmio(&a);
    skr_virtio_mmio_connect_irq(&a.transport,level,&control);
    submit(&a,0,IN,0); reg(&a,REG_QUEUE_NOTIFY,0); completed(&a,0,IN,1);
    for (unsigned i=0;i<3;++i) skr_virtio_mmio_config_changed(&a.transport);
    reg(&a,REG_DEVICE_FEATURES_SEL,1);
    reg(&a,REG_DRIVER_FEATURES_SEL,1);
    reg(&a,REG_QUEUE_SEL,7);
    CHECK(!strcmp(control.trace,"01") && get(&a,MMIO+REG_INTERRUPT_STATUS,4)==3);

    Image im; Ticket ticket=capture(&a,&im);
    CHECK(!memcmp(ticket.digest,expected,sizeof expected));
    negative_controls(&im,ticket);
    bind(&b); memcpy(b.ram,im.ram,RAM);
    CHECK(attach(&b,&im,&ticket,&restored)==ACCEPT && ticket.consumed);
    CHECK(!strcmp(restored.trace,"1") && a.ram!=b.ram && a.block.io.context!=b.block.io.context);
    verify_pair(&a,&b,&control,&restored,3,3);
    CHECK(b.transport.queue_selector==7 && get(&b,MMIO+REG_QUEUE_READY,4)==0);
    CHECK(!skr_virtio_mmio_poll(&b.transport) && !skr_virtio_mmio_poll(&a.transport));
    CHECK(!b.media.reads[0] && !b.media.reads[1] && !strcmp(restored.trace,"1"));
    verify_pair(&a,&b,&control,&restored,3,3);
    printf("image_bytes=%zu image_sha256=",sizeof im);
    for (unsigned i=0;i<32;++i) printf("%02x",ticket.digest[i]);
    puts("\ncursor=1 negotiated=VERSION_1+RO selectors=1,1,7 generation=3 irq=3 first_poll=0 reads=0,0");

#define BOTH(off,val) do {reg(&a,(off),(val));reg(&b,(off),(val));} while (0)
    BOTH(REG_QUEUE_SEL,0);
    CHECK(get(&a,MMIO+REG_QUEUE_READY,4)==1 && get(&b,MMIO+REG_QUEUE_READY,4)==1);
    BOTH(REG_INTERRUPT_ACK,SKR_VIRTIO_MMIO_IRQ_USED);
    verify_pair(&a,&b,&control,&restored,2,3);
    CHECK(!strcmp(restored.trace,"1"));
    BOTH(REG_INTERRUPT_ACK,SKR_VIRTIO_MMIO_IRQ_CONFIG);
    verify_pair(&a,&b,&control,&restored,0,3);
    CHECK(!strcmp(restored.trace,"10"));
    submit(&a,1,IN,0); submit(&b,1,IN,0);
    CHECK(skr_virtio_mmio_poll(&b.transport)==1 && skr_virtio_mmio_poll(&a.transport)==1);
    completed(&a,1,IN,2); completed(&b,1,IN,2);
    CHECK(b.media.reads[1]==1 && !strcmp(restored.trace,"101"));
    BOTH(REG_QUEUE_NOTIFY,0); /* Empty notify must not replay either chain. */
    BOTH(REG_INTERRUPT_ACK,SKR_VIRTIO_MMIO_IRQ_CONFIG); /* unrelated ACK */
    verify_pair(&a,&b,&control,&restored,1,3);
    BOTH(REG_INTERRUPT_ACK,SKR_VIRTIO_MMIO_IRQ_USED);
    verify_pair(&a,&b,&control,&restored,0,3);
    skr_virtio_mmio_config_changed(&a.transport); skr_virtio_mmio_config_changed(&b.transport);
    verify_pair(&a,&b,&control,&restored,2,4);
    BOTH(REG_INTERRUPT_ACK,SKR_VIRTIO_MMIO_IRQ_CONFIG);
    verify_pair(&a,&b,&control,&restored,0,4);
    CHECK(!strcmp(restored.trace,"101010") && b.media.reads[1]==1);
    printf("next_poll=1 reads=0,1 equal_ram=%u control_line=%s restored_line=%s generation=4\n",
           RAM,control.trace,restored.trace);
#undef BOTH
    Branch replay; bind(&replay); memcpy(replay.ram,im.ram,RAM);
    refusal_case(&replay,&im,&ticket,SESSION_MISMATCH);
    puts("reused_ticket_refused=1 PASS");
    return 0;
}
