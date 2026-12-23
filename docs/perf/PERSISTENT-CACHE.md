# Persistent translation cache

Translated AArch64 blocks are kept in one file and reused by later runs of the
same Skrillex binary, including after the host has been rebooted, as long as
the file itself survives.

Built only with `-DSKR_X64_DISK_CACHE=1` plus `source/x64_disk_cache.c`.
Without the define the run loop is unchanged.

## Use

```
SKRILLEX_DBT_CACHE=/path/to/cache SKRILLEX_DBT_CACHE_MB=64 linux-replay ...
```

`tools/linux/replay_system.c` opens the cache after the fixed session starts,
closes it at the end and prints a `dbt-cache ...` line to stderr. Other
embedders call `skr_x64_disk_cache_open/flush/close`
(`include/skrillex/x64_disk_cache.h`).

Lookup order: RAM cache, then the file, then lift and emit.

## What makes a record usable

- The file header holds a format number, `sizeof(SkrX64LiftResult)` and a hash
  of `/proc/self/exe`. Any other binary (translator, ABI or build flags
  changed) discards the whole file.
- A record is keyed by guest PC, system/user mode and instruction limit, and
  stores the guest bytes it was translated from. The bytes are compared on
  every lookup with the same rules as the RAM fixed cache, so changed or
  self-modified code is translated again. Nothing has to be invalidated in the
  file: an old record stops matching.
- Each record is checksummed the first time it is used. A torn tail is cut off
  at open.

## Safety

- The file is mapped `PROT_READ` and is never executable. Code is copied into
  the block cache (`mmap` RW, then `mprotect` RX) or, in the fixed profile,
  into the arena that profile already uses. **That arena is RWX**; this change
  neither introduces nor removes that.
- Checksums detect damage, not tampering. Whoever can write the file can run
  code as the runtime. Open refuses symlinks, non-regular files, files of
  another owner and group- or world-writable files, and takes an exclusive
  `flock`.

## Cost

- Appends are buffered (256 KiB). Pages of the file are read on demand.
- RAM: the index (64 K buckets and one node per record) plus the append buffer.
- Size is capped (64 MiB by default; 120 M instructions already need 18 MB, so a full
  boot may need a larger `SKRILLEX_DBT_CACHE_MB`). Only if the cap was hit does close
  rewrite the file, keeping the records this run used.

## Measured (qemu-aarch64 on a 2-core x86 VM, kernel boot replay)

Fixed packed 2-way profile. Serial output and final guest registers were
identical with no cache, an empty cache and a filled cache.

| guest instructions | 40 M | 120 M |
|---|---|---|
| blocks lifted, no cache | 11,773 | 428,175 |
| blocks lifted, filling the cache | 7,128 | 22,043 |
| blocks lifted, reload | 0 | 123 |
| cache file after the run | 5.0 MB | 18.2 MB |
| executed AArch64 instructions, no cache | 35,829 M | 95,370 M |
| executed AArch64 instructions, reload | 35,778 M | 91,471 M |
| fewer instructions on reload | 0.14 % | 4.1 % |
| lift + emit share of profiled time, no cache | 1.35 % | 5.6 % |
| lift + emit share of profiled time, reload | 0.4 % | 2.1 % |

Wall time on this VM drifts by 20 % between runs (at 120 M the runs without a
cache took 225 and 285 s), which is more than the effect, so the instruction
counts are the measurement and no wall-clock speed-up is claimed. Not measured
on hardware.

The 120 M numbers show that the file mostly makes up for a small RAM cache.
The packed profile has 5,120 entries for about 22,000 distinct blocks, so it
translates the same code again and again, and the file serves those misses as
a second level even on the first run. An entry takes 1,104 bytes because it
holds a 960-byte window of guest code, so metadata uses 5.65 MB of the 8 MiB
arena and only 2.7 MB is left for code. Storing only the consumed bytes would
allow more entries and remove most of these misses at the source. That change
is not part of this one.

## Limits

- Blocks are keyed by guest PC and the emitted code contains guest PC values.
  Kernel code booted with `nokaslr` hits across boots; userspace with ASLR
  mostly will not.
- The current Switch host runs entirely from RAM with no SD card mounted, so
  nothing survives a reboot there. Keeping the file needs either writable
  storage on the console or copying it off and back around a reboot.
- One process per file.
