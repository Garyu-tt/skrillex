/* SPDX-License-Identifier: MIT */
#ifndef SKR_HOST_EGL_DEVICE_H
#define SKR_HOST_EGL_DEVICE_H

/* Optional native host provider. No EGL types enter the portable device or
 * CPU translator. Initialize/renderer callbacks/close on one serialized thread. */
#define EGL_NO_PLATFORM_SPECIFIC_TYPES 1
#include <epoxy/egl.h>
#include <virglrenderer.h>
#include <stdio.h>
#include "virtio_gpu_virgl.h"

typedef struct SkrEglDevice {
    EGLDisplay display;
    EGLConfig config;
    EGLSurface surface;
    EGLContext anchor, share;
    SkrVirglAdapter *adapter;
    FILE *log;
    int gles, software, callback_error, initialized, owns_display;
    unsigned contexts_created, contexts_destroyed;
    uint64_t fences;
} SkrEglDevice;

/* Select an enumerated EGLDevice and an offscreen context. Software devices
 * and renderer names are rejected unless explicitly allowed for tests.
 * No physical display/output/VT is acquired or advertised. Call close even
 * after initialization failure. Log is caller-owned and must outlive close. */
int skr_egl_device_init(SkrEglDevice *, SkrVirglAdapter *, unsigned device_index,
                        int gles, int allow_software, FILE *log);
/* Borrow an already initialized display. The owner outlives close and is solely
 * responsible for eglTerminate. This provider owns only its pbuffer/contexts.
 * It still rejects software renderer identity unless explicitly allowed. */
int skr_egl_device_init_on_display(SkrEglDevice *, SkrVirglAdapter *, EGLDisplay,
                                   int gles, int allow_software, FILE *log);
struct virgl_renderer_callbacks skr_egl_device_callbacks(void);
/* Valid only while this provider's upstream renderer is initialized. */
SkrVirtioGpuResult skr_egl_device_resume(void *);
/* Only after virgl_renderer_cleanup has destroyed its contexts. */
int skr_egl_device_close(SkrEglDevice *);

#endif
