/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The four functions the compiler may call by itself. Built without LTO and
 * without loop idiom recognition, so none of them calls itself. */
#include <stddef.h>
#include <stdint.h>

typedef uint8_t Block __attribute__((vector_size(16), aligned(1), may_alias));
typedef uint64_t Word __attribute__((aligned(1), may_alias));
typedef uint32_t Half __attribute__((aligned(1), may_alias));

void *memcpy(void *restrict to, const void *restrict from, size_t size) {
    uint8_t *d = to;
    const uint8_t *s = from;
    if (size >= 16) {
        const Block last = *(const Block *)(s + size - 16);
        for (size_t i = 0; i + 16 < size; i += 16) *(Block *)(d + i) = *(const Block *)(s + i);
        *(Block *)(d + size - 16) = last;
    } else if (size >= 8) {
        const Word first = *(const Word *)s, last = *(const Word *)(s + size - 8);
        *(Word *)d = first;
        *(Word *)(d + size - 8) = last;
    } else if (size >= 4) {
        const Half first = *(const Half *)s, last = *(const Half *)(s + size - 4);
        *(Half *)d = first;
        *(Half *)(d + size - 4) = last;
    } else {
        for (size_t i = 0; i < size; ++i) d[i] = s[i];
    }
    return to;
}

void *memmove(void *to, const void *from, size_t size) {
    uint8_t *d = to;
    const uint8_t *s = from;
    if ((uintptr_t)d - (uintptr_t)s >= size) { /* forward is safe */
        size_t i = 0;
        for (; i + 16 <= size; i += 16) {
            const Block b = *(const Block *)(s + i);
            *(Block *)(d + i) = b;
        }
        for (; i < size; ++i) d[i] = s[i];
    } else {
        while (size >= 16) {
            size -= 16;
            const Block b = *(const Block *)(s + size);
            *(Block *)(d + size) = b;
        }
        while (size) { --size; d[size] = s[size]; }
    }
    return to;
}

void *memset(void *to, int value, size_t size) {
    uint8_t *d = to;
    const uint8_t v = (uint8_t)value;
    if (size >= 16) {
        const Block b = {v, v, v, v, v, v, v, v, v, v, v, v, v, v, v, v};
        for (size_t i = 0; i + 16 < size; i += 16) *(Block *)(d + i) = b;
        *(Block *)(d + size - 16) = b;
    } else {
        for (size_t i = 0; i < size; ++i) d[i] = v;
    }
    return to;
}

int memcmp(const void *left, const void *right, size_t size) {
    const uint8_t *a = left, *b = right;
    size_t i = 0;
    for (; i + 8 <= size; i += 8) {
        const Word x = *(const Word *)(a + i), y = *(const Word *)(b + i);
        if (x != y) /* little endian: order by the first byte that differs */
            return __builtin_bswap64(x) < __builtin_bswap64(y) ? -1 : 1;
    }
    for (; i < size; ++i)
        if (a[i] != b[i]) return a[i] - b[i];
    return 0;
}
