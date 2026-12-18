# Optional libslirp replay adapter: contract checks

This packet records host software tests of the optional VirtIO-net/libslirp
adapter. No physical commands, guest distribution network test, Wi-Fi
configuration or package installation was performed for these checks.

The source is based on CPU commit `12c7a275390532962ce67cfb9d9f23323a147872`
with the generic transport, ADMIN_VQ rejection and net endpoint cherry-picked
as `1d29381`, `463c9a2`, and `f6dee1e`. The adapter changes are in the commit
containing this packet; `local-validation.json` records its tested source bytes,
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

## Pending acceptance

Guest DHCP, DNS, verified HTTPS, repository downloads, the original Ubuntu
kernel and physical native execution require separate run evidence. The packet
does not claim any of those results. Full adapter ownership, limits, optional
build instructions and IRQ assignments are in
[host-user-network.md](../../host-user-network.md).
