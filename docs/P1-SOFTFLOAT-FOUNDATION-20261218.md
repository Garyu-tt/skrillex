# X86 floating-point foundation — 18 December 2026

## Why this change exists

The unchanged Ubuntu guest now exposes the virtual CPU's incomplete baseline
contract. The original gzip-initrd run reaches `/init`, but glibc rejects its
effective ISA level. The required GNU property is ordinary x86-64 baseline,
not x86-64-v2. Advertising SSE/SSE2 before implementing their arithmetic,
state and exception behavior would hide the real defect.

This change provides a bounded, independently checked arithmetic building
block. It does not modify the kernel, libc or distribution packages; it does
not decode more guest instructions, change CPUID or replace a running guest.
The decoder/state/exception work remains a separate integration step.

## Implementation and choice

The C ABI in `include/skrillex/x86_softfloat.h` accepts raw IEEE bit patterns,
an operation and MXCSR, and returns result bits plus newly raised exception
flags. It covers f32/f64 add, subtract, multiply, divide and square root.
Four x86 rounding modes and DAZ/FTZ controls are supported. Incoming sticky
flags do not contaminate the per-operation result; a future instruction
executor must merge them into the guest's architectural state.

All six MXCSR exception masks must currently be set. An unmasked request
returns `SKR_X86_FLOAT_UNMASKED_UNQUALIFIED` before changing the output.
Reserved MXCSR bits, invalid operations and null outputs are rejected.
The interface deliberately does not pretend that masked arithmetic supplies
the priority, suppression and precise-trap semantics of an unmasked SSE
instruction. No integer conversions, comparisons, estimates, x87 80-bit
arithmetic, packed-lane commit rules or guest #XM delivery are qualified here.

The implementation reuses 42 exact files from the
[pinned Bochs SoftFloat3e source](https://github.com/bochs-emu/Bochs/tree/0fa85971024ed751d9660a3c9fdc56df07e6984b/bochs/cpu/softfloat3e).
The adapter passes a new `softfloat_status_t` on every call. Unlike importing
the default global or TLS rounding/exception controls described in the
[original SoftFloat porting documentation](https://www.jhauser.us/arithmetic/SoftFloat-3/doc/SoftFloat-source.html),
this keeps independent virtual CPU calculations independent without a global
lock or thread-affinity assumption. This does **not** make a guest CPU safe
to retire arbitrary instructions concurrently.

The small wrapper compiles as C++17 and exposes C linkage. It uses no
exceptions, RTTI, allocation, constructors or C++ standard library. The
regression program is compiled and linked with the C compiler. Its pthread
dependency belongs only to the concurrency test. The vendor files retain
their full notices and BSD 3-clause license; a complete inventory/hash check
runs with each explicit check target and remains effective under Python `-O`.

Build rules live in `tools/build/x86_softfloat.mk`, included after the normal
Makefile targets. The existing default `all` target and guest runtime source
lists remain unchanged. The backend is not silently linked into current
physical builds.

## Reproducible qualification

The fixed corpus enumerates 28 edge values per format, every pair, five
operations and all 16 rounding/DAZ/FTZ controls, plus 512 deterministic random
pairs for each format/control/operation combination. This totals **207,360
cases**. It covers signed zero, normal/subnormal boundaries, overflow,
underflow, infinities, quiet/signalling NaNs, operand precedence and rounding
ties. Actual AMD64 scalar SSE instructions compare **both** result bits and
the six newly raised MXCSR flags for each case. The hardware control word is
saved/restored around the instruction. A hardware DAZ capability check gates
the oracle; a missing capability is an explicit exit77, not a passing test.

The ordered corpus encodes width, operation, control, both input words,
result and flags in explicit little-endian fields and hashes the entire
stream. The native-checked SHA-256 is:

`e0d03f336e360e4e546ca67ae5bb5767eca6d6bbe517308328de3e0d415f5c3f`

The same corpus passes on the build host and Windows Ubuntu WSL with the real
AMD64 oracle. The AArch64 GCC build executed under QEMU produces the identical
SHA-256. These are architecture qualification results, not physical Switch
execution or desktop acceptance. The host UBSan run also passes with
non-recovering undefined-behavior checks on both adapter and vendor objects.

Four pthread workers then execute **200,000 additional calls**, holding
different rounding/DAZ/FTZ settings and pre-set sticky flags. Halfway rounding
and invalid square-root results are checked against explicit expected bits
and flags. Host MXCSR is unchanged after the complete test. Independent
argument controls verify rejection and output preservation.

The 32 AArch64 objects (31 upstream units plus the adapter) link into a
relocatable object with the C driver. Its undefined-symbol set is empty,
and the ELF contains no TLS or constructor sections. The exact combined
object SHA-256 is
`9798308cd02ddf85456064bc91560ad8ef97aa2ea0ab66ec3ee0bf0b1d3c6bcc`.
The raw compiler commands, outputs and tool versions are retained in the
[evidence directory](evidence/p1-softfloat-foundation-20261218/).

Run the available checks explicitly:

```sh
make -j4 check-x86-softfloat-oracle
make -j4 check-x86-softfloat
make -j4 check-x86-softfloat-aarch64
```

The first requires an AMD64 host with DAZ. The second runs the deterministic
corpus against its previously hardware-checked digest on the current host.
The third uses `aarch64-linux-gnu-g++`, the C cross-linker and `qemu-aarch64`.
The CI workflow defines separate native AMD64 and ARM64 jobs with UBSan.
The saved local/WSL results do not assert completion of those CI jobs.

`python3 tools/verify_softfloat_evidence.py` verifies the sealed source and
result inventory, raw WSL command receipts, native-checked corpus and the
independent review. The deliberately preserved failed `lscpu` invocation
is diagnostic collection only; `host-cpu-selected.txt` records the readable
host CPU identity fields used alongside the actual native instruction oracle.

## Next acceptance boundary

Before enabling any complete CPU feature bit, implement and qualify the
remaining instruction family, unmasked exception priority, architectural
state updates, operand alignment/fault ordering, packed-lane suppression,
transactional memory and context-switch semantics. Keep the existing
CPUID audit honest while those pieces arrive. No claim of KDE, shader
execution, hardware guest rendering or a full Linux boot follows from these
arithmetic results.
