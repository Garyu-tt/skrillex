# VirtIO GPU checkpoint through feature negotiation

This local test extends the public cold-device experiment to eight
completed MMIO boundaries. The last accepted state is **status 11**
(`ACKNOWLEDGE | DRIVER | FEATURES_OK`), after reading back the accepted
status and configuration and before the first queue register access.
The guest has selected both `VERSION_1` and `VIRGL`. Both feature selectors
are 1. No queue is bound. The portable transport refuses `DRIVER_OK`
with zero or one ready queue and accepts it after both are configured.
The test deliberately stops accepting checkpoints at first queue access.

## Reproduce

Run from this directory on Linux. Pass the Skrillex source tree as the
first argument. A sibling evidence directory in that tree can omit it.

```sh
nice -n 18 sh run.sh /path/to/skrillex
```

The script checks [21 public source files](sources.sha256), builds in a
disposable subdirectory here and prints [the results](results.txt).
It uses GCC, GNU ld, ASan and UBSan, AArch64 GCC with static libc and
qemu-aarch64 with Cortex-A57. Add `skip-arm` after the source path to omit
the last build. QEMU here executes a user-mode test program.

The script adapts a temporary copy of the earlier
`docs/evidence/p1-cold-gpu-20261220/gpu_cold.c` fixture. It renames that
test's entry point and parameterizes its expected reset count and display
event bit. Capability comparisons now include legacy version 0 and use
a separate scratch mock so validation leaves the live mock's query count
unchanged. The GPU, machine, PIC, transport and split queue sources are
compiled unchanged. Only the regression backend is linked. The adapter
header supplies a type for synthetic checks of empty host metadata.

## Accepted cuts

Every cut includes the same three empty service polls and a single
transport reset after initial device discovery. Reset clears the initial
display event. It also increments the backend reset count and each enabled
diagnostic reset counter. These changes must be reproduced even when no
GPU commands have run.

| MMIO operations completed | Status | Device and driver selectors | Accepted history through |
|---:|---:|---|---|
| 8 | 0 | 0, 0 | Reset and display event readback |
| 10 | 1 | 0, 0 | Acknowledgement |
| 12 | 3 | 0, 0 | Driver presence |
| 16 | 3 | 1, 0 | Reads of both device feature words |
| 18 | 3 | 1, 0 | Low driver word containing VIRGL |
| 20 | 3 | 1, 1 | High driver word containing VERSION_1 |
| 22 | 11 | 1, 1 | FEATURES_OK readback |
| 27 | 11 | 1, 1 | Generation, interrupts, events, display and capset counts |

The test records reads, writes and rejected dispatches at the bus
mapping. Each accepted cut requires one exact successful 32-bit trace,
the expected registers, disjoint mapped RAM and device, an idle PIC and
IRQ9, zero activity on all queue slots, a matching single 1280 by 720
display, the original synthetic capsets and no GPU commands, contexts,
resources, retained backing, errors, pending host work or imports.
All this assumes a stopped, single-threaded model between operations.

The image is 131285 bytes. It contains an eight-byte format tag, a
little-endian build profile and stage (four bytes each), an eight-byte
poll count, 27 slots of seven bytes each and 131072 bytes of synthetic
RAM. Each slot contains a direction byte, a two-byte offset and a
four-byte value. Unused slots are zero. The test retains the image
digest and expected stage separately. No pointers or native structs are
serialized.

Restoration creates a new machine, GPU, backend, PIC and RAM. It repeats
the three empty polls and executes only the compiled, checked prefix
through normal MMIO calls. It compares all image bytes after a second
save, destroys the original branch and continues from the next operation.
The reference branch runs the whole sequence continuously. Both branches
then initialize the rings, check an empty first poll, query display info
and capset 2 versions 0 and 2, and move an unbound cursor. The test checks
the RAM digest after every command, all final RAM bytes, completion counts,
each interrupt vector, PIC acknowledgement, MMIO acknowledgement and both
EOIs. The cursor call reaches only the in-memory regression double.

## Results and scope

All six builds reproduced the same four responses, IRQ9 transitions
`010101010`, three control completions, one cursor completion and zero
submissions. The final RAM SHA-256 was
`15b98b61c6aeb9b41c6f25f77dd69deca66d1c6ee91337f8595fb605c134cf46`.

The regular build rejected 58 isolated state changes. The submit build
rejected 63 and the backing builds rejected 69. Each also rejected 12
image or seal cases, eight attempts to restore over an occupied destination
and 12 invalid histories. Those histories include a harmless-looking
QueueSel write of zero, an ignored notification, a selector round trip,
reordered reads, a second reset, a changed display, incorrect feature words,
an attempted feature write after acceptance and premature DRIVER_OK.
The transport can accept VERSION_1 alone. This specific replay profile
requires the original VIRGL selection.

This is a fixed synthetic trace with a mock backend. A different driver
history requires separate review. Even a successful trace supplies no
evidence of a real Linux session, rendering, a displayed frame or guest 3D.
No real host renderer was initialized or restored. Production use would
also need an atomic CPU, memory, interrupt and device cut, trusted history,
matching renderer initialization and reset behavior, exact capabilities,
stable clock and service schedules, and evidence covering every host object
and external side effect. Active queues, contexts and resources are outside
the accepted state.
