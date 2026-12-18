# x87 numerical foundation: fixed-width ABI follow-up

Base: `986b6743662c9a69a7ae6a3bc51c91326ab67c1f` (#1714).
Scope: optional numerical C ABI only; no decoder, CPUID or guest state changes.
The previous interface promised rejection of invalid operation/format values,
but used implementation-defined enum parameter types. A C caller compiled
with `-fshort-enums` can truncate a 32-bit invalid value to a valid operation
before the backend validates it; unfixed enum values outside their C++ range
also lack the required language-level guarantee.

Use uint32_t for the operation, format and return-status ABI while preserving
all named constant values. All 32-bit patterns are representable. The existing
range checks remain in the implementation. Rebuild both caller and backend
from this header; mixing old enum declarations with the new ABI is unsupported.
The x86 f32/f64 backend is outside this change.

Reproduce and verify on the native host (Zig 0.15.2, GenuineIntel):
```sh
make -j2 check-x87-softfloat-oracle CC='zig cc' CXX='zig c++' AR='zig ar' CFLAGS=-O2 CXXFLAGS=-O2
for enum_flags in '' '-fshort-enums'; do
  zig cc -Iinclude -std=c11 -Wall -Wextra -Werror -Wpedantic -UNDEBUG \
    $enum_flags tests/x87_softfloat_abi_regression.c build/libskrillex-x87-softfloat.a -o build/x87-softfloat-abi
  build/x87-softfloat-abi
done
python3 -O -B tools/verify_x87_softfloat_evidence.py
```

Observed: original header + short-enum C caller failed the new runtime
assertion (exit 134). Updated header: both caller policies passed 24 invalid
calls each with unchanged result bytes, valid arithmetic/conversion controls,
and 4-byte type checks. Native oracle passed 995712 comparisons and 200000
concurrent calls with unchanged corpus digest
`e18682f241b2e36c642366bdccbba9f3462fb6f43087c43f4ccdf31067db3b6b`.
The historical verifier passed (201 sealed artifacts, 90 source identities,
28 ext80 and 42 shared vendor files). The historical source freeze is
intentionally unchanged: its --strict-source check is not expected to match
this new header/workflow. Do not relabel past AMD/ARM runs as this revision's
qualification. Exact-head x86_64/AArch64 CI and independent acceptance remain
required; no physical Switch validation. Revert this single follow-up commit
to return to the old interface.
