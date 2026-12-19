# SSE comparison and conversion extension

Fifteen byte-preserved class/comparison/conversion sources in `sse-upstream/` come from the
same Bochs revision `0fa85971024ed751d9660a3c9fdc56df07e6984b` as the original
42-file arithmetic foundation. `sse-manifest.json` binds each path, byte length,
SHA-256 and Git blob identity to its upstream URL. The original source inventory
and license file remain unchanged. Builds do not download code.

Each source retains its upstream BSD 3-clause notice. The complete terms in
`upstream/COPYING.txt` apply to source and binary redistributions. The separate
C-ABI adapter, guest instruction implementation and regression tests remain
GPL-3.0-or-later. No Bochs CPU dispatcher is copied into this extension.

`python3 tools/verify_sse_softfloat_vendor.py` checks both inventories. The
comparison helpers work on integer IEEE bit patterns and explicit status;
they do not call host floating-point operations or depend on host rounding.

Four shared helpers already present in `ext80-upstream/` provide integer
rounding and common-NaN conversion. They are compiled once in the common
SoftFloat object list and excluded from the ext80-only object list. Their
original manifest remains authoritative, and the SSE verifier checks it as
well. No source bytes or upstream notices were changed.
