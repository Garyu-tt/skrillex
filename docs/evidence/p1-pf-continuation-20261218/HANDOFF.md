# S33 page-fault continuation: preserved before-fix witness

Root's closed S33 record reports status 10, RIP `ffffffff821f2f9d`, data address
`000071c5c4d7a068`, opcode 48, retired 2211316985 and raw exit 3. The original
kernel mapping independently identifies `__put_user_8+0xd`, bytes `48 89 01`
(`mov %rax,(%rcx)`). No final architectural-state snapshot was available.
The stock /init announcement preceded the stop; no later userspace serial
output or graphics result is established here.

For an ordinary MOV data fault in system mode, `memory_fault` dispatches to
`deliver_page_fault`. Failed IDT delivery returns status 11; the already-active
guard returns status 10. Thus source control flow localizes this recorded stop
to the active guard. It does not identify the earlier fault/context that left
that state active. No claim of a physical PTI frame relocation is made.

## Source comparison

The delivery function and relevant IRET clearing block are byte-identical in:

- S31 source f393c246, explicitly pinned by its launcher.
- S33/native04 e044371, equivalent to published b3a033.
- Native05 23217fd, equivalent to published c6e936.
- Current 759b831, the base of this isolated branch.

`source-comparison.json` records full commits and hashes. The policy is
permanent refusal while `page_fault_active` remains set; only a matching
supervisor IRET frame or validated outer-ring return clears it. This is host
bookkeeping, not an architectural page-fault disable bit.

Independent original-kernel analysis found that the ordinary CPL0 return path
keeps the original frame. User-only frame relocation is already covered by
the existing outer-ring clearing rule. Consequently the moved-CPL0 witness
below is a real boundary defect, not proof of the exact physical path.

## Executed before-state controls

The new witness reuses the established real MMU/IDT fault fixture and runs
actual guest instructions. Both stores use the original `48 89 01` encoding.
Guest PTE installation, REP MOVSQ frame copy and IRET are executed, rather
than supplied as completed results by the host. The first store is retried
successfully and the second page stays absent.

| Control | Observed current behavior |
| --- | --- |
| Original CPL0 IRET frame | The second #PF is delivered; status 6, 3 retired, 1 new exception |
| Copied CPL0 IRET frame | Second store is refused; status 10, 2 retired, 0 new exceptions |
| Later put_user inside an entered handler | Refused after a retired handler instruction; status 10, 1 retired, 0 new exceptions |
| Guest stack switch and jump to another kernel context | Refused; status 10, 3 retired, 0 new exceptions |

The latter two controls do not rely on IRET relocation. The context-switch
control models the architectural RSP/RIP change, not a whole Linux scheduler.
Existing malformed-entry atomicity and zero-retirement handler-fetch controls
were also reused, including the latter's retry across two runner calls.
All controls above were run in the host reference backend. No AArch64 result
or production fix is claimed at this checkpoint. See `before-reference.txt`.

Root authorized the bounded retirement-based correction after narrow review.
The before-state witness was committed separately as
`fad704266b2f0cf86fb02c6b92b438ba4a490972`; its output and source-comparison
records remain unchanged.

Full build logs and witness output are retained under
`/workspace/scratch/bbd0941aa1fa/pf-continuation-validation/` and the sibling
`pf-continuation-build*.log` files. No Switch, active runtime, guest image,
CPUID feature or whole guest boot was changed or launched by this lane.

## Corrective candidate and host controls

The production change adds an internal last-page-fault retirement checkpoint
and one explicit persisted `page_fault_no_progress` bit. Only successful #PF
entry sets the checkpoint. A later fault is refused only at the same retired
instruction count. Saving/restoring the bit preserves the zero-retirement
handler-fetch refusal across runner calls, while earlier handler progress
allows a fault on the first instruction of the next call. Invalid bit values
and a bit set without active frame bookkeeping are rejected atomically.

Existing active/frame bookkeeping and IRET/SYSRET clearing rules remain intact.
An IRQ IRET does not erase the outer frame context. No clock/TSC measurement
is used as a proxy for instruction progress. This is a conservative host retry
bound, not complete architectural nested-exception or #DF qualification.
The exact preceding nested or switched context on physical S33 is unobserved.

Both independent read-only production reviews found no blocker. The reviewed
before-witness is now a regression target, `x64-pf-continuation`, which checks
successful second delivery for same/copied frames, handler nesting and guest
stack switches, including first-instruction faults after a cross-call boundary.
It also checks IRQ return preservation, malformed IDT retry, precise CR2/error
code/RIP/stack contents, unchanged target data, two zero-retirement retries,
recovery after the handler becomes executable, and invalid-state atomicity.

Fresh ordinary host and UBSan builds pass the new reference controls. Existing
system-fault, system-privilege and interrupt regression targets pass. At this
source freeze ARM qualification was pending; the subsequently completed record
is below. Required ARM markers are:

```text
Page-fault continuation reference: recovery and precise retry guards PASS
Page-fault continuation native: recovery and precise retry guards PASS
```

The AArch64 target is `$(BUILD_DIR)/aarch64/x64-pf-continuation`, with no runtime
arguments. Native06 must compile it with the same five CPU flags, `-UNDEBUG`
and both numerical libraries, coherently with the new public state field.

## Completed AArch64 qualification

The exact tested source is `f9bd549fbf5667536407b14b31e3047c9e411cfa`, tree
`5b273ef2a3b9ef39df61e9066d46992bd3312d2c`. The selected 546 build input files
were checked before building and again after all controls. Their sorted
path-NUL-SHA256-NUL inventory digest is
`d91ff26bdd051584436f1bf877144b10718a240a7c95b3727827c24e2d6edadf`.
The root Makefile plus include/source/third_party/tools/tests were selected;
this is a build-input byte seal, not a claim about unselected documentation.

A fresh isolated laptop WSL directory built both numerical archives and all
full-profile state users from these same bytes. No old object or archive was
reused. Full-profile CPPFLAGS were `-Iinclude -UNDEBUG` plus:

```text
-DSKR_DIAGNOSTIC_TRACK_OS_XMM
-DSKR_DIAGNOSTIC_X87_SOFTFLOAT
-DSKR_DIAGNOSTIC_SSE_SOFTFLOAT
-DSKR_DIAGNOSTIC_SSE_UNMASKED
-DSKR_DIAGNOSTIC_PROBE_AMD64_V1
```

The full-profile tests linked the fresh x87 archive followed by the base
SoftFloat archive. GCC 15.2.0 produced static AArch64 binaries; QEMU 10.2.1
ran them with `-cpu cortex-a57`. Qualification used at most two build jobs,
a 2 GiB virtual-address limit, 360-second build-stage limits and 120-second
per-test limits. The driver exited 0; no successful test was rerun.

| Fresh target/profile | Required observed result |
| --- | --- |
| `full/aarch64/x64-pf-continuation` | Both exact reference and native continuation markers above |
| `full/aarch64/x64-system-fault` | Reference/native IDT, fault recovery and IRET; native CR3-switch recovery |
| `default/aarch64/x64-system-privilege` | Native CPL3/RSP0, relocated outer IRET, successful SYSRET guard clearing, external IRQ/HLT recovery |
| `default/aarch64/x64-interrupt` | Precise PF error frame/RF/atomic entry and CPL3 IRQ/PF stack-switch/IRET controls |

The separate default targets did not receive the five experimental flags.
The verifier inspected the actual compiler command lines, required static
optimized assertion-enabled builds, checked the expected full/default flag
split and both full-profile library paths, and required each listed marker
exactly once. It also rechecked source bytes and hashed the completed logs,
driver, verifier, four executables, two numerical archives and three tools.

`qualification.json` is the copied receipt, with matching laptop/local SHA256
`53670a98c97b3e3267ad6efe0a9fbf4528c8bb3c4187b4743d5016caeb49cd10`.
`results.txt` is the verifier's exact required-marker transcript; the complete
raw output remains on the laptop at:

```text
/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0/p1-pf-continuation-bbd0941-01
```

The copied source, build directories, all raw build/test logs, `arm-qualify.sh`,
`verify-arm.py` and `verification.log` remain there. Local preparation scripts
and logs remain in the earlier `pf-continuation-validation` directory.

This establishes the bounded continuation and retry contract in both AArch64
execution backends under the stated full CPU profile, with separate default
compatibility controls. It is QEMU user-mode evidence, not a physical Switch
boot, fixed-cache, timing, complete nested-fault/#DF or graphics qualification.
The earlier physical S33 context remains unobserved. Native05, guest images
and physical hardware were not changed by this qualification.
