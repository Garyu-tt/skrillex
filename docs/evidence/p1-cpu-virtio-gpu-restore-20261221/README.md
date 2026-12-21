# Cold CPU, disk and negotiated GPU in one synthetic machine

A stopped x86-64 guest can resume negotiation on this exact test machine.
The guest runs 66 instructions and handles IRQ5 twice. Each fresh process
reads only the second sector. All four final 2,234,013-byte records match the
continuous control except byte 56. This byte counts consumed host calls and
increases from one to two. The comparison retains that extra charge.

## Reproduce

Use the public Skrillex tree at `8725ef5df3d32e8d699586880e7f425cba21dd72`,
Linux AMD64, Python 3, GCC and GNU ld. Run from this directory on a permitted
CPU. The driver requires one CPU and niceness 19. It compiles sequentially in
a temporary subdirectory. Executables are temporary and checkpoint bytes stay
in pipes and memory. No real guest image, GPU driver or host renderer is used.
The regular and UBSan runs with GCC 15.2.0 produced identical results.
The source-set digest covers the 73 public dependencies reported by GCC.

```sh
sha256sum -c SHA256SUMS
nice -n 19 taskset -c 2 python3 -B run.py --root "$SKR" | cmp - results.txt
nice -n 19 taskset -c 2 python3 -B run.py --root "$SKR" --ubsan | cmp - results.txt
```

## Boundary and independent checks

The [CPU and block fixture](../p1-cpu-block-restore-20261220/) supplies the
CPU and legacy device codecs, low RAM, 4 KiB disk DMA page, two-sector
read-only medium and drained transport. The [GPU fixture](../p1-gpu-negotiation-restore-20261220/)
supplies an audited negotiation, three empty polls and a mock backend.
The script checks those public sources and adapts test files in the temporary
directory. Production sources stay unchanged.

The CPU now executes the 27 MMIO operations between its first disk notification
and STI. A guest store writes a marker to GPU-visible RAM before negotiation.
The CPU reads that marker back and saves it alongside the capset count in low
RAM after negotiation. IRQ5 remains pending across every cut. With the CPU
stopped, one record concatenates the existing CPU/block codec and the GPU
codec. The GPU part stores the canonical access history and 128 KiB of RAM.
The CPU and both device maps reference the same corresponding RAM bytes.
The CPU PIC receives both IRQs. The GPU fixture retains a separate idle
validation PIC that mirrors IRQ9 only. Reconnecting the graphics model must
preserve every encoded CPU PIC field.

| Successful GPU operations | Retired | Status | Last operation before stopping |
| ---: | ---: | ---: | --- |
| 8 | 23 | 0 | Reset and display event readback |
| 18 | 33 | 3 | Low driver word with VIRGL |
| 22 | 37 | 11 | FEATURES_OK readback with VERSION_1 and VIRGL |
| 27 | 42 | 11 | Capset count readback |

Each prefix and the continuous final record must match a separate
`replay_execute` run. Import accepts only four compiled-in SHA-256 values
and exact length. A new process reconstructs the empty GPU using the fixed
negotiation prefix through modeled MMIO. It checks all serialized bytes
before retiring another instruction. Each successful import is tested against
11 invalid live bindings or state changes. The driver also rejects 26 images,
including mixed CPU/GPU generations, before executing the guest.

The separate GPU test places RAM at `0x1900000000`, above the 36-bit physical
address limit of `replay_paging(1)`. The temporary fixture uses `0x200000000`
and MMIO at `0xf0003000` for both views. A negative case restores the original
out-of-range page-table entry. The first store stops at RIP `0x1003f` after
14 instructions with interrupt fault status 11 in this minimal IDT.

## What the result covers

At the final comparison point the guest is halted and no graphics queue has
been configured. Then the host-side test driver binds both queues and sends
one GET_DISPLAY request. It checks the response through the CPU memory map,
the shared PIC vector 0x71, ACK and both EOIs, the GPU RAM digest and refusal
of a further negotiation checkpoint. No guest handler runs for this IRQ9.
The result shows preserved pre-resource device behavior in a synchronous USIR
model. Both execution paths share emulator logic. It gives no Ubuntu restart
time, physical speed estimate, host clock or external input continuity,
VirGL state transfer, rendering or live snapshot guarantee.
