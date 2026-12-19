# Independent ext80 numerical-backend review

**PASS — no blocking production or harness findings.** Reviewed commit
`05d1562cb052a3b69899bf9264a35e9957112251`, tree
`f0a2c6b472bae1d65d70511482a41974af159e9a`, on base `93cc571`.
No owner source was modified. All 82 selected source, API, harness, build,
manifest and shared-vendor hashes match before and after the review.

## Numerical and API contract

The adapter initializes an independent status object for every call. The six
exception masks, four rounding modes and three admitted precision controls
are passed explicitly. The reserved precision encoding is refused before
writing the result. Negative and oversized operation/format values, invalid
quiet values and null outputs are checked before evaluation.

Signed 16/32/64-bit inputs are reconstructed without out-of-range signed
narrowing or negating the minimum signed integer. Narrow returned bit patterns
are explicitly truncated and zero-extended. Raw ext80 fields retain the
explicit integer bit; the public structure is correctly described as a value,
not a packed ten-byte image. Output exceptions and the round-up indication
are numerical information. The API explicitly leaves exception priority,
architectural write/pop suppression, stack state, metadata and deferred #MF
to the eventual instruction executor. This review does not qualify those
future guest integration decisions or authorize any CPUID change.

## Independent execution

Fresh `-O3 -g -fstrict-aliasing` builds retained `-Wall -Wextra -Werror
-Wpedantic` for the C and C++ inputs. Both `check-x87-softfloat-oracle` and
`check-x87-softfloat` passed. The native AMD64 run compared **995,712** cases:
366,624 arithmetic, 122,208 comparisons, 253,440 widenings and 253,440
narrowings. It covers twelve precision/rounding controls and all 64 exception
mask combinations. Each run also passed 200,000 calls across four threads.
The corpus is:

```text
e18682f241b2e36c642366bdccbba9f3462fb6f43087c43f4ccdf31067db3b6b
```

The separate C caller in `abi_controls.c`, built at O3 with UBSan, passed
262,144 cases spanning every 16-bit control-word encoding. Of these, 65,536
check reserved-PC rejection and byte-for-byte output preservation. The valid
cases check exact arithmetic, comparison, signed input truncation and signed
64-bit output independently of the owner's test helpers. Fifteen additional
cases exercise extreme invalid operation/format integers across the C ABI.

The native vector mode emitted 384 raw measurement records plus its CPU
identity record. These are retained for downstream instruction-policy work.

## Native oracle lifetime and instruction audit

Both O3-generated hardware functions were inspected. Each has eighteen
instruction paths, with the same four-state sequence in every path:
FXSAVE host, FXRSTOR input, measured x87 instruction, FXSAVE output, FXRSTOR
host. The three 512-byte images occupy distinct aligned stack ranges:
saved `[rsp+0x10,rsp+0x210)`, input `[rsp+0x210,rsp+0x410)` and output
`[rsp+0x410,rsp+0x610)`. The memory operand/sentinel occupies
`[rsp+0x08,rsp+0x10)`. No operand or image overlaps another.

The actual D8/D9/DD arithmetic/comparison bytes select ST(0) op ST(1), so
subtraction and division use the advertised a-op-b order. Raw input injection
does not execute FLD setup that could normalize or quiet the measured inputs.
Non-waiting FXSAVE captures unmasked pending exceptions before restoring the
host image. Integer and real memory instructions use the intended 2/4/8-byte
operand; high sentinel bytes remain available to detect a wider write.
The assembly audit describes these qualified O3 binaries; it does not claim
that arbitrary compiler configurations have been inspected.

## Provenance and build scope

The verifier passed normally and with Python optimization enabled. I also
queried GitHub independently for every added source at Bochs commit
`0fa85971024ed751d9660a3c9fdc56df07e6984b`: all 28 returned blob identities
match the local, byte-verified extension manifest. The original 42 shared
files retain their previous bytes. The added sources retain their BSD notices
and share the existing license text; adapter and harness code remain separate.

The only warning accommodation in the actual O3 build is the documented
`-Wno-implicit-fallthrough` on `extF80_roundToInt.cc`. I inspected the pinned
nearest-even branch: after excluding the exact half, it intentionally shares
the following nearest-away branch. No source was patched and no other
translation unit received that flag.

The new archive and tests are explicit targets. This change introduces no
guest decoder route or CPUID feature bit. Evidence consists of exact commands,
streams, disassembly, independent controls and before/after source seals.
Build products and executable binaries are scratch only and are excluded from
the evidence inventory.
