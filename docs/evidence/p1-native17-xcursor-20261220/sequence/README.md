# XcursorImageHash byte loop

This offline check reads only a caller-supplied original library. It hashes
the entire input and collects a 44-byte window from the same stream. The
fixture refuses a size or digest mismatch before replay. No application
bytes are embedded in the test. The library is never linked or called.

| Input | SHA-256 |
|---|---|
| Original x86-64 ELF, 43,464 bytes | `09bd5941a53ee7fb06898fa066709cf098df8e33a45042e065d2f8461d92672c` |
| File interval [0x71c0,0x71ec), also its ELF virtual addresses | `9a59d9980826db1230786fa6a18997da3b465dd3ccb949dc164b25afad59df55` |
| Skrillex source/x64_lift.c | `2a38c1c8dfefbe75a3776bcd159c499037e969101580b829a6ff5b2062087020` |
| Skrillex source/x64_run.c | `b42098b92464c03e92a35a88de5076867ddffed768a1bc4af03d97288961293c` |
| Skrillex tests/x64_system_sse_move_regression.c | `c7e472b1437e5525a337a4b5f7b2f8e83696a2307d1d396b97274e7a68b51b19` |

Use the fixed source tree and original ELF as read-only inputs. Run in a
fresh working directory containing the C file and both shell scripts.
Set `SRC` and `ELF` to those inputs. The build uses the X64_TEST translation
units and the existing diagnostic paged user-mode fixture with assertions.

```sh
set -eu
sh compile-core.sh "$SRC" objects
sh check-sequence.sh "$SRC" objects "$ELF" bins > observed.txt
cmp result.txt observed.txt
```

The test uses 16 synthetic rows of 22 bytes with four zero bytes each.
It covers the direct and bit-reversed paths, CL values 0–7, the zero-byte
skip, wraparound in a seeded 16-byte destination, and both outcomes of
the backward branch. The lookup table is generated from a bit-reversal
model. Register and data memory results, instruction addresses, count,
defined flag state around the rotate and the absence of exceptions or
MMIO are checked. Each row runs one instruction at a time and again as a
single budgeted loop from identical initial state. For AArch64 the test
requires native execution at each rotate. Supplying the test source as
input must return status 2 in every build.

The run covers an isolated inner loop ending immediately before 0x71ec.
It does not establish a complete function call, Xorg progress, a display
result or execution on physical ARM hardware.
