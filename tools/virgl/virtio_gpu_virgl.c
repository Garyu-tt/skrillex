/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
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
typedef struct SkrVirglResource {
    struct SkrVirglResource *next;
    SkrVirtioGpuResourceCreate create;
} Resource;

static Resource **find_resource(SkrVirglAdapter *adapter, uint32_t id) {
    Resource **link = &adapter->resources;
    while (*link && (*link)->create.id != id) link = &(*link)->next;
    return link;
}
static SkrVirtioGpuResult resume(SkrVirglAdapter *adapter) {
    if (!adapter->resume_renderer) return SKR_VIRTIO_GPU_OK;
    SkrVirtioGpuResult result = adapter->resume_renderer(adapter->renderer_context);
    if (result != SKR_VIRTIO_GPU_OK) adapter->restore_error = result;
    return result;
}
static SkrVirtioGpuResult sink_result(SkrVirglAdapter *adapter, SkrVirtioGpuResult result) {
    SkrVirtioGpuResult restored = resume(adapter);
    return result == SKR_VIRTIO_GPU_OK ? restored : result;
}
static int rect_valid(SkrVirtioGpuRect rect, const Resource *resource) {
    return rect.width && rect.height && rect.x < resource->create.width &&
        rect.width <= resource->create.width - rect.x && rect.y < resource->create.height &&
        rect.height <= resource->create.height - rect.y;
}
static SkrVirtioGpuResult texture(SkrVirglAdapter *adapter, uint32_t id, SkrVirglTexture *out) {
    Resource *resource = *find_resource(adapter, id);
    if (!resource || resource->create.target != 2 || resource->create.depth != 1 ||
        resource->create.array_size != 1 || resource->create.samples > 1)
        return SKR_VIRTIO_GPU_INVALID;
    struct virgl_renderer_resource_info info = {0};
    if (virgl_renderer_resource_get_info((int)id, &info) || !info.tex_id ||
        info.handle != id || info.width != resource->create.width ||
        info.height != resource->create.height || info.depth != 1 ||
        info.virgl_format != resource->create.format) return SKR_VIRTIO_GPU_ERROR;
    *out = (SkrVirglTexture){id, info.tex_id, resource->create.target,
        info.virgl_format, info.width, info.height, info.flags};
    return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult scanout(void *cookie, uint32_t index, uint32_t id, SkrVirtioGpuRect rect) {
    SkrVirglAdapter *adapter = cookie;
    if (adapter->restore_error) return adapter->restore_error;
    if (index >= adapter->presenter.num_scanouts) return SKR_VIRTIO_GPU_INVALID;
    SkrVirglTexture image;
    if (id) {
        Resource *resource = *find_resource(adapter, id);
        if (!resource || !rect_valid(rect, resource)) return SKR_VIRTIO_GPU_INVALID;
        SkrVirtioGpuResult result = texture(adapter, id, &image);
        if (result != SKR_VIRTIO_GPU_OK) return result;
    } else rect = (SkrVirtioGpuRect){0};
    SkrVirtioGpuResult result = resume(adapter);
    if (result != SKR_VIRTIO_GPU_OK) return result;
    result = sink_result(adapter, adapter->presenter.set_scanout(adapter->presenter.context,
        index, id ? &image : NULL, rect));
    if (result == SKR_VIRTIO_GPU_OK) adapter->scanouts[index] = (SkrVirglScanout){id, rect};
    return result;
}
static SkrVirtioGpuResult flush(void *cookie, uint32_t id, SkrVirtioGpuRect damage) {
    SkrVirglAdapter *adapter = cookie;
    if (adapter->restore_error) return adapter->restore_error;
    Resource *resource = *find_resource(adapter, id);
    if (!resource || !rect_valid(damage, resource)) return SKR_VIRTIO_GPU_INVALID;
    for (uint32_t i = 0; i < adapter->presenter.num_scanouts; ++i) {
        SkrVirglScanout binding = adapter->scanouts[i];
        if (binding.resource_id != id) continue;
        SkrVirglTexture image;
        SkrVirtioGpuResult result = texture(adapter, id, &image);
        if (result != SKR_VIRTIO_GPU_OK) return result;
        result = resume(adapter);
        if (result != SKR_VIRTIO_GPU_OK) return result;
        result = sink_result(adapter, adapter->presenter.present(adapter->presenter.context,
            i, &image, binding.source, damage));
        if (result != SKR_VIRTIO_GPU_OK) return result;
    }
    return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult cursor(void *cookie, const SkrVirtioGpuCursor *command) {
    SkrVirglAdapter *adapter = cookie;
    if (adapter->restore_error) return adapter->restore_error;
    if (!command || command->scanout >= adapter->presenter.num_scanouts)
        return SKR_VIRTIO_GPU_INVALID;
    SkrVirtioGpuCursor canonical = *command;
    if (!canonical.update) {
        canonical.resource_id = adapter->cursors[canonical.scanout].resource_id;
        canonical.hot_x = adapter->cursors[canonical.scanout].hot_x;
        canonical.hot_y = adapter->cursors[canonical.scanout].hot_y;
    }
    SkrVirglTexture image;
    if (canonical.resource_id) {
        SkrVirtioGpuResult result = texture(adapter, canonical.resource_id, &image);
        if (result != SKR_VIRTIO_GPU_OK) return result;
        if (image.width != 64 || image.height != 64 || canonical.hot_x >= 64 || canonical.hot_y >= 64)
            return SKR_VIRTIO_GPU_INVALID;
    }
    SkrVirtioGpuResult result = resume(adapter);
    if (result != SKR_VIRTIO_GPU_OK) return result;
    result = sink_result(adapter, adapter->presenter.cursor(adapter->presenter.context,
        &canonical, canonical.resource_id ? &image : NULL));
    if (result == SKR_VIRTIO_GPU_OK) adapter->cursors[canonical.scanout] = canonical;
    return result;
}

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
    SkrVirglAdapter *adapter = cookie;
    if (adapter->restore_error) return adapter->restore_error;
    if (index >= 2) return SKR_VIRTIO_GPU_INVALID;
    cap->id = index + 1;
    virgl_renderer_get_cap_set(cap->id, &cap->max_version, &cap->max_size);
    return cap->max_version && cap->max_size ? SKR_VIRTIO_GPU_OK : SKR_VIRTIO_GPU_ERROR;
}
static SkrVirtioGpuResult capset(void *cookie, uint32_t id, uint32_t version, uint8_t *bytes, size_t size) {
    SkrVirglAdapter *adapter = cookie;
    if (adapter->restore_error) return adapter->restore_error;
    uint32_t max_version = 0, max_size = 0;
    virgl_renderer_get_cap_set(id, &max_version, &max_size);
    if (!max_size || !max_version || (!version && id != 1 && id != 2) ||
        version > max_version || size != max_size)
        return SKR_VIRTIO_GPU_INVALID;
    memset(bytes, 0, size);
    virgl_renderer_fill_caps(id, version, bytes);
    return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult context_create(void *cookie, uint32_t id, const char *name, uint32_t size) {
    SkrVirglAdapter *adapter = cookie;
    if (adapter->restore_error) return adapter->restore_error;
    return status(virgl_renderer_context_create(id, size, name));
}
static SkrVirtioGpuResult context_destroy(void *cookie, uint32_t id) {
    SkrVirglAdapter *adapter = cookie;
    if (adapter->restore_error) return adapter->restore_error;
    virgl_renderer_context_destroy(id);
    return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult context_resource(void *cookie, uint32_t ctx, uint32_t id, int attach) {
    SkrVirglAdapter *adapter = cookie;
    if (adapter->restore_error) return adapter->restore_error;
    if (attach) virgl_renderer_ctx_attach_resource((int)ctx, (int)id);
    else virgl_renderer_ctx_detach_resource((int)ctx, (int)id);
    return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult resource_create(void *cookie, const SkrVirtioGpuResourceCreate *c) {
    SkrVirglAdapter *adapter = cookie;
    if (adapter->restore_error) return adapter->restore_error;
    if (!c || !c->id || c->id > INT_MAX || *find_resource(adapter, c->id)) return SKR_VIRTIO_GPU_INVALID;
    if (adapter->resource_count >= 4096) return SKR_VIRTIO_GPU_OUT_OF_MEMORY;
    Resource *resource = calloc(1, sizeof(*resource));
    if (!resource) return SKR_VIRTIO_GPU_OUT_OF_MEMORY;
    struct virgl_renderer_resource_create_args args = {.handle = c->id,
        .target = c->target, .format = c->format, .bind = c->bind,
        .width = c->width, .height = c->height, .depth = c->depth,
        .array_size = c->array_size, .last_level = c->last_level,
        .nr_samples = c->samples, .flags = c->flags};
    SkrVirtioGpuResult result = status(virgl_renderer_resource_create(&args, NULL, 0));
    if (result != SKR_VIRTIO_GPU_OK) { free(resource); return result; }
    resource->create = *c; resource->next = adapter->resources;
    adapter->resources = resource; ++adapter->resource_count;
    return SKR_VIRTIO_GPU_OK;
}
static Attached **find_backing(SkrVirglAdapter *adapter, uint32_t id) {
    Attached **link = &adapter->backings;
    while (*link && (*link)->id != id) link = &(*link)->next;
    return link;
}
static SkrVirtioGpuResult detach_backing(void *cookie, uint32_t id) {
    SkrVirglAdapter *adapter = cookie;
    if (adapter->restore_error) return adapter->restore_error;
    Attached **link = find_backing(adapter, id), *entry = *link;
    if (!entry) return SKR_VIRTIO_GPU_INVALID;
    virgl_renderer_resource_detach_iov((int)id, NULL, NULL);
    *link = entry->next;
    free(entry);
    return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult resource_unref(void *cookie, uint32_t id) {
    SkrVirglAdapter *adapter = cookie;
    if (adapter->restore_error) return adapter->restore_error;
    Resource **link = find_resource(adapter, id), *resource = *link;
    if (!resource) return SKR_VIRTIO_GPU_INVALID;
    if (adapter->presenter.num_scanouts) {
        for (uint32_t i = 0; i < adapter->presenter.num_scanouts; ++i) {
            if (adapter->scanouts[i].resource_id == id) {
                SkrVirtioGpuResult result = scanout(cookie, i, 0, (SkrVirtioGpuRect){0});
                if (result != SKR_VIRTIO_GPU_OK) return result;
            }
            if (adapter->cursors[i].resource_id == id) {
                SkrVirtioGpuCursor hide = adapter->cursors[i]; hide.update = 1; hide.resource_id = 0;
                SkrVirtioGpuResult result = cursor(cookie, &hide);
                if (result != SKR_VIRTIO_GPU_OK) return result;
            }
        }
        SkrVirtioGpuResult result = resume(adapter);
        if (result != SKR_VIRTIO_GPU_OK) return result;
        result = sink_result(adapter, adapter->presenter.release(adapter->presenter.context, id));
        if (result != SKR_VIRTIO_GPU_OK) return result;
    }
    /* Detach even if a renderer object still references the pipe resource. */
    if (*find_backing(adapter, id)) (void)detach_backing(cookie, id);
    virgl_renderer_resource_unref(id);
    *link = resource->next; free(resource); --adapter->resource_count;
    return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult attach_backing(void *cookie, uint32_t id, uint8_t *bytes, size_t size) {
    SkrVirglAdapter *adapter = cookie;
    if (adapter->restore_error) return adapter->restore_error;
    if (!*find_resource(adapter, id)) return SKR_VIRTIO_GPU_INVALID;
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
    SkrVirglAdapter *adapter = cookie;
    if (adapter->restore_error) return adapter->restore_error;
    struct virgl_box box = {(int)t->x, (int)t->y, (int)t->z,
                            (int)t->width, (int)t->height, (int)t->depth};
    if (from_host)
        return status(virgl_renderer_transfer_read_iov(t->resource_id, t->context_id,
            t->level, t->stride, t->layer_stride, &box, t->offset, NULL, 0));
    return status(virgl_renderer_transfer_write_iov(t->resource_id, t->context_id,
        (int)t->level, t->stride, t->layer_stride, &box, t->offset, NULL, 0));
}
static SkrVirtioGpuResult submit(void *cookie, uint32_t ctx, const uint32_t *words, size_t count) {
    SkrVirglAdapter *adapter = cookie;
    if (adapter->restore_error) return adapter->restore_error;
    if (count > INT_MAX) return SKR_VIRTIO_GPU_INVALID;
    return status(virgl_renderer_submit_cmd((void *)words, (int)ctx, (int)count));
}
static SkrVirtioGpuResult finish(void *cookie, uint32_t ctx) {
    SkrVirglAdapter *adapter = cookie;
    if (adapter->restore_error) return adapter->restore_error;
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
    if (adapter->presenter.num_scanouts) {
        (void)resume(adapter);
        adapter->presenter.reset(adapter->presenter.context);
        (void)resume(adapter);
    }
    virgl_renderer_reset();
    Attached *entry = adapter->backings;
    while (entry) { Attached *next = entry->next; free(entry); entry = next; }
    adapter->backings = NULL; adapter->waiting = 0; adapter->completed = 0;
    Resource *resource = adapter->resources;
    while (resource) { Resource *next = resource->next; free(resource); resource = next; }
    adapter->resources = NULL; adapter->resource_count = 0;
    memset(adapter->scanouts, 0, sizeof(adapter->scanouts));
    memset(adapter->cursors, 0, sizeof(adapter->cursors));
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

int skr_virgl_adapter_set_presenter(SkrVirglAdapter *adapter, SkrVirtioGpuBackend *backend,
    const SkrVirglPresenter *presenter, SkrVirglResumeRenderer restore, void *context) {
    if (!adapter || !backend || backend->context != adapter || !presenter || !restore ||
        adapter->presenter.num_scanouts || adapter->resources || adapter->backings || adapter->sequence ||
        !presenter->num_scanouts || presenter->num_scanouts > SKR_VIRTIO_GPU_MAX_SCANOUTS ||
        !presenter->set_scanout || !presenter->present || !presenter->cursor ||
        !presenter->release || !presenter->reset) return 0;
    for (uint32_t i = 0; i < presenter->num_scanouts; ++i) {
        SkrVirtioGpuRect rect = presenter->displays[i];
        if (!rect.width || !rect.height || rect.width > 16384 || rect.height > 16384 ||
            rect.x > UINT32_MAX - rect.width || rect.y > UINT32_MAX - rect.height) return 0;
    }
    adapter->presenter = *presenter; adapter->resume_renderer = restore;
    adapter->renderer_context = context;
    backend->scanout = scanout; backend->flush = flush; backend->cursor = cursor;
    return 1;
}
