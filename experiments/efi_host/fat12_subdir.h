/* SPDX-License-Identifier: GPL-3.0-or-later */
/* BOOT starts at cluster 2 and optionally links to cluster 5. File data is at 4. */
static const uint8_t subdir_volume[8 * 512] = {
    [0] = 0xeb,0x3c,0x90,'S','K','R','I','L','L','E','X',
    [11] = 0,2,1,1,0,1,16,0,8,0,0xf8,1,0,1,0,1,0,
    [38] = 0x29,1,0,0,0,'N','O',' ','N','A','M','E',' ',' ',' ',' ',
    'F','A','T','1','2',' ',' ',' ',
    [510] = 0x55,0xaa,
#ifdef SKR_TEST_SUBDIR_CHAIN_VOLUME
    [512] = 0xf8,0xff,0xff, 5,0,0, 0xff,0xff,0xff,
#else
    [512] = 0xf8,0xff,0xff, 0xff,0x0f,0, 0xff,0x0f,
#endif
    [1024] = 'B','O','O','T',' ',' ',' ',' ',' ',' ',' ',0x10,
    [1024+26] = 2,
    [1536] = '.',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',0x10,
    [1536+26] = 2,
    [1568] = '.','.',' ',' ',' ',' ',' ',' ',' ',' ',' ',0x10,
#ifdef SKR_TEST_SUBDIR_CHAIN_VOLUME
    /* Deleted entries fill the rest of cluster 2; no early end marker. */
    [1600] = 0xe5, [1632] = 0xe5, [1664] = 0xe5, [1696] = 0xe5,
    [1728] = 0xe5, [1760] = 0xe5, [1792] = 0xe5, [1824] = 0xe5,
    [1856] = 0xe5, [1888] = 0xe5, [1920] = 0xe5, [1952] = 0xe5,
    [1984] = 0xe5, [2016] = 0xe5,
    /* LBA 4 (adjacent cluster 3) has no matching entry. Follow 2 -> 5. */
    [3072] = 'C','O','N','F','I','G',' ',' ','T','X','T',0x21,
    [3072+26] = 4,0,4,
#else
    [1600] = 'C','O','N','F','I','G',' ',' ','T','X','T',0x21,
    [1600+26] = 4,0,4,
#endif
    [2560] = 'o','n','e','\n',0xee
};
