/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Test-only declarations. Never link to an actual renderer. */
#ifndef FINISH_TEST_VIRGL
#define FINISH_TEST_VIRGL
#include <stdint.h>
struct virgl_box { int x,y,z,w,h,d; };
struct virgl_renderer_callbacks { unsigned version; };
struct virgl_renderer_resource_info { uint32_t tex_id, handle, width, height, depth, virgl_format, flags; };
struct virgl_renderer_resource_create_args {
    uint32_t handle, target, format, bind, width, height, depth, array_size, last_level, nr_samples, flags;
};
#define VIRGL_RENDERER_USE_GLES 1
int virgl_renderer_init(void *, int, struct virgl_renderer_callbacks *);
void virgl_renderer_cleanup(void *);
void virgl_renderer_reset(void);
void virgl_renderer_get_cap_set(uint32_t, uint32_t *, uint32_t *);
int virgl_renderer_create_fence(int, uint32_t);
void virgl_renderer_poll(void);

int unexpected(int, ...);
#define virgl_renderer_context_create(...) unexpected(1, __VA_ARGS__)
#define virgl_renderer_context_destroy(...) unexpected(2, __VA_ARGS__)
#define virgl_renderer_ctx_attach_resource(...) unexpected(3, __VA_ARGS__)
#define virgl_renderer_ctx_detach_resource(...) unexpected(4, __VA_ARGS__)
#define virgl_renderer_fill_caps(...) unexpected(5, __VA_ARGS__)
#define virgl_renderer_resource_attach_iov(...) unexpected(6, __VA_ARGS__)
#define virgl_renderer_resource_create(...) unexpected(7, __VA_ARGS__)
#define virgl_renderer_resource_detach_iov(...) unexpected(8, __VA_ARGS__)
#define virgl_renderer_resource_get_info(...) unexpected(9, __VA_ARGS__)
#define virgl_renderer_resource_unref(...) unexpected(10, __VA_ARGS__)
#define virgl_renderer_submit_cmd(...) unexpected(11, __VA_ARGS__)
#define virgl_renderer_transfer_read_iov(...) unexpected(12, __VA_ARGS__)
#define virgl_renderer_transfer_write_iov(...) unexpected(13, __VA_ARGS__)
#endif
