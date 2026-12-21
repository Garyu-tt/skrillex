# Physical G04 Mesa MOVLPS stop and the Native13 candidate

The [G04 terminal observation](https://github.com/Garyu-tt/exoboot/commit/c3021099957e910399a2c26410cebb763e16ccf5)
reports RIP 0x7a22bce1a990 and a complete 15-byte fingerprint. The
[offline match](attribution.json) is unique in the sealed disk and
initramfs. All 786432 disk offsets with this offset in a 4096-byte
page were checked, followed by every byte in the 2748 reconstructed
regular ELF inodes and 20 initramfs ELF files. Only inode 7196
matched. Its name is /usr/lib/x86_64-linux-gnu/libgallium-25.2.8-0ubuntu0.24.04.5.so.
File and executable addresses are both 0xc1a990. The page-aligned load
bias 0x7a22bc200000 is inferred without runtime mappings.

The bytes `0f 13 83 3c 02 00 00` store the low 64 bits of XMM0 to
[RBX+0x23c]. The following RIP is 0x7a22bce1a997. The stop record's
memory field does not establish a destination address for an instruction
the runner never decoded. All fixture data operands are synthetic.

## Implementation and tests

The existing legacy SSE move path now accepts memory-only 0F 13 and
0F 17 with NP and 66. Both transfer exactly eight bytes and accept
unaligned RAM. For stores the internal immediate selects source byte
0 or 8. Register forms and LOCK use the existing #UD dispatch.
The existing CR0/CR4 checks, canonical span and segment checks, full
staging before write, accessed/dirty update, and cache invalidation
remain intact. There is no new direct write or host floating-point
conversion. VEX, EVEX, F2 and F3 handling does not change.

The earlier refusal table expected all four valid forms to fail.
It now rejects their F2 and F3 counterparts. The new suite checks
the four former refusal bytes, exact G04 offsets, extended XMM and
base/index registers, REX.W, RIP-relative, FS/GS, 32-bit addressing,
invalid registers, LOCK, TS, EM, OSFXSR and cross-page permissions.
It requires no partial write, MMIO effect or partial accessed/dirty
commit on a failed second page.

| Check | Result |
|---|---|
| Intel Core i5-11300H under WSL2, GCC and Clang | Same [output](oracle/result.txt), 2080 stores each, 560 crossing a page, four invalid register forms raised SIGILL |
| [Single instruction](reproduce.c), b07c558d source | USIR and QEMU AArch64 reported unsupported, zero retired, RIP unchanged |
| Same original instruction on candidate | One retired, eight bytes written, RIP 0x7a22bce1a997 |
| [Adjacent code](fallthrough.c), original bytes 0xc1a988 through 0xc1a9c6 | Nine retired, two MOVLPS stores, all 8192 data bytes matched, stopped before CALL at 0x7a22bce1a9c7 |
| New half-store suite | 4726 cases per enabled mode, diagnostic forms absent in the default profile |
| Original SSE startup tests | Enabled and default variants passed on AMD64 and QEMU AArch64 |

The AArch64 executions here used qemu-aarch64 with Cortex-A57. This
record describes no new physical Switch execution. The guest DRM
GET_CAPSET failure requires a separate compatibility check.

## Reproduction

Run in this directory with the original regular files as DISK and CPIO.
The read-only checker reuses the previous extent and newc readers.
The first command requires no extraction, mounting or guest execution.

```sh
python3 -B attribute_g04.py "$DISK" "$CPIO" | cmp - attribution.json
python3 -B oracle/check_sse_half_store_oracle.py | cmp - oracle/result.txt
python3 -B oracle/check_sse_half_store_oracle.py --cc clang | cmp - oracle/result.txt
```

From the repository root, use a fresh BUILD_DIR and the matching test
binaries. The two small reproducers can also be compiled against the
previous checkout by keeping their source paths absolute. Only
reproduce.c takes --before, exclusively for b07c558d. Before supplying
the original Mesa file to fallthrough.c verify its SHA-256 against
attribution.json. It reads a 63-byte range as data.

```sh
make -j2 BUILD_DIR="$B" "$B/x64-sse-half-store" "$B/aarch64/x64-sse-half-store"
"$B/x64-sse-half-store"
qemu-aarch64 -cpu cortex-a57 "$B/aarch64/x64-sse-half-store"
make -f Makefile -f - F="$ABSOLUTE_SOURCE" OUT="$ABSOLUTE_OUTPUT" witness <<'MAKE'
witness:
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -Itests $(F) $(X64_TEST) -o $(OUT)
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static -Itests $(F) $(X64_TEST) -o $(OUT)-arm
MAKE
```
