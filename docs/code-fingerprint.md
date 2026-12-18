# Explicit final code and fault diagnostics

`--code-fingerprint` adds a final executable-code fingerprint after an unsupported
guest instruction, page fault, interrupt/segment fault, or memory fault,
including with `--rng-seed-host`. Unsupported-instruction output remains hash-only.
For the three fault statuses, the explicit option also prints the same bounded
code bytes and captured control/stack state described below. It never reads
operand memory or enables the general GPR/XMM dump, and adds no per-step output.

Add the option to a new bounded hosted invocation:

```text
--rng-seed-host --code-fingerprint
```

An actual translated synthetic control, with public test seed bytes deliberately
loaded into RCX/RAX and addressed by RSI, produced:

```text
guest-code-fingerprint version=1 rip=0000000001000231 window=15 length=15 complete=1 sha256=8d808b3f59e58546b19631e1f69e525a35bf23fadcddb49602694be0a411e754
```

The digest covers `49 0f 0b` followed by twelve zero bytes in that synthetic code
window. It is not a digest of the seed or operand data. The ordinary stop line
still supplies the already available first opcode byte and retirement count.
The original unsupported-stop qualification found stdout/stderr byte-identical
without the option against frozen source
`5f00a9f37cb681d0f84579ee10dc63b781b581ca`. The later fault-context extension is
qualified separately; its ordinary fault report additionally includes RBP.

## Exact window and failure behavior

The start is final RIP. The maximum is 15 consecutive bytes in ascending virtual
address order. This is a fixed window size, **not a decoded instruction length**.
The helper uses final CR3/CR4 and MMU controls when loaded, and the same CPL
selection as the existing post-stop raw-code diagnostic. The base paging layout
comes from the selected replay profile.

Every byte must pass a non-mutating execute probe and a readable/executable RAM
span check. Probes never commit page-table accessed/dirty bits. Neither page-table
walks nor source reads dispatch MMIO. The first inaccessible byte or virtual
address overflow ends the window; the helper does not skip bytes, pad missing
bytes, wrap to zero or guess bytes from a file.

`length` is the actual number hashed, and `complete=1` means all 15 window bytes
were available. A shorter nonempty prefix has its own SHA256 and `complete=0`.
If the first byte is unavailable, the report has `length=0 complete=0
sha256=unavailable`; it does not offer a misleading empty-input digest.

The code probe reads no operand registers or operand buffers. It cannot change the
original run result, MMU fault record, architectural state, RAM or device state.
Accounting faults and stop statuses outside the four listed above produce no
fingerprint. Duplicate/value-bearing flags are refused. The frozen
host-measure runner also refuses this extra diagnostic option.

## Bounded final-fault context

For page, interrupt/segment and memory faults, `fault-code version=1` prints
`rip`, `window=15`, actual `length`, `complete`, and the executable prefix as
`bytes=`. A missing first byte produces `bytes=unavailable`. This is actual
guest RAM after execution; boot alternatives and relocations may differ from
the original file. No stack, operand, or general RAM window is read.

The existing six-line `fault-*` report accompanies this explicit request even
when host RNG suppresses general register diagnostics. It records CS/SS, RIP,
RSP/RBP, RFLAGS, the private PF-active and PF-no-progress flags and saved return-frame address,
CR2/CR3/CR4 and loaded-control flags, MMU error/location, IDTR/GDTR/TR, the raw
last interrupt-delivery result, and final-slice exception/interrupt/return
counters. Those counters are not whole-run totals. An active-PF refusal may
leave an earlier interrupt result intact, so it is labelled raw-last-interrupt
rather than presented as an attempted delivery of the current fault.

The two code lines plus six captured-state lines occur only at the final stop.
Without `--code-fingerprint`, host-RNG runs retain their previous suppression.
No new guest execution, interrupt, clock sample, MMIO operation, or A/D update
is performed to obtain this report. S33 lacked these fields because it stopped
on a page fault with host RNG enabled; its old state cannot be reconstructed
retroactively by this change.

## Matching an original ELF

Use the recorded **length**, not an assumed instruction length. For each file's
executable `PT_LOAD` segment, consider candidate virtual offsets whose page
offset matches `RIP & 0xfff` when the image has a page-aligned load bias. At each
candidate, hash exactly `length` file-backed bytes starting at
`p_offset + candidate_vaddr - p_vaddr`, then compare the SHA256. Retain the ELF
SHA256, file offset and virtual offset for every match.

One match can distinguish the previously ambiguous static candidates; repeated
code can produce multiple matches. Relocations or runtime code patching can also
prevent an unchanged-file match. A match must be interpreted with the mapping
and execution context, and absence of a match does not justify inventing one.

The unit fixture uses the original Ubuntu loader window at `0x1e2d0`:
SHA256 `e86eb17de7b1be2978753c5a54ce733d9bd9bd2f93c50107c44baea349321b8b`.
An independent Python/ELF scan of the seven image candidates from the prior
investigation finds this window only in the pinned `ld-linux-x86-64.so.2`.
This is a static control, not a retroactive live attribution of the old run:
the old binary never emitted such a fingerprint, and SHUFPD is now supported.

## Validation and continuation

```sh
make -j2 build/linux-replay-code-fingerprint check-replay-rng-seed
build/linux-replay-code-fingerprint
make build/aarch64/linux-replay-code-fingerprint
qemu-aarch64 build/aarch64/linux-replay-code-fingerprint
```

Tests cover original ELF bytes, independent SHA256 expectations, two executable
pages at nonadjacent physical frames, unavailable/NX/supervisor/MMIO/unmapped
second pages, first-byte unavailability, final control-state overrides, current
unsupported CR4 rejection, CPL, noncanonical boundaries, 64-bit overflow,
unchanged bytes beyond the window, status filtering and complete state/RAM/table
immutability. The original CLI qualification kept host-seed redaction enabled
in both RAM layouts and checked unsupported-stop output. Its final native x86
control's only output difference was that one line. Original AArch64 unit and
ASan/UBSan controls also pass; leak detection was disabled because of the known
host ptrace limitation, so no leak-freedom claim is made.

Receipts and outputs are in
[`evidence/p1-code-fingerprint-20261218`](evidence/p1-code-fingerprint-20261218/README.md).
The currently running stock Ubuntu software-capture experiment remains on its
separate frozen `5f00a9f` binary. Do not restart or replace that active process to
attach this option. Use it in the next newly frozen replay after integration.

The final-fault extension reuses the same unit and CLI gates. It adds the exact
original `__put_user_8` window from the S33 stop, readable/truncated/unavailable
fault windows, all three fault statuses, RBP field distinction, and a real
synthetic guest store into an absent PML4 range in both RAM layouts. The guest
holds public test entropy in RAX/RCX/RSI while fault context is requested; those
values remain absent from the output. See
[`evidence/p1-final-fault-diagnostics-20261218/HANDOFF.md`](evidence/p1-final-fault-diagnostics-20261218/HANDOFF.md)
for this extension's precise validation scope.
