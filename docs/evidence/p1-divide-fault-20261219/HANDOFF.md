# Existing DIV/IDIV exception delivery: 2026-12-19 qualification

## Result and scope

The existing production implementation delivers architectural vector 0 for
the tested divide-by-zero and quotient-overflow cases. No production defect
was found and no production change was made. This test-only addition closes
the missing successful CPL3 IDT/TSS/IRET coverage and executes real faulting
AMD64 DIV/IDIV instructions as an independent oracle.

Base local commit `465887c5cd18245d908a5ff8abc9ddc459c2e034` is tree-equivalent
to published `52cb8cc7a118e51a3107e4f335bf425acbd28cde`, tree
`0b110dc8e29b80185bc7cda78d3d2108b2168bb4`. The production CPU implementation
is the frozen native07 implementation. Test commit:
`442948dc112f1f3e01f7bb7fbf6ab19b8c306af4`, tree
`e2e92182e311e5ce419de869f3974f25676fa071`.

`source/` and `include/` have no changes. In particular, the decoder,
`divide_pair`, `deliver_divide_error`, and interrupt-entry implementation are
byte-identical to the base. There is no before-fix failure to claim.

## Independent native AMD64 oracle

The Linux AMD64 process executes 80 actual DIV/IDIV register and memory
instructions. All 56 intentionally faulting instructions deliver SIGFPE
with trap number 0 and error value 0. The signal handler verifies the
faulting opcode bytes at the saved RIP, skips exactly that instruction,
and leaves the saved accumulator pair and divisor unchanged. The resumed
host code verifies those operand values. Another 24 divisions execute
successfully at unsigned-maximum, signed-minimum, and signed-maximum
quotients, checking the result, zero remainder, and register-width effects.

Fault inputs cover unsigned and signed zero divisors, unsigned quotient
overflow, positive signed overflow, the sign-extended minimum single-width
dividend divided by -1, one below the signed minimum divided by +1, and the
minimum double-width dividend divided by -1. Widths are 8, 16, 32, and 64;
the last case therefore includes the minimum 128-bit dividend.

The oracle runs at host CPL3. Guest CPL0 coverage below is emulator coverage,
not a claim to execute host kernel-mode instructions.

## Guest matrix

Each tested runner mode executes 552 fixture cases:

- 336 successful #DE deliveries: seven fault inputs, four widths, CPL0/CPL3,
  register/memory operands, IF=0/1, plus an unmapped-user-stack variant at CPL3.
- 144 successful boundary divisions using the same privilege/address/IF matrix.
- 56 missing-gate atomic refusals: all fault inputs, widths, and privilege levels.
- 16 absent-memory first-fault controls: signed divide-by-zero and signed
  minimum/-1 overflow, each width and privilege level; #PF precedes #DE.

The existing paged GDT/IDT/TSS fixture supplies the kernel stack. A synthetic
guest #DE handler executes NOP, MOV [RSP],R10, and IRETQ. The first one-instruction
budget retires only the handler NOP. The test checks vector 0, unchanged
operands and defined flags, preserved CR2, faulting saved RIP, RF in the saved
flags, original SS/RSP, an exact five-qword frame without an error-code word,
and sentinel bytes surrounding the frame. The next two guest instructions
change only the saved return RIP and execute IRETQ. A final guest instruction
proves that execution resumes at the chosen CPL0 or CPL3 destination.

The missing-gate cases verify zero retired instructions and zero committed
exception entries, unchanged registers and flags, unchanged kernel stack,
GDT, and page tables. Valid division result flags are deliberately unspecified.

## Commands and actual local results

`tools/build/divide_fault.mk` provides these targets:

```text
build/x64-divide-fault
build/x64-divide-fault-default
build/aarch64/x64-divide-fault
build/aarch64/x64-divide-fault-default
check-x64-divide-fault
```

The diagnostic target enables `SKR_DIAGNOSTIC_TRACK_OS_XMM`; the default
target does not. Full-profile compilation can supply the remaining profile
defines and numeric libraries through the existing CPPFLAGS/LDFLAGS route.

On the exact final test source, diagnostic, default, and UBSan host builds
and runs all completed with exit status 0 and empty stderr. UBSan used
`-O1 -g -fsanitize=undefined -fno-sanitize-recover=all` and linked
`-fsanitize=undefined`. Compiler argv, stdout/stderr, binary hashes, and
execution receipts are preserved in `host/` and `manifest.json`.

Each final host run printed:

```text
Native AMD64 DIV/IDIV oracle: cases=80 faults=56 vector=0 error=0 preserved operands PASS
DIV/IDIV #DE mode=0 cases=552: CPL0/CPL3 TSS IRET, precise frame, unchanged operands, PF priority PASS
```

The first compilation failed because the new oracle macro's indentation
triggered `-Werror=misleading-indentation`; its raw output is retained.
Braces fixed that test-only compile error. Initial passing runs and final
runs are named separately; no failure was relabelled as an execution result.

The root agent independently reviewed the oracle, case expectations,
no-error-word/RF frame, actual guest IRET/resume, and #PF priority assertions.
The separate runtime-analysis lane is preparing bounded AArch64 integration
qualification with its privileged-GP extension. Those results are not claimed
here; their source pins and receipts must remain explicit.

## Evidence boundary

The server runs above execute the reference backend, plus the real AMD64
fault oracle. AArch64 qualification should require the additional `mode=1
cases=552` marker, which means the native runner path was selected; it does
not mean every DIV/IDIV operation itself was emitted as native code.

These are synthetic CPU exception controls. They do not demonstrate a new
Ubuntu boot, physical Switch acceptance, or performance gain. The original
guest, physical S34, hosted native06 process, and frozen native07 runtime
artifacts were not modified or restarted by this work.
