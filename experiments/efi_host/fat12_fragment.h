/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Separate Block IO fixture: one 517-byte CHAIN.TXT, clusters 2 -> 5 -> EOC. */
static const uint8_t fragment_volume[8 * 512] = {
    [0] = 0xeb,0x3c,0x90,'S','K','R','I','L','L','E','X',
    [11] = 0,2,1,1,0,1,16,0,8,0,0xf8,1,0,1,0,1,0,
    [38] = 0x29,1,0,0,0,'N','O',' ','N','A','M','E',' ',' ',' ',' ',
    'F','A','T','1','2',' ',' ',' ',
    [510] = 0x55,0xaa,
    [512] = 0xf8,0xff,0xff, 5,0,0, 0,0xf0,0xff,
    [1024] = 'C','H','A','I','N',' ',' ',' ','T','X','T',0x21,
    [1024+24] = 0x21,0x58,2,0,5,2,
    [1536] = 'A', [2047] = 'Z',
    [2048] = 'G','A','P',
    [3072] = 'T','A','I','L','!',0xee
};
