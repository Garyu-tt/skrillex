# Pre-OS memory ownership and native fallback qualification

Proposed acceptance plan for #346 and #347, dependent on #208. Read [V1 handoff](exoboot-handoff.md) and [host boot lab](switch-arch-boot.md). The byte-interface receiver and packer are not a resident runtime or proof of memory ownership. All cases below are NOT RUN.

## Contract and prerequisites

Native Hekate boot stays the default, with no Skrillex allocation or guest-visible service when disabled. Enhanced native and cross-ISA modes are explicit opt-ins; do not silently substitute one for another. Before enabling any resident execution, pin exact Exoboot and Skrillex SHAs, build hashes, board variant, firmware profile, and approved memory map. Record the actual launch exception level, translation regime and interrupt ownership rather than assuming EL2 is available. The bootloader/native platform owns physical reservations; the runtime consumes an explicit validated map. The guest must not discover or allocate reserved runtime regions. Do not infer a usable RAM budget from nominal RAM capacity.

First run synthetic host tests with disjoint and overlapping intervals, zero lengths, address overflow, incompatible versions and alignment failures. Validate ranges without overflowing end-address arithmetic; account separately for runtime code/data, page tables, stacks, handoff buffers, guest allocations and platform-reserved regions. No fallback allocation over unknown memory. Treat unsupported capability or ownership as a refusal before guest entry.

## Evidence matrix

| ID | Witness case | Acceptance evidence | Status |
| --- | --- | --- | --- |
| B1 | Native disabled baseline | Same pinned build/profile, unchanged original boot route and recovery path; no resident allocation or service asserted. | NOT RUN |
| B2 | Reservation preflight | Native map and proposed reservation bounds, alignment and disjointness checked against actual platform-owned regions before any guest entry. | NOT RUN |
| B3 | Insufficient or conflicting reservation | Isolated negative test rejects selection before transferring control or writing unrelated memory; previous native boot remains available. | NOT RUN |
| B4 | Unsupported exception level or interrupt ownership | Refusal before resident entry; record actual state and explicit error, no privileged fallback or guessed map. | NOT RUN |
| B5 | Resident entry and ownership readback | With separate permission, witness entry on target, compare observed reservation and guest-visible map, verify protected-region negative controls in a disposable guest. | NOT RUN |
| B6 | Abort and native recovery | Stop before uncertain writes or handoff; use existing recovery route, confirm disabled profile boots as baseline. No automatic reset-loop or irreversible storage change. | NOT RUN |

Use a separate lab SD and preserve known-good recovery media. Hardware tests require explicit permission and independent witness; do not run destructive probes on the installed system. If entry fails, record last completed phase and preserve diagnostic evidence. No arbitrary ISO, Horizon service, unchanged Arch or complete ISA claim follows from a parser test, a host NRO, QEMU, or an isolated memory-map check. A later end-to-end guest gate is separate. Rollback: revert this documentation commit; for a future approved lab run restore the pinned native-only profile and verify original recovery.
