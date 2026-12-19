/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct.h"
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static const uint32_t accepted_native_words[SKR_LINUX_DIRECT_REPORT_WORDS] = {
    0x34524b53,0x00000001,0x00000057,0x00000010,0x0000000e,0x00000001,
    0x00000001,0x0000037f,0x000927c0,0x000846c8,0x00000000,0x0000292d,
    0x00000006,0x00000001,0x00000000,0x00000001,0x00000001,0x0000000e,
    0x00000001,0x00000000,0x01000000,0x00000000,0x00000000,0x00000000,
    0x00000000,0x00000000,0x00000000,0x00000000,0x00000000,0x00000000,
    0x04b807f5,0x00000000,0x04ba0d50,0x00000000,0x00000046,0x01c38349,
    0x464c457f,0x464c457f,0x01000000,0x00000000,0xd540850b,0xfbf1beba,
    0x3ded6b29,0x65b9d024,0x9b23fbcb,0x3e90e7dc,0x0845ac7a,0xd86bc861,
    0x1d4f4689,0x3301bd15,0xc214524d,0xab0e44c3,0x3d79cf54,0x9bc0bb14,
    0x711ab222,0x4b548d40,0x01088200,0x00004000,0x01084200,0x00004200,
    0x01000000,0x02084200,0x03be2000,0x04be2000,0x04c00000,0x000000d1,
    0x04c000d1,0x00000000,0x05000000,0x05000000,0x00000000,0x0009f000,
    0x0009f000,0x00100000,0x00100000,0x05000000,0x00070000,0x00071000,
    0x00072000,0x00073000,0x0008f000,0x00090000,0x00091000,0x00000000,
    0x00000000,0x00000000,0x00000000
};

static void refresh_crc(SkrLinuxDirectReport *report) {
    report->words[SKR_LD_R_CRC32C] = skr_linux_direct_report_crc32c(
        report->words, SKR_LINUX_DIRECT_REPORT_CRC_WORD);
}

int main(void) {
    assert(SKR_LINUX_DIRECT_F_REFERENCE_PASS_MASK == UINT32_C(0x1ff));
    assert(SKR_LINUX_DIRECT_F_NATIVE_PASS_MASK == UINT32_C(0x37f));
    assert(SKR_X64_RUN_REFERENCE == 0 && SKR_X64_RUN_NATIVE == 1);

    SkrLinuxDirectReport accepted;
    memcpy(accepted.words, accepted_native_words, sizeof accepted.words);
    refresh_crc(&accepted);
    assert(skr_linux_direct_report_valid(&accepted));
    assert(skr_linux_direct_report_passed(&accepted));

    SkrLinuxDirectReport reference_mode = accepted;
    reference_mode.words[SKR_LD_R_RUN_MODE] = SKR_X64_RUN_REFERENCE;
    refresh_crc(&reference_mode);
    assert(skr_linux_direct_report_valid(&reference_mode));
    assert(!skr_linux_direct_report_passed(&reference_mode));

    SkrLinuxDirectReport reference_flags = accepted;
    reference_flags.words[SKR_LD_R_FLAGS] =
        SKR_LINUX_DIRECT_F_REFERENCE_PASS_MASK;
    refresh_crc(&reference_flags);
    assert(skr_linux_direct_report_valid(&reference_flags));
    assert(!skr_linux_direct_report_passed(&reference_flags));

    SkrLinuxDirectReport mixed = accepted;
    mixed.words[SKR_LD_R_FLAGS] |= SKR_LINUX_DIRECT_F_REFERENCE;
    refresh_crc(&mixed);
    assert(skr_linux_direct_report_valid(&mixed));
    assert(!skr_linux_direct_report_passed(&mixed));

    puts("Linux direct native report mode and flags: PASS");
    return 0;
}
