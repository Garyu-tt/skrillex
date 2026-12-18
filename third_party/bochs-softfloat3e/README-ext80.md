# ext80 numerical extension

The `ext80-upstream/` directory adds 30 byte-preserved sources from the same
[Bochs pin](https://github.com/bochs-emu/Bochs/tree/0fa85971024ed751d9660a3c9fdc56df07e6984b/bochs/cpu/softfloat3e)
as the existing f32/f64 foundation. `ext80-manifest.json` binds their paths,
upstream URLs, byte lengths, SHA-256 values and Git blob identities. The
original 42 files and their manifest remain unchanged and supply shared
headers, integer primitives, f32/f64 rounding helpers and license text.
Run `python3 tools/verify_x87_softfloat_vendor.py` to check both complete
inventories. Builds do not download code.

Every added source retains its original BSD 3-clause notice. The complete
terms in [upstream/COPYING.txt](upstream/COPYING.txt) apply to binary
redistributions as well. No Bochs CPU dispatcher code is copied into this
extension. The C interface, adapter, tests, build rules and verifier are
separate GPL-3.0-or-later code.

The dependency closure provides ext80 add, subtract, multiply, divide,
square root, round to integer, scale/extract, FCOM/FUCOM style comparison, and conversions
between ext80 and binary32, binary64 and signed 16/32/64-bit integers. All
control state is passed explicitly. `SkrX87Ext80` stores a 64-bit significand
and 16-bit sign/exponent as fields, with no dependency on host `long double`.

The one scoped compiler accommodation is `-Wno-implicit-fallthrough` for
the pinned `extF80_roundToInt.cc` translation unit. Its nearest-even branch
excludes an exact half before deliberately sharing the next branch. The
source bytes and the remaining `-Werror` checks are preserved. No other
translation unit receives this flag.

This library does not enable a guest x87 profile, add decoded instructions,
change CPUID, or decide architectural write/pop/trap policy. Consult
`include/skrillex/x87_softfloat.h` for the raw numerical exception contract.
