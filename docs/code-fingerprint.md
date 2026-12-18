# Opt-in executable-code fingerprint after an unsupported instruction

`--code-fingerprint` adds one diagnostic line after an unsupported guest
instruction, including when `--rng-seed-host` suppresses sensitive diagnostics.
It hashes a bounded executable-code window so a later investigation can compare
the stop with unchanged ELF files. It does not print raw code, operand memory,
GPRs, XMMs, flags or seed bytes, and does not change the default output policy.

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
Without the new option, the before/after control's stdout and stderr are
byte-identical to frozen source `5f00a9f37cb681d0f84579ee10dc63b781b581ca`.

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

The helper reads no operand registers or operand buffers. It cannot change the
original run result, MMU fault record, architectural state, RAM or device state.
Accounting faults and all stop statuses other than unsupported instruction
produce no fingerprint. Duplicate/value-bearing flags are refused. The frozen
host-measure runner also refuses this extra diagnostic option.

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
immutability. The CLI test keeps host-seed redaction enabled in both RAM layouts
and checks that only unsupported stops receive the optional line. The final
native x86 control's only output difference is that one line. AArch64 unit and
ASan/UBSan controls also pass; leak detection was disabled because of the known
host ptrace limitation, so no leak-freedom claim is made.

Receipts and outputs are in
[`evidence/p1-code-fingerprint-20261218`](evidence/p1-code-fingerprint-20261218/README.md).
The currently running stock Ubuntu software-capture experiment remains on its
separate frozen `5f00a9f` binary. Do not restart or replace that active process to
attach this option. Use it in the next newly frozen replay after integration.
