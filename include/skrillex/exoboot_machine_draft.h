/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKR_EXOBOOT_MACHINE_DRAFT_H
#define SKR_EXOBOOT_MACHINE_DRAFT_H
#include <stddef.h>
#include <string.h>

#define SKR_EXOBOOT_MEDIA_PATH_MAX 192

typedef enum SkrExobootBootPolicy {
    SKR_DRAFT_BOOT_UNSPECIFIED = 0,
    SKR_DRAFT_BOOT_SYSTEM,
    SKR_DRAFT_BOOT_OPTICAL
} SkrExobootBootPolicy;
typedef enum SkrExobootMediaKind {
    SKR_DRAFT_MEDIA_SYSTEM = 1,
    SKR_DRAFT_MEDIA_OPTICAL
} SkrExobootMediaKind;
typedef struct SkrExobootMachineDraft {
    unsigned vcpus, ram_mib;
    unsigned format_version;
    SkrExobootBootPolicy boot;
    unsigned system_writable, optical_present, optical_readonly;
    char system_disk[SKR_EXOBOOT_MEDIA_PATH_MAX];
    char optical_iso[SKR_EXOBOOT_MEDIA_PATH_MAX];
} SkrExobootMachineDraft;
typedef enum SkrExobootDraftStatus {
    SKR_DRAFT_OPAQUE, SKR_DRAFT_INVALID, SKR_DRAFT_VALID
} SkrExobootDraftStatus;

static inline int skr_draft_number(const char *s, size_t n, unsigned limit,
                                   unsigned *result)
{
    unsigned v = 0;
    if (!n || n > 5 || s[0] == '0') return 0;
    for (size_t i = 0; i < n; ++i) {
        if (s[i] < '0' || s[i] > '9') return 0;
        unsigned digit = (unsigned)(s[i] - '0');
        if (v > limit / 10 || (v == limit / 10 && digit > limit % 10)) return 0;
        v = v * 10 + digit;
    }
    *result = v;
    return 1;
}

static inline int skr_draft_path_character(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
}

static inline int skr_draft_path_segment(const char *s, size_t n)
{
    if (!n || !((s[0] >= 'a' && s[0] <= 'z') ||
                (s[0] >= 'A' && s[0] <= 'Z') ||
                (s[0] >= '0' && s[0] <= '9')) ||
        !((s[n - 1] >= 'a' && s[n - 1] <= 'z') ||
          (s[n - 1] >= 'A' && s[n - 1] <= 'Z') ||
          (s[n - 1] >= '0' && s[n - 1] <= '9')))
        return 0;
    for (size_t i = 0; i < n; ++i)
        if (!skr_draft_path_character(s[i])) return 0;
    return 1;
}

/* Paths are relative identifiers for files that must already exist. This
 * syntax cannot request creation, truncation, formatting or block devices. */
static inline int skr_exoboot_media_path_valid(const char *s, size_t n,
                                               SkrExobootMediaKind kind)
{
    static const char disk_prefix[] = "exoboot/disks/";
    static const char iso_prefix[] = "exoboot/iso/";
    static const char disk_suffix[] = ".raw";
    static const char iso_suffix[] = ".iso";
    const char *prefix, *suffix;
    size_t prefix_n, suffix_n;
    if (kind == SKR_DRAFT_MEDIA_SYSTEM) {
        prefix = disk_prefix; prefix_n = sizeof disk_prefix - 1;
        suffix = disk_suffix; suffix_n = sizeof disk_suffix - 1;
    } else if (kind == SKR_DRAFT_MEDIA_OPTICAL) {
        prefix = iso_prefix; prefix_n = sizeof iso_prefix - 1;
        suffix = iso_suffix; suffix_n = sizeof iso_suffix - 1;
    } else return 0;
    if (!s || n >= SKR_EXOBOOT_MEDIA_PATH_MAX ||
        n <= prefix_n + suffix_n || memcmp(s, prefix, prefix_n) ||
        memcmp(s + n - suffix_n, suffix, suffix_n))
        return 0;
    size_t segment = prefix_n;
    for (size_t i = prefix_n; i <= n; ++i) {
        if (i == n || s[i] == '/') {
            if (!skr_draft_path_segment(s + segment, i - segment)) return 0;
            segment = i + 1;
        } else if (!skr_draft_path_character(s[i])) return 0;
    }
    return 1;
}

/* Caller supplies the entire file, not a prefix. Output is unchanged on failure. */
static inline SkrExobootDraftStatus skr_exoboot_draft_parse(
    const char *bytes, size_t length, SkrExobootMachineDraft *out)
{
    static const char marker_v1[] = "[exoboot-machine-draft-v1]";
    static const char marker_v2[] = "[exoboot-machine-draft-v2]";
    size_t pos;
    unsigned version;
    if (!bytes || !out)
        return SKR_DRAFT_OPAQUE;
    if (length >= sizeof marker_v1 - 1 &&
        !memcmp(bytes, marker_v1, sizeof marker_v1 - 1)) {
        version = 1;
        pos = sizeof marker_v1 - 1;
    } else if (length >= sizeof marker_v2 - 1 &&
               !memcmp(bytes, marker_v2, sizeof marker_v2 - 1)) {
        version = 2;
        pos = sizeof marker_v2 - 1;
    } else return SKR_DRAFT_OPAQUE;
    if (length > 1024 || pos == length) return SKR_DRAFT_INVALID;
    if (bytes[pos] == '\r') ++pos;
    if (pos == length || bytes[pos++] != '\n') return SKR_DRAFT_INVALID;
    SkrExobootMachineDraft tmp = {0};
    tmp.format_version = version;
    unsigned seen = 0;
    unsigned optical_access = 0;
    while (pos < length) {
        const char *line = bytes + pos;
        size_t start = pos;
        while (pos < length && bytes[pos] != '\n') ++pos;
        size_t n = pos - start;
        if (pos < length) {
            if (n && line[n - 1] == '\r') --n;
            ++pos;
        }
        if (!n) continue;
        unsigned bit = 0;
        if (n == 11 && !memcmp(line, "arch=x86_64", 11)) bit = 1;
        else if (n > 6 && !memcmp(line, "vcpus=", 6) &&
                 skr_draft_number(line + 6, n - 6, 64, &tmp.vcpus)) bit = 2;
        else if (n > 8 && !memcmp(line, "ram_mib=", 8) &&
                 skr_draft_number(line + 8, n - 8, 65536, &tmp.ram_mib)) bit = 4;
        else if (version == 2 && n > 12 && !memcmp(line, "system_disk=", 12) &&
                 skr_exoboot_media_path_valid(line + 12, n - 12,
                                              SKR_DRAFT_MEDIA_SYSTEM)) {
            bit = 8;
            memcpy(tmp.system_disk, line + 12, n - 12);
            tmp.system_disk[n - 12] = '\0';
        } else if (version == 2 &&
                   n == sizeof "system_access=existing-writable" - 1 &&
                   !memcmp(line, "system_access=existing-writable", n)) {
            bit = 16;
            tmp.system_writable = 1;
        } else if (version == 2 && n > 12 &&
                   !memcmp(line, "optical_iso=", 12)) {
            bit = 32;
            if (n == sizeof "optical_iso=none" - 1 &&
                !memcmp(line, "optical_iso=none", n)) {
                tmp.optical_present = 0;
            } else if (skr_exoboot_media_path_valid(line + 12, n - 12,
                                                    SKR_DRAFT_MEDIA_OPTICAL)) {
                tmp.optical_present = 1;
                memcpy(tmp.optical_iso, line + 12, n - 12);
                tmp.optical_iso[n - 12] = '\0';
            } else return SKR_DRAFT_INVALID;
        } else if (version == 2 &&
                   n == sizeof "optical_access=none" - 1 &&
                   !memcmp(line, "optical_access=none", n)) {
            bit = 64;
            optical_access = 1;
        } else if (version == 2 &&
                   n == sizeof "optical_access=readonly" - 1 &&
                   !memcmp(line, "optical_access=readonly", n)) {
            bit = 64;
            optical_access = 2;
            tmp.optical_readonly = 1;
        } else if (version == 2 &&
                   n == sizeof "boot=system" - 1 &&
                   !memcmp(line, "boot=system", n)) {
            bit = 128;
            tmp.boot = SKR_DRAFT_BOOT_SYSTEM;
        } else if (version == 2 &&
                   n == sizeof "boot=optical" - 1 &&
                   !memcmp(line, "boot=optical", n)) {
            bit = 128;
            tmp.boot = SKR_DRAFT_BOOT_OPTICAL;
        }
        else return SKR_DRAFT_INVALID;
        if (seen & bit) return SKR_DRAFT_INVALID;
        seen |= bit;
    }
    if (version == 1) {
        if (seen != 7) return SKR_DRAFT_INVALID;
    } else if (seen != 255 || !tmp.system_writable ||
               tmp.optical_present != (optical_access == 2) ||
               (!tmp.optical_present && optical_access != 1) ||
               (tmp.boot == SKR_DRAFT_BOOT_OPTICAL && !tmp.optical_present)) {
        return SKR_DRAFT_INVALID;
    }
    *out = tmp;
    return SKR_DRAFT_VALID;
}

/* Limits come from the selected backend and available guest RAM, not UI maxima.
 * This checks a request; it does not allocate resources or start execution. */
static inline int skr_exoboot_draft_fits(const SkrExobootMachineDraft *draft,
                                        unsigned max_vcpus, unsigned max_ram_mib)
{
    return draft && draft->vcpus && draft->vcpus <= 64 &&
        draft->vcpus <= max_vcpus && draft->ram_mib &&
        draft->ram_mib <= 65536 && draft->ram_mib <= max_ram_mib;
}
#endif
