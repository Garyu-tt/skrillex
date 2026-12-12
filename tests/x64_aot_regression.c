/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_aot.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t guest[] = {
    0x49, 0xb8, 8, 7, 6, 5, 4, 3, 2, 1,   /* movabs r8,0x0102030405060708 */
    0x4c, 0x89, 0xc0,                     /* mov rax,r8 */
    0xc3,                                 /* freestanding return */
    0x0f, 0x0b                            /* bytes after the completed block */
};
static const uint64_t guest_pc = UINT64_C(0x140001003);

static uint64_t checksum(const uint8_t *bytes, size_t size) {
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    for (size_t byte = 0; byte < size; ++byte) {
        hash ^= bytes[byte];
        hash *= UINT64_C(0x100000001b3);
    }
    return hash;
}

static void check_deterministic_artifact(void) {
    static const uint8_t header[] = {
        'S', 'K', 'R', '-', 'A', '6', '4', 0,
        1, 0, 0, 0, 1, 0, 0, 0,          /* format and stateful AAPCS64 ABI */
        2, 0, 0, 0, 4, 0, 0, 0,          /* AMD64 and AArch64 IDs */
        3, 0x10, 0, 0x40, 1, 0, 0, 0,   /* full guest PC */
        14, 0, 0, 0, 104, 0, 0, 0,       /* exact source and native sizes */
        3, 0, 0, 0, 0, 0, 0, 0           /* guest instructions and reserved */
    };
    uint8_t artifact[256], again[256];
    memset(artifact, 0xa5, sizeof artifact);
    memset(again, 0xa5, sizeof again);
    size_t size = 0, written = 0;
    assert(skr_x64_aot_build(guest, sizeof guest, guest_pc, NULL, 0, &size) ==
           SKR_X64_AOT_OK);
    assert(size == 168);
    assert(skr_x64_aot_build(guest, sizeof guest, guest_pc, artifact, size - 1,
                             &written) == SKR_X64_AOT_OUTPUT_TOO_SMALL);
    assert(written == size && !memcmp(artifact, again, sizeof artifact));
    assert(skr_x64_aot_build(guest, sizeof guest, guest_pc, artifact, sizeof artifact,
                             &written) == SKR_X64_AOT_OK);
    assert(written == size && artifact[size] == 0xa5);
    assert(!memcmp(artifact, header, sizeof header));
    assert(!memcmp(artifact + sizeof header, guest, 14));
    assert(!artifact[62] && !artifact[63]);
    assert(checksum(artifact, size) == UINT64_C(0xc5239e009667081d));

    /* A caller may omit bytes that appear after the terminator. */
    assert(skr_x64_aot_build(guest, 14, guest_pc, again, sizeof again, &written) ==
           SKR_X64_AOT_OK);
    assert(written == size && !memcmp(artifact, again, sizeof artifact));
    assert(skr_x64_aot_verify(guest, sizeof guest, guest_pc, artifact, size) ==
           SKR_X64_AOT_OK);
    assert(skr_x64_aot_verify(guest, 14, guest_pc, artifact, size) == SKR_X64_AOT_OK);

    uint8_t changed[sizeof guest];
    memcpy(changed, guest, sizeof changed);
    changed[2] ^= 1;
    assert(skr_x64_aot_verify(changed, sizeof changed, guest_pc, artifact, size) ==
           SKR_X64_AOT_MISMATCH);
    assert(skr_x64_aot_verify(guest, 13, guest_pc, artifact, size) ==
           SKR_X64_AOT_MISMATCH);
    assert(skr_x64_aot_verify(guest, sizeof guest, guest_pc + UINT64_C(0x100000000),
                              artifact, size) == SKR_X64_AOT_MISMATCH);
    for (size_t byte = 0; byte < size; ++byte) {
        again[byte] ^= 0x80;
        assert(skr_x64_aot_verify(guest, sizeof guest, guest_pc, again, size) ==
               SKR_X64_AOT_MISMATCH);
        again[byte] ^= 0x80;
    }
    for (size_t truncated = 0; truncated < size; ++truncated)
        assert(skr_x64_aot_verify(guest, sizeof guest, guest_pc, artifact,
                                  truncated) == SKR_X64_AOT_MISMATCH);
    assert(skr_x64_aot_verify(guest, sizeof guest, guest_pc, artifact, size + 1) ==
           SKR_X64_AOT_MISMATCH);
    assert(skr_x64_aot_verify(guest, sizeof guest, guest_pc, artifact,
                              SKR_X64_AOT_MAX_BYTES + 1) == SKR_X64_AOT_MISMATCH);
}

static void check_guest_boundaries(void) {
    const uint8_t memory[] = {0x48, 0x8b, 0x05, 0xf1, 0xff, 0xff, 0xff, 0xc3};
    const uint8_t unsupported[] = {0x90, 0x0f, 0x0b};
    uint8_t artifact[512];
    size_t written;
    assert(skr_x64_aot_build(memory, sizeof memory, guest_pc, artifact, sizeof artifact,
                             &written) == SKR_X64_AOT_OK);
    assert(artifact[32] == sizeof memory - 1 && artifact[40] == 1);
    assert(skr_x64_aot_verify(memory, sizeof memory, guest_pc, artifact, written) ==
           SKR_X64_AOT_OK);
    assert(skr_x64_aot_build(unsupported, sizeof unsupported, guest_pc, artifact,
                             sizeof artifact, &written) == SKR_X64_AOT_UNSUPPORTED_GUEST);
    assert(!written);
    assert(skr_x64_aot_build(unsupported + 1, sizeof unsupported - 1, guest_pc,
                             artifact, sizeof artifact, &written) == SKR_X64_AOT_UNSUPPORTED_GUEST);
    assert(skr_x64_aot_build(guest, sizeof guest, UINT64_MAX, artifact,
                             sizeof artifact, &written) == SKR_X64_AOT_INVALID_ARGUMENT);

    /* The bounded instruction limit is a valid dispatch point. */
    uint8_t long_guest[1024];
    memset(long_guest, 0x90, sizeof long_guest);
    assert(skr_x64_aot_build(long_guest, sizeof long_guest, guest_pc, artifact,
                             sizeof artifact, &written) == SKR_X64_AOT_OK);
    assert(artifact[32] == 64 && artifact[40] == 64);
    assert(skr_x64_aot_verify(long_guest, sizeof long_guest, guest_pc, artifact,
                              written) == SKR_X64_AOT_OK);
}

int main(void) {
    check_deterministic_artifact();
    check_guest_boundaries();
    puts("AMD64 offline AArch64 artifact and fail-closed verification: PASS");
    return 0;
}
