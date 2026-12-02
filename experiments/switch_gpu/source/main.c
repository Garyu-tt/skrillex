/* SPDX-License-Identifier: GPL-3.0-or-later */

#include <deko3d.h>
#include <switch.h>

#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef SKR_GPU_COMPUTE_SOURCE
#define SKR_GPU_COMPUTE_SOURCE "GLSL"
#endif
#ifndef SKR_GPU_LOG_FILENAME
#define SKR_GPU_LOG_FILENAME "skrillex-gpu-smoke.log"
#endif
#ifndef SKR_GPU_USE_STORAGE_INPUT
#define SKR_GPU_USE_STORAGE_INPUT 0
#endif

#define FRAMEBUFFER_COUNT UINT32_C(2)
#define FRAMEBUFFER_WIDTH UINT32_C(1280)
#define FRAMEBUFFER_HEIGHT UINT32_C(720)
#define CODE_MEMORY_SIZE (UINT32_C(128) * UINT32_C(1024))
#define COMMAND_MEMORY_SIZE (UINT32_C(128) * UINT32_C(1024))
#define DATA_MEMORY_SIZE (COMMAND_MEMORY_SIZE + UINT32_C(DK_MEMBLOCK_ALIGNMENT))
#define OUTPUT_MEMORY_OFFSET COMMAND_MEMORY_SIZE
#define OUTPUT_WORD_COUNT UINT32_C(64)
#define OUTPUT_BYTE_COUNT (OUTPUT_WORD_COUNT * (uint32_t)sizeof(uint32_t))
#define INPUT_MEMORY_OFFSET (OUTPUT_MEMORY_OFFSET + OUTPUT_BYTE_COUNT)

_Static_assert(
    DATA_MEMORY_SIZE % DK_MEMBLOCK_ALIGNMENT == 0U,
    "deko3d memory blocks must be aligned in size");
_Static_assert(
    INPUT_MEMORY_OFFSET + OUTPUT_BYTE_COUNT <= DATA_MEMORY_SIZE,
    "both compute buffers must fit in data memory");

typedef struct SmokeApp {
    DkDevice device;
    DkQueue queue;
    DkMemBlock code_memory;
    DkMemBlock data_memory;
    DkMemBlock framebuffer_memory;
    DkCmdBuf command_buffer;
    DkSwapchain swapchain;

    DkShader compute_shader;
    DkShader vertex_shader;
    DkShader fragment_shader;
    DkImage framebuffers[FRAMEBUFFER_COUNT];
    DkCmdList bind_framebuffer[FRAMEBUFFER_COUNT];
    DkCmdList compute_commands;
    DkCmdList render_commands;

    uint32_t code_cursor;
    volatile uint32_t *output_words;
    volatile uint32_t *input_words;
    bool queue_error_seen;
    bool abandon_gpu_objects;
    bool queue_known_idle;
} SmokeApp;

static FILE *g_log_file;
static const char *g_log_path = "unavailable";
static bool g_log_failed;

static void log_message(const char *format, ...)
{
    if (g_log_file == NULL) {
        return;
    }

    va_list args;
    va_start(args, format);
    if (vfprintf(g_log_file, format, args) < 0) {
        g_log_failed = true;
    }
    va_end(args);
    if (fputc('\n', g_log_file) == EOF) {
        g_log_failed = true;
    }
    if (fflush(g_log_file) != 0) {
        g_log_failed = true;
    }
    if (R_FAILED(fsdevCommitDevice("sdmc"))) {
        g_log_failed = true;
    }
}

static bool open_evidence_log(void)
{
    const char *switch_path = "sdmc:/switch/" SKR_GPU_LOG_FILENAME;
    const char *root_path = "sdmc:/" SKR_GPU_LOG_FILENAME;
    g_log_file = fopen(switch_path, "w");
    if (g_log_file != NULL) {
        g_log_path = switch_path;
        return true;
    }

    g_log_file = fopen(root_path, "w");
    if (g_log_file != NULL) {
        g_log_path = root_path;
        return true;
    }

    return false;
}

static void deko_debug_callback(
    void *user_data,
    const char *context,
    DkResult result,
    const char *message)
{
    (void)user_data;
    log_message(
        "deko3d result=%d context=%s message=%s",
        (int)result,
        context != NULL ? context : "(none)",
        message != NULL ? message : "(none)");

    if (result != DkResult_Success) {
        /* deko3d's debug contract requires error callbacks not to return. */
        abort();
    }
}

static bool queue_has_error(SmokeApp *app)
{
    if (app->queue == NULL || app->queue_error_seen) {
        return app->queue_error_seen;
    }
    if (dkQueueIsInErrorState(app->queue)) {
        app->queue_error_seen = true;
    }
    return app->queue_error_seen;
}

static bool wait_for_queue_fence(
    SmokeApp *app,
    bool flush_gpu_cache,
    const char *label)
{
    DkFence fence = { 0 };
    DkResult wait_result;

    if (queue_has_error(app)) {
        log_message("%s skipped because queue is in error state", label);
        return false;
    }

    dkQueueSignalFence(app->queue, &fence, flush_gpu_cache);
    dkQueueFlush(app->queue);
    wait_result = dkFenceWait(&fence, INT64_C(5000000000));
    if (wait_result != DkResult_Success) {
        app->abandon_gpu_objects = true;
        log_message("%s failed result=%d timeout_ns=5000000000", label, (int)wait_result);
        return false;
    }
    if (queue_has_error(app)) {
        log_message("%s completed with queue error", label);
        return false;
    }
    return true;
}

static bool is_power_of_two_u32(uint32_t value)
{
    return value != 0U && (value & (value - 1U)) == 0U;
}

static bool align_up_u64(uint64_t value, uint32_t alignment, uint64_t *out)
{
    uint64_t mask;

    if (out == NULL || !is_power_of_two_u32(alignment)) {
        return false;
    }
    mask = (uint64_t)alignment - UINT64_C(1);
    if (value > UINT64_MAX - mask) {
        return false;
    }
    *out = (value + mask) & ~mask;
    return true;
}

static bool load_shader(
    SmokeApp *app,
    DkShader *shader,
    DkStage expected_stage,
    const char *path)
{
    FILE *file;
    long file_end;
    size_t file_size;
    uint64_t aligned_size;
    uint64_t next_cursor;
    uint64_t usable_size;
    uint8_t *code_address;
    DkShaderMaker maker;

    file = fopen(path, "rb");
    if (file == NULL) {
        log_message("shader open failed path=%s", path);
        return false;
    }
    if (fseek(file, 0L, SEEK_END) != 0) {
        log_message("shader seek failed path=%s", path);
        (void)fclose(file);
        return false;
    }
    file_end = ftell(file);
    if (file_end <= 0L || (uint64_t)file_end > UINT32_MAX) {
        log_message("shader size invalid path=%s size=%ld", path, file_end);
        (void)fclose(file);
        return false;
    }
    rewind(file);

    file_size = (size_t)file_end;
    if (!align_up_u64(
            (uint64_t)file_size,
            (uint32_t)DK_SHADER_CODE_ALIGNMENT,
            &aligned_size)) {
        (void)fclose(file);
        return false;
    }
    next_cursor = (uint64_t)app->code_cursor + aligned_size;
    usable_size = (uint64_t)CODE_MEMORY_SIZE -
        (uint64_t)DK_SHADER_CODE_UNUSABLE_SIZE;
    if (next_cursor > usable_size) {
        log_message("shader code memory exhausted path=%s", path);
        (void)fclose(file);
        return false;
    }

    code_address = (uint8_t *)dkMemBlockGetCpuAddr(app->code_memory);
    if (code_address == NULL) {
        (void)fclose(file);
        return false;
    }
    if (fread(code_address + app->code_cursor, 1U, file_size, file) != file_size) {
        log_message("shader read failed path=%s", path);
        (void)fclose(file);
        return false;
    }
    if (fclose(file) != 0) {
        log_message("shader close failed path=%s", path);
        return false;
    }

    dkShaderMakerDefaults(&maker, app->code_memory, app->code_cursor);
    dkShaderInitialize(shader, &maker);
    if (!dkShaderIsValid(shader) || dkShaderGetStage(shader) != expected_stage) {
        log_message("shader validation failed path=%s", path);
        return false;
    }

    app->code_cursor = (uint32_t)next_cursor;
    log_message("shader loaded path=%s bytes=%zu", path, file_size);
    return true;
}

static bool create_framebuffers(SmokeApp *app)
{
    DkImageLayoutMaker layout_maker;
    DkImageLayout layout;
    DkMemBlockMaker memory_maker;
    DkSwapchainMaker swapchain_maker;
    DkImage const *swapchain_images[FRAMEBUFFER_COUNT];
    uint64_t image_size;
    uint64_t image_stride;
    uint64_t total_size;
    uint32_t image_alignment;
    uint32_t allocation_alignment;
    uint32_t index;

    dkImageLayoutMakerDefaults(&layout_maker, app->device);
    layout_maker.flags =
        DkImageFlags_UsageRender |
        DkImageFlags_UsagePresent |
        DkImageFlags_HwCompression;
    layout_maker.format = DkImageFormat_RGBA8_Unorm;
    layout_maker.dimensions[0] = FRAMEBUFFER_WIDTH;
    layout_maker.dimensions[1] = FRAMEBUFFER_HEIGHT;
    layout_maker.dimensions[2] = UINT32_C(1);
    dkImageLayoutInitialize(&layout, &layout_maker);

    image_size = dkImageLayoutGetSize(&layout);
    image_alignment = dkImageLayoutGetAlignment(&layout);
    allocation_alignment = image_alignment > (uint32_t)DK_MEMBLOCK_ALIGNMENT
        ? image_alignment
        : (uint32_t)DK_MEMBLOCK_ALIGNMENT;
    if (!align_up_u64(image_size, allocation_alignment, &image_stride) ||
        image_stride == UINT64_C(0) ||
        image_stride > (uint64_t)(UINT32_MAX / FRAMEBUFFER_COUNT)) {
        log_message("framebuffer layout cannot be represented");
        return false;
    }
    total_size = image_stride * (uint64_t)FRAMEBUFFER_COUNT;

    dkMemBlockMakerDefaults(&memory_maker, app->device, (uint32_t)total_size);
    memory_maker.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    app->framebuffer_memory = dkMemBlockCreate(&memory_maker);
    if (app->framebuffer_memory == NULL) {
        log_message("framebuffer memory allocation failed bytes=%" PRIu64, total_size);
        return false;
    }

    for (index = UINT32_C(0); index < FRAMEBUFFER_COUNT; ++index) {
        uint64_t offset = image_stride * (uint64_t)index;
        dkImageInitialize(
            &app->framebuffers[index],
            &layout,
            app->framebuffer_memory,
            (uint32_t)offset);
        swapchain_images[index] = &app->framebuffers[index];
    }

    dkSwapchainMakerDefaults(
        &swapchain_maker,
        app->device,
        nwindowGetDefault(),
        swapchain_images,
        FRAMEBUFFER_COUNT);
    app->swapchain = dkSwapchainCreate(&swapchain_maker);
    if (app->swapchain == NULL) {
        log_message("swapchain creation failed");
        return false;
    }

    for (index = UINT32_C(0); index < FRAMEBUFFER_COUNT; ++index) {
        DkImageView view;
        dkImageViewDefaults(&view, &app->framebuffers[index]);
        dkCmdBufBindRenderTarget(app->command_buffer, &view, NULL);
        app->bind_framebuffer[index] = dkCmdBufFinishList(app->command_buffer);
    }

    log_message(
        "framebuffers ready count=%" PRIu32 " width=%" PRIu32
        " height=%" PRIu32 " stride=%" PRIu64,
        FRAMEBUFFER_COUNT,
        FRAMEBUFFER_WIDTH,
        FRAMEBUFFER_HEIGHT,
        image_stride);
    return true;
}

static bool create_gpu_objects(SmokeApp *app)
{
    DkDeviceMaker device_maker;
    DkQueueMaker queue_maker;
    DkMemBlockMaker memory_maker;
    DkCmdBufMaker command_maker;
    DkGpuAddr data_gpu_address;
    void *data_cpu_address;

    memset(app, 0, sizeof(*app));

    dkDeviceMakerDefaults(&device_maker);
    device_maker.cbDebug = deko_debug_callback;
    app->device = dkDeviceCreate(&device_maker);
    if (app->device == NULL) {
        log_message("device creation failed");
        return false;
    }

    dkQueueMakerDefaults(&queue_maker, app->device);
    queue_maker.flags = DkQueueFlags_Graphics | DkQueueFlags_Compute;
    app->queue = dkQueueCreate(&queue_maker);
    if (app->queue == NULL) {
        log_message("graphics+compute queue creation failed");
        return false;
    }

    dkMemBlockMakerDefaults(&memory_maker, app->device, DATA_MEMORY_SIZE);
    memory_maker.flags =
        DkMemBlockFlags_CpuUncached |
        DkMemBlockFlags_GpuCached |
        DkMemBlockFlags_ZeroFillInit;
    app->data_memory = dkMemBlockCreate(&memory_maker);
    if (app->data_memory == NULL) {
        log_message("data memory allocation failed");
        return false;
    }
    data_cpu_address = dkMemBlockGetCpuAddr(app->data_memory);
    data_gpu_address = dkMemBlockGetGpuAddr(app->data_memory);
    if (data_cpu_address == NULL ||
        data_gpu_address == DK_GPU_ADDR_INVALID ||
        data_gpu_address > UINT64_MAX - (uint64_t)(DATA_MEMORY_SIZE - UINT32_C(1))) {
        log_message("data memory mapping unavailable");
        return false;
    }
    app->output_words = (volatile uint32_t *)(
        (uint8_t *)data_cpu_address + OUTPUT_MEMORY_OFFSET);
    if (SKR_GPU_USE_STORAGE_INPUT) {
        app->input_words = (volatile uint32_t *)(
            (uint8_t *)data_cpu_address + INPUT_MEMORY_OFFSET);
    }

    dkCmdBufMakerDefaults(&command_maker, app->device);
    app->command_buffer = dkCmdBufCreate(&command_maker);
    if (app->command_buffer == NULL) {
        log_message("command buffer creation failed");
        return false;
    }
    dkCmdBufAddMemory(
        app->command_buffer,
        app->data_memory,
        UINT32_C(0),
        COMMAND_MEMORY_SIZE);

    dkMemBlockMakerDefaults(&memory_maker, app->device, CODE_MEMORY_SIZE);
    memory_maker.flags =
        DkMemBlockFlags_CpuUncached |
        DkMemBlockFlags_GpuCached |
        DkMemBlockFlags_Code;
    app->code_memory = dkMemBlockCreate(&memory_maker);
    if (app->code_memory == NULL) {
        log_message("shader code memory allocation failed");
        return false;
    }

    if (!load_shader(
            app,
            &app->compute_shader,
            DkStage_Compute,
            "romfs:/shaders/compute.dksh") ||
        !load_shader(
            app,
            &app->vertex_shader,
            DkStage_Vertex,
            "romfs:/shaders/triangle_vsh.dksh") ||
        !load_shader(
            app,
            &app->fragment_shader,
            DkStage_Fragment,
            "romfs:/shaders/triangle_fsh.dksh")) {
        return false;
    }

    return create_framebuffers(app);
}

static void record_compute_commands(SmokeApp *app)
{
    DkShader const *shaders[1] = { &app->compute_shader };
    DkGpuAddr data_address = dkMemBlockGetGpuAddr(app->data_memory);

    dkCmdBufBindShaders(
        app->command_buffer,
        DkStageFlag_Compute,
        shaders,
        UINT32_C(1));
    dkCmdBufBindStorageBuffer(
        app->command_buffer,
        DkStage_Compute,
        UINT32_C(0),
        data_address + (uint64_t)OUTPUT_MEMORY_OFFSET,
        OUTPUT_BYTE_COUNT);
    if (SKR_GPU_USE_STORAGE_INPUT) {
        dkCmdBufBindStorageBuffer(
            app->command_buffer,
            DkStage_Compute,
            UINT32_C(1),
            data_address + (uint64_t)INPUT_MEMORY_OFFSET,
            OUTPUT_BYTE_COUNT);
        dkCmdBufBarrier(
            app->command_buffer,
            DkBarrier_Full,
            DkInvalidateFlags_Shader | DkInvalidateFlags_L2Cache);
    }
    dkCmdBufDispatchCompute(
        app->command_buffer,
        UINT32_C(1),
        UINT32_C(1),
        UINT32_C(1));
    dkCmdBufBarrier(app->command_buffer, DkBarrier_Full, UINT32_C(0));
    app->compute_commands = dkCmdBufFinishList(app->command_buffer);
}

static uint32_t input_word(uint32_t index)
{
    return (index * UINT32_C(0x9e3779b9)) ^ UINT32_C(0xa5a5a5a5);
}

static uint32_t expected_word(uint32_t operand)
{
    return (operand * UINT32_C(0x01020305) + UINT32_C(0x2468ace0)) ^
        UINT32_C(0x13579bdf);
}

static uint32_t fnv1a_word(uint32_t hash, uint32_t word)
{
    uint32_t byte_index;

    for (byte_index = UINT32_C(0); byte_index < UINT32_C(4); ++byte_index) {
        uint32_t byte_value =
            (word >> (byte_index * UINT32_C(8))) & UINT32_C(0xff);
        hash ^= byte_value;
        hash *= UINT32_C(16777619);
    }
    return hash;
}

static bool run_compute_check(SmokeApp *app, bool *out_synchronized)
{
    uint32_t expected_hash = UINT32_C(2166136261);
    uint32_t actual_hash = UINT32_C(2166136261);
    uint32_t mismatch_count = UINT32_C(0);
    uint32_t index;

    *out_synchronized = false;
    for (index = UINT32_C(0); index < OUTPUT_WORD_COUNT; ++index) {
        app->output_words[index] = UINT32_C(0xa5a5a5a5);
    }
    if (SKR_GPU_USE_STORAGE_INPUT) {
        uint32_t input_hash = UINT32_C(2166136261);
        for (index = UINT32_C(0); index < OUTPUT_WORD_COUNT; ++index) {
            uint32_t word = input_word(index);
            app->input_words[index] = word;
            input_hash = fnv1a_word(input_hash, word);
        }
        /* Order uncached CPU stores before submitting work to the GPU. */
        __asm__ __volatile__("dmb st" ::: "memory");
        log_message("compute input_hash=%08" PRIx32 " words=%" PRIu32 " binding=1",
                    input_hash, OUTPUT_WORD_COUNT);
    }

    record_compute_commands(app);
    dkQueueSubmitCommands(app->queue, app->compute_commands);
    if (!wait_for_queue_fence(app, true, "compute fence")) {
        return false;
    }
    *out_synchronized = true;

    for (index = UINT32_C(0); index < OUTPUT_WORD_COUNT; ++index) {
        uint32_t operand = SKR_GPU_USE_STORAGE_INPUT ? input_word(index) : index;
        uint32_t expected = expected_word(operand);
        uint32_t actual = app->output_words[index];
        expected_hash = fnv1a_word(expected_hash, expected);
        actual_hash = fnv1a_word(actual_hash, actual);
        if (actual != expected) {
            if (mismatch_count < UINT32_C(4)) {
                log_message(
                    "compute mismatch index=%" PRIu32
                    " expected=%08" PRIx32 " actual=%08" PRIx32,
                    index,
                    expected,
                    actual);
            }
            ++mismatch_count;
        }
    }

    log_message(
        "compute expected_hash=%08" PRIx32 " actual_hash=%08" PRIx32
        " mismatches=%" PRIu32,
        expected_hash,
        actual_hash,
        mismatch_count);
    log_message(
        "compute_result=%s",
        mismatch_count == UINT32_C(0) ? "PASS" : "FAIL");
    return mismatch_count == UINT32_C(0);
}

static void record_render_commands(SmokeApp *app, bool compute_passed)
{
    DkViewport viewport = {
        0.0f,
        0.0f,
        (float)FRAMEBUFFER_WIDTH,
        (float)FRAMEBUFFER_HEIGHT,
        0.0f,
        1.0f,
    };
    DkScissor scissor = {
        UINT32_C(0),
        UINT32_C(0),
        FRAMEBUFFER_WIDTH,
        FRAMEBUFFER_HEIGHT,
    };
    DkShader const *shaders[2] = {
        &app->vertex_shader,
        &app->fragment_shader,
    };
    DkRasterizerState rasterizer;
    DkColorState color;
    DkColorWriteState color_write;
    float clear_red = compute_passed ? 0.035f : 0.36f;
    float clear_green = compute_passed ? 0.20f : 0.02f;
    float clear_blue = compute_passed ? 0.12f : 0.03f;

    dkRasterizerStateDefaults(&rasterizer);
    rasterizer.cullMode = DkFace_None;
    dkColorStateDefaults(&color);
    dkColorWriteStateDefaults(&color_write);

    dkCmdBufSetViewports(
        app->command_buffer,
        UINT32_C(0),
        &viewport,
        UINT32_C(1));
    dkCmdBufSetScissors(
        app->command_buffer,
        UINT32_C(0),
        &scissor,
        UINT32_C(1));
    dkCmdBufClearColorFloat(
        app->command_buffer,
        UINT32_C(0),
        DkColorMask_RGBA,
        clear_red,
        clear_green,
        clear_blue,
        1.0f);
    dkCmdBufBindShaders(
        app->command_buffer,
        DkStageFlag_GraphicsMask,
        shaders,
        UINT32_C(2));
    dkCmdBufBindRasterizerState(app->command_buffer, &rasterizer);
    dkCmdBufBindColorState(app->command_buffer, &color);
    dkCmdBufBindColorWriteState(app->command_buffer, &color_write);
    dkCmdBufDraw(
        app->command_buffer,
        DkPrimitive_Triangles,
        UINT32_C(3),
        UINT32_C(1),
        UINT32_C(0),
        UINT32_C(0));
    app->render_commands = dkCmdBufFinishList(app->command_buffer);
}

static bool submit_frame(SmokeApp *app, bool wait_for_first_frame, int *out_slot)
{
    DkFence render_fence = { 0 };
    int slot;

    if (out_slot == NULL || queue_has_error(app)) {
        log_message("render queue was already in error state");
        return false;
    }

    slot = dkQueueAcquireImage(app->queue, app->swapchain);
    if (slot < 0 || slot >= (int)FRAMEBUFFER_COUNT) {
        log_message("swapchain returned invalid slot=%d", slot);
        return false;
    }
    dkQueueSubmitCommands(app->queue, app->bind_framebuffer[(uint32_t)slot]);
    dkQueueSubmitCommands(app->queue, app->render_commands);
    if (wait_for_first_frame) {
        dkQueueSignalFence(app->queue, &render_fence, false);
    }
    dkQueuePresentImage(app->queue, app->swapchain, slot);

    if (wait_for_first_frame) {
        DkResult result = dkFenceWait(&render_fence, INT64_C(5000000000));
        if (result != DkResult_Success) {
            app->abandon_gpu_objects = true;
            log_message("first render fence failed result=%d", (int)result);
            return false;
        }
    }
    if (queue_has_error(app)) {
        log_message("render queue entered error state");
        return false;
    }

    *out_slot = slot;
    return true;
}

static void destroy_gpu_objects(SmokeApp *app)
{
    if (app->abandon_gpu_objects) {
        /*
         * Destroying a healthy deko3d queue implicitly waits without a timeout.
         * After our bounded fence has failed, make no more deko3d calls and let
         * Horizon reclaim the process resources when main returns.
         */
        log_message("cleanup_mode=process_teardown_without_deko_destroy");
        return;
    }

    if (app->queue != NULL) {
        if (!queue_has_error(app) &&
            !app->queue_known_idle) {
            dkQueueWaitIdle(app->queue);
            (void)queue_has_error(app);
        }
        if (app->queue_error_seen) {
            log_message("cleanup_mode=destroy_error_queue_without_idle");
        } else {
            log_message("cleanup_mode=idle_queue_destroy");
        }
        dkQueueDestroy(app->queue);
        app->queue = NULL;
    }
    if (app->command_buffer != NULL) {
        dkCmdBufDestroy(app->command_buffer);
        app->command_buffer = NULL;
    }
    if (app->swapchain != NULL) {
        dkSwapchainDestroy(app->swapchain);
        app->swapchain = NULL;
    }
    if (app->framebuffer_memory != NULL) {
        dkMemBlockDestroy(app->framebuffer_memory);
        app->framebuffer_memory = NULL;
    }
    if (app->code_memory != NULL) {
        dkMemBlockDestroy(app->code_memory);
        app->code_memory = NULL;
    }
    if (app->data_memory != NULL) {
        dkMemBlockDestroy(app->data_memory);
        app->data_memory = NULL;
    }
    if (app->device != NULL) {
        dkDeviceDestroy(app->device);
        app->device = NULL;
    }
}

int main(int argc, char **argv)
{
    SmokeApp app;
    Result romfs_result;
    PadState pad;
    bool evidence_log_available;
    bool compute_synchronized = false;
    bool compute_passed = false;
    bool render_passed = true;
    bool queue_healthy = false;
    bool software_candidate = false;
    uint64_t frame_count = UINT64_C(0);

    (void)argc;
    (void)argv;
    evidence_log_available = open_evidence_log();
    log_message("SKRILLEX_SWITCH_GPU_SMOKE schema=1");
    log_message("compute_source=%s", SKR_GPU_COMPUTE_SOURCE);
    log_message("evidence_log=%s", g_log_path);
    log_message("hardware_execution_claim=UNVERIFIED_AT_BUILD_TIME");

    romfs_result = romfsInit();
    if (R_FAILED(romfs_result)) {
        log_message(
            "romfs initialization failed result=%08" PRIx32,
            (uint32_t)romfs_result);
        goto finish;
    }

    if (!create_gpu_objects(&app)) {
        log_message("gpu initialization failed");
        destroy_gpu_objects(&app);
        romfsExit();
        goto finish;
    }

    compute_passed = run_compute_check(&app, &compute_synchronized);
    if (!compute_synchronized || queue_has_error(&app)) {
        render_passed = false;
    } else {
        record_render_commands(&app, compute_passed);
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        padInitializeDefault(&pad);

        while (appletMainLoop()) {
            int slot = -1;
            padUpdate(&pad);
            if (frame_count > UINT64_C(0) &&
                (padGetButtonsDown(&pad) & HidNpadButton_Plus) != 0U) {
                break;
            }
            if (!submit_frame(&app, frame_count == UINT64_C(0), &slot)) {
                render_passed = false;
                break;
            }
            ++frame_count;
            if (frame_count == UINT64_C(1)) {
                log_message(
                    "first_render_fence=PASS present_submitted=PASS slot=%d",
                    slot);
            }
        }
    }

    if (app.queue != NULL &&
        !app.abandon_gpu_objects &&
        !queue_has_error(&app)) {
        queue_healthy = wait_for_queue_fence(
            &app,
            false,
            "final queue fence");
        if (queue_healthy) {
            /* The bounded fence proves this documented idle wait can finish. */
            dkQueueWaitIdle(app.queue);
            queue_healthy = !queue_has_error(&app);
            app.queue_known_idle = queue_healthy;
        }
    }
    if (!queue_healthy) {
        render_passed = false;
        log_message("queue_health=FAIL");
    } else {
        log_message("queue_health=PASS");
    }

    log_message(
        "frames_submitted=%" PRIu64 " render_result=%s",
        frame_count,
        render_passed && frame_count > UINT64_C(0) ? "PASS" : "FAIL");

    software_candidate = evidence_log_available &&
        compute_passed &&
        render_passed &&
        frame_count > UINT64_C(0) &&
        queue_healthy;

    destroy_gpu_objects(&app);
    romfsExit();

finish:
    log_message(
        "software_result=%s visual_display_result=MANUAL_EVIDENCE_REQUIRED",
        software_candidate && !g_log_failed ? "PASS" : "FAIL");
    if (g_log_file != NULL) {
        if (fclose(g_log_file) != 0) {
            g_log_failed = true;
        }
        g_log_file = NULL;
        if (R_FAILED(fsdevCommitDevice("sdmc"))) {
            g_log_failed = true;
        }
    }
    return software_candidate && !g_log_failed ? 0 : 1;
}
