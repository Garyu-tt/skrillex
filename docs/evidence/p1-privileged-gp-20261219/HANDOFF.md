# CPL3 MOV CR and INVLPG: diagnostic guest #GP recovery

This lane fixes a reproduced CPU privilege-boundary defect, not a claimed
physical S34 stop. The running physical native06, frozen native07 package,
original guest images, USB and Exoboot were not changed by this lane.

## Source boundary and before witness

The base is local `465887c5cd18245d908a5ff8abc9ddc459c2e034`, published
`52cb8cc7a118e51a3107e4f335bf425acbd28cde`, tree
`0b110dc8e29b80185bc7cda78d3d2108b2168bb4`. Its production inputs match the
frozen native07 source `073ebcd63f26f1c82c0cc2b7b69019a3310ed28d`.

Witness commit `b5a9417f7d0b69859ffd7314c40fbff6b61d26ba` precedes all production
edits. Ten actual Linux AMD64 instructions were executed in user mode from a
W^X code mapping. The real signal context reported trap 13 and error zero for
all ten. The handler checks the exact fault PC and skips only the expected
instruction length. It does not emulate or fake a fault.

The same instructions in the diagnostic guest runner produced eight failures:
MOV reads of CR0/2/3/4, MOV writes of CR0/3/4, and INVLPG returned
`SKR_X64_RUN_PRIVILEGE_FAULT` with zero retirement and no guest exception entry.
RDMSR and WRMSR already delivered #GP and passed. The ordinary profile's
existing refusal and MSR behavior also passed. Raw before command lines,
outputs and hashes are in `before/` and `before.json`; witness exit 1 is the
expected, preserved failure.

## Correction

Commit `160677732c40591da092a01768821d689fc426c6` adds eight cases in the existing
CPL3 switch, guarded by `SKR_DIAGNOSTIC_TRACK_OS_XMM`. They call the existing
transactional general-protection helper after complete instruction fetch and
decode, before operand evaluation, control-register writes, cache invalidation
or retirement. No new decoder, exception helper, public ABI, CPUID claim, guest
patch or default behavior is introduced. INVLPG does not probe the operand's
page before delivery.

The bounded scope covers existing valid decoded forms. CLTS, CR8, writes to
CR2, unsupported encodings and additional privilege/virtualization modes are
not newly implemented. RDMSR/WRMSR production dispatch is unchanged and remains
part of the regression controls.

Source `source/x64_run.c` SHA-256:
`b0dae39deebfc287bd844bb1fb3394cf728733143e7af7633e426ce65880ad6e`.
The new test SHA-256 is
`e5e7efbc3574dda8e4f1f2f6e56e7d83f869b06e599d428e4fda9a21147c2c06`.
Final tested source/test candidate is
`9bad8595c9d1ca13c57a3c624e6811a255244535`.

## Regression coverage

`tests/x64_privileged_gp_regression.c` reuses the real paged GDT/IDT/TSS fixture
without changing that shared fixture. Each guest backend/profile executes 62
cases: forty instruction/IF/user-stack combinations, ten absent-gate cases,
ten instruction-fetch #PF precedence cases, and two additional INVLPG address
cases. The latter use unmapped canonical and noncanonical addresses.

Successful delivery checks the actual six-qword error frame, zero error code,
original fault RIP, CS/SS/RSP, saved RF and original flags. Only the first real
handler instruction consumes the first instruction budget; the faulting
instruction does not retire. CR0 controls, CR2/3/4, non-handler GPRs, user stack
and data remain unchanged. The guest handler reads the error, changes saved
RIP, discards the error word, executes IRETQ and resumes user instructions.
Native-mode recovery additionally requires nonzero generated-native blocks.

Absent-gate failures preserve flags, GPRs, RIP, controls, stack, GDT and page-table bytes after warming only the legitimate fetch Accessed bits. An absent
instruction page takes #PF before any opcode #GP. An absent user stack does
not block the valid TSS.RSP0 privilege transition. The separate agent's
unmapped-kernel-stack test is not duplicated here.

The ordinary build still refuses the eight new cases and still delivers MSR
#GP. Its optimized runner `.text` is byte-identical before/after: 30,874 bytes,
SHA-256 `b703f81e4359b329c49a64728f4f610838efbc5ac6710711e9e8f6b6923b74ca`.
This is a host `.text` identity proof, not a claim about all ELF sections.

## Existing-test compatibility and retained failures

Full-profile qualification exposed old assertions in the MMU and CPUID tests
which explicitly expected the former CPL3 MOV CR/INVLPG host refusal. They
now require the precise failed guest-delivery reason in diagnostic builds:
invalid #GP gate for the MMU fixture and IDT limit for the zero-IDTR CPUID
fixture. All original no-retirement, flags, register and write-protection
assertions remain, as do ordinary-profile expectations.

Running the CPUID fixture with TRACK also exposed an unrelated existing
sentinel assumption: its TSC sequence ends in literal INT3, already decoded
by the baseline diagnostic implementation. Its diagnostic expectation now
requires vector 3, IDT-limit refusal and unchanged retirement/TSC. No production
INT3 or CPUID changes were made.

During the update, one draft CPUID assertion incorrectly expected INVALID_GATE
instead of the fixture's actual IDT_LIMIT. Its failed run is preserved too.
The four failed intermediate control runs are retained in `qualification-records.tar.gz` (under `host/`).
They are not counted as successful qualification. The final relevant controls
passed. One successful compile has the real 50-byte GNU make jobserver FIFO
warning in stderr; this warning is retained rather than rewritten to empty.

## Host qualification

The new diagnostic witness changed from 8/10 to 0/10 mismatches. Diagnostic
and ordinary suites pass. Fresh full five-flag host libraries and new suite
pass, together with existing CLI/STI/HLT, MMU, MSR and CPUID controls. Ordinary
MMU, MSR and CPUID controls also pass. `qualification.json` binds all 56 raw
host records, exact compiler argv and the default-code identity proof.

The full profile is TRACK_OS_XMM, X87_SOFTFLOAT, SSE_SOFTFLOAT, SSE_UNMASKED and
PROBE_AMD64_V1, each with the `SKR_DIAGNOSTIC_` prefix. Host execution here is
actual AMD64 trap oracle plus guest reference execution, not AArch64 execution.

## AArch64 qualification

The isolated laptop directory is
`p0/p1-privileged-gp-643a-01`, under the existing continuation workspace.
Its sole launch is PID 33803, starttime 3674487, WSL boot ID
`099d7ab4-fe97-48db-b7f3-46d2128d2af7`, started 2026-12-19T01:20:43Z.
It runs nice 19, make -j2, with a 4 GiB address-space limit. The source is a
new clone; native07 is only read as a pinned baseline. Six Git tree/blob
identities are checked before and after applying the exact source patch.
Every candidate file is hashed before/after. Both numerical libraries and
all AArch64 executables are newly compiled.

The independent test-only DIV/IDIV commit
`442948dc112f1f3e01f7bb7fbf6ab19b8c306af4` is copied as two separately pinned
external controls. Its test and make fragment do not alter the candidate
production source or Makefile. Its ARM result is therefore qualification of
that test on this integrated GP production source, not a separate baseline
binary claim.

The gate requires reference and generated-native markers under QEMU
Cortex-A57 for the new diagnostic/default GP and DIV/IDIV controls, plus
existing CLI, MMU, MSR and CPUID controls. The gate completed with
**18/18 commands passing**, all ten fresh executables
returning zero, and every required reference/native marker present exactly
once. QEMU was 10.2.1; the cross compiler was Ubuntu GCC 15.2.0. The two fresh
numerical library hashes match the unchanged native07 library sources.

The final audit reverified all 36 command-stream hashes, all ten actual compiler
command lines, and all 12 remote binary/library hashes. Every executable is
static ELF64 little-endian ET_EXEC for AArch64 with no PT_INTERP or PT_DYNAMIC.
The owner had exited by the independent read-only audit at 01:26:46Z. All
3,940 candidate/external/source files were unchanged after execution.
`qualification.json` and the single compressed raw packet bind these results.
This is generated AArch64 execution under QEMU, not physical Switch acceptance.

The parent published the integrated GP/DE and CI source as
`dd8a8a73c6b56a85fca2ef2b05c2171f92383fa6`, tree
`7d513c0cfa897af2200210c573487e21242b0da1`. This receipt retains its exact
prepublication candidate and separately pinned external test identities; it
does not relabel the existing native07 package as rebuilt.

## Reproduction and primary specification

Targets are `$(BUILD_DIR)/x64-privileged-gp` and
`$(BUILD_DIR)/x64-privileged-gp-default`, with corresponding targets beneath
`$(BUILD_DIR)/aarch64/`. `--witness` runs the compact before/after diagnostic;
no argument runs the full regression. `make check-x64-privileged-gp` builds
and runs the two host variants. Full-profile flags and freshly built numerical
libraries are passed through CPPFLAGS and LDFLAGS respectively. Assertions
are always enabled by these targets.

Intel SDM Volume 2, MOV to/from Control Registers, 64-bit mode exceptions,
and INVLPG, 64-bit mode exceptions, require #GP(0) for nonzero CPL. INVLPG is
an address operand; its 64-bit noncanonical case does not cause a data access.
Invalid/LOCK encodings have separate #UD rules and are outside this change.
Primary reference: [Intel SDM Volume 2](https://cdrdv2-public.intel.com/789581/325383-sdm-vol-2abcd.pdf#page=775),
MOV CR section 4-41 and INVLPG sections 3-534/3-535.
