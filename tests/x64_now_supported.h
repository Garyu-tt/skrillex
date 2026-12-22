#ifndef SKR_TEST_X64_NOW_SUPPORTED_H
#define SKR_TEST_X64_NOW_SUPPORTED_H
/* Encodings that older suites required to be refused and that are implemented now.
 * Their behaviour was compared with a real x86-64 CPU by x64_isa_lab (the 67 RIP-relative
 * one only by its own check in the mmu-controls suite). Everything else must stay refused. */
#include "../source/x64_lift_internal.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static const char *const skr_now_supported[] = {
    "0f18c8",
    "0fd4c8",
    "0fdac1",
    "410f20d7",
    "480f1ec8",
    "640f1200",
    "640f1600",
    "640f2802",
    "640f2900",
    "640fae0a",
    "6448ff28",
    "64660f1200",
    "64660f6e00",
    "64660f6f00",
    "64660f7f02",
    "64660faf11",
    "64f30f7e00",
    "650f1200",
    "650f1600",
    "650f2802",
    "650f2900",
    "65660f1600",
    "65660f6f00",
    "65660f7f02",
    "65660faf11",
    "65660fd600",
    "65678908",
    "65f30f7e00",
    "660f7fc0",
    "660fd6c0",
    "66415c",
    "66480f6e00",
    "66480fd600",
    "66480fd7c0",
    "6665ff00",
    "670f1200",
    "670f1600",
    "670f2802",
    "670f2900",
    "670fae12",
    "670fbd02",
    "67418044240501",
    "67418074245006",
    "67660f1200",
    "67660f6e00",
    "67660f6f00",
    "67660f7f02",
    "6783253350c4fffe",
    "678911",
    "678b00",
    "678b11",
    "67d902",
    "67db2a",
    "67db3a",
    "67dd02",
    "67f30f7e00",
    "67f757a4",
    "67ff10",
    "d3d0",
    "d3d8",
    "f048f757a4",
    "f064ff03",
    "f065ff00",
    "f066ff03",
    "f2480f1ec8",
    "f30f1e08",
    "f30f1e4801",
    "f30f1e8800000000",
    "f30f1ec0",
    "f30f1ed0",
    "f33e0f1ec8",
    "f3480f1ef8",
    "f3640f1ec8",
    "f3650f1ec8",
    "f3660f1ec8",
    "f3670f1ec8"
};

/* 1 if code[0..size) is one of them (zero padding allowed); also checks it is accepted. */
static __attribute__((unused)) int now_supported(const uint8_t *code, size_t size) {
    for (size_t i = 0; i < sizeof skr_now_supported / sizeof skr_now_supported[0]; ++i) {
        const char *hex = skr_now_supported[i];
        const size_t length = strlen(hex) / 2;
        if (length > size) continue;
        size_t at = 0;
        for (; at < length; ++at) {
            const char pair[3] = {hex[2 * at], hex[2 * at + 1], 0};
            if (code[at] != (uint8_t)strtoul(pair, NULL, 16)) break;
        }
        if (at != length) continue;
        while (at < size && !code[at]) ++at;
        if (at != size) continue;
        static UsirProgram program;
        static int ready;
        if (!ready) { usir_program_init(&program); ready = 1; }
        usir_program_reset(&program);
        SkrX64LiftResult lift;
        assert(skr_x64_decode_system(code, length, 0).opcode != SKR_X64_SYSTEM_NONE ||
               skr_x64_lift_system_block(code, length, 0x1000, 1, &program, &lift) == USIR_STATUS_OK);
        return 1;
    }
    return 0;
}
#endif
