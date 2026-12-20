/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Use a 63-byte test cap or the 32 MiB profile. LP64 test fixture. */
#ifndef SKR_VIRTIO_GPU_SG_LIMIT_BYTES
#error enable the SG profile
#endif
#define main ordinary_gpu_contract
#include "virtio_gpu_regression.c"
#undef main

static size_t refuse_sg, refuse_shadow;
static unsigned sg_allocations;
static void *quota_calloc(size_t count, size_t size) {
    if (size == 16 && count <= 4) {
        ++sg_allocations;
        if (count == refuse_sg) { refuse_sg = 0; return NULL; }
    }
    return calloc(count, size);
}
static void *quota_malloc(size_t size) {
    if (size == refuse_shadow) { refuse_shadow = 0; return NULL; }
    return malloc(size);
}
#define malloc quota_malloc
#define calloc quota_calloc
#define attach endpoint_attach
#include "../source/virtio_gpu.c"
#undef attach
#undef calloc
#undef malloc

_Static_assert(sizeof(BackingEntry) == 16, "test requires LP64 SG layout");
static void create_four(GpuFixture *f) {
    for (unsigned id = 1; id <= 4; ++id) gpu_create_resource(f, id, 0, 64, 16, 16384, 1);
}
static uint32_t offer(GpuFixture *f, unsigned id, unsigned first, unsigned count, int overlap_entries) {
    uint8_t cmd[112];
    assert(count <= 5 && first + count <= 16);
    gpu_header(cmd, sizeof(cmd), ATTACH_BACKING, 0);
    gpu_put(cmd + 4, 4, FENCE);
    const uint64_t fence = UINT64_C(0x1234567887654321);
    gpu_put(cmd + 8, 8, fence);
    gpu_put(cmd + 24, 4, id);
    gpu_put(cmd + 28, 4, count);
    for (unsigned i = 0; i < count; ++i) {
        unsigned page = first + (overlap_entries ? 0 : i);
        gpu_put(cmd + 32 + 16 * i, 8, GPU_RAM + GPU_BACKING + 4096 * page);
        gpu_put(cmd + 40 + 16 * i, 4, 4096);
    }
    gpu_prepare(f, 0, cmd, 32 + 16 * count, HEADER);
    assert(gpu_complete(f, 0) == HEADER);
    assert(gpu_get(f->ram + GPU_RESPONSE + 4, 4) == FENCE);
    assert(gpu_get(f->ram + GPU_RESPONSE + 8, 8) == fence);
    assert(skr_virtio_mmio_poll(&f->transport) == 0);
    return gpu_get(f->ram + GPU_RESPONSE, 4);
}
static void usage(GpuFixture *f, unsigned entries, unsigned refusals) {
    const GpuState *state = f->gpu.state;
    const unsigned cap = SKR_VIRTIO_GPU_SG_LIMIT_BYTES / sizeof(BackingEntry);
    assert(sg_fits(&f->gpu, cap - entries));
    assert(!sg_fits(&f->gpu, cap - entries + 1));
    assert(state->backing_size == entries * 4096u);
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    SkrVirtioGpuBackingStats s;
    assert(skr_virtio_gpu_backing_stats(&f->gpu, &s));
    assert(s.sg_limit_bytes == SKR_VIRTIO_GPU_SG_LIMIT_BYTES);
    assert(s.rejected[SKR_GPU_BACKING_SG_LIMIT] == refusals);
    assert(s.sg_bytes == entries * sizeof(BackingEntry) && s.peak_sg_bytes <= s.sg_limit_bytes);
    assert(s.shadow_bytes == state->backing_size && !s.overflow);
#else
    (void)refusals;
#endif
}

#if SKR_VIRTIO_GPU_SG_LIMIT_BYTES == 63
static SkrVirtioGpuResult fail_attach(void *p, uint32_t id, uint8_t *b, size_t n) {
    assert(attach(p, id, b, n) == SKR_VIRTIO_GPU_OK);
    return SKR_VIRTIO_GPU_OUT_OF_MEMORY;
}
static void tiny(void) {
    Mock m = {0}, other = {0};
    GpuFixture *f = setup(&m), *separate = setup(&other);
    create_four(f);
    create_four(separate);
    unsigned before = sg_allocations, finishes = m.finishes;
    assert(offer(f, 1, 0, 5, 0) == ERR_PARAMETER); /* per-resource entry cap */
    assert(offer(f, 1, 0, 4, 0) == ERR_MEMORY); /* single list larger than aggregate */
    assert(!m.attaches && sg_allocations == before && finishes == m.finishes && !f->gpu.failed);
    usage(f, 0, 1);
    refuse_sg = 3;
    assert(offer(f, 1, 0, 3, 0) == ERR_MEMORY && !refuse_sg);
    refuse_shadow = 3 * 4096;
    assert(offer(f, 1, 0, 3, 0) == ERR_MEMORY && !refuse_shadow);
    assert(offer(f, 1, 0, 3, 1) == ERR_PARAMETER);
    usage(f, 0, 1);
    assert(offer(f, 1, 0, 2, 0) == OK_NODATA);
    assert(offer(f, 2, 2, 1, 0) == OK_NODATA);
    usage(f, 3, 1);
    const uint64_t copied_in = f->gpu.stats.copied_from_guest, copied_out = f->gpu.stats.copied_to_guest;
    before = sg_allocations;
    finishes = m.finishes;
    assert(offer(f, 3, 3, 1, 0) == ERR_MEMORY);
    assert(offer(f, 1, 3, 1, 0) == ERR_PARAMETER); /* duplicate keeps precedence */
    assert(offer(f, 9, 3, 1, 0) == ERR_RESOURCE);
    assert(copied_in == f->gpu.stats.copied_from_guest && copied_out == f->gpu.stats.copied_to_guest);
    assert(m.attaches == 2 && !f->gpu.failed && before == sg_allocations && finishes == m.finishes);
    usage(f, 3, 2);
    assert(offer(separate, 1, 0, 3, 0) == OK_NODATA);
    usage(separate, 3, 0);
    assert(gpu_resource_command(f, DETACH_BACKING, 0, 1) == OK_NODATA);
    usage(f, 1, 2);
    assert(offer(f, 3, 3, 2, 0) == OK_NODATA);
    assert(gpu_resource_command(f, UNREF, 0, 2) == OK_NODATA);
    assert(offer(f, 1, 1, 1, 0) == OK_NODATA);
    usage(f, 3, 2);
    for (unsigned i = 0; i < 4; ++i) {
        gpu_negotiate(f, 1);
        usage(f, 0, 2);
        create_four(f);
        f->gpu.backend.attach_backing = i == 0 ? fail_attach : attach;
        m.timeout = i == 1;
        uint32_t rc = offer(f, 1, 0, 3, 0);
        if (i < 2) assert(rc == (i ? ERR_UNSPEC : ERR_MEMORY));
        else {
            assert(rc == OK_NODATA);
            m.timeout = 1;
            assert(gpu_resource_command(f, i == 2 ? UNREF : DETACH_BACKING, 0, 1) == ERR_UNSPEC);
        }
        assert(f->gpu.failed && offer(f, 2, 4, 1, 0) == ERR_UNSPEC);
        usage(f, 3, 2);
    }
    gpu_negotiate(f, 1);
    usage(f, 0, 2);
    usage(separate, 3, 0);
#ifdef SKR_DIAGNOSTIC_GPU_BACKING
    GpuState *state = f->gpu.state;
    assert(state->backing.rejected[SKR_GPU_BACKING_ENTRY_LIMIT] == 1);
    state->backing.rejected[SKR_GPU_BACKING_SG_LIMIT] = UINT64_MAX;
    create_four(f);
    assert(offer(f, 1, 0, 4, 0) == ERR_MEMORY);
    assert(state->backing.rejected[SKR_GPU_BACKING_SG_LIMIT] == UINT64_MAX && state->backing.overflow);
    assert(state->backing.last_rejection == SKR_GPU_BACKING_SG_LIMIT);
#endif
    teardown(f);
    teardown(separate);
}
#elif SKR_VIRTIO_GPU_SG_LIMIT_BYTES == 33554432
static void full_boundary(void) {
    /* Exercise the real check with synthetic owner counts. No giant arrays or
     * quadratic validation of millions of entries. */
    SkrVirtioGpuLimits l = skr_virtio_gpu_default_limits();
    assert(l.resources == 1024 && l.backing_entries == 16384);
    assert(l.backing_bytes == 64u * 1024 * 1024 && l.total_backing_bytes == 256u * 1024 * 1024);
    Resource *records = calloc(l.resources, sizeof(*records));
    assert(records);
    GpuState state = {.resources = records};
    SkrVirtioGpu d = {.limits = l, .state = &state};
    for (unsigned i = 0; i < 127; ++i) records[i].entry_count = 16384;
    assert(sg_fits(&d, 16384) && !sg_fits(&d, UINT32_MAX));
    records[1023].entry_count = 16383;
    assert(sg_fits(&d, 1) && !sg_fits(&d, 2));
    records[1023].entry_count++;
    assert(!sg_fits(&d, 1));
    free(records);
    Mock m = {0};
    GpuFixture *f = setup(&m);
    create_four(f);
    assert(offer(f, 1, 0, 4, 0) == OK_NODATA);
    usage(f, 4, 0);
    teardown(f);
}
#else
#error select the 63-byte test cap or 33554432-byte profile
#endif
int main(void) {
    assert(!ordinary_gpu_contract());
#if SKR_VIRTIO_GPU_SG_LIMIT_BYTES == 63
    tiny();
    puts("SG limit: 63 bytes, 3 entries, independent devices, error lifecycle and fence echo PASS");
#else
    full_boundary();
    puts("SG limit: 32 MiB owner-count boundary and small 4 KiB scatter entries PASS");
#endif
    return 0;
}
