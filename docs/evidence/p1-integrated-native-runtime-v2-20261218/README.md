# Integrated runtime v2: CPU and shared-device corrections

This packet qualifies an isolated candidate while physical S30 continues on
the frozen v1 (`d664a40`) binary. It does not replace any running process.

## Imported work

- Aligned legacy MOVDQA memory stores: exact source/test delta from
  `f622be1e1c89537b8a08f1fcc94c8267614a3a28`, imported as `1c752c5`.
  The original failing OpenSSL instruction and independent causal/ARM controls
  remain in [CPU draft #1692](https://github.com/Garyu-tt/skrillex/pull/1692).
- Reserved VirtIO feature validation and independent input queue progress:
  [#1694](https://github.com/Garyu-tt/skrillex/pull/1694), head
  `7e0dee3a94f15cc4a3f1eea6de68b2370e3e9ff5`.
- Input reset/reconfiguration regression:
  [#1695](https://github.com/Garyu-tt/skrillex/pull/1695), head
  `5bfe6241395013cef658b09ba79cf152e814937d`.

The five resulting VirtIO source/header/document/test blobs match the original
PR blobs exactly (the latest input test comes from #1695). The fetched PR-file
metadata and exact patches are retained here; the source import is `d7d3413`,
tree `266b3965d9ea7ff8195ccb00449b40fefb7bffc5`. No upstream branch was changed
or merged. The protocol check was compared with the primary
[VirtIO 1.3 section 2.2](https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html):
bits 42–49 are reserved; the endpoint must not offer them.

## Validation

Nine existing regression binaries passed on the combined candidate: split
ring, block, modern MMIO, generic MMIO endpoint, input, network, GPU, SSE
transaction tests (USIR), and the default CPU profile. Assertions were enabled
and the build used the existing strict warnings. `validation.json` preserves
compiler identity, exact commands, durations, return codes, raw stdout/stderr
hashes and binary hashes. The build took 8.095 seconds; this is a build
measurement, not guest boot or performance evidence.

The device tests verify queue progress, retry/once semantics, reset and
reconfiguration, and rejection before MMIO installation. GPU tests use their
contract double; they do not render physical frames. No optional native
backend retest, complete guest continuation or physical execution is claimed
for v2 by these portable controls. All guest packages and images remain
unchanged. Further native integration and measured continuation are separate
gates.
