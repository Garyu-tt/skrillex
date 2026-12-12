/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKR_EXOBOOT_HANDOFF_H
#define SKR_EXOBOOT_HANDOFF_H
#include <stddef.h>
#include <stdint.h>
enum { SKR_EXOBOOT_SLOT_SIZE = 144, SKR_EXOBOOT_PATH_CAP = 128 };
/* Decode a V1 byte slot, not an entire payload. Output unchanged on failure.
 * Caller supplies a separate, writable path buffer. */
int skr_exoboot_machine_path(const uint8_t *slot, size_t size,
                             char path[SKR_EXOBOOT_PATH_CAP]);
#endif
