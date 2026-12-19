# SHUFPD investigation and qualification evidence

See [the development note](../../p1-ubuntu-userspace-shufpd.md) for conclusions,
scope and the next work items. This directory contains original-run receipts and
isolated instruction/block controls; it does not certify Ubuntu/KDE acceptance.

- `original-run-result.json` is the unmodified hosted run-01 result.
- `original-stop.json` quotes the stop line and pins the original runner log.
- `static-attribution.json` records the unchanged initrd hash and executable ELF
  candidates with matching stop page offset/prefix; ambiguity remains explicit.
- `loader-neighborhood.json` preserves original static code and its source hash.
- `fixture.json` pins the exact 192-byte block embedded in the regression.
- `host/before*` captures the failed stock-block control against the frozen base.
- `host/qualification.json` and adjacent output files capture the final host
  build and diagnostic/default suite runs, with source and binary hashes.
- `aarch64/qualification.json` and adjacent files capture the identical source
  on GCC 15.2.0 / qemu-aarch64 10.2.1, including USIR and native execution.
- `native-x86/` contains the independent review, hardware oracle results and
  a generator for the exact reviewed native oracle source.

To recreate the native x86 source and repeat the independent instruction oracle:

```sh
python3 docs/evidence/p1-ubuntu-shufpd-20261218/native-x86/generate_native_oracle.py > /tmp/native_shufpd_oracle.c
sha256sum /tmp/native_shufpd_oracle.c
cc -O2 -Wall -Wextra -Werror -std=gnu11 -fno-tree-vectorize -fno-tree-slp-vectorize /tmp/native_shufpd_oracle.c -o /tmp/native_shufpd_oracle
/tmp/native_shufpd_oracle
```

Expected source SHA256:
`fd271d6305288285ff52025787299712c4ad373fbbd958e1b29e9cd87c5faf46`.
The oracle disables core dumps and forks a child for each intentional unaligned
memory case. `native-x86/REVIEW.md` describes an initial compile-only harness
error; its invalid generated source remains in the original independent-review
workspace, while this package regenerates the successfully compiled source.

Original immutable evidence resides on the VM under
`/srv/mirbi/memory/projects/p1-a6a743/stock-desktop-hosted-01/run-01/`.
New extraction/static analysis resides under
`/srv/mirbi/memory/projects/p1-proshka-20261218/ubuntu-fault-01/`.
The AArch64 archive/build is in the laptop WSL directory
`/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0/p1-ubuntu-shufpd-20261218-v1/`.
No seed value, guest operand dump or live guest stack contents are in this package.
