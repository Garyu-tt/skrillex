/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_REPLAY_RNG_SEED_H
#define SKRILLEX_REPLAY_RNG_SEED_H

#include "skrillex/machine.h"
#include <sys/types.h>

enum {
    REPLAY_RNG_SEED_BYTES = 32,
    REPLAY_RNG_SEED_RECORD_BYTES = 16 + REPLAY_RNG_SEED_BYTES,
    /* Free low boot memory, after the existing boot_params and command pages. */
    REPLAY_RNG_SEED_ADDRESS = 0x92000,
    REPLAY_RNG_SEED_MAX_OCCUPIED = 8,
    REPLAY_RNG_SEED_MAX_READS = 64
};

typedef struct ReplayRngSeedRange {
    uint64_t base, bytes;
} ReplayRngSeedRange;

typedef struct ReplayRngSeedLayout {
    uint64_t boot_params, record_address;
    const ReplayRngSeedRange *occupied;
    size_t occupied_count;
} ReplayRngSeedLayout;

/* Same bounded-write / return-count / errno contract as getrandom(). The
 * callback is synchronous, cannot retain the buffer, mutate guest memory or
 * reenter this adapter. It is a host source boundary, not a guest PRNG. */
typedef ssize_t (*ReplayRngSeedRead)(void *context, void *bytes, size_t size,
                                    unsigned flags);
ssize_t replay_rng_seed_host(void *context, void *bytes, size_t size,
                             unsigned flags);

/* Linux loader only; does not change CPU features or any guest image.
 * Require protocol >= 2.15 and a valid kernel_info advertising type 9.
 * Validate original image, E820, mapped RAM and occupied boot ranges before
 * invoking read. The record must be 8-byte aligned, below 4 GiB, and disjoint
 * from boot_params and every occupied range, in guest and host addresses.
 * An existing setup_data list is refused, never replaced or followed.
 *
 * scratch is a private writable 32-byte host buffer. It must be disjoint
 * from image, machine/layout metadata and every guest RAM backing. A bad
 * scratch alias is rejected WITHOUT touching it; otherwise the whole buffer
 * is explicitly erased on every return, including provider failures. The
 * provider receives GRND_NONBLOCK; no fallback or indefinite wait is used.
 *
 * Success writes a complete little-endian SETUP_RNG_SEED record and publishes
 * setup_data last. Failure returns 0 / errno with guest memory unchanged.
 * Caller serializes the machine until this function returns. No logging. */
int replay_rng_seed_install(SkrMachine *machine,
                             const uint8_t *image, size_t image_size,
                             const ReplayRngSeedLayout *layout,
                             uint8_t scratch[REPLAY_RNG_SEED_BYTES],
                             ReplayRngSeedRead read, void *context);

#endif
