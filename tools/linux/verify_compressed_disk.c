/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Stream the actual runtime reader's entire guest-visible image into SHA256. */
#include "replay_compressed_disk.h"
#include "../../source/linux_direct_sha256.h"
#include <inttypes.h>
#include <stdio.h>

int main(int argc, char **argv) {
    (void)sha256; /* This consumer uses the shared implementation's streaming API. */
    if (argc != 3 || strlen(argv[2]) != 64) return 2;
    uint64_t size;
    int fd;
    ReplayCompressedDisk *disk = replay_compressed_disk_open(argv[1], NULL, 0, &size, &fd);
    if (!disk) { perror("compressed disk open"); return 2; }
    ReplayCompressedDiskInfo info;
    replay_compressed_disk_info(disk, &info);
    Sha256 hash;
    sha256_init(&hash);
    uint8_t bytes[REPLAY_COMPRESSED_CHUNK];
    for (uint64_t offset = 0; offset < size;) {
        size_t count = size - offset < sizeof bytes ? (size_t)(size - offset) : sizeof bytes;
        if (replay_compressed_disk_read(disk, offset, bytes, count) != count) {
            perror("compressed disk read");
            replay_compressed_disk_close(disk);
            return 2;
        }
        sha256_update(&hash, bytes, count);
        offset += count;
    }
    uint32_t words[8];
    char actual[65], declared[65];
    sha256_finish(&hash, words);
    for (unsigned i = 0; i < 8; ++i) snprintf(actual + i * 8, 9, "%08" PRIx32, words[i]);
    for (unsigned i = 0; i < 32; ++i) snprintf(declared + i * 2, 3, "%02x", info.original_sha256[i]);
    if (!replay_compressed_disk_close(disk) || strcmp(actual, declared) || strcmp(actual, argv[2])) {
        fprintf(stderr, "full guest-visible SHA256 mismatch\n");
        return 2;
    }
    printf("{\"logical_bytes\":%" PRIu64 ",\"compressed_bytes\":%" PRIu64
           ",\"backend_memory_bytes\":%zu,\"verified_original_sha256\":\"%s\","
           "\"all_guest_bytes_verified\":true}\n", size, info.compressed_bytes, info.memory_bytes, actual);
    return 0;
}
