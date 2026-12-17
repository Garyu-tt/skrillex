/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Test the wire reader without an ABI2 page, a provider or physical access. */
#include "../tools/exoboot/linux_direct16_lease_wire.h"
#include "linux_direct16_lease_fixture.h"
#include <assert.h>
#include <stdio.h>

#ifdef NDEBUG
#error Assertions are required for the lease regression
#endif

/* Independent one-bank LE vector. The CRC was computed separately over
 * bytes 0..1019. The unused slots exercise both zero-fill requirements. */
static const uint8_t single[1024] = {
    'L','1','6','G', [4]=1, [9]=4, [12]=5, [16]=17, [20]=1,
    [24]=1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,
    17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,
    [56]=0x88,0xd9,0xe6, [64]=209, [72]=1, [104]=2,
    [162]=0x20,0xb0, [170]=0x20, [176]=1,
    [186]=0x40,0xb0, [194]=0x80, [200]=1,
    [211]=0xb4, [219]=2, [235]=0xb6, [242]=0x20,
    [260]=1, [267]=0x60, [1020]=0x24,0xae,0x2d,0x75
};

static void reject(const uint8_t *pair, size_t bytes, uint64_t generation,
                   const uint32_t digest[8]) {
    Ld16BoardLease out;
    uint8_t saved[sizeof out];
    memset(&out, 0xa5, sizeof out);
    memcpy(saved, &out, sizeof out);
    assert(!ld16_lease_decode_pair(pair, bytes, generation, digest, &out));
    assert(!memcmp(saved, &out, sizeof out));
}

static void reseal(uint8_t *record) {
    skr_linux_direct16_store_le32(record + 1020, skr_linux_direct16_crc32c(record, 1020));
}

/* Reject identically malformed copies even with fresh, valid CRCs. */
static void malformed(size_t offset, size_t bytes, uint8_t value) {
    uint8_t pair[2048];
    memcpy(pair, single, 1024);
    memset(pair + offset, value, bytes);
    reseal(pair);
    memcpy(pair + 1024, pair, 1024);
    reject(pair, sizeof pair, ld16_test_lease.generation, ld16_test_lease.digest);
}

int main(void) {
    uint8_t storage[2050];
    uint8_t *pair = storage + 1; /* Neither snapshot needs native alignment. */
    memcpy(pair, single, 1024);
    memcpy(pair + 1024, single, 1024);
    const uint64_t gen = ld16_test_lease.generation;
    const uint32_t *digest = ld16_test_lease.digest;
    Ld16BoardLease out;
    assert(ld16_lease_decode_pair(pair, 2048, gen, digest, &out));
    assert(out.generation == gen && out.span_count == 5 && out.kernel_size == 15128968 &&
           out.initramfs_size == 209 && !memcmp(out.digest, digest, 32) &&
           !memcmp(out.manifest.kernel, ld16_test_lease.manifest.kernel, 32) &&
           !memcmp(out.manifest.initramfs, ld16_test_lease.manifest.initramfs, 32));
    for (size_t i = 0; i < SKR_LD16_MMU_MAX_SPANS; ++i) {
        assert(out.spans[i].address == ld16_test_lease.spans[i].address);
        assert(out.spans[i].size == ld16_test_lease.spans[i].size);
        assert(out.spans[i].executable == ld16_test_lease.spans[i].executable);
    }
    for (size_t i = 0; i < 16; ++i) assert(!out.guest_base[i]);
    assert(!ld16_lease_decode_pair(pair, 2048, gen, digest, NULL));
    reject(NULL, 2048, gen, digest);
    reject(pair, 2048, gen, NULL);
    reject(pair, 2048, 0, digest);
    reject(pair, 2048, gen ^ (UINT64_C(1) << 32), digest);
    reject(pair, 1024, gen, digest);
    reject(pair, 2047, gen, digest);
    reject(pair, 2049, gen, digest);
    reject(pair, SIZE_MAX, gen, digest);
    /* A valid first snapshot followed by another valid generation. */
    pair[1024 + 20] ^= 2;
    reseal(pair + 1024);
    reject(pair, 2048, gen, digest);
    memcpy(pair + 1024, single, 1024);
    for (size_t i = 0; i < 1024; ++i) {
        pair[1024 + i] ^= 1;
        reject(pair, 2048, gen, digest);
        pair[1024 + i] ^= 1;
    }
    pair[1020] ^= 1;
    pair[2044] ^= 1;
    reject(pair, 2048, gen, digest);
    const size_t bad[] = {0,4,8,16,20,63,71,176,200,224,248,272,640};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) malformed(bad[i], 1, 3);
    for (size_t i = 24; i < 56; ++i) malformed(i, 1, 0xff);
    malformed(12, 1, 4);
    malformed(12, 1, 21);
    malformed(12, 4, 0xff);
    malformed(56, 8, 0);
    malformed(64, 8, 0);
    malformed(72, 32, 0);
    malformed(104, 32, 0);
    malformed(256, 8, 0xff);
    malformed(264, 8, 0);
    for (size_t i = 136; i < 160; ++i) malformed(i, 1, 1);
    for (size_t i = 180; i < 280; i += 24) malformed(i, 4, 1);
    for (size_t i = 280; i < 640; ++i) malformed(i, 1, 1);
    for (size_t i = 648; i < 1020; ++i) malformed(i, 1, 1);
    uint32_t zero[8] = {0};
    memcpy(pair, single, 1024);
    memset(pair + 24, 0, 32);
    reseal(pair);
    memcpy(pair + 1024, pair, 1024);
    reject(pair, 2048, gen, zero);
    puts("L16G v1 stable LE pair, identity, zero tails and atomic refusals PASS");
    return 0;
}
