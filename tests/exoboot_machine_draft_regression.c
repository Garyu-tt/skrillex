/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/exoboot_machine_draft.h"
#include <assert.h>
#include <stdio.h>
#define M "[exoboot-machine-draft-v1]\n"
#define A "arch=x86_64\n"
#define V "vcpus=1\n"
#define R "ram_mib=512\n"
int main(void)
{
    SkrExobootMachineDraft d = {99, 99};
    const char *valid = M A V R;
    assert(skr_exoboot_draft_parse(valid, strlen(valid), &d) == SKR_DRAFT_VALID);
    assert(d.vcpus == 1 && d.ram_mib == 512);
    const char *bad[] = {M A V, M A R, M V R, M A V R V, M A A V R,
        M A "vcpus=0\n" R, M A "vcpus=65\n" R, M A V "ram_mib=65537\n",
        M A V "ram_mib=99999999999\n", M A "vcpus=01\n" R,
        M A "vcpus=-1\n" R, M A V R "gpu=auto\n", M "arch=arm64\n" V R,
        M A V R "[extra]\n", M A V "ram_mib=512\r", M A V "ram_mib=0\n",
        "[exoboot-machine-draft-v1]"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        assert(skr_exoboot_draft_parse(bad[i], strlen(bad[i]), &d) == SKR_DRAFT_INVALID);
        assert(d.vcpus == 1 && d.ram_mib == 512);
    }
    const char *legacy = "[machine]\nram=512\n";
    assert(skr_exoboot_draft_parse(legacy, strlen(legacy), &d) == SKR_DRAFT_OPAQUE);
    const char nul[] = M A V "ram_mib=512\0\n";
    assert(skr_exoboot_draft_parse(nul, sizeof nul - 1, &d) == SKR_DRAFT_INVALID);
    char big[1025];
    memset(big, '\n', sizeof big);
    memcpy(big, valid, strlen(valid));
    assert(skr_exoboot_draft_parse(big, sizeof big, &d) == SKR_DRAFT_INVALID);
    const char *crlf = "[exoboot-machine-draft-v1]\r\narch=x86_64\r\nvcpus=64\r\nram_mib=65536";
    assert(skr_exoboot_draft_parse(crlf, strlen(crlf), &d) == SKR_DRAFT_VALID);
    assert(d.vcpus == 64 && d.ram_mib == 65536);
    unsigned cases = 0;
    for (unsigned cpu = 0; cpu <= 65; ++cpu)
        for (unsigned ram = 0; ram <= 1024; ++ram) {
            SkrExobootMachineDraft request = {cpu, ram};
            assert(skr_exoboot_draft_fits(&request, 1, 512) ==
                   (cpu == 1 && ram > 0 && ram <= 512));
            ++cases;
        }
    assert(!skr_exoboot_draft_fits(&d, 1, 512));
    assert(skr_exoboot_draft_fits(&d, 64, 65536));
    assert(!skr_exoboot_draft_fits(NULL, 64, 65536));
    printf("Machine draft: PASS; 17 malformed profiles, %u resource cases\n", cases);
    return 0;
}
