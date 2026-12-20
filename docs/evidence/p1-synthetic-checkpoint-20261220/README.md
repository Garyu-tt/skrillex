# Quiescent checkpoint witness for a synthetic x86-64 guest

The current core resumed a synthetic 2 MiB machine in a **fresh process** using both the AMD64 reference runner and the hosted AArch64 fixed-cache test session under QEMU. The stock replay adapter still has no state import argument. This is a diagnostic experiment with two hard-coded, sealed inputs. No physical target, stock guest, original disk, real device state or private dump was used.

## Reproduce

From this directory on Linux AMD64, point `SKR` at a read-only Skrillex source tree. The default is the repository root. The archived reports use be3c5a5de774ccf1776610e589a9bf6c5f5c9b37 before the separate idle ring rebind change. A C11 compiler, Git and Python 3 suffice for the reference run. The two optional runs use the compiler's undefined-behavior sanitizer and the existing GNU AArch64 cross compiler plus qemu-aarch64.

```sh
python3 -B run_checkpoint.py --root "$SKR"
python3 -B run_checkpoint.py --root "$SKR" --ubsan
python3 -B run_checkpoint.py --root "$SKR" --qemu
```

Each command prints JSON. `--report NEW.json` additionally creates a fresh report and refuses an existing file. Compilation occurs in a temporary directory. The harness uses pipes for the image bytes, compares them in memory and keeps only aggregate field values and digests. The SHA-256 of the compiled source set covers sorted, LF-terminated records consisting of each compiler-reported non-system input's SHA-256, two spaces and its repository-relative POSIX path. The standalone fixture C file has a separate digest.

## What was measured

`checkpoint.c` imports the unmodified `tools/linux/replay_system.c` as a single translation unit to reuse its internal `ReplayBus` and `ports()`. The stock `replay_execute` provides the continuous result and a second result for each stopped prefix. The experimental driver calls `skr_x64_run_system` or `skr_x64_fixed_session_run`, accounts the committed slice and synchronizes the modeled devices via `skr_linux_replay_commit_slice`. The two drivers share CPU and device implementations. The comparison tests suspension and reconstitution. ISA correctness requires separate tests.

The guest configures COM1, enables CR4.OSFXSR, stores 18 in RAM and XMM1, increments EBX in a loop, programs the PIT using two OUTs, executes STI, then consumes the UART scratch register and a pending input byte. It writes the computed result to RAM and stops at HLT with interrupts disabled. The intended outputs are ABC, the word 2,743 and ESI 18. The resumed process emits only BC. A is preserved as transcript history and is never re-sent.

| Boundary | State at pause | Compared with continuous stop at 8,209 |
|---|---|---|
| 8,192 retired | One normal slice, phase 0, UART RX pending | All 2,098,388 encoded bytes identical, including the two-call counter |
| 8,196 retired | Short additional slice, LD16 phase 4, STI shadow 1, PIT low-byte latch 100, pending UART RX | One byte differs at offset 56. This is the consumed call counter, 3 versus 2. CPU, RAM, time, peripherals and transcript all match. |

The saved state at each pause matches a separate stock adapter invocation with exactly the same instruction limit. For the stock oracle alone, the expected phase is computed as retired modulo 8 because this guest has no external clock, TSC writes or idle jumps. The split path serializes the actual phase. Continuous and both resumed RAM hashes are `4d9e451fb3278abae30f12dd2e476c7691c6d06014fcb57de100f0efdc821a98`. The full continuous state hashes to `7591fae3c79a047bb7c9c5c996268b11cabf96486062adbd785905f780aad058`.

The AArch64 test uses `tests/x64_native_fixed_cache_config.h` and the existing hosted arena from `tests/x64_native_fixed_cache_arena.c`. Each split session explicitly begins and ends. The fresh restore sessions reported 6 and 5 new code synchronization operations respectively. QEMU here models a hosted Cortex-A57 process. This experiment provides no measurement of Tegra hardware, timing or physical GPU behavior.

## State boundary and negative controls

The fixed little-endian v1 image contains the layout, LD16 clock ratio, execution ceilings, consumed calls, retirements, phase, synthetic transcript, per-field CPU and legacy peripheral state, and all guest RAM including page tables. It encodes the diagnostic x87/XMM profile, control and descriptor registers, interrupt and fault bookkeeping, LAPIC, PIC, PIT, RTC, PCI latch and UART. Mapping state, callback pointers and buffers are reconstructed with fresh owners, then checked for correct binding. Host code, native cache entries, pointers, compiler padding and transient result objects are excluded. The format is fixture-specific. The loader admits only the two precomputed full-image digests before parsing or running any guest code.

Five malformed images were refused before execution, covering truncation, appended bytes, and changes to version, CPU or RAM. Five deliberate omissions after successful admission showed the following differences.

| Deliberate change | Effect |
|---|---|
| Reset the phase | RTC phase 1,025 instead of 1,026 |
| Lose UART scratch | Bytes 41 00 43 instead of 41 42 43 |
| Clear the RAM operand | Guest result 2,725 instead of 2,743 |
| Drop XMM data | ESI zero instead of 18 |
| Corrupt the pending PIT low byte | Counter 78 instead of 98 |

An independent scratch-ring probe calls `skr_virtio_split_init` with preexisting used flags 1, index 3 and completion cursor 3. It observes 0, 0, 0 afterwards. Ordinary initialization would destroy a restored queue.

## Production exclusions

* `tools/linux/replay_system.c` creates the state, bus, replay clock and session locally at lines 115–166. A future adapter would need explicit export/import at a validated quiescent boundary after accounting, before another service callback. Preserve limits, idle and wake state, exception restart, outstanding progress, statistics and transition guards. The witness has no idle deadline, external callback, partial REP, active fault handler or high-half transition.
* A real VirtIO restore needs transport negotiation, queue layouts, availability and completion cursors, interrupt state, backing memory and a rebind path that leaves ring headers intact. This prototype attaches no virtio devices.
* Disks need independently verified base identity. Writable overlays would also require a durable matching generation and isolated branch ownership. `replay_compressed_disk_flush` cannot atomically pair disk, RAM and CPU on its own.
* Reject active VirGL contexts, resource backing, cursor, scanout and host presentation state. No compatible renderer serialization contract is exercised. A finished GPU call alone supplies no renderer image.
* External clocks require an explicit re-anchoring policy for sample time, fraction, cycles, offset and waits. Host descriptors, callbacks, EGL handles, input and network sources cannot be restored by copying pointers. Preserve guest RNG state without reinstalling a boot seed.
* Both hashes intentionally bind tiny synthetic snapshots. A general image requires a trusted manifest binding the build, machine profile, all devices and external generations, plus bounds and semantic validation before execution. A successful resume never qualifies a cold boot.

The design follows the earlier `docs/evidence/p1-checkpoint-feasibility-20261218/HANDOFF.md` and the G02 cache probe analysis. Relevant existing controls include `tests/replay_stats.c`, `tests/replay_service.c`, and `tests/x64_system_port_io_regression.c`.
