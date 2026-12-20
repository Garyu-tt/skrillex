/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Build this TU with the MMIO, block, split and machine sources. Include the
 * real endpoint once to inject allocator failures and exercise checked maths. */
#ifndef SKR_DIAGNOSTIC_GPU_BACKING
#error enable SKR_DIAGNOSTIC_GPU_BACKING for this test
#endif
#define main existing_gpu_contract
#include "virtio_gpu_regression.c"
#undef main

static size_t refuse_malloc, refuse_calloc;
static void *test_malloc(size_t n) {
    if (refuse_malloc == n) { refuse_malloc = 0; return NULL; }
    return malloc(n);
}
static void *test_calloc(size_t count, size_t n) {
    if (refuse_calloc == count * n) { refuse_calloc = 0; return NULL; }
    return calloc(count, n);
}
#define malloc test_malloc
#define calloc test_calloc
#define attach endpoint_attach
#include "../source/virtio_gpu.c"
#undef attach
#undef calloc
#undef malloc

static const uint64_t base = GPU_RAM + GPU_BACKING;
static GpuFixture *small_fixture(Mock *m) {
    GpuFixture *f = malloc(sizeof(*f));
    assert(f);
    m->fixture = f;
    SkrVirtioGpuLimits l = skr_virtio_gpu_default_limits();
    l.resources = 4;
    l.backing_entries = 4;
    l.backing_bytes = 128;
    l.total_backing_bytes = 192;
    l.command_bytes = 96;
    gpu_fixture_init(f, backend(m), l);
    return f;
}
static void create_three(GpuFixture *f) {
    for (unsigned id = 1; id <= 3; ++id) gpu_create_resource(f, id, 0, 64, 16, 128, 1);
}
static SkrVirtioGpuBackingStats snapshot(GpuFixture *f, size_t shadow, size_t sg) {
    SkrVirtioGpuBackingStats s;
    assert(skr_virtio_gpu_backing_stats(&f->gpu, &s));
    assert(!s.overflow && s.shadow_bytes == shadow && s.sg_bytes == sg);
    assert(s.total_bytes == shadow + sg && s.peak_total_bytes >= s.total_bytes);
    assert(s.peak_requested_bytes >= s.peak_total_bytes && !s.rejected[SKR_GPU_BACKING_NONE]);
    uint64_t count = s.completed;
    for (unsigned i = 1; i < SKR_GPU_BACKING_REJECT_COUNT; ++i) count += s.rejected[i];
    assert(count == s.attempts);
    return s;
}
static void allocations_and_limits(void) {
    Mock m = {0}, other = {0};
    GpuFixture *f = small_fixture(&m), *separate = small_fixture(&other);
    create_three(f);
    const size_t entry = sizeof(BackingEntry);
    const uint64_t resets = snapshot(f, 0, 0).resets;
    refuse_calloc = HEADER + f->gpu.limits.capset_bytes;
    assert(gpu_attach(f, 1, base, 80) == ERR_MEMORY && !refuse_calloc);
    refuse_malloc = 48;
    assert(gpu_attach(f, 1, base, 80) == ERR_MEMORY && !refuse_malloc);
    refuse_calloc = entry;
    assert(gpu_attach(f, 1, base, 80) == ERR_MEMORY && !refuse_calloc);
    SkrVirtioGpuBackingStats s = snapshot(f, 0, 0);
    assert(s.peak_requested_bytes == entry && !s.peak_total_bytes);
    assert(s.rejected[SKR_GPU_BACKING_REQUEST_OOM] == 2 && s.rejected[SKR_GPU_BACKING_SG_OOM] == 1);
    refuse_malloc = 80;
    assert(gpu_attach(f, 1, base, 80) == ERR_MEMORY && !refuse_malloc);
    s = snapshot(f, 0, 0);
    assert(s.peak_requested_bytes == 80 + entry && s.peak_total_bytes == entry);
    assert(s.max_shadow_request == 80 && !s.peak_shadow_bytes && !s.quarantined && !m.attaches);
    assert(s.rejected[SKR_GPU_BACKING_SHADOW_OOM] == 1 && s.max_attach_bytes == 80);

    assert(gpu_attach(f, 1, base, 128) == OK_NODATA);
    uint8_t cmd[112];
    gpu_header(cmd, sizeof(cmd), ATTACH_BACKING, 0);
    gpu_put(cmd + 24, 4, 3);
    gpu_put(cmd + 28, 4, 5);
    assert(gpu_send(f, cmd, sizeof(cmd), 24) == ERR_PARAMETER);
    assert(gpu_send(f, cmd, 48, 24) == ERR_PARAMETER);
    gpu_put(cmd + 28, 4, 4);
    assert(gpu_send(f, cmd, 96, 24) == ERR_PARAMETER); /* temporary SG, invalid first entry */
    gpu_put(cmd + 32, 8, base + 1024);
    gpu_put(cmd + 40, 4, 129);
    for (unsigned i = 1; i < 4; ++i) gpu_put(cmd + 40 + i * 16, 4, UINT32_MAX);
    assert(gpu_send(f, cmd, 96, 24) == ERR_PARAMETER); /* complete declared length exceeds 32 bits */
    s = snapshot(f, 128, entry);
    assert(s.max_attach_bytes == 129 + UINT64_C(3) * UINT32_MAX && s.max_control_bytes == 112);
    assert(s.rejected[SKR_GPU_BACKING_COMMAND_LIMIT] == 1 && s.rejected[SKR_GPU_BACKING_ENTRY_LIMIT] == 1);
    assert(s.rejected[SKR_GPU_BACKING_INVALID] == 1 && s.rejected[SKR_GPU_BACKING_RESOURCE_LIMIT] == 1);
    assert(s.peak_sg_bytes == 5 * entry && s.peak_total_bytes == 128 + 5 * entry);
    assert(gpu_attach(f, 2, base + 128, 64) == OK_NODATA);
    assert(gpu_attach(f, 3, base + 192, 1) == ERR_MEMORY);
    s = snapshot(f, 192, 2 * entry);
    assert(s.last_rejection == SKR_GPU_BACKING_TOTAL_LIMIT && !s.quarantined && m.attaches == 2);
    assert(s.completed == 2 && s.peak_shadow_bytes == 192 && s.max_sg_request == 4 * entry);
    assert(s.max_shadow_request == 128 && s.peak_total_bytes == 192 + 3 * entry);
    assert(s.peak_total_bytes < s.peak_shadow_bytes + s.peak_sg_bytes);
    assert(gpu_resource_command(f, DETACH_BACKING, 0, 1) == OK_NODATA);
    snapshot(f, 64, entry);
    assert(gpu_resource_command(f, UNREF, 0, 2) == OK_NODATA);
    snapshot(f, 0, 0);
    gpu_negotiate(f, 1);
    SkrVirtioGpuBackingStats after = snapshot(f, 0, 0);
    assert(after.peak_total_bytes == s.peak_total_bytes && after.resets == resets + 1);
    assert(after.attempts == s.attempts && after.completed == 2 && !snapshot(separate, 0, 0).attempts);
    assert(!skr_virtio_gpu_backing_stats(NULL, &s) && !skr_virtio_gpu_backing_stats(&f->gpu, NULL));
    skr_virtio_gpu_cleanup(&f->gpu);
    assert(!skr_virtio_gpu_backing_stats(&f->gpu, &s));
    free(f);
    teardown(separate);
}
static SkrVirtioGpuResult refuse_after_attach(void *p, uint32_t id, uint8_t *b, size_t n) {
    assert(attach(p, id, b, n) == SKR_VIRTIO_GPU_OK);
    return SKR_VIRTIO_GPU_OUT_OF_MEMORY;
}
static void quarantine(void) {
    Mock m = {0};
    GpuFixture *f = small_fixture(&m);
    const size_t entry = sizeof(BackingEntry);
    create_three(f);
    f->gpu.backend.attach_backing = refuse_after_attach;
    assert(gpu_attach(f, 1, base, 80) == ERR_MEMORY);
    SkrVirtioGpuBackingStats s = snapshot(f, 80, entry);
    assert(s.quarantined && s.backend_error == SKR_VIRTIO_GPU_OUT_OF_MEMORY);
    assert(s.last_rejection == SKR_GPU_BACKING_BACKEND && !s.completed);
    assert(gpu_attach(f, 2, base + 80, 80) == ERR_UNSPEC && m.attaches == 1);
    assert(snapshot(f, 80, entry).rejected[SKR_GPU_BACKING_QUARANTINE] == 1);
    gpu_negotiate(f, 1);
    assert(!snapshot(f, 0, 0).quarantined && !m.shadow[1]);
    create_three(f);
    f->gpu.backend.attach_backing = attach;
    m.timeout = 1;
    assert(gpu_attach(f, 1, base, 96) == ERR_UNSPEC);
    s = snapshot(f, 96, entry);
    assert(s.rejected[SKR_GPU_BACKING_FINISH] == 1 && s.backend_error == SKR_VIRTIO_GPU_TIMEOUT);
    for (unsigned i = 0; i < 2; ++i) {
        gpu_negotiate(f, 1);
        create_three(f);
        assert(gpu_attach(f, 1, base, 64) == OK_NODATA);
        m.timeout = 1;
        assert(gpu_resource_command(f, i ? UNREF : DETACH_BACKING, 0, 1) == ERR_UNSPEC);
        assert(snapshot(f, 64, entry).quarantined);
    }
    gpu_negotiate(f, 1);
    s = snapshot(f, 0, 0);
    assert(s.peak_shadow_bytes == 96 && s.attempts == 5 && s.completed == 2);
    assert(!s.quarantined && s.backend_error == SKR_VIRTIO_GPU_OK);
    teardown(f);
}
static void saturation(void) {
    GpuState state = {0};
    SkrVirtioGpuBackingStats *s = &state.backing;
    s->attempts = s->rejected[SKR_GPU_BACKING_INVALID] = UINT64_MAX;
    backing_response(s, SKR_GPU_BACKING_INVALID);
    assert(s->overflow && s->attempts == UINT64_MAX && s->rejected[SKR_GPU_BACKING_INVALID] == UINT64_MAX);
    *s = (SkrVirtioGpuBackingStats){.total_bytes = UINT64_MAX - 1};
    backing_request(&state, 2, 0);
    assert(s->overflow && s->peak_requested_bytes == UINT64_MAX);
    *s = (SkrVirtioGpuBackingStats){.sg_bytes = UINT64_MAX - 1};
    backing_change(&state, 2, 1, 1);
    assert(s->overflow && s->peak_total_bytes == UINT64_MAX);
    *s = (SkrVirtioGpuBackingStats){0};
    backing_change(&state, 1, 1, 0);
    assert(s->overflow && !s->total_bytes);
}
int main(void) {
    assert(!existing_gpu_contract());
    allocations_and_limits();
    quarantine();
    saturation();
    puts("virtio-gpu backing: pending, quotas, OOM, lifetime, quarantine, reset and overflow PASS");
    return 0;
}
