/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LINUX_REPLAY_GPU_H
#define SKR_LINUX_REPLAY_GPU_H
#include "skrillex/virtio_gpu.h"
#include "skrillex/x64_pic8259.h"
#include <stdio.h>

#define REPLAY_GPU_BASE UINT64_C(0xf0003000)
#define REPLAY_GPU_IRQ 9u
#define REPLAY_GPU_CMDLINE " virtio_mmio.device=512@0xf0003000:9"

struct SkrVirglPresenter;

typedef struct ReplayGpu {
    SkrVirtioGpu device;
    SkrVirtioMmio transport;
    SkrX64Pic8259 *pic;
    void *backend;
    uint64_t polls, reported_failures;
} ReplayGpu;

typedef struct ReplayGpuOptions {
    unsigned device_index;
    int gles, software_test;
    FILE *log;
    /* Optional already-open host sink; dimensions are advertised only after
     * full renderer/sink initialization. No implicit native output selection. */
    const struct SkrVirglPresenter *presenter;
    /* Optional borrowed initialized EGLDisplay, represented without EGL types
     * in this runner header. Its owner outlives close and alone terminates it.
     * device_index must be zero when this is supplied. */
    void *egl_display;
} ReplayGpuOptions;

/* Optional upstream VirGL + native EGLDevice adapter. One renderer per process;
 * the caller serializes initialization, guest CPU execution, poll and close.
 * Once renderer initialization is attempted, its GL/GLES choice is fixed for
 * this process (upstream retains format state after cleanup). Sink contexts
 * may use another API; they do not initialize another upstream renderer.
 * Software rendering is refused by default. Without an explicit complete sink
 * all scanouts are disconnected. The caller opens/qualifies any native output.
 * Zero-initialize. Guest RAM and the PIC outlive close, which must be called
 * only after guest execution has stopped; the mapping must not be used again. */
int replay_gpu_attach(ReplayGpu *, SkrMachine *, SkrX64Pic8259 *, ReplayGpuOptions);
int replay_gpu_poll(ReplayGpu *);
int replay_gpu_close(ReplayGpu *);

#endif
