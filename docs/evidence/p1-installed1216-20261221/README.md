# Ubuntu 6.8 early boot with 1,216 MiB and 1,280 MiB

The smaller hosted profile removes **64 MiB from the guest RAM budget**.
Early Ubuntu reported **63,360 KiB less available memory**.
Neither figure measures free RAM on a Switch or the cost of running Plasma.

| Observed quantity | 1,216 MiB | 1,280 MiB |
| --- | ---: | ---: |
| Mapped bytes | 1,275,068,416 | 1,342,177,280 |
| Usable E820 bytes | 1,274,675,200 | 1,341,784,064 |
| Last RAM bank, MiB | 192 | 256 |
| Reserved tail through 0x603fffff, MiB | 320 | 256 |
| First initrd page | 0x49f01000 | 0x4df01000 |
| First NODE_DATA page | 0x49ed6000 | 0x4ded6000 |
| Early kernel total, KiB | 1,244,796 | 1,310,332 |
| Early kernel reserved, KiB | 118,380 | 120,556 |
| Early kernel available, KiB | 1,126,160 | 1,189,520 |

[64 million instructions](64M.json) covered both E820 maps and initrd
placements. [256 million instructions](256M.json) also covered the kernel
memory report. Both guests placed the original 38,792,704-byte expanded
initrd at the top of usable RAM with 512 bytes left in the final page.
The shorter runs completed 7,814 calls each. At 256 million instructions,
the 1,216 MiB run completed 31,253 calls and the 1,280 MiB run completed
31,252. All four stopped on the requested budget with clean accounting.

The runs used the reference interpreter on an AMD64 laptop under WSL.
They had no disk, GPU, network, host clock input or guest interaction.
The proposed 128 MiB COW allowance remains unchanged. Reducing the guest size can
also increase pressure inside Ubuntu. These measurements provide no
evidence of a successful writable boot, a working desktop or acceleration.
A physical run needs independent native build qualification, new memory
checks, an explicit launch contract and evidence for the actual device.

## Selection and compatibility

Only one hosted layout may be compiled into an executable. Each accepts
its own exact decimal RAM size with the matching selector. Plain replay,
the existing 1,536 and 3,072 MiB profile and the installer retain their
own admission rules. Both hosted layouts share the same adapter source.
The two public headers keep distinct owner types and link symbols.

The three 1,280 MiB executables in [BINARIES.sha256](BINARIES.sha256)
matched clean builds of [the parent revision](https://github.com/Garyu-tt/skrillex/commit/641471e010fe0cec76ba336bf00b7dd5d7d017ef)
byte for byte with the same toolchain. This comparison covers reference,
reference with Zstd and static AArch64 fixed replay. The deployed Native18
runtime has separate provenance. Replay historical checks against their
recorded source trees. The shared header now belongs in the audited input
set of any new integrated build. Older Exoboot 1,280 MiB receipts cannot
be reused as 1,216 MiB receipts.

## Reproduce the controls

Use a fresh private directory as R. Run from the repository root.
This test used GCC and AArch64 GCC 15.2.0, Clang 21.1.8 for an additional
syntax check, libzstd 1.5.7 and qemu-aarch64 10.2.1 for synthetic CPU tests.

```sh
D="$PWD/docs/evidence/p1-installed1216-20261221"
sha256sum -c "$D/SOURCES.sha256"
for cc in gcc clang aarch64-linux-gnu-gcc
do
  python3 -IB "$D/check_build.py" --cc "$cc" || exit 1
done
make -j2 BUILD_DIR="$R/bin" check-installed1216 check-installed1216-zstd \
  check-installed1216-aarch64 check-installed1280 check-installed1280-zstd \
  check-installed1280-aarch64
(cd "$R/bin" && sha256sum -c "$D/BINARIES.sha256")
(cd "$D" && python3 -IB -m unittest discover && python3 -IBO -m unittest discover)
```

All six Make targets passed. Each compiler passed 20 compile controls,
including required refusals. The external Make dependencies resolve to
the adapter and both required headers for each selected profile. The
layout tests check bank boundaries, final E820 entries, initrd limits,
canonical windows and the installer exclusions. Six verifier tests passed
in each Python mode. The AArch64 checks used QEMU only.

## Reproduce the diskless reference measurements

Use KERNEL and EXPANDED from the [previous diskless comparison](../p1-installed1280-20261220).
The verifier checks both SHA-256 values, the embedded ELF identity, kernel
arguments, progress records, memory report where present and stop reason.
A return code of 3 alone cannot establish a budget stop. The published
JSON files contain measurement summaries and hashes of private streams.
Runtime timestamps can change those hashes across repetitions.

```sh
cd "$D" || exit 1
COMMAND=$(python3 -B -c 'from verify_layout import COMMAND; print(COMMAND)') || exit 1
for n in 64 256
do
  d="$R/reference-${n}M"
  mkdir "$d" || exit 1
  calls=32768
  if [ "$n" = 256 ]; then calls=64000; fi
  for mib in 1216 1280
  do
    rc=0
    nice -n 16 timeout -k 5 510 "$R/bin/installed$mib-reference-zstd" \
      "$KERNEL" "$EXPANDED" "$mib" "${n}000000" reference "--installed$mib" \
      --native-kernel-zstd --runtime-stats --max-calls="$calls" \
      --progress=4000000 --cmdline="$COMMAND" \
      </dev/null >"$d/$mib.stdout" 2>"$d/$mib.stderr" || rc=$?
    printf '%s\n' "$rc" >"$d/$mib.rc"
    test "$rc" = 3 || exit 1
  done
  for opt in -IB -IBO
  do
    python3 "$opt" verify_layout.py "$R" --kernel "$KERNEL" --initrd "$EXPANDED" \
      --budget "${n}000000" >"$R/${n}M$opt.json" || exit 1
  done
  cmp "$R/${n}M-IB.json" "$R/${n}M-IBO.json" || exit 1
done
```
