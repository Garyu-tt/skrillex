/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bridge the public negotiation fixture to a CPU-visible MMIO window. */
#include "join.h"
#include "fixture.inc"
static SkrX64Pic8259 *cpu_pic;
#define __wrap_skr_machine_map_mmio map_gpu
#include "negotiation.inc"
#undef __wrap_skr_machine_map_mmio

static Audit audit;
_Static_assert(GPU_RAM==DMA_GPA && GPU_RAM+GPU_RAM_SIZE<((uint64_t)1<<36) &&
               GPU_MMIO==REPLAY_GPU_BASE && GPU_BACKING==0x10000 &&
               sizeof(Image)==GRAPH_BYTES && STEPS==27 && REPLAY_GPU_BASE==0xf0003000,
               "changed map or codec");
SkrMachineStatus __wrap_skr_machine_map_mmio(SkrMachine *m,uint64_t addr,size_t n,
        unsigned perms,void *owner,SkrMachineMmioRead read,SkrMachineMmioWrite write) {
    if (mapping) return map_gpu(m,addr,n,perms,owner,read,write);
    CHECK(!building);
    return __real_skr_machine_map_mmio(m,addr,n,perms,owner,read,write);
}

/* Absolute MOV r/m32,imm32 and MOV EAX,r/m32. No machine bytes come
 * from the image. Only the compiled-in protocol supplies addresses. */
size_t instructions(uint8_t *p,unsigned steps) {
    CHECK(steps<=STEPS);
    uint8_t *q=p;
    for (unsigned i=0;i<steps;i++) {
        const Access *op=&plan[i];
        *q++=op->write ? 0xc7 : 0x8b;
        *q++=0x04; *q++=0x25;
        gpu_put(q,4,GPU_VA+op->offset); q+=4;
        if (op->write) { gpu_put(q,4,op->value); q+=4; }
    }
    return (size_t)(q-p);
}
static unsigned stage(unsigned steps) {
    for (unsigned i=0;i<=LAST;i++) if (steps==phases[i].n) return i;
    CHECK(0); return 0;
}

void attach_graphics(SkrMachine *m,SkrX64Pic8259 *pic,const uint8_t *image,unsigned steps) {
    CHECK(!cpu_pic && !audit.owner && !(pic->line_level & IRQ_BIT) &&
          !(pic->slave.irr & SLAVE_BIT) && !(pic->slave.isr & SLAVE_BIT));
    cpu_pic=pic;
    if (image) {
        Image in; uint32_t hash[8];
        memcpy(in.bytes,image,GRAPH_BYTES); sha256(in.bytes,GRAPH_BYTES,hash);
        CHECK(restore(&audit,&in,stage(steps),hash));
    } else start(&audit,NULL);
    Trial *t=audit.owner;
    CHECK(t->n==1 && t->irq[0]=='0');
    CHECK(skr_machine_map_ram(m,GPU_RAM,t->f.ram,GPU_RAM_SIZE,3)==SKR_MACHINE_OK);
    CHECK(skr_machine_map_mmio(m,REPLAY_GPU_BASE,SKR_VIRTIO_MMIO_BYTES,3,
                               &audit,audit_read,audit_write)==SKR_MACHINE_OK);
}

static int joined(const SkrMachine *m,const SkrX64Pic8259 *pic,unsigned steps) {
    if (!cpu_pic || cpu_pic!=pic || !audit.owner || m->region_count!=6 ||
        (pic->line_level&IRQ_BIT) || pic->slave.irr || pic->slave.isr) return 0;
    unsigned match=0;
    for (unsigned i=0;i<m->region_count;i++) {
        const SkrMachineRegion *r=m->regions+i;
        if (r->permissions!=3) continue;
        if (r->base==GPU_RAM && r->last==GPU_RAM+GPU_RAM_SIZE-1 && r->ram==audit.owner->f.ram &&
            !r->context && !r->read && !r->write) match|=1;
        if (r->base==REPLAY_GPU_BASE && r->last==REPLAY_GPU_BASE+SKR_VIRTIO_MMIO_BYTES-1 &&
            r->context==&audit && r->read==audit_read && r->write==audit_write && !r->ram) match|=2;
    }
    return match==3 && ready_to_save(&audit,stage(steps)) &&
           gpu_get(audit.owner->f.ram+GPU_BACKING,4)==MARK;
}

void check_graphics(SkrMachine *m,SkrX64Pic8259 *pic,uint8_t *out,unsigned steps,int negative) {
    Trial *t=audit.owner;
    CHECK(joined(m,pic,steps));
    if (negative) {
        /* Independently of the outer hash, refuse each inconsistent live state. */
#define REFUSE(field) do { (field)^=1; CHECK(!joined(m,pic,steps)); (field)^=1; } while(0)
        REFUSE(t->pending_fences); REFUSE(t->guest_contexts);
        REFUSE(t->metadata.resource_count); REFUSE(t->f.transport.queues[0].ready);
        REFUSE(t->f.ram[GPU_BACKING]); REFUSE(audit.transcript[1]); REFUSE(t->io_busy);
        REFUSE(pic->slave.irr);
        for (unsigned i=0;i<m->region_count;i++) {
            SkrMachineRegion *r=m->regions+i;
            if (r->base==GPU_RAM || r->base==REPLAY_GPU_BASE) REFUSE(r->permissions);
        }
#undef REFUSE
        SkrX64Pic8259 wrong=*pic;
        CHECK(!joined(m,&wrong,steps) && joined(m,pic,steps));
    }
    Image image; uint32_t hash[8];
    CHECK(save(&audit,stage(steps),&image,hash));
    memcpy(out,image.bytes,GRAPH_BYTES);
}

/* After the final comparison point only. Exercise a real split-ring display
 * query with the host-side fixture driver. No resource or context is created. */
void close_graphics(SkrMachine *m,int query) {
    Trial *t=audit.owner;
    if (query) {
        CHECK(ready_to_save(&audit,LAST) && cpu_pic->accepted==2 && !cpu_pic->line_level);
        uint32_t v=0xdb;
        CHECK(skr_x64_pic8259_port_io(cpu_pic,0x21,1,1,&v)==SKR_MACHINE_OK);
        v=0xfd; CHECK(skr_x64_pic8259_port_io(cpu_pic,0xa1,1,1,&v)==SKR_MACHINE_OK);
        v=SLAVE_BIT; CHECK(skr_x64_pic8259_port_io(cpu_pic,0x4d1,1,1,&v)==SKR_MACHINE_OK);
        setup_queue(&audit,0); setup_queue(&audit,1);
        gpu_mmio(&t->f,0x70,15);
        uint8_t cmd[24],vec=0;
        gpu_header(cmd,24,GET_DISPLAY,0);
        CHECK(gpu_send(&t->f,cmd,24,408)==OK_DISPLAY);
        uint64_t dims=0;
        CHECK(skr_machine_read_le(m,GPU_RAM+GPU_RESPONSE+32,8,&dims)==SKR_MACHINE_OK);
        CHECK(dims==((UINT64_C(720)<<32)|1280));
        CHECK(skr_x64_pic8259_peek(cpu_pic,&vec) && vec==0x71);
        CHECK(skr_x64_pic8259_accept(cpu_pic,vec));
        check_irq(t); /* ACK via MMIO drives both PICs low. */
        v=0x20;
        CHECK(skr_x64_pic8259_port_io(cpu_pic,0xa0,1,1,&v)==SKR_MACHINE_OK);
        CHECK(skr_x64_pic8259_port_io(cpu_pic,0x20,1,1,&v)==SKR_MACHINE_OK);
        CHECK(cpu_pic->accepted==3 && !cpu_pic->line_level && !cpu_pic->master.isr &&
              !cpu_pic->slave.isr && !skr_x64_pic8259_peek(cpu_pic,&vec));
        CHECK(!strcmp(t->irq,"010") && t->f.gpu.stats.commands==1 && !t->mock.submits &&
              empty_core(&t->f.gpu) && !ready_to_save(&audit,LAST));
        uint32_t words[8]; sha256(t->f.ram,GPU_RAM_SIZE,words);
        for (unsigned i=0;i<8;i++) fprintf(stderr,"%08" PRIx32,words[i]);
        fputc('\n',stderr);
    }
    close_trial(t);
}
