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
struct SkrVirglResource;

/* Borrowed upstream renderer-owned single-layer 2D texture. target/format/flags
 * use VirGL values. texture_id is the real GL name from resource_get_info.
 * Source crop and damage remain in resource coordinates; the unchanged
 * Y_0_TOP flag describes orientation. Host rotation/scaling is separate.
 * No callback may retain this pointer or access guest RAM. */
typedef struct SkrVirglTexture {
    uint32_t resource_id, texture_id, target, format, width, height, flags;
} SkrVirglTexture;

/* Optional already-open host sink; every callback is mandatory and serialized.
 * set_scanout(NULL) disables output. present receives crop and resource damage.
 * Cursor move receives the selected resource/hotspot; NULL texture hides it.
 * Cursor images are 64x64, premultiplied alpha; the actual VirGL format is
 * explicit (stock little-endian Linux uses B8G8R8A8_UNORM). Position retains
 * the wire u32 bit pattern; negative Linux positions use signed-32 conversion.
 * Cached imports may survive only until release/reset. release stops use of
 * that resource before returning OK; reset synchronously stops ALL image use,
 * even after a prior callback error. Callbacks may switch native contexts but
 * must not reenter the device. Native driver calls need an external watchdog.
 * EGL/DRM/display-server types intentionally do not enter this interface. */
typedef struct SkrVirglPresenter {
    void *context;
    uint32_t num_scanouts;
    SkrVirtioGpuRect displays[SKR_VIRTIO_GPU_MAX_SCANOUTS];
    SkrVirtioGpuResult (*set_scanout)(void *, uint32_t, const SkrVirglTexture *, SkrVirtioGpuRect);
    SkrVirtioGpuResult (*present)(void *, uint32_t, const SkrVirglTexture *,
                                  SkrVirtioGpuRect source, SkrVirtioGpuRect damage);
    SkrVirtioGpuResult (*cursor)(void *, const SkrVirtioGpuCursor *, const SkrVirglTexture *);
    SkrVirtioGpuResult (*release)(void *, uint32_t);
    void (*reset)(void *);
} SkrVirglPresenter;
typedef struct SkrVirglScanout {
    uint32_t resource_id;
    SkrVirtioGpuRect source;
} SkrVirglScanout;
/* Restore the selected host API and force upstream context 0 current. Invoked
 * before/after each sink callback, also on errors. Reset/cleanup restoration
 * failure is terminal for the embedding host, never a successful recovery. */
typedef SkrVirtioGpuResult (*SkrVirglResumeRenderer)(void *);

typedef struct SkrVirglAdapter {
    uint32_t sequence, waiting, timeout_ms;
    int completed;
    struct SkrVirglAttached *backings;
    struct SkrVirglResource *resources;
    uint32_t resource_count;
    SkrVirglPresenter presenter;
    SkrVirglResumeRenderer resume_renderer;
    void *renderer_context;
    SkrVirtioGpuResult restore_error;
    SkrVirglScanout scanouts[SKR_VIRTIO_GPU_MAX_SCANOUTS];
    SkrVirtioGpuCursor cursors[SKR_VIRTIO_GPU_MAX_SCANOUTS];
} SkrVirglAdapter;

int skr_virgl_adapter_init(SkrVirglAdapter *, uint32_t timeout_ms,
                            SkrVirtioGpuBackend *backend);
void skr_virgl_adapter_fence_completed(SkrVirglAdapter *, uint32_t fence);

/* Once before handing backend to a device or submitting work. Rejects partial
 * sinks; this alone does not advertise any connected guest display. */
int skr_virgl_adapter_set_presenter(SkrVirglAdapter *, SkrVirtioGpuBackend *,
    const SkrVirglPresenter *, SkrVirglResumeRenderer, void *renderer_context);

#endif
