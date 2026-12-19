# Exact stock glibc baseline ISA gate

The original Ubuntu full boot from frozen source
`f393c2468a791dbaf3c8d740eebcc2539623e246` reached `/init`, where the unchanged
dynamic loader rejected `/lib/x86_64-linux-gnu/libc.so.6` with `CPU ISA level is
lower than required`. PID1 then exited 127 and the kernel panicked. Full guest
evidence is in the separate `p1-stock-isa-panic-20261218` packet. This packet
reproduces the CPU-contract decision in milliseconds, without starting Linux
again, changing any guest library, or changing production CPUID.

## Original inputs

Both files are **Ubuntu GLIBC 2.39-0ubuntu8.8** extracted from the original
initrd, not replacements from the analysis host:

| File | Bytes | SHA256 |
| --- | ---: | --- |
| `ld-linux-x86-64.so.2` | 236616 | `cd4df4f3c7b83673d61189bf2eaebd33ca4f2853ab9772b8a25e025ef99b1e81` |
| `libc.so.6` | 2125328 | `8db37cf3f2169f59a0f07ef1fea308c35656668c64c8ff294e1860f4121eb161` |

`record_stock_isa_inputs.py` opens the originals read-only without following
symlinks, checks their exact digests and stable file identity, and parses the
ELF64 PT_NOTE records. Its unchanged output is `notes-01/inputs.json`.
The libc GNU property **type 0xc0008002, size 4, value 1** is
`GNU_PROPERTY_X86_ISA_1_NEEDED = x86-64 baseline`. It does not require v2/v3.
The loader's own CET compatibility property is a separate note and does not
change this result.

The retained upstream glibc 2.39 sources explain the contract: usable CMOV,
CX8, FXSR, MMX, SSE and SSE2, plus raw CPUID FPU, establish baseline.
`dl-prop.h` rejects a library if any needed ISA bit is absent. The upstream
files are reference material with hashes and original license notices; the
tested bytes are from the exact installed Ubuntu binary, so no equivalence
with an unexamined distribution source patch set is assumed.

## Exact executable witness

`tests/fixtures/p1_ubuntu_isa_gate.h` preserves two original file/virtual spans:

| Span | Purpose | SHA256 |
| --- | --- | --- |
| 0x190b5..0x1952a, 1141 bytes | Inlined ISA classifier and original branch destinations | `6e5d9fd83f3b9f08b6f07fb608f83582de9a15b11f714c8e4496210c1abfbd4f` |
| 0x2268a..0x2269d, 19 bytes | Actual `~available & needed` rejection branch | `2740cc3e317a52fd07019ba39a9ba156b5c1c22ef962f290a535ff0bf60db305` |

The fixture retains original relative displacements and maps a fixed high load
bias. An instruction budget stops immediately after the classifier writes its
result or after the property branch; the executable instructions are not
patched with a synthetic return or trap. The native loader epilogue and fatal
printing function are not executed. This is an instruction-level contract
witness, not a reconstruction of a complete loader process or all its state.

The test first executes **real guest CPUID at CPL3 through the production
system runner**, compares all four returned registers with the shared CPUID
implementation, and feeds the actual EDX value to the unchanged classifier.
Higher ISA levels are absent in this bounded witness. It then executes the
original property branch using the libc's needed value 1.

| Build profile | Actual CPUID.1 EDX | Classifier ISA bits | Needed | Original branch |
| --- | --- | ---: | ---: | --- |
| Default | 0x0000a070 | 0 | 1 | Reject |
| Current LD16 diagnostic flags | 0x0000a071 | 0 | 1 | Reject |

The diagnostic profile's extra FPU bit does not establish baseline. It still
omits CX8, FXSR, MMX, SSE and SSE2. Both binaries pass the witness's assertions;
that means the rejection is reproduced, **not that the guest problem is fixed**.

The same unchanged instruction spans run over all **128 combinations** of the
seven baseline features. They establish level 1 only when the complete tested
contract is present. For each combination, **three property values** exercise
384 acceptance/rejection branches. Additional controls separate raw FPU from
usable feature bits, verify exact memory updates, preserve the synthetic link
map, and assert no interrupt, exception or MMIO transactions. These synthetic
feature masks are test inputs only; no production bit is enabled by this work.

## Reproduce and qualify

```sh
make -j2 build/x64-stock-isa-gate build/x64-stock-isa-gate-diagnostic
build/x64-stock-isa-gate
build/x64-stock-isa-gate-diagnostic
python3 docs/evidence/p1-stock-glibc-isa-gate-20261218/verify_fixture.py
```

Strict host compilation and both reference runs passed. Commands, output,
binary hashes and elapsed times are retained in `build.log` and `tests.json`.
The host did not support native AArch64 execution; no ARM result is claimed by
these receipts. Portable AArch64 Makefile targets are provided for the existing
cross-toolchain qualification:

```sh
make -j2 build/aarch64/x64-stock-isa-gate build/aarch64/x64-stock-isa-gate-diagnostic
qemu-aarch64 -cpu cortex-a57 build/aarch64/x64-stock-isa-gate
qemu-aarch64 -cpu cortex-a57 build/aarch64/x64-stock-isa-gate-diagnostic
```

Both fixtures are included in their corresponding host/ARM test lists. A
future truthful baseline advertisement can change the production readback to
acceptance without making the fixture expect the old incomplete mask.
Full feature implementation and admission remain separate work. Do not remove
the ELF property or bypass the loader check.

The verifier checks saved artifact hashes, the libc property and exact fixture
bytes. Optionally pass `--original-loader /path/to/ld-linux-x86-64.so.2` to
verify the complete original file digest and compare the preserved spans.
