/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LD16_STORAGE_H
#define SKR_LD16_STORAGE_H

#include "skrillex/virtio_block.h"

#define SKR_LD16_BOUNCE_BYTES 65536u

/* Return exactly 1 for a synchronous reply. The transport owns deadlines
 * and must signal timeout as failure. Never retain request/reply pointers. */
typedef int (*SkrLd16Exchange)(void *context, const uint8_t request[64],
                               uint8_t reply[64], uint8_t *bounce, size_t capacity);

typedef struct SkrLd16Storage SkrLd16Storage;

typedef struct SkrLd16Port {
    SkrLd16Storage *owner;
    unsigned device;
} SkrLd16Port;

struct SkrLd16Storage {
    SkrVirtioBlock block[2];
    SkrLd16Port port[2];
    SkrLd16Exchange exchange;
    void *context;
    uint8_t *bounce[2];
    uint64_t generation;
    uint32_t sequence; /* Last issued, shared by RAW and ISO. */
    unsigned quarantined;
    unsigned busy;
};

/* Start a fresh, zero-initialized session at a stable address. Serialize all
 * calls and reserve both buffers exclusively for the session. RAW requires
 * whole 512-byte sectors and exclusive ownership for writes. ISO is optional
 * (size zero), otherwise read-only with whole 2048-byte sectors. After
 * quarantine neither device may retry. Release the buffers only after the
 * transport guarantees that the old generation can no longer access them. */
int skr_ld16_storage_init(SkrLd16Storage *s, uint64_t generation,
                          uint64_t raw_bytes, int raw_writable, uint64_t iso_bytes,
                          uint8_t *bounce0, uint8_t *bounce1, size_t capacity,
                          SkrLd16Exchange exchange, void *context);

/* Bind a fresh client to the already decoded identity-mapped reservation. */
int skr_ld16_storage_ready(const SkrLd16Storage *s, uint64_t generation,
                           uintptr_t base, size_t bytes);

#endif
