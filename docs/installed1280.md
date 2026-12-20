# Hosted replay with 1280 MiB for an installed OS

The optional Linux adapter owns a smaller guest memory layout for replaying an
already installed system. Its diagnostic line starts with
`hosted-layout=installed1280 installer-capable=0 ram-mib=1280`. It produces no
installer mailbox, lease, capability, or physical runtime report.

## Selection

Only the separate targets below link `tools/linux/replay_installed1280.c` with
`-DSKR_REPLAY_INSTALLED1280=1`. The replay also requires the paired canonical
windows build. Freestanding builds and installer measurement are excluded.

| Target under `BUILD_DIR` | Scope |
|---|---|
| `installed1280-reference` | Hosted reference interpreter |
| `installed1280-reference-zstd` | Reference with native kernel decompression and compressed disk support |
| `aarch64/installed1280-fixed` | AArch64 fixed-cache synthetic execution tests under user-mode QEMU |

Supply a nonempty initrd, the exact positional RAM argument `1280`, and exactly
one `--installed1280`. The selector cannot be combined with `--profile16` or
`--disk-rw`. Plain replay retains its existing 1024 MiB ceiling. The installer
still accepts only 1536 and 3072 MiB. Existing instruction and call ceilings
apply to all three routes.

The adapter admits read-only media and disk images. For writes use
`--disk-zstd=BASE --disk-cow=FILE --disk-cow-limit-mib=N` in a Zstd build.
The existing backend can reopen a compatible overlay. The launch policy must
verify all input identities, reserve a new private overlay path when a clean
start is required, and admit the full memory cost before starting. This CLI
does not attest the installation state of a disk. Diskless test payloads work.

## Guest layout

One anonymous read/write host mapping backs the following guest ranges.
Ends are exclusive.

| Guest start | Guest end | MiB | Offset in mapping |
|---|---|---:|---|
| `0x00000000` | `0x20000000` | 512 | `0x00000000` |
| `0x20200000` | `0x40200000` | 512 | `0x20000000` |
| `0x40400000` | `0x50400000` | 256 | `0x40000000` |

The mapping is 1,342,177,280 bytes. E820 reports 1,341,784,064 bytes of RAM
after reserving the conventional `[0xa0000,0x100000)` BIOS area inside bank
zero. The two 2 MiB gaps and `[0x50400000,0x60400000)` are reserved in E820.
They have neither guest RAM regions nor present initial page-table leaves.
The four page directories hold 640 present 2 MiB leaves. Host offsets are
private to the adapter. Every CPU access and virtio split-ring data span
uses the original machine mappings, including after a guest PTE rewrite.

The kernel must be relocatable with its preferred address at 16 MiB and its
entire initialization extent inside the first bank. The initrd uses the
highest whole-page interval within a single bank after the rounded kernel
extent and below the boot header limit. The historical 38,792,704-byte
fixture fits at `0x4df01000` with a sufficiently high cap. Its old
`0x5df01000` address falls in the reserved tail. The zero-page builder
validates the new E820 map and addresses. Native ELF validation, setup-data
checks, and staging release before execution use the existing replay code.
The shared internal `ReplayConfig.profile16` switch selects low boot addresses,
the divided device clock, and paired canonical windows for this layout too.

Budget all 1280 MiB even with lazy anonymous allocation. Host page tables,
input and decoded ELF buffers, compressed disk metadata and overlay, graphics,
runtime working memory, and existing safety reserves remain separate costs.
Successful virtual allocation alone cannot establish physical headroom.

## Offline checks

Run the targets independently as their dependencies allow.

```sh
make check-installed1280
make check-installed1280-zstd
make check-installed1280-aarch64
```

The C test reuses only recorded numeric extents with synthetic headers and
segments. It checks all 2048 initial slots via read-only MMU probes and
repeated accessed/dirty updates, DMA span boundaries, setup data and original
installer rejection. The Python checks exercise short AMD64 instruction
fixtures, invalid selectors, both canonical windows, fetch and data accesses
across gaps, and guest remappings to unbacked addresses. The Zstd test adds
an artificial ELF and a temporary bounded overlay. The AArch64 test needs
the cross compiler and user-mode QEMU. These checks cover no desktop boot,
physical memory pressure, device deployment or graphics qualification.
