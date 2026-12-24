/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/virtio_gpu.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* VirtIO 1.2 section 5.7; values also match Linux virtio_gpu.h. Decode bytes
 * explicitly: neither guest alignment nor host structure packing is trusted. */
enum {
    HEADER = 24, FENCE = 1,
    GET_DISPLAY = 0x100, CREATE_2D, UNREF, SET_SCANOUT, FLUSH, TO_HOST_2D,
    ATTACH_BACKING, DETACH_BACKING, GET_CAPSET_INFO, GET_CAPSET,
    CTX_CREATE = 0x200, CTX_DESTROY, CTX_ATTACH, CTX_DETACH, CREATE_3D,
    TO_HOST_3D, FROM_HOST_3D, SUBMIT_3D,
    UPDATE_CURSOR = 0x300, MOVE_CURSOR,
    OK_NODATA = 0x1100, OK_DISPLAY, OK_CAPSET_INFO, OK_CAPSET,
    ERR_UNSPEC = 0x1200, ERR_MEMORY, ERR_SCANOUT, ERR_RESOURCE, ERR_CONTEXT,
    ERR_PARAMETER
};

typedef struct BackingEntry { uint64_t address; uint32_t length; } BackingEntry;
typedef struct Resource {
    SkrVirtioGpuResourceCreate create;
    uint64_t contexts;
    BackingEntry *entries;
    uint32_t entry_count;
    uint8_t *shadow;
    size_t backing_size, estimated_size;
    int touched; /* the command in progress can reach this backing */
} Resource;
typedef struct GpuState {
    Resource *resources;
    uint32_t *contexts;
    size_t backing_size, estimated_size;
#ifdef SKR_DIAGNOSTIC_GPU_SUBMITS
    SkrVirtioGpuSubmitStats submits;
#endif
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    SkrVirtioGpuBackingStats backing;
#endif
} GpuState;
typedef struct Request {
    const SkrVirtioSplitSegment *segments;
    size_t count, read_size, write_size;
    uint8_t *bytes;
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    SkrVirtioGpuBackingReject rejection;
#endif
} Request;

#ifdef SKR_VIRTIO_GPU_SG_LIMIT_BYTES
#if SKR_VIRTIO_GPU_SG_LIMIT_BYTES <= 0 || SKR_VIRTIO_GPU_SG_LIMIT_BYTES > SIZE_MAX
#error SKR_VIRTIO_GPU_SG_LIMIT_BYTES must be a positive size_t byte count
#endif
_Static_assert(SKR_VIRTIO_GPU_SG_LIMIT_BYTES >= sizeof(BackingEntry),
               "SG limit must hold at least one backing entry");
/* Serialized, non-reentrant endpoint. Charge the one pending array before
 * allocation, then every live array including those pinned on failure.
 * The owner records return quota automatically on free_backing(). */
static int sg_fits(const SkrVirtioGpu *d, uint32_t pending) {
    const GpuState *state = d->state;
    size_t left = (size_t)(SKR_VIRTIO_GPU_SG_LIMIT_BYTES) / sizeof(BackingEntry);
    if (pending > left) return 0;
    left -= pending;
    for (uint32_t i = 0; i < d->limits.resources; ++i) {
        const uint32_t count = state->resources[i].entry_count;
        if (count > left) return 0;
        left -= count;
    }
    return 1;
}
#endif

static uint64_t get(const uint8_t *p, unsigned n) {
    uint64_t value = 0;
    for (unsigned i = 0; i < n; ++i) value |= (uint64_t)p[i] << (8u * i);
    return value;
}
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
_Static_assert(sizeof(size_t) <= sizeof(uint64_t), "GPU diagnostic byte counter width");
#define BACKING_REJECT(request, reason) ((request)->rejection = SKR_GPU_BACKING_##reason)
static uint64_t backing_sum(SkrVirtioGpuBackingStats *s, uint64_t a, uint64_t b) {
    if (b <= UINT64_MAX - a) return a + b;
    s->overflow = 1;
    return UINT64_MAX;
}
static void backing_max(uint64_t *field, uint64_t n) {
    if (*field < n) *field = n;
}
static void backing_request(GpuState *state, size_t bytes, int shadow) {
    SkrVirtioGpuBackingStats *s = &state->backing;
    backing_max(shadow ? &s->max_shadow_request : &s->max_sg_request, bytes);
    backing_max(&s->peak_requested_bytes, backing_sum(s, s->total_bytes, bytes));
}
static void backing_change(GpuState *state, size_t bytes, int shadow, int add) {
    SkrVirtioGpuBackingStats *s = &state->backing;
    uint64_t *field = shadow ? &s->shadow_bytes : &s->sg_bytes;
    if (add) *field = backing_sum(s, *field, bytes);
    else if (*field >= bytes) *field -= bytes;
    else { *field = 0; s->overflow = 1; }
    s->total_bytes = backing_sum(s, s->shadow_bytes, s->sg_bytes);
    backing_max(&s->peak_shadow_bytes, s->shadow_bytes);
    backing_max(&s->peak_sg_bytes, s->sg_bytes);
    backing_max(&s->peak_total_bytes, s->total_bytes);
}
/* Count the complete declared length also on quota rejection. Bound this
 * diagnostic scan to a copied, exact-size list within the entry limit. */
static void backing_shape(const SkrVirtioGpu *d, const Request *r) {
    if (r->read_size < 32) return;
    const uint64_t count = get(r->bytes + 28, 4);
    if (count > d->limits.backing_entries || r->read_size != 32 + count * 16) return;
    GpuState *state = d->state;
    uint64_t total = 0;
    for (size_t i = 0; i < count; ++i)
        total = backing_sum(&state->backing, total, get(r->bytes + 40 + i * 16, 4));
    backing_max(&state->backing.max_attach_bytes, total);
}
static void backing_response(SkrVirtioGpuBackingStats *s, SkrVirtioGpuBackingReject reason) {
    s->attempts = backing_sum(s, s->attempts, 1);
    if (reason == SKR_GPU_BACKING_NONE) s->completed = backing_sum(s, s->completed, 1);
    else {
        s->rejected[reason] = backing_sum(s, s->rejected[reason], 1);
        s->last_rejection = reason;
    }
}
int skr_virtio_gpu_backing_stats(const SkrVirtioGpu *d, SkrVirtioGpuBackingStats *out) {
    if (!d || !d->state || !out) return 0;
    const GpuState *state = d->state;
    *out = state->backing;
#ifdef SKR_VIRTIO_GPU_SG_LIMIT_BYTES
    out->sg_limit_bytes = SKR_VIRTIO_GPU_SG_LIMIT_BYTES;
#endif
    out->quarantined = !!d->failed;
    out->backend_error = d->last_backend_error;
    return 1;
}
#else
#define BACKING_REJECT(request, reason) ((void)0)
#endif
static void put(uint8_t *p, unsigned n, uint64_t value) {
    for (unsigned i = 0; i < n; ++i) { p[i] = (uint8_t)value; value >>= 8; }
}
static int zero(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; ++i) if (p[i]) return 0;
    return 1;
}
static int overlap(const void *a, size_t an, const void *b, size_t bn) {
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    return an && bn && (x < y ? y - x < an : x - y < bn);
}
static int segments_valid(Request *r) {
    int writing = 0;
    if (!r->segments || !r->count || r->count > SKR_VIRTIO_SPLIT_MAX_SIZE) return 0;
    for (size_t i = 0; i < r->count; ++i) {
        const SkrVirtioSplitSegment *s = &r->segments[i];
        const uint8_t *p = s->device_writable ? s->writable : s->readable;
        if ((s->length && !p) || (writing && !s->device_writable)) return 0;
        if (s->device_writable) {
            writing = 1;
            if (s->length > SIZE_MAX - r->write_size) return 0;
            r->write_size += s->length;
        } else {
            if (s->length > SIZE_MAX - r->read_size) return 0;
            r->read_size += s->length;
        }
        for (size_t j = 0; j < i; ++j) {
            const SkrVirtioSplitSegment *other = &r->segments[j];
            if ((s->device_writable || other->device_writable) &&
                overlap(p, s->length, other->device_writable ? other->writable
                                                              : other->readable,
                        other->length)) return 0;
        }
    }
    return r->read_size >= HEADER && r->write_size <= UINT32_MAX;
}
static void read_request(const Request *r, uint8_t *bytes, size_t size) {
    for (size_t i = 0; size && i < r->count; ++i) {
        const SkrVirtioSplitSegment *s = &r->segments[i];
        if (s->device_writable) break;
        size_t n = s->length < size ? s->length : size;
        if (n) memcpy(bytes, s->readable, n);
        bytes += n; size -= n;
    }
}
static void write_response(const Request *r, const uint8_t *bytes, size_t size) {
    for (size_t i = 0; size && i < r->count; ++i) {
        const SkrVirtioSplitSegment *s = &r->segments[i];
        if (!s->device_writable) continue;
        size_t n = s->length < size ? s->length : size;
        if (n) memcpy(s->writable, bytes, n);
        bytes += n; size -= n;
    }
}
static Resource *resource(SkrVirtioGpu *d, uint32_t id) {
    GpuState *state = d->state;
    if (!id) return NULL;
    for (uint32_t i = 0; i < d->limits.resources; ++i)
        if (state->resources[i].create.id == id) return &state->resources[i];
    return NULL;
}
static void touch(SkrVirtioGpu *d, uint32_t id) {
    Resource *res = resource(d, id);
    if (res) res->touched = 1;
}
/* Touches every resource named by a command that reaches guest backing, with
 * the framing and handle offsets of virgl_protocol.h. A stream that does not
 * frame touches everything. touch_all() is defined with the copies below. */
static void touch_all(SkrVirtioGpu *d);
static void touch_submit(SkrVirtioGpu *d, const uint32_t *words, size_t count) {
    size_t length = 0;
    for (size_t i = 0; i < count; i += 1 + length) {
        const uint32_t *w = words + i;
        length = w[0] >> 16;
        if (length >= count - i) { touch_all(d); return; }
        switch (w[0] & 0xff) {
        case 9:  /* RESOURCE_INLINE_WRITE */
        case 43: /* TRANSFER3D */
        case 50: /* GET_MEMORY_INFO */
            if (length >= 1) touch(d, w[1]);
            break;
        case 17: /* RESOURCE_COPY_REGION */
            if (length >= 6) { touch(d, w[1]); touch(d, w[6]); }
            break;
        case 45: /* COPY_TRANSFER3D */
            if (length >= 12) { touch(d, w[1]); touch(d, w[12]); }
            break;
        case 63: /* GET_PIPE_RESOURCE_LAYOUT */
            if (length >= 2) { touch(d, w[1]); touch(d, w[2]); }
            break;
        default:
            break;
        }
    }
}
static int context_slot(const SkrVirtioGpu *d, uint32_t id) {
    const GpuState *state = d->state;
    if (!id) return -1;
    for (uint32_t i = 0; i < d->limits.contexts; ++i)
        if (state->contexts[i] == id) return (int)i;
    return -1;
}
static int safe_pointer(const SkrVirtioGpu *d, const Request *r,
                         const uint8_t *bytes, size_t size) {
    for (size_t i = 0; i < r->count; ++i) {
        const SkrVirtioSplitSegment *s = &r->segments[i];
        if (overlap(bytes, size, s->device_writable ? s->writable : s->readable,
                    s->length)) return 0;
    }
    for (unsigned q = 0; q < d->transport->endpoint.queue_count; ++q) {
        const SkrVirtioMmioQueue *queue = &d->transport->queues[q];
        if (!queue->ready) continue;
        SkrVirtioSplitLayout l = queue->layout;
        uint64_t addresses[3] = {l.descriptors, l.available, l.used};
        size_t sizes[3] = {16u * l.size, 4u + 2u * l.size, 4u + 8u * l.size};
        for (unsigned k = 0; k < 3; ++k) {
            const uint8_t *ring = NULL;
            if (skr_machine_ram_span(d->machine, addresses[k], sizes[k],
                                       k == 2 ? SKR_MACHINE_WRITE : SKR_MACHINE_READ,
                                       &ring) != SKR_MACHINE_OK ||
                overlap(bytes, size, ring, sizes[k])) return 0;
        }
    }
    return 1;
}
static int resolve(const SkrVirtioGpu *d, BackingEntry entry, const uint8_t **bytes) {
    return entry.length && entry.address <= UINT64_MAX - entry.length &&
        skr_machine_ram_span(d->machine, entry.address, entry.length,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE, bytes) == SKR_MACHINE_OK;
}
static int backing_valid(const SkrVirtioGpu *d, const Request *request,
                           const Resource *res) {
    for (uint32_t j = 0; j < res->entry_count; ++j) {
        const uint8_t *bytes = NULL;
        if (!resolve(d, res->entries[j], &bytes) ||
            !safe_pointer(d, request, bytes, res->entries[j].length)) return 0;
    }
    return 1;
}
static int all_backing_valid(const SkrVirtioGpu *d, const Request *request) {
    const GpuState *state = d->state;
    for (uint32_t i = 0; i < d->limits.resources; ++i)
        if (!backing_valid(d, request, &state->resources[i])) return 0;
    return 1;
}
static void copy_backing(SkrVirtioGpu *d, Resource *res, int to_guest) {
    size_t offset = 0;
    for (uint32_t i = 0; i < res->entry_count; ++i) {
        const uint8_t *bytes = NULL;
        /* Prevalidated on the same serialized path. Mappings cannot change
         * during a callback. No guest pointer is handed to the renderer. */
        (void)resolve(d, res->entries[i], &bytes);
        size_t n = res->entries[i].length;
        if (to_guest) memcpy((uint8_t *)bytes, res->shadow + offset, n);
        else memcpy(res->shadow + offset, bytes, n);
        offset += n;
    }
    if (to_guest) d->stats.copied_to_guest += offset;
    else d->stats.copied_from_guest += offset;
}
/* virglrenderer 1.3.0 reads or writes an attached backing only: at attach and
 * detach of a VIRGL_BIND_CUSTOM resource; in a transfer, copy or information
 * command that names the resource; and when it publishes a query result, which
 * it accepts only into a VIRGL_BIND_CUSTOM resource. So the shadows exchanged
 * with the guest around a command are the CUSTOM ones and the touched ones. */
#define BIND_CUSTOM (UINT32_C(1) << 17)
static void copy_reachable(SkrVirtioGpu *d, int to_guest) {
    GpuState *state = d->state;
    for (uint32_t i = 0; i < d->limits.resources; ++i) {
        Resource *res = &state->resources[i];
        if (res->touched || (res->create.bind & BIND_CUSTOM))
            copy_backing(d, res, to_guest);
    }
}
static void touch_all(SkrVirtioGpu *d) {
    GpuState *state = d->state;
    for (uint32_t i = 0; i < d->limits.resources; ++i) state->resources[i].touched = 1;
}
static void untouch_all(SkrVirtioGpu *d) {
    GpuState *state = d->state;
    for (uint32_t i = 0; i < d->limits.resources; ++i) state->resources[i].touched = 0;
}
static uint32_t begin(SkrVirtioGpu *d, const Request *request) {
    if (d->failed) return ERR_UNSPEC;
    if (!all_backing_valid(d, request)) { untouch_all(d); return ERR_PARAMETER; }
    copy_reachable(d, 0);
    return 0;
}
static uint32_t end(SkrVirtioGpu *d, SkrVirtioGpuResult result, uint32_t context) {
    if (result == SKR_VIRTIO_GPU_OK) {
        ++d->stats.fence_waits;
        result = d->backend.finish(d->backend.context, context);
    }
    if (result != SKR_VIRTIO_GPU_OK) {
        d->failed = 1;
        d->last_backend_error = result;
        ++d->stats.backend_failures;
        untouch_all(d);
        return result == SKR_VIRTIO_GPU_OUT_OF_MEMORY ? ERR_MEMORY : ERR_UNSPEC;
    }
    /* Also publishes renderer query results, not just explicit transfers. */
    copy_reachable(d, 1);
    untouch_all(d);
    return OK_NODATA;
}
static void free_backing(SkrVirtioGpu *d, Resource *res) {
    GpuState *state = d->state;
    state->backing_size -= res->backing_size;
    free(res->entries); free(res->shadow);
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    backing_change(state, res->entry_count * sizeof(BackingEntry), 0, 0);
    backing_change(state, res->backing_size, 1, 0);
#endif
    res->entries = NULL; res->shadow = NULL;
    res->entry_count = 0; res->backing_size = 0;
}
#ifdef SKR_DIAGNOSTIC_GPU_SUBMITS
static void add_submit_stat(uint64_t *field, uint64_t n, unsigned *overflow) {
    if (n > UINT64_MAX - *field) {
        *field = UINT64_MAX;
        *overflow = 1;
    } else *field += n;
}
int skr_virtio_gpu_submit_stats(const SkrVirtioGpu *d, SkrVirtioGpuSubmitStats *out) {
    if (!d || !d->state || !out) return 0;
    const GpuState *state = d->state;
    *out = state->submits;
    return 1;
}
#endif
static void reset(void *context) {
    SkrVirtioGpu *d = context;
    GpuState *state = d->state;
    d->backend.reset(d->backend.context);
#ifdef SKR_DIAGNOSTIC_GPU_SUBMITS
    add_submit_stat(&state->submits.resets, 1, &state->submits.overflow);
#endif
    for (uint32_t i = 0; i < d->limits.resources; ++i) {
        free_backing(d, &state->resources[i]);
        state->resources[i] = (Resource){0};
    }
    memset(state->contexts, 0, d->limits.contexts * sizeof(*state->contexts));
    state->estimated_size = 0;
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    SkrVirtioGpuBackingStats *s = &state->backing;
    if (s->shadow_bytes || s->sg_bytes || s->total_bytes) s->overflow = 1;
    s->shadow_bytes = s->sg_bytes = s->total_bytes = 0;
    s->resets = backing_sum(s, s->resets, 1);
#endif
    d->events = 0; d->failed = 0; d->last_backend_error = SKR_VIRTIO_GPU_OK;
}

SkrVirtioGpuLimits skr_virtio_gpu_default_limits(void) {
    return (SkrVirtioGpuLimits){1024, 64, 16384, 1024 * 1024, 64 * 1024,
        64u * 1024 * 1024, 256u * 1024 * 1024,
        128u * 1024 * 1024, 512u * 1024 * 1024};
}
int skr_virtio_gpu_init(SkrVirtioGpu *d, const SkrMachine *machine,
                        SkrVirtioMmio *transport, SkrVirtioGpuBackend backend,
                        SkrVirtioGpuLimits limits, uint32_t scanouts) {
    if (!d || d->state || !machine || !transport || !scanouts ||
        scanouts > SKR_VIRTIO_GPU_MAX_SCANOUTS || !limits.resources ||
        limits.resources > 4096 || !limits.contexts ||
        limits.contexts > SKR_VIRTIO_GPU_MAX_CONTEXTS || !limits.backing_entries ||
        limits.backing_entries > 65536 || limits.command_bytes < 96 ||
        limits.command_bytes > 64u * 1024 * 1024 || !limits.capset_bytes ||
        limits.capset_bytes > 1024u * 1024 || !limits.backing_bytes ||
        limits.total_backing_bytes < limits.backing_bytes || !limits.resource_bytes ||
        limits.total_resource_bytes < limits.resource_bytes ||
        !backend.num_capsets || backend.num_capsets > SKR_VIRTIO_GPU_MAX_CAPSETS ||
        !backend.capset_info || !backend.capset || !backend.context_create ||
        !backend.context_destroy || !backend.context_resource || !backend.resource_create ||
        !backend.resource_unref || !backend.attach_backing || !backend.detach_backing ||
        !backend.transfer || !backend.submit || !backend.finish || !backend.reset) return 0;
    SkrVirtioGpu candidate = {.machine = machine, .transport = transport,
        .backend = backend, .limits = limits, .num_scanouts = scanouts};
    int virgl = 0;
    for (uint32_t i = 0; i < backend.num_capsets; ++i) {
        SkrVirtioGpuCapset *cap = &candidate.capsets[i];
        if (backend.capset_info(backend.context, i, cap) != SKR_VIRTIO_GPU_OK ||
            !cap->id || !cap->max_version || !cap->max_size ||
            cap->max_size > limits.capset_bytes) return 0;
        for (uint32_t j = 0; j < i; ++j)
            if (candidate.capsets[j].id == cap->id) return 0;
        if (cap->id == 1) virgl = 1;
    }
    if (!virgl) return 0;
    GpuState *state = calloc(1, sizeof(*state));
    if (!state) return 0;
    state->resources = calloc(limits.resources, sizeof(*state->resources));
    state->contexts = calloc(limits.contexts, sizeof(*state->contexts));
    if (!state->resources || !state->contexts) {
        free(state->resources); free(state->contexts); free(state); return 0;
    }
    candidate.state = state; *d = candidate;
    return 1;
}
void skr_virtio_gpu_cleanup(SkrVirtioGpu *d) {
    if (!d || !d->state) return;
    reset(d);
    GpuState *state = d->state;
    free(state->resources); free(state->contexts); free(state);
    *d = (SkrVirtioGpu){0};
}

static int config_read(void *context, uint64_t offset, uint8_t *bytes, size_t width) {
    const SkrVirtioGpu *d = context;
    uint8_t config[16] = {0};
    if (offset >= sizeof(config) || width > sizeof(config) - offset) return 0;
    put(config, 4, d->events); put(config + 8, 4, d->num_scanouts);
    put(config + 12, 4, d->backend.num_capsets);
    memcpy(bytes, config + offset, width);
    return 1;
}
static int config_write(void *context, uint64_t offset, const uint8_t *bytes, size_t width) {
    SkrVirtioGpu *d = context;
    if (offset < 4 || offset >= 8 || width > 8 - offset) return 0;
    d->events &= ~((uint32_t)get(bytes, (unsigned)width) << ((offset - 4u) * 8u));
    return 1;
}
int skr_virtio_gpu_set_display(SkrVirtioGpu *d, uint32_t index, SkrVirtioGpuRect rect, int enabled) {
    if (!d || !d->state || index >= d->num_scanouts ||
        (enabled && (!rect.width || !rect.height || !d->backend.scanout ||
                     !d->backend.flush || !d->backend.cursor))) return 0;
    d->displays[index] = rect;
    if (enabled) d->enabled |= UINT32_C(1) << index;
    else d->enabled &= ~(UINT32_C(1) << index);
    d->events |= 1;
    skr_virtio_mmio_config_changed(d->transport);
    return 1;
}

static int estimate(const SkrVirtioGpu *d, const SkrVirtioGpuResourceCreate *c, size_t *bytes) {
    if (!c->id || c->id > INT32_MAX || c->target > 8 || !c->format ||
        !c->width || !c->height || !c->depth || !c->array_size || c->last_level > 31 ||
        (c->flags & ~1u) || c->samples > 16 || (c->samples & (c->samples - 1u))) return 0;
    if (!c->target) {
        if (c->height != 1 || c->depth != 1 || c->array_size != 1 || c->last_level || c->samples > 1)
            return 0;
        *bytes = c->width;
        return *bytes <= d->limits.resource_bytes;
    }
    if (c->width > 16384 || c->height > 16384 || c->depth > 2048 || c->array_size > 2048)
        return 0;
    uint32_t max_dim = c->width > c->height ? c->width : c->height;
    if (c->depth > max_dim) max_dim = c->depth;
    if ((UINT64_C(1) << c->last_level) > max_dim || (c->samples > 1 && c->last_level)) return 0;
    uint64_t sum = 0;
    for (unsigned level = 0; level <= c->last_level; ++level) {
        uint64_t w = c->width >> level, h = c->height >> level, z = c->depth >> level;
        if (!w) w = 1;
        if (!h) h = 1;
        if (!z) z = 1;
        /* Conservative allocation quota, not a format/driver implementation. */
        uint64_t n = w * h * z * c->array_size * 16u * (c->samples ? c->samples : 1u);
        if (n > d->limits.resource_bytes || sum > d->limits.resource_bytes - n) return 0;
        sum += n;
    }
    *bytes = (size_t)sum;
    return 1;
}
static int rect_valid(SkrVirtioGpuRect rect, const Resource *res) {
    return rect.width && rect.height && rect.x < res->create.width &&
        rect.y < res->create.height && rect.width <= res->create.width - rect.x &&
        rect.height <= res->create.height - rect.y;
}
static SkrVirtioGpuRect rect_at(const uint8_t *p) {
    return (SkrVirtioGpuRect){(uint32_t)get(p, 4), (uint32_t)get(p + 4, 4),
                             (uint32_t)get(p + 8, 4), (uint32_t)get(p + 12, 4)};
}
static int format_2d(uint32_t format) {
    return (format >= 1 && format <= 4) || format == 67 || format == 68 ||
        format == 121 || format == 134;
}
static uint32_t create_resource(SkrVirtioGpu *d, const Request *r, int is_3d) {
    const uint8_t *p = r->bytes;
    if (r->read_size != (is_3d ? 72u : 40u)) return ERR_PARAMETER;
    SkrVirtioGpuResourceCreate c = {0};
    c.id = (uint32_t)get(p + 24, 4);
    if (resource(d, c.id)) return ERR_RESOURCE;
    if (is_3d) {
        c.target = (uint32_t)get(p + 28, 4); c.format = (uint32_t)get(p + 32, 4);
        c.bind = (uint32_t)get(p + 36, 4); c.width = (uint32_t)get(p + 40, 4);
        c.height = (uint32_t)get(p + 44, 4); c.depth = (uint32_t)get(p + 48, 4);
        c.array_size = (uint32_t)get(p + 52, 4); c.last_level = (uint32_t)get(p + 56, 4);
        c.samples = (uint32_t)get(p + 60, 4); c.flags = (uint32_t)get(p + 64, 4);
        if (!zero(p + 68, 4)) return ERR_PARAMETER;
    } else {
        c.target = 2; c.format = (uint32_t)get(p + 28, 4);
        c.bind = (1u << 1) | (1u << 3) | (1u << 18);
        c.width = (uint32_t)get(p + 32, 4); c.height = (uint32_t)get(p + 36, 4);
        c.depth = c.array_size = 1; c.flags = 1;
        if (!format_2d(c.format)) return ERR_PARAMETER;
    }
    size_t estimated = 0;
    if (!estimate(d, &c, &estimated)) return ERR_PARAMETER;
    GpuState *state = d->state;
    if (estimated > d->limits.total_resource_bytes - state->estimated_size) return ERR_MEMORY;
    Resource *slot = NULL;
    for (uint32_t i = 0; i < d->limits.resources; ++i)
        if (!state->resources[i].create.id) { slot = &state->resources[i]; break; }
    if (!slot) return ERR_MEMORY;
    uint32_t error = begin(d, r); if (error) return error;
    *slot = (Resource){.create = c, .estimated_size = estimated};
    state->estimated_size += estimated;
    return end(d, d->backend.resource_create(d->backend.context, &c), 0);
}
static uint32_t attach(SkrVirtioGpu *d, Request *r, Resource *res) {
    uint32_t count = (uint32_t)get(r->bytes + 28, 4);
    if (res->shadow || !count) return ERR_PARAMETER;
    if (count > d->limits.backing_entries) {
        BACKING_REJECT(r, ENTRY_LIMIT);
        return ERR_PARAMETER;
    }
    if (r->read_size != 32u + (uint64_t)count * 16u) return ERR_PARAMETER;
    GpuState *state = d->state;
#ifdef SKR_VIRTIO_GPU_SG_LIMIT_BYTES
    if (!sg_fits(d, count)) {
        BACKING_REJECT(r, SG_LIMIT);
        return ERR_MEMORY;
    }
#endif
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    const size_t sg_bytes = count * sizeof(BackingEntry);
    backing_request(state, sg_bytes, 0);
#endif
    BackingEntry *entries = calloc(count, sizeof(*entries));
    if (!entries) { BACKING_REJECT(r, SG_OOM); return ERR_MEMORY; }
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    backing_change(state, sg_bytes, 0, 1);
#endif
    size_t size = 0;
    uint32_t error = ERR_PARAMETER;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *p = r->bytes + 32u + (size_t)i * 16u;
        entries[i] = (BackingEntry){get(p, 8), (uint32_t)get(p + 8, 4)};
        const uint8_t *bytes = NULL;
        if (!zero(p + 12, 4) || !resolve(d, entries[i], &bytes) ||
            !safe_pointer(d, r, bytes, entries[i].length)) goto fail;
        if (entries[i].length > d->limits.backing_bytes - size) {
            BACKING_REJECT(r, RESOURCE_LIMIT);
            goto fail;
        }
        size += entries[i].length;
        for (uint32_t j = 0; j < i; ++j) {
            const uint8_t *other = NULL;
            if (!resolve(d, entries[j], &other) ||
                overlap(bytes, entries[i].length, other, entries[j].length)) goto fail;
        }
        /* Distinct resources cannot shadow the same guest bytes: otherwise
         * publishing one shadow could overwrite another resource's result. */
        for (uint32_t j = 0; j < d->limits.resources; ++j) {
            Resource *other = &state->resources[j];
            for (uint32_t k = 0; k < other->entry_count; ++k) {
                const uint8_t *mapped = NULL;
                if (!resolve(d, other->entries[k], &mapped) ||
                    overlap(bytes, entries[i].length, mapped, other->entries[k].length)) goto fail;
            }
        }
    }
    if (size > d->limits.total_backing_bytes - state->backing_size) {
        BACKING_REJECT(r, TOTAL_LIMIT);
        error = ERR_MEMORY; goto fail;
    }
    if (!all_backing_valid(d, r)) goto fail;
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    backing_request(state, size, 1);
#endif
    uint8_t *shadow = malloc(size);
    if (!shadow) { BACKING_REJECT(r, SHADOW_OOM); error = ERR_MEMORY; goto fail; }
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    backing_change(state, size, 1, 1);
#endif
    error = begin(d, r);
    if (error) {
        free(shadow);
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
        backing_change(state, size, 1, 0);
#endif
        goto fail;
    }
    res->entries = entries; res->entry_count = count; res->shadow = shadow;
    res->backing_size = size; state->backing_size += size;
    res->touched = 1;
    copy_backing(d, res, 0);
    SkrVirtioGpuResult result = d->backend.attach_backing(d->backend.context, res->create.id, shadow, size);
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    r->rejection = result == SKR_VIRTIO_GPU_OK ? SKR_GPU_BACKING_FINISH : SKR_GPU_BACKING_BACKEND;
#endif
    return end(d, result, 0);
fail:
    free(entries);
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    backing_change(state, sg_bytes, 0, 0);
#endif
    return error;
}

static uint32_t control(SkrVirtioGpu *d, Request *r, uint64_t features,
                         uint8_t *response, size_t *response_size) {
    const uint8_t *p = r->bytes;
    uint32_t type = (uint32_t)get(p, 4), ctx = (uint32_t)get(p + 16, 4);
    GpuState *state = d->state;
    void *cookie = d->backend.context;
    if ((get(p + 4, 4) & ~((uint64_t)FENCE)) || !zero(p + 20, 4)) return ERR_PARAMETER;
    if (type >= CTX_CREATE && type <= SUBMIT_3D && !(features & SKR_VIRTIO_GPU_F_VIRGL))
        return ERR_UNSPEC;
    if (d->failed) { BACKING_REJECT(r, QUARANTINE); return ERR_UNSPEC; }
    if (type == GET_DISPLAY) {
        if (r->read_size != HEADER || r->write_size < 408) return ERR_PARAMETER;
        for (uint32_t i = 0; i < d->num_scanouts; ++i) {
            uint8_t *q = response + HEADER + 24u * i;
            put(q, 4, d->displays[i].x); put(q + 4, 4, d->displays[i].y);
            put(q + 8, 4, d->displays[i].width); put(q + 12, 4, d->displays[i].height);
            put(q + 16, 4, !!(d->enabled & (UINT32_C(1) << i)));
        }
        *response_size = 408; return OK_DISPLAY;
    }
    if (type == GET_CAPSET_INFO) {
        if (r->read_size != 32 || !zero(p + 28, 4) || r->write_size < 40) return ERR_PARAMETER;
        uint32_t index = (uint32_t)get(p + 24, 4);
        if (index >= d->backend.num_capsets) return ERR_PARAMETER;
        SkrVirtioGpuCapset c = d->capsets[index];
        put(response + 24, 4, c.id); put(response + 28, 4, c.max_version);
        put(response + 32, 4, c.max_size); *response_size = 40; return OK_CAPSET_INFO;
    }
    if (type == GET_CAPSET) {
        if (r->read_size != 32) return ERR_PARAMETER;
        uint32_t id = (uint32_t)get(p + 24, 4), version = (uint32_t)get(p + 28, 4);
        const SkrVirtioGpuCapset *cap = NULL;
        for (uint32_t i = 0; i < d->backend.num_capsets; ++i)
            if (d->capsets[i].id == id) cap = &d->capsets[i];
        /* virglrenderer 1.3.0 accepts version 0 for both legacy capsets.
         * Forward the requested version and require the complete response. */
        if (!cap || (!version && id != 1 && id != 2) || version > cap->max_version ||
            r->write_size < HEADER + (size_t)cap->max_size) return ERR_PARAMETER;
        SkrVirtioGpuResult result = d->backend.capset(cookie, id, version,
                                                      response + HEADER, cap->max_size);
        if (result != SKR_VIRTIO_GPU_OK) return ERR_UNSPEC;
        *response_size = HEADER + cap->max_size; return OK_CAPSET;
    }
    if (type == CREATE_2D || type == CREATE_3D) return create_resource(d, r, type == CREATE_3D);
    if (type == CTX_CREATE) {
        if (r->read_size != 96 || !ctx || ctx > INT32_MAX || get(p + 24, 4) > 64 ||
            !zero(p + 28, 4)) return ERR_PARAMETER;
        if (context_slot(d, ctx) >= 0) return ERR_CONTEXT;
        uint32_t slot = 0;
        while (slot < d->limits.contexts && state->contexts[slot]) ++slot;
        if (slot == d->limits.contexts) return ERR_MEMORY;
        uint32_t error = begin(d, r); if (error) return error;
        state->contexts[slot] = ctx;
        return end(d, d->backend.context_create(cookie, ctx, (const char *)p + 32,
                                                   (uint32_t)get(p + 24, 4)), ctx);
    }
    if (type == CTX_DESTROY || type == CTX_ATTACH || type == CTX_DETACH || type == SUBMIT_3D) {
        int slot = context_slot(d, ctx);
        if (slot < 0) return ERR_CONTEXT;
        if (type == CTX_DESTROY) {
            if (r->read_size != HEADER) return ERR_PARAMETER;
            uint32_t error = begin(d, r); if (error) return error;
            error = end(d, d->backend.context_destroy(cookie, ctx), 0);
            if (error == OK_NODATA) {
                state->contexts[slot] = 0;
                for (uint32_t i = 0; i < d->limits.resources; ++i)
                    state->resources[i].contexts &= ~(UINT64_C(1) << slot);
            }
            return error;
        }
        if (r->read_size < 32 || !zero(p + 28, 4)) return ERR_PARAMETER;
        if (type == SUBMIT_3D) {
            uint32_t size = (uint32_t)get(p + 24, 4);
            if (size % 4 || r->read_size != 32u + (uint64_t)size) return ERR_PARAMETER;
            uint32_t *words = malloc(size ? size : 4);
            if (!words) return ERR_MEMORY;
            for (uint32_t i = 0; i < size / 4; ++i) words[i] = (uint32_t)get(p + 32 + 4u * i, 4);
            touch_submit(d, words, size / 4);
            uint32_t error = begin(d, r);
            if (!error) error = end(d, d->backend.submit(cookie, ctx, words, size / 4), ctx);
#ifdef SKR_DIAGNOSTIC_GPU_SUBMITS
            if (error == OK_NODATA) {
                SkrVirtioGpuSubmitStats *s = &state->submits;
                add_submit_stat(&s->completed, 1, &s->overflow);
                add_submit_stat(&s->nonempty, size != 0, &s->overflow);
                add_submit_stat(&s->payload_bytes, size, &s->overflow);
            }
#endif
            free(words); return error;
        }
        if (r->read_size != 32) return ERR_PARAMETER;
        Resource *res = resource(d, (uint32_t)get(p + 24, 4));
        if (!res) return ERR_RESOURCE;
        uint64_t bit = UINT64_C(1) << slot;
        if (!!(res->contexts & bit) == (type == CTX_ATTACH)) return ERR_PARAMETER;
        uint32_t error = begin(d, r); if (error) return error;
        error = end(d, d->backend.context_resource(cookie, ctx, res->create.id, type == CTX_ATTACH), ctx);
        if (error == OK_NODATA) {
            if (type == CTX_ATTACH) res->contexts |= bit; else res->contexts &= ~bit;
        }
        return error;
    }
    if (type == UNREF || type == ATTACH_BACKING || type == DETACH_BACKING) {
        if (r->read_size < 32 || (type != ATTACH_BACKING &&
            (r->read_size != 32 || !zero(p + 28, 4)))) return ERR_PARAMETER;
        Resource *res = resource(d, (uint32_t)get(p + 24, 4));
        if (!res) return ERR_RESOURCE;
        if (type == ATTACH_BACKING) return attach(d, r, res);
        if (type == DETACH_BACKING && !res->shadow) return ERR_PARAMETER;
        res->touched = 1;
        uint32_t error = begin(d, r); if (error) return error;
        error = end(d, type == UNREF ? d->backend.resource_unref(cookie, res->create.id)
                                     : d->backend.detach_backing(cookie, res->create.id), 0);
        if (error == OK_NODATA) {
            free_backing(d, res);
            if (type == UNREF) {
                state->estimated_size -= res->estimated_size; *res = (Resource){0};
            }
        }
        return error;
    }
    if (type == TO_HOST_2D || type == TO_HOST_3D || type == FROM_HOST_3D) {
        int is_3d = type != TO_HOST_2D;
        if (r->read_size != (is_3d ? 72u : 56u) || (!is_3d && !zero(p + 52, 4))) return ERR_PARAMETER;
        SkrVirtioGpuTransfer t = {.context_id = ctx, .x = (uint32_t)get(p + 24, 4),
            .y = (uint32_t)get(p + 28, 4)};
        if (is_3d) {
            t.z = (uint32_t)get(p + 32, 4); t.width = (uint32_t)get(p + 36, 4);
            t.height = (uint32_t)get(p + 40, 4); t.depth = (uint32_t)get(p + 44, 4);
            t.offset = get(p + 48, 8); t.resource_id = (uint32_t)get(p + 56, 4);
            t.level = (uint32_t)get(p + 60, 4); t.stride = (uint32_t)get(p + 64, 4);
            t.layer_stride = (uint32_t)get(p + 68, 4);
        } else {
            t.width = (uint32_t)get(p + 32, 4); t.height = (uint32_t)get(p + 36, 4);
            t.depth = 1; t.offset = get(p + 40, 8); t.resource_id = (uint32_t)get(p + 48, 4);
        }
        Resource *res = resource(d, t.resource_id);
        if (!res) return ERR_RESOURCE;
        if (!is_3d) {
            /* The 2D wire command has no stride field; its backing is the full
             * four-byte-pixel framebuffer, even when the dirty box is narrow. */
            if (!format_2d(res->create.format) || res->create.target != 2) return ERR_PARAMETER;
            t.stride = res->create.width * 4u;
            t.layer_stride = t.stride * res->create.height;
        }
        if (ctx) {
            int slot = context_slot(d, ctx);
            if (slot < 0) return ERR_CONTEXT;
            if (!(res->contexts & (UINT64_C(1) << slot))) return ERR_RESOURCE;
        }
        if (!res->shadow || t.offset >= res->backing_size || t.level > res->create.last_level ||
            !t.width || !t.height || !t.depth || t.x > INT32_MAX || t.y > INT32_MAX ||
            t.z > INT32_MAX || t.width > INT32_MAX || t.height > INT32_MAX || t.depth > INT32_MAX)
            return ERR_PARAMETER;
        uint32_t width = res->create.width >> t.level, height = res->create.height >> t.level;
        uint32_t depth = res->create.target == 3 ? res->create.depth >> t.level : res->create.array_size;
        if (!width) width = 1;
        if (!height) height = 1;
        if (!depth) depth = 1;
        if (t.x >= width || t.width > width - t.x || t.y >= height || t.height > height - t.y ||
            t.z >= depth || t.depth > depth - t.z) return ERR_PARAMETER;
        res->touched = 1;
        uint32_t error = begin(d, r); if (error) return error;
        return end(d, d->backend.transfer(cookie, &t, type == FROM_HOST_3D), ctx);
    }
    if (type == SET_SCANOUT || type == FLUSH) {
        if (r->read_size != 48 || (type == FLUSH && !zero(p + 44, 4))) return ERR_PARAMETER;
        SkrVirtioGpuRect rect = rect_at(p + 24);
        uint32_t scanout = (uint32_t)get(p + 40, 4);
        uint32_t id = (uint32_t)get(p + (type == FLUSH ? 40 : 44), 4);
        Resource *res = resource(d, id);
        if (type == SET_SCANOUT && scanout >= d->num_scanouts) return ERR_SCANOUT;
        if (id && !res) return ERR_RESOURCE;
        if ((id && !rect_valid(rect, res)) || (!id && type == FLUSH)) return ERR_PARAMETER;
        if (type == SET_SCANOUT && !d->backend.scanout) return id ? ERR_UNSPEC : OK_NODATA;
        if (type == FLUSH && !d->backend.flush) return ERR_UNSPEC;
        uint32_t error = begin(d, r); if (error) return error;
        return end(d, type == SET_SCANOUT ? d->backend.scanout(cookie, scanout, id, rect)
                                          : d->backend.flush(cookie, id, rect), 0);
    }
    return ERR_UNSPEC;
}

static SkrVirtioSplitDisposition request(void *context, unsigned queue, uint64_t features,
    const SkrVirtioSplitSegment *segments, size_t count, uint32_t *used_length) {
    SkrVirtioGpu *d = context;
    Request r = {.segments = segments, .count = count};
    if (!d || !d->state || !used_length || queue > 1 ||
        d->transport->machine != d->machine || d->transport->endpoint.context != d ||
        !segments_valid(&r) || (!queue && r.write_size < HEADER))
        return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
    uint8_t header[HEADER]; read_request(&r, header, sizeof(header));
    uint32_t type = (uint32_t)get(header, 4);
    if (queue) {
        /* Stock Linux's cursorq has no device-writable response descriptors. */
        if (r.write_size || r.read_size != 56 ||
            (type != UPDATE_CURSOR && type != MOVE_CURSOR) || !zero(header + 4, 20))
            return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
        uint8_t cursor[56]; read_request(&r, cursor, sizeof(cursor));
        SkrVirtioGpuCursor c = {.scanout = (uint32_t)get(cursor + 24, 4),
            .x = (uint32_t)get(cursor + 28, 4), .y = (uint32_t)get(cursor + 32, 4),
            .resource_id = (uint32_t)get(cursor + 40, 4), .hot_x = (uint32_t)get(cursor + 44, 4),
            .hot_y = (uint32_t)get(cursor + 48, 4), .update = type == UPDATE_CURSOR};
        if (!zero(cursor + 36, 4) || !zero(cursor + 52, 4) || c.scanout >= d->num_scanouts)
            return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
        if (c.update && c.resource_id) {
            Resource *res = resource(d, c.resource_id);
            if (!res || res->create.width != 64 || res->create.height != 64 ||
                c.hot_x >= 64 || c.hot_y >= 64) return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
        }
        if (!all_backing_valid(d, &r)) return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
        ++d->stats.commands; *used_length = 0;
        if (!d->failed && d->backend.cursor) {
            copy_reachable(d, 0);
            (void)end(d, d->backend.cursor(d->backend.context, &c), 0);
        }
        return SKR_VIRTIO_SPLIT_COMPLETE;
    }
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    SkrVirtioGpuBackingStats *backing = &((GpuState *)d->state)->backing;
    backing_max(&backing->max_control_bytes, r.read_size);
    r.rejection = SKR_GPU_BACKING_INVALID;
#endif
    size_t response_capacity = HEADER + d->limits.capset_bytes;
    if (response_capacity < 408) response_capacity = 408;
    uint8_t *response = calloc(1, response_capacity);
    if (!response) {
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
        if (type == ATTACH_BACKING) backing_response(backing, SKR_GPU_BACKING_REQUEST_OOM);
#endif
        uint8_t error[HEADER] = {0};
        put(error, 4, ERR_MEMORY);
        if (get(header + 4, 4) & FENCE) { put(error + 4, 4, FENCE); memcpy(error + 8, header + 8, 12); }
        write_response(&r, error, HEADER); *used_length = HEADER;
        return SKR_VIRTIO_SPLIT_COMPLETE;
    }
    uint32_t result = ERR_PARAMETER;
    size_t response_size = HEADER;
    if (r.read_size <= d->limits.command_bytes) {
        r.bytes = malloc(r.read_size);
        if (r.bytes) {
            read_request(&r, r.bytes, r.read_size);
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
            if (type == ATTACH_BACKING) backing_shape(d, &r);
#endif
            result = control(d, &r, features, response, &response_size);
        } else { BACKING_REJECT(&r, REQUEST_OOM); result = ERR_MEMORY; }
    } else BACKING_REJECT(&r, COMMAND_LIMIT);
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    if (type == ATTACH_BACKING)
        backing_response(backing, result == OK_NODATA ? SKR_GPU_BACKING_NONE : r.rejection);
#endif
    ++d->stats.commands;
    if (result >= ERR_UNSPEC) { ++d->stats.rejected; response_size = HEADER; }
    put(response, 4, result);
    if (get(header + 4, 4) & FENCE) {
        put(response + 4, 4, FENCE); memcpy(response + 8, header + 8, 12);
    }
    write_response(&r, response, response_size); *used_length = (uint32_t)response_size;
    free(r.bytes); free(response);
    return SKR_VIRTIO_SPLIT_COMPLETE;
}
SkrVirtioMmioEndpoint skr_virtio_gpu_endpoint(SkrVirtioGpu *d) {
    if (!d || !d->state) return (SkrVirtioMmioEndpoint){0};
    return (SkrVirtioMmioEndpoint){.context = d, .device_id = 16, .queue_count = 2,
        .config_bytes = 16, .offered_features = SKR_VIRTIO_GPU_F_VIRGL,
        .read_config = config_read, .write_config = config_write,
        .request = request, .reset = reset};
}
