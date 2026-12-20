# Early Ubuntu 6.8 boot in the hosted memory profiles

Both reference interpreters placed the original expanded initrd at the
top of the last usable bank. Ubuntu then allocated NODE_DATA
immediately below the initrd. These are **local AMD64 WSL runs** using
[the separate adapter](../../installed1280.md) in Skrillex
92ac9476425c2caf5c88a62f93b90c4f1c20d132. No disk, GPU, Switch input,
host entropy or wall clock provider was attached. No installer API changed.

| Kernel observation | Installed 1280 | Profile 16 at 1536 |
|---|---:|---:|
| RAM mapped by runner, bytes | 1342177280 | 1610612736 |
| E820 usable, bytes | 1341784064 | 1610219520 |
| last_pfn | 0x50400 | 0x60400 |
| RAMDISK first page | 0x4df01000 | 0x5df01000 |
| RAMDISK inclusive page end | 0x503fffff | 0x603fffff |
| NODE_DATA first byte | 0x4ded6000 | 0x5ded6000 |
| Early kernel available, KiB | 1189520 | 1447044 |
| Early kernel total, KiB | 1310332 | 1572476 |
| Early kernel reserved, KiB | 120556 | 125176 |

The two guest addresses are separated by exactly 256 MiB. The 38792704
input bytes fit with 512 bytes left in the final page. The smaller guest
reports 257524 KiB less early available memory. This measures neither
steady desktop usage nor host free RAM. It cannot authorize a physical
run. The two profiles take different execution paths, so instruction
budgets are bounds and timings are excluded from the comparison.

The [64 million](64M.json) and [256 million](256M.json) results each
include both profiles. All four stopped on the requested budget. The
longer runs completed 31252 calls each with no accounting error.
At 256 million instructions the kernel had reported memory in both
cases. Three offline tests passed with and without Python optimization.
They include swapped profiles, missing records, modified addresses,
wrong command lines and incorrect terminal and accounting fields.

| Executable used under WSL | SHA-256 |
|---|---|
| installed1280-reference-zstd | 167d104bc11c1427f2601999ad4e8766b75b723bdbe211ba2eb21bf38ea83d13 |
| ld16-reference-kernel-zstd | 12430e05f9b88ae2e8151af43d7df1bca54e054b787a766a5662153b422101b5 |

## Reproduce

From the repository root, build with the stock Makefile and GCC under
Linux. The three tests passed, including the synthetic AArch64 run in
qemu-aarch64. The Ubuntu runs below use the AMD64 reference executables.

```sh
make -j2 BUILD_DIR="$P1_LAYOUT_ROOT/bin" check-installed1280-zstd check-installed1280 check-installed1280-aarch64
```

Use a new private P1_LAYOUT_ROOT and the original Ubuntu kernel as KERNEL.
The [S35 audit](https://github.com/Garyu-tt/exoboot/tree/61cb048970455f414a6646f04f6807cd7d7dbd32/docs/evidence/p1-stock-plasma-route-20261220)
identifies the exact expanded file. For initrd-expanded, concatenate the
first 11561984 bytes of the verified /boot image with the gzip expansion
of the remaining bytes. The verifier pins the 38792704-byte result and
checks the reported kernel and ELF digests. Both runs use the exact S35
kernel command line. Supply that text as COMMAND from verify_layout.py.
Keep every output local. These runs target early initialization only.

```sh
cd docs/evidence/p1-installed1280-20261220
COMMAND=$(python3 -B -c 'from verify_layout import COMMAND; print(COMMAND)')
for n in 64 256
do
  d="$P1_LAYOUT_ROOT/reference-${n}M"
  mkdir "$d" || exit 1
  calls=32768
  if [ "$n" = 256 ]; then calls=64000; fi
  for mib in 1280 1536
  do
    exe=installed1280-reference-zstd
    arg=--installed1280
    if [ "$mib" = 1536 ]; then exe=ld16-reference-kernel-zstd; arg=--profile16; fi
    rc=0
    timeout -k 5 510 "$P1_LAYOUT_ROOT/bin/$exe" "$KERNEL" "$P1_LAYOUT_ROOT/initrd-expanded" \
      "$mib" "${n}000000" reference "$arg" --native-kernel-zstd --runtime-stats \
      --max-calls="$calls" --progress=4000000 --cmdline="$COMMAND" \
      </dev/null >"$d/$mib.stdout" 2>"$d/$mib.stderr" || rc=$?
    test "$rc" = 3 || exit 1
  done
  python3 -B verify_layout.py "$P1_LAYOUT_ROOT" --budget "${n}000000" || exit 1
done
export P1_LAYOUT_ROOT
python3 -B -m unittest -v test_layout
```

The runner reports code 3 on budget exhaustion as well as other stops.
The verifier requires the matching stop text, RIP, instruction and call
counts, complete progress series and clean accounting. The stdout and
stderr digests identify the retained originals. The elapsed fields in
stderr change on repetition. At 64 million instructions the kernel
already printed the map, RAMDISK and node but no available-memory record.
The 256 million runs supply that record. No userspace milestone, display
or guest acceleration follows from these tests.
