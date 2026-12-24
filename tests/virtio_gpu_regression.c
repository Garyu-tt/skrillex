/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "virtio_gpu_fixture.h"
#include <stdio.h>

/* A contract double for negative/lifetime tests. Real rendering is tested by
 * the separate upstream-virgl smoke; this double makes no GPU claim. */
typedef struct Mock {
    GpuFixture *fixture;
    uint8_t *shadow[16];
    size_t sizes[16];
    uint8_t uploaded[16];
    unsigned creates, attaches, submits, finishes, resets, cursors, scanouts;
    unsigned capset_reads;
    uint32_t requested_version;
    int timeout, mutate_query, check_private, fail_create;
    uint8_t seen;
    int any_words;
} Mock;
static SkrVirtioGpuResult info(void *p, uint32_t i, SkrVirtioGpuCapset *c) {
    (void)p; assert(i < 3); *c = (SkrVirtioGpuCapset){i + 1, i + 1, 16}; return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult caps(void *p, uint32_t id, uint32_t v, uint8_t *b, size_t n) {
    Mock *m = p;
    assert(id && id <= 2 && v <= id && n == 16);
    ++m->capset_reads; m->requested_version = v;
    memset(b, (int)id, n); return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult ctx_create(void *p, uint32_t id, const char *name, uint32_t n) {
    (void)p; assert(id && n == 7 && !memcmp(name, "fixture", 7)); return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult ctx_destroy(void *p, uint32_t id) {
    (void)p; assert(id); return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult ctx_resource(void *p, uint32_t ctx, uint32_t id, int attach) {
    (void)p; (void)attach; assert(ctx && id); return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult create(void *p, const SkrVirtioGpuResourceCreate *c) {
    Mock *m = p; assert(c->id < 16); ++m->creates;
    return m->fail_create ? SKR_VIRTIO_GPU_ERROR : SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult detach(void *p, uint32_t id) {
    Mock *m = p; assert(id < 16); m->shadow[id] = NULL; m->sizes[id] = 0; return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult attach(void *p, uint32_t id, uint8_t *b, size_t n) {
    Mock *m = p; assert(id < 16 && !m->shadow[id]);
    assert((uintptr_t)b < (uintptr_t)m->fixture->ram ||
           (uintptr_t)b >= (uintptr_t)m->fixture->ram + GPU_RAM_SIZE);
    m->shadow[id] = b; m->sizes[id] = n; ++m->attaches; return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult transfer(void *p, const SkrVirtioGpuTransfer *t, int from) {
    Mock *m = p; assert(t->resource_id < 16 && m->shadow[t->resource_id]);
    if (from) memset(m->shadow[t->resource_id] + t->offset, 0x7c, 16);
    else memcpy(m->uploaded, m->shadow[t->resource_id] + t->offset, 16);
    return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult submit(void *p, uint32_t ctx, const uint32_t *words, size_t n) {
    Mock *m = p; assert(ctx && (m->any_words || (n == 1 && words[0] == UINT32_C(0x04030201))));
    assert(!((uintptr_t)words % 4)); ++m->submits;
    if (m->mutate_query) {
        assert(m->shadow[1]); m->seen = m->shadow[1][1]; m->shadow[1][0] = 0x52;
        if (m->shadow[2]) m->shadow[2][0] = 0x53;
    }
    return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult finish(void *p, uint32_t ctx) {
    Mock *m = p; (void)ctx; ++m->finishes;
    assert(m->fixture->ram[GPU_RESPONSE] == 0xa5);
    if (m->check_private) assert(m->fixture->ram[GPU_BACKING] == 0x19);
    return m->timeout ? SKR_VIRTIO_GPU_TIMEOUT : SKR_VIRTIO_GPU_OK;
}
static void reset_backend(void *p) {
    Mock *m = p;
    /* A reset may still access every retained allocation, including after a
     * timed-out submission. Sanitizers catch premature frees in the endpoint. */
    for (unsigned i = 0; i < 16; ++i)
        if (m->shadow[i]) { volatile uint8_t byte = m->shadow[i][m->sizes[i] - 1]; (void)byte; }
    memset(m->shadow, 0, sizeof(m->shadow)); memset(m->sizes, 0, sizeof(m->sizes));
    m->timeout = m->mutate_query = m->check_private = m->fail_create = 0; ++m->resets;
}
static SkrVirtioGpuResult scanout(void *p, uint32_t scan, uint32_t id, SkrVirtioGpuRect r) {
    Mock *m = p; (void)id; (void)r; assert(!scan); ++m->scanouts; return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult flush(void *p, uint32_t id, SkrVirtioGpuRect r) {
    (void)p; (void)r; assert(id); return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult cursor(void *p, const SkrVirtioGpuCursor *c) {
    Mock *m = p; assert(!c->scanout); ++m->cursors; return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuBackend backend(Mock *m) {
    return (SkrVirtioGpuBackend){.context = m, .num_capsets = 2,
        .capset_info = info, .capset = caps, .context_create = ctx_create,
        .context_destroy = ctx_destroy, .context_resource = ctx_resource,
        .resource_create = create, .resource_unref = detach, .attach_backing = attach,
        .detach_backing = detach, .transfer = transfer, .submit = submit,
        .finish = finish, .reset = reset_backend, .scanout = scanout,
        .flush = flush, .cursor = cursor};
}
static GpuFixture *setup(Mock *m) {
    GpuFixture *f = malloc(sizeof(*f)); assert(f); m->fixture = f;
    SkrVirtioGpuLimits l = skr_virtio_gpu_default_limits(); l.resources = 8; l.contexts = 4;
    l.backing_entries = 4; l.backing_bytes = 32768; l.total_backing_bytes = 65536;
    gpu_fixture_init(f, backend(m), l); return f;
}
static void teardown(GpuFixture *f) { skr_virtio_gpu_cleanup(&f->gpu); free(f); }
static void negotiation_and_caps(void) {
    Mock m = {0}; GpuFixture *f = setup(&m); uint8_t p[96];
    assert(gpu_mmio_read(f, 8) == 16);
    gpu_mmio(f, 0x14, 0); assert(gpu_mmio_read(f, 0x10) == 1);
    assert(gpu_mmio_read(f, 0x108) == 1 && gpu_mmio_read(f, 0x10c) == 2);
    gpu_header(p, 24, 0x100, 0); assert(gpu_send(f, p, 24, 408) == 0x1101);
    assert(gpu_get(f->ram + GPU_RESPONSE + 40, 4) == 0); /* disconnected */
    gpu_header(p, 32, 0x108, 0); gpu_put(p + 24, 4, 1);
    assert(gpu_send(f, p, 32, 40) == 0x1102);
    assert(gpu_get(f->ram + GPU_RESPONSE + 24, 4) == 2);
    gpu_put(p + 24, 4, 2); assert(gpu_send(f, p, 32, 40) == 0x1205);
    gpu_header(p, 32, 0x109, 0); gpu_put(p + 24, 4, 1); gpu_put(p + 28, 4, 1);
    assert(gpu_send(f, p, 32, 40) == 0x1103);
    for (unsigned i = 24; i < 40; ++i) assert(f->ram[GPU_RESPONSE + i] == 1);
    assert(gpu_send(f, p, 32, 24) == 0x1205);
    gpu_put(p + 28, 4, 2); assert(gpu_send(f, p, 32, 40) == 0x1205);
    gpu_negotiate(f, 0); gpu_header(p, 96, 0x200, 1); gpu_put(p + 24, 4, 7);
    assert(gpu_send(f, p, 96, 24) == 0x1200); assert(!m.creates);
    teardown(f); puts("virtio-gpu: standard negotiation, split header, actual-capset boundary PASS");
}
static void legacy_capset_versions(void) {
    Mock m = {0};
    GpuFixture *f = malloc(sizeof(*f)); assert(f); m.fixture = f;
    SkrVirtioGpuBackend b = backend(&m);
    b.num_capsets = 3; /* Also advertise a non-legacy ID as a negative control. */
    gpu_fixture_init(f, b, skr_virtio_gpu_default_limits());
    uint8_t cmd[32];
    gpu_header(cmd, sizeof(cmd), 0x109, 0);
    unsigned reads = 0;
    for (uint32_t id = 1; id <= 2; ++id) {
        gpu_put(cmd + 24, 4, id);
        for (uint32_t v = 0; v <= id; ++v) {
            gpu_put(cmd + 28, 4, v);
            gpu_prepare(f, 0, cmd, sizeof(cmd), 40);
            assert(gpu_complete(f, 0) == 40 && gpu_get(f->ram + GPU_RESPONSE, 4) == 0x1103);
            ++reads;
            assert(m.capset_reads == reads && m.requested_version == v);
            for (unsigned j = 24; j < 40; ++j) assert(f->ram[GPU_RESPONSE + j] == id);
        }
        gpu_put(cmd + 28, 4, id + 1);
        assert(gpu_send(f, cmd, sizeof(cmd), 40) == 0x1205);
        gpu_put(cmd + 28, 4, 0);
        assert(gpu_send(f, cmd, sizeof(cmd), 39) == 0x1205);
        assert(f->ram[GPU_RESPONSE + 24] == 0xa5 && m.capset_reads == reads);
    }
    gpu_put(cmd + 24, 4, 3);
    assert(gpu_send(f, cmd, sizeof(cmd), 40) == 0x1205 && m.capset_reads == reads);
    teardown(f); puts("virtio-gpu: legacy capset version zero and strict response bounds PASS");
}
static void backing_and_lifetime(void) {
    Mock m = {0}; GpuFixture *f = setup(&m); uint8_t p[96];
    gpu_create_context(f, 1); gpu_create_resource(f, 1, 0, 64, 16, 64, 1);
    assert(gpu_resource_command(f, 0x202, 1, 1) == 0x1100);
    assert(gpu_resource_command(f, 0x202, 1, 1) == 0x1205);
    memset(f->ram + GPU_BACKING, 0x19, 64);
    assert(gpu_attach(f, 1, GPU_RAM + GPU_BACKING, 64) == 0x1100);
    assert(gpu_attach(f, 1, GPU_RAM + GPU_BACKING, 64) == 0x1205);
    assert(gpu_transfer(f, 0x205, 1, 1, 16, 1, 0) == 0x1100);
    for (unsigned i = 0; i < 16; ++i) assert(m.uploaded[i] == 0x19);
    assert(gpu_transfer(f, 0x206, 1, 1, 16, 1, 8) == 0x1100);
    assert(f->ram[GPU_BACKING + 7] == 0x19 && f->ram[GPU_BACKING + 24] == 0x19);
    for (unsigned i = 8; i < 24; ++i) assert(f->ram[GPU_BACKING + i] == 0x7c);
    gpu_header(p, 36, 0x207, 1); gpu_put(p + 24, 4, 4); gpu_put(p + 32, 4, 0x04030201);
    gpu_put(p + 4, 4, 1); gpu_put(p + 8, 8, UINT64_C(0xfedcba9876543210));
    m.mutate_query = m.check_private = 1;
    assert(gpu_send(f, p, 36, 24) == 0x1100);
    assert(f->ram[GPU_BACKING] == 0x52 && gpu_get(f->ram + GPU_RESPONSE + 4, 4) == 1);
    assert(gpu_get(f->ram + GPU_RESPONSE + 8, 8) == UINT64_C(0xfedcba9876543210));
    assert(gpu_get(f->ram + GPU_RESPONSE + 16, 4) == 1);
    m.mutate_query = m.check_private = 0;
    assert(gpu_resource_command(f, 0x107, 0, 1) == 0x1100 && !m.shadow[1]);
    assert(gpu_transfer(f, 0x206, 1, 1, 16, 1, 0) == 0x1205);
    assert(gpu_resource_command(f, 0x102, 0, 1) == 0x1100);
    assert(gpu_resource_command(f, 0x102, 0, 1) == 0x1203);
    gpu_create_resource(f, 1, 0, 64, 16, 64, 1); /* ID reuse only after unref */
    gpu_header(p, 24, 0x201, 1); assert(gpu_send(f, p, 24, 24) == 0x1100);
    assert(gpu_resource_command(f, 0x202, 1, 1) == 0x1204);
    teardown(f); puts("virtio-gpu: resource lifetime, transfer, query shadow and 64-bit fence PASS");
}
static void submit_words(GpuFixture *f, const uint32_t *words, unsigned count) {
    uint8_t p[32 + 4 * 16]; assert(count <= 16);
    gpu_header(p, 32 + 4 * count, 0x207, 1); gpu_put(p + 24, 4, 4 * count);
    for (unsigned i = 0; i < count; ++i) gpu_put(p + 32 + 4 * i, 4, words[i]);
    assert(gpu_send(f, p, 32 + 4 * count, 24) == 0x1100);
}
/* Only a CUSTOM backing and one the stream names are exchanged with the guest. */
static void reachable_backing(void) {
    Mock m = {0}; GpuFixture *f = setup(&m);
    uint8_t *one = f->ram + GPU_BACKING, *two = f->ram + GPU_BACKING + 128;
    gpu_create_context(f, 1);
    gpu_create_resource(f, 1, 0, 64, 16, 64, 1);
    gpu_create_resource(f, 2, 0, 64, 1u << 17, 64, 1);
    assert(gpu_attach(f, 1, GPU_RAM + GPU_BACKING, 64) == 0x1100);
    assert(gpu_attach(f, 2, GPU_RAM + GPU_BACKING + 128, 64) == 0x1100);
    m.mutate_query = m.any_words = 1;
    static const struct { unsigned count; uint32_t words[16]; int reaches; } streams[] = {
        {1, {0}, 0},                                     /* NOP */
        {3, {7u | 2u << 16, 1, 1}, 0},                   /* CLEAR: not a handle */
        {14, {43u | 13u << 16, 1}, 1},                   /* TRANSFER3D */
        {13, {9u | 12u << 16, 1}, 1},                    /* INLINE_WRITE */
        {14, {17u | 13u << 16, 1, 0, 0, 0, 0, 9}, 1},    /* copy destination */
        {14, {17u | 13u << 16, 9, 0, 0, 0, 0, 1}, 1},    /* copy source */
        {15, {45u | 14u << 16, 1}, 1},                   /* copy transfer, first */
        {15, {[0] = 45u | 14u << 16, [1] = 9, [13] = 1}, 0}, /* source offset, not a handle */
        {15, {[0] = 45u | 14u << 16, [1] = 9, [12] = 1}, 1}, /* copy transfer, second */
        {3, {50u | 1u << 16, 1, 0}, 1},                  /* GET_MEMORY_INFO */
        {3, {63u | 2u << 16, 9, 1}, 1},                  /* RESOURCE_LAYOUT */
        {4, {0, 7u | 9u << 16}, 1},                      /* does not frame */
    };
    for (unsigned i = 0; i < sizeof(streams) / sizeof(streams[0]); ++i) {
        memset(one, 0x10, 64); memset(two, 0x20, 64); one[1] = (uint8_t)(0x80 + i);
        const uint64_t in = f->gpu.stats.copied_from_guest, out = f->gpu.stats.copied_to_guest;
        submit_words(f, streams[i].words, streams[i].count);
        const uint64_t bytes = streams[i].reaches ? 128 : 64;
        assert(f->gpu.stats.copied_from_guest - in == bytes);
        assert(f->gpu.stats.copied_to_guest - out == bytes);
        assert(one[0] == (streams[i].reaches ? 0x52 : 0x10) && two[0] == 0x53);
        assert(one[1] == (uint8_t)(0x80 + i));
        if (streams[i].reaches) assert(m.seen == (uint8_t)(0x80 + i));
    }
    teardown(f); puts("virtio-gpu: only reachable backing is exchanged around a submit PASS");
}
static void malformed_backing(void) {
    Mock m = {0}; GpuFixture *f = setup(&m); uint8_t p[72];
    gpu_create_resource(f, 1, 0, 64, 16, 64, 1);
    const uint64_t bad[] = {GPU_RAM, GPU_RAM + 0x200, GPU_RAM + 0x400,
        GPU_RAM + 0x1000, GPU_RAM + 0x1200, GPU_RAM + 0x1400, GPU_ALIAS,
        GPU_RAM + GPU_COMMAND, GPU_RAM + GPU_RESPONSE, GPU_MMIO,
        GPU_ALIAS + 0x2000, UINT64_MAX - 4, GPU_RAM + GPU_RAM_SIZE - 4};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
        assert(gpu_attach(f, 1, bad[i], 64) == 0x1205);
    assert(!m.attaches);
    gpu_header(p, 64, 0x106, 0); gpu_put(p + 24, 4, 1); gpu_put(p + 28, 4, 2);
    gpu_put(p + 32, 8, GPU_RAM + GPU_BACKING); gpu_put(p + 40, 4, 20000);
    gpu_put(p + 48, 8, GPU_RAM + GPU_BACKING + 20000); gpu_put(p + 56, 4, 20000);
    assert(gpu_send(f, p, 64, 24) == 0x1205); /* aggregate backing quota */
    gpu_header(p, 64, 0x106, 0); gpu_put(p + 24, 4, 1); gpu_put(p + 28, 4, 2);
    gpu_put(p + 32, 8, GPU_RAM + GPU_BACKING); gpu_put(p + 40, 4, 32);
    gpu_put(p + 48, 8, GPU_RAM + GPU_BACKING + 16); gpu_put(p + 56, 4, 32);
    assert(gpu_send(f, p, 64, 24) == 0x1205); /* overlapping entries */
    gpu_put(p + 48, 8, GPU_RAM + GPU_BACKING + 32);
    assert(gpu_send(f, p, 64, 24) == 0x1100 && m.sizes[1] == 64);
    gpu_create_resource(f, 2, 0, 64, 16, 64, 1);
    assert(gpu_attach(f, 2, GPU_RAM + GPU_BACKING, 64) == 0x1205);
    assert(gpu_transfer(f, 0x206, 0, 1, 16, 1, UINT64_MAX) == 0x1205);
    assert(gpu_transfer(f, 0x206, 0, 1, UINT32_MAX, 1, 0) == 0x1205);
    unsigned calls = m.finishes;
    gpu_header(p, 32, 0x102, 0); gpu_put(p + 24, 4, 2); p[28] = 1;
    assert(gpu_send(f, p, 32, 24) == 0x1205);
    p[28] = 0; p[20] = 1; assert(gpu_send(f, p, 32, 24) == 0x1205);
    p[20] = 0; p[4] = 2; assert(gpu_send(f, p, 32, 24) == 0x1205);
    assert(m.finishes == calls && !f->gpu.failed);
    teardown(f); puts("virtio-gpu: address wrap, rings, host aliases, permissions, SG overlap and padding PASS");
}
static void timeout_once(void) {
    Mock m = {0}; GpuFixture *f = setup(&m); uint8_t p[36];
    gpu_create_context(f, 1); gpu_create_resource(f, 1, 0, 64, 16, 64, 1);
    assert(gpu_attach(f, 1, GPU_RAM + GPU_BACKING, 64) == 0x1100);
    gpu_header(p, 36, 0x207, 1); gpu_put(p + 24, 4, 4); gpu_put(p + 32, 4, 0x04030201);
    gpu_put(p + 4, 4, 1); gpu_put(p + 8, 8, UINT64_C(0x123456789abcdef0));
    m.timeout = 1;
    assert(gpu_send(f, p, sizeof(p), 24) == 0x1200);
    assert(f->gpu.failed && f->gpu.last_backend_error == SKR_VIRTIO_GPU_TIMEOUT);
    assert(m.submits == 1 && m.shadow[1]);
    assert(gpu_get(f->ram + GPU_RESPONSE + 8, 8) == UINT64_C(0x123456789abcdef0));
    assert(gpu_send(f, p, sizeof(p), 24) == 0x1200 && m.submits == 1);
    assert(skr_virtio_mmio_poll(&f->transport) == 0 && m.submits == 1);
    unsigned resets = m.resets; gpu_negotiate(f, 1);
    assert(!f->gpu.failed && m.resets == resets + 1 && !m.shadow[1]);
    gpu_create_context(f, 1); gpu_create_resource(f, 1, 0, 64, 16, 64, 1);
    teardown(f); puts("virtio-gpu: timeout consumes once, quarantines, retains backing through reset PASS");
}
static void partial_backend_failure(void) {
    Mock m = {0}; GpuFixture *f = setup(&m); uint8_t p[72];
    gpu_header(p, sizeof(p), 0x204, 0);
    uint32_t fields[] = {1, 0, 64, 16, 64, 1, 1, 1, 0, 0, 0, 0};
    for (unsigned i = 0; i < 12; ++i) gpu_put(p + 24 + 4 * i, 4, fields[i]);
    m.fail_create = 1; unsigned finishes = m.finishes;
    assert(gpu_send(f, p, sizeof(p), 24) == 0x1200);
    assert(f->gpu.failed && m.creates == 1 && m.finishes == finishes);
    assert(gpu_send(f, p, sizeof(p), 24) == 0x1200 && m.creates == 1);
    gpu_negotiate(f, 1); gpu_create_resource(f, 1, 0, 64, 16, 64, 1);
    teardown(f); puts("virtio-gpu: failed backend creation consumes once and requires reset PASS");
}
static void display_cursor_and_descriptor_rejection(void) {
    Mock m = {0}; GpuFixture *f = setup(&m); uint8_t p[56];
    assert(skr_virtio_gpu_set_display(&f->gpu, 0, (SkrVirtioGpuRect){0, 0, 1280, 720}, 1));
    assert(gpu_mmio_read(f, 0x100) == 1 && (gpu_mmio_read(f, 0x60) & 2));
    gpu_mmio(f, 0x104, 1); assert(gpu_mmio_read(f, 0x100) == 0);
    gpu_header(p, 24, 0x100, 0); assert(gpu_send(f, p, 24, 408) == 0x1101);
    assert(gpu_get(f->ram + GPU_RESPONSE + 32, 4) == 1280);
    gpu_header(p, 56, 0x301, 0); gpu_put(p + 28, 4, 90); gpu_put(p + 32, 4, 70);
    gpu_prepare(f, 1, p, 56, 0); assert(gpu_complete(f, 1) == 0 && m.cursors == 1);
    gpu_header(p, 24, 0x100, 0); gpu_prepare(f, 0, p, 24, 408);
    /* Two writable fragments alias; no response or backend side effects. */
    gpu_descriptor(f, 0, 3, GPU_RAM + GPU_RESPONSE + 5, 397, 2, 0);
    uint64_t commands = f->gpu.stats.commands; unsigned finishes = m.finishes;
    gpu_mmio(f, 0x50, 0);
    assert(gpu_mmio_read(f, 0x70) & SKR_VIRTIO_MMIO_NEEDS_RESET);
    assert(f->gpu.stats.commands == commands && m.finishes == finishes);
    assert(f->ram[GPU_RESPONSE] == 0xa5);
    teardown(f); puts("virtio-gpu: config events, stock output-only cursor queue, descriptor rejection PASS");
}
#ifdef SKR_DIAGNOSTIC_GPU_SUBMITS
static SkrVirtioGpuResult probe_submit(void *p, uint32_t ctx, const uint32_t *words, size_t n) {
    Mock *m = p;
    assert(ctx == 1 && n <= 3);
    ++m->submits;
    return n && words[0] ? SKR_VIRTIO_GPU_ERROR : SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuSubmitStats counts(const GpuFixture *f, uint64_t completed,
                                     uint64_t nonempty, uint64_t bytes) {
    SkrVirtioGpuSubmitStats s;
    assert(skr_virtio_gpu_submit_stats(&f->gpu, &s));
    assert(!s.overflow && s.completed == completed && s.nonempty == nonempty &&
           s.payload_bytes == bytes);
    return s;
}
static void submit_statistics(void) {
    Mock m = {0}, other = {0};
    GpuFixture *f = setup(&m), *separate = setup(&other);
    f->gpu.backend.submit = probe_submit;
    uint64_t resets = counts(f, 0, 0, 0).resets;
    uint8_t p[44];
    gpu_header(p, sizeof(p), 0x207, 1);
    assert(gpu_send(f, p, 32, 24) == 0x1204); /* unknown context */
    gpu_create_context(f, 1);
    gpu_put(p + 24, 4, 3);
    assert(gpu_send(f, p, 35, 24) == 0x1205); /* not word aligned */
    gpu_put(p + 24, 4, 12);
    assert(gpu_send(f, p, 36, 24) == 0x1205); /* truncated payload */
    assert(!m.submits);
    counts(f, 0, 0, 0);
    assert(gpu_send(f, p, 44, 24) == 0x1100);
    gpu_put(p + 24, 4, 0);
    assert(gpu_send(f, p, 32, 24) == 0x1100); /* successful empty submit */
    gpu_put(p + 24, 4, 4);
    gpu_put(p + 4, 4, 1);
    assert(gpu_send(f, p, 36, 24) == 0x1100); /* fenced */
    counts(f, 3, 2, 16);
    m.timeout = 1;
    assert(gpu_send(f, p, 36, 24) == 0x1200); /* submitted, finish timeout */
    assert(gpu_send(f, p, 36, 24) == 0x1200 && m.submits == 4); /* quarantine */
    counts(f, 3, 2, 16);
    gpu_negotiate(f, 0);
    assert(gpu_send(f, p, 36, 24) == 0x1200); /* feature disabled */
    gpu_negotiate(f, 1);
    gpu_create_context(f, 1);
    assert(counts(f, 3, 2, 16).resets == resets + 2);
    assert(gpu_send(f, p, 36, 24) == 0x1100);
    p[32] = 1;
    assert(gpu_send(f, p, 36, 24) == 0x1200 && m.submits == 6); /* backend rejected */
    counts(f, 4, 3, 20);
    counts(separate, 0, 0, 0);
    SkrVirtioGpuSubmitStats s;
    assert(!skr_virtio_gpu_submit_stats(NULL, &s) && !skr_virtio_gpu_submit_stats(&f->gpu, NULL));
    skr_virtio_gpu_cleanup(&f->gpu);
    assert(!skr_virtio_gpu_submit_stats(&f->gpu, &s));
    free(f); teardown(separate);
    puts("virtio-gpu: successful SUBMIT_3D counts, bytes, reset, isolation and failure exclusion PASS");
}
#endif
int main(void) {
#ifdef SKR_DIAGNOSTIC_GPU_SUBMITS
    submit_statistics();
#endif
    negotiation_and_caps(); legacy_capset_versions(); backing_and_lifetime(); reachable_backing(); malformed_backing();
    timeout_once(); partial_backend_failure(); display_cursor_and_descriptor_rejection();
    puts("virtio-gpu regression: PASS (contract double; no physical/guest rendering claim)");
    return 0;
}
