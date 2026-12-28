/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKRILLEX_X87_LEGACY_STATE_H
#define SKRILLEX_X87_LEGACY_STATE_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Wire codec only: 108-byte legacy, little-endian x87 save area.
 * No guest instruction, exception, or arithmetic behavior in this API. */
enum { SKR_X87_LEGACY_STATE_BYTES = 108 };
typedef struct SkrX87LegacyState {
    uint16_t control, status, tag;
    uint32_t ip_offset, ip_selector_opcode, operand_offset;
    uint16_t operand_selector;
    uint8_t physical_registers[8][10];
} SkrX87LegacyState;

static inline uint32_t skr_x87_legacy_read_le(const uint8_t *p, unsigned width) {
    uint32_t v = 0;
    for (unsigned i = 0; i < width; ++i) v |= (uint32_t)p[i] << (8u * i);
    return v;
}

static inline void skr_x87_legacy_write_le(uint8_t *p, uint32_t v, unsigned width) {
    for (unsigned i = 0; i < width; ++i) p[i] = (uint8_t)(v >> (8u * i));
}

static inline int skr_x87_legacy_decode(SkrX87LegacyState *out,
                                         const uint8_t *src, size_t bytes) {
    if (!out || !src || bytes != SKR_X87_LEGACY_STATE_BYTES) return 0;
    SkrX87LegacyState state = {0};
    state.control = (uint16_t)skr_x87_legacy_read_le(src, 2);
    state.status = (uint16_t)skr_x87_legacy_read_le(src + 4, 2);
    state.tag = (uint16_t)skr_x87_legacy_read_le(src + 8, 2);
    state.ip_offset = skr_x87_legacy_read_le(src + 12, 4);
    state.ip_selector_opcode = skr_x87_legacy_read_le(src + 16, 4) & UINT32_C(0x07ffffff);
    state.operand_offset = skr_x87_legacy_read_le(src + 20, 4);
    state.operand_selector = (uint16_t)skr_x87_legacy_read_le(src + 24, 2);
    const unsigned top = (state.status >> 11) & 7u;
    for (unsigned i = 0; i < 8; ++i)
        memcpy(state.physical_registers[(top+i)&7u], src + 28 + 10u*i, 10);
    *out = state;
    return 1;
}

static inline int skr_x87_legacy_encode(uint8_t *out, size_t bytes,
                                         const SkrX87LegacyState *state) {
    if (!out || !state || bytes != SKR_X87_LEGACY_STATE_BYTES) return 0;
    uint8_t image[SKR_X87_LEGACY_STATE_BYTES] = {0};
    skr_x87_legacy_write_le(image, UINT32_C(0xffff0000) | state->control, 4);
    skr_x87_legacy_write_le(image + 4, UINT32_C(0xffff0000) | state->status, 4);
    skr_x87_legacy_write_le(image + 8, UINT32_C(0xffff0000) | state->tag, 4);
    skr_x87_legacy_write_le(image + 12, state->ip_offset, 4);
    skr_x87_legacy_write_le(image + 16, state->ip_selector_opcode & UINT32_C(0x07ffffff), 4);
    skr_x87_legacy_write_le(image + 20, state->operand_offset, 4);
    skr_x87_legacy_write_le(image + 24, UINT32_C(0xffff0000) | state->operand_selector, 4);
    const unsigned top = (state->status >> 11) & 7u;
    for (unsigned i = 0; i < 8; ++i)
        memcpy(image + 28 + 10u*i, state->physical_registers[(top+i)&7u], 10);
    memcpy(out, image, sizeof image);
    return 1;
}
#endif
