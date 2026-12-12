/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_EXOBOOT_RESERVATION_BINDING_H
#define SKR_EXOBOOT_RESERVATION_BINDING_H
#include <stdint.h>

typedef struct SkrExobootReservationBinding {
    uint64_t launch_id;
    uint64_t reservation_id;
    uint64_t generation;
} SkrExobootReservationBinding;

typedef enum SkrExobootOwnerState {
    SKR_EXOBOOT_OWNER_UNREADABLE = 0,
    SKR_EXOBOOT_OWNER_PRESENT,
    SKR_EXOBOOT_OWNER_REVOKED
} SkrExobootOwnerState;

/* Comparison only, not an authorization or guest-entry gate. Both bindings
 * must come from the same authority; the current result must be read under
 * that authority's synchronization. This helper cannot validate a memory map,
 * acquire or lock ownership, or make a stale observation trustworthy. */
static inline int skr_exoboot_reservation_binding_matches(
    const SkrExobootReservationBinding *preflight,
    const SkrExobootReservationBinding *current, SkrExobootOwnerState owner)
{
    return owner == SKR_EXOBOOT_OWNER_PRESENT && preflight && current &&
           preflight->launch_id && preflight->reservation_id && preflight->generation &&
           current->launch_id == preflight->launch_id &&
           current->reservation_id == preflight->reservation_id &&
           current->generation == preflight->generation;
}
#endif
