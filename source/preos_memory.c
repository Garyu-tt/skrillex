/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Optional plain RAM helpers. No MMIO, cache maintenance or platform ownership. */
#include <string.h>

void *memcpy(void *restrict dst, const void *restrict src, size_t size) {
    unsigned char *destination = dst;
    const unsigned char *source = src;
    for (size_t i = 0; i < size; ++i)
        destination[i] = source[i];
    return dst;
}

void *memset(void *dst, int value, size_t size) {
    unsigned char *destination = dst;
    for (size_t i = 0; i < size; ++i)
        destination[i] = (unsigned char)value;
    return dst;
}

int memcmp(const void *left, const void *right, size_t size) {
    const unsigned char *a = left;
    const unsigned char *b = right;
    for (size_t i = 0; i < size; ++i)
        if (a[i] != b[i])
            return (int)a[i] - (int)b[i];
    return 0;
}
