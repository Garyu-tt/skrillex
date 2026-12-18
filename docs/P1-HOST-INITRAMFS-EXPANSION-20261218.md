# Host preparation of the unchanged stock initramfs

## Why this option exists

The original Ubuntu boot spends a large part of its early execution in kernel
`inflate_fast`, `zlib_inflate` and `zlib_inflate_table`. The addresses were
resolved against the matching original `System.map-6.8.0-151-generic`, with
`nokaslr` enabled. The ordinary gzip run continues as a baseline. No live
guest or physical runtime is replaced by this change.

Linux accepts both compressed and uncompressed CPIO archives through the
ordinary initrd boot buffer. [The Linux 6.8 format specification](https://docs.kernel.org/6.8/driver-api/early-userspace/buffer-format.html)
also defines zero padding and the significance of `TRAILER!!!` for resetting
hard-link identity. The optional host tool expands compression while preserving
every CPIO archive byte, header, file, order and trailer. It never extracts
files or rebuilds an archive from a host directory. The kernel, glibc, systemd,
KDE, Mesa, drivers and guest rootfs remain unchanged.

## Implementation and limits

`tools/linux/prepare_stock_initramfs.py` accepts a pinned regular input file
and a new output directory. It supports `newc` / `crc` CPIO archives with
trailers, inter-archive zero padding and gzip members containing such archives.
It refuses other compression formats and trailerless archives explicitly.
It checks header extents, names, data, padding, CPIO checksums, gzip CRC/ISIZE
and the complete stream end. A second parse of the final boot buffer must have
the same ordered archive lengths and SHA256 hashes as the decoded input.

The default input and output limits are each 128 MiB; neither can exceed
512 MiB. These are byte caps, not a total Python RSS bound. Prepare artifacts
on a Linux/WSL build host with Python 3.11 or newer, not inside the constrained
Switch RAM host. Output growth is bounded during decompression. Source identity and
SHA256 are checked again after preparation. A nonblocking initial open allows
FIFO/device refusal before a read; the tool never waits for a FIFO writer.
Existing output directories/files are not overwritten. The manifest is written
only after the saved output has been read back and verified.

The resulting `initrd.expanded.cpio` is an alternative loader artifact, not
byte-identical to the compressed input. The manifest states both hashes, each
member span and any added inter-archive alignment zeros. Nothing claims that
instruction counts, RNG/RTC state or scheduling will match the compressed run.

```sh
python3 tools/linux/prepare_stock_initramfs.py ORIGINAL_INITRD \
  --source-sha256 ORIGINAL_SHA256 \
  --output-dir NEW_PREPARATION_DIRECTORY
```

## Actual original Ubuntu input

| Item | Exact result |
| --- | --- |
| Original initrd | 19,657,493 bytes; `6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863` |
| Preserved early archive and padding | 11,561,984 bytes |
| Gzip member | 8,095,509 bytes, decoded to 27,230,720 bytes |
| Expanded boot buffer | 38,792,704 bytes; `fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874` |
| Ordered archives | 2; 261 and 267 entries including their trailers |
| Added alignment zeros | 0 for this input |

An independent GNU gzip 1.13 decode matches all 27,230,720 decoded bytes, and
the early 11,561,984 bytes match the source exactly. The source inode, size,
mtime, ctime and two full SHA256 passes remain unchanged. The preserved
[qualification packet](evidence/p1-host-initramfs-expansion-20261218/README.md)
records the tool versions, controls and saved artifact checks.

The new fixture tests exercise archive/hard-link boundaries, concatenated gzip,
alignment, exact size caps, malformed CRC/ISIZE/CPIO data, non-clobber behavior
and a real FIFO without a writer. They run in the existing P0 Linux input
packaging workflow. The full local packaging suite passed 31 tests.

## Deployment and acceptance

The expanded artifact occupies 19,135,211 more bytes than the original. If both
files are retained on the Switch RAM host, charge the full additional
38,792,704-byte file, plus filesystem page rounding. Runtime input/staging
allowances must use the expanded size; do not reuse the original S31 capacity
result. Profile16 still reserves the full 1536 MiB guest. No memory, GPU/CMA,
COW or host reserve may be silently reduced to force admission.

First qualify an isolated hosted run with the same original kernel/rootfs and
a fresh mutable disk. Before physical use, recheck artifact/runtime hashes,
fresh memory admission and sole process/serial ownership; preserve the current
run, original initrd, slot A and rollback files. The existing runner already
accepts an uncompressed initrd, so this preparation does not require a new
translator or a special guest kernel.

Static archive equality is not boot acceptance. Required later observations
are successful kernel unpacking, ordinary `/init`, root mount, systemd/SDDM,
KWin composition and actual guest frames. Physical acceleration still needs
separate guest renderer and native presentation evidence. No boot time or
whole-system speedup is claimed by this preparation alone.
