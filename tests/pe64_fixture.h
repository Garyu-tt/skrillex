/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_TEST_PE64_FIXTURE_H
#define SKR_TEST_PE64_FIXTURE_H
#include <assert.h>
#include <stdint.h>
#include <string.h>

static void put(uint8_t *destination, size_t width, uint64_t value) {
    for (size_t byte = 0; byte < width; ++byte) {
        destination[byte] = (uint8_t)value;
        value >>= 8;
    }
}

static void make_pe_image(uint8_t image[1024], const uint8_t *code, size_t code_size,
                    uint64_t image_base, unsigned subsystem) {
    assert(code_size <= 512);
    memset(image, 0, 1024);
    memcpy(image, "MZ", 2);
    put(image + 60, 4, 0x80);
    memcpy(image + 0x80, "PE\0\0", 4);
    uint8_t *coff = image + 0x84;
    put(coff, 2, 0x8664);
    put(coff + 2, 2, 1);
    put(coff + 16, 2, 240);
    put(coff + 18, 2, 0x23);

    uint8_t *opt = coff + 20;
    put(opt, 2, 0x20b);
    put(opt + 4, 4, 0x200);
    put(opt + 16, 4, 0x1000);
    put(opt + 20, 4, 0x1000);
    put(opt + 24, 8, image_base);
    put(opt + 32, 4, 0x1000);
    put(opt + 36, 4, 0x200);
    put(opt + 40, 2, 6);
    put(opt + 48, 2, 6);
    put(opt + 56, 4, 0x2000);
    put(opt + 60, 4, 0x200);
    put(opt + 68, 2, subsystem);
    put(opt + 70, 2, 0x0100);
    put(opt + 72, 8, 0x100000);
    put(opt + 80, 8, 0x1000);
    put(opt + 88, 8, 0x100000);
    put(opt + 96, 8, 0x1000);
    put(opt + 108, 4, 16);

    uint8_t *section = opt + 240;
    memcpy(section, ".text", 5);
    put(section + 8, 4, code_size);
    put(section + 12, 4, 0x1000);
    put(section + 16, 4, 0x200);
    put(section + 20, 4, 0x200);
    put(section + 36, 4, 0x60000020);
    memcpy(image + 0x200, code, code_size);
}

#endif
