# Precise user IN/OUT fault for an absent TSS I/O bitmap

## Confirmed defect and narrow implementation

At base `c0e4d0031136d7414b201125f9f7ca7094dd0ad3` (tree
`2347cd8009bfbe7fc79cc6d87ce75a8439827155`), an admitted CPL3 scalar IN/OUT
with IOPL=0 and a provably absent TSS I/O bitmap stopped the runner with
`SKR_X64_RUN_PRIVILEGE_FAULT`. It did not enter the guest #GP handler.

Test/witness commit `4c285401eeb8ef8f410084231ed8aa2f725d4e2e` preserves the
unchanged production implementation and the 204-case initial fixture.
The diagnostic execution fails at its first absent-map case with
`status=guest privilege fault retired=0 exceptions=0 io_calls=0` (SIGABRT,
return code -6). The default-profile execution passes its expected refusal.

Fix commit `c8922ce2e2adadd9c93ea6cbebea66f9bc0ad47b`, tree
`759424d65ca869edf15cd32e64e8bff79da6ed2d`, adds a diagnostic-only helper:

- Validate the existing cached TR selector, inclusive limit, and canonical
  two-byte I/O-map-base address before attempting a memory access.
- Read TSS+0x66 with supervisor page permissions and MMIO disabled. A page
  fault while fetching either byte takes priority over a prospective #GP.
- Account for pending A/D updates when the metadata aliases paging data.
  If the map base is below the cached TSS limit, retain the existing
  unsupported-user-I/O refusal without committing those updates.
- If the map base is at or beyond the inclusive limit, commit the metadata
  read's normal A updates and deliver #GP(0) through the existing handler.
  The I/O instruction does not retire and no port callback is invoked.

IOPL is fixed at zero by the admitted system-state flag mask. The existing
LTR path validates the available 64-bit TSS descriptor and marks it Busy;
this helper uses the cached TR, without re-reading a possibly edited GDT
descriptor. Initial prepared-TR callers retain the existing contract.

A present I/O bitmap and permitted CPL3 port transactions remain unsupported.
Short or unrepresentable TSS metadata retains explicit refusal. The ordinary
profile is unchanged, and CPL0 port I/O does not inspect the bitmap.

## Architectural reference

[Intel SDM Volume 1, 253665-086US, December 2024, section 20.5.2, pages
20-5–20-6](https://cdrdv2-public.intel.com/843827/253665-sdm-vol-1-dec-24.pdf#page=434)
describes bitmap checks when CPL exceeds IOPL, the two-byte permission
window, and the absent-map condition when its base is at or above the TSS
limit. The equality case is intentional: the final inclusive byte cannot
contain a complete permission window.

The deny-only oracle setup follows Linux's per-thread I/O permission APIs;
[mainline Linux ioport.c](https://github.com/torvalds/linux/blob/master/arch/x86/kernel/ioport.c)
was inspected on 2026-12-19 as the implementation reference. This mutable
reference is not a claim to pin the server's kernel source. No port
permission was enabled.

## Actual AMD64 oracle and its safety gate

The separate `tests/x64_user_io_native_oracle.c` program requires successful
`iopl(0)` and `ioperm(0,65536,0)` in its own process, then verifies
RFLAGS.IOPL=0, before any port instruction. A failure returns 77 immediately.

On the engineering Debian AMD64 server, kernel
`6.12.118+deb13-cloud-amd64`, PID 2535072 ran at 2026-12-19 01:26:18 UTC,
nice 19, with a 256 MiB address-space limit and a 10-second timeout. Both
deny-only calls returned zero. All 12 actual IN/OUT instructions (8/16/32
bits, DX/immediate) produced trap 13, error 0, with faulting RIP and unchanged
RAX/RDX. Exit status was 0 and stderr was empty. This is AMD64 host evidence,
not Switch evidence.

Oracle source: 4,350 bytes, SHA-256
`4da960fc330787ab7869aafa2818c262ad67fe5c93737ba51cb2871a68885f43`.
Executed binary: 16,760 bytes, SHA-256
`56d248b2d861f2f3fe1d8a58f8f09f9094beee532459f1c8c8b843ee5e7a62a0`.
It was built locally using GCC 14.2.0 with assertions enabled. The server
has no compiler; the copied binary requires only libc and symbols through
GLIBC_2.34, and ran against its verified glibc 2.41. The actual libc and
loader hashes are in the raw receipt.

The same binary on the local executor returns 77 with ENOSYS at `iopl(0)`.
The initial WSL deny-only probe also returned ENOSYS; no WSL port opcode
was attempted. These refusals are not counted as oracle successes.

The server's /tmp filesystem was full, leaving the first staging attempt
empty; the hash check stopped it before compilation or execution. A fresh
directory on /var/tmp had approximately 61 GB available. No unrelated files
were deleted, and no compiler, SDK, package, or hardware setting was installed.

## Guest qualification

The final fixture has 228 cases per runner mode: 144 absent-map cases
(12 encodings × 3 map-base boundaries × IF=0/1 × present/absent user stack),
plus 12 cases each for a present allowed bitmap, missing #GP gate, split-page
TSS metadata fault, instruction-fetch fault, CPL0 port access, short TSS
limit before a missing-page access, and MMIO-backed TSS refusal.

The diagnostic handler executes a real guest NOP, edits the saved RIP,
discards the error-code word, and executes IRETQ. Assertions check exact
#GP(0) frame contents, RF, original RIP/CS/SS/RSP, accumulator and DX
preservation, zero I/O callbacks and port retirements, guest resumption,
and fault priority. The default profile asserts refusal instead of #GP
delivery; the shared marker's IRET wording describes the diagnostic suite.

Actual local results on the frozen final source:

- TRACK_OS_XMM diagnostic fixture: 228 cases, reference runner, PASS.
- Default fixture: 228 cases, reference runner, PASS.
- Diagnostic UBSan: 228 cases, PASS; `-fsanitize=undefined` with immediate failure.
- Existing `x64-system-port-io` with TRACK_OS_XMM: PASS, including CPL0 bus
  behavior, callback failures, missing bus, unconfigured user refusal,
  and absent PCI configuration reads.

All final builds and runs above have exit status 0 and empty stderr. Before
adding the two extra guard categories, the original 204-case default binary
was byte-identical across the production change: SHA-256
`8db0bc477862f29a44252c28e79ac933020d63ce2840dd22c8d0869166ac0330`.

Root and runtime_analysis independently reviewed the frozen helper and
fixture. Runtime_analysis is preparing a separate bounded AArch64 full-five-
define/default qualification; its results are not claimed by this host
capsule and must carry their own exact source and artifact receipts.

## Build entry points

```text
build/x64-user-io
build/x64-user-io-default
build/aarch64/x64-user-io
build/aarch64/x64-user-io-default
check-x64-user-io
```

`check-x64-user-io` runs only synthetic guest controls. The standalone
`build/x64-user-io-native-oracle` is a separate explicit manual target;
it is not invoked by this aggregate or by the runtime builder/CI gates.

Expected diagnostic marker, for mode 0 and additionally mode 1 on AArch64:

```text
IN/OUT diagnostic absent-map #GP mode=0 cases=228: precise IRET, no user port effects, present-map refusal, fetch priority, CPL0 PASS
```

The default marker substitutes `default refusal`. The existing AArch64
port control also prints `AMD64 system/AArch64 scalar IN/OUT and absent PCI config: PASS`.
Mode 1 identifies the selected native runner path, without claiming that
every individual system instruction was emitted directly as native code.

## Sealed evidence and boundary

`qualification-records-01.tar.gz` preserves 54 exact-byte records: before
and final CPU/test sources, Make inputs, build and run logs, the exit-77
guard, and the actual Debian oracle source/binary/dependency receipts.
`manifest.json` lists each member's size and SHA-256 and the archive hash.
The archive was reopened and every member compared with its source bytes.

This is a reproduced CPU exception defect and a tested implementation.
It is not a claim that the live Ubuntu boot encountered this opcode, or
that a new Switch boot succeeded. Original guest images, physical-console
processes, hosted native06, and frozen native07 artifacts were not modified
or restarted by this lane. The change remains distinct from complete TSS
I/O bitmap support and from graphics hardware acceleration.
