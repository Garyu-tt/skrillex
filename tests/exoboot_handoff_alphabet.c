/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/exoboot_handoff.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char root[] = "skrillex/machines/";
static const char alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-_";

static void make_slot(uint8_t slot[SKR_EXOBOOT_SLOT_SIZE], size_t stem)
{
    const size_t prefix = sizeof root - 1;
    assert(prefix + stem + 4 < SKR_EXOBOOT_PATH_CAP);
    memset(slot, 0, SKR_EXOBOOT_SLOT_SIZE);
    memcpy(slot, "SKRHAND1", 8);
    slot[8] = 1;
    slot[12] = (uint8_t)(prefix + stem + 4);
    memcpy(slot + 16, root, prefix);
    memset(slot + 16 + prefix, 'a', stem);
    memcpy(slot + 16 + prefix + stem, ".ini", 4);
}

static void check(const uint8_t slot[SKR_EXOBOOT_SLOT_SIZE], int valid)
{
    char out[SKR_EXOBOOT_PATH_CAP], before[SKR_EXOBOOT_PATH_CAP];
    memset(out, 0xa5, sizeof out);
    memcpy(before, out, sizeof out);
    assert(skr_exoboot_machine_path(slot, SKR_EXOBOOT_SLOT_SIZE, out) == valid);
    if (valid) {
        assert(memcmp(out, slot + 16, (size_t)slot[12] + 1) == 0);
    } else {
        assert(memcmp(out, before, sizeof out) == 0);
    }
}

int main(void)
{
    uint8_t slot[SKR_EXOBOOT_SLOT_SIZE];
    size_t count = 0;
    const size_t prefix = sizeof root - 1;
    /* Every representable stem length, including zero and 61+ (reject). */
    for (size_t n = 0; n < SKR_EXOBOOT_PATH_CAP - prefix - 4; ++n) {
        make_slot(slot, n);
        check(slot, n >= 1 && n <= 60);
        ++count;
    }
    /* One-character and longest valid stems, every position, every byte. */
    const size_t lengths[] = {1, 60};
    for (size_t k = 0; k < sizeof lengths / sizeof lengths[0]; ++k) {
        size_t n = lengths[k];
        make_slot(slot, n);
        for (size_t i = 0; i < n; ++i) {
            for (unsigned byte = 0; byte < 256; ++byte) {
                slot[16 + prefix + i] = (uint8_t)byte;
                check(slot, memchr(alphabet, (int)byte, sizeof alphabet - 1) != NULL);
                ++count;
            }
            slot[16 + prefix + i] = 'a';
        }
    }
    printf("Exoboot V1 alphabet/length: %zu cases PASS\n", count);
    return 0;
}
