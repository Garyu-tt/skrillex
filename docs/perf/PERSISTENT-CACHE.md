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
- Size is capped (64 MiB by default). Only if the cap was hit does close
  rewrite the file, keeping the records this run used.

## Measured (qemu-aarch64 on a 2-core x86 VM, kernel boot replay)

Fixed packed 2-way profile, first 40 M guest instructions, 11,773 blocks,
4.98 MB cache file. Serial output, final registers and fixed-cache statistics
were identical with no cache, an empty cache and a filled cache.

| | no cache | first run (filling) | reload |
|---|---|---|---|
| blocks lifted | 11,773 | 7,128 | 0 |
| executed AArch64 instructions | 35,829 M | 35,839 M | 35,778 M |
| lift + emit share of profiled time | 1.35 % | 1.1 % | 0.4 % (copy only) |
| wall time, 5 runs each, median | 45.3 s | 44.8 s | 46.6 s |

The reload executes 0.14 % fewer instructions. Wall time varies by about
+-4 s on this machine, so no speed-up is visible in it. **This cache does not
make Linux boot noticeably faster today**: translation was never where the time
went (fetch/lookup about 38 %, translated code about 20 %, interpreter about
13 %). It becomes worth more once translation itself gets expensive, for
example with an optimising tier for hot traces.

Not measured on hardware.

## Limits

- Blocks are keyed by guest PC and the emitted code contains guest PC values.
  Kernel code booted with `nokaslr` hits across boots; userspace with ASLR
  mostly will not.
- The current Switch host runs entirely from RAM with no SD card mounted, so
  nothing survives a reboot there. Keeping the file needs either writable
  storage on the console or copying it off and back around a reboot.
- One process per file.
