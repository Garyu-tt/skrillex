/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Optional software-only host frame receiver. Reuses the actual texture/FBO
 * readback from tests/virtio_gpu_presenter.c and the existing host-owner API.
 * No guest or portable GPU changes, window system, display driver or threads. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "replay_host_output.h"
#include "../virgl/egl_device.h"
#include "../../source/linux_direct_sha256.h"
#include <epoxy/gl.h>
#include <virgl_hw.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { MAX_DIMENSION = 4096, MAX_SAVED = 256, OPTIONS_LIMIT = 512 };
#define ARCHIVE_LIMIT (UINT64_C(512) * 1024 * 1024)
#define EVENT_LIMIT (UINT64_C(64) * 1024 * 1024)

typedef struct SoftwareOutput {
    SkrEglDevice owner;
    SkrVirglAdapter unused_adapter;
    SkrVirglPresenter presenter;
    FILE *log, *events;
    int directory, failed;
    uint32_t bound, cursor_id, max_saved;
    uint64_t frames, cursor_images, releases, resets, event_bytes;
    uint8_t *pixels;
    size_t capacity;
} SoftwareOutput;

static int number(const char **text, char separator, uint32_t maximum, uint32_t *value) {
    const char *p = *text;
    uint32_t n = 0;
    if (*p < '0' || *p > '9') return 0;
    do {
        unsigned digit = (unsigned)(*p++ - '0');
        if (n > maximum / 10 || (n == maximum / 10 && digit > maximum % 10)) return 0;
        n = n * 10 + digit;
    } while (*p >= '0' && *p <= '9');
    if (*p++ != separator) return 0;
    *text = p; *value = n; return 1;
}

static SkrVirtioGpuResult failure(SoftwareOutput *s, const char *stage) {
    s->failed = 1;
    fprintf(s->log, "software-output error=%s\n", stage);
    return SKR_VIRTIO_GPU_ERROR;
}

/* Only names generated below enter openat. Immutable files never replace an
 * existing path. The two latest pairs replace only files in our new directory;
 * their JSON is committed last and includes the exact payload SHA256. */
static int put(SoftwareOutput *s, const char *name, const void *data, size_t size, int latest) {
    char temporary[100];
    int n = snprintf(temporary, sizeof(temporary), "%s.partial", name);
    if (n < 0 || (size_t)n >= sizeof(temporary)) return 0;
    int fd = openat(s->directory, temporary, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return 0;
    const uint8_t *p = data;
    int ok = 1;
    while (size) {
        ssize_t written = write(fd, p, size);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) { ok = 0; break; }
        p += written; size -= (size_t)written;
    }
    if (close(fd)) ok = 0;
    if (!ok) return 0; /* Preserve partial evidence on a failed write. */
    if (latest) return !renameat(s->directory, temporary, s->directory, name);
    if (linkat(s->directory, temporary, s->directory, name, 0)) return 0;
    return !unlinkat(s->directory, temporary, 0);
}

static int event(SoftwareOutput *s, const char *text) {
    size_t size = strlen(text);
    if (size > EVENT_LIMIT - s->event_bytes) { errno = ENOSPC; return 0; }
    if (!s->events || fputs(text, s->events) < 0 || fflush(s->events)) return 0;
    s->event_bytes += size; return 1;
}

static int rectangle(const SkrVirglTexture *image, SkrVirtioGpuRect r) {
    return image && image->target == 2 && image->texture_id && image->resource_id &&
        r.width && r.height && r.width <= MAX_DIMENSION && r.height <= MAX_DIMENSION &&
        r.x < image->width && r.width <= image->width - r.x &&
        r.y < image->height && r.height <= image->height - r.y &&
        image->width <= INT_MAX && image->height <= INT_MAX;
}

/* The renderer context is already current under the existing presenter
 * contract. Read canonical FBO RGBA storage, not sampled/swizzled channels.
 * Map a top-origin resource crop to the corresponding GL storage rectangle.
 * Keep the unmodified Y_0_TOP flag and raw GL row order in metadata; do not
 * sample/swizzle the texture or perform a second pixel/channel conversion.
 * GL pack state must be isolated, especially a renderer-owned pack buffer. */
static int pixels(SoftwareOutput *s, const SkrVirglTexture *image, SkrVirtioGpuRect r) {
    if (!rectangle(image, r) || eglGetCurrentDisplay() != s->owner.display ||
        eglGetCurrentContext() == EGL_NO_CONTEXT || glGetError() != GL_NO_ERROR ||
        !glIsTexture(image->texture_id)) return 0;
    size_t size = (size_t)r.width * r.height * 4;
    if (size > s->capacity) {
        uint8_t *fresh = realloc(s->pixels, size);
        if (!fresh) return 0;
        s->pixels = fresh; s->capacity = size;
    }
    GLint framebuffer = 0, pack_buffer = 0, alignment = 0, row_length = 0, skip_rows = 0, skip_pixels = 0;
    GLuint temporary = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &framebuffer);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack_buffer);
    glGetIntegerv(GL_PACK_ALIGNMENT, &alignment);
    glGetIntegerv(GL_PACK_ROW_LENGTH, &row_length);
    glGetIntegerv(GL_PACK_SKIP_ROWS, &skip_rows);
    glGetIntegerv(GL_PACK_SKIP_PIXELS, &skip_pixels);
    if (glGetError() != GL_NO_ERROR) return 0;
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, 0);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    glGenFramebuffers(1, &temporary);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, temporary);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image->texture_id, 0);
    int ok = temporary && glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (ok) {
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        uint32_t y = image->flags & VIRGL_RESOURCE_Y_0_TOP ? image->height - r.y - r.height : r.y;
        glReadPixels((GLint)r.x, (GLint)y, (GLsizei)r.width, (GLsizei)r.height,
                     GL_RGBA, GL_UNSIGNED_BYTE, s->pixels);
    }
    if (glGetError() != GL_NO_ERROR) ok = 0;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)framebuffer);
    if (temporary) glDeleteFramebuffers(1, &temporary);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)pack_buffer);
    glPixelStorei(GL_PACK_ALIGNMENT, alignment);
    glPixelStorei(GL_PACK_ROW_LENGTH, row_length);
    glPixelStorei(GL_PACK_SKIP_ROWS, skip_rows);
    glPixelStorei(GL_PACK_SKIP_PIXELS, skip_pixels);
    return glGetError() == GL_NO_ERROR && ok;
}

static SkrVirtioGpuResult capture(SoftwareOutput *s, const char *kind, int cursor,
    const SkrVirglTexture *image, SkrVirtioGpuRect source, SkrVirtioGpuRect damage) {
    if (s->failed) return SKR_VIRTIO_GPU_ERROR;
    if (!cursor && (source.width > s->presenter.displays[0].width ||
                    source.height > s->presenter.displays[0].height))
        return failure(s, "source-exceeds-configured-display");
    if (!pixels(s, image, source)) return failure(s, "texture-readback");
    uint64_t *counter = cursor ? &s->cursor_images : &s->frames;
    if (*counter == UINT64_MAX) return failure(s, "sequence-overflow");
    uint64_t sequence = ++*counter;
    size_t bytes = (size_t)source.width * source.height * 4;
    uint32_t words[8]; char hash[65]; sha256(s->pixels, bytes, words);
    for (unsigned i = 0; i < 8; ++i) snprintf(hash + i * 8, 9, "%08" PRIx32, words[i]);
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) return failure(s, "monotonic-clock");
    uint64_t ns = (uint64_t)now.tv_sec * UINT64_C(1000000000) + (uint64_t)now.tv_nsec;
    char metadata[1200];
    int n = snprintf(metadata, sizeof(metadata),
        "{\"event\":\"%s\",\"sequence\":%" PRIu64 ",\"monotonic_ns\":%" PRIu64
        ",\"software_control\":true,\"physical_output\":false,\"scanout\":0,"
        "\"resource\":%u,\"virgl_format\":%u,\"virgl_flags\":%u,"
        "\"resource_size\":[%u,%u],\"source\":[%u,%u,%u,%u],\"damage\":[%u,%u,%u,%u],"
        "\"gl_read_rectangle\":[%u,%u,%u,%u],"
        "\"bytes\":%zu,\"sha256\":\"%s\",\"encoding\":\"RGBA8\","
        "\"row_order\":\"unmodified-glReadPixels\",\"cursor_composited\":false,\"archived\":%s}\n",
        kind, sequence, ns, image->resource_id, image->format, image->flags, image->width, image->height,
        source.x, source.y, source.width, source.height, damage.x, damage.y, damage.width, damage.height,
        source.x, image->flags & VIRGL_RESOURCE_Y_0_TOP ? image->height - source.y - source.height : source.y,
        source.width, source.height,
        bytes, hash, sequence <= s->max_saved ? "true" : "false");
    if (n < 0 || (size_t)n >= sizeof(metadata)) return failure(s, "metadata-bound");
    char name[90]; const char *prefix = cursor ? "cursor" : "scanout";
    if (sequence <= s->max_saved) {
        snprintf(name, sizeof(name), "%s-%010" PRIu64 ".rgba", prefix, sequence);
        if (!put(s, name, s->pixels, bytes, 0)) return failure(s, "archive-pixels");
        snprintf(name, sizeof(name), "%s-%010" PRIu64 ".json", prefix, sequence);
        if (!put(s, name, metadata, (size_t)n, 0)) return failure(s, "archive-metadata");
    }
    snprintf(name, sizeof(name), "%s-latest.rgba", prefix);
    if (!put(s, name, s->pixels, bytes, 1)) return failure(s, "latest-pixels");
    snprintf(name, sizeof(name), "%s-latest.json", prefix);
    if (!put(s, name, metadata, (size_t)n, 1) || !event(s, metadata))
        return failure(s, "latest-metadata");
    return SKR_VIRTIO_GPU_OK;
}

static SkrVirtioGpuResult set_scanout(void *context, uint32_t index,
    const SkrVirglTexture *image, SkrVirtioGpuRect source) {
    SoftwareOutput *s = context;
    if (index || s->failed) return SKR_VIRTIO_GPU_ERROR;
    if (!image) {
        if (source.x || source.y || source.width || source.height) return failure(s, "disable-rectangle");
        s->bound = 0;
        return event(s, "{\"event\":\"scanout-disabled\",\"scanout\":0}\n") ?
            SKR_VIRTIO_GPU_OK : failure(s, "disable-log");
    }
    SkrVirtioGpuResult result = capture(s, "set-scanout", 0, image, source, source);
    if (result == SKR_VIRTIO_GPU_OK) s->bound = image->resource_id;
    return result;
}
static SkrVirtioGpuResult present(void *context, uint32_t index, const SkrVirglTexture *image,
    SkrVirtioGpuRect source, SkrVirtioGpuRect damage) {
    SoftwareOutput *s = context;
    if (index || !image || s->bound != image->resource_id || !rectangle(image, damage))
        return failure(s, "present-binding");
    return capture(s, "present", 0, image, source, damage);
}
static SkrVirtioGpuResult cursor(void *context, const SkrVirtioGpuCursor *command,
    const SkrVirglTexture *image) {
    SoftwareOutput *s = context;
    if (s->failed) return SKR_VIRTIO_GPU_ERROR;
    if (!command || command->scanout || command->resource_id != (image ? image->resource_id : 0))
        return failure(s, "cursor-binding");
    if (image && (image->width != 64 || image->height != 64 || command->hot_x >= 64 || command->hot_y >= 64))
        return failure(s, "cursor-dimensions");
    if (!command->update && s->cursor_id != command->resource_id) return failure(s, "cursor-move-binding");
    if (image && command->update) {
        SkrVirtioGpuRect whole = {0, 0, 64, 64};
        SkrVirtioGpuResult result = capture(s, "cursor-image", 1, image, whole, whole);
        if (result != SKR_VIRTIO_GPU_OK) return result;
    }
    char line[300];
    snprintf(line, sizeof(line), "{\"event\":\"cursor-state\",\"resource\":%u,\"update\":%s,"
        "\"position_u32\":[%u,%u],\"hotspot\":[%u,%u],\"premultiplied_alpha\":true}\n",
        command->resource_id, command->update ? "true" : "false", command->x, command->y,
        command->hot_x, command->hot_y);
    if (!event(s, line)) return failure(s, "cursor-log");
    s->cursor_id = command->resource_id;
    return SKR_VIRTIO_GPU_OK;
}
static SkrVirtioGpuResult release(void *context, uint32_t id) {
    SoftwareOutput *s = context;
    if (s->failed) return SKR_VIRTIO_GPU_ERROR;
    if (!id || s->bound == id || s->cursor_id == id) return failure(s, "release-bound-resource");
    ++s->releases;
    char line[100]; snprintf(line, sizeof(line), "{\"event\":\"release\",\"resource\":%u}\n", id);
    return event(s, line) ? SKR_VIRTIO_GPU_OK : failure(s, "release-log");
}
static void reset(void *context) {
    SoftwareOutput *s = context;
    /* No GL name/import/borrowed pointer survives any callback. Own byte copies
     * are also discarded synchronously, including after a failed presentation. */
    s->bound = s->cursor_id = 0; ++s->resets;
    free(s->pixels); s->pixels = NULL; s->capacity = 0;
    if (!event(s, "{\"event\":\"reset\",\"all_resource_use_stopped\":true}\n")) s->failed = 1;
}

int replay_host_output_open(ReplayHostOutput *out, const char *options, FILE *log) {
    const char prefix[] = "software-rgba:";
    if (!out || out->state || out->egl_display || out->presenter || !options || !log ||
        strlen(options) > OPTIONS_LIMIT || strncmp(options, prefix, sizeof(prefix) - 1)) {
        errno = EINVAL; return 0;
    }
    const char *path = options + sizeof(prefix) - 1;
    uint32_t width, height, saved;
    if (!number(&path, 'x', MAX_DIMENSION, &width) || !width ||
        !number(&path, ':', MAX_DIMENSION, &height) || !height ||
        !number(&path, ':', MAX_SAVED, &saved) || path[0] != '/' || !path[1] ||
        path[strlen(path) - 1] == '/' || (uint64_t)width * height * 4 * saved > ARCHIVE_LIMIT) {
        errno = EINVAL; return 0;
    }
    SoftwareOutput *s = calloc(1, sizeof(*s));
    if (!s) return 0;
    out->state = s; s->directory = -1; s->log = log; s->max_saved = saved;
    if (mkdir(path, 0700)) return 0; /* Existing directory/symlink is refused. */
    s->directory = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (s->directory < 0) return 0;
    int events_fd = openat(s->directory, "events.jsonl", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (events_fd < 0) return 0;
    s->events = fdopen(events_fd, "w");
    if (!s->events) { close(events_fd); return 0; }
    SkrVirtioGpuBackend unused;
    if (!skr_virgl_adapter_init(&s->unused_adapter, 5000, &unused) ||
        !skr_egl_device_init(&s->owner, &s->unused_adapter, 0, 0, 1, log) || !s->owner.software)
        return 0;
    s->presenter = (SkrVirglPresenter){.context = s, .num_scanouts = 1,
        .displays = {{0, 0, width, height}}, .set_scanout = set_scanout, .present = present,
        .cursor = cursor, .release = release, .reset = reset};
    char line[300];
    snprintf(line, sizeof(line), "{\"event\":\"open\",\"software_control\":true,\"physical_output\":false,"
        "\"display\":[%u,%u],\"archive_first_frames\":%u,\"latest_after_limit\":true}\n", width, height, saved);
    if (!event(s, line)) return 0;
    out->egl_display = s->owner.display; out->presenter = &s->presenter;
    fprintf(log, "software-output opened width=%u height=%u archive-first=%u physical-output=0\n", width, height, saved);
    return 1;
}

int replay_host_output_close(ReplayHostOutput *out) {
    if (!out) return 0;
    SoftwareOutput *s = out->state;
    if (!s) { *out = (ReplayHostOutput){0}; return 1; }
    int ok = !s->failed;
    if (s->events) {
        char line[300];
        snprintf(line, sizeof(line), "{\"event\":\"close\",\"frames\":%" PRIu64
            ",\"cursor_images\":%" PRIu64 ",\"releases\":%" PRIu64 ",\"resets\":%" PRIu64
            ",\"failed\":%s}\n", s->frames, s->cursor_images, s->releases, s->resets, s->failed ? "true" : "false");
        int logged = event(s, line), closed = fclose(s->events);
        if (!logged || closed) ok = 0;
        s->events = NULL;
    }
    /* The existing runner destroys the borrower/renderer before this owner. */
    if (!skr_egl_device_close(&s->owner)) ok = 0;
    if (s->directory >= 0 && close(s->directory)) ok = 0;
    fprintf(s->log, "software-output close-ok=%d frames=%" PRIu64 " cursor-images=%" PRIu64 "\n",
            ok, s->frames, s->cursor_images);
    free(s->pixels); free(s); *out = (ReplayHostOutput){0}; return ok;
}
