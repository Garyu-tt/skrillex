# Original Ubuntu libc LEA address-size correction

Physical S34/native06 reached the original root filesystem and systemd PID 1,
then stopped after 4,002,764,588 retired instructions at `67 8d 51 ff`:
`lea edx,[ecx-1]`. The complete 15-byte fingerprint and read-only extraction
from the unchanged original root image identify libc offset 0xc7aaf, SHA256
8db37cf3f2169f59a0f07ef1fea308c35656668c64c8ff294e1860f4121eb161.
The independent hosted native06 reference stopped on the same fingerprint.
Physical preservation is in Exoboot commit c7e7fb9c096d48634140f2fa54ecb541359b63b3.

The before witness compiled against source 64c5419c's exact lift file and
reproduces unsupported status/zero retirement for the S34 encoding and
operand16 LEA. An ordinary 32-bit LEA control still succeeds. Its source,
compile invocation, output, and hashes are retained.

## Implementation

A System Mode fallback decodes only LEA's prefix/ModR/M/SIB forms. It handles
address32 wrapping, operand16/32/64, extended registers, effective REX order,
RIP/EIP-relative and no-base addresses, and the 15-byte instruction limit.
LEA ignores segment bases and performs no memory access. LOCK, register-only
ModR/M and unrelated address-size instructions remain rejected. Ordinary
application-mode scope is preserved.

Emission uses the existing narrow-register read/write primitives. A 16-bit
result preserves the destination's upper bits; 32-bit writes clear them;
EA32 is wrapped before zero-extension into a 64-bit destination. Register
aliases and flags are preserved according to the actual instruction.

## Completed validation

The final source SHA256 is
278cca6e7fb1b5fcb93db05ec47a5e272cf7300442301f97ddc930240b21cd81.
The final regression SHA256 is
41249ccd313d2a41307dbc3b2c05cf116c5d9cdd0ec945d3a9babe153ad0e3bf.
Both ordinary and full experimental profiles pass 2,361 actual AMD64 oracle
comparisons and corresponding reference cases, 45 instruction-fetch cases,
and 7 invalid/length controls. Existing x64-lift and x64-paged pass on the
changed source. All final run stderr files are empty. Counts repeated across
profiles are not additional distinct instruction encodings.

The first system-fixture attempt failed before LEA with invalid argument:
its caller had omitted the required mapped LAPIC and loaded GDT. The original
test and failure remain retained. The corrected fixture installs the actual
LAPIC model and valid CPL3 descriptors; production admission was unchanged.

Independent review in `independent/` separately checks 1,204 actual AMD64
executions and 1,882 truncated windows, flags/all 16 registers, invalid forms,
prefix order, address wrapping, and the final fixture/Make/CI integration.
Its report describes its own compiler/profile/sanitizer coverage.

The Make dependency lists include the test before prerequisites are expanded.
CI runs it on native AMD64 and native AArch64, in ordinary and full profiles;
exact architecture-specific markers are required. ARM output explicitly says
the separate native AMD64 oracle is unavailable on that host.

At this commit, no corrected binary has run on physical Switch and ARM64
qualification remains pending. The next full runtime build must use this
exact committed source, pass mandatory ARM and AMD64 LEA gates, and then be
qualified physically before claiming the S34 stop is resolved on equipment.
Ubuntu, the working A slot, common IPL and physical SD are unchanged.
