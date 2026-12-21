/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_VIRTIO_GPU_H
#define SKRILLEX_VIRTIO_GPU_H

#include "skrillex/virtio_mmio.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_VIRTIO_GPU_F_VIRGL UINT64_C(1)
#define SKR_VIRTIO_GPU_MAX_SCANOUTS 16u
#define SKR_VIRTIO_GPU_MAX_CONTEXTS 64u
#define SKR_VIRTIO_GPU_MAX_CAPSETS 16u

typedef enum SkrVirtioGpuResult {
    SKR_VIRTIO_GPU_OK = 0,
    SKR_VIRTIO_GPU_ERROR,
    SKR_VIRTIO_GPU_OUT_OF_MEMORY,
    SKR_VIRTIO_GPU_INVALID,
    SKR_VIRTIO_GPU_TIMEOUT
} SkrVirtioGpuResult;

typedef struct SkrVirtioGpuCapset {
    uint32_t id, max_version, max_size;
} SkrVirtioGpuCapset;

typedef struct SkrVirtioGpuResourceCreate {
    uint32_t id, target, format, bind;
    uint32_t width, height, depth, array_size, last_level, samples, flags;
} SkrVirtioGpuResourceCreate;

typedef struct SkrVirtioGpuRect {
    uint32_t x, y, width, height;
} SkrVirtioGpuRect;

typedef struct SkrVirtioGpuTransfer {
    uint32_t resource_id, context_id, level, stride, layer_stride;
    uint32_t x, y, z, width, height, depth;
    uint64_t offset;
} SkrVirtioGpuTransfer;

typedef struct SkrVirtioGpuCursor {
    uint32_t scanout, resource_id, x, y, hot_x, hot_y;
    int update;
} SkrVirtioGpuCursor;

/*
 * One dedicated renderer instance, called only on the serialized CPU/service
 * path. No callback may retain command/name pointers, access guest memory,
 * reenter the transport, or start a CPU worker that touches backing storage.
 * attach_backing receives device-owned host shadow bytes. Those bytes remain
 * alive until detach_backing, resource_unref, or reset has returned. A backend
 * must cease accessing a detached allocation before returning. reset must
 * synchronously discard all contexts/resources and cease all shadow access.
 *
 * Every mutating command is followed by finish, even without a guest fence.
 * finish must return only after submitted work and CPU writes (including query
 * results) are complete, or a bounded timeout. A failure latches the endpoint
 * failed until reset: it is never retried as a fresh submission. Allocations
 * remain pinned after a failure until reset quiesces the renderer.
 *
 * capset bytes are the actual renderer's standard little-endian wire ABI.
 * The callback receives the original requested version. Version zero is
 * valid for the legacy VIRGL (1) and VIRGL2 (2) capsets.
 * The core does not invent or expand renderer capabilities. This interface is
 * independent of the host OS, physical GPU and context creation API.
 */
typedef struct SkrVirtioGpuBackend {
    void *context;
    uint32_t num_capsets;
    SkrVirtioGpuResult (*capset_info)(void *, uint32_t, SkrVirtioGpuCapset *);
    SkrVirtioGpuResult (*capset)(void *, uint32_t, uint32_t, uint8_t *, size_t);
    SkrVirtioGpuResult (*context_create)(void *, uint32_t, const char *, uint32_t);
    SkrVirtioGpuResult (*context_destroy)(void *, uint32_t);
    SkrVirtioGpuResult (*context_resource)(void *, uint32_t, uint32_t, int);
    SkrVirtioGpuResult (*resource_create)(void *, const SkrVirtioGpuResourceCreate *);
    SkrVirtioGpuResult (*resource_unref)(void *, uint32_t);
    SkrVirtioGpuResult (*attach_backing)(void *, uint32_t, uint8_t *, size_t);
    SkrVirtioGpuResult (*detach_backing)(void *, uint32_t);
    SkrVirtioGpuResult (*transfer)(void *, const SkrVirtioGpuTransfer *, int);
    SkrVirtioGpuResult (*submit)(void *, uint32_t, const uint32_t *, size_t);
    SkrVirtioGpuResult (*finish)(void *, uint32_t);
    void (*reset)(void *);
    /* Optional presentation sink. No connected display is reported until
     * set_display is called with this complete trio of callbacks present. */
    SkrVirtioGpuResult (*scanout)(void *, uint32_t, uint32_t, SkrVirtioGpuRect);
    SkrVirtioGpuResult (*flush)(void *, uint32_t, SkrVirtioGpuRect);
    SkrVirtioGpuResult (*cursor)(void *, const SkrVirtioGpuCursor *);
} SkrVirtioGpuBackend;

typedef struct SkrVirtioGpuLimits {
    uint32_t resources, contexts, backing_entries, command_bytes, capset_bytes;
    size_t backing_bytes, total_backing_bytes;
    size_t resource_bytes, total_resource_bytes;
} SkrVirtioGpuLimits;

typedef struct SkrVirtioGpuStats {
    uint64_t commands, rejected, backend_failures, fence_waits;
    uint64_t copied_from_guest, copied_to_guest;
} SkrVirtioGpuStats;

typedef struct SkrVirtioGpu {
    const SkrMachine *machine;
    SkrVirtioMmio *transport;
    SkrVirtioGpuBackend backend;
    SkrVirtioGpuLimits limits;
    SkrVirtioGpuCapset capsets[SKR_VIRTIO_GPU_MAX_CAPSETS];
    SkrVirtioGpuRect displays[SKR_VIRTIO_GPU_MAX_SCANOUTS];
    uint32_t enabled, events, num_scanouts;
    SkrVirtioGpuStats stats;
    SkrVirtioGpuResult last_backend_error;
    int failed;
    void *state;
} SkrVirtioGpu;

SkrVirtioGpuLimits skr_virtio_gpu_default_limits(void);

#ifdef SKR_DIAGNOSTIC_GPU_SUBMITS
/* Serialized host snapshot. Lifetime totals survive transport reset. Only
 * completed SUBMIT_3D requests count. A nonempty command stream can contain
 * no draws. No process, output, or physical GPU attribution is implied. */
typedef struct SkrVirtioGpuSubmitStats {
    uint64_t completed, nonempty, payload_bytes, resets;
    unsigned overflow;
} SkrVirtioGpuSubmitStats;
int skr_virtio_gpu_submit_stats(const SkrVirtioGpu *, SkrVirtioGpuSubmitStats *);
#endif

#ifdef SKR_DIAGNOSTIC_GPU_BACKING
#if SKR_DIAGNOSTIC_GPU_BACKING != 1
#error SKR_DIAGNOSTIC_GPU_BACKING must be 1 when enabled
#endif
/* Only control requests with a readable ATTACH_BACKING header are classified.
 * The first error on the actual execution path determines the bucket. */
typedef enum SkrVirtioGpuBackingReject {
    SKR_GPU_BACKING_NONE, SKR_GPU_BACKING_INVALID, SKR_GPU_BACKING_COMMAND_LIMIT,
    SKR_GPU_BACKING_REQUEST_OOM, SKR_GPU_BACKING_ENTRY_LIMIT,
    SKR_GPU_BACKING_RESOURCE_LIMIT, SKR_GPU_BACKING_TOTAL_LIMIT,
    SKR_GPU_BACKING_SG_OOM, SKR_GPU_BACKING_SHADOW_OOM,
    SKR_GPU_BACKING_BACKEND, SKR_GPU_BACKING_FINISH, SKR_GPU_BACKING_QUARANTINE,
#ifdef SKR_VIRTIO_GPU_SG_LIMIT_BYTES
    SKR_GPU_BACKING_SG_LIMIT,
#endif
    SKR_GPU_BACKING_REJECT_COUNT
} SkrVirtioGpuBackingReject;

/* Serialized host snapshot. Byte gauges include pending allocations and storage
 * pinned until reset. Peaks and counters survive reset. The requested peak
 * includes a failed SG or shadow allocation at the moment it was attempted.
 * No guest addresses or content, allocator overhead or renderer memory. */
typedef struct SkrVirtioGpuBackingStats {
    uint64_t shadow_bytes, sg_bytes, total_bytes;
    uint64_t peak_shadow_bytes, peak_sg_bytes, peak_total_bytes, peak_requested_bytes;
    uint64_t max_control_bytes, max_attach_bytes, max_shadow_request, max_sg_request;
    uint64_t attempts, completed, resets, rejected[SKR_GPU_BACKING_REJECT_COUNT];
    SkrVirtioGpuBackingReject last_rejection;
    SkrVirtioGpuResult backend_error;
    unsigned quarantined, overflow;
#ifdef SKR_VIRTIO_GPU_SG_LIMIT_BYTES
    uint64_t sg_limit_bytes;
#endif
} SkrVirtioGpuBackingStats;
#ifdef SKR_VIRTIO_GPU_SG_LIMIT_BYTES
/* Keep the C call site unchanged but reject mixed v1/v2 objects at link time. */
#define skr_virtio_gpu_backing_stats skr_virtio_gpu_backing_stats_v2
#endif
int skr_virtio_gpu_backing_stats(const SkrVirtioGpu *, SkrVirtioGpuBackingStats *);
#endif

/* Initialize once, then map skr_virtio_gpu_endpoint with the SAME machine and
 * transport. All caller-owned objects and guest RAM outlive the mapping. The
 * zero-initialized device and host state must be disjoint from guest RAM.
 * Scanouts initially disconnected: this alone is not a displayed desktop. */
int skr_virtio_gpu_init(SkrVirtioGpu *, const SkrMachine *, SkrVirtioMmio *,
                        SkrVirtioGpuBackend, SkrVirtioGpuLimits, uint32_t scanouts);
SkrVirtioMmioEndpoint skr_virtio_gpu_endpoint(SkrVirtioGpu *);

/* Serialized host display change, never from a backend callback. */
int skr_virtio_gpu_set_display(SkrVirtioGpu *, uint32_t, SkrVirtioGpuRect, int);

/* Only after the caller has stopped all access to the mapping. */
void skr_virtio_gpu_cleanup(SkrVirtioGpu *);

#ifdef __cplusplus
}
#endif
#endif
