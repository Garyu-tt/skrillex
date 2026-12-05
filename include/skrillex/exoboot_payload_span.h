/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_EXOBOOT_PAYLOAD_SPAN_H
#define SKR_EXOBOOT_PAYLOAD_SPAN_H
#include "skrillex/exoboot_handoff.h"

/* V1 raw launcher format: packer limit and 16-byte trailer offset.
 * The caller must supply a readable span of payload_size bytes, a trusted
 * linker-selected offset relative to its beginning, and a separate writable
 * path buffer. No scan, architecture detection, or physical-address proof.
 * The final slot must follow a nonempty prefix. Output unchanged on failure.
 */
static inline int skr_exoboot_payload_machine_path(const uint8_t *payload,
    size_t payload_size, size_t slot_offset, char path[SKR_EXOBOOT_PATH_CAP])
{
    if (!payload || !path || payload_size > 0x30000u ||
        payload_size <= SKR_EXOBOOT_SLOT_SIZE || slot_offset == 0 ||
        slot_offset % 16u != 0 ||
        slot_offset != payload_size - SKR_EXOBOOT_SLOT_SIZE)
        return 0;
    return skr_exoboot_machine_path(payload + slot_offset,
                                    SKR_EXOBOOT_SLOT_SIZE, path);
}
#endif
