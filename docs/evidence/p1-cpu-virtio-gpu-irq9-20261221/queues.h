/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Observation only. No serializer for a running GPU. */
enum { Q_BYTES=(7+6*SKR_VIRTIO_MMIO_MAX_QUEUES)*8, GPU_BYTES=131072 };
static void qrecord(uint8_t *out,const SkrVirtioMmio *m) {
    unsigned used=0;
#define Q_FIELD(x) do { uint64_t v=(x); for (unsigned j=0;j<8;++j) out[used++]=(uint8_t)(v>>(j*8)); } while(0)
    Q_FIELD(m->driver_features);
    Q_FIELD(m->device_feature_selector); Q_FIELD(m->driver_feature_selector);
    Q_FIELD(m->queue_selector); Q_FIELD(m->status);
    Q_FIELD(m->interrupts); Q_FIELD(m->config_generation);
    for (unsigned i=0;i<SKR_VIRTIO_MMIO_MAX_QUEUES;i++) {
        const SkrVirtioMmioQueue *q=&m->queues[i];
        SkrVirtioSplitLayout a=q->layout,b=q->queue.layout;
        CHECK(q->ready==(int)(i<m->endpoint.queue_count));
        CHECK(q->queue.machine==(q->ready ? m->machine: NULL));
        CHECK(a.descriptors==b.descriptors && a.available==b.available &&
              a.used==b.used && a.size==b.size);
        Q_FIELD(a.descriptors); Q_FIELD(a.available); Q_FIELD(a.used); Q_FIELD(a.size);
        Q_FIELD(q->ready); Q_FIELD(q->queue.completed);
    }
#undef Q_FIELD
    CHECK(used==Q_BYTES);
}
void observe_gpu(uint8_t *out,unsigned retired);
