# Installed1280 stock disk and COW

**Keep the 128 MiB COW and 8 MiB disk backend reservations.** The selected user-space payloads and object-file stack frames fit with 4,866,048 bytes to spare for a fresh overlay. No extra copy of the slot payload is needed. There is no measurement of the number of distinct chunks a complete writable desktop boot will modify. This check covers disk geometry and selected RAM objects only.

## What to verify on a future launch

* Keep the existing immutable S31 base at `/run/p0/p1-proshka-s31-01/base/ubuntu-desktop.skrz`. Its 682,305,938 bytes occupy 166,579 pages, or 1,332,632 stat blocks of 512 bytes. The earlier tmpfs size was 180,224 pages. Reconfirm the stable inode, sole link, full SHA-256, read-only mount and no swap independently.
* Use a new private RAM directory, with a dedicated tmpfs at `<fresh>/cow/tmpfs` and only `root.cow` inside it. The S35 source at `tools/p1/launch_stock_compressed_s35.sh` lines 94–103 and 385–392 checks 4 KiB blocks, 32,768 total blocks, mode 0700 at creation and rw,nodev,nosuid,noexec mount options. **Also check available blocks before creation**, ideally all 32,768 on a fresh empty mount. Anything below 32,755 cannot hold the full file. Require a free inode, an absent path including dangling links, and exclusive ownership. A previous valid COW can be reopened by the backend, so enforce freshness outside it. Never place logs, archives or capture files on that tmpfs.
* The expected disk is 3,221,225,472 bytes in read/write mode through the immutable compressed base and separate COW. Check overlay-file-bytes 134,164,480 and overlay-cap 134,217,728. For this ABI metadata-workspace-bytes must exceed 2,954,600 and be at most 3,478,888. No specific ARM64 decoder size was measured. Keep the guest RAM mapping and startup decoder accounting separate.

## File geometry

`replay_compressed_disk.c` lines 109–151 and 212–273 validate 49,152 chunks of 65,536 bytes, including 20,461 omitted zeros on the published Ubuntu artifact. All chunks have a 48-byte index entry. The 160-byte base header precedes the 2,359,296-byte index. A guest block read uses the index copy and one cached decoded chunk. No 3 GiB expansion is allocated on the host.

| Overlay component | Bytes | 4 KiB pages |
|---|---:|---:|
| In-memory map, 49,152 entries of four bytes | 196,608 | 48 |
| One serialized map with 64-byte header and 4,032 padding | 200,704 | 49 in length |
| File prefix with 192-byte header, two maps, 3,904 trailing padding | 405,504 | 99 |
| First writes, header and first map | 200,896 | 50 touched |
| 2,041 slots of 16 pages each | 133,758,976 | 32,656 |
| Maximum file | 134,164,480 | 32,755 |
| Unusable tail below the 128 MiB cap | 53,248 | 13 |

The initial truncate sets logical length. The two snapshots start at offsets 192 and 200,896, sharing page 49. The first dirty flush can touch 49 additional metadata pages. The 50-page initial write footprint is not a full reservation. Snapshot writes alternate thereafter. A short failed new-slot write can consume file pages before the map gains an entry. File size and allocated pages alone cannot identify the dirty map.

## Slot exhaustion

Each first write to a new 64 KiB chunk consumes a whole slot, even a zero or an unchanged sector. Rewrites reuse it. With one 512-byte write in each of 2,041 distinct chunks, **1,044,992 guest bytes can fill the overlay**. The analogous 4 KiB pattern consumes 8,359,936 guest bytes. A repeated write to one chunk can exceed 128 MiB cumulatively and use one slot. Examples are geometry tests only.

The per-callback precheck at `replay_compressed_disk.c` lines 322–354 rejects excess slot demand with ENOSPC. `source/virtio_block.c` lines 71–100 and 136–165 invoke one callback per segment, so an earlier segment can be committed before a later segment fails and the request returns IOERR. Flush orders data sync before map publication and a second sync. `replay_disk.c` counts transferred guest bytes, including committed prefixes. `replay.c` lines 749–762 and 1048–1053 print initial geometry and final byte/flush counts. The latter precede the final close flush. They omit dirty slots and write failures. For attribution, record actual dirty_chunks, slot_count, generation and I/O failures separately in a future qualified run. A preserved valid post-flush map can establish persisted slot use, but cannot exclude earlier write errors.

## Backend RAM and scope

The ARM64 object has a 197,992-byte disk structure including 66,560 compressed, 65,536 cached and 65,536 scratch bytes. Add one 2,359,296-byte index, one map, one serialized buffer and the static Zstd workspace. The disk workspace must be positive and at most 524,288 bytes. Single-frame input is bounded to a 65,536-byte window. Its cache and scratch arrays are already counted. The kernel decoder in `replay_kernel_zstd.c` lines 72–82 has a different lifetime and purpose. Its context is freed before disk attachment. The original boot-input owners remain live until after attachment. No release credit is inferred from free().

The compiler reports 12,320 bytes when summing every static frame in the five selected objects once, including mutually exclusive paths. Add both main ReplayDisk objects and one info structure for 14,320 bytes. The 256 segment records (6,144 bytes) and 32-byte visited array are part of those frames. No full guest request buffer is added. One stack range and five heap objects can span up to 860 pages (3,522,560 bytes) when each starts at an arbitrary byte in a page. An existing snapshot check temporarily adds a 2,041-byte seen array, at most two more pages. The two checks run sequentially. This case is for analysis only, as the intended COW must be fresh.

The earlier published host read-only figure of 2,653,296 bytes implies 95,992 decoder bytes with this x86-64 ABI. Adding both RAM maps predicts 3,050,608 bytes for a corresponding host COW. The same calculation reproduces the separate published 8 GiB geometry result of 7,638,128. The observed ARM64 user-mode candidate reported 3,050,576 workspace bytes for this disk. The ARM64 estimate uses the full decoder ceiling. No bound is claimed on other callers, external library frames, allocator overhead, tmpfs inode and page-index bookkeeping, kernel memory or renderer use. Preserve existing independent reserves and runtime checks.

## Reproduce

Run here on Linux with Python 3, GCC, binutils, the AArch64 GNU cross compiler and Zstd development headers. The original source trees remain read-only. The source manifest covers 20 files. The script resolves its names against this checkout and the matching sibling Exoboot tree or EXOBOOT environment variable. That tree must contain the reviewed S35, integrated builder and stock profile documents. The offline source check runs before compilation. The probe compiles temporary unlinked objects in the system temporary directory and reads their symbol sizes and compiler stack reports. No executable, image, mount, device, service or guest is used. A changed toolchain or source requires review of any output difference.

```sh
sha256sum -c SHA256SUMS
export EXOBOOT=/path/to/exoboot
python3 -B layout.py | cmp - layout.json
python3 -B -m unittest -v test_layout
python3 -B -O -m unittest -q test_layout
```
