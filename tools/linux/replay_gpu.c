/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "replay_gpu.h"
#include "../virgl/egl_device.h"
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>

typedef struct HostGpu {
    SkrEglDevice egl;
    SkrVirglAdapter adapter;
    struct virgl_renderer_callbacks callbacks;
    int renderer_initialized;
} HostGpu;

/* Upstream's non-threaded renderer is process-global. This is a serialized
 * ownership check, not a claim that multiple concurrent callers are safe. */
static ReplayGpu *owner;
/* Upstream 1.3.0 retains its format table after cleanup. Reinitializing with
 * another API can reuse GL upload formats in GLES (including a double BGRA
 * conversion). A process selects one renderer API; separate native sink
 * contexts may still use the other API. This is not a renderer/guest patch. */
static int renderer_api = -1;

static void set_irq(void *context, unsigned level) {
    ReplayGpu *gpu = context;
    (void)skr_x64_pic8259_set_irq(gpu->pic, REPLAY_GPU_IRQ, level);
}
int replay_gpu_attach(ReplayGpu *gpu, SkrMachine *machine, SkrX64Pic8259 *pic,
                        ReplayGpuOptions options) {
    if (!gpu || !machine || !pic || !options.log || owner || gpu->backend || gpu->pic ||
        gpu->transport.machine || options.device_index >= 64 ||
        (options.egl_display && options.device_index) ||
        (renderer_api != -1 && renderer_api != options.gles) ||
        (options.gles != 0 && options.gles != 1) ||
        (options.software_test != 0 && options.software_test != 1)) {
        errno = EINVAL; return 0;
    }
    HostGpu *host = calloc(1, sizeof(*host));
    if (!host) return 0;
    owner = gpu; gpu->backend = host;
    SkrVirtioGpuBackend backend;
    if (!skr_virgl_adapter_init(&host->adapter, 5000, &backend)) goto failed;
    if (options.presenter && !skr_virgl_adapter_set_presenter(&host->adapter,
        &backend, options.presenter, skr_egl_device_resume, &host->egl)) goto failed;
    int initialized = options.egl_display ?
        skr_egl_device_init_on_display(&host->egl, &host->adapter,
            (EGLDisplay)options.egl_display, options.gles, options.software_test, options.log) :
        skr_egl_device_init(&host->egl, &host->adapter, options.device_index,
            options.gles, options.software_test, options.log);
    if (!initialized) goto failed;
    host->callbacks = skr_egl_device_callbacks();
    renderer_api = options.gles;
    int rc = virgl_renderer_init(&host->egl, options.gles ? VIRGL_RENDERER_USE_GLES : 0,
                                &host->callbacks);
    if (rc) {
        fprintf(options.log, "gpu-virgl init-error=%d\n", rc);
        goto failed;
    }
    host->renderer_initialized = 1;
    uint32_t scanouts = options.presenter ? options.presenter->num_scanouts : 1;
    if (host->egl.callback_error ||
        !skr_virtio_gpu_init(&gpu->device, machine, &gpu->transport, backend,
                             skr_virtio_gpu_default_limits(), scanouts)) goto failed;
    if (options.presenter) for (uint32_t i = 0; i < scanouts; ++i)
        if (!skr_virtio_gpu_set_display(&gpu->device, i,
            host->adapter.presenter.displays[i], 1)) goto failed;
    /* Last fallible step: no mapped endpoint survives a failed attachment. */
    if (skr_virtio_mmio_map_device(&gpu->transport, machine, REPLAY_GPU_BASE,
            skr_virtio_gpu_endpoint(&gpu->device)) != SKR_MACHINE_OK) goto failed;
    gpu->pic = pic;
    skr_virtio_mmio_connect_irq(&gpu->transport, set_irq, gpu);
    fprintf(options.log, "gpu-virgl api=%s egl-device=%u software-test=%u software-renderer=%u"
            " borrowed-display=%u connected-scanouts=%u capsets=%u%s\n", options.gles ? "gles" : "gl",
            options.device_index, (unsigned)options.software_test, (unsigned)host->egl.software,
            !!options.egl_display, options.presenter ? scanouts : 0,
            gpu->device.backend.num_capsets, REPLAY_GPU_CMDLINE);
    return 1;
failed:
    (void)replay_gpu_close(gpu);
    *gpu = (ReplayGpu){0};
    errno = EIO;
    return 0;
}
int replay_gpu_poll(ReplayGpu *gpu) {
    if (!gpu || !gpu->backend || owner != gpu) { errno = EINVAL; return 0; }
    HostGpu *host = gpu->backend;
    ++gpu->polls;
    if (skr_virtio_mmio_poll(&gpu->transport) < 0 || host->egl.callback_error ||
        host->adapter.restore_error) {
        errno = EIO; return 0;
    }
    if (gpu->reported_failures != gpu->device.stats.backend_failures) {
        fprintf(host->egl.log, "gpu-virgl quarantined=%u backend-error=%u failures=%" PRIu64 "\n",
                (unsigned)gpu->device.failed, (unsigned)gpu->device.last_backend_error,
                gpu->device.stats.backend_failures);
        gpu->reported_failures = gpu->device.stats.backend_failures;
    }
    return 1;
}
int replay_gpu_close(ReplayGpu *gpu) {
    if (!gpu) return 0;
    if (!gpu->backend) return 1;
    HostGpu *host = gpu->backend;
    SkrVirtioGpuStats stats = gpu->device.stats;
    /* No further queue callbacks can run. Drop IRQ before clearing its PIC. */
    if (gpu->pic) {
        skr_virtio_mmio_connect_irq(&gpu->transport, NULL, NULL);
        set_irq(gpu, 0); gpu->pic = NULL;
    }
    skr_virtio_gpu_cleanup(&gpu->device);
    if (host->renderer_initialized) virgl_renderer_cleanup(&host->egl);
    int ok = skr_egl_device_close(&host->egl);
    if (host->adapter.restore_error) ok = 0;
    if (host->egl.log)
        fprintf(host->egl.log, "gpu-virgl close-ok=%u contexts-created=%u contexts-destroyed=%u"
                " fences=%" PRIu64 " commands=%" PRIu64 " rejected=%" PRIu64
                " backend-failures=%" PRIu64 " fence-waits=%" PRIu64 " polls=%" PRIu64
                " copied-from-guest=%" PRIu64 " copied-to-guest=%" PRIu64 "\n",
                (unsigned)ok, host->egl.contexts_created, host->egl.contexts_destroyed,
                host->egl.fences, stats.commands, stats.rejected,
                stats.backend_failures, stats.fence_waits, gpu->polls,
                stats.copied_from_guest, stats.copied_to_guest);
    free(host); gpu->backend = NULL;
    if (owner == gpu) owner = NULL;
    return ok;
}
