# Original Ubuntu reaches /init, then rejects the guest CPU ISA

This packet records a completed **guest fatal error followed by authorized
external termination**. It is not a natural unsupported-instruction stop and
does not establish a working userspace, desktop or guest-rendered frame.

## Fixed inputs and observed outcome

The original gzip-initrd run used source
`f393c2468a791dbaf3c8d740eebcc2539623e246`, tree
`a3a37993b2203f63f440b75341591e6fed73adf5`, and the exact hosted runner SHA256
`189588fae7a70306c105f5ec7202c60f575c502c223721259de92b939c9bab85`.
Its complete command, host-library environment, limits and process identity are
preserved under `final/run-01/`. The prior build receipt remains in
`../p1-stock-rdssp-capture-20261218/`; no live code or guest file was modified.

Guest start was **2026-12-18 15:47:02 UTC**. The preserved serial log establishes:

| Guest serial time (seconds) | Actual event |
| --- | --- |
| 244.481454 | Soft lockup warning during the kernel-map W+X page-table check. The stack reaches `ptdump_walk_pgd_level_checkwx` from `mark_rodata_ro`. |
| 265.285309 | That W+X check completes: passed, no W+X pages found. |
| 265.792078 | The kernel announces the user-space page-table check. |
| 292.481393 | A second soft lockup warning. The stack is `ptdump_walk_user_pgd_level_checkwx` → `pti_finalize`, a distinct pass. |
| 299.157454 | The second W+X check also completes: passed, no W+X pages found. |
| 299.168508 | `Run /init as init process`. |
| Immediately afterwards | Original `/lib/x86_64-linux-gnu/libc.so.6` reports `CPU ISA level is lower than required`. |
| 299.323201 | Kernel panic: `Attempted to kill init! exitcode=0x00007f00`. |
| 299.401186 | End of the printed panic. |

Both page-table walks demonstrably finished. Repeated sampled PCs in
`effective_prot`, `ptdump_pte_entry`, and page-walk helpers were not sufficient
on their own to establish progress; the completed checks provide that evidence.
The warnings and resulting kernel taint remain real observations. This packet
does not assume every DBT watchdog warning is harmless, infer a per-address
walk trace, or alter the kernel watchdog, W+X checks or PTI.

The runtime's deterministic TSC advances with retired instructions and the
LD16 peripheral divider is eight. This is relevant to future virtual-time
calibration, but it does not by itself explain the exact warning duration or
validate scheduling latency. Original guest timestamps are not host elapsed
times. The bounded observer records host UTC and process identities separately.

## Sealed evidence and controlled termination

At 16:52:33 UTC, after the complete panic had been copied and hashed,
the authorized owner signalled only supervisor PID `1414228`, starttime
`180264772`, using a Linux pidfd. The owned timeout child was PID `1414533`,
starttime `180268327`, and the runner was PID `1414534` with the same starttime.
The procedure verified executable, parent relationship and starttime before
signalling. The supervisor then used its existing identity-checked process-group
cleanup path. `observer/panic-seal-01/` retains the before-signal receipt,
exact log bytes and signal record. The expanded run received no signal.

The supervisor recorded end time **16:52:34 UTC**, elapsed **3932.573766 s**,
exit **−15**, and `stop_reason=supervisor-signal`. Its original result JSON is
SHA256 `46d6396339a25750b74a8d40214cf1152e37bc981bff85db4330eefddc118c1c`.
There is no final instruction fingerprint: the runtime was executing the
kernel's panic path rather than stopping on an unsupported opcode. Last printed
retirement is a sample, not the exact fatal instruction count or final count.

The read-only source disk retained its inode/metadata identity and SHA256.
The fresh mutable disk also ended with the original 3 GiB content digest
`32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202`.
There is one configured software scanout and only presenter lifecycle events;
no guest frame or KDE acceptance is claimed. Host RNG values were not read or
logged. Kernel-generated serial diagnostics are retained verbatim.

The final archive was collected only after the runner identity had disappeared.
`final-archive.json` pins that export, whose original compressed SHA256 is
`e88a47ed90acab07e1df236f8723679d724308068610d0f93b6a55f465d2fe94`.
The raw files are expanded here for inspection. `observer/trace-01/` preserves
bounded repeated log prefixes, sample timestamps and unchanged process identity.
The upstream Linux v6.8 source files in `observer/primary-source/` are reference
material with URL/hash receipts, not an assertion that Ubuntu's backported
kernel is byte-identical to upstream. The matching installed System.map is
documented in `../p1-kernel-inflate-symbols-20261218/`.

## Exact libc requirement and next implementation work

Read-only parsing of the original initrd libc gives Ubuntu GLIBC
**2.39-0ubuntu8.8**, SHA256
`8db37cf3f2169f59a0f07ef1fea308c35656668c64c8ff294e1860f4121eb161`.
Its GNU property `GNU_PROPERTY_X86_ISA_1_NEEDED` is **1: x86-64 baseline**.
This is not a v2/v3 requirement. The frozen diagnostic CPUID exposes FPU and
CMOV but omits CX8, FXSR, MMX, SSE and SSE2. An isolated unchanged-loader
instruction witness reproduces the rejection; its implementation and controls
are qualified in the separate CPU-contract packet.

The next work is implementation and qualification of missing baseline families,
followed by a coherent CPUID/state contract. Existing partial instruction support
does not establish an entire advertised feature. Do not patch glibc, suppress
its check, or turn on feature bits solely to pass this gate. At this snapshot
the independent tasks are CX8/CMPXCHG8B, MMX, and FX/MXCSR control-state support.

## Separate expanded-initrd run remains active

The concurrently authorized run is
`/srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-expanded-01`.
It uses the same frozen f393 source/binary, original kernel, original logical
rootfs, and a new mutable disk (inode `12394544`). The original mutable disk
was not reused. Its plan SHA256 is
`ed369fbe699e61a3622130560ca3afe0b68cffe63ec4146d13f4ff7d878fc007`.
Preparation admission, copy/hash checks, launch scripts and original started
receipt are under `expanded/`.

The supervisor is PID `1510072`, starttime `180587873`; timeout PID `1514448`,
starttime `180591573`; runner PID `1514449`, starttime `180591574`.
Actual guest start was **16:40:54 UTC**. At the direct observation
**16:56:03 UTC**, it had printed **737,064,716** retired instructions and
**89986** calls, one connected scanout, no `/init` marker and no final result.
These are historical identities and observations; verify live identity before
later operations. It remains bounded by 8e9 instructions, 1.1m calls, 7200 host
seconds, 1536 MiB guest RAM, 6 GiB host address space and 256 MiB per log.
No shell prompt triggers an automatic stop; no guest commands are injected.

The only input transformation is the explicitly recorded offline lossless
gzip expansion, with original CPIO bytes/order/trailers preserved:

| Input/artifact | Bytes | SHA256 |
| --- | ---: | --- |
| Original initrd container | 19657493 | `6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863` |
| Expanded boot buffer | 38792704 | `fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874` |
| Decoded suffix | 27230720 | `043ec66b08d33ee9db3117829e119e5d1677da52b764b2ea3688775f4dd3baf2` |

The initial 11561984 bytes are preserved exactly. The manifest separately
binds both archives, 261/267 entries including their trailers, and sequence
digest `d4a2dac8841a31c0d9a211b9e9d9dcff9968724cae249238ec4083788a47927b`.
No equality of retired counts or elapsed time is promised. This does not fix
the current CPU contract; retain the run until its own meaningful outcome.

`MANIFEST.json` binds all files in this packet. Run `verify_saved_evidence.py`
to check byte hashes, original final-result artifacts, guest-fatal markers,
and the separate expanded input/source identities without executing a guest.
