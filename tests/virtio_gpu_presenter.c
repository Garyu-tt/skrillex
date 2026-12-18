/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Actual upstream VirGL resources, borrowed EGL ownership and standard MMIO.
 * The spy sink reads real textures, then switches to the owner's OTHER API.
 * It is an explicit software control, not a physical presentation claim. */
#define _GNU_SOURCE 1
#include "../tools/linux/replay_gpu.h"
#include "../tools/virgl/egl_device.h"
#include "virtio_gpu_fixture.h"
#include <epoxy/gl.h>
#include <signal.h>
#include <unistd.h>

typedef struct Spy {
    SkrEglDevice *owner;
    int renderer_gles, fail_present, fail_release;
    unsigned sets, presents, cursors, releases, resets, switches, live_at_reset;
    uint32_t bound[2], cursor_id[2];
    SkrVirglTexture images[2];
    SkrVirtioGpuRect source[2], damage[2];
    SkrVirtioGpuCursor last_cursor;
    unsigned alive[8];
    unsigned swizzle_seen[8];
} Spy;
typedef struct Fixture {
    SkrMachine machine;
    SkrX64Pic8259 pic;
    ReplayGpu gpu;
    uint8_t ram[GPU_RAM_SIZE];
    uint16_t published[2];
    Spy *spy;
} Fixture;

static void callback_entry(Spy *s) {
    assert(eglQueryAPI() == (s->renderer_gles ? EGL_OPENGL_ES_API : EGL_OPENGL_API));
    assert(eglGetCurrentDisplay() == s->owner->display);
    assert(eglGetCurrentContext() != EGL_NO_CONTEXT && eglGetCurrentContext() != s->owner->anchor);
}
static void switch_owner(Spy *s) {
    assert(eglBindAPI(s->owner->gles ? EGL_OPENGL_ES_API : EGL_OPENGL_API));
    assert(eglMakeCurrent(s->owner->display, s->owner->surface, s->owner->surface, s->owner->anchor));
    ++s->switches;
}
static void real_texture(Spy *s, const SkrVirglTexture *image) {
    assert(image && image->resource_id < 8 && s->alive[image->resource_id]);
    assert(image->width == 64 && image->height == 64 && image->target == 2);
    struct virgl_renderer_resource_info actual = {0};
    assert(!virgl_renderer_resource_get_info((int)image->resource_id, &actual));
    assert(image->texture_id == actual.tex_id && image->format == actual.virgl_format &&
        image->flags == actual.flags && glIsTexture(image->texture_id));
    GLint old_texture = 0, swizzle[4] = {0};
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &old_texture); glBindTexture(GL_TEXTURE_2D, image->texture_id);
    for (unsigned i = 0; i < 4; ++i) glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R + i, &swizzle[i]);
    glBindTexture(GL_TEXTURE_2D, (GLuint)old_texture);
    if (!s->swizzle_seen[image->resource_id]++)
        printf("{\"event\":\"actual_texture_state\",\"api\":\"%s\",\"resource\":%u,\"format\":%u,"
            "\"flags\":%u,\"swizzle\":[%d,%d,%d,%d]}\n", s->renderer_gles ? "gles" : "gl",
            image->resource_id, image->format, image->flags, swizzle[0], swizzle[1], swizzle[2], swizzle[3]);
    GLint old_read = 0; GLuint framebuffer = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &old_read);
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image->texture_id, 0);
    assert(glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    uint8_t pixel[4] = {0}; glReadPixels(11, 7, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    const uint8_t expected[] = {64, 32, 16, 128};
    GLenum error = glGetError();
    if (memcmp(pixel, expected, sizeof(pixel)) || error != GL_NO_ERROR)
        fprintf(stderr, "texture-readback id=%u format=%u flags=%u rgba=%u,%u,%u,%u error=%u\n",
            image->resource_id, image->format, image->flags, pixel[0], pixel[1], pixel[2], pixel[3], error);
    assert(!memcmp(pixel, expected, sizeof(pixel)) && error == GL_NO_ERROR);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)old_read); glDeleteFramebuffers(1, &framebuffer);
}
static SkrVirtioGpuResult sink_scanout(void *context, uint32_t index,
    const SkrVirglTexture *image, SkrVirtioGpuRect source) {
    Spy *s = context; callback_entry(s); assert(index < 2); ++s->sets;
    if (image) { real_texture(s, image); s->images[index] = *image; }
    else assert(!source.x && !source.y && !source.width && !source.height);
    s->bound[index] = image ? image->resource_id : 0; s->source[index] = source;
    switch_owner(s); return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult sink_present(void *context, uint32_t index,
    const SkrVirglTexture *image, SkrVirtioGpuRect source, SkrVirtioGpuRect damage) {
    Spy *s = context; callback_entry(s); assert(index < 2 && s->bound[index] == image->resource_id);
    real_texture(s, image); ++s->presents;
    s->images[index] = *image; s->source[index] = source; s->damage[index] = damage;
    switch_owner(s); return s->fail_present ? SKR_VIRTIO_GPU_ERROR : SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult sink_cursor(void *context, const SkrVirtioGpuCursor *cursor,
    const SkrVirglTexture *image) {
    Spy *s = context; callback_entry(s); assert(cursor->scanout < 2); ++s->cursors;
    if (image) { real_texture(s, image); assert(image->format == 1); }
    s->cursor_id[cursor->scanout] = image ? image->resource_id : 0;
    assert(s->cursor_id[cursor->scanout] == cursor->resource_id);
    s->last_cursor = *cursor; switch_owner(s); return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult sink_release(void *context, uint32_t id) {
    Spy *s = context; callback_entry(s); assert(id < 8 && s->alive[id]);
    for (unsigned i = 0; i < 2; ++i) assert(s->bound[i] != id && s->cursor_id[i] != id);
    struct virgl_renderer_resource_info info = {0};
    assert(!virgl_renderer_resource_get_info((int)id, &info) && glIsTexture(info.tex_id));
    ++s->releases;
    if (!s->fail_release) s->alive[id] = 0;
    switch_owner(s); return s->fail_release ? SKR_VIRTIO_GPU_ERROR : SKR_VIRTIO_GPU_OK;
}
static void sink_reset(void *context) {
    Spy *s = context; callback_entry(s); ++s->resets;
    for (unsigned id = 1; id < 8; ++id) if (s->alive[id]) {
        struct virgl_renderer_resource_info info = {0};
        assert(!virgl_renderer_resource_get_info((int)id, &info));
        ++s->live_at_reset; s->alive[id] = 0;
    }
    memset(s->bound, 0, sizeof(s->bound)); memset(s->cursor_id, 0, sizeof(s->cursor_id));
    switch_owner(s);
}
static SkrVirglPresenter presenter(Spy *s) {
    return (SkrVirglPresenter){.context = s, .num_scanouts = 2,
        .displays = {{0, 0, 640, 480}, {640, 0, 800, 600}}, .set_scanout = sink_scanout,
        .present = sink_present, .cursor = sink_cursor, .release = sink_release, .reset = sink_reset};
}
static void reg(Fixture *f, unsigned offset, uint32_t value) {
    assert(skr_machine_write_le(&f->machine, REPLAY_GPU_BASE + offset, 4, value) == SKR_MACHINE_OK);
}
static uint32_t read_reg(Fixture *f, unsigned offset) {
    uint64_t value = 0;
    assert(skr_machine_read_le(&f->machine, REPLAY_GPU_BASE + offset, 4, &value) == SKR_MACHINE_OK);
    return (uint32_t)value;
}
static void address(Fixture *f, unsigned offset, uint64_t value) {
    reg(f, offset, (uint32_t)value); reg(f, offset + 4, (uint32_t)(value >> 32));
}
static void negotiate(Fixture *f) {
    reg(f, 0x70, 0); memset(f->published, 0, sizeof(f->published));
    reg(f, 0x70, 1); reg(f, 0x70, 3);
    reg(f, 0x24, 1); reg(f, 0x20, 1); reg(f, 0x24, 0); reg(f, 0x20, 1); reg(f, 0x70, 11);
    for (unsigned q = 0; q < 2; ++q) {
        reg(f, 0x30, q); reg(f, 0x38, 8);
        address(f, 0x80, GPU_RAM + q * 0x1000);
        address(f, 0x90, GPU_RAM + q * 0x1000 + 0x200);
        address(f, 0xa0, GPU_RAM + q * 0x1000 + 0x400);
        gpu_put(f->ram + q * 0x1000 + 0x202, 2, 0); reg(f, 0x44, 1);
    }
    reg(f, 0x70, 15); assert(read_reg(f, 0x70) == 15);
}
static void setup(Fixture *f, Spy *s) {
    memset(f, 0, sizeof(*f)); f->spy = s; skr_x64_pic8259_init(&f->pic);
    assert(skr_machine_map_ram(&f->machine, GPU_RAM, f->ram, sizeof(f->ram),
        SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    SkrVirglPresenter sink = presenter(s);
    ReplayGpuOptions options = {.log = stderr, .gles = s->renderer_gles, .software_test = 1,
        .presenter = &sink, .egl_display = s->owner->display};
    assert(replay_gpu_attach(&f->gpu, &f->machine, &f->pic, options));
    assert(read_reg(f, 8) == 16 && read_reg(f, 0x108) == 2 && read_reg(f, 0x10c) == 2);
    negotiate(f);
}
static uint32_t send(Fixture *f, unsigned queue, const uint8_t *command, unsigned size, unsigned response) {
    assert(queue < 2 && size <= 0x1000 && response <= 0x1000);
    memcpy(f->ram + GPU_COMMAND, command, size); memset(f->ram + GPU_RESPONSE, 0xa5, 0x1000);
    uint8_t *ring = f->ram + queue * 0x1000;
    gpu_put(ring, 8, GPU_RAM + GPU_COMMAND); gpu_put(ring + 8, 4, size);
    gpu_put(ring + 12, 2, response ? 1 : 0); gpu_put(ring + 14, 2, 1);
    gpu_put(ring + 16, 8, GPU_RAM + GPU_RESPONSE); gpu_put(ring + 24, 4, response);
    gpu_put(ring + 28, 4, 2);
    unsigned slot = f->published[queue] % 8;
    gpu_put(ring + 0x204 + slot * 2, 2, 0); gpu_put(ring + 0x202, 2, ++f->published[queue]);
    assert(replay_gpu_poll(&f->gpu));
    assert(gpu_get(ring + 0x402, 2) == f->published[queue]);
    if (!response) assert(gpu_get(ring + 0x408 + slot * 8, 4) == 0);
    assert(!(read_reg(f, 0x70) & SKR_VIRTIO_MMIO_NEEDS_RESET));
    reg(f, 0x64, 3); callback_entry(f->spy);
    return (uint32_t)gpu_get(f->ram + GPU_RESPONSE, 4);
}
static void rect_bytes(uint8_t *p, SkrVirtioGpuRect r) {
    gpu_put(p, 4, r.x); gpu_put(p + 4, 4, r.y);
    gpu_put(p + 8, 4, r.width); gpu_put(p + 12, 4, r.height);
}
static uint32_t scanout(Fixture *f, uint32_t index, uint32_t id, SkrVirtioGpuRect crop) {
    uint8_t p[48]; gpu_header(p, sizeof(p), 0x103, 0); rect_bytes(p + 24, crop);
    gpu_put(p + 40, 4, index); gpu_put(p + 44, 4, id); return send(f, 0, p, sizeof(p), 24);
}
static uint32_t flush(Fixture *f, uint32_t id, SkrVirtioGpuRect damage) {
    uint8_t p[48]; gpu_header(p, sizeof(p), 0x104, 0); rect_bytes(p + 24, damage);
    gpu_put(p + 40, 4, id); return send(f, 0, p, sizeof(p), 24);
}
static uint32_t unref(Fixture *f, uint32_t id) {
    uint8_t p[32]; gpu_header(p, sizeof(p), 0x102, 0); gpu_put(p + 24, 4, id);
    return send(f, 0, p, sizeof(p), 24);
}
static void create(Fixture *f, uint32_t id, int three_d, int bgra, unsigned backing) {
    uint8_t p[72]; gpu_header(p, sizeof(p), three_d ? 0x204 : 0x101, 0);
    if (three_d) {
        uint32_t fields[] = {id, 2, 67, 10, 64, 64, 1, 1, 0, 0, 0, 0};
        for (unsigned i = 0; i < 12; ++i) gpu_put(p + 24 + i * 4, 4, fields[i]);
    } else {
        gpu_put(p + 24, 4, id); gpu_put(p + 28, 4, bgra ? 1 : 67);
        gpu_put(p + 32, 4, 64); gpu_put(p + 36, 4, 64);
    }
    assert(send(f, 0, p, three_d ? 72 : 40, 24) == 0x1100); f->spy->alive[id] = 1;
    for (unsigned i = 0; i < 4096; ++i) {
        uint8_t *pixel = f->ram + backing + i * 4;
        pixel[0] = bgra ? 16 : 64; pixel[1] = 32; pixel[2] = bgra ? 64 : 16; pixel[3] = 128;
    }
    gpu_header(p, 48, 0x106, 0); gpu_put(p + 24, 4, id); gpu_put(p + 28, 4, 1);
    gpu_put(p + 32, 8, GPU_RAM + backing); gpu_put(p + 40, 4, 16384);
    assert(send(f, 0, p, 48, 24) == 0x1100);
    gpu_header(p, 56, 0x105, 0); gpu_put(p + 32, 4, 64); gpu_put(p + 36, 4, 64);
    gpu_put(p + 48, 4, id); assert(send(f, 0, p, 56, 24) == 0x1100);
}
static void cursor(Fixture *f, int update, uint32_t id, uint32_t x, uint32_t y,
    uint32_t hot_x, uint32_t hot_y) {
    uint8_t p[56]; gpu_header(p, sizeof(p), update ? 0x300 : 0x301, 0);
    gpu_put(p + 28, 4, x); gpu_put(p + 32, 4, y); gpu_put(p + 40, 4, id);
    gpu_put(p + 44, 4, hot_x); gpu_put(p + 48, 4, hot_y); (void)send(f, 1, p, sizeof(p), 0);
}
static void owner_still_live(SkrEglDevice *owner) {
    assert(eglQueryString(owner->display, EGL_VERSION));
    assert(eglBindAPI(owner->gles ? EGL_OPENGL_ES_API : EGL_OPENGL_API));
    assert(eglMakeCurrent(owner->display, owner->surface, owner->surface, owner->anchor));
    glClearColor(0, 1, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
    uint8_t pixel[4] = {0}; glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    const uint8_t expected[] = {0, 255, 0, 255};
    assert(!memcmp(pixel, expected, sizeof(pixel)) && glGetError() == GL_NO_ERROR);
}
static void run(int gles) {
    SkrVirglAdapter owner_adapter; SkrVirtioGpuBackend unused;
    assert(skr_virgl_adapter_init(&owner_adapter, 5000, &unused));
    SkrEglDevice owner = {0};
    assert(skr_egl_device_init(&owner, &owner_adapter, 0, !gles, 1, stderr));
    assert(owner.owns_display);
    Spy s = {.owner = &owner, .renderer_gles = gles};
    Fixture *f = calloc(1, sizeof(*f)); assert(f);
    SkrVirglPresenter partial = presenter(&s); partial.release = NULL;
    ReplayGpuOptions bad = {.log = stderr, .gles = gles, .software_test = 1,
        .presenter = &partial, .egl_display = owner.display};
    assert(!replay_gpu_attach(&f->gpu, &f->machine, &f->pic, bad));
    assert(!f->gpu.backend && !f->machine.region_count && !s.resets); owner_still_live(&owner);
    partial = presenter(&s); partial.displays[1].x = UINT32_MAX;
    assert(!replay_gpu_attach(&f->gpu, &f->machine, &f->pic, bad)); owner_still_live(&owner);
    partial = presenter(&s); bad.software_test = 0;
    assert(!replay_gpu_attach(&f->gpu, &f->machine, &f->pic, bad));
    assert(!f->gpu.backend && !f->machine.region_count); owner_still_live(&owner);
    bad.software_test = 1;
    setup(f, &s);
    uint8_t command[24]; gpu_header(command, sizeof(command), 0x100, 0);
    assert(send(f, 0, command, sizeof(command), 408) == 0x1101);
    assert(gpu_get(f->ram + GPU_RESPONSE + 32, 4) == 640 &&
        gpu_get(f->ram + GPU_RESPONSE + 40, 4) == 1 &&
        gpu_get(f->ram + GPU_RESPONSE + 48, 4) == 640 &&
        gpu_get(f->ram + GPU_RESPONSE + 56, 4) == 800 &&
        gpu_get(f->ram + GPU_RESPONSE + 64, 4) == 1);
    create(f, 1, 0, 0, 0x10000); create(f, 2, 1, 0, 0x14000); create(f, 3, 0, 1, 0x18000);
    SkrVirtioGpuRect a = {8, 4, 32, 24}, b = {2, 3, 48, 40}, damage = {12, 9, 5, 6};
    assert(scanout(f, 0, 1, a) == 0x1100 && scanout(f, 1, 1, b) == 0x1100);
    unsigned sets = s.sets;
    assert(scanout(f, 2, 1, a) == 0x1202 && scanout(f, 0, 1,
        (SkrVirtioGpuRect){UINT32_MAX, 0, 1, 1}) == 0x1205);
    assert(s.sets == sets && !f->gpu.device.failed);
    unsigned before = s.presents; assert(flush(f, 1, damage) == 0x1100 && s.presents == before + 2);
    assert(!memcmp(&s.source[0], &a, sizeof(a)) && !memcmp(&s.source[1], &b, sizeof(b)) &&
        !memcmp(&s.damage[1], &damage, sizeof(damage)) && s.images[0].flags == 1);
    before = s.presents; assert(flush(f, 2, damage) == 0x1100 && s.presents == before);
    assert(scanout(f, 0, 2, b) == 0x1100 && flush(f, 2, damage) == 0x1100);
    assert(s.presents == before + 1 && s.images[0].flags == 0 && s.bound[1] == 1);
    cursor(f, 1, 3, 17, 29, 4, 5);
    cursor(f, 0, UINT32_MAX, UINT32_MAX, 31, UINT32_MAX, UINT32_MAX);
    assert(!s.last_cursor.update && s.last_cursor.resource_id == 3 &&
        s.last_cursor.hot_x == 4 && s.last_cursor.hot_y == 5 && s.last_cursor.x == UINT32_MAX);
    assert(unref(f, 3) == 0x1100 && !s.cursor_id[0]);
    assert(unref(f, 1) == 0x1100 && !s.bound[1] && s.bound[0] == 2);
    assert(unref(f, 2) == 0x1100 && !s.bound[0] && s.releases == 3);
    create(f, 3, 0, 1, 0x18000); cursor(f, 1, 3, 17, 29, 4, 5);
    /* A callback that already used the texture fails: consume once, retain
     * resource and backing until reset, and never retry the callback. */
    create(f, 4, 0, 0, 0x1c000); assert(scanout(f, 0, 4, a) == 0x1100);
    s.fail_present = 1; before = s.presents;
    assert(flush(f, 4, damage) == 0x1200 && f->gpu.device.failed && s.presents == before + 1);
    assert(flush(f, 4, damage) == 0x1200 && s.presents == before + 1);
    assert(s.alive[4] && f->gpu.device.stats.backend_failures == 1);
    assert(replay_gpu_close(&f->gpu) && s.live_at_reset == 2 && !s.alive[4] && !s.cursor_id[0]);
    owner_still_live(&owner);
    /* Failed release is likewise terminal until synchronous reset; the sink
     * sees the resource before upstream destruction, including on failure. */
    s = (Spy){.owner = &owner, .renderer_gles = gles}; setup(f, &s);
    create(f, 1, 0, 0, 0x10000); assert(scanout(f, 0, 1, a) == 0x1100);
    s.fail_release = 1;
    assert(unref(f, 1) == 0x1200 && f->gpu.device.failed && s.releases == 1 && s.alive[1]);
    assert(unref(f, 1) == 0x1200 && s.releases == 1);
    assert(replay_gpu_close(&f->gpu) && s.live_at_reset == 1); owner_still_live(&owner);
    /* Upstream retains format tables across cleanup. Changing renderer API
     * in this process must be rejected before another renderer is attempted. */
    memset(f, 0, sizeof(*f)); partial = presenter(&s); bad.gles = !gles;
    assert(!replay_gpu_attach(&f->gpu, &f->machine, &f->pic, bad));
    assert(!f->gpu.backend && !f->machine.region_count); owner_still_live(&owner);
    free(f); assert(skr_egl_device_close(&owner));
    printf("{\"event\":\"presenter_contract\",\"api\":\"%s\",\"pass\":true,"
        "\"software_test\":true,\"guest_os\":false,\"physical_output\":false,"
        "\"checks\":[\"actual_texture_pixels\",\"two_scanouts\",\"crop_damage_orientation\","
        "\"cursor_resource_lifetime\",\"cross_api_restore\",\"consume_error_once\","
        "\"release_failure_pins_resource\",\"borrower_does_not_terminate_display\","
        "\"renderer_api_change_rejected\"]}\n", gles ? "gles" : "gl");
}
static void timeout_handler(int signal_number) {
    (void)signal_number; _exit(124);
}
int main(int argc, char **argv) {
    if ((argc != 2 && argc != 3) || strcmp(argv[1], "--software-test") ||
        (argc == 3 && strcmp(argv[2], "--gles"))) return 2;
    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGALRM, timeout_handler); alarm(60); run(argc == 3); return 0;
}
