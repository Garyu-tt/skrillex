# Cold x86-64 continuation with a drained VirtIO block queue

The uninterrupted guest and all three fresh-process continuations finish
after 35 instructions, two IRQ5 acceptances and two distinct sector reads.
Final records differ only at offset 56, where replay calls increase from one
to two. The restored reader always records zero reads of sector 0 and exactly
one read of sector 1. See `results.txt` for digests and execution modes.

## Reproduce

Use Linux AMD64, Python 3, GCC, an executable temporary directory, the
AArch64 cross compiler with static runtime and qemu-aarch64. Set SKR to
the public Skrillex tree. Run sequentially on one available CPU.

```sh
sha256sum -c SHA256SUMS
for flag in '' --ubsan --qemu; do
    nice -n 18 taskset -c 0 python3 -B run.py --root "$SKR" $flag || exit 1
done
```

The ordinary and UBSan builds use the USIR reference engine. The third
build runs the hosted AArch64 fixed-cache backend under QEMU Cortex-A57.
Each restored AArch64 process publishes fresh code. The three counts were
6, 5 and 5. All modes use the same expected checkpoint and final digests.
This tests neither physical ARM hardware nor independent x86 silicon.

## Experiment

The driver imports the pinned `p1-synthetic-checkpoint-20261220` CPU codec,
`p1-drained-mmio-block-20261220` transport helpers and their split-ring
fixture. It renames earlier entry points only in a temporary build. The host
negotiates one read-only queue and prepares two unpublished chains in a
shared 4 KiB DMA page at 0x100004000. The CPU map and narrower DMA map refer
to the same bytes and transport. The medium is a 1,024-byte synthetic pattern.

Guest instructions publish both avail indices and notify MMIO at 0xf0000000.
Each handler reads the interrupt status, adds it to ECX, acknowledges the
device, sends EOI and executes IRETQ. The guest reads both sector prefixes
and recovers an XMM1 marker. The following cuts have avail = used = cursor = 1.

| Retired | State of IRQ5 | Guest position |
|---|---|---|
| 15 | Pending, line high | STI shadow before NOP |
| 17 | In service, line high | Status read before ACK |
| 19 | In service, line low | ACK complete before EOI |

Each paused record matches a separate `replay_execute` prefix. A new process
imports the 2,102,728-byte record over a pipe. The CPU record covers 2 MiB
of low RAM and legacy devices. The DMA page and 244-byte transport record
follow. The block codec's PIC copy must match the one active CPU PIC.
Reconnection preserves that PIC exactly. Idle poll and notify must preserve
the drained queue and issue no I/O. CPU state, RAM and transport round-trip
before execution. Nineteen altered, truncated, wrong-cut or terminal inputs
fail the outer digest gate before guest execution.

Only the three known synthetic checkpoints are admitted. This fixture has
no in-flight request, writable disk, external input, GPU, OS, persistent
snapshot format or production resume API. The two paths share emulator code.

## Transfer between engines

The [cross-engine test](cross.py) builds two executables with distinct
translation units in separate directories. The parent passes the entire
unmodified byte stream from USIR to the AArch64 backend for each of the
three cuts. It also checks the reverse direction. Both use a new process.
The exact image digest is checked for each cut, plus the complete final
record, new I/O, IRQ line history and fresh code generation on AArch64.

[All six transfers](cross.txt) finished with the same digest
`ef193b2764ffadb6c52f77c39605aecdab4dd39b7812549364d9446982ca9c9f`.
All six images with a changed used index were rejected at the outer
digest gate. The source and destination implement the same synthetic
machine. The target CPU is modeled under QEMU. No running system or
live renderer was restored.

~~~sh
nice -n 18 taskset -c 0 python3 -B cross.py --root "$SKR" | cmp - cross.txt
~~~
