/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/exoboot_machine_draft.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define M1 "[exoboot-machine-draft-v1]\n"
#define M2 "[exoboot-machine-draft-v2]\n"
#define A "arch=x86_64\n"
#define V "vcpus=1\n"
#define R "ram_mib=512\n"
#define SD "system_disk=exoboot/disks/ubuntu.raw\n"
#define SW "system_access=existing-writable\n"
#define OI "optical_iso=exoboot/iso/ubuntu-24.04.5-live-server-amd64.iso\n"
#define ON "optical_iso=none\n"
#define OR "optical_access=readonly\n"
#define NN "optical_access=none\n"
#define BS "boot=system\n"
#define BO "boot=optical\n"

static void unchanged_status(const char *bytes, size_t length,
                             SkrExobootDraftStatus status)
{
    SkrExobootMachineDraft output, before;
    memset(&output, 0xa5, sizeof output);
    before = output;
    assert(skr_exoboot_draft_parse(bytes, length, &output) == status);
    assert(!memcmp(&output, &before, sizeof output));
}

static unsigned check_paths(void)
{
    unsigned rejected = 0;
    const char *disk_ok[] = {
        "exoboot/disks/ubuntu.raw",
        "exoboot/disks/releases/ubuntu-24.04_amd64.raw",
        "exoboot/disks/a1/b2/c3.raw",
    };
    const char *iso_ok[] = {
        "exoboot/iso/ubuntu.iso",
        "exoboot/iso/releases/ubuntu-24.04.5-live-server-amd64.iso",
    };
    for (size_t i = 0; i < sizeof disk_ok / sizeof disk_ok[0]; ++i) {
        assert(skr_exoboot_media_path_valid(disk_ok[i], strlen(disk_ok[i]),
                                            SKR_DRAFT_MEDIA_SYSTEM));
        assert(!skr_exoboot_media_path_valid(disk_ok[i], strlen(disk_ok[i]),
                                             SKR_DRAFT_MEDIA_OPTICAL));
        ++rejected;
    }
    for (size_t i = 0; i < sizeof iso_ok / sizeof iso_ok[0]; ++i) {
        assert(skr_exoboot_media_path_valid(iso_ok[i], strlen(iso_ok[i]),
                                            SKR_DRAFT_MEDIA_OPTICAL));
        assert(!skr_exoboot_media_path_valid(iso_ok[i], strlen(iso_ok[i]),
                                             SKR_DRAFT_MEDIA_SYSTEM));
        ++rejected;
    }
    const char *bad[] = {
        "", "none", "/exoboot/disks/a.raw", "C:/exoboot/disks/a.raw",
        "exoboot\\disks\\a.raw", "exoboot/disks/a.qcow2",
        "exoboot/disks/a.RAW", "exoboot/disks/.raw",
        "exoboot/disks/.hidden.raw", "exoboot/disks/_hidden.raw",
        "exoboot/disks/a//b.raw", "exoboot/disks/a/./b.raw",
        "exoboot/disks/a/../b.raw", "exoboot/disks/a%2fb.raw",
        "exoboot/disks/a:b.raw", "other/disks/a.raw",
        "exoboot/disks/a.raw/", "exoboot/disks/a\nb.raw",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        assert(!skr_exoboot_media_path_valid(bad[i], strlen(bad[i]),
                                             SKR_DRAFT_MEDIA_SYSTEM));
        ++rejected;
    }
    assert(!skr_exoboot_media_path_valid(NULL, 1, SKR_DRAFT_MEDIA_SYSTEM));
    ++rejected;
    assert(!skr_exoboot_media_path_valid("exoboot/disks/a.raw", 20,
                                         (SkrExobootMediaKind)99));
    ++rejected;

    char character_case[] = "exoboot/disks/aXb.raw";
    for (unsigned value = 0; value <= 255; ++value) {
        character_case[15] = (char)value;
        int allowed = (value >= 'a' && value <= 'z') ||
            (value >= 'A' && value <= 'Z') ||
            (value >= '0' && value <= '9') || value == '.' || value == '_' ||
            value == '-' || value == '/';
        assert(skr_exoboot_media_path_valid(character_case,
                                             sizeof character_case - 1,
                                             SKR_DRAFT_MEDIA_SYSTEM) == allowed);
        if (!allowed) ++rejected;
    }

    char longest[SKR_EXOBOOT_MEDIA_PATH_MAX];
    memset(longest, 'a', sizeof longest);
    memcpy(longest, "exoboot/disks/", 14);
    memcpy(longest + sizeof longest - 1 - 4, ".raw", 4);
    assert(skr_exoboot_media_path_valid(longest, sizeof longest - 1,
                                        SKR_DRAFT_MEDIA_SYSTEM));
    char too_long[SKR_EXOBOOT_MEDIA_PATH_MAX];
    memset(too_long, 'a', sizeof too_long);
    memcpy(too_long, "exoboot/disks/", 14);
    memcpy(too_long + sizeof too_long - 4, ".raw", 4);
    assert(!skr_exoboot_media_path_valid(too_long, sizeof too_long,
                                         SKR_DRAFT_MEDIA_SYSTEM));
    ++rejected;
    assert(rejected == 216);
    return rejected;
}

static void check_v2_boundaries(void)
{
    const char *fields[] = {A, V, R, SD, SW, OI, OR, BO};
    char bytes[1025];
    SkrExobootMachineDraft d;
    for (size_t duplicate = 0; duplicate < 8; ++duplicate) {
        for (size_t position = 0; position <= 8; ++position) {
            size_t used = strlen(M2);
            memcpy(bytes, M2, used);
            for (size_t i = 0; i <= 8; ++i) {
                if (i == position) {
                    size_t n = strlen(fields[duplicate]);
                    memcpy(bytes + used, fields[duplicate], n);
                    used += n;
                }
                if (i < 8) {
                    size_t n = strlen(fields[i]);
                    memcpy(bytes + used, fields[i], n);
                    used += n;
                }
            }
            unchanged_status(bytes, used, SKR_DRAFT_INVALID);
        }
    }
    for (size_t disk_n = 191; disk_n <= 192; ++disk_n) {
        for (size_t iso_n = 191; iso_n <= 192; ++iso_n) {
            char disk[193], iso[193];
            memset(disk, 'a', disk_n);
            memcpy(disk, "exoboot/disks/", 14);
            memcpy(disk + disk_n - 4, ".raw", 4);
            disk[disk_n] = '\0';
            memset(iso, 'b', iso_n);
            memcpy(iso, "exoboot/iso/", 12);
            memcpy(iso + iso_n - 4, ".iso", 4);
            iso[iso_n] = '\0';
            int written = snprintf(bytes, sizeof bytes, M2 A V R
                                   "system_disk=%s\n" SW
                                   "optical_iso=%s\n" OR BO, disk, iso);
            assert(written > 0 && (size_t)written < sizeof bytes);
            if (disk_n == 192 || iso_n == 192) {
                unchanged_status(bytes, (size_t)written, SKR_DRAFT_INVALID);
            } else {
                assert(skr_exoboot_draft_parse(bytes, (size_t)written, &d) == SKR_DRAFT_VALID);
                assert(!strcmp(d.system_disk, disk) && !strcmp(d.optical_iso, iso));
                memset(bytes + written, '\n', sizeof bytes - (size_t)written);
                assert(skr_exoboot_draft_parse(bytes, 1024, &d) == SKR_DRAFT_VALID);
                assert(!strcmp(d.system_disk, disk) && !strcmp(d.optical_iso, iso));
                unchanged_status(bytes, 1025, SKR_DRAFT_INVALID);
            }
        }
    }
}

int main(void)
{
    check_v2_boundaries();
    const unsigned path_rejections = check_paths();

    SkrExobootMachineDraft d;
    memset(&d, 0xa5, sizeof d);
    const char *v1 = M1 A V R;
    assert(skr_exoboot_draft_parse(v1, strlen(v1), &d) == SKR_DRAFT_VALID);
    assert(d.vcpus == 1 && d.ram_mib == 512 && d.format_version == 1);
    assert(d.boot == SKR_DRAFT_BOOT_UNSPECIFIED && !d.system_writable &&
           !d.optical_present && !d.optical_readonly &&
           !d.system_disk[0] && !d.optical_iso[0]);

    const char *v1_bad[] = {
        M1 A V, M1 A R, M1 V R, M1 A V R V, M1 A A V R,
        M1 A "vcpus=0\n" R, M1 A "vcpus=65\n" R,
        M1 A V "ram_mib=65537\n", M1 A V "ram_mib=99999999999\n",
        M1 A "vcpus=01\n" R, M1 A "vcpus=-1\n" R,
        M1 A V R "gpu=auto\n", M1 "arch=arm64\n" V R,
        M1 A V R "[extra]\n", M1 A V "ram_mib=512\r",
        M1 A V "ram_mib=0\n", M1 A V R SD,
        "[exoboot-machine-draft-v1]",
    };
    for (size_t i = 0; i < sizeof v1_bad / sizeof v1_bad[0]; ++i)
        unchanged_status(v1_bad[i], strlen(v1_bad[i]), SKR_DRAFT_INVALID);
    const char v1_nul[] = M1 A V "ram_mib=512\0\n";
    unchanged_status(v1_nul, sizeof v1_nul - 1, SKR_DRAFT_INVALID);
    const char *v1_crlf =
        "[exoboot-machine-draft-v1]\r\narch=x86_64\r\nvcpus=64\r\nram_mib=65536";
    assert(skr_exoboot_draft_parse(v1_crlf, strlen(v1_crlf), &d) ==
           SKR_DRAFT_VALID);
    assert(d.vcpus == 64 && d.ram_mib == 65536 && d.format_version == 1);

    const char *disk_only = M2 A V R SD SW ON NN BS;
    assert(skr_exoboot_draft_parse(disk_only, strlen(disk_only), &d) ==
           SKR_DRAFT_VALID);
    assert(d.format_version == 2 && d.vcpus == 1 && d.ram_mib == 512);
    assert(d.boot == SKR_DRAFT_BOOT_SYSTEM && d.system_writable &&
           !d.optical_present && !d.optical_readonly);
    assert(!strcmp(d.system_disk, "exoboot/disks/ubuntu.raw"));
    assert(!d.optical_iso[0]);

    const char *installer = M2 SD OI BO A SW OR R V;
    assert(skr_exoboot_draft_parse(installer, strlen(installer), &d) ==
           SKR_DRAFT_VALID);
    assert(d.format_version == 2 && d.boot == SKR_DRAFT_BOOT_OPTICAL &&
           d.system_writable && d.optical_present && d.optical_readonly);
    assert(!strcmp(d.system_disk, "exoboot/disks/ubuntu.raw"));
    assert(!strcmp(d.optical_iso,
                   "exoboot/iso/ubuntu-24.04.5-live-server-amd64.iso"));

    const char *installed_with_iso = M2 A V R SD SW OI OR BS;
    assert(skr_exoboot_draft_parse(installed_with_iso,
                                   strlen(installed_with_iso), &d) ==
           SKR_DRAFT_VALID);
    assert(d.boot == SKR_DRAFT_BOOT_SYSTEM && d.optical_present);

    const char *v2_crlf =
        "[exoboot-machine-draft-v2]\r\narch=x86_64\r\nvcpus=2\r\n"
        "ram_mib=1024\r\nsystem_disk=exoboot/disks/u.raw\r\n"
        "system_access=existing-writable\r\noptical_iso=none\r\n"
        "optical_access=none\r\nboot=system";
    assert(skr_exoboot_draft_parse(v2_crlf, strlen(v2_crlf), &d) ==
           SKR_DRAFT_VALID);
    assert(d.vcpus == 2 && d.ram_mib == 1024 && d.format_version == 2);

    const char *v2_bad[] = {
        M2 V R SD SW ON NN BS,
        M2 A R SD SW ON NN BS,
        M2 A V SD SW ON NN BS,
        M2 A V R SW ON NN BS,
        M2 A V R SD ON NN BS,
        M2 A V R SD SW NN BS,
        M2 A V R SD SW ON BS,
        M2 A V R SD SW ON NN,
        M2 A V R SD SD SW ON NN BS,
        M2 A V R "system_disk=/exoboot/disks/u.raw\n" SW ON NN BS,
        M2 A V R "system_disk=exoboot/disks/../u.raw\n" SW ON NN BS,
        M2 A V R "system_disk=exoboot\\disks\\u.raw\n" SW ON NN BS,
        M2 A V R "system_disk=exoboot/disks/u.qcow2\n" SW ON NN BS,
        M2 A V R SD "system_access=create\n" ON NN BS,
        M2 A V R SD "system_access=format\n" ON NN BS,
        M2 A V R SD "system_access=overwrite\n" ON NN BS,
        M2 A V R SD SW "optical_iso=/exoboot/iso/u.iso\n" OR BS,
        M2 A V R SD SW "optical_iso=exoboot/iso/../u.iso\n" OR BS,
        M2 A V R SD SW OI "optical_access=writable\n" BS,
        M2 A V R SD SW ON OR BS,
        M2 A V R SD SW OI NN BS,
        M2 A V R SD SW ON NN BO,
        M2 A V R SD SW ON NN "boot=network\n",
        M2 A V R SD SW ON NN BS "create=true\n",
        M2 A V R SD SW ON NN BS "format=true\n",
        M2 A V R SD SW ON NN BS "overwrite=true\n",
        M2 "arch=arm64\n" V R SD SW ON NN BS,
        M2 A "vcpus=0\n" R SD SW ON NN BS,
        M2 A V "ram_mib=0\n" SD SW ON NN BS,
        M2 A V R SD SW ON NN "boot=system\r",
    };
    for (size_t i = 0; i < sizeof v2_bad / sizeof v2_bad[0]; ++i)
        unchanged_status(v2_bad[i], strlen(v2_bad[i]), SKR_DRAFT_INVALID);
    const char v2_nul[] = M2 A V R
        "system_disk=exoboot/disks/u.raw\0x\n" SW ON NN BS;
    unchanged_status(v2_nul, sizeof v2_nul - 1, SKR_DRAFT_INVALID);

    char big[1025];
    memset(big, '\n', sizeof big);
    memcpy(big, disk_only, strlen(disk_only));
    unchanged_status(big, sizeof big, SKR_DRAFT_INVALID);
    const char *legacy = "[machine]\nram=512\n";
    unchanged_status(legacy, strlen(legacy), SKR_DRAFT_OPAQUE);
    const char *future = "[exoboot-machine-draft-v3]\narch=x86_64\n";
    unchanged_status(future, strlen(future), SKR_DRAFT_OPAQUE);
    assert(skr_exoboot_draft_parse(NULL, 0, &d) == SKR_DRAFT_OPAQUE);
    assert(skr_exoboot_draft_parse(v1, strlen(v1), NULL) == SKR_DRAFT_OPAQUE);

    unsigned cases = 0;
    for (unsigned cpu = 0; cpu <= 65; ++cpu)
        for (unsigned ram = 0; ram <= 1024; ++ram) {
            SkrExobootMachineDraft request = {.vcpus = cpu, .ram_mib = ram};
            assert(skr_exoboot_draft_fits(&request, 1, 512) ==
                   (cpu == 1 && ram > 0 && ram <= 512));
            ++cases;
        }
    assert(!skr_exoboot_draft_fits(&d, 1, 512));
    assert(skr_exoboot_draft_fits(&d, 64, 65536));
    assert(!skr_exoboot_draft_fits(NULL, 64, 65536));
    const size_t v1_invalid = sizeof v1_bad / sizeof v1_bad[0] + 1;
    const size_t v2_invalid = sizeof v2_bad / sizeof v2_bad[0] + 2;
    printf("Machine drafts v1/v2: PASS; valid=6 invalid=%zu (v1=%zu v2=%zu) "
           "opaque=4 path-rejections=%u resource-cases=%u\n",
           v1_invalid + v2_invalid, v1_invalid, v2_invalid,
           path_rejections, cases);
    return 0;
}
