/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKR_DIAGNOSTIC_TEXT_H
#define SKR_DIAGNOSTIC_TEXT_H
#include <limits.h>
#include <stddef.h>

static inline size_t skr_diag_append(char *out, size_t capacity, size_t used,
                                     const char *text, size_t limit) {
    if (!capacity || used >= capacity)
        return used;
    while (limit && used < capacity - 1 && *text) {
        out[used++] = *text++;
        --limit;
    }
    out[used] = '\0';
    return used;
}

static inline size_t skr_diag_append_size(char *out, size_t capacity,
                                          size_t used, size_t value) {
    char digits[sizeof(size_t) * CHAR_BIT + 1];
    size_t first = sizeof digits - 1;
    digits[first] = '\0';
    do {
        digits[--first] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    return skr_diag_append(out, capacity, used, digits + first,
                           sizeof digits - 1 - first);
}
#endif
