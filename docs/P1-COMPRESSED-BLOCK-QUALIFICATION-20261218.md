# Compressed block backend qualification — 2026-12-18

The host can now expose an immutable indexed Zstd image and a separate bounded
COW file through the existing VirtIO block device. The guest still reads the
original filesystem bytes. The stock 3 GiB Ubuntu desktop image was packed into
682,305,938 bytes and then read completely through the production C backend;
its guest-visible SHA256 exactly matched the original image.

This checkpoint is backend, ownership and AArch64 component qualification. It
does not establish a physical Switch boot, KDE, hardware graphics acceleration,
or a measured physical memory margin. The previous frozen runtime from source
`37c66b9c6fd4dbb337d325592789675758e9b64f` remains available for rollback.

## Changes and invariants

The new files `tools/linux/replay_compressed_disk.[ch]` implement 64 KiB
independent Zstd chunks, a checked index and per-chunk plaintext SHA256. Zero
chunks consume no payload. Decoding uses a bounded static workspace. Invalid
frames, arithmetic, index records, sizes and hashes are rejected before their
decoded bytes reach guest memory. A failed decode invalidates the cache before
its buffer can be reused.

An explicitly named COW file binds to both the original digest and the checked
base-header digest. Its total cap includes its header, both map snapshots,
alignment and data slots. New slots become visible only after a complete chunk
write. Reopen validates both generation maps, rejects conflicting equal
generations and chooses the newest valid snapshot. Flush synchronizes data,
then the next map, and publishes the generation only after both operations
succeed. Existing dirty slots retain the established block-device writeback
and committed-prefix contract; the snapshots do not roll back in-place data.

The shared file opener retains the existing regular-file, O_PATH/O_NOFOLLOW,
filesystem, inode and flock checks. RAW files still require sector-aligned
physical length. Compressed bases are read-only and can have any physical byte
length. Existing COW files are never initialized or resized. Failure while
creating a new COW file can leave an incomplete diagnostic file; retry must
use a new path or explicitly remove that failed file after inspection.

The adapter changes no guest kernel, package, filesystem format, profile16 ABI,
MMIO address, IRQ, virtual CPU, or device clock. The supported profile16 RAM
sizes remain 1536 and 3072 MiB. A 1024 MiB layout still violates the existing
ABI floor and was not enabled to obtain this result.

## Stock artifact and memory accounting

| Item | Exact value |
| --- | ---: |
| Original guest-visible bytes | 3,221,225,472 |
| Compressed container bytes | 682,305,938 |
| Chunk size | 65,536 |
| Chunks / omitted zero chunks | 49,152 / 20,461 |
| Index bytes | 2,359,296 |
| Actual production-reader persistent allocations, RO | 2,653,296 |
| Explicit COW cap for the proposed stock run | 268,435,456 |
| Actual COW file size at that cap and geometry | 268,382,208 |
| COW metadata before slots | 405,504 |
| COW data slots / payload capacity | 4,089 / 267,976,704 |

The full source-image SHA256 is
`32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202`.
The container SHA256 is
`91d4da61021610118583bac9bd1509312ca8f84ee63f12e548abfc27f8467d5f`.
The packer SHA256 is
`c3960dbc82b5295da68772fbd72ec1c7fc1e39513854436f8500a867acb10e7c`.

The original was opened O_RDONLY. Its pinned identity, size, mtime and ctime
were unchanged. The packer used Zstd 1.5.7 at level 6 and checked every stored
frame against its original plaintext. The separate production C reader then
streamed all 3 GiB, including omitted zero chunks, into SHA256 and matched both
the declared digest and the independently supplied original digest. That
verification took 41.434 seconds on the laptop WSL host; this is not a Switch
performance measurement.

The new artifact resides in the separate WSL directory:

```
/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0/p1-compressed-rootfs-proshka-20261218-v1/ubuntu-desktop.skrz
```

The original `p1-stock-ubuntu-desktop-a6a743-v1/ubuntu-desktop.ext4` and its
existing gzip archive were not changed. No physical device was accessed.

For the format's maximum 8 GiB geometry, an independent all-zero fixture used
7,638,128 bytes of persistent backend allocations with COW. That count excludes
host filesystem residency, process and allocator overhead, and the temporary
slot-validation bitmap. Admission must account for the container's actual
backing storage, the full COW cap, guest RAM and other runtime allocations.
It must not treat the allocation count as total RSS or assume that a filesystem
cache is free memory.

## Release copied boot inputs before execution

`replay.c` now frees the source kernel and initrd and closes the temporary
native ELF owner after RNG setup, immediately before starting execution and
runtime statistics. Guest copies have already been installed. The entry point
is a scalar in the replay configuration. The profile16 staging mapping has
already been unmapped, and neither layout borrows the original input buffers.
RNG setup is the final consumer of the original kernel header.

All three owners are cleared, retaining the existing error cleanup and making
normal cleanup idempotent. Independent review checked all later references.
For the pinned stock inputs the released allocations total 101,479,085 bytes:
kernel 15,128,968, initrd 19,657,493, and native ELF 66,692,624. This establishes
an ownership reduction; actual reclaimed physical pages must still be measured
on the target allocator during admission.

## Executed qualification

| Check | Result and evidence |
| --- | --- |
| Strict host build, compressed VirtIO, CLI option guards | PASS, `host-qualification.json` |
| Existing RAW VirtIO behavior after opener factoring | PASS, `host-lifetime-sanitizers.json` |
| Existing native-kernel, default/profile16 and RNG fixtures | PASS before and after the ownership change |
| ASan/UBSan execution of native-kernel, RNG and compressed CLI fixtures | PASS, `host-lifetime-sanitizers.json` |
| Independent byte oracle and negative fixtures | 68/68 PASS optimized and 68/68 PASS with ASan/UBSan |
| Stock image through the entire production reader | Original SHA256 matched, exit 0 |
| Static ARM64 component build | PASS with existing Cortex-A57 toolchain and pinned Zstd |
| Actual x86 → USIR → VirtIO compressed/COW transport | PASS |
| Actual x86 → AArch64 → VirtIO compressed/COW transport under QEMU | PASS |

LeakSanitizer cannot operate under this host's ptrace environment. Its original
fatal diagnostic is retained in `host-lifetime-leaksanitizer-blocked.json`.
The subsequent sanitizer runs explicitly use `detect_leaks=0`; no leak-check
success is claimed.

The independent suite builds its own wire-format containers and expected byte
arrays. It covers unaligned and cross-chunk I/O, zero/tail chunks, malformed
headers/indexes/Zstd frames, digest failures, cache A → corrupt B → A, cap and
bounds refusal without side effects, COW binding, map conflicts/fallback,
generation overflow, external edits and length changes, pinned inodes, locks,
unsafe paths, and injected short/error/EINTR I/O and sync failures. It also
checks the maximum 8 GiB geometry with a small COW cap.

Independent review found one canonical-padding defect: the old implementation
accepted a nonzero byte in the alignment gap before COW data. The corrected
reader rejects the exact reproducer. Both the initial accepted result and the
final rejected result are retained. The final reviewed backend SHA256 is
`e28534ed107f3f9a451fcb6ac390b902b26ddfda4046c3e294cd1fbf536eb5ae`;
the reviewed replay ownership change is
`4e0e6b67603abd329077eef6e509dc6dab6038a146d0c334a44078cb1d95385b`.

All receipts are under `docs/evidence/p1-compressed-block-20261218/`.
`stock-and-arm-qualification.json` embeds the raw packer and ARM execution
records with verified byte counts and hashes. The `independent/` directory
contains the review, source manifests, build/run receipts and case results;
generated fixture images and binaries are deliberately not committed.

## Reproduce without a physical device

Host integration and existing input-lifetime controls:

```sh
make -j2 check-replay-compressed-disk check-kernel-zstd check-replay-rng-seed
make build/libcompressed-independent.so
python3 -B tests/replay_compressed_disk_independent.py \
  --library build/libcompressed-independent.so \
  --artifacts build/compressed-independent-run-01 --source-root .
```

The independent suite requires a new artifact directory for each run. Its
fault wrappers are test-only; production code has no injected-I/O hooks.

Create a separate base from a read-only source and verify the whole logical
image through the actual reader:

```sh
python3 -B tools/linux/pack_compressed_disk.py ORIGINAL.ext4 NEW.skrz \
  --level 6 --expect-sha256 ORIGINAL_SHA256
make build/verify-compressed-disk
build/verify-compressed-disk NEW.skrz ORIGINAL_SHA256
```

Use the existing Zstd-enabled replay target with explicit options:

```sh
build/ld16-reference-kernel-zstd KERNEL INITRD 1536 BUDGET reference \
  --profile16 --disk-zstd=NEW.skrz \
  --disk-cow=NEW.cow --disk-cow-limit-mib=256
```

Omitting both COW options exposes a read-only block device. RAW and compressed
disk options cannot be combined. Exhausting the explicit cap produces an I/O
failure and does not grow the file. The cap bounds dirty chunks, not total
bytes written over time; rewrites of an existing chunk reuse its slot.

## Integration queue

1. Integrate this branch with the opt-in fault fingerprint change and freeze
   the resulting source commit and tree.
2. Build the full NVIDIA native-presenter runtime from that exact freeze,
   preserving dependency seals, default RAW controls, native prefix controls,
   fingerprint guards and compressed transport qualification.
3. Before any physical run, apply the independent host-memory admission guard
   using current memory readings, actual container placement and explicit COW
   and GPU limits. Include startup peaks separately from steady execution.
4. Perform the next stock replay with preserved original inputs and a new COW
   file, collect the natural stop and device evidence, and continue toward KDE.
   A backend test or successful `/init` is not the final goal.
