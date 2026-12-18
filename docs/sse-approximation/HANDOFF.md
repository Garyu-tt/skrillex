# Legacy SSE reciprocal candidate

Isolated base: `470bec0674b7f48c664a10df245715b84bd52b9d` (production unchanged
from root `e044371`). This is a future baseline gap, not an observed S33 stop.
No active runtime, CPUID capability or hardware action is changed.

Confirmed gap: no 0F52/0F53 in the existing SSE floating decoder and no other
RCPPS/RCPSS/RSQRTPS/RSQRTSS implementation. Production now appends two internal
floating operation values, uses the existing SSE_FLOAT register/memory paths,
and adds a local-status SoftFloat calculation. Existing enum values are retained.
The new operations remain under `SKR_DIAGNOSTIC_SSE_SOFTFLOAT`; no CPUID edits or
default capability promotion are included. This candidate has passed the local
AMD64 and reference-guest gates below, not an AArch64 or physical Switch run.

## Numerical contract

Intel SDM v093 Vol2B, RCP pp4-538..541 and RSQRT pp4-594..597:
https://cdrdv2-public.intel.com/929354/253667-093-sdm-vol-2b.pdf

Intel Vol1 §§4.8.3.5, 4.9.1.5, 11.5.2.2:
https://cdrdv2-public.intel.com/929351/253665-093-sdm-vol-1.pdf

AMD APM Vol1 rev3.24 §§4.7.4.10/.11:
https://docs.amd.com/api/khub/documents/sfvvekC9mDflu6vd3R0NXA/content

AMD explicitly discusses differing vendor approximation bits (GDC2019 slide18):
https://gpuopen.com/download/gdc-2019-s2-amd-ryzen-processor-software-optimization.pdf

Maximum relative error is 1.5*2^-12. RC, DAZ, FTZ and FP exception masks do not
change these instructions' calculation; all MXCSR flags/control bits are
preserved. NaNs are quieted with their original sign/payload, zero/denormal input
produces same-sign infinity, reciprocal infinity gives same-sign zero, and
RSQRT negative normal/-infinity gives 0xffc00000. Negative denormal is -zero
for this purpose and gives -infinity. Scalar destination upper96 bits remain.

The candidate uses RN f32 division for RCP; RSQRT uses RN f32 sqrt followed by
RN f32 division. For normal outputs, u=2^-24 gives error <=u and <=2u/(1-u),
respectively, well below the architectural bound. RSQRT's finite positive
intermediates/results are normal. All SoftFloat status is local and discarded.

The RCP tiny-result transition is implementation-dependent between magnitude
bits 0x7e7fe800 and 0x7e800c01. Intel's current PDF prints contradictory reversed
inequalities for the outer guaranteed ranges; do not repeat them as correct.
The explicitly variable interval includes 2^126 (0x7e800000). The local AMD64
oracle returns zero there; RN division returns minimum-normal0x00800000. Both
are admissible in that interval. The candidate flushes a computed subnormal,
not an arbitrarily copied vendor threshold. Tests must distinguish this
transition from ordinary relative-error checks rather than demand identical
vendor approximation bits.

## Validation

`make BUILD_DIR=<directory> check-x64-sse-approx` builds and runs both unmasked
and masked SSE profiles plus ordinary/default and TRACK-only refusal controls.
The pinned vendor check passes (42 byte-identical files). Per enabled profile:

- 10,808 actual AMD64 instruction cases, including 24 native page-boundary,
  alignment, noncanonical-address and LOCK exception controls using the saved
  signal-context MXCSR/XMM state.
- 29,580 API checks, 11,832 reference guest cases, and 36 guest fault/refusal
  controls. All64 exception masks, all4 RC values, DAZ/FTZ, clear/set sticky
  flags, all16x16 source/destination pairs, high registers and REX.W are covered.
- The corpus includes special values, all254 normal exponents with three
  mantissas and both signs, 1,024 deterministic random words, and the documented
  RCP tininess endpoints and neighbors. Ordinary results are checked against
  the architectural relative-error bound, not native approximation bits.
- Maximum measured native relative error: `0.000279260042589`; candidate:
  `8.94069631663e-08`; architectural limit: `0.0003662109375`.
- FS/GS, address32, canceled REX/repeated prefix, RIP-relative and SIB addressing;
  exact m32/m128 reads with the next page absent; preserved scalar upper96;
  #NM priority, EM/OSFXSR/LOCK #UD, alignment #GP, page faults and no MMIO callback.

The same enabled fixture passes with fresh SoftFloat and core objects built
using `-O1 -g -fsanitize=undefined -fno-sanitize-recover=all` and UBSan linking.
The existing `check-x64-sse-unmasked` also passes its unchanged 3,584
hardware/guest controls and historical corpus digest
`8229f8e44bdc42ddfd9f0523be34405c34b041618201f1d91597774332b768eb`, including
the #XM handler-mask/IRETQ/retry control. No old numerical receipts were changed.

Bounded result lines are committed in `results.txt`. Complete build and test
logs remain in `/workspace/scratch/bbd0941aa1fa/sse-approx-validation/`:
`check-v4.log`, `ubsan-build.log`, `ubsan.log`, `existing-unmasked.log`.
Earlier failed test attempts are preserved there too. The initial separate
actual AMD64 edge oracle is `edge-oracle.c` and `edge-oracle.log` in that folder.

Independent contract and production review by `/root/handoff_audit` found no
blocking numerical/decoder/control defect. Its documentation nit was fixed:
masked entry points require all masks for other operations, not these
no-exception reciprocal operations. The reviewer did not rerun numerical tests.

## Explicit remaining limits

The shared existing SSE_FLOAT memory path still reports fail-closed
`SKR_X64_RUN_MEMORY_FAULT`/`SKR_MACHINE_RANGE` for a noncanonical address rather
than delivering architectural #GP/#SS. The first new guest fault assertion
exposed this inherited gap. The committed fixture retains an exact refusal
check with no destination/MXCSR/retirement/A-D side effects; a separate actual
AMD64 oracle confirms #GP. This is an acknowledged mismatch, not architectural
fault qualification. Fixing the common floating and conversion address path
is separate from this bounded arithmetic candidate.

Conflicting/invalid mandatory prefixes (66/F2 for these opcodes), and VEX/EVEX
forms, retain decoder refusal. The existing memory layer's wrapped linear-span
limitations are unchanged. No AArch64 native execution, full-guest boot, physical
Switch result, SIMD throughput measurement or overall AMD64-v1 completeness is
claimed. AArch64 static targets `aarch64/x64-sse-approx` and
`aarch64/x64-sse-approx-masked` are provided for root's next build if needed.

## Follow-up hosted AArch64 qualification — 2026-12-18

Both existing AArch64 targets subsequently passed their reference and native
runner modes under `qemu-aarch64 -cpu cortex-a57`, without production edits.
The exact published source was `c6e936090dc7676cd1d82a3ee2c4057ddb241b93`, tree
`b2d7cef0308d80d9006dae30a287694100a0ca99` (root's equivalent of this candidate).
An immutable archive was downloaded to a fresh owned laptop WSL directory;
442 selected build-input files matched the local Git tree by content manifest.
Existing gcc/g++ and QEMU pins were checked; nothing was installed.

The primary target used all five current experimental definitions: TRACK_OS_XMM,
X87_SOFTFLOAT, SSE_SOFTFLOAT, SSE_UNMASKED and PROBE_AMD64_V1, each with the
`SKR_DIAGNOSTIC_` prefix. Assertions remained enabled and both freshly built
numeric libraries were linked. The valid masked control omitted SSE_UNMASKED
and PROBE_AMD64_V1; the initial attempt to retain the probe without unmasked
traps was correctly rejected by the existing compile-time guard. That failed
compile log is preserved; the successful primary test was not repeated.

Both valid profiles returned zero with the exact aggregate marker:

```text
Legacy RCP/RSQRT: hardware=0 API=59160 guest=23664 faults=72 PASS
Relative-error maxima native=0 backend=8.94069631663e-08; architectural bound=0.0003662109375
```

The guest/API/fault counts are twice the per-mode counts above. A future gate
must require exit0 and this exact marker, so silently skipping native mode
cannot pass. Native here means `SKR_X64_RUN_NATIVE` on the AArch64 build;
floating arithmetic still uses the shared SoftFloat/system executor. Zero
hardware cases means the actual AMD64 inline-assembly oracle is not run on ARM.

Source, tool, library and binary hashes, exact definitions, resource limits and
the retained full-log paths are in `aarch64-qualification.json`. The primary
binary SHA256 is
`cb0e1ec88bc927570bccd0fc583a67e0f6c9b055010f4a8097d6f18264c6c9c4`.
Builds used at most two jobs, a 2GiB virtual-memory limit per process, 240s make
stage limits and 120s per test. The isolated directory is
`p0/p1-sse-approx-bbd0941-01` beneath the existing laptop continuation directory.
No full runtime rebuild, hardware/USB/guest operation, native04/S33 change,
shared noncanonical-gap repair, performance claim or physical qualification
is included in this follow-up. Earlier local receipts remain unchanged.
