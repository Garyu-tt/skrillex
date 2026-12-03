/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Eight-sector FAT12 superfloppy. No boot code, host file or device. */
static const uint8_t volume[8 * 512] = {
    [0] = 0xeb, 0x3c, 0x90, 'S','K','R','I','L','L','E','X',
    [11] = 0, 2, 1, 1, 0, 1, 16, 0, 8, 0, 0xf8, 1, 0, 1, 0, 1, 0,
    [38] = 0x29, 1, 0, 0, 0, 'N','O',' ','N','A','M','E',' ',' ',' ',' ',
    'F','A','T','1','2',' ',' ',' ',
    [510] = 0x55, 0xaa,
    [512] = 0xf8, 0xff, 0xff, 0xff, 0x0f,
    [2 * 512] = 'P','R','O','B','E',' ',' ',' ','T','X','T', 0x21,
    /* 2024-02-29 12:34:56 created; March 1 accessed; March 2 06:07:08 written. */
    [2 * 512 + 14] = 0x5c,0x64, 0x5d,0x58, 0x61,0x58,
    [2 * 512 + 22] = 0xe4,0x30, 0x62,0x58,
    [2 * 512 + 26] = 2, 0, 5,
    [3 * 512] = 'S','K','R','!','\n'
};
