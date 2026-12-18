# Network08 continuation: TLS remains unsuccessful

The exact clean f622 integration from the qualification packet was run once on
the unchanged Alpine network image and diagnostic kernel. The hosted runner
remained 305,920 bytes, SHA-256
`dda94bd12c6ffd93f703b9ae2439dcbaca5ccd75691d7879bea7036abbbc4abf`.
The image remained SHA-256
`0ca2d2b3cacf835c2667a42e10982c7c47c0c91abd962294648e4513df60c169`,
and the diagnostic kernel remained
`de3590204d4c20df8b56aed4d4d01b9aa2d83bc467e250d3e59d770a383d0e59`.

## Observed outcome

- Original Alpine release, uname, APK version/database and local userspace pass.
- DHCP and real DNS pass with the original fixture nonce.
- Both ordinary main and community repository requests return
  `TLS: unspecified error`; the fixture reports
  `stage=verified-repository-index` and `P1:ALPINE network-exit=1`.
- The original dynamic shell prompt returns. No unsupported instruction or
  guest fault diagnostic is emitted by this run.
- The supervisor deliberately terminates its owned timeout process after the
  failed-probe marker and prompt. Raw status is **-15**, elapsed time
  **511.235066 seconds**. This is neither a successful network result nor a host
  SIGPIPE crash.

The last periodic progress report is 480,544,306 retired instructions and 98,532
calls. There is no final instruction count because the process was stopped after
the prompt. Recorded child CPU time is 509.81702 user seconds and 0.650581 system
seconds. The initial host SIGPIPE is contained by the independently developed
native network adapter; its suppression is visible in the raw runner log.

This whole-guest run does **not** contain an instruction trace proving execution
of the previous MOVDQA loop. In particular, it is not evidence that the adjacent
unqualified F3 MOVDQU store was executed. The actual MOVDQA witness still has its
separate same-test old-decoder negative control and candidate host/native passes.
These evidence scopes must remain distinct.

## Preserved inputs and output

`continuation-network08/` contains the exact launcher, supervisor receipt/output,
source/kernel/image checks, raw serial and runner logs, start/result receipts and
an export manifest. No guest input commands were sent. The original remote run
is retained at:

`/srv/mirbi/memory/projects/p1-a6a743/alpine-rootfs-06-network/reference-f622be1-network-08`

The complete 10,457-byte archive has SHA-256
`9470a6e3cb2332e2c2b2c6e988ebdf0d421ea1291534e1ca01b67dfe6c1661ff`.
Raw serial is 9,389 bytes, SHA-256
`6dc14b4f0583fdd7c8b644ec4fef1824e610e085b93e48085f2923e7f76fd1db`;
raw runner output is 7,441 bytes, SHA-256
`90f3e5cef6aa586f2485a75aba0f07fd0363bf4b8c8ed580502b9600f4f7fb7f`.

## Publication identity

The CPU-only publication cherry-picks the two changed source/test files onto
the existing CPU PR ancestry. Its source commit `2796dd89e31ba0f95df1d413365a388eef6711c3`
has tree `93d68bd6c9887e3978fdeabe8177bd743cbc80b0`. The modified decoder and test
are byte-identical to the qualified f622 integration:

- `source/x64_lift.c`: SHA-256
  `7b0ce54d1d7f3bec2a91ee248fecb0fb30c70ce8063e904f90d40e4bd20aaf26`.
- `tests/x64_system_sse_move_regression.c`: SHA-256
  `c84795df79ae5cd305d007b98fd29e68a4f48cc0f8aaa9aa4c3e0002dcafced2`.

The native and hosted execution receipts continue to identify **f622** and its
complete integration tree. They are not relabeled as executions of this
CPU-only publication tree, which intentionally does not include the separate
network implementation.

## Next diagnostic boundary

The TLS failure needs native socket timestamps to distinguish remote timeout,
unexpected bytes and other causes. A slow hosted reference engine and
instruction-driven guest clocks are a hypothesis, not a diagnosis. TLS and
certificate verification remain enabled; no guest library, clock workaround or
network payload modification is justified by this packet. A separate bounded
observation of the unchanged runner using an original private host `strace` was
started after this run; its result is outside this sealed packet.

The kernel here is diagnostic. Stock-kernel acceptance, physical networking,
graphics, KDE and final P1 completion remain outside these results.
