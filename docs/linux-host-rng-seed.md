# Opt-in Linux boot entropy

`--rng-seed-host` supplies 32 fresh bytes from the native Linux host's
`getrandom(..., GRND_NONBLOCK)` to the original x86 Linux kernel through the
standard `SETUP_RNG_SEED` boot record. It is a Linux runner/loader adapter;
the CPU translator, CPUID, guest kernel, libc and applications are unchanged.
The default replay never invokes this source and retains its previous empty
`setup_data` list. The separate hosted measurement target refuses this flag.

Example, using an existing accepted image and the ordinary reference runner:

```sh
build/ld16-reference bzImage initramfs.cpio.gz 128 1000000000 reference \
  --rng-seed-host
```

The option also composes with `--profile16` and, in a build which already
supports it, `--native-kernel-zstd`. There is no seed file, seed argument,
environment-variable source, userspace PRNG, device-driver implementation,
RDRAND/RDSEED advertisement, or silent fallback. A failure to obtain ready
host entropy stops before guest execution. Short reads and interruptions
are handled within a fixed 64-call ceiling. In particular, `EAGAIN` or
`ENOSYS` cannot result in a zero-filled or previously cached seed being used.

## Protocol and memory contract

The original Linux boot protocol introduced the `setup_data` pointer in
version 2.09. That version alone does **not** advertise support for seed type
9. This adapter therefore requires protocol 2.15 or later, a bounded `LToP`
`kernel_info` structure in the original uncompressed protected image, and
`setup_type_max` at least 9 after excluding the `SETUP_INDIRECT` bit. Older
kernels may support a seed via another interface; this adapter deliberately
does not guess. The pinned stock Ubuntu 6.8.0-151 image advertises protocol
`0x020f`, a 16-byte `kernel_info`, and maximum type `0x80000009`.

The runner places one 48-byte node at guest physical `0x92000`, after the
existing boot-parameter (`0x90000`) and command-line (`0x91000`) pages, below
the legacy low-memory ceiling. Both existing layouts map that address as
host-backed RAM. The flat layout describes this low area as reserved in
E820; profile 16 describes it as RAM. Linux consumes and reserves setup data
through its existing boot code. No profile-16 ABI, accepted S27 memory map,
or default boot artifact is changed.

The private installer checks 8-byte node alignment, a page-aligned boot
parameter pointer, representable ranges wholly below 4 GiB, original header
consistency, sorted nonoverflowing E820 entries, a complete E820 extent for
the node, and read/write RAM-only resolution. All occupied boot, kernel
initialization and initrd ranges are excluded. Disjoint guest addresses
which alias the same host backing are refused, as are destinations that
alias original input bytes or owner metadata. MMIO callbacks are never used
to resolve a boot record.

The current loader creates an empty list. If `setup_data` is already
nonzero, the seed operation fails without traversing or replacing it. This
is a constrained first-node implementation, not a general setup-data-list
editor. Every validation finishes before the entropy source is called.
Provider failure changes no guest bytes. After success, the node is written
in explicit little-endian form, the private host scratch is erased using
volatile stores, and the boot-parameter pointer is published last. Machine
execution and other writers must remain serialized throughout the call.

The explicit scratch buffer must be private host memory. Invalid pointers,
invalid owner metadata or a scratch alias are rejected before ownership is
accepted and without touching that buffer. Once this gate accepts the
buffer, every return clears all 32 bytes, including partial-read, unavailable
source and layout-validation failures. This distinction prevents an
erroneous alias from erasing guest memory while reporting a transaction
failure.

## Secret handling and evidence limits

The adapter logs only the source name, record type and byte count. Neither
the seed nor a digest of it is logged, written to an artifact or accepted
as a replay input. When the option is selected, the runner omits its final
GPR/RCX, XMM, operand-memory and fault-register diagnostic dumps, which
otherwise could accidentally expose bytes while the kernel mixes them.
Stop status, instruction counts and progress addresses remain available.
Guest serial output is still the guest's output; the loader cannot prevent
an intentionally modified guest from printing its own memory.
External traces must likewise omit `getrandom` return buffers. The existing
network-only `strace` filter does not collect that syscall.

The unchanged kernel decides whether to credit or merely mix bootloader
entropy. Upstream Linux 6.8 uses `random.trust_bootloader` for that decision
and erases the seed payload and its length after consuming it. The exact
stock Ubuntu image's initial `trust_bootloader` and `trust_cpu` bytes were
read as 1 in the preceding read-only inventory. No guest parameter forces a
different trust policy here.

This commit adds a missing platform capability. Its small tests show the
record, source/error boundary and memory contract; they do not establish
that an original Linux guest has consumed it, that TLS now succeeds, or
that boot or TLS latency is improved. A separate coordinated run of the
same original guest is required for those observations. Existing physical
S30 and network09 remain unchanged.

## Small controls

```sh
make check-replay-rng-seed
make check-linux-replay
make check-kernel-zstd
make build/aarch64/replay-rng-seed
qemu-aarch64 -cpu cortex-a57 build/aarch64/replay-rng-seed
```

The unit suite exercises exact little-endian record bytes, source short
reads/interrupts/errors/invalid counts, whole-guest-memory rollback on
failure, scratch guards and erasure, capability/version rejection, malformed
kernel-info/E820 lengths, alignment/wrap/boundary cases, an existing list,
permissions/MMIO refusal and host aliases. Native `getrandom` is exercised
without exposing or statistically grading its output. The real CLI uses
a distinctly named test-only source fixture to verify default nonuse,
opt-in dispatch, both RAM layouts, rejection and sensitive-log omission
after loading fixture bytes into guest registers. A separate positive
case uses actual host entropy. Optional Zstd/ELF controls read the same
record metadata from a translated synthetic ELF entry in both layouts.
These are short loader witnesses, not Linux boot acceptance tests.

## Primary interfaces

- [Linux 6.8 x86 boot protocol, setup_data and kernel_info](https://github.com/torvalds/linux/blob/v6.8/Documentation/arch/x86/boot.rst)
- [Linux 6.8 bootparam.h, SETUP_RNG_SEED and setup_data](https://github.com/torvalds/linux/blob/v6.8/arch/x86/include/uapi/asm/bootparam.h)
- [Linux 6.8 kernel_info advertisement](https://github.com/torvalds/linux/blob/v6.8/arch/x86/boot/compressed/kernel_info.S)
- [Linux 6.8 parse_setup_data consumption and erasure](https://github.com/torvalds/linux/blob/v6.8/arch/x86/kernel/setup.c)
- [Linux 6.8 add_bootloader_randomness and trust policy](https://github.com/torvalds/linux/blob/v6.8/drivers/char/random.c)
