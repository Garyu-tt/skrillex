# SKRCOW01 saved occupancy

The one permitted fresh empty fixture has **0 of 2,041 slots occupied** in its only valid map, generation 1. Each slot spans 65,536 bytes. This is the saved allocation count for that fixture alone. There is no measurement of any running writer or other disk here.

The implementation follows tools/linux/replay_compressed_disk.c in map_snapshot, valid_snapshot, open_cow, replay_compressed_disk_write and replay_compressed_disk_flush, with the size constants from the matching header. It checks the SHA-256 pin over the outer 192 bytes from the known empty image. That pin binds its declared base identities and geometry. No base image is opened. A different profile requires a separately trusted header pin and geometry review.

## What can be inferred

A new chunk consumes a slot once. Rewrites reuse it. The writer increments used in memory, and a flush that changes the map syncs the data, serializes the alternate map with an incremented generation, and syncs again. The saved generation can lag current allocations by an unknown amount. Generation alone cannot give the count because a single flush may commit many slots.

For a stable copy with intact metadata, saved_slots is the allocation count selected by the reopen rules. It is a lower bound for the same uninterrupted writer only when the file has not been reset, replaced, rolled back or otherwise modified and that writer continues the same allocation history. A valid newer map can be visible before its final sync finishes. Reading metadata cannot prove power-loss durability or independently certify a successful flush. The module withholds a conditional lower bound when two maps contradict append-only allocation. A single valid map cannot establish continuity.

The file is sized at creation. Its length, sparse file accounting and the generation number cannot determine current headroom. There is no estimate of free slots, host RAM use, guest filesystem usage or unique bytes written. Slot coverage means allocated slots times the fixed chunk size.

## Three short headers are insufficient

The 320-byte representation concatenates the 192-byte outer header and the 64-byte headers of both map copies. The map digest covers all bytes of the map with its digest field zeroed. Its entries and padding are omitted from this short representation. Two synthetic inputs with identical 320-byte headers select different saved counts when one of the newer map bodies is damaged. The headers mode reports a tentative generation and declared count, leaving saved_slots and the conditional lower bound null. Even a high reported count cannot certify a positive bound.

The full metadata prefix stops at exactly 405,504 bytes. It contains two 200,704-byte maps and the final alignment padding. The first map begins at byte 192 and the second at byte 200,896. The two maps encode a sensitive allocation pattern. Keep them local. Only aggregate values belong in a report. No guest chunk data is required.

## Local validation

Python 3.10+ on Linux with the standard library is sufficient. The tests use artificial maps and a fake file descriptor that rejects reads beyond the prefix. The empty fixture test checks the outer pin, initial map header and blank second header before reading the prefix twice. It uses unbuffered positional reads and checks identity, size and timestamps. The CLI accepts only the pinned geometry. The headers and prefix modes require standalone, already isolated metadata of exactly the stated lengths.

~~~sh
python3 -B -m unittest -v test_occupancy
python3 -B cow_occupancy.py empty_fixture "$EMPTY_FIXTURE"
python3 -B cow_occupancy.py headers "$LOCAL_320_BYTE_COPY"
python3 -B cow_occupancy.py prefix "$LOCAL_METADATA_PREFIX"
~~~

The two copies are validated independently. Checks include the full map digest, magic, count, nonzero generation, capacity, zero padding, range, uniqueness and the exact number of assigned entries. A damaged newer map is ignored when the older copy is valid. Conflicting valid copies of equal generation, bad outer geometry, incorrect file sizes, changed samples or no valid map fail closed. No block or slot identifiers appear in the report.

## Offline BusyBox reader

cow_occupancy_bb.sh checks the pinned geometry using BusyBox ash and built-in applets. The intended input is a stable standalone **405,504-byte metadata prefix**. Keep the prefix at its source, run once and retain only the JSON aggregates. The script does not copy files, transmit data or print map entries. It refuses to open a full-size overlay in prefix mode. An independent empty_fixture mode only accepts the named fresh test object with the expected total length and exact SHA-256 of its known empty metadata prefix. Neither mode supports inspecting a running writer in place.

On a local machine with a native BusyBox in PATH, the two commands below select the isolated prefix or the test fixture respectively. Use trusted immutable files and a clean shell without tracing. Use a separate low-priority process outside any active runner measurement. The script has no polling loop.

~~~sh
busybox sh cow_occupancy_bb.sh prefix "$LOCAL_METADATA_PREFIX"
busybox sh cow_occupancy_bb.sh empty_fixture "$EMPTY_FIXTURE"
~~~

The reader checks the outer pin, file size, regular-file status, file identity, timestamps and repeated prefix digests. It verifies both SHA-256 map digests using ranges and a 32-byte zero substitution. A little-endian od stream feeds a local awk consumer that checks all entries, zero padding, equal-generation conflicts and append-only consistency. A missing applet, bad input size, parse failure, unsupported endianness or a changed input invalidates the run. The same saved-occupancy limitations above apply. A checksum and repeated reads cannot make a live mutation atomic.

The local parity harness supplies explicit BB_EXE and BB_LOADER paths for the pinned AMD64 BusyBox 1.38.0 and musl loader. It disables fallback to system commands through PATH. It only inspects the known fresh fixture and short-lived synthetic metadata in this directory. The data generator uses the fixture's outer header and artificial assignments. The two implementations agreed on the fresh empty result and all 28 artificial cases. Eleven returned matching aggregates and seventeen rejected the input. Wrong-size modes were independently rejected. Cases include a damaged newer copy, conflicting equal generations, a maximum-width generation, out-of-range and duplicated assignments, bad padding, impossible histories, and a full map. The original 11 Python tests also passed.

~~~sh
python3 -B verify_busybox.py --bb "$BUSYBOX" --loader "$MUSL_LOADER" --fresh "$EMPTY_FIXTURE" --repeats 5
~~~

### Local cost

Tests used one AMD64 core in WSL at nice 19. BusyBox time reported five warm, one-shot runs per synthetic prefix. The source and test inputs were on the Windows-mounted filesystem. Values below are minimum / median / maximum in milliseconds. BusyBox time rounds to 10 ms in this build. CPU includes user and system time.

| Prefix | Wall time | CPU time | Highest reported max RSS |
| --- | ---: | ---: | ---: |
| Empty, one valid map | 230 / 310 / 380 | 110 / 120 / 140 | 996 KiB |
| Full, two valid maps | 270 / 320 / 570 | 170 / 200 / 340 | 1,264 KiB |

The maximum RSS field is a per-process high-water measurement. Concurrent pipeline stages can consume more memory in total. The reader requests 1,618,112 bytes from the same 405,504-byte extent per successful invocation. It does no payload I/O. Logical read volume cannot predict physical storage traffic. These numbers characterize this AMD64 environment only. They provide no timing or memory admission threshold for ARM64 or a concurrent runner. For performance-sensitive work, prefer a single offline check on an already isolated prefix during an idle period. Never infer spare live capacity from the saved count.

busybox.json pins the tested executables and script by SHA-256 and records the aggregate checks and timings. Timing numbers vary on replay.
