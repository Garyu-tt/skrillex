/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Test-only freestanding symbols. Never link these into a target firmware. */
#include <stddef.h>
#include <string.h>

int memcmp(const void *left, const void *right, size_t length)
{
    const unsigned char *a = left, *b = right;
    for (size_t i = 0; i < length; ++i) {
        if (a[i] != b[i])
            return (int)a[i] - (int)b[i];
    }
    return 0;
}

void *memcpy(void *restrict target, const void *restrict source, size_t length)
{
    unsigned char *to = target;
    const unsigned char *from = source;
    for (size_t i = 0; i < length; ++i)
        to[i] = from[i];
    return target;
}
