# Compressed immutable block image and bounded hosted COW

Implemented and qualified on host and AArch64/QEMU, 2026-12-18. Separate from frozen source
37c66b9c6fd4dbb337d325592789675758e9b64f. Guest Linux/ext4 bytes and the
VirtIO block transport remain unchanged. The new adapter is opt-in in hosted
builds that already link native Zstd.

## Base format v1

All integers are little-endian. Header is 160 bytes: magic SKRZBLK1 (8),
version/header-size/chunk-size/flags (four u32), logical bytes/chunk count/index
bytes/payload offset/file bytes (five u64), original SHA256 (32), index SHA256
(32), then SHA256 of header bytes0..127 (32). Chunk size is exactly65536;
flags must be0, logical size positive, whole512-byte sectors and <=8GiB.
Index count is ceil(logical_size/65536); entry48 bytes = file offset u64,
compressed size u32, decoded size u32, decoded SHA25632. Decoded size is
canonical from chunk position and logical length. Payload starts immediately
after index; nonzero entries concatenate monotonically without gaps/overlap;
file size must exactly match the last payload end. A zero chunk has offset0
and compressed size0, and the known SHA256 for exactly its decoded zero bytes.

Each stored chunk is one ordinary Zstd frame, with declared exact content
size, no dictionary and window <=64KiB. Reject concatenated/skippable/trailing
frames, oversized compressed records, bad SHA256, truncation and arithmetic
overflow. Use the existing source/linux_direct_sha256.h. A static decoder
workspace has an explicit upper bound (ZSTD_initStaticDCtx); no allocation
occurs during reads. One decoded chunk cache and two <=~65KiB scratch buffers
bound working memory independently of logical disk size. Header/index checked
before attaching; each frame/hash checked before copying its bytes to a guest.
Base opened O_RDONLY using the existing O_PATH/O_NOFOLLOW, regular-file,
filesystem, inode and flock protections; size/mtime/ctime changes fail reads.

Packer opens original image read-only, writes a new exclusive artifact, records
original/full-container SHA256, checks original identity unchanged, and verifies
per-frame round trip. Full guest-byte digest verification is part of artifact
qualification; runtime does not claim that a header digest alone proves all
unread disk bytes.

## COW file

Explicit path and total file-size cap (target256MiB) are required for writes.
No overlay makes the compressed base a read-only VirtIO device. Base always
stays read-only. COW is a separate pinned regular file, exclusively locked.
An existing file must already have a valid matching format/base identity;
initialization only creates a new file with O_CREAT|O_EXCL|O_NOFOLLOW.

COW header192 bytes binds logical size, chunk count, original base SHA256,
the checked base-header SHA256 (which includes the checked index digest),
cap, slot count, map region size and data offset, with header SHA256. Two
alternating map snapshots contain generation, used-slot count, fixed chunk
count and SHA256 over snapshot header/map with checksum field zero. Chunk map
entries are u32:0 means immutable base, otherwise1-based dense slot number.
Unique mappings must cover exactly slots1..used; every slot is below cap.
Metadata padding, including the gap before data slots, is checked zero;
offsets and lengths are canonical. Total fixed file
length (headers/maps plus complete64KiB slots) is <= requested cap.

Allocate a new slot only when a previously clean chunk is written. Read its
complete base bytes, patch a scratch copy, write the complete slot, then publish
the mapping. Failure before full slot write leaves that chunk on its old base.
Repeated writes to an existing dirty slot use ordinary positional writes to
the requested subrange; they do not consume additional slots or grow the file.
Before a callback writes anything, check complete bounds and count all new
slots it will require. Cap/bounds refusal changes no visible byte or mapping.

The existing SkrVirtioBlockIo contract permits a committed prefix on host I/O
error. Preserve that contract: an existing-slot short pwrite returns its actual
committed prefix; a failed uncommitted new slot returns no bytes for that chunk;
a later failed chunk does not undo a successful earlier prefix. This is not a
new whole-request transaction guarantee. Reads likewise return only initialized
prefixes and leave the remaining caller bytes untouched. Tests check both
zero-effect admission failures and exact partial-I/O boundaries.

Flush first fdatasyncs data. If mappings changed, write the next generation
into the inactive map snapshot, then fdatasync again. Only successful completion
advances the active generation in memory. Reopen chooses the highest valid
snapshot; one damaged snapshot can fall back to the other, while two invalid
snapshots fail closed. Existing-slot data writes have ordinary block-device
writeback semantics; map snapshots do not promise rollback of already-written
data after failed I/O. Truncated/extended overlay files are refused before I/O,
not silently repaired. Generation wrap is refused. Close flushes writable COW.

## CLI and integration

Explicit options: --disk-zstd=BASE, optionally --disk-cow=FILE and
--disk-cow-limit-mib=N. Reject combinations with RAW disk options, missing cap,
cap without COW and duplicates. Preserve raw file opening/locks/alias checks.
Compressed adapter uses the same disk MMIO address, IRQ, capacity, RO/FLUSH
feature negotiation and callback counters. It changes no profile16 ABI, vCPU,
clock, guest kernel or installed package. The established --profile16 capacities
remain1536/3072MiB.

## Qualification

Independent byte oracle: randomized unaligned and cross-chunk reads/writes,
zero and last partial chunks; reads after flush/close/reopen. Exercise actual
VirtIO block transport including FLUSH, RO, status/PIC and capacity. Corrupt
header/index/offsets/frames/decoded hashes and truncate base/COW; test overflow,
slot exhaustion and a changed base. Inject pread/pwrite/fdatasync short/error
results and verify initialized/committed prefix and untouched suffix. Test
snapshot fallback, both-snapshot rejection and base/overlay identity binding.
Run host strict build and sanitizers plus ARM64 controls using existing tools.
Measure actual compressed artifact and budget cap/metadata before physical use.

Results, reproducible commands, artifact identities, input-buffer ownership and
remaining integration work are recorded in
[P1-COMPRESSED-BLOCK-QUALIFICATION-20261218.md](P1-COMPRESSED-BLOCK-QUALIFICATION-20261218.md).
