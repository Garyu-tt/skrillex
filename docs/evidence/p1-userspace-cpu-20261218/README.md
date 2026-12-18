# P1 userspace CPU fix: SYSRETQ and the page-fault guard

Source commit `e190f7f2cedbf06c43a895f79d34b0782e6572fd` fixes a stale
supervisor page-fault guard when a validated SYSRETQ returns to CPL3. This
packet records focused regression tests, an original-glibc diagnostic replay,
and the exact native AArch64 candidate build. Physical acceptance belongs to
the separately captured Exoboot run; none is claimed by this packet.

## Fault and correction

The original glibc image on predecessor `796464fae024c06d781b269788fbcca54792622e`
stopped at user RIP `0x4e18ce`, on a CALL stack write to `0x7ffe16955758` with
page-fault error 7. The retained diagnostic has CPL3, `pf-active=1`, and stale
`pf-return-rsp=0xfffffe0000002fd8`. Its final slice records one SYSRET and one
CR3 write, with no IRET. See [the original log](glibc-before/runner.log).

Skrillex already cleared this guard after a validated outer IRETQ. SYSRETQ
left it set, so a later valid user page fault was rejected as nested supervisor
fault handling. A kernel can schedule another task while handling a fault;
its later return to userspace does not need to use the original entry stack.

The change clears `page_fault_active` and `page_fault_return_rsp` only after
`skr_x64_syscall_return` succeeds. Successful SYSRETQ enters CPL3; the old
supervisor context is no longer active. Existing syscall validation and failure
returns are unchanged. The architectural reference is the SYSRET instruction
entry in the [Intel Software Developer's Manual](https://cdrdv2-public.intel.com/671200/325462-sdm-vol-1-2abcd-3abcd.pdf).

## Regression that fails on the predecessor

`tests/x64_system_privilege_regression.c` now enters a real user page fault on
a supervisor-only page. Guest instructions restore RCX, R11 and RSP from its
frame, then execute SYSRETQ. The success case verifies CPL3, a cleared guard,
unchanged stacks and page permissions, and a fresh page-fault entry on the
same denied access. Failed noncanonical-target, disabled-EFER.SCE and invalid
selector cases verify no retirement and preservation of the guard, frame,
general registers and flags. The existing nested and relocated IRET cases
remain in the suite.

The same new test linked against unchanged predecessor production source
fails on the guard-clear assertion, exit `-6`. See [predecessor.json](predecessor.json)
and [predecessor.log](predecessor.log). After the fix, the privilege, page-fault
and syscall suites all pass. The syscall suite includes 128 paired user/kernel
round trips. Native AArch64 executions under QEMU also pass both interpreter
and native modes; QEMU is explicitly software validation.

```sh
make -j2 build/x64-system-privilege build/x64-system-fault build/x64-system-syscall
build/x64-system-privilege
build/x64-system-fault
build/x64-system-syscall

make -j2 CROSS_CC=aarch64-linux-gnu-gcc build/aarch64/x64-system-privilege build/aarch64/x64-system-fault build/aarch64/x64-system-syscall
qemu-aarch64 -cpu cortex-a57 build/aarch64/x64-system-privilege
qemu-aarch64 -cpu cortex-a57 build/aarch64/x64-system-fault
qemu-aarch64 -cpu cortex-a57 build/aarch64/x64-system-syscall
```

Host results: [candidate-tests.json](candidate-tests.json). Native results and
exact binary hashes: [native/native-tests.json](native/native-tests.json).

## Hosted integration evidence

The original glibc image and S27 kernel were replayed without guest input using
the preserved [launcher](hosted/run_glibc.py). This real diagnostic advances
past the old failure and exposes a later unsupported instruction. It does not
reach a glibc shell.

| Source | Original glibc result | Retired instructions | Exit |
|---|---|---:|---:|
| `796464f` | Page fault at `0x4e18ce`, stale guard after SYSRET | 121926982 | 3 |
| `e190f7f` | Unsupported `66 44 0f fc c1` at `0x4c04df` (PADDB XMM8, XMM1) | 122609477 | 3 |

Full after-run [receipt](hosted/glibc-after/result.json),
[diagnostic log](hosted/glibc-after/runner.log) and [UART](hosted/glibc-after/serial.log)
are retained unchanged. Kernel SHA256 is
`5e43f34f7364836e86267b5510000188c989d9117b08acf325db2f5ac85e7db7`;
original glibc image SHA256 is
`f70507a9ce1f00baac2b7b4c6b087221154edade07dabd3509e5e231515b355c`.

The separate Exoboot dynamic musl probe also confirms this boundary. With its
same image and unchanged S27 kernel, unchanged S27 runtime stops on another
stale-guard user CALL before dynamic main. Exact `e190f7f` reaches PT_INTERP
main and passes file I/O, mmap/protection, fork/exec/wait, two-thread TLS and
explicit futex wait/wake, then reports probe exit 0 and a prompt. The identified
auxiliary runner was stopped after the complete suite; its raw status `-15`
is not a guest exit status. The copied [validation index](dynamic-probe-hosted-validation.json)
comes from Exoboot local evidence commit
`2e12d4c64eee74111d509d3e2e5875cc2377c332`, directory
`docs/evidence/p1-userspace-20261218/`. Full UART and reproducible probe sources
are owned by that packet. This establishes the bounded userspace probe, not
complete distribution, network, GPU or KDE support.

## Source and native artifact identity

The build source tree is `a41d2f7f965d1d812399661992ec1bc3cbbdec08`.
The hosted binary was built from the exact patch on the predecessor; before
the successful dynamic integration run, the isolated VM checkout was changed
to the clean exact commit. [exact-commit.json](hosted/exact-commit.json) records
that the verified source and binary bytes remained unchanged.

| Artifact | SHA256 |
|---|---|
| Hosted static `ld16-reference` | `e9e751fbb68dd3538911935895e2fb7bff3d2f9d8a8c1818d5ba87c0a42b72ec` |
| Native static AArch64 `ld16-fixed-replay`, 927016 bytes | `54395c0f5c77aab58a79b5ce78469c0a36fa1105f54ec58b58a757a480690c23` |
| Exact source archive, 6871040 bytes | `e042f6046cd1a590f552bb9f76c8b39e6f0dd419e1471b6232c2129f77a404af` |

The native build reuses the already installed WSL compiler and static libc,
with a private source clone/archive. [The build receipt](native/build-receipt.json)
pins compiler, libc, source archive, command and output. [readelf.txt](native/readelf.txt)
verifies static AArch64 identity. The previous laptop checkout and accepted
S27 runtime remain untouched.

`manifest.json` binds every file in this packet, excluding the manifest itself.
Raw logs retain original bytes. Timestamps within receipts are UTC.
