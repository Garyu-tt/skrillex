# Independent x87 native fault-profile follow-up — PASS

Reviewer `softfloat_recovery` examined only the test change
`bddad8ca0e481800bd3350ce57fbaa162e0aeb13..03716e7b7da7cd1f09d86ee72dd53b25459febaf`.
The final oracle SHA-256 is
`ff706fe9741016139f6948645c498c36d68c5d899da181efcde2dc72ceb160a6`.
No source was modified; the earlier production review remains a separate,
immutable packet.

A fresh GCC 14.2.0 `-O3 -fstrict-aliasing`/`-Werror` build passed both default
and explicit `--guest-contract` execution on AMD 00a10f11: 188 probes,
zero suppressed accesses, zero partial stores, guest contract matched.
This reviewer did not repeat the owner's Intel/WSL measurements. The Intel
branch was reviewed as a separately asserted measured profile, rather than
being treated as another proof of the guest's transactional memory policy.
The explicit guest-contract mode preserves the stronger comparison on Intel
and other CPUs; the command-line selection does not accept arbitrary outcomes.

The six returning store wrappers save the original base in caller-clobbered
R11 and restore RDX/RBP/RSP/R12/R13 before RET. FSTP does not alter that saved
GPR. On a trap, the alternate signal stack and siglongjmp return to the saved
C context. The RSP wrapper performs no stack operation while its base is
noncanonical. Disassembly confirms the restore precedes RET for every wrapper.

The new returning-path FX output and saved host image are distinct. In the
general store_noncanonical path their ranges are `[rsp+0x20,rsp+0x220)`
(saved), `[rsp+0x220,rsp+0x420)` (output), and
`[rsp+0x420,rsp+0x620)` (input). All emitted ordinary and optimized clone
paths were inspected; `fx-lifetime-audit.json` records their exact addresses.
The observed output is captured before the host state is restored, and the
saved image also survives the signal recovery path.

The Intel empty-source/unmasked branch requires no signal/error, preserved
CW/TOP/tags/payloads, IE+SF+ES+B and cleared C1; only architecturally undefined
C0/C2/C3 are excluded. The partial-store predicate is limited to the exact
first eight bytes when they fit before the faulting tail, a store is actually
attempted, and no pending exception blocks it. Every other accessible byte
must retain 0xa5. Full-source bytes and the masked-empty indefinite prefix
have separate exact expected content. The read-only second-page tests check
the whole accessible allocation. Counts are fixed at 24 suppressed and 12
partial cases for that measured Intel profile, not broad allowances.

No blocking findings. The source now exposes the AMD/Intel memory ordering
boundary without changing the guest production contract or claiming portable
partial-store behavior.
