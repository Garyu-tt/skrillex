# System-mode SARW reference vectors

Status: independent reference data for the narrowly scoped 16-bit memory SAR-by-one case in issue #218. These vectors are not evidence that the instruction is implemented.

## Architectural input/output vectors

For encoding `66 41 D1 7C 24 1C`, the operand is the 16-bit word at `[r12 + 0x1c]`; the operation is arithmetic right shift by one. The expected value and defined arithmetic flags below were independently recorded using native x86-64 execution. The mask `0x8c5` covers CF, PF, AF, ZF, SF and OF; AF is undefined for SAR and must not be asserted as a defined result.

| Input word | Result word | Defined flags (masked 0x8c5) |
|---:|---:|---:|
| `0x0000` | `0x0000` | `0x044` |
| `0x0001` | `0x0000` | `0x045` |
| `0x8001` | `0xc000` | `0x085` |
| `0x8000` | `0xc000` | `0x084` |
| `0xffff` | `0xffff` | `0x085` |
| `0x7fff` | `0x3fff` | `0x005` |
| `0x0002` | `0x0001` | `0x000` |

## Required interpretation

- CF is original bit 0.
- OF is zero for a one-bit SAR.
- SF and ZF describe the 16-bit result.
- PF is even parity of the low result byte.
- AF is undefined; do not compare it as a deterministic bit.
- DF and all non-arithmetic flags must be preserved.
- GPRs other than the memory operand address remain unchanged.
- The adjacent byte before and after the word remains unchanged.

## Memory transaction cases

Use the exact encoding above, including REX.B, SIB and disp8. Keep these cases separate from the arithmetic vectors:

1. Writable RAM: exactly one two-byte read-modify-write.
2. Write-protected page: precise fault and no partial write.
3. Permission repair and retry: one successful commit.
4. Cross-page operand: fault if either byte is inaccessible; first byte remains unchanged.
5. MMIO mapping: reject before any MMIO callback.
6. Noncanonical or unsupported address form: fail without architectural progress.

Record exact commit SHA, compiler, execution mode, expected/observed word, defined flags mask, GPR snapshot, RIP, neighboring bytes, PTE A/D state, MMIO counters and test log digest.

## Evidence boundary

Host reference vectors validate arithmetic expectations only. They do not prove decoder coverage, USIR lowering, paged-MMU behavior, AArch64 execution or physical Switch behavior. Each layer requires its own exact-HEAD result.
