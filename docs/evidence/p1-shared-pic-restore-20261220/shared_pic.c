/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Single stopped machine, two RO queues, COM1 and a periodic RTC. The old
 * block suite contributes its fixture constants and codecs only. */
#include "block_fixture.inc"
#include "skrillex/x64_uart16550.h"
#include "skrillex/x64_rtc.h"

enum { COM=SKR_X64_UART16550_COM1_IRQ, DISK=REPLAY_DISK_IRQ,
       MEDIA=REPLAY_MEDIA_IRQ, CLOCK=SKR_X64_RTC_IRQ, CASCADE=2 };
_Static_assert(COM==4 && DISK==5 && MEDIA==6 && CLOCK==8,"unexpected routing");
static const uint64_t base[]={REPLAY_DISK_BASE,REPLAY_MEDIA_BASE};
static const unsigned lines[]={DISK,MEDIA};
enum { DISKS=2, SOURCES=4, DIRECT=0x70, UNMASK=0x8b, BYTES=DISKS*RAM };
typedef struct Card {
    Media media;
    SkrVirtioBlock block;
    unsigned irq;
    SkrX64Pic8259 *pic;
} Card;
typedef struct Devices {
    SkrX64Pic8259 pic;
    SkrX64Uart16550 uart;
    SkrX64Rtc rtc;
    SkrVirtioMmio mm[DISKS];
} Devices;
typedef struct Rig {
    Devices d;
    SkrMachine machine;
    Card card[DISKS];
    uint8_t tx,ram[BYTES];
    unsigned published;
} Rig;
static const unsigned usual[SOURCES]={COM,CLOCK,MEDIA,DISK};
static uint64_t page(unsigned i) { return GPA+i*RAM; }
static SkrVirtioSplitLayout ring(unsigned i) {
    return (SkrVirtioSplitLayout){page(i)+DESC,page(i)+AVAIL,page(i)+USED,QSIZE};
}
static uint32_t io32(Rig *r,unsigned i,unsigned off,unsigned write,uint32_t value) {
    uint64_t x=0;
    if (write) CHECK(skr_machine_write_le(&r->machine,base[i]+off,4,value)==SKR_MACHINE_OK);
    else CHECK(skr_machine_read_le(&r->machine,base[i]+off,4,&x)==SKR_MACHINE_OK);
    return (uint32_t)x;
}
#define WR(i,k,v) ((void)io32(r,(i),(k),1,(v)))
#define RD(i,k) io32(r,(i),(k),0,0)
static void pic_write(Rig *r,unsigned portno,uint32_t v) {
    CHECK(skr_x64_pic8259_port_io(&r->d.pic,(uint16_t)portno,1,1,&v)==SKR_MACHINE_OK);
}
static unsigned uart(Rig *r,unsigned regno,unsigned write,uint32_t value) {
    CHECK(skr_x64_uart16550_port_io(&r->d.uart,SKR_X64_UART16550_COM1_BASE+regno,
                                    1,write,&value)==SKR_MACHINE_OK);
    return value;
}
static unsigned cmos(Rig *r,unsigned index,unsigned write,uint32_t value) {
    uint32_t n=index;
    CHECK(skr_x64_rtc_port_io(&r->d.rtc,0x70,1,1,&n)==SKR_MACHINE_OK);
    CHECK(skr_x64_rtc_port_io(&r->d.rtc,0x71,1,write,&value)==SKR_MACHINE_OK);
    return value;
}
static void com1_irq(void *pic,unsigned level) {
    CHECK(skr_x64_pic8259_set_irq(pic,COM,level));
}
static void block_irq(void *p,unsigned level) {
    Card *c=p;
    CHECK(skr_x64_pic8259_set_irq(c->pic,c->irq,level));
}
static void connect_one(Devices *d,Card c[DISKS],unsigned irq) {
    if (irq==COM) skr_x64_uart16550_connect_irq(&d->uart,com1_irq,&d->pic);
    else if (irq==CLOCK) skr_x64_rtc_advance(&d->rtc,&d->pic,0);
    else {
        unsigned i=irq-DISK;
        CHECK(i<DISKS);
        c[i].pic=&d->pic; c[i].irq=irq;
        skr_virtio_mmio_connect_irq(&d->mm[i],block_irq,&c[i]);
    }
}
static void blank(Rig *r) {
    memset(r,0,sizeof *r);
    CHECK(skr_machine_map_ram(&r->machine,GPA,r->ram,BYTES,RW)==SKR_MACHINE_OK);
    skr_x64_pic8259_init(&r->d.pic);
    CHECK(skr_x64_uart16550_init(&r->d.uart,&r->tx,1));
    r->d.uart.msr=0xb0;
    skr_x64_rtc_init(&r->d.rtc);
    /* Match replay.c, where the optional second medium maps first. */
    for (unsigned order=0;order<DISKS;order++) {
        unsigned i=1-order;
        Card *c=&r->card[i];
        for (size_t j=0;j<sizeof c->media.bytes;j++) c->media.bytes[j]=(uint8_t)(j*31+79*i+j/SECTOR);
        SkrVirtioBlockIo io={.context=&c->media,.read=read_sector};
        CHECK(skr_virtio_block_init_io(&c->block,io,sizeof c->media.bytes));
        CHECK(skr_virtio_mmio_map(&r->d.mm[i],&r->machine,base[i],&c->block)==SKR_MACHINE_OK);
    }
}
static void start_card(Rig *r,unsigned i) {
    WR(i,REG_STATUS,1); WR(i,REG_STATUS,3);
    WR(i,REG_DRIVER_FEATURES_SEL,1); WR(i,REG_DRIVER_FEATURES,1);
    WR(i,REG_DRIVER_FEATURES_SEL,0); WR(i,REG_DRIVER_FEATURES,RO);
    WR(i,REG_STATUS,11); WR(i,REG_QUEUE_NUM,QSIZE);
    const uint64_t addr[]={page(i)+DESC,page(i)+AVAIL,page(i)+USED};
    for (unsigned j=0;j<3;j++) {
        WR(i,0x80+16*j,(uint32_t)addr[j]); WR(i,0x84+16*j,(uint32_t)(addr[j]>>32));
    }
    WR(i,REG_QUEUE_READY,1); WR(i,REG_STATUS,15);
}
static void read_once(Rig *r,unsigned i,unsigned sector) {
    uint8_t *p=r->ram+i*RAM;
    CHECK(word(p+AVAIL+2,2)==sector && word(p+USED+2,2)==sector && sector<2);
    const unsigned offset[]={HDR,DATA,STATUS},size[]={16,SECTOR,1},flags[]={1,3,2};
    for (unsigned j=0;j<3;j++) {
        uint8_t *d=p+DESC+j*16;
        write_le(d,8,page(i)+offset[j]); write_le(d+8,4,size[j]);
        write_le(d+12,2,flags[j]); write_le(d+14,2,j+1);
    }
    write_le(p+HDR+8,8,sector);
    p[STATUS]=0xff;
    write_le(p+AVAIL+2,2,sector+1);
    WR(i,REG_QUEUE_NOTIFY,0);
    CHECK(!p[STATUS] && word(p+USED+2,2)==sector+1 && word(p+USED+8+8*sector,4)==513);
    CHECK(!memcmp(p+DATA,r->card[i].media.bytes+sector*SECTOR,SECTOR));
    CHECK(r->card[i].media.reads[sector]==1);
    if (!sector && !i) skr_virtio_mmio_config_changed(&r->d.mm[i]);
}

/* The fixed fixture has one completion per queue. The varying portions
 * below share one epoch and one external digest, including all RAM seals. */
enum { PIC_AT=16, CARDS_AT=48, CARD_SIZE=28, UART_AT=104, RTC_AT=136,
       RAM_AT=270, MEDIA_AT=302, LENGTH=366 };
typedef struct Cut { uint8_t w[LENGTH]; } Cut;
static void pic_bytes(uint8_t *w,const SkrX64Pic8259 *p) {
    pack_chip(w,&p->master); pack_chip(w+10,&p->slave);
    write_le(w+20,2,p->line_level); write_le(w+22,2,p->elcr); write_le(w+24,8,p->accepted);
}
static int pic_same(const uint8_t *w,const SkrX64Pic8259 *p) {
    uint8_t data[32]; pic_bytes(data,p); return !memcmp(w,data,sizeof data);
}
static int pic_valid(const SkrX64Pic8259 *p) {
    const SkrX64Pic8259Chip *m=&p->master,*s=&p->slave;
    uint8_t old[20]; pack_chip(old,m); pack_chip(old+10,s);
    const uint8_t fixed[20]={m->irr,m->isr,m->imr,8,7,0,0,0,0,0,s->irr,s->isr,0xfe,0x70,7};
    unsigned active=0;
    for (unsigned i=0;i<8;i++) active+=(m->isr>>i)&1;
    /* No source in this particular cut family has completed EOI while
     * leaving an edge input high. A lower line may retain a pending edge. */
    const unsigned history=m->irr|m->isr|((unsigned)(s->irr|s->isr)<<8);
    return !(p->line_level&~history) &&
        !memcmp(old,fixed,20) && (m->imr==UNMASK || m->imr==(UNMASK|0x40)) &&
        !(p->line_level&~(DIRECT|0x100)) && !(p->elcr&~DIRECT) &&
        !(m->irr&~DIRECT) && !(m->isr&~(DIRECT|4)) && s->irr<=1 && s->isr<=1 &&
        (!s->isr || (m->isr&4)) && p->accepted>=active && p->accepted<UINT64_MAX-16 &&
        (m->irr&p->elcr)==(p->line_level&p->elcr&~m->isr);
}
static void capture(const Rig *r,uint64_t epoch,Cut *c) {
    const Devices *d=&r->d;
    CHECK(r->published && epoch && pic_valid(&d->pic));
    uint8_t *w=c->w;
    memset(w,0,LENGTH); memcpy(w,"SKRIRQ01",8); write_le(w+8,8,epoch);
    pic_bytes(w+PIC_AT,&d->pic); sum(r->ram,BYTES,w+RAM_AT);
    for (unsigned i=0;i<DISKS;i++) {
        uint8_t *f=w+CARDS_AT+CARD_SIZE*i;
        const SkrVirtioMmio *m=&d->mm[i];
        const SkrVirtioMmioQueue *q=&m->queues[0];
        CHECK(m->machine==&r->machine && q->queue.machine==m->machine &&
              m->endpoint.context==&r->card[i].block && m->irq_context==&r->card[i] &&
              m->set_irq==block_irq && r->card[i].pic==&d->pic && r->card[i].irq==lines[i] &&
              m->status==15 && m->driver_features==FEATURES && !m->device_feature_selector &&
              !m->driver_feature_selector && !m->queue_selector && q->ready==1 &&
              layout_equal(q->layout,ring(i)) && layout_equal(q->queue.layout,q->layout) &&
              q->queue.completed==1 && word(r->ram+i*RAM+AVAIL+2,2)==1 &&
              word(r->ram+i*RAM+USED+2,2)==1 && r->card[i].media.reads[0]==1);
        write_le(f,8,base[i]); write_le(f+8,4,lines[i]); write_le(f+12,8,page(i));
        write_le(f+20,4,m->interrupts); write_le(f+24,4,m->config_generation);
        sum(r->card[i].media.bytes,2*SECTOR,w+MEDIA_AT+32*i);
    }
    const SkrX64Uart16550 *u=&d->uart;
    CHECK(u->tx_data==&r->tx && u->tx_capacity==1 && !u->tx_length && !u->tx_total &&
          !u->tx_dropped && !u->scr && !u->dlm && !u->msr_delta && !u->rx_overrun &&
          u->set_irq==com1_irq && u->irq_context==&d->pic && d->rtc.pic==&d->pic);
    uint8_t *v=w+UART_AT;
    v[0]=u->ier; v[1]=u->fcr; v[2]=u->mcr; v[3]=u->lcr; v[4]=u->dll; v[5]=u->msr;
    v[6]=u->thre_pending; v[7]=u->irq_level; v[8]=u->rx_ready; v[9]=u->rx_head;
    write_le(v+12,4,u->rx_idle); memcpy(v+16,u->rx_fifo,16);
    v=w+RTC_AT; memcpy(v,d->rtc.ram,128); v[128]=d->rtc.index; v[129]=d->rtc.nmi_disabled;
    write_le(v+130,4,d->rtc.phase);
}

/* The restore coordinator requires an exact fresh target built by blank().
 * Imported scalar state and callbacks are rehearsed on private copies. */
static int fresh(const Rig *r) {
    const Devices *d=&r->d;
    const SkrX64Uart16550 *u=&d->uart;
    SkrX64Pic8259 reset; skr_x64_pic8259_init(&reset);
    uint8_t expected[32]; pic_bytes(expected,&reset);
    SkrX64Rtc rtc; skr_x64_rtc_init(&rtc);
    if (r->published || u->set_irq || u->irq_context || u->tx_data!=&r->tx ||
        u->tx_capacity!=1 || u->tx_length || u->tx_dropped || u->tx_total ||
        u->ier || u->lcr || u->mcr || u->scr || u->dll!=1 || u->dlm || u->fcr ||
        u->msr!=0xb0 || u->msr_delta || u->rx_ready || u->rx_head || u->rx_idle ||
        u->thre_pending || u->irq_level || u->rx_overrun || memcmp(u->rx_fifo,(uint8_t[16]){0},16) ||
        d->rtc.pic || d->rtc.phase || d->rtc.index || d->rtc.nmi_disabled ||
        memcmp(d->rtc.ram,rtc.ram,128) || !pic_same(expected,&d->pic) ||
        r->machine.region_count!=3) return 0;
    const SkrMachineRegion *ram=&r->machine.regions[0];
    if (ram->base!=GPA || ram->last!=GPA+BYTES-1 || ram->ram!=r->ram || ram->permissions!=RW)
        return 0;
    for (unsigned i=0;i<DISKS;i++) {
        const Card *c=&r->card[i];
        const SkrVirtioMmio *m=&d->mm[i];
        const SkrMachineRegion *mr=&r->machine.regions[2-i];
        if (mr->base!=base[i] || mr->last!=base[i]+SKR_VIRTIO_MMIO_BYTES-1 ||
            mr->context!=m || mr->read!=mmio_read || mr->write!=mmio_write || mr->ram ||
            mr->permissions!=RW || c->pic || c->irq || c->media.reads[0] || c->media.reads[1] ||
            c->block.image || c->block.io.context!=&c->media || c->block.io.read!=read_sector ||
            c->block.io.write || c->block.io.flush || c->block.size!=2*SECTOR ||
            m->machine!=&r->machine || m->block!=&c->block || m->endpoint.context!=m->block ||
            m->endpoint.request!=block_request || m->endpoint.read_config!=block_config ||
            m->endpoint.write_config || m->endpoint.reset || m->endpoint.device_id!=2 ||
            m->endpoint.queue_count!=1 || m->endpoint.config_bytes!=8 ||
            m->endpoint.offered_features!=RO || m->endpoint.required_features!=RO ||
            m->set_irq || m->irq_context || m->driver_features || m->device_feature_selector ||
            m->driver_feature_selector || m->queue_selector || m->status || m->interrupts ||
            m->config_generation) return 0;
        for (unsigned j=0;j<SKR_VIRTIO_MMIO_MAX_QUEUES;j++)
            if (!empty_queue(&m->queues[j])) return 0;
    }
    return 1;
}
static int stage_io(Devices *d,const uint8_t *w) {
    const uint8_t *v=w+UART_AT;
    SkrX64Uart16550 *u=&d->uart;
    if (v[2]!=8 || v[3]!=3 || v[4]!=1 || v[5]!=0xb0 || v[7]>1 ||
        v[9] || v[10] || v[11] || memcmp(v+17,(uint8_t[15]){0},15)) return 0;
    u->ier=v[0]; u->fcr=v[1]; u->mcr=v[2]; u->lcr=v[3]; u->dll=v[4]; u->msr=v[5];
    u->thre_pending=v[6]; u->irq_level=v[7]; u->rx_ready=v[8]; u->rx_head=v[9];
    u->rx_idle=(uint32_t)word(v+12,4); memcpy(u->rx_fifo,v+16,16);
    if (u->ier==2) {
        if (u->fcr!=1 || u->thre_pending!=1 || u->rx_ready || u->rx_fifo[0] || u->rx_idle) return 0;
    } else if (u->ier!=1 || (u->fcr!=1 && u->fcr!=0x41) || (u->fcr==1 && u->rx_idle) ||
               u->thre_pending ||
               u->rx_ready!=1 || u->rx_fifo[0]!='x') return 0;

    /* Only the first deterministic periodic event and its C-register ACK.
     * Use detached replay to validate the retained RTC including phase. */
    v=w+RTC_AT;
    SkrX64Rtc *rtc=&d->rtc;
    skr_x64_rtc_init(rtc);
    rtc->ram[11]|=0x40; rtc->index=11;
    if (word(v+130,4)) {
        uint64_t ticks=skr_x64_rtc_deadline(rtc);
        if (!ticks) return 0;
        skr_x64_rtc_advance(rtc,NULL,ticks);
        if (v[128]==12) { rtc->index=12; rtc->ram[12]=0; }
    }
    return !memcmp(rtc->ram,v,128) && v[128]==rtc->index && !v[129] &&
           word(v+130,4)==rtc->phase;
}
static int restore_all(Rig *r,const Cut *c,const uint8_t h[32],uint64_t epoch,
                       const unsigned order[SOURCES]) {
    const uint8_t *w=c->w;
    if (!epoch || !same_digest(w,LENGTH,h) || memcmp(w,"SKRIRQ01",8) ||
        word(w+8,8)!=epoch || !fresh(r) || !same_digest(r->ram,BYTES,w+RAM_AT)) return 0;
    Devices d=r->d;
    const uint8_t *p=w+PIC_AT;
    d.pic=(SkrX64Pic8259){.master=unpack_chip(p),.slave=unpack_chip(p+10),
         .line_level=(uint16_t)word(p+20,2),.elcr=(uint16_t)word(p+22,2),.accepted=word(p+24,8)};
    if (!pic_valid(&d.pic) || !stage_io(&d,w)) return 0;
    for (unsigned i=0;i<DISKS;i++) {
        const uint8_t *f=w+CARDS_AT+CARD_SIZE*i;
        const uint8_t *ram=r->ram+i*RAM;
        if (word(f,8)!=base[i] || word(f+8,4)!=lines[i] || word(f+12,8)!=page(i) ||
            word(f+20,4)>(i ? 1u : 3u) || word(f+24,4)!=1-i ||
            !same_digest(r->card[i].media.bytes,2*SECTOR,w+MEDIA_AT+32*i) ||
            word(ram+AVAIL,2) || word(ram+USED,2)) return 0;
        SkrVirtioMmio *m=&d.mm[i];
        m->status=15; m->driver_features=FEATURES;
        m->interrupts=(uint32_t)word(f+20,4); m->config_generation=(uint32_t)word(f+24,4);
        m->queues[0].ready=1; m->queues[0].layout=ring(i);
        if (skr_virtio_split_rebind_idle(&m->queues[0].queue,&r->machine,ring(i),1)!=
            SKR_VIRTIO_SPLIT_OK) return 0;
    }
    /* Every initial callback must leave every PIC bit unchanged. Never
     * probe IIR for admission, since reading it can consume THRE. */
    Devices dry=d;
    Card scratch[DISKS]={0};
    unsigned seen=0;
    for (unsigned j=0;j<SOURCES;j++) {
        unsigned irq=order[j];
        if ((irq!=COM && irq!=CLOCK && irq!=DISK && irq!=MEDIA) || (seen&(1u<<irq))) return 0;
        seen|=1u<<irq;
        connect_one(&dry,scratch,irq);
        if (!pic_same(p,&dry.pic) || dry.uart.irq_level!=d.uart.irq_level ||
            dry.rtc.ram[12]!=d.rtc.ram[12]) return 0;
    }
    if (d.uart.fcr==0x41 && skr_x64_uart16550_deadline(&dry.uart)!=1) return 0;
    /* d has no IRQ callback yet. Its MMIO bindings already point at the
     * new machine. No temporary receiver or PIC pointer enters r. */
    r->d=d;
    for (unsigned j=0;j<SOURCES;j++) connect_one(&r->d,r->card,order[j]);
    r->published=1;
    return 1;
}

enum { ALL_PENDING, NESTED, LOW_EDGE, HALF_EOI };
static int peek_irq(Rig *r) {
    uint8_t v=0;
    SkrX64InterruptSource src=skr_x64_pic8259_source(&r->d.pic);
    if (!src.peek(src.context,&v)) return -1;
    CHECK(v==0x70 || (v>=8+COM && v<=8+MEDIA));
    return v==0x70 ? CLOCK : v-8;
}
static void take(Rig *r,unsigned irq) {
    CHECK(peek_irq(r)==(int)irq);
    SkrX64InterruptSource src=skr_x64_pic8259_source(&r->d.pic);
    CHECK(src.accept(src.context,irq==CLOCK ? 0x70 : 8+irq));
}
static void eoi(Rig *r) { pic_write(r,0x20,0x20); }
static void rtc_ack(Rig *r) {
    CHECK(cmos(r,12,0,0)==0xc0);
    pic_write(r,0xa0,0x20);
    CHECK(!r->d.pic.slave.isr && (r->d.pic.master.isr&4) && peek_irq(r)==-1);
}
static void make_cut(Rig *r,unsigned mode) {
    blank(r);
    for (unsigned j=0;j<SOURCES;j++) connect_one(&r->d,r->card,usual[j]);
    r->published=1;
    pic_write(r,0x21,UNMASK|(mode==HALF_EOI?0x40:0));
    pic_write(r,0xa1,0xfe);
    pic_write(r,0x4d0,mode==NESTED ? 0 : mode==LOW_EDGE ? 0x20 : 0x60);
    start_card(r,1); start_card(r,0);
    read_once(r,1,0);
    if (mode==NESTED) take(r,MEDIA);
    if (mode==LOW_EDGE) WR(1,REG_INTERRUPT_ACK,1);
    read_once(r,0,0);
    if (mode==NESTED) take(r,DISK);
    uart(r,3,1,3); uart(r,4,1,8); uart(r,2,1,mode==LOW_EDGE ? 0x41 : 1);
    uart(r,1,1,mode==NESTED ? 2 : 1);
    if (mode==NESTED) take(r,COM);
    else CHECK(skr_x64_uart16550_receive(&r->d.uart,'x'));
    if (mode==LOW_EDGE) {
        uint64_t ticks=skr_x64_uart16550_deadline(&r->d.uart);
        CHECK(ticks>1); skr_x64_uart16550_advance(&r->d.uart,ticks-1);
        CHECK(skr_x64_uart16550_deadline(&r->d.uart)==1);
    }
    cmos(r,11,1,0x42);
    if (mode!=LOW_EDGE)
        skr_x64_rtc_advance(&r->d.rtc,&r->d.pic,skr_x64_rtc_deadline(&r->d.rtc));
    if (mode==HALF_EOI) { take(r,CLOCK); rtc_ack(r); }
    CHECK(peek_irq(r)==(mode==LOW_EDGE ? DISK : mode==HALF_EOI ? -1 : CLOCK));
}

/* An independent IRQ sequence is required in addition to the match against
 * the uninterrupted branch. Save every acceptance and EOI for comparison. */
typedef struct Trace { uint8_t bytes[32*24]; unsigned n; } Trace;
static void mark(const Rig *r,Trace *log) {
    CHECK(log->n<24);
    pic_bytes(log->bytes+32*log->n++,&r->d.pic);
}
static void continuation(Rig *r,unsigned mode,Trace *log) {
    mark(r,log);
    for (unsigned i=0;i<DISKS;i++) {
        CHECK(!skr_virtio_mmio_poll(&r->d.mm[i]));
        CHECK(RD(i,REG_QUEUE_READY)==1 && RD(i,REG_CONFIG)==2);
        CHECK(RD(i,REG_INTERRUPT_STATUS)==(i ? (mode==LOW_EDGE ? 0u : 1u) : 3u));
    }
    if (mode==LOW_EDGE) {
        CHECK(skr_x64_uart16550_deadline(&r->d.uart)==1);
        take(r,DISK); mark(r,log); CHECK(peek_irq(r)==-1);
        skr_x64_uart16550_advance(&r->d.uart,1);
        take(r,COM); mark(r,log);
        CHECK(uart(r,2,0,0)==0xcc && uart(r,0,0,0)=='x');
        eoi(r); mark(r,log);
        CHECK(peek_irq(r)==-1);
        WR(0,REG_INTERRUPT_ACK,1); CHECK(RD(0,REG_INTERRUPT_STATUS)==2);
        eoi(r); mark(r,log);
        take(r,DISK); mark(r,log); /* still-asserted level reappears */
    } else {
        if (mode!=HALF_EOI) {
            take(r,CLOCK); mark(r,log);
            rtc_ack(r); mark(r,log);
        }
        eoi(r); mark(r,log);
        if (mode!=NESTED) take(r,COM);
        else CHECK(peek_irq(r)==-1);
        mark(r,log);
        if (mode==NESTED) CHECK(uart(r,2,0,0)==0xc2 && uart(r,2,0,0)==0xc1);
        else CHECK(uart(r,2,0,0)==0xc4 && uart(r,0,0,0)=='x');
        eoi(r); mark(r,log);
        if (mode!=NESTED) take(r,DISK);
        else CHECK(peek_irq(r)==-1);
        mark(r,log);
        WR(0,REG_INTERRUPT_ACK,1); CHECK(RD(0,REG_INTERRUPT_STATUS)==2);
    }
    WR(0,REG_INTERRUPT_ACK,2); eoi(r); mark(r,log);
    if (mode==HALF_EOI) { CHECK(peek_irq(r)==-1); pic_write(r,0x21,UNMASK); }
    if (mode!=NESTED) take(r,MEDIA);
    else CHECK(peek_irq(r)==-1);
    mark(r,log);
    if (mode!=LOW_EDGE) WR(1,REG_INTERRUPT_ACK,1);
    eoi(r); mark(r,log);
    CHECK(peek_irq(r)==-1 && !r->d.pic.line_level && !r->d.pic.master.irr &&
          !r->d.pic.master.isr && !r->d.pic.slave.irr && !r->d.pic.slave.isr);
    CHECK(r->d.pic.accepted==4);
    /* Both fresh MMIO endpoints and both other sources must also work
     * after the interrupted sequence. No previous request can be replayed. */
    read_once(r,1,1); read_once(r,0,1);
    uart(r,1,1,1); uart(r,2,1,1); CHECK(skr_x64_uart16550_receive(&r->d.uart,'y'));
    skr_x64_rtc_advance(&r->d.rtc,&r->d.pic,skr_x64_rtc_deadline(&r->d.rtc));
    take(r,CLOCK); mark(r,log); rtc_ack(r); mark(r,log); eoi(r);
    take(r,COM); mark(r,log); CHECK(uart(r,0,0,0)=='y'); eoi(r);
    take(r,DISK); mark(r,log); WR(0,REG_INTERRUPT_ACK,1); eoi(r);
    take(r,MEDIA); mark(r,log); WR(1,REG_INTERRUPT_ACK,1); eoi(r);
    mark(r,log);
    CHECK(peek_irq(r)==-1 && !r->d.pic.line_level && !r->d.pic.master.isr &&
          !r->d.pic.slave.isr && r->d.pic.accepted==8);
}
static void permutations(unsigned mode) {
    Rig a,b;
    make_cut(&a,mode);
    Cut cut;
    capture(&a,42,&cut);
    uint8_t seal[32],ram[BYTES];
    sum(cut.w,LENGTH,seal);
    memcpy(ram,a.ram,BYTES);
    Trace expected={0}; continuation(&a,mode,&expected);
    unsigned cases=0;
    for (unsigned n=0;n<256;n++) {
        unsigned order[SOURCES],seen=0;
        for (unsigned j=0;j<SOURCES;j++) {
            unsigned k=(n>>(2*j))&3u;
            order[j]=usual[k]; seen|=1u<<k;
        }
        if (seen!=15) continue;
        blank(&b); memcpy(b.ram,ram,BYTES);
        CHECK(restore_all(&b,&cut,seal,42,order));
        CHECK(pic_same(cut.w+PIC_AT,&b.d.pic) && !memcmp(ram,b.ram,BYTES));
        Trace actual={0}; continuation(&b,mode,&actual);
        CHECK(expected.n==actual.n && !memcmp(actual.bytes,expected.bytes,32*actual.n));
        CHECK(!memcmp(a.ram,b.ram,BYTES));
        for (unsigned i=0;i<DISKS;i++) {
            CHECK(!b.card[i].media.reads[0] && b.card[i].media.reads[1]==1);
            CHECK(same_digest(b.card[i].media.bytes,2*SECTOR,cut.w+MEDIA_AT+32*i));
            CHECK(b.d.mm[i].queues[0].queue.completed==2 && !b.d.mm[i].interrupts);
        }
        cases++;
    }
    CHECK(cases==24);
    const uint8_t *p=cut.w+PIC_AT;
    printf("cut=%u master_irr=%02x master_isr=%02x slave_irr=%02x lines=%04x "
           "orders=%u matched_pic_points=%u accepts=8 restored_reads=0,1/0,1\n",
           mode,p[0],p[1],p[10],(unsigned)word(p+20,2),cases,expected.n);
}
static unsigned refusals;
static void fail(Rig *r,const Cut *c,const uint8_t *h,uint64_t epoch,const unsigned *order) {
    uint8_t before[sizeof *r]; memcpy(before,r,sizeof *r);
    int ok=restore_all(r,c,h,epoch,order);
    if (ok) fprintf(stderr,"unexpected acceptance at control %u\n",refusals+1);
    CHECK(!ok && !memcmp(before,r,sizeof *r));
    refusals++;
}
static void exclusions(void) {
    Rig a,b;
    make_cut(&a,ALL_PENDING); blank(&b); memcpy(b.ram,a.ram,BYTES);
    Cut c,m;
    capture(&a,42,&c);
    uint8_t h[32],altered[32]; sum(c.w,LENGTH,h);
    fail(&b,&c,h,41,usual);
    fail(&b,&c,h,42,(unsigned[]){COM,MEDIA,DISK,COM});
    fail(&b,&c,h,42,(unsigned[]){COM,MEDIA,DISK,99});
    m=c; m.w[PIC_AT+24]^=1; fail(&b,&m,h,42,usual);
    const unsigned offsets[]={PIC_AT,PIC_AT+2,PIC_AT+10,PIC_AT+11,PIC_AT+20,
        PIC_AT+21,PIC_AT+22,CARDS_AT+CARD_SIZE,CARDS_AT+CARD_SIZE+8,
        CARDS_AT+CARD_SIZE+12,CARDS_AT+CARD_SIZE+20,UART_AT+7,UART_AT+8,
        UART_AT+9,UART_AT+11,RTC_AT+12,RTC_AT+130,MEDIA_AT+32};
    for (unsigned j=0;j<sizeof offsets/sizeof *offsets;j++) {
        m=c; m.w[offsets[j]]^=1; sum(m.w,LENGTH,altered); fail(&b,&m,altered,42,usual);
    }
    /* Coherent-looking line and IRR mismatch. Only the actual attached
     * endpoint can distinguish it. Include a last-source failure. */
    for (unsigned irq=COM;irq<=CLOCK;irq++) {
        if (irq==7) continue;
        m=c;
        m.w[PIC_AT+20+irq/8]^=(uint8_t)(1u<<(irq%8));
        m.w[PIC_AT+(irq==CLOCK ? 10 : 0)]^=(uint8_t)(1u<<(irq%8));
        sum(m.w,LENGTH,altered); fail(&b,&m,altered,42,usual);
    }
    b.ram[RAM+AVAIL+2]=2;
    m=c; sum(b.ram,BYTES,m.w+RAM_AT); sum(m.w,LENGTH,altered);
    fail(&b,&m,altered,42,usual); b.ram[RAM+AVAIL+2]=1;
    b.card[1].block.io.context=&b.card[0].media;
    fail(&b,&c,h,42,usual); b.card[1].block.io.context=&b.card[1].media;
    b.d.uart.rx_overrun=1; fail(&b,&c,h,42,usual); b.d.uart.rx_overrun=0;
    b.d.pic.master.imr=0; fail(&b,&c,h,42,usual); b.d.pic.master.imr=0xff;
    b.d.rtc.phase=1; fail(&b,&c,h,42,usual); b.d.rtc.phase=0;
    make_cut(&a,LOW_EDGE);
    capture(&a,42,&m);
    m.w[UART_AT+12]^=2;
    sum(m.w,LENGTH,altered); fail(&b,&m,altered,42,usual);
    CHECK(restore_all(&b,&c,h,42,usual));
    fail(&b,&c,h,42,usual);
    printf("refused=%u full_destination_unchanged=1\n",refusals);
}
static void wrong_order(void) {
    Rig a,b;
    make_cut(&a,NESTED);
    /* Connecting the cold COM1 first drives low. Connecting the saved
     * high THRE source then inserts a second edge while IRQ4 is in service. */
    blank(&b); b.d.pic=a.d.pic; connect_one(&b.d,b.card,COM);
    SkrX64Uart16550 saved=a.d.uart;
    saved.set_irq=NULL; saved.irq_context=NULL; saved.tx_data=&b.tx;
    skr_x64_uart16550_connect_irq(&saved,com1_irq,&b.d.pic);
    CHECK((b.d.pic.master.irr&0x10) && !(a.d.pic.master.irr&0x10));
    CHECK(uart(&a,2,0,0)==0xc2 && uart(&a,2,0,0)==0xc1);
    /* Probing the actual IIR consumed the request. */
    CHECK(!a.d.uart.thre_pending && !a.d.uart.irq_level);
    make_cut(&a,LOW_EDGE);
    blank(&b); b.d.pic=a.d.pic;
    connect_one(&b.d,b.card,DISK); /* initially low, wrong for pending level */
    CHECK((a.d.pic.master.irr&0x20) && !(b.d.pic.master.irr&0x20));
    /* Rebuilding IRR solely from levels loses an already lowered edge. */
    b.d.pic=a.d.pic; b.d.pic.master.irr=0;
    for (unsigned i=COM;i<=MEDIA;i++)
        CHECK(skr_x64_pic8259_set_irq(&b.d.pic,i,(a.d.pic.line_level>>i)&1));
    CHECK((a.d.pic.master.irr&0x40) && !(b.d.pic.master.irr&0x40));
    puts("wrong_order=extra_COM1_edge,lost_disk_level,lost_media_latch destructive_IIR_probe=1");
}
int main(void) {
    printf("wire=%u RAM=%u IRQ=4,5,6,8 cascade=2\n",LENGTH,BYTES);
    for (unsigned m=0;m<4;m++) permutations(m);
    exclusions(); wrong_order();
    puts("PASS");
    return 0;
}
