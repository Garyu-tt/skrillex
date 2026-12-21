/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "queues.h"
void observe_gpu(uint8_t *out,unsigned retired) {
    Trial *t=audit.owner;
    GpuFixture *f=&t->f;
    SkrVirtioMmio *m=&f->transport;
    unsigned high=retired<108;
    CHECK(!t->io_busy && !t->mock.submits && t->f.gpu.stats.commands==1);
    CHECK(empty_core(&f->gpu) && !ready_to_save(&audit,LAST) && audit.invalid);
    CHECK(audit.count==STEPS && canonical(audit.transcript,STEPS));
    CHECK(!strcmp(t->irq,high?"01":"010") && t->n==(high?2u:3u));
    CHECK(!t->pic.accepted && t->pic.line_level==(high?IRQ_BIT:0));
    CHECK(m->machine==&f->machine && m->driver_features==BOTH && m->endpoint.queue_count==2);
    CHECK(m->interrupts==high && m->status==15 && m->queue_selector==1);
    CHECK(skr_virtio_mmio_irq_pending(m)==(int)high && m->set_irq==irq9 && m->irq_context==t);
    CHECK((unsigned)GPU_RAM_SIZE==GPU_BYTES && gpu_get(f->ram+GPU_BACKING,4)==MARK);
    CHECK(gpu_get(f->ram+GPU_COMMAND,4)==GET_DISPLAY && gpu_get(f->ram+GPU_RESPONSE,4)==OK_DISPLAY);
    CHECK(gpu_get(f->ram+GPU_RESPONSE+32,4)==1280 && gpu_get(f->ram+GPU_RESPONSE+36,4)==720);
    CHECK(gpu_get(f->ram+GPU_RESPONSE+40,4)==1 && gpu_get(f->ram+0x408,4)==408);
    for (unsigned i=0;i<2;++i) {
        const SkrVirtioMmioQueue *q=&m->queues[i];
        const uint8_t *page=f->ram+i*0x1000;
        CHECK(q->layout.descriptors==GPU_RAM+i*0x1000 &&
              q->layout.available==q->layout.descriptors+0x200 &&
              q->layout.used==q->layout.descriptors+0x400 && q->layout.size==GPU_QUEUE_SIZE);
        CHECK(q->queue.completed==!i && gpu_get(page+0x202,2)==!i && gpu_get(page+0x402,2)==!i);
    }
    memcpy(out,f->ram,GPU_RAM_SIZE);
    qrecord(out+GPU_RAM_SIZE,m);
}
void close_graphics(SkrMachine *m,int query) {
    CHECK(m && !query);
    close_trial(audit.owner);
}
