/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "queues.h"
enum { PROOF=480, DISK_AT=2098388, DQ_AT=DISK_AT+4096, GPU_AT=DQ_AT+Q_BYTES,
       GQ_AT=GPU_AT+GPU_BYTES, HISTORY_AT=GQ_AT+Q_BYTES, TOTAL_Q=HISTORY_AT+PROOF,
       CUT=121, END=146 };
/* No layout comes from untrusted bytes. The device was initialized on its
 * own blank RAM and still has its original binding to the same machine. */
static void rebind(SkrVirtioMmio *m,const uint8_t *saved,unsigned count) {
    CHECK(count==m->endpoint.queue_count && count<=2 && !m->interrupts && m->status==15);
    SkrVirtioMmio tmp=*m;
    for (unsigned i=0;i<count;i++) {
        SkrVirtioMmioQueue *q=&tmp.queues[i];
        unsigned completed=(count==1?2:!i);
        CHECK(q->ready && !q->queue.completed && q->queue.machine==m->machine);
        CHECK(skr_virtio_split_rebind_idle(&q->queue,m->machine,q->layout,completed)==SKR_VIRTIO_SPLIT_OK);
    }
    uint8_t encoded[Q_BYTES];
    qrecord(encoded,&tmp);
    CHECK(!memcmp(encoded,saved,Q_BYTES));
    for (unsigned i=0;i<count;i++) m->queues[i].queue=tmp.queues[i].queue;
}
void gpu_resume(const uint8_t *);
void gpu_record(uint8_t *,unsigned,unsigned);
void binding(const SkrMachine *,const SkrX64Pic8259 *);
