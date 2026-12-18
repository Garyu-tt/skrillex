# Optional native decompression of an original Linux kernel

`--native-kernel-zstd` is an explicit host loader option for the original
Zstd-compressed x86-64 Linux kernel. The input remains the unchanged bzImage.
Its setup header supplies boot parameters, payload bounds, preferred physical
address and initialization reservation. An existing native Zstd library
decompresses the declared payload, and the loader installs the original ELF's
physical `PT_LOAD` segments before entering its physical `e_entry`.

The default bzImage path, instruction limits and accepted S27 configuration are
unchanged. Normal replay targets do not link Zstd. The optional target does not
modify guest source, substitute packages, translate the decompressor's bytes,
patch instructions or reconstruct a guest kernel.

## Protocol and limits

The [Linux x86 boot protocol](https://www.kernel.org/doc/html/v6.8/arch/x86/boot.html)
defines the bzImage payload fields and long-mode boot environment. Its bzImage
entry at loaded address plus `0x200` is distinct from the kernel ELF entry.
The original [kernel startup source](https://github.com/torvalds/linux/blob/v6.8/arch/x86/kernel/head_64.S)
also permits a direct 64-bit bootloader to enter `startup_64` with identity
mapping and the physical boot-parameters address in RSI.
[The original decompressor](https://github.com/torvalds/linux/blob/v6.8/arch/x86/boot/compressed/misc.c)
loads `PT_LOAD` through `p_paddr` and derives the physical entry from the ELF
header. Its relocations are unnecessary at the original fixed load address.
[mkpiggy](https://github.com/torvalds/linux/blob/v6.8/arch/x86/boot/compressed/mkpiggy.c)
reads the four-byte little-endian output-size trailer.

This initial option deliberately supports that fixed-address case only:

- Require the explicit `nokaslr` kernel command-line token, before any `--`.
- Accept one standard Zstd frame and exactly the Linux four-byte size trailer
  inside the header-declared payload. Reject concatenated/skippable frames,
  extra bytes, truncation and conflicting output sizes. No magic-byte scan.
- Bound both the ELF and initialization reservation to 128 MiB; retain the
  original initialization reservation and keep it below 4 GiB.
- Require little-endian x86-64 `ET_EXEC`, bounded program headers, disjoint
  physical load spans and disjoint initialized file spans. Kernel RWX and
  per-CPU `vaddr=0` segments remain valid; physical addresses are never inferred
  from virtual addresses.
- Require the lowest physical load to equal the original preferred address.
  `e_entry` must fall in exactly one initialized executable physical load.
  Relocation, KASLR and guessed entry offsets are unsupported.
- Validate the entire writable/executable RAM reservation and host aliases
  before installing any segment. Zero BSS and reservation gaps, then copy every
  original initialized load byte. Never invoke an MMIO callback.

The current profile16 identity maps, E820, GDT, stack, long-mode state,
boot_params and RSI initialization are reused. The kernel's standard entry
performs its own subsequent CPU and page-table setup. The portable ELF parser
does not depend on host OS, native compression or Switch. Native library use is
isolated in `tools/linux/replay_kernel_zstd.c`.

## Build and use

```sh
make build/ld16-reference-kernel-zstd
build/ld16-reference-kernel-zstd original-vmlinuz original-initrd \
  1536 3200000000 reference --profile16 --native-kernel-zstd \
  --max-calls=440000 --progress=4000000 \
  --cmdline='console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 nokaslr maxcpus=1 rdinit=/init nolapic noapic acpi=off hpet=disable'
```

`ZSTD_CFLAGS` and `ZSTD_LIBS` select an existing native dependency when it is
outside the system search path. The stable public Zstd API is used; no
experimental API or modified library is needed. The loader logs the native
library version, complete bzImage SHA-256, declared payload SHA-256, exact
decompressed ELF SHA-256, original physical entry and every installed segment
to host stderr. Guest serial stdout remains separate. These hashes attest
byte identity, not publisher authentication; the launcher's pinned original
distribution package inputs remain the provenance authority.

## Meaningful checks and scope

`make check-kernel-zstd` exercises all four loads, the physical ELF entry,
per-CPU addressing, RWX kernel segments, BSS/gap zero fill, malformed bounds,
overlaps, source/output aliases, permission failures and non-RAM rejection.
Synthetic guest code independently reads all four segment tags and zero fill,
plus the command line and initrd through RSI boot_params, in both ordinary RAM
and profile16. It checks all three hashes and rejects ambiguous compressed
inputs. These are loader regressions, not a Linux or hardware demonstration.

The unchanged full replay CLI suite passes. The portable loader regression
also passes AddressSanitizer and UndefinedBehaviorSanitizer with leak checks
explicitly disabled in this executor's ptrace environment. Two early fixture
mistakes were corrected: MMIO callbacks initially used `void *` instead of the
API's byte pointers, and the MMIO negative fixture initially requested execute
permission, which the existing machine mapper correctly refuses. Neither
correction changed production behavior.

An independent QEMU control boots the byte-exact decompressed Ubuntu
`6.8.0-151-generic` ELF with unchanged Alpine03 diagnostic initrd in 7.045354
seconds and reaches its dynamic shell. QEMU uses the ELF's original PVH note
entry, a separate standard protocol; this does not prove Skrillex's direct64
path. Original kernel SHA-256 is
`fc6f2a37b8dafff46ac1ff66361503b1f6eeab0e2df680447299235b7d6453be`;
its 66692624-byte ELF SHA-256 is
`f883f62f6ac4bc06f4e295f74f16fccf10eece84c249aee772b4297a70ddf390`.
The ELF physical entry is `0x01000090`, while the PVH note names `0x01000000`.
The four original physical segment ranges and both entry values are retained
in the extraction receipt. Real Skrillex and physical execution remain separate
gates; no full-OS or P1 completion is claimed by this loader change.
