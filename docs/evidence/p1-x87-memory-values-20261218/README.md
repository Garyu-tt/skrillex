# x87 memory-value qualification evidence

This packet qualifies diagnostic `FLD m32/m64/m80` and `FSTP m80`. Production implementation: `6192e8fd6d7e305c80f20a9126fc21ef1c490e97`. Test-only follow-ups: `bddad8ca0e481800bd3350ce57fbaa162e0aeb13` and `03716e7b7da7cd1f09d86ee72dd53b25459febaf`. Final source tree: `7a701d91b96a30741f41e0be73abd98c33fd4482`. Base: `0d04fe6fe3e4d69ab48af848053f99de344b12d1`.

The numerical digest is `ba72b97764968f6663214140ef0328241e9bca256c73fc8d3f80c62dc1785d56`: 8,960 values and 1,049 guest controls per mode, plus 56 native address-form comparisons. AMD64 hardware and both AArch64 reference/translated execution modes reproduce the value digest. The successful isolated ARM attempt has 22 commands and keeps donor f393/tree a3a3799 unchanged and clean.

## Exact boundaries

The guest uses complete operand validation before a new stack exception and commits memory/A-D effects transactionally. The recorded AMD CPU matches that memory model. Intel `000806c1` instead suppresses 24 empty-source accesses and partially writes the first eight bytes in 12 split-store cases in the final 188-case profile. The native oracle requires those exact expectations; it does not accept arbitrary results. Intel output is explicitly `guest_contract=separate`. Forcing `--guest-contract` on that Intel still fails the original empty-store case, and the negative is retained. The guest's stronger all-or-nothing store choice is permitted by Intel's larger-than-quadword memory-access rules; this does not establish guest SMP.

Undefined C0/C2/C3 and vendor-dependent FIP/FDP/FOP/selector behavior are excluded from common hardware equality. Guest metadata and staged A/D behavior have their own assertions. Physical CPU page-table A/D effects and host CR0 changes were not measured.

## Packet map

- `source-freeze.json`: 13 exact implementation/test dependencies.
- `host/`, `host-oracle-fix/`: original 27-command host qualification and strict-build follow-up; retained ptrace/LSan and STT_FILE comparison limitations are explained.
- `independent/`: complete original 24-artifact independent GCC14 O3 review.
- `independent-profiles/`: complete 18-artifact review of the final test-only native-profile delta.
- `native-profiles/`, `native-intel/`: final O0/O2/O3 AMD tests, actual Intel positive profile and forced guest-contract negative, OS/compiler identity and native disassembly.
- `discovery-priority-01/`, `discovery-priority-02/`: bounded native observation probes, including the initial partial-store assertion failure and complete 188-case two-CPU matrix.
- `arm-failed/`: entire first attempt's exported records and transport, stopped in the native WSL fault oracle before ARM execution.
- `arm/`: successful fresh attempt 02, command streams, input seals, donor receipts and exact exported transport.
- `arm-input/`: deterministic source reconstruction, readback and launch records. Windows and local gzip encodings differ, while the decoded tar SHA256 is identical; the exact Windows archive was read back before launch.
- `research/`: earlier native value/metadata probes, including retained unsuccessful compilation.

Run `python3 verify.py` and `python3 -O verify.py`. The verifier checks exact inventory and hashes, inner reviews, source/commit agreement, exact semantic counts/digest, default CPUID boundaries, strict native profiles, the forced negative, both versioned ARM transports and preserved failure. Optional `--source-root /absolute/exact/checkout` checks the frozen source files; a later integrated tree is not this same snapshot.

Six independent negative copies are rejected in normal and optimized Python (12 executions): raw artifact mutation, extra inventory, resealed ARM corpus, altered donor identity, an incorrect Intel partial-store count and a false FPU promotion. Stream hashes are updated in semantic mutants so they reach the intended checks; original transports remain pinned. `negative-controls/` retains the source and exact rejection logs.

No build directory or executable binary is committed. CPUID.FPU stays clear. Complete x87, full MMX/SSE readiness, guest SMP, physical Switch execution and whole-OS acceptance remain outside this packet. See `docs/P1-X87-MEMORY-VALUES-20261218.md` for the semantic contract, primary sources and remaining closure queue.
