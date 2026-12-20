/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Synthetic, single-threaded integration test. The uninterrupted branch
 * uses actual MMIO register transactions. The restored branch exercises
 * only the public split-ring and read-only block APIs on a new machine.
 */
#include "skrillex/virtio_mmio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) { fprintf(stderr, "line %d: %s\n", __LINE__, #test); exit(1); } } while (0)
#define GPA UINT64_C(0x100004000)
#define MMIO UINT64_C(0xf0000000)
enum { RAM = 4096, SECTOR = 512, QSIZE = 8, DESC = 0x40, AVAIL = 0x100, USED = 0x180,
       HDR = 0x220, DATA = 0x260, STATUS = 0x460, STRIDE = 0x400,
       NEXT = 1, WRITE = 2, IN = 0, OUT = 1 };
static const SkrVirtioSplitLayout layout = {GPA + DESC, GPA + AVAIL, GPA + USED, QSIZE};

typedef struct Media {
    uint8_t bytes[2*SECTOR];
    unsigned reads[2];
} Media;
typedef struct Branch {
    SkrMachine machine;
    SkrVirtioBlock block;
    SkrVirtioMmio transport;
    uint8_t ram[RAM];
    Media media;
} Branch;

/* A caller-owned immutable synthetic medium with per-sector read counters.
 * Replaying an old successful read can leave identical guest bytes. */
static size_t read_sector(void *opaque, uint64_t offset, uint8_t *dst, size_t size) {
    Media *m = opaque;
    CHECK((offset == 0 || offset == SECTOR) && size == SECTOR);
    ++m->reads[offset/SECTOR];
    memcpy(dst, m->bytes+offset, size);
    return size;
}

static void bind(Branch *b) {
    memset(b, 0, sizeof *b);
    for (size_t i=0; i<sizeof b->media.bytes; ++i)
        b->media.bytes[i] = (uint8_t)(i*13 + (i/SECTOR)*79 + 7);
    CHECK(skr_machine_map_ram(&b->machine, GPA, b->ram, RAM,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    SkrVirtioBlockIo io = {.context=&b->media, .read=read_sector};
    CHECK(skr_virtio_block_init_io(&b->block, io, sizeof b->media.bytes));
    CHECK(skr_virtio_block_capacity(&b->block)==2 &&
          skr_virtio_block_features(&b->block)==SKR_VIRTIO_BLOCK_F_RO);
    CHECK(!b->block.io.write && !b->block.io.flush);
}

static uint64_t get(const Branch *b, uint64_t addr, size_t width) {
    uint64_t value;
    CHECK(skr_machine_read_le(&b->machine, addr, width, &value) == SKR_MACHINE_OK);
    return value;
}
static void put(Branch *b, uint64_t addr, size_t width, uint64_t value) {
    CHECK(skr_machine_write_le(&b->machine, addr, width, value) == SKR_MACHINE_OK);
}
static uint16_t index_at(const Branch *b, unsigned ring) {
    return (uint16_t)get(b,GPA+ring+2,2);
}
static void reg(Branch *b, unsigned off, uint32_t val) {
    put(b, MMIO+off, 4, val);
}

/* Standard fresh-device negotiation, intentionally distinct from rebind. */
static void start_mmio(Branch *b) {
    CHECK(skr_virtio_mmio_map(&b->transport,&b->machine,MMIO,&b->block) == SKR_MACHINE_OK);
    CHECK(get(b,MMIO+0x100,4)==2 && get(b,MMIO+0x010,4)==SKR_VIRTIO_BLOCK_F_RO);
    reg(b,0x070,1); reg(b,0x070,3);
    reg(b,0x024,1); reg(b,0x020,1); /* VERSION_1 */
    reg(b,0x024,0); reg(b,0x020,SKR_VIRTIO_BLOCK_F_RO);
    reg(b,0x070,11); CHECK(get(b,MMIO+0x070,4)==11);
    reg(b,0x030,0); reg(b,0x038,QSIZE);
    const uint64_t addrs[] = {layout.descriptors, layout.available, layout.used};
    for (unsigned j=0;j<3;++j) {
        reg(b,0x80+16*j,(uint32_t)addrs[j]);
        reg(b,0x84+16*j,(uint32_t)(addrs[j] >> 32));
    }
    reg(b,0x044,1); reg(b,0x070,15);
    CHECK(get(b,MMIO+0x044,4)==1 && get(b,MMIO+0x070,4)==15);
}

static void descriptor(Branch *b, unsigned slot, unsigned area, size_t length, unsigned flags) {
    uint64_t d = GPA+DESC+16*slot;
    put(b,d,8,GPA+area); put(b,d+8,4,length);
    put(b,d+12,2,flags); put(b,d+14,2,(flags & NEXT) ? slot+1 : 0);
}

/* Two non-overlapping chains, each with a header, sector and status byte.
 * The driver publishes avail.idx last. Each request is submitted once. */
static void submit(Branch *b, unsigned sector, unsigned operation, unsigned suppress) {
    uint16_t n=index_at(b,AVAIL);
    CHECK(n==index_at(b,USED) && sector<2 && operation<=OUT && suppress<=1);
    unsigned head=3*sector, base=STRIDE*sector;
    put(b,GPA+base+HDR,4,operation); put(b,GPA+base+HDR+8,8,sector);
    memset(b->ram+base+DATA, 0xa5, SECTOR);
    b->ram[base+STATUS]=0xff;
    descriptor(b,head,base+HDR,16,NEXT);
    descriptor(b,head+1,base+DATA,SECTOR,NEXT | (operation==IN ? WRITE : 0));
    descriptor(b,head+2,base+STATUS,1,WRITE);
    put(b,GPA+AVAIL,2,suppress);
    put(b,GPA+AVAIL+4+2*(n%QSIZE),2,head);
    put(b,GPA+AVAIL+2,2,(uint16_t)(n+1));
}

static void completed(const Branch *b, unsigned sector, unsigned operation, uint16_t next) {
    CHECK(index_at(b,AVAIL)==next && index_at(b,USED)==next);
    uint64_t elem=GPA+USED+4+8*((uint16_t)(next-1)%QSIZE);
    CHECK(get(b,elem,4)==3*sector && get(b,elem+4,4)==(operation==IN ? 513 : 1));
    CHECK(b->ram[STRIDE*sector+STATUS]==(operation==IN ? 0 : 1));
    if (operation==IN)
        CHECK(!memcmp(b->ram+STRIDE*sector+DATA, b->media.bytes+sector*SECTOR, SECTOR));
}

static void original_step(Branch *a, unsigned sector, unsigned operation, unsigned suppress) {
    uint16_t next=(uint16_t)(index_at(a,AVAIL)+1);
    submit(a,sector,operation,suppress);
    reg(a,0x050,0);
    completed(a,sector,operation,next);
    CHECK(get(a,MMIO+0x060,4)==(uint64_t)!suppress);
    if (!suppress) reg(a,0x064,1);
    CHECK(!skr_virtio_mmio_irq_pending(&a->transport));
}

static void no_work(Branch *b, SkrVirtioSplit *q) {
    uint8_t before[RAM]; memcpy(before,b->ram,RAM);
    unsigned reads0=b->media.reads[0], reads1=b->media.reads[1];
    uint16_t cursor=q->completed;
    int irq=-1;
    CHECK(skr_virtio_split_service(q,skr_virtio_block_request,&b->block,&irq)==SKR_VIRTIO_SPLIT_EMPTY);
    CHECK(!irq && q->completed==cursor && !memcmp(before,b->ram,RAM));
    CHECK(reads0==b->media.reads[0] && reads1==b->media.reads[1]);
}

static void compare_step(Branch *a, Branch *b, SkrVirtioSplit *q,
                         unsigned sector, unsigned operation, unsigned suppress) {
    uint8_t still[RAM]; memcpy(still,a->ram,RAM);
    uint16_t next=(uint16_t)(q->completed+1);
    submit(b,sector,operation,suppress);
    int irq=-1;
    CHECK(skr_virtio_split_service(q,skr_virtio_block_request,&b->block,&irq)==SKR_VIRTIO_SPLIT_OK);
    CHECK(irq==!suppress && q->completed==next);
    completed(b,sector,operation,next);
    no_work(b,q);
    CHECK(!memcmp(a->ram,still,RAM)); /* Only the fresh mapping was touched. */
    original_step(a,sector,operation,suppress);
    CHECK(!memcmp(a->ram,b->ram,RAM));
    CHECK(!memcmp(a->media.bytes,b->media.bytes,sizeof a->media.bytes));
}

static void positive(unsigned requests, unsigned suppress) {
    Branch a,b;
    bind(&a); start_mmio(&a);
    uint8_t original[2*SECTOR]; memcpy(original,a.media.bytes,sizeof original);
    for (unsigned i=0; i<requests; ++i) original_step(&a,0,IN,suppress);
    CHECK(a.media.reads[0]==requests && a.media.reads[1]==0);
    CHECK(!skr_virtio_mmio_poll(&a.transport));
    bind(&b);
    CHECK(a.ram!=b.ram && a.block.io.context!=b.block.io.context);
    CHECK(!memcmp(a.media.bytes,b.media.bytes,sizeof a.media.bytes));
    memcpy(b.ram,a.ram,RAM);
    const uint16_t cursor=a.transport.queues[0].queue.completed;
    CHECK(cursor==(uint16_t)requests);
    SkrVirtioSplit q={0};
    CHECK(skr_virtio_split_rebind_idle(&q,&b.machine,layout,cursor)==SKR_VIRTIO_SPLIT_OK);
    CHECK(q.machine==&b.machine && q.completed==cursor && !memcmp(a.ram,b.ram,RAM));
    no_work(&b,&q);
    CHECK(!b.media.reads[0] && !b.media.reads[1]);
    compare_step(&a,&b,&q,1,IN,!suppress);
    CHECK(!b.media.reads[0] && b.media.reads[1]==1 && a.media.reads[1]==1);
    /* OUT against a read-only device must give IOERR, not mutate the image. */
    compare_step(&a,&b,&q,0,OUT,suppress);
    CHECK(a.media.reads[0]==requests && !b.media.reads[0] && b.media.reads[1]==1);
    CHECK(!memcmp(original,a.media.bytes,sizeof original) && !memcmp(original,b.media.bytes,sizeof original));
    CHECK(q.completed==(uint16_t)(cursor+2));
    printf("cut=%u avail_flags=%u restored_reads=0,1 used_after_IN=%u used_after_OUT=%u "
           "read_only_IOERR=1 equal_ram=4096\n",requests,suppress,(uint16_t)(cursor+1),q.completed);
}

static void refusal(Branch *b, SkrVirtioSplit *q, uint16_t saved, SkrVirtioSplitStatus expected) {
    uint8_t before[RAM], old[sizeof *q];
    memcpy(old,q,sizeof old); memcpy(before,b->ram,RAM);
    CHECK(skr_virtio_split_rebind_idle(q,&b->machine,layout,saved)==expected);
    CHECK(!memcmp(q,old,sizeof old) && !memcmp(b->ram,before,RAM));
    CHECK(!b->media.reads[0] && !b->media.reads[1]);
}

static void pending_and_bad_inputs(void) {
    Branch a,b;
    bind(&a); start_mmio(&a); original_step(&a,0,IN,0);
    bind(&b); memcpy(b.ram,a.ram,RAM);
    SkrVirtioSplit q={.machine=&a.machine,.layout=layout,.completed=77};
    refusal(&b,&q,0,SKR_VIRTIO_SPLIT_MALFORMED);
    put(&b,GPA+USED,2,2); refusal(&b,&q,1,SKR_VIRTIO_SPLIT_MALFORMED);
    put(&b,GPA+USED,2,1); put(&b,GPA+AVAIL,2,2);
    refusal(&b,&q,1,SKR_VIRTIO_SPLIT_MALFORMED);
    put(&b,GPA+AVAIL,2,1);
    uint8_t before[RAM]; memcpy(before,b.ram,RAM);
    CHECK(skr_virtio_split_rebind_idle(&q,&b.machine,layout,1)==SKR_VIRTIO_SPLIT_OK);
    CHECK(!memcmp(before,b.ram,RAM));
    no_work(&b,&q);
    submit(&b,1,IN,1);
    refusal(&b,&q,1,SKR_VIRTIO_SPLIT_RETRY);
    put(&b,GPA+AVAIL+2,2,1+QSIZE+1);
    refusal(&b,&q,1,SKR_VIRTIO_SPLIT_MALFORMED);
    /* Restore the pending advertisement and poll the old, unchanged queue. */
    put(&b,GPA+AVAIL+2,2,2);
    int irq=-1;
    CHECK(skr_virtio_split_service(&q,skr_virtio_block_request,&b.block,&irq)==SKR_VIRTIO_SPLIT_OK);
    completed(&b,1,IN,2);
    CHECK(!irq && get(&b,GPA+USED,2)==1 && get(&b,GPA+AVAIL,2)==1);
    CHECK(!b.media.reads[0] && b.media.reads[1]==1);

    /* A writable-only used header can be initialized, but cannot be verified. */
    Branch c={0};
    memcpy(c.ram,a.ram,RAM);
    CHECK(skr_machine_map_ram(&c.machine,GPA,c.ram,USED,SKR_MACHINE_READ)==SKR_MACHINE_OK);
    CHECK(skr_machine_map_ram(&c.machine,GPA+USED,c.ram+USED,RAM-USED,
                              SKR_MACHINE_WRITE)==SKR_MACHINE_OK);
    refusal(&c,&q,1,SKR_VIRTIO_SPLIT_MEMORY_FAULT);
    puts("unchanged_on_refusal=6 both_suppression_flags_preserved=1");
}

/* Negative transport control. Repeating ordinary negotiation destroys
 * used.idx, loses generation and interrupts, then reissues the old IN even
 * though guest bytes after that duplicate happen to look correct. */
static void transport_control(void) {
    Branch a,b;
    bind(&a); start_mmio(&a);
    submit(&a,0,IN,0); reg(&a,0x050,0); completed(&a,0,IN,1);
    skr_virtio_mmio_config_changed(&a.transport);
    CHECK(get(&a,MMIO+0x060,4)==3 && get(&a,MMIO+0x0fc,4)==1);
    CHECK(a.media.reads[0]==1 && index_at(&a,AVAIL)==index_at(&a,USED));
    bind(&b); memcpy(b.ram,a.ram,RAM); start_mmio(&b);
    CHECK(get(&b,MMIO+0x060,4)==0 && get(&b,MMIO+0x0fc,4)==0);
    CHECK(index_at(&b,USED)==0 && index_at(&b,AVAIL)==1 && !b.media.reads[0]);
    CHECK(skr_virtio_mmio_poll(&b.transport)==1 && b.media.reads[0]==1);
    CHECK(!memcmp(a.ram,b.ram,RAM));
    puts("fresh_mmio_init_reissued_old_IN=1 equal_ram_after_duplicate=4096 "
         "interrupts_before=3 interrupts_after_init=0 generation_before=1 generation_after_init=0");
}

int main(void) {
    positive(1,0); positive(1,1);
    positive(65535,0); positive(65536,1);
    pending_and_bad_inputs();
    transport_control();
    puts("PASS");
    return 0;
}
