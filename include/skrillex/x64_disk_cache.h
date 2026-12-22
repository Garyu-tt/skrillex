/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKRILLEX_X64_DISK_CACHE_H
#define SKRILLEX_X64_DISK_CACHE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Persistent translation cache: translated AArch64 blocks kept in one file and
 * reused by later runs of the same Skrillex binary. Only hosted builds with
 * SKR_X64_DISK_CACHE contain it. See docs/perf/PERSISTENT-CACHE.md.
 *
 * The file holds host machine code that will be executed. Checksums catch
 * damage, not tampering, so keep it where only the runtime's user can write:
 * open refuses symlinks, other owners and group- or world-writable files. */

#define SKR_X64_DISK_CACHE_DEFAULT_BYTES ((size_t)64 << 20)

typedef struct SkrX64DiskCacheStats {
    uint64_t loaded;      /* records accepted from the file at open */
    uint64_t hits;        /* translations taken from the file */
    uint64_t misses;      /* lookups that had to translate */
    uint64_t stored;      /* translations added in this run */
    uint64_t rejected;    /* records that failed their checksum */
    uint64_t full;        /* translations not stored for lack of room */
    uint64_t bytes;       /* file size including unflushed records */
} SkrX64DiskCacheStats;

/* One cache per process. Returns 1 when enabled; on any failure the runtime
 * simply translates as before. A file written by a different binary is
 * discarded. */
int skr_x64_disk_cache_open(const char *path, size_t max_bytes);
/* Write buffered records; safe to call at any time. */
void skr_x64_disk_cache_flush(void);
/* Flush, and if the file filled up keep only what this run used. */
void skr_x64_disk_cache_close(void);
/* Valid until the next open. */
void skr_x64_disk_cache_stats(SkrX64DiskCacheStats *stats);

#ifdef __cplusplus
}
#endif

#endif
