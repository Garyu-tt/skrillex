/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_HOST_VIRGL_ADAPTER_H
#define SKRILLEX_HOST_VIRGL_ADAPTER_H
#include "skrillex/virtio_gpu.h"

/* Optional userspace adapter for upstream virglrenderer. The embedding host
 * creates native GL contexts and initializes one dedicated renderer first.
 * It forwards the renderer's write_fence callback to fence_completed below.
 * Use neither THREAD_SYNC nor ASYNC_FENCE_CB: callbacks/polls are serialized.
 * EGLDevice, GBM, GLX or other native context providers belong to that host. */
struct SkrVirglAttached;
typedef struct SkrVirglAdapter {
    uint32_t sequence, waiting, timeout_ms;
    int completed;
    struct SkrVirglAttached *backings;
} SkrVirglAdapter;

int skr_virgl_adapter_init(SkrVirglAdapter *, uint32_t timeout_ms,
                            SkrVirtioGpuBackend *backend);
void skr_virgl_adapter_fence_completed(SkrVirglAdapter *, uint32_t fence);

#endif
