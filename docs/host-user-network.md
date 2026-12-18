# Optional native host networking for Linux replay

`--net-user` connects the standard VirtIO-net endpoint to upstream libslirp,
which uses the native host's sockets. The portable endpoint and MMIO transport
have no dependency on a host OS, libslirp, Linux guest code or a physical radio.
Only the optional hosted replay targets link the adapter.

## Build and run

With the host's libslirp development files available:

```sh
make build/ld16-reference-net-user
make check-net-user
build/ld16-reference-net-user bzImage initramfs.cpio.gz 1536 3200000000 reference \
  --profile16 --max-calls=440000 --progress=4000000 \
  --serial-stdin --net-user --rtc-host
```

`SLIRP_CFLAGS` and `SLIRP_LIBS` can select an existing isolated installation;
their defaults use `pkg-config slirp`. The optional native ARM64 target is
`build/aarch64/ld16-fixed-replay-net-user`, with a matching ARM64 libslirp and its
ordinary runtime dependencies. The normal static native target is unchanged.
The host adapter was checked against the original libslirp 4.8.0 library. It is
not a new TCP/IP implementation.

The reference executable is a diagnostic CPU path. Building the native target
alone does not qualify its execution or a physical platform.

## Guest interface

| Device | MMIO base | Bytes | PIC IRQ |
| --- | --- | --- | --- |
| Optional writable/read-only disk | `0xf0000000` | 512 | 5 |
| Optional read-only media | `0xf0001000` | 512 | 6 |
| Optional VirtIO-net | `0xf0002000` | 512 | 7 |

The replay appends the standard `virtio_mmio.device=512@0xf0002000:7` descriptor
before any `--` delimiter in a custom kernel command line. The unchanged guest
VirtIO-MMIO and VirtIO-net drivers discover the device. The guest MAC is
`02:53:4b:52:00:02`; the IPv4 network is `10.0.2.0/24`, virtual router
`10.0.2.2`, DHCP address `10.0.2.15`, and virtual DNS server `10.0.2.3`.
The endpoint has one RX queue and one TX queue, a 1500-byte MTU, and the feature
and validation limits documented in [virtio-net-endpoint.md](virtio-net-endpoint.md).

This adapter enables no IPv6, host port forwards, TFTP files or host commands.
Host loopback access through the virtual router is disabled. A usable existing
host uplink is required for external network access; attaching the endpoint
does not establish or configure a physical network connection.

## Ownership and progress

All CPU execution, queue service, libslirp calls, timer callbacks and RX delivery
are serialized on the caller's thread. There is no network worker. Libslirp
receives the endpoint's bounded TX copy; it never receives guest RAM pointers.
Its reply callback copies into the endpoint's eight-frame RX FIFO. If that FIFO
is full, the packet is dropped and counted. Guest RAM is touched only by the
serialized transport service.

Once `slirp_input` has accepted a frame, the TX callback returns ACCEPTED once.
A subsequent backend error cannot turn that submission into a retry. The
adapter fails closed on invalid poll indices, excessive descriptors/timers or
host errors. It uses at most 256 poll descriptors and eight timer slots.

The generic replay service hook is NULL in the default configuration. With the
hook enabled, it polls without waiting before a CPU slice and can wait at most
10 ms after an interruptible HLT. An external event may then raise the normal
PIC IRQ. The existing instruction and call limits still bound execution; idle
socket waits do not invent retired instructions or virtual clock ticks. HLT
with interrupts disabled remains a stop. A service failure stops the runner.

Native libslirp calls temporarily block SIGPIPE on the calling Linux thread.
Before restoring the caller's mask, the adapter consumes a newly generated
SIGPIPE, allowing an upstream closed-stream write to report ordinary EPIPE.
The caller's signal dispositions remain unchanged, and an already-pending
SIGPIPE remains pending. Constructor, input, timer/poll and cleanup boundaries
all use this policy. The first contained signal is recorded on host stderr.
It does not change guest signals, TCP, certificate checks or CPU execution.

This closes the actual hosted network06 termination by signal 13. The pinned
original libslirp 4.8.0 `slirp_send()` forwards native `send()` flags without
MSG_NOSIGNAL. QEMU's original
[early POSIX setup](https://github.com/qemu/qemu/blob/v10.0.0/os-posix.c) also
establishes SIGPIPE policy for its embedding process. Here the guard is scoped
to library execution on the caller's thread; the original Linux glibc
[sigprocmask implementation](https://github.com/bminor/glibc/blob/glibc-2.39/sysdeps/unix/sysv/linux/sigprocmask.c)
delegates to its thread-mask implementation.

## Certificate time

`--rtc-host` is a separate, explicit option. It programs the existing CMOS device
with the native host's current UTC time before guest entry and records that
selected UTC value and Unix timestamp on stderr. The default CMOS calendar
remains 2024-01-01. It does not patch guest time APIs, package trust or TLS
verification. A guest must read the supported platform clock in its normal boot
path. Record the selected timestamp when reproducing a network test.

## Evidence and remaining gates

The initial contract tests exercise actual upstream libslirp ARP replies and
DHCP OFFER/ACK through VirtIO descriptor rings, including DNS/router options,
64-bit guest addresses, queue wrap and RX overflow. A separate real CPU test
checks a delayed external IRQ after HLT, default behavior, call exhaustion and
service errors. CLI tests check opt-in wiring, all three devices, default CMOS
time and explicit host time. The existing replay CLI suite passes unchanged.

The SIGPIPE regression injects an actual closed native socket into each wrapped
upstream call while retaining the unchanged real ARP/DHCP/ring test. It checks
default, custom and ignored dispositions, mask restoration and preservation of
an earlier pending SIGPIPE. The same test with the old adapter dies by signal
13 at its first native send. This is an embedding contract test; it does not
assert that the earlier remote peer's exact close sequence was reproduced.

These are adapter and platform contract tests. They do not establish guest DHCP,
DNS, HTTPS, package downloads, a stock distribution boot, or physical execution.
Those outcomes require their own original guest inputs, serial logs, exact
runtime hashes and bounded run receipts. See the accompanying evidence packet.

Primary implementation references are the installed upstream `libslirp.h`,
`libslirp-version.h`, libslirp 4.8.0 `slirp.c` and `ip6_icmp.c`, and the OASIS
VirtIO 1.2 network-device and MMIO specifications. The evidence packet pins the
original upstream source archive and packaged runtime used for this check.
