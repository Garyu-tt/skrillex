# System SARW16 acceptance evidence

Status: qualification plan for one deliberately narrow decoder/emitter form. This document is not evidence that any test or hardware run has passed.

Related implementation contract: [Freestanding AMD64 translation](x64.md), which currently documents only:

`66 41 D1 7C 24 1C` — `SAR word ptr [r12+0x1c], 1`.

## Exact supported form

| Property | Required value |
| --- | --- |
| Operand | 16-bit memory destination |
| Operation | Arithmetic right shift |
| Count | Implicit one |
| Prefix | Operand-size 66 and REX.B 41 |
| ModR/M | 7C |
| SIB | 24 |
| Displacement | disp8 = 1C |
| Effective address | R12 + 0x1c |
| Memory | Checked ordinary RAM only |

This is a single admitted encoding, not general memory SAR support.

## Required acceptance layers

| Layer | Required assertion | Evidence to record |
| --- | --- | --- |
| Decode | Exact byte sequence consumes six bytes and lifts one word SAR memory operation | Test name, source SHA, decoded length and USIR dump |
| Negative decode | LOCK, FS/GS, REX.W, other groups, count forms and other addressing forms reject | Each byte vector and rejection code |
| Preflight | Unsupported or invalid destination is rejected before state publication | Register/flag/memory snapshots |
| Reference semantics | Word result and CF/OF/SF/ZF/PF match an independent x86 oracle; AF is undefined; DF is preserved | Input/output vectors and oracle version |
| Native emission | AArch64 result matches reference for boundary and randomized inputs | Compiler, QEMU version, exact command and SHA |
| Memory transaction | Read and write are staged; failed preflight leaves bytes and flags unchanged | Before/after memory and CPU state |
| Page boundary | Cross-page operand is rejected before mutation under this single-form contract | Two-page fixture and unchanged snapshots |
| MMIO | Device-backed operand is rejected before callback | Callback count remains zero |
| Switch qualification | Build artifact is produced and identified; no physical result implied by QEMU | Artifact hash and workflow/device evidence separately |

## Minimum semantic vectors

Use both signs and values around the sign boundary:

- `0x0000`, `0x0001`, `0x0002`, `0x7fff`;
- `0x8000`, `0x8001`, `0xffff`;
- patterns `0x5555` and `0xaaaa`.

For every vector, seed all flags to both zero and one where definedness permits. Verify CF receives the last shifted-out bit, OF is cleared for count one, SF/ZF/PF describe the 16-bit result, AF becomes undefined, and DF is unchanged. Do not infer flags from the host AArch64 condition flags; compare guest architectural state.

## Failure atomicity

Capture the guest registers, definedness mask, flags, memory bytes, guest PC and callback counters before each negative/faulting case. The test passes only if the documented stop is returned and every state element that must remain unchanged is byte-for-byte identical. In particular, a decoder rejection is not allowed to leave a partial USIR instruction, and an emitter/preflight rejection must not partially publish output bytes.

## Reporting template

For each layer record:

- source commit SHA;
- test and exact command;
- host/compiler and QEMU versions;
- expected and actual result;
- artifact or log digest;
- skipped/unsupported cases;
- independent reviewer and review state, if any.

Do not combine Host, AArch64/QEMU, Switch build and physical Switch evidence into one undifferentiated PASS. A passing earlier layer does not imply a later layer passed.
