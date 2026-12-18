# Optional libslirp replay adapter: contracts and real guest boundaries

This packet records host software tests of the optional VirtIO-net/libslirp
adapter, followed by separate real guest network runs. The contract checks did
not execute a distribution. Later CPU-integrated reference runs booted original
Alpine userspace with the diagnostic kernel and completed DHCP and DNS.
No physical network or radio configuration was performed.

The initial validation was performed on CPU commit `12c7a275390532962ce67cfb9d9f23323a147872`
with the generic transport, ADMIN_VQ rejection and net endpoint cherry-picked
as `1d29381`, `463c9a2`, and `f6dee1e`. The adapter changes are in the commit
that originally introduced this packet; `local-validation.json` records its tested source bytes,
compiler and executable hashes, avoiding a self-referential commit hash.

## Observed results

| Check | Result | Scope |
| --- | --- | --- |
| `make check-net-user` | PASS, exit 0 | Real original libslirp ARP/DHCP via VirtIO rings; bounded RX queue; delayed external IRQ/HLT; opt-in CLI and CMOS |
| Unchanged `tests/linux_replay_cli.py` | PASS, exit 0 | Prior bzImage, initrd, UART, disk/media, PIT, RTC, HLT, cap and rejection behavior |
| Adapter with AddressSanitizer and UndefinedBehaviorSanitizer | PASS, exit 0 | Actual libslirp packet test; leak sanitizer disabled in ptrace environment |

`check-net-user.stdout` was copied from the completed tool session output; the
test was not repeated for archival. The default CLI and sanitizer stdout/stderr
were captured directly by their launcher. Their JSON receipts preserve the
commands and scope. No optional broad CPU suite was repeated.

The initial ARP test expected an unpadded 42-byte reply and failed. Inspection of
the pinned original libslirp `slirp.c` showed its reply is the complete 64-byte,
zero-initialized ARP structure. The test now verifies its zero padding rather
than changing the adapter or guest. `initial-arp-oracle.json` retains that
investigation; the corrected oracle passed.

## Reused dependencies

The VM already contained original Debian `libslirp0` 4.8.0-1+deb13u1. Its runtime
was copied into the isolated build directory; matching development headers were
extracted from the official Debian package without system installation.

| Input | SHA-256 |
| --- | --- |
| Original `libslirp.so.0.4.0`, 149336 bytes | `12ee83fb069a5be30b9e450f69a5e07eec4861f2e9b574c46a4052f086c341f3` |
| Matching development package | `9ea7af81a74fbf88c53b489a53c508c4d021a26e175a9e2fe7f19d5da81f860f` |
| Upstream `libslirp_4.8.0.orig.tar.bz2` | `1c2e3d30e41a055ed41f9d0b3234d0d143bc28f5ad84bb101413f830844df757` |

The development package hash was checked against the existing official Debian
package metadata; the source archive hash was checked against its official
`.dsc`. This is not a new independent GPG verification claim. Runtime and source
were not modified. The source inspection establishes callback-table lifetime,
packet-copy behavior, timer semantics and the ARP padding oracle.

Remote dependency packet and receipts remain under
`/srv/mirbi/memory/projects/p1-a6a743/net-user-deps-01`.

## Real guest integration and pending acceptance

`guest-integration` contains byte-exact evidence copied from Exoboot commit
`ebca718e`, without rerunning the guests. The unchanged Alpine 3.25.1 tools
obtained `10.0.2.15/24` by DHCP, configured the ordinary route through `10.0.2.2`
and resolved the repository hostname through `10.0.2.3`. APK then began verified
HTTPS; CPU translation reached the original library instruction boundaries
below. HTTPS completion and package downloads are not yet qualified through
Skrillex. The independent conventional QEMU control completed all network
markers, including verified repository refresh and a package fetch.

| Actual run | CPU-integrated source | Observed result |
| --- | --- | --- |
| `dns-xorps-stop` | `ee954faa75418543056268a9debdb43590264eb3` | DHCP and DNS PASS; original libcrypto XORPS stop at `0x7fc82c50b16f`, 364935349 retired, 366.140236 seconds |
| `movaps-register-stop` | `0dbfcf2f0c9475414dfc48cfeec2b74e3ca37b65` | DHCP and DNS PASS; original libcrypto MOVAPS register stop at `0x7f572d105eee`, 414068191 retired, 410.158869 seconds |
| `qemu-control` | Original QEMU 10.0.13 | DHCP, DNS, HTTPS index and original CA package fetch PASS, 15.040022 seconds |

Both Skrillex runs use image06 SHA-256
`0ca2d2b3cacf835c2667a42e10982c7c47c0c91abd962294648e4513df60c169`
and diagnostic kernel SHA-256
`de3590204d4c20df8b56aed4d4d01b9aa2d83bc467e250d3e59d770a383d0e59`.
All 520 original Alpine members, musl, BusyBox, APK, libcrypto, CA bundle,
package keys and repository settings remain unchanged. The explicit `--rtc-host`
option records the native UTC supplied through the normal CMOS device; TLS
verification was not disabled. The second runtime includes the separate XORPS
CPU fix; the network code and guest input did not change. The observed library
bytes, attribution, original hashes, full registers and raw counters are retained.

The failed `network-03` launcher asserted an outdated expected source tree before
guest execution. Its traceback is preserved beside the corrected, separately
named `network-04` execution. It is not a second run of the same candidate.

The original Ubuntu kernel, matching full stock OS and physical network remain
separate gates. The diagnostic kernel is not an acceptance substitute. Full
adapter ownership, limits, optional build instructions and IRQ assignments are in
[host-user-network.md](../../host-user-network.md).

## Publication base verification

The publication branch deliberately contains only the net endpoint and native
adapter above the common transport. Its implementation sequence is local
`17bd457` → `1767028` → `bbc585c`, whose final tree is
`5d3ad81d5d72b62dd737dbb1b62a9aa2930d37a2`. It does not silently include the
independent later CPU fixes. The original implementation files are identical
to the initial adapter; the earlier exact-source evidence is retained with
its original scope.

`publication-base-validation` records a fresh check of this specific ancestry:
the full VirtIO-net endpoint suite, actual upstream libslirp ring tests,
serialized replay service tests and opt-in/default CLI contract all pass.
This verifies the rebased source without claiming that the older CPU base can
already complete the later original-distribution network workload.

The common transport is published separately in draft PR #1687. Guest replay
receipts identify the CPU-integrated source commit and binary independently
from this publication-only source tree. No physical network result is implied
by either the contract tests or host software replay.
