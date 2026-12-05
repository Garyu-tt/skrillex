/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/exoboot_handoff.h"

/* Keep the receiver usable without a hosted C library. */
static int bytes_equal(const uint8_t *left, const void *right, size_t size)
{
    const unsigned char *bytes = right;
    for (size_t i = 0; i < size; ++i)
        if (left[i] != bytes[i]) return 0;
    return 1;
}

int skr_exoboot_machine_path(const uint8_t *slot, size_t size,
                             char path[SKR_EXOBOOT_PATH_CAP])
{
    static const uint8_t tag[] = {0x53,0x4b,0x52,0x48,0x41,0x4e,0x44,0x31,1,0,0,0};
    static const char root[] = "skrillex/machines/";
    if (!slot || !path || size != SKR_EXOBOOT_SLOT_SIZE ||
        !bytes_equal(slot, tag, sizeof tag) || slot[13] || slot[14] || slot[15])
        return 0;
    size_t n = slot[12], prefix = sizeof root - 1;
    if (n <= prefix + 4 || n > prefix + 64 || n >= SKR_EXOBOOT_PATH_CAP)
        return 0;
    const uint8_t *p = slot + 16;
    if (!bytes_equal(p, root, prefix) || !bytes_equal(p + n - 4, ".ini", 4)) return 0;
    for (size_t i=prefix;i<n-4;++i) {
        uint8_t c=p[i];
        if (!((c>='0' && c<='9') || (c>='A' && c<='Z') ||
              (c>='a' && c<='z') || c=='-' || c=='_')) return 0;
    }
    for (size_t i=n;i<SKR_EXOBOOT_PATH_CAP;++i)
        if (p[i]) return 0;
    for (size_t i = 0; i < n; ++i) path[i] = (char)p[i];
    path[n] = '\0';
    return 1;
}
