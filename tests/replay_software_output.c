/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Actual host Mesa textures -> existing presenter callbacks -> disk bytes.
 * No guest boot or physical presentation is represented by this control. */
#define _GNU_SOURCE 1
#include "../tools/linux/replay_host_output.h"
#include "../tools/virgl/egl_device.h"
#include "virtio_gpu_fixture.h"
#include <epoxy/egl.h>
#include <epoxy/gl.h>
#include <assert.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint8_t pattern[64 * 64 * 4];
static void fill(unsigned generation) {
    for (unsigned y = 0; y < 64; ++y) for (unsigned x = 0; x < 64; ++x) {
        uint8_t *p = pattern + (y * 64 + x) * 4;
        p[0] = (uint8_t)(x * 3 + generation); p[1] = (uint8_t)(y * 2 + generation);
        p[2] = (uint8_t)(x ^ y ^ generation); p[3] = 255;
    }
}
static void options(char *out, size_t size, const char *root, const char *name, unsigned saved) {
    int n = snprintf(out, size, "software-rgba:64x64:%u:%s/%s", saved, root, name);
    assert(n > 0 && (size_t)n < size);
}
static GLuint texture(unsigned generation) {
    GLuint name = 0; glGenTextures(1, &name); glBindTexture(GL_TEXTURE_2D, name);
    fill(generation); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, pattern);
    /* Deliberately non-identity sampled channels: framebuffer storage must not
     * be guessed/swizzled again by the receiver. */
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_BLUE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_RED);
    assert(glGetError() == GL_NO_ERROR); return name;
}
static void verify(const char *root, const char *name, const char *file,
                   SkrVirtioGpuRect crop, unsigned generation) {
    char path[700]; snprintf(path, sizeof(path), "%s/%s/%s", root, name, file);
    FILE *f = fopen(path, "rb"); assert(f); fill(generation);
    for (unsigned y = 0; y < crop.height; ++y) for (unsigned x = 0; x < crop.width; ++x) {
        uint8_t actual[4]; assert(fread(actual, 1, 4, f) == 4);
        assert(!memcmp(actual, pattern + ((y + crop.y) * 64 + x + crop.x) * 4, 4));
    }
    assert(fgetc(f) == EOF && !ferror(f)); assert(!fclose(f));
}
static void integer(GLenum what, GLint expected) {
    GLint actual = -1; glGetIntegerv(what, &actual); assert(actual == expected);
}
static void normal(const char *root) {
    char choice[600]; options(choice, sizeof(choice), root, "normal", 2);
    ReplayHostOutput output = {0}; assert(replay_host_output_open(&output, choice, stderr));
    assert(output.egl_display && output.presenter && output.presenter->num_scanouts == 1);
    const SkrVirglPresenter *sink = output.presenter;
    assert(sink->displays[0].width == 64 && sink->displays[0].height == 64);
    GLuint tex = texture(0), pbo = 0, read_fbo = 0;
    glGenBuffers(1, &pbo); glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
    glBufferData(GL_PIXEL_PACK_BUFFER, 32, NULL, GL_STREAM_READ);
    glPixelStorei(GL_PACK_ALIGNMENT, 8); glPixelStorei(GL_PACK_ROW_LENGTH, 97);
    glPixelStorei(GL_PACK_SKIP_ROWS, 5); glPixelStorei(GL_PACK_SKIP_PIXELS, 7);
    glGenFramebuffers(1, &read_fbo); glBindFramebuffer(GL_READ_FRAMEBUFFER, read_fbo);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    assert(glGetError() == GL_NO_ERROR);
    SkrVirglTexture image = {1, tex, 2, 67, 64, 64, 1};
    SkrVirtioGpuRect crop = {8, 4, 32, 24}, damage = {9, 8, 2, 3};
    assert(sink->set_scanout(sink->context, 0, &image, crop) == SKR_VIRTIO_GPU_OK);
    integer(GL_READ_FRAMEBUFFER_BINDING, (GLint)read_fbo); integer(GL_PIXEL_PACK_BUFFER_BINDING, (GLint)pbo);
    integer(GL_PACK_ALIGNMENT, 8); integer(GL_PACK_ROW_LENGTH, 97);
    integer(GL_PACK_SKIP_ROWS, 5); integer(GL_PACK_SKIP_PIXELS, 7);
    verify(root, "normal", "scanout-0000000001.rgba", (SkrVirtioGpuRect){8, 36, 32, 24}, 0);
    fill(1); glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, pattern);
    image.flags = 0;
    assert(sink->present(sink->context, 0, &image, crop, damage) == SKR_VIRTIO_GPU_OK);
    verify(root, "normal", "scanout-0000000002.rgba", crop, 1);
    fill(2); glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, pattern);
    assert(sink->present(sink->context, 0, &image, crop, damage) == SKR_VIRTIO_GPU_OK);
    verify(root, "normal", "scanout-latest.rgba", crop, 2);
    char missing[700]; snprintf(missing, sizeof(missing), "%s/normal/scanout-0000000003.rgba", root);
    assert(access(missing, F_OK));
    image.resource_id = 2;
    SkrVirtioGpuCursor c = {.scanout = 0, .resource_id = 2, .x = 20, .y = 30, .hot_x = 2, .hot_y = 3, .update = 1};
    assert(sink->cursor(sink->context, &c, &image) == SKR_VIRTIO_GPU_OK);
    verify(root, "normal", "cursor-0000000001.rgba", (SkrVirtioGpuRect){0, 0, 64, 64}, 2);
    c.update = 0; c.x = UINT32_MAX; c.y = 0;
    assert(sink->cursor(sink->context, &c, &image) == SKR_VIRTIO_GPU_OK);
    c.update = 1; c.resource_id = 0;
    assert(sink->cursor(sink->context, &c, NULL) == SKR_VIRTIO_GPU_OK);
    assert(sink->release(sink->context, 2) == SKR_VIRTIO_GPU_OK);
    assert(sink->set_scanout(sink->context, 0, NULL, (SkrVirtioGpuRect){0}) == SKR_VIRTIO_GPU_OK);
    assert(sink->release(sink->context, 1) == SKR_VIRTIO_GPU_OK);
    sink->reset(sink->context);
    integer(GL_READ_FRAMEBUFFER_BINDING, (GLint)read_fbo); integer(GL_PIXEL_PACK_BUFFER_BINDING, (GLint)pbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0); glDeleteFramebuffers(1, &read_fbo);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0); glDeleteBuffers(1, &pbo); glDeleteTextures(1, &tex);
    assert(glGetError() == GL_NO_ERROR);
    assert(replay_host_output_close(&output));
    assert(!output.state && !output.egl_display && !output.presenter && replay_host_output_close(&output));
    /* Existing capture data must not be reused or overwritten. */
    assert(!replay_host_output_open(&output, choice, stderr)); assert(replay_host_output_close(&output));
    verify(root, "normal", "scanout-0000000001.rgba", (SkrVirtioGpuRect){8, 36, 32, 24}, 0);
}
static void write_failure(const char *root) {
    char choice[600]; options(choice, sizeof(choice), root, "write-failure", 0);
    ReplayHostOutput output = {0}; assert(replay_host_output_open(&output, choice, stderr));
    GLuint tex = texture(0); SkrVirglTexture image = {1, tex, 2, 67, 64, 64, 0};
    const SkrVirglPresenter *sink = output.presenter;
    char path[700]; snprintf(path, sizeof(path), "%s/write-failure/scanout-latest.rgba.partial", root);
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600); assert(fd >= 0);
    assert(write(fd, "preserve", 8) == 8 && !close(fd));
    assert(sink->set_scanout(sink->context, 0, &image, (SkrVirtioGpuRect){0, 0, 64, 64}) == SKR_VIRTIO_GPU_ERROR);
    assert(sink->set_scanout(sink->context, 0, &image, (SkrVirtioGpuRect){0, 0, 64, 64}) == SKR_VIRTIO_GPU_ERROR);
    sink->reset(sink->context); glDeleteTextures(1, &tex);
    assert(!replay_host_output_close(&output) && replay_host_output_close(&output));
    fd = open(path, O_RDONLY); assert(fd >= 0); char bytes[9] = {0};
    assert(read(fd, bytes, sizeof(bytes)) == 8 && !strcmp(bytes, "preserve") && !close(fd));
}
static void bounds_failure(const char *root) {
    char choice[600]; options(choice, sizeof(choice), root, "bounds-failure", 0);
    ReplayHostOutput output = {0}; assert(replay_host_output_open(&output, choice, stderr));
    GLuint tex = texture(0); SkrVirglTexture image = {1, tex, 2, 67, 64, 64, 0};
    const SkrVirglPresenter *sink = output.presenter;
    assert(sink->set_scanout(sink->context, 0, &image, (SkrVirtioGpuRect){UINT32_MAX, 0, 2, 2}) == SKR_VIRTIO_GPU_ERROR);
    sink->reset(sink->context); glDeleteTextures(1, &tex);
    assert(!replay_host_output_close(&output));
}
static void virtio_pixels(const char *root) {
    char choice[600]; options(choice, sizeof(choice), root, "virtio", 4);
    ReplayHostOutput output = {0}; assert(replay_host_output_open(&output, choice, stderr));
    SkrVirglAdapter adapter; SkrVirtioGpuBackend backend; SkrEglDevice renderer = {0};
    assert(skr_virgl_adapter_init(&adapter, 5000, &backend));
    assert(skr_virgl_adapter_set_presenter(&adapter, &backend, output.presenter,
                                         skr_egl_device_resume, &renderer));
    assert(skr_egl_device_init_on_display(&renderer, &adapter, output.egl_display, 0, 1, stderr));
    struct virgl_renderer_callbacks callbacks = skr_egl_device_callbacks();
    assert(!virgl_renderer_init(&renderer, 0, &callbacks));
    GpuFixture *f = calloc(1, sizeof(*f)); assert(f);
    gpu_fixture_init(f, backend, skr_virtio_gpu_default_limits());
    assert(skr_virtio_gpu_set_display(&f->gpu, 0, (SkrVirtioGpuRect){0, 0, 64, 64}, 1));
    uint8_t p[56]; gpu_header(p, 24, 0x100, 0);
    assert(gpu_send(f, p, 24, 408) == 0x1101 && gpu_get(f->ram + GPU_RESPONSE + 40, 4) == 1);
    /* Actual upstream 2D resources, RGBA and BGRA, via ordinary split rings.
     * Top-origin upload reverses GL storage rows; the resource crop below
     * therefore requires GL y=64-4-24=36, with bytes retaining GL row order. */
    for (unsigned id = 1; id <= 2; ++id) {
        gpu_header(p, 40, 0x101, 0); gpu_put(p + 24, 4, id);
        gpu_put(p + 28, 4, id == 1 ? 67 : 1); gpu_put(p + 32, 4, 64); gpu_put(p + 36, 4, 64);
        assert(gpu_send(f, p, 40, 24) == 0x1100);
        fill(id);
        unsigned backing = GPU_BACKING + (id - 1) * 16384;
        for (unsigned i = 0; i < 4096; ++i) {
            uint8_t *dst = f->ram + backing + i * 4;
            memcpy(dst, pattern + i * 4, 4);
            if (id == 2) { uint8_t r = dst[0]; dst[0] = dst[2]; dst[2] = r; }
        }
        assert(gpu_attach(f, id, GPU_RAM + backing, 16384) == 0x1100);
        gpu_header(p, 56, 0x105, 0); gpu_put(p + 32, 4, 64); gpu_put(p + 36, 4, 64); gpu_put(p + 48, 4, id);
        assert(gpu_send(f, p, 56, 24) == 0x1100);
        gpu_header(p, 48, 0x103, 0); gpu_put(p + 24, 4, 8); gpu_put(p + 28, 4, 4);
        gpu_put(p + 32, 4, 32); gpu_put(p + 36, 4, 24); gpu_put(p + 44, 4, id);
        assert(gpu_send(f, p, 48, 24) == 0x1100);
        char path[700]; snprintf(path, sizeof(path), "%s/virtio/scanout-%010u.rgba", root, id);
        FILE *saved = fopen(path, "rb"); assert(saved);
        for (unsigned row = 0; row < 24; ++row) for (unsigned column = 0; column < 32; ++column) {
            uint8_t actual[4]; assert(fread(actual, 1, 4, saved) == 4);
            assert(!memcmp(actual, pattern + ((27 - row) * 64 + 8 + column) * 4, 4));
        }
        assert(fgetc(saved) == EOF && !ferror(saved) && !fclose(saved));
    }
    assert(gpu_resource_command(f, 0x102, 0, 1) == 0x1100);
    assert(gpu_resource_command(f, 0x102, 0, 2) == 0x1100);
    skr_virtio_gpu_cleanup(&f->gpu); virgl_renderer_cleanup(&renderer);
    assert(skr_egl_device_close(&renderer));
    assert(eglQueryString(output.egl_display, EGL_VERSION));
    assert(replay_host_output_close(&output)); free(f);
}
static void alarm_handler(int sig) { (void)sig; _exit(124); }
int main(int argc, char **argv) {
    assert(argc == 2 && argv[1][0] == '/');
    signal(SIGALRM, alarm_handler); alarm(45);
    const char *invalid[] = {"", "native:/tmp/unused", "software-rgba:0x64:1:/tmp/unused",
        "software-rgba:4097x1:1:/tmp/unused", "software-rgba:64x64:257:/tmp/unused",
        "software-rgba:4096x4096:9:/tmp/unused", "software-rgba:64x64:1:relative",
        "software-rgba:64x64:1:/", "software-rgba:-64x64:1:/tmp/unused"};
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        ReplayHostOutput out = {0}; assert(!replay_host_output_open(&out, invalid[i], stderr));
        assert(!out.state && replay_host_output_close(&out));
    }
    normal(argv[1]); write_failure(argv[1]); bounds_failure(argv[1]); virtio_pixels(argv[1]);
    puts("Software output actual textures: crop pixels, pack isolation, unchanged flags, bounded archive/latest, cursor/lifetime, fail-closed I/O and bounds PASS");
    return 0;
}
