/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE 1
#define EGL_NO_PLATFORM_SPECIFIC_TYPES 1
#include <epoxy/egl.h>
#include <epoxy/gl.h>
#include <virglrenderer.h>
#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "virtio_gpu_fixture.h"
#include "../tools/virgl/virtio_gpu_virgl.h"
#include "virtio_gpu_egl_fixture.h"
#include "fixtures/virgl_p1_commands.h"

static const char *output;
static void save(const char *name, const void *bytes, size_t size) {
    if (!output) return;
    char path[4096]; int n = snprintf(path, sizeof(path), "%s/%s", output, name);
    assert(n > 0 && (size_t)n < sizeof(path));
    FILE *f = fopen(path, "wbx"); assert(f);
    assert(fwrite(bytes, 1, size, f) == size && fclose(f) == 0);
}
static uint64_t hash_bytes(const void *p, size_t size) {
    const uint8_t *bytes = p; uint64_t value = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < size; ++i) { value ^= bytes[i]; value *= UINT64_C(0x100000001b3); }
    return value;
}
static void command(GpuFixture *f, const uint32_t *words, size_t count, unsigned index) {
    size_t size = 32 + 4 * count; uint8_t *p = calloc(1, size); assert(p);
    gpu_header(p, size, 0x207, 1); gpu_put(p + 24, 4, count * 4);
    for (size_t i = 0; i < count; ++i) gpu_put(p + 32 + 4 * i, 4, words[i]);
    gpu_put(p + 4, 4, 1);
    uint64_t fence = UINT64_C(0xfedcba9800000000) + index;
    gpu_put(p + 8, 8, fence);
    char name[64]; snprintf(name, sizeof(name), "virtio-submit-%u.bin", index); save(name, p, size);
    assert(gpu_send(f, p, size, 24) == 0x1100);
    assert(gpu_get(f->ram + GPU_RESPONSE + 8, 8) == fence);
    assert(gpu_get(f->ram + GPU_RESPONSE + 4, 4) == 1);
    free(p);
}
static void pixels(GpuFixture *f, unsigned frame, int drawn, int green) {
    assert(gpu_transfer(f, 0x206, 1, 1, 64, 64, 0) == 0x1100);
    uint8_t rgba[64 * 64 * 4];
    memcpy(rgba, f->ram + GPU_BACKING, sizeof(rgba) / 2);
    memcpy(rgba + sizeof(rgba) / 2, f->ram + GPU_BACKING + 0x8000, sizeof(rgba) / 2);
    unsigned blue = 0, foreground = 0, other = 0;
    for (unsigned i = 0; i < 4096; ++i) {
        const uint8_t *p = rgba + i * 4;
        if (!p[0] && !p[1] && p[2] == 255 && p[3] == 255) ++blue;
        else if (p[0] == (green ? 0 : 255) && p[1] == (green ? 255 : 0) &&
                 !p[2] && p[3] == 255) ++foreground;
        else ++other;
    }
    uint64_t hash = hash_bytes(rgba, sizeof(rgba));
    uint64_t expected = !drawn ? UINT64_C(0xd2bfb75560f4c325) :
        green ? UINT64_C(0xfd935965e7a08e25) : UINT64_C(0xa5974c516a3c7525);
    printf("{\"event\":\"virtio_readback\",\"frame\":%u,\"drawn\":%s,\"blue\":%u,"
           "\"foreground\":%u,\"unknown\":%u,\"fnv1a64\":\"%016" PRIx64 "\"}\n",
           frame, drawn ? "true" : "false", blue, foreground, other, hash);
    assert(!other && blue == (drawn ? 2944u : 4096u) && foreground == (drawn ? 1152u : 0u));
    assert(hash == expected);
    char name[64]; snprintf(name, sizeof(name), "virtio-pixels-%u-%s.rgba", frame, drawn ? "draw" : "clear");
    save(name, rgba, sizeof(rgba));
}
static void capsets(GpuFixture *f, SkrVirtioGpuBackend backend) {
    uint8_t p[32];
    for (uint32_t i = 0; i < 2; ++i) {
        gpu_header(p, sizeof(p), 0x108, 0); gpu_put(p + 24, 4, i);
        assert(gpu_send(f, p, sizeof(p), 40) == 0x1102);
        uint32_t id = (uint32_t)gpu_get(f->ram + GPU_RESPONSE + 24, 4);
        uint32_t version = (uint32_t)gpu_get(f->ram + GPU_RESPONSE + 28, 4);
        uint32_t size = (uint32_t)gpu_get(f->ram + GPU_RESPONSE + 32, 4);
        assert(size <= 0x1000 - 24);
        gpu_header(p, sizeof(p), 0x109, 0); gpu_put(p + 24, 4, id); gpu_put(p + 28, 4, version);
        assert(gpu_send(f, p, sizeof(p), size + 24) == 0x1103);
        uint8_t direct[0x1000];
        assert(backend.capset(backend.context, id, version, direct, size) == SKR_VIRTIO_GPU_OK);
        assert(!memcmp(direct, f->ram + GPU_RESPONSE + 24, size));
        char name[64]; snprintf(name, sizeof(name), "virtio-capset-%u-v%u.bin", id, version);
        save(name, direct, size);
        printf("{\"event\":\"virtio_capset\",\"id\":%u,\"version\":%u,\"size\":%u,\"matches_renderer\":true}\n",
               id, version, size);
    }
}
static void partial_2d(GpuFixture *f) {
    uint8_t p[56], expected[128] = {0};
    gpu_header(p, 40, 0x101, 0); gpu_put(p + 24, 4, 3); gpu_put(p + 28, 4, 67);
    gpu_put(p + 32, 4, 8); gpu_put(p + 36, 4, 4);
    assert(gpu_send(f, p, 40, 24) == 0x1100);
    uint8_t *backing = f->ram + 0x1e000; memset(backing, 0, 128);
    assert(gpu_attach(f, 3, GPU_RAM + 0x1e000, 128) == 0x1100);
    gpu_header(p, 56, 0x105, 0); gpu_put(p + 32, 4, 8); gpu_put(p + 36, 4, 4);
    gpu_put(p + 48, 4, 3); assert(gpu_send(f, p, 56, 24) == 0x1100);
    memset(backing, 0xaa, 128);
    for (unsigned y = 1; y < 3; ++y) for (unsigned x = 2; x < 5; ++x) {
        unsigned offset = (y * 8 + x) * 4;
        expected[offset] = backing[offset] = (uint8_t)(x * 19);
        expected[offset + 1] = backing[offset + 1] = (uint8_t)(y * 47);
        expected[offset + 2] = backing[offset + 2] = 9;
        expected[offset + 3] = backing[offset + 3] = 255;
    }
    gpu_put(p + 24, 4, 2); gpu_put(p + 28, 4, 1); gpu_put(p + 32, 4, 3); gpu_put(p + 36, 4, 2);
    gpu_put(p + 40, 8, 40); assert(gpu_send(f, p, 56, 24) == 0x1100);
    assert(gpu_transfer(f, 0x206, 0, 3, 8, 4, 0) == 0x1100);
    assert(!memcmp(backing, expected, sizeof(expected)));
    save("virtio-partial-2d.rgba", backing, 128);
    assert(gpu_resource_command(f, 0x102, 0, 3) == 0x1100);
    puts("{\"event\":\"partial_2d_stride\",\"pass\":true}");
}
static void run(GpuFixture *f, SkrVirtioGpuBackend backend) {
    capsets(f, backend); gpu_create_context(f, 1);
    gpu_create_resource(f, 1, 2, 67, 10, 64, 64);
    gpu_create_resource(f, 2, 0, 64, 16, 96, 1);
    assert(gpu_resource_command(f, 0x202, 1, 1) == 0x1100);
    assert(gpu_resource_command(f, 0x202, 1, 2) == 0x1100);
    uint8_t p[64]; gpu_header(p, 64, 0x106, 0); gpu_put(p + 24, 4, 1); gpu_put(p + 28, 4, 2);
    gpu_put(p + 32, 8, GPU_RAM + GPU_BACKING); gpu_put(p + 40, 4, 8192);
    gpu_put(p + 48, 8, GPU_RAM + GPU_BACKING + 0x8000); gpu_put(p + 56, 4, 8192);
    assert(gpu_send(f, p, 64, 24) == 0x1100);
    command(f, virgl_commands_0, sizeof(virgl_commands_0) / 4, 0); pixels(f, 0, 0, 0);
    command(f, virgl_commands_1, sizeof(virgl_commands_1) / 4, 1); pixels(f, 0, 1, 0);
    command(f, virgl_commands_2, sizeof(virgl_commands_2) / 4, 2); pixels(f, 1, 0, 1);
    command(f, virgl_commands_3, sizeof(virgl_commands_3) / 4, 3); pixels(f, 1, 1, 1);
    partial_2d(f);
    for (uint32_t id = 1; id <= 2; ++id) {
        assert(gpu_resource_command(f, 0x203, 1, id) == 0x1100);
        assert(gpu_resource_command(f, 0x102, 0, id) == 0x1100);
    }
    gpu_header(p, 24, 0x201, 1); assert(gpu_send(f, p, 24, 24) == 0x1100);
}
static void timeout_handler(int sig) {
    (void)sig; static const char message[] = "virtio-gpu virgl smoke timed out\n";
    ssize_t ignored = write(2, message, sizeof(message) - 1);
    (void)ignored;
    _exit(124);
}
int main(int argc, char **argv) {
    int software_test = 0; unsigned device = 0;
    struct backend egl = {.display = EGL_NO_DISPLAY, .surface = EGL_NO_SURFACE,
                          .anchor = EGL_NO_CONTEXT, .share = EGL_NO_CONTEXT};
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--software-test")) software_test = 1;
        else if (!strcmp(argv[i], "--gles")) egl.gles = 1;
        else if (!strcmp(argv[i], "--output") && i + 1 < argc) output = argv[++i];
        else { fprintf(stderr, "usage: %s [--gles] [--software-test] [--output NEW_DIRECTORY]\n", argv[0]); return 2; }
    }
    setvbuf(stdout, NULL, _IOLBF, 0); signal(SIGALRM, timeout_handler); alarm(60);
    if (output && mkdir(output, 0700)) { perror("output directory"); return 2; }
    SkrVirglAdapter adapter; SkrVirtioGpuBackend backend;
    assert(skr_virgl_adapter_init(&adapter, 5000, &backend)); egl.adapter = &adapter;
    int initialized = 0, success = 0; GpuFixture *f = NULL;
    if (!init_egl(&egl, device, software_test ? "Mesa" : "NVIDIA", software_test)) goto cleanup;
    struct virgl_renderer_callbacks callbacks = {.version = 4, .write_fence = write_fence,
        .create_gl_context = create_gl_context, .destroy_gl_context = destroy_gl_context,
        .make_current = make_current};
    int rc = virgl_renderer_init(&egl, egl.gles ? VIRGL_RENDERER_USE_GLES : 0, &callbacks);
    if (rc) { fail("virgl_renderer_init", rc); goto cleanup; }
    initialized = 1; f = calloc(1, sizeof(*f)); assert(f);
    gpu_fixture_init(f, backend, skr_virtio_gpu_default_limits()); run(f, backend);
    printf("{\"event\":\"transport_stats\",\"commands\":%" PRIu64 ",\"fence_waits\":%" PRIu64
           ",\"copied_from_guest\":%" PRIu64 ",\"copied_to_guest\":%" PRIu64 "}\n",
           f->gpu.stats.commands, f->gpu.stats.fence_waits,
           f->gpu.stats.copied_from_guest, f->gpu.stats.copied_to_guest);
    success = !f->gpu.failed && !egl.callback_error;
cleanup:
    if (f) { skr_virtio_gpu_cleanup(&f->gpu); free(f); }
    if (initialized) virgl_renderer_cleanup(&egl);
    if (egl.display != EGL_NO_DISPLAY) {
        eglMakeCurrent(egl.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (egl.anchor != EGL_NO_CONTEXT) eglDestroyContext(egl.display, egl.anchor);
        if (egl.surface != EGL_NO_SURFACE) eglDestroySurface(egl.display, egl.surface);
        eglTerminate(egl.display);
    }
    success = success && !egl.callback_error && egl.contexts_created == egl.contexts_destroyed;
    printf("{\"event\":\"final\",\"pass\":%s,\"scope\":\"virtio_gpu_transport_harness\","
           "\"software_test\":%s,\"hardware_candidate\":%s,\"guest_os\":false,"
           "\"presentation\":false,\"contexts_created\":%u,\"contexts_destroyed\":%u}\n",
           success ? "true" : "false", software_test ? "true" : "false",
           success && !software_test && !egl.software ? "true" : "false",
           egl.contexts_created, egl.contexts_destroyed);
    return success ? 0 : 1;
}
