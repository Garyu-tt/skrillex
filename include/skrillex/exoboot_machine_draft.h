/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKR_EXOBOOT_MACHINE_DRAFT_H
#define SKR_EXOBOOT_MACHINE_DRAFT_H
#include <stddef.h>
#include <string.h>

typedef struct SkrExobootMachineDraft {
    unsigned vcpus, ram_mib;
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

/* Caller supplies the entire file, not a prefix. Output is unchanged on failure. */
static inline SkrExobootDraftStatus skr_exoboot_draft_parse(
    const char *bytes, size_t length, SkrExobootMachineDraft *out)
{
    static const char marker[] = "[exoboot-machine-draft-v1]";
    size_t pos = sizeof marker - 1;
    if (!bytes || !out || length < pos || memcmp(bytes, marker, pos))
        return SKR_DRAFT_OPAQUE;
    if (length > 1024 || pos == length) return SKR_DRAFT_INVALID;
    if (bytes[pos] == '\r') ++pos;
    if (pos == length || bytes[pos++] != '\n') return SKR_DRAFT_INVALID;
    SkrExobootMachineDraft tmp = {0, 0};
    unsigned seen = 0;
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
        unsigned bit;
        if (n == 11 && !memcmp(line, "arch=x86_64", 11)) bit = 1;
        else if (n > 6 && !memcmp(line, "vcpus=", 6) &&
                 skr_draft_number(line + 6, n - 6, 64, &tmp.vcpus)) bit = 2;
        else if (n > 8 && !memcmp(line, "ram_mib=", 8) &&
                 skr_draft_number(line + 8, n - 8, 65536, &tmp.ram_mib)) bit = 4;
        else return SKR_DRAFT_INVALID;
        if (seen & bit) return SKR_DRAFT_INVALID;
        seen |= bit;
    }
    if (seen != 7) return SKR_DRAFT_INVALID;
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
