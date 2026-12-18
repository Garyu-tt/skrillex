/* SPDX-License-Identifier: MIT
 * Native EGLDevice context provider adapted from Exoboot's qualified probe:
 * tools/p1/host-virgl-probe.c, SHA256
 * 7a791c75cba06085c728a99e67701edd943f19556da279a5154cfa6d8fd890c3.
 * Runner adaptation: caller-owned log, generic vendor, bounded selection,
 * aggregate fence accounting and explicit cleanup result. Optional borrowing
 * preserves the embedding output owner's EGLDisplay lifetime.
 */
#define _GNU_SOURCE 1
#include "egl_device.h"
#include <epoxy/gl.h>
#include <errno.h>
#include <string.h>

enum { MAX_DEVICES = 64, PBUFFER_SIZE = 64 };

static void quoted(FILE *out, const char *s) {
    if (!s) { fputs("null", out); return; }
    fputc('"', out);
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        if (*p == '"' || *p == '\\') fprintf(out, "\\%c", *p);
        else if (*p < 0x20) fprintf(out, "\\u%04x", *p);
        else fputc(*p, out);
    }
    fputc('"', out);
}
static void identity(SkrEglDevice *b, const char *name, const char *value) {
    fputs("{\"host_gpu\":", b->log); quoted(b->log, name);
    fputs(",\"value\":", b->log); quoted(b->log, value); fputs("}\n", b->log);
}
static int fail(SkrEglDevice *b, const char *stage, int code) {
    fputs("{\"host_gpu\":\"error\",\"stage\":", b->log); quoted(b->log, stage);
    fprintf(b->log, ",\"code\":%d}\n", code);
    errno = EIO;
    return 0;
}
static int extension(const char *list, const char *wanted) {
    if (!list) return 0;
    size_t n = strlen(wanted);
    for (const char *p = list; (p = strstr(p, wanted)); p += n)
        if ((p == list || p[-1] == ' ') && (p[n] == ' ' || !p[n])) return 1;
    return 0;
}
static int software(const char *text) {
    static const char *const names[] = {"llvmpipe", "softpipe", "lavapipe", "swrast",
        "swiftshader", "software rasterizer", "software renderer"};
    for (size_t i = 0; text && i < sizeof(names) / sizeof(names[0]); ++i)
        if (strcasestr(text, names[i])) return 1;
    return 0;
}
static EGLContext context_create(SkrEglDevice *b, int major, int minor,
                                  EGLContext share, int compat) {
    EGLint attrs[9], n = 0;
    attrs[n++] = EGL_CONTEXT_MAJOR_VERSION_KHR; attrs[n++] = major;
    attrs[n++] = EGL_CONTEXT_MINOR_VERSION_KHR; attrs[n++] = minor;
    if (!b->gles && major >= 3) {
        attrs[n++] = EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR;
        attrs[n++] = compat ? EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT_KHR
                           : EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR;
    }
    attrs[n++] = EGL_NONE;
    if (!eglBindAPI(b->gles ? EGL_OPENGL_ES_API : EGL_OPENGL_API)) return EGL_NO_CONTEXT;
    return eglCreateContext(b->display, b->config, share, attrs);
}
static virgl_renderer_gl_context create_gl_context(void *cookie, int scanout,
                                                   struct virgl_renderer_gl_ctx_param *p) {
    SkrEglDevice *b = cookie;
    if (scanout || !p || (p->shared && b->share == EGL_NO_CONTEXT)) {
        b->callback_error = 1; fail(b, "context_parameters", EINVAL); return NULL;
    }
    EGLContext c = context_create(b, p->major_ver, p->minor_ver,
                                   p->shared ? b->share : EGL_NO_CONTEXT, p->compat_ctx);
    fprintf(b->log, "{\"host_gpu\":\"context_create\",\"major\":%d,\"minor\":%d,"
        "\"shared\":%s,\"compat\":%s,\"success\":%s,\"egl_error\":%d}\n",
        p->major_ver, p->minor_ver, p->shared ? "true" : "false",
        p->compat_ctx ? "true" : "false", c != EGL_NO_CONTEXT ? "true" : "false",
        c == EGL_NO_CONTEXT ? eglGetError() : EGL_SUCCESS);
    if (c != EGL_NO_CONTEXT) {
        ++b->contexts_created;
        if (!p->shared) b->share = c;
    }
    return (virgl_renderer_gl_context)c;
}
static void destroy_gl_context(void *cookie, virgl_renderer_gl_context context) {
    SkrEglDevice *b = cookie;
    EGLContext c = (EGLContext)context;
    if (c == EGL_NO_CONTEXT) return;
    if (c == b->share) b->share = EGL_NO_CONTEXT;
    if (!eglDestroyContext(b->display, c)) {
        b->callback_error = 1; fail(b, "context_destroy", eglGetError());
    } else ++b->contexts_destroyed;
}
static int make_current(void *cookie, int scanout, virgl_renderer_gl_context context) {
    SkrEglDevice *b = cookie;
    if (scanout) { b->callback_error = 1; return -EINVAL; }
    EGLSurface surface = context ? b->surface : EGL_NO_SURFACE;
    if (!eglBindAPI(b->gles ? EGL_OPENGL_ES_API : EGL_OPENGL_API) ||
        !eglMakeCurrent(b->display, surface, surface, (EGLContext)context)) {
        b->callback_error = 1; fail(b, "make_current", eglGetError()); return -EIO;
    }
    return 0;
}
static void write_fence(void *cookie, uint32_t fence) {
    SkrEglDevice *b = cookie;
    ++b->fences;
    skr_virgl_adapter_fence_completed(b->adapter, fence);
}
struct virgl_renderer_callbacks skr_egl_device_callbacks(void) {
    return (struct virgl_renderer_callbacks){.version = 4, .write_fence = write_fence,
        .create_gl_context = create_gl_context, .destroy_gl_context = destroy_gl_context,
        .make_current = make_current};
}
SkrVirtioGpuResult skr_egl_device_resume(void *cookie) {
    SkrEglDevice *b = cookie;
    if (!b || !b->initialized || b->callback_error) return SKR_VIRTIO_GPU_ERROR;
    if (!eglBindAPI(b->gles ? EGL_OPENGL_ES_API : EGL_OPENGL_API)) {
        b->callback_error = 1; fail(b, "resume_api", eglGetError()); return SKR_VIRTIO_GPU_ERROR;
    }
    /* Upstream clears both context caches and really calls make_current(0). */
    virgl_renderer_force_ctx_0();
    return b->callback_error ? SKR_VIRTIO_GPU_ERROR : SKR_VIRTIO_GPU_OK;
}
static int init_contexts(SkrEglDevice *, int allow_software);
int skr_egl_device_init(SkrEglDevice *b, SkrVirglAdapter *adapter, unsigned index,
                        int gles, int allow_software, FILE *log) {
    if (!b || !adapter || !log || index >= MAX_DEVICES || b->display ||
        (gles != 0 && gles != 1) || (allow_software != 0 && allow_software != 1)) {
        errno = EINVAL; return 0;
    }
    *b = (SkrEglDevice){.adapter = adapter, .log = log, .gles = gles};
    const char *client = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    identity(b, "egl_client_extensions", client);
    if (!extension(client, "EGL_EXT_platform_device") ||
        !(extension(client, "EGL_EXT_device_base") ||
          (extension(client, "EGL_EXT_device_enumeration") &&
           extension(client, "EGL_EXT_device_query"))))
        return fail(b, "egl_device_extensions", ENOTSUP);
    EGLDeviceEXT devices[MAX_DEVICES]; EGLint count = 0;
    if (!eglQueryDevicesEXT(MAX_DEVICES, devices, &count))
        return fail(b, "eglQueryDevicesEXT", eglGetError());
    fprintf(log, "{\"host_gpu\":\"egl_devices\",\"count\":%d,\"selected\":%u}\n", count, index);
    if (count < 0 || count > MAX_DEVICES || index >= (unsigned)count)
        return fail(b, "device_index", ERANGE);
    const char *ext = eglQueryDeviceStringEXT(devices[index], EGL_EXTENSIONS);
    identity(b, "egl_device_extensions", ext);
    b->software = extension(ext, "EGL_MESA_device_software");
    if (b->software && !allow_software) return fail(b, "software_device_rejected", ENODEV);
    b->display = eglGetPlatformDisplayEXT(EGL_PLATFORM_DEVICE_EXT, devices[index], NULL);
    if (b->display == EGL_NO_DISPLAY) return fail(b, "eglGetPlatformDisplayEXT", eglGetError());
    EGLint major = 0, minor = 0;
    if (!eglInitialize(b->display, &major, &minor)) return fail(b, "eglInitialize", eglGetError());
    b->initialized = 1; b->owns_display = 1;
    fprintf(log, "{\"host_gpu\":\"egl_version\",\"major\":%d,\"minor\":%d}\n", major, minor);
    return init_contexts(b, allow_software);
}
int skr_egl_device_init_on_display(SkrEglDevice *b, SkrVirglAdapter *adapter,
    EGLDisplay display, int gles, int allow_software, FILE *log) {
    if (!b || !adapter || !log || b->display || display == EGL_NO_DISPLAY ||
        (gles != 0 && gles != 1) || (allow_software != 0 && allow_software != 1)) {
        errno = EINVAL; return 0;
    }
    *b = (SkrEglDevice){.adapter = adapter, .log = log, .gles = gles, .display = display};
    const char *version = eglQueryString(display, EGL_VERSION);
    if (!version) return fail(b, "borrowed_display_not_initialized", eglGetError());
    b->initialized = 1;
    identity(b, "borrowed_egl_version", version);
    const char *client = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    if (extension(client, "EGL_EXT_device_query") || extension(client, "EGL_EXT_device_base")) {
        EGLAttrib device = 0;
        if (!eglQueryDisplayAttribEXT(display, EGL_DEVICE_EXT, &device))
            return fail(b, "borrowed_egl_device_query", eglGetError());
        const char *ext = eglQueryDeviceStringEXT((EGLDeviceEXT)device, EGL_EXTENSIONS);
        identity(b, "borrowed_egl_device_extensions", ext);
        b->software = extension(ext, "EGL_MESA_device_software");
    }
    if (b->software && !allow_software) return fail(b, "software_device_rejected", ENODEV);
    return init_contexts(b, allow_software);
}
static int init_contexts(SkrEglDevice *b, int allow_software) {
    int gles = b->gles;
    EGLint count = 0;
    identity(b, "egl_vendor", eglQueryString(b->display, EGL_VENDOR));
    identity(b, "egl_display_extensions", eglQueryString(b->display, EGL_EXTENSIONS));
    if (!eglBindAPI(gles ? EGL_OPENGL_ES_API : EGL_OPENGL_API)) return fail(b, "eglBindAPI", eglGetError());
    const EGLint attrs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, gles ? EGL_OPENGL_ES3_BIT_KHR : EGL_OPENGL_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    count = 0;
    if (!eglChooseConfig(b->display, attrs, &b->config, 1, &count) || count != 1)
        return fail(b, "eglChooseConfig", eglGetError());
    const EGLint surface[] = {EGL_WIDTH, PBUFFER_SIZE, EGL_HEIGHT, PBUFFER_SIZE, EGL_NONE};
    b->surface = eglCreatePbufferSurface(b->display, b->config, surface);
    if (b->surface == EGL_NO_SURFACE) return fail(b, "eglCreatePbufferSurface", eglGetError());
    static const int gl[][2] = {{4,6}, {4,5}, {4,3}, {3,3}, {3,2}, {3,0}};
    static const int es[][2] = {{3,2}, {3,1}, {3,0}};
    const int (*versions)[2] = gles ? es : gl;
    size_t version_count = gles ? sizeof(es) / sizeof(es[0]) : sizeof(gl) / sizeof(gl[0]);
    for (size_t i = 0; i < version_count; ++i) {
        b->anchor = context_create(b, versions[i][0], versions[i][1], EGL_NO_CONTEXT, 0);
        if (b->anchor != EGL_NO_CONTEXT) break;
        fprintf(b->log, "{\"host_gpu\":\"anchor_attempt\",\"major\":%d,\"minor\":%d,\"egl_error\":%d}\n",
                versions[i][0], versions[i][1], eglGetError());
    }
    if (b->anchor == EGL_NO_CONTEXT) return fail(b, "anchor_context", ENOTSUP);
    if (!eglMakeCurrent(b->display, b->surface, b->surface, b->anchor))
        return fail(b, "anchor_current", eglGetError());
    const char *vendor = (const char *)glGetString(GL_VENDOR);
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    identity(b, "gl_vendor", vendor); identity(b, "gl_renderer", renderer);
    identity(b, "gl_version", (const char *)glGetString(GL_VERSION));
    identity(b, "glsl_version", (const char *)glGetString(GL_SHADING_LANGUAGE_VERSION));
    if (!vendor || !renderer || glGetError() != GL_NO_ERROR) return fail(b, "gl_identity", EIO);
    b->software |= software(vendor) || software(renderer);
    if (b->software && !allow_software) return fail(b, "software_renderer_rejected", ENODEV);
    return 1;
}
int skr_egl_device_close(SkrEglDevice *b) {
    if (!b) return 0;
    int ok = !b->callback_error && b->contexts_created == b->contexts_destroyed;
    if (b->initialized) {
        if (!eglBindAPI(b->gles ? EGL_OPENGL_ES_API : EGL_OPENGL_API)) ok = 0;
        if (!eglMakeCurrent(b->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT)) ok = 0;
        if (b->anchor != EGL_NO_CONTEXT && !eglDestroyContext(b->display, b->anchor)) ok = 0;
        if (b->surface != EGL_NO_SURFACE && !eglDestroySurface(b->display, b->surface)) ok = 0;
        if (b->owns_display && !eglTerminate(b->display)) ok = 0;
    }
    b->display = EGL_NO_DISPLAY; b->surface = EGL_NO_SURFACE;
    b->anchor = b->share = EGL_NO_CONTEXT; b->initialized = 0; b->owns_display = 0;
    return ok;
}
