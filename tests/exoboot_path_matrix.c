/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/exoboot_handoff.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* V1 accepts only a 1..60 byte ASCII machine stem. Check all byte values
 * in each position of a maximal path, and preserve output on every refusal. */
int main(void)
{
    static const char root[] = "skrillex/machines/";
    static const char alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-_";
    const size_t prefix = sizeof root - 1;
    unsigned count = 0;
    for (size_t stem = 0; stem <= 61; ++stem) {
        uint8_t slot[SKR_EXOBOOT_SLOT_SIZE] = "SKRHAND1";
        slot[8] = 1;
        slot[12] = (uint8_t)(prefix + stem + 4);
        memcpy(slot + 16, root, prefix);
        memset(slot + 16 + prefix, 'a', stem);
        memcpy(slot + 16 + prefix + stem, ".ini", 4);
        char out[SKR_EXOBOOT_PATH_CAP], expected[sizeof out];
        memset(out, 0xa5, sizeof out);
        memcpy(expected, out, sizeof out);
        int valid = stem >= 1 && stem <= 60;
        if (valid) memcpy(expected, slot + 16, slot[12] + 1);
        assert(skr_exoboot_machine_path(slot, sizeof slot, out) == valid);
        assert(!memcmp(out, expected, sizeof out));
        ++count;
        if (stem != 60) continue;
        for (size_t pos = 0; pos < stem; ++pos) {
            for (unsigned c = 0; c <= 255; ++c) {
                slot[16 + prefix + pos] = (uint8_t)c;
                memset(out, 0xa5, sizeof out);
                memcpy(expected, out, sizeof out);
                valid = c != 0 && c < 128 && strchr(alphabet, (int)c) != NULL;
                if (valid) memcpy(expected, slot + 16, slot[12] + 1);
                assert(skr_exoboot_machine_path(slot, sizeof slot, out) == valid);
                assert(!memcmp(out, expected, sizeof out));
                ++count;
            }
            slot[16 + prefix + pos] = 'a';
        }
    }
    printf("Exoboot V1 path matrix: %u cases PASS\n", count);
    return 0;
}
