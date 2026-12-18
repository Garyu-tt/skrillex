/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "virtio_gpu_virgl.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <time.h>

#include <virglrenderer.h>
#include <virgl_hw.h>

typedef struct SkrVirglAttached {
    struct SkrVirglAttached *next;
    uint32_t id;
    struct iovec iov;
} Attached;

static SkrVirtioGpuResult status(int rc) {
    if (!rc) return SKR_VIRTIO_GPU_OK;
    if (rc == ENOMEM || rc == -ENOMEM) return SKR_VIRTIO_GPU_OUT_OF_MEMORY;
    if (rc == EINVAL || rc == -EINVAL) return SKR_VIRTIO_GPU_INVALID;
    return SKR_VIRTIO_GPU_ERROR;
}
static uint64_t now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return 0;
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}
static SkrVirtioGpuResult capset_info(void *cookie, uint32_t index, SkrVirtioGpuCapset *cap) {
    (void)cookie;
    if (index >= 2) return SKR_VIRTIO_GPU_INVALID;
    cap->id = index + 1;
    virgl_renderer_get_cap_set(cap->id, &cap->max_version, &cap->max_size);
    return cap->max_version && cap->max_size ? SKR_VIRTIO_GPU_OK : SKR_VIRTIO_GPU_ERROR;
}
static SkrVirtioGpuResult capset(void *cookie, uint32_t id, uint32_t version, uint8_t *bytes, size_t size) {
    (void)cookie;
    uint32_t max_version = 0, max_size = 0;
    virgl_renderer_get_cap_set(id, &max_version, &max_size);
    if (!max_size || !version || version > max_version || size != max_size)
        return SKR_VIRTIO_GPU_INVALID;
    memset(bytes, 0, size);
    virgl_renderer_fill_caps(id, version, bytes);
    return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult context_create(void *cookie, uint32_t id, const char *name, uint32_t size) {
    (void)cookie;
    return status(virgl_renderer_context_create(id, size, name));
}
static SkrVirtioGpuResult context_destroy(void *cookie, uint32_t id) {
    (void)cookie;
    virgl_renderer_context_destroy(id);
    return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult context_resource(void *cookie, uint32_t ctx, uint32_t id, int attach) {
    (void)cookie;
    if (attach) virgl_renderer_ctx_attach_resource((int)ctx, (int)id);
    else virgl_renderer_ctx_detach_resource((int)ctx, (int)id);
    return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult resource_create(void *cookie, const SkrVirtioGpuResourceCreate *c) {
    (void)cookie;
    struct virgl_renderer_resource_create_args args = {.handle = c->id,
        .target = c->target, .format = c->format, .bind = c->bind,
        .width = c->width, .height = c->height, .depth = c->depth,
        .array_size = c->array_size, .last_level = c->last_level,
        .nr_samples = c->samples, .flags = c->flags};
    return status(virgl_renderer_resource_create(&args, NULL, 0));
}
static Attached **find_backing(SkrVirglAdapter *adapter, uint32_t id) {
    Attached **link = &adapter->backings;
    while (*link && (*link)->id != id) link = &(*link)->next;
    return link;
}
static SkrVirtioGpuResult detach_backing(void *cookie, uint32_t id) {
    SkrVirglAdapter *adapter = cookie;
    Attached **link = find_backing(adapter, id), *entry = *link;
    if (!entry) return SKR_VIRTIO_GPU_INVALID;
    virgl_renderer_resource_detach_iov((int)id, NULL, NULL);
    *link = entry->next;
    free(entry);
    return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult resource_unref(void *cookie, uint32_t id) {
    SkrVirglAdapter *adapter = cookie;
    /* Detach even if a renderer object still references the pipe resource. */
    if (*find_backing(adapter, id)) (void)detach_backing(cookie, id);
    virgl_renderer_resource_unref(id);
    return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult attach_backing(void *cookie, uint32_t id, uint8_t *bytes, size_t size) {
    SkrVirglAdapter *adapter = cookie;
    if (*find_backing(adapter, id)) return SKR_VIRTIO_GPU_INVALID;
    Attached *entry = calloc(1, sizeof(*entry));
    if (!entry) return SKR_VIRTIO_GPU_OUT_OF_MEMORY;
    entry->id = id; entry->iov = (struct iovec){bytes, size};
    int rc = virgl_renderer_resource_attach_iov((int)id, &entry->iov, 1);
    if (rc) { free(entry); return status(rc); }
    entry->next = adapter->backings; adapter->backings = entry;
    return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult transfer(void *cookie, const SkrVirtioGpuTransfer *t, int from_host) {
    (void)cookie;
    struct virgl_box box = {(int)t->x, (int)t->y, (int)t->z,
                            (int)t->width, (int)t->height, (int)t->depth};
    if (from_host)
        return status(virgl_renderer_transfer_read_iov(t->resource_id, t->context_id,
            t->level, t->stride, t->layer_stride, &box, t->offset, NULL, 0));
    return status(virgl_renderer_transfer_write_iov(t->resource_id, t->context_id,
        (int)t->level, t->stride, t->layer_stride, &box, t->offset, NULL, 0));
}
static SkrVirtioGpuResult submit(void *cookie, uint32_t ctx, const uint32_t *words, size_t count) {
    (void)cookie;
    if (count > INT_MAX) return SKR_VIRTIO_GPU_INVALID;
    return status(virgl_renderer_submit_cmd((void *)words, (int)ctx, (int)count));
}
static SkrVirtioGpuResult finish(void *cookie, uint32_t ctx) {
    SkrVirglAdapter *adapter = cookie;
    if (adapter->sequence >= INT32_MAX) adapter->sequence = 0;
    adapter->waiting = ++adapter->sequence;
    adapter->completed = 0;
    uint64_t start = now_ns();
    if (!start) return SKR_VIRTIO_GPU_ERROR;
    int rc = virgl_renderer_create_fence((int)adapter->waiting, ctx);
    if (rc) return status(rc);
    uint64_t deadline = start + (uint64_t)adapter->timeout_ms * UINT64_C(1000000);
    do {
        virgl_renderer_poll();
        if (adapter->completed) return SKR_VIRTIO_GPU_OK;
        uint64_t now = now_ns();
        if (!now) return SKR_VIRTIO_GPU_ERROR;
        if (now >= deadline) return SKR_VIRTIO_GPU_TIMEOUT;
        (void)nanosleep(&(struct timespec){.tv_nsec = 50000}, NULL);
    } while (1);
}
void skr_virgl_adapter_fence_completed(SkrVirglAdapter *adapter, uint32_t fence) {
    if (adapter && fence == adapter->waiting) adapter->completed = 1;
}
static void reset(void *cookie) {
    SkrVirglAdapter *adapter = cookie;
    virgl_renderer_reset();
    Attached *entry = adapter->backings;
    while (entry) { Attached *next = entry->next; free(entry); entry = next; }
    adapter->backings = NULL; adapter->waiting = 0; adapter->completed = 0;
}
int skr_virgl_adapter_init(SkrVirglAdapter *adapter, uint32_t timeout_ms,
                            SkrVirtioGpuBackend *backend) {
    const uint32_t endian = 1;
    if (!adapter || !backend || !timeout_ms || timeout_ms > 60000 ||
        *(const uint8_t *)&endian != 1) return 0;
    *adapter = (SkrVirglAdapter){.timeout_ms = timeout_ms};
    *backend = (SkrVirtioGpuBackend){.context = adapter, .num_capsets = 2,
        .capset_info = capset_info, .capset = capset, .context_create = context_create,
        .context_destroy = context_destroy, .context_resource = context_resource,
        .resource_create = resource_create, .resource_unref = resource_unref,
        .attach_backing = attach_backing, .detach_backing = detach_backing,
        .transfer = transfer, .submit = submit, .finish = finish, .reset = reset};
    return 1;
}
