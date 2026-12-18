/* SPDX-License-Identifier: MIT
 * Native EGLDevice fixture reused from Exoboot tools/p1/host-virgl-probe.c
 * Source SHA256: 7a791c75cba06085c728a99e67701edd943f19556da279a5154cfa6d8fd890c3
 * Only fence callback forwarding is adapted for the transport smoke.
 */
#ifndef SKR_GPU_EGL_FIXTURE_H
#define SKR_GPU_EGL_FIXTURE_H
#define WIDTH 64
#define HEIGHT 64
#define MAX_DEVICES 64
struct backend {
    EGLDisplay display;
    EGLConfig config;
    EGLSurface surface;
    EGLContext anchor;
    EGLContext share;
    int gles;
    int software;
    int callback_error;
    unsigned contexts_created;
    unsigned contexts_destroyed;
    uint32_t last_fence;
    SkrVirglAdapter *adapter;
};

static void json_string(const char *s)
{
    if (!s) { fputs("null", stdout); return; }
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        if (*p == '"' || *p == '\\') printf("\\%c", *p);
        else if (*p < 0x20) printf("\\u%04x", *p);
        else putchar(*p);
    }
    putchar('"');
}

static void string_event(const char *name, const char *value)
{
    fputs("{\"event\":", stdout); json_string(name);
    fputs(",\"value\":", stdout); json_string(value); puts("}");
}

static int fail(const char *stage, int code)
{
    fputs("{\"event\":\"error\",\"stage\":", stdout); json_string(stage);
    printf(",\"code\":%d}\n", code); return 0;
}

static int has_extension(const char *list, const char *wanted)
{
    if (!list) return 0;
    size_t n = strlen(wanted);
    for (const char *p = list; (p = strstr(p, wanted)); p += n)
        if ((p == list || p[-1] == ' ') && (p[n] == ' ' || p[n] == '\0')) return 1;
    return 0;
}

static int is_software(const char *text)
{
    static const char *const names[] = { "llvmpipe", "softpipe", "lavapipe", "swrast",
        "swiftshader", "software rasterizer", "software renderer" };
    for (size_t i = 0; text && i < sizeof(names) / sizeof(names[0]); ++i)
        if (strcasestr(text, names[i])) return 1;
    return 0;
}

static EGLContext create_context(struct backend *b, int major, int minor,
                                 EGLContext share, int compat)
{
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
                                                   struct virgl_renderer_gl_ctx_param *p)
{
    struct backend *b = cookie;
    if (scanout || !p || (p->shared && b->share == EGL_NO_CONTEXT)) {
        b->callback_error = 1; fail("callback_context_parameters", EINVAL); return NULL;
    }
    EGLContext context = create_context(b, p->major_ver, p->minor_ver,
                                        p->shared ? b->share : EGL_NO_CONTEXT, p->compat_ctx);
    EGLint error = context == EGL_NO_CONTEXT ? eglGetError() : EGL_SUCCESS;
    printf("{\"event\":\"context_create\",\"major\":%d,\"minor\":%d,"
           "\"shared\":%s,\"compat\":%s,\"success\":%s,\"egl_error\":%d}\n",
           p->major_ver, p->minor_ver, p->shared ? "true" : "false",
           p->compat_ctx ? "true" : "false", context != EGL_NO_CONTEXT ? "true" : "false", error);
    if (context != EGL_NO_CONTEXT) {
        ++b->contexts_created;
        if (!p->shared) b->share = context;
    }
    return (virgl_renderer_gl_context)context;
}

static void destroy_gl_context(void *cookie, virgl_renderer_gl_context context)
{
    struct backend *b = cookie;
    EGLContext c = (EGLContext)context;
    /* Upstream cleanup also visits optional, never-created helper contexts. */
    if (c == EGL_NO_CONTEXT) return;
    if (c == b->share) b->share = EGL_NO_CONTEXT;
    if (!eglDestroyContext(b->display, c)) {
        b->callback_error = 1; fail("callback_context_destroy", eglGetError());
    } else ++b->contexts_destroyed;
}

static int make_current(void *cookie, int scanout, virgl_renderer_gl_context context)
{
    struct backend *b = cookie;
    if (scanout) { b->callback_error = 1; return -EINVAL; }
    EGLSurface surface = context ? b->surface : EGL_NO_SURFACE;
    if (!eglMakeCurrent(b->display, surface, surface, (EGLContext)context)) {
        b->callback_error = 1; fail("callback_make_current", eglGetError()); return -EIO;
    }
    return 0;
}

static void write_fence(void *cookie, uint32_t fence)
{
    struct backend *b = cookie;
    b->last_fence = fence;
    skr_virgl_adapter_fence_completed(b->adapter, fence);
    printf("{\"event\":\"fence_retired\",\"fence\":%u}\n", fence);
}

static int init_egl(struct backend *b, unsigned device_index, const char *expected_vendor,
                    int allow_software)
{
    const char *client = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    string_event("egl_client_extensions", client);
    if (!has_extension(client, "EGL_EXT_platform_device") ||
        !(has_extension(client, "EGL_EXT_device_enumeration") ||
          has_extension(client, "EGL_EXT_device_base"))) return fail("egl_device_extensions", ENOTSUP);
    EGLDeviceEXT devices[MAX_DEVICES]; EGLint count = 0;
    if (!eglQueryDevicesEXT(MAX_DEVICES, devices, &count)) return fail("eglQueryDevicesEXT", eglGetError());
    printf("{\"event\":\"egl_devices\",\"count\":%d,\"selected\":%u}\n", count, device_index);
    if (device_index >= (unsigned)count) return fail("device_index", ERANGE);
    const char *device_ext = eglQueryDeviceStringEXT(devices[device_index], EGL_EXTENSIONS);
    string_event("egl_device_extensions", device_ext);
    b->software = has_extension(device_ext, "EGL_MESA_device_software");
    if (b->software && !allow_software) return fail("software_device_rejected", ENODEV);
    b->display = eglGetPlatformDisplayEXT(EGL_PLATFORM_DEVICE_EXT, devices[device_index], NULL);
    if (b->display == EGL_NO_DISPLAY) return fail("eglGetPlatformDisplayEXT", eglGetError());
    EGLint major = 0, minor = 0;
    if (!eglInitialize(b->display, &major, &minor)) return fail("eglInitialize", eglGetError());
    printf("{\"event\":\"egl_version\",\"major\":%d,\"minor\":%d}\n", major, minor);
    string_event("egl_vendor", eglQueryString(b->display, EGL_VENDOR));
    string_event("egl_display_extensions", eglQueryString(b->display, EGL_EXTENSIONS));
    if (!eglBindAPI(b->gles ? EGL_OPENGL_ES_API : EGL_OPENGL_API)) return fail("eglBindAPI", eglGetError());
    const EGLint config_attrs[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, b->gles ? EGL_OPENGL_ES3_BIT_KHR : EGL_OPENGL_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE };
    count = 0;
    if (!eglChooseConfig(b->display, config_attrs, &b->config, 1, &count) || count != 1)
        return fail("eglChooseConfig", eglGetError());
    const EGLint surface_attrs[] = { EGL_WIDTH, WIDTH, EGL_HEIGHT, HEIGHT, EGL_NONE };
    b->surface = eglCreatePbufferSurface(b->display, b->config, surface_attrs);
    if (b->surface == EGL_NO_SURFACE) return fail("eglCreatePbufferSurface", eglGetError());
    static const int gl_versions[][2] = { {4,6}, {4,5}, {4,3}, {3,3}, {3,2}, {3,0} };
    static const int es_versions[][2] = { {3,2}, {3,1}, {3,0} };
    const int (*versions)[2] = b->gles ? es_versions : gl_versions;
    size_t versions_count = b->gles ? sizeof(es_versions) / sizeof(es_versions[0])
                                  : sizeof(gl_versions) / sizeof(gl_versions[0]);
    for (size_t i = 0; i < versions_count; ++i) {
        b->anchor = create_context(b, versions[i][0], versions[i][1], EGL_NO_CONTEXT, 0);
        if (b->anchor != EGL_NO_CONTEXT) break;
        printf("{\"event\":\"anchor_attempt\",\"major\":%d,\"minor\":%d,\"egl_error\":%d}\n",
               versions[i][0], versions[i][1], eglGetError());
    }
    if (b->anchor == EGL_NO_CONTEXT) return fail("anchor_context", ENOTSUP);
    if (!eglMakeCurrent(b->display, b->surface, b->surface, b->anchor)) return fail("anchor_current", eglGetError());
    const char *vendor = (const char *)glGetString(GL_VENDOR);
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    string_event("gl_vendor", vendor); string_event("gl_renderer", renderer);
    string_event("gl_version", (const char *)glGetString(GL_VERSION));
    string_event("glsl_version", (const char *)glGetString(GL_SHADING_LANGUAGE_VERSION));
    if (!vendor || !renderer || glGetError() != GL_NO_ERROR) return fail("gl_identity", EIO);
    b->software |= is_software(renderer) || is_software(vendor);
    if (b->software && !allow_software) return fail("software_renderer_rejected", ENODEV);
    if (!strcasestr(vendor, expected_vendor)) return fail("unexpected_gl_vendor", ENODEV);
    return 1;
}

#endif
