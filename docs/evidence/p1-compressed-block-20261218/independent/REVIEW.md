# Independent compressed disk and COW review — 2026-12-18

Reviewer: `/root/skrillex_recovery`. Production implementation belongs to
`/root/exodus_cpu_audit`. I did not edit the implementation or restart the
ongoing stock Ubuntu replay.

## Decision

No remaining blocking findings in the reviewed compressed backend, ReplayDisk
integration, or the early input-release change. One independently reproduced
format validation gap was fixed before this decision. This is host backend and
ownership qualification, not evidence of physical Switch execution or KDE.

The final reviewed backend is SHA256
`e28534ed107f3f9a451fcb6ac390b902b26ddfda4046c3e294cd1fbf536eb5ae`.
The reviewed replay.c including early release is SHA256
`4e0e6b67603abd329077eef6e509dc6dab6038a146d0c334a44078cb1d95385b`.
Exact companion files are recorded in `source-manifest.json` and
`integration-review-manifest.json`.

## Reproduced defect and correction

The initial backend, SHA256
`fd61f9d15cb945972e81178fad0270792af4c0e3b38fcb0aaa3da447e862700f`,
accepted a COW file with byte `0xa5` at offset 8384, in the alignment gap
between the second map snapshot and data offset 12288. Its header and both
map checksums remained correct. The documented format requires zero metadata
padding; this gap was not validated. The defect did not expose a guest data
byte, but made the claimed canonical format incomplete.

`gap-padding-control/result.json` records that the old reader accepted this
file. The author added a bounded read and zero check for the gap, using the
existing scratch buffer. Final case `cow-alignment-gap-nonzero-refused` rejects
the same corruption without changing the file. The old source archive,
manifest, test script, binary hash, and receipts are retained separately.

## Independent execution

The suite creates its own container bytes, index records, SHA256 values and
COW map snapshots. It does not import the production packer or inspect private
backend structs. Expected guest bytes come from independent Python arrays.
Linker wrappers inject `pread64`, `pwrite64`, and `fdatasync` outcomes without
adding production hooks. Each injected test checks that the wrapper actually
intercepted calls.

| Qualification | Result | Receipt |
| --- | --- | --- |
| Initial strict C17 host build and initial negative suite | 65/65 PASS | `build-v1.json`, `fixtures-v1/result.json` |
| Final strict host build, including padding correction | 68/68 PASS | `build-v2.json`, `fixtures-v2/result.json` |
| Final AddressSanitizer and UndefinedBehaviorSanitizer build | 68/68 PASS, no diagnostics | `build-asan.json`, `run-asan.json`, `fixtures-asan/result.json` |
| Portable command-line version of the same suite | 68/68 PASS | `run-portable.json`, `fixtures-portable/result.json` |

Host compiler was Debian GCC 14.2.0. ASan used `detect_leaks=0`, so this review
does not claim a leak-sanitizer result. The exact linked Zstd version and DSO
SHA256 values appear in each result. AArch64 and actual VirtIO transport tests
are the author's separate qualification; I do not count them as my own runs.

The independent cases cover:

- Correct unaligned and cross-chunk reads, zero chunks, a partial last chunk,
  exact logical end, invalid ranges, and a read-only base descriptor.
- Header and index digest damage; logical/count/offset/size overflow; invalid
  sector alignment, chunk sizes, flags, gaps, file length and zero records.
- Valid Zstd headers with dictionary ID 42, a 128 KiB window, unknown content
  size, or the wrong declared size; concatenated, skippable, truncated and
  trailing-byte frames; bad decoded hashes. Decoder failures leave caller
  suffixes unchanged. Cached A → invalid B → A returns the original A bytes.
- COW binding to the verified base header and index, including two containers
  with the same claimed original digest but different decoded data and valid
  independent header/index digests. The old COW refuses the second container.
- Identical versus conflicting equal-generation maps, newest-snapshot damage
  and older-snapshot fallback, duplicate or missing slot mappings, slot and
  used-count bounds, invalid generations, counts, checksums and padding.
- Whole-callback cap and bounds admission before any modification, including
  a request spanning an already dirty chunk and an unallocated chunk.
  Rewriting a dirty chunk consumes no additional slot.
- Failed partial writes to new slots leave them unpublished; failure in a
  later chunk reports the already committed prefix; existing-slot short
  writes report their real prefix. Short COW reads expose only initialized
  bytes; a partial compressed-frame read exposes no decoded chunk bytes.
- EINTR retries; failed data sync, partial map write, and failed map sync;
  generation advances only after successful flush. Retrying flush and
  reopening preserves the acknowledged data. Generation wrap refuses new
  map publication and preserves the previously committed map.
- Final symlink, directory, FIFO, device, proc file and missing base refusal;
  shared base/exclusive COW locks; base/COW hardlink rejection; pinned reads
  after replacing the parent path; external base edits/truncation/extension
  and COW length changes. These tests use no hardware control paths.

## Maximum geometry and memory

An independently generated valid all-zero logical image of 8,589,934,592 bytes
uses a 6,291,616-byte container. Its original digest is computed by streaming
all 8 GiB of logical zero bytes, without allocating an 8 GiB host array.
With COW enabled, the reader reports 7,638,128 bytes of persistent backend
allocations. A 1 MiB COW cap cannot contain its metadata and is refused before
creating a file. A 2 MiB cap yields an actual file of 2,043,904 bytes; final
sector write, flush and reopen succeed. The cap therefore includes both map
snapshots, the header, alignment, and complete slots.

This verifies the backend's explicit allocation accounting. It is not a
measurement of total process RSS, host filesystem page cache, GPU memory, or
the physical Switch admission budget. Temporary open-time slot-validation
storage and allocator overhead are outside the reported persistent count.

## Integration and input lifetime review

The factored file opener retains the existing RAW protections: an O_PATH pin,
O_NOFOLLOW on the final path, regular-file checking, the same kernel-control
filesystem blacklist, reopening the pinned inode, inode identity validation,
and nonblocking shared/exclusive flock. RAW retains 512-byte physical file
alignment; a compressed container uses byte alignment. The base is opened
O_RDONLY, and only a separate, valid COW descriptor can be writable.

The compressed callbacks feed the existing VirtIO block transport and counters.
The MMIO address, IRQ, capacity, RO/FLUSH feature negotiation and partial-I/O
contract are unchanged. Existing caller-side checks against writable aliases
of kernel, initrd and read-only media remain in place. Invalid CLI option
combinations are rejected before file attachment; the host-measurement runner
still rejects disk use through the existing `disk_path` gate.

The early release happens after config.entry is copied and after the last RNG
setup read of the original kernel. Both existing layouts copy kernel/initrd
payloads into independently owned guest RAM. The profile16 staging mapping is
already unmapped when its prepare function returns. The native ELF installer
copies PT_LOAD bytes into guest RAM and stores only scalar plan fields. No
later execution or report code dereferences the original kernel, initrd, or
ELF pointer. `free(kernel); kernel=NULL`, `free(initrd); initrd=NULL`, and the
idempotent, zeroing native-image close preserve cleanup on both early errors
and normal exit. Existing default, profile16, native-kernel and RNG fixtures
are the appropriate execution controls; the author is running those separately.

The ownership change releases the three host allocations; physical memory
reclamation and the resulting headroom still depend on the target allocator
and should not be claimed as a measured Switch result from source review alone.

## Reusable suite

The two files in `reusable-tests/` are ready to copy into `tests/`. Build the
standalone DSO using the production backend plus the test wrappers, then pass
an explicitly new artifact directory. Example from a repository root:

```sh
cc -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -fPIC -shared \
  -DSKR_REPLAY_KERNEL_ZSTD tools/linux/replay_compressed_disk.c \
  tests/replay_compressed_disk_faults.c -Wl,--wrap=pread64 \
  -Wl,--wrap=pwrite64 -Wl,--wrap=fdatasync -lzstd \
  -o build/libcompressed-independent.so
python3 tests/replay_compressed_disk_independent.py \
  --library build/libcompressed-independent.so \
  --artifacts build/compressed-independent-run-01 --source-root .
```

The portable suite checks that the recorded source files remain unchanged
through the run. Generated image files and DSOs need not be committed; the
scripts, source hashes, build/run receipts, result JSON and this review are the
durable evidence. Two-generation maps preserve mapping metadata, not rollback
of in-place dirty-slot data; full original-byte verification remains a separate
artifact qualification through the runtime reader.
