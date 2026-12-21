# Native14 CPU configuration and memory lookahead

On the isolated Skrillex core at `5cb0883777e67d136f34a49ddf9641c0df5a9669`
the dense two-way 1536-slot profile ran **20 additional cases per variant**
under QEMU Cortex-A57. Both the original and the optional
`SKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1` path matched USIR.

## Build boundary

The feature set includes OS XMM tracking, x87 and SSE SoftFloat, SSE
unmasked handling, the AMD64-v1 probe, fixed cache diagnostics, hosted
installed1280 and both canonical address windows. The driver applies the
Native14 component macros, syntax-checks the installed adapter, replay
and replay_system sources in both modes and checks three rejected cache
configurations. It builds both numeric archives from the vendored code.
ADDSS 1+2 produced 3 and FLD1 followed by FADD ST(0),ST(0) produced 2
in both modes. Common objects are shared. The tested option affects
the cache header and the runner, which are recompiled with the fixture.

The Exoboot release builder at `b594cfb14e521227debcc96c226199a3a5ab37c4`
still selects only two-way and dense in
`tools/p1/build_integrated_native_runtime_v2.py:163-170`.
The allowlist in `tools/p1/fixed_cache_diagnostics.py:484-505` omits
the additional macro. A future release needs an explicit opt-in, an
updated reviewed compiler contract and matching controls. No integrated
runtime, guest boot, hardware run, physical time or throughput was tested.

## New coverage

The code ends its first page with INC EAX. MOV ECX,[RBX] begins exactly
at the next page. Both translations are warmed. The test replaces the
second executable physical frame while keeping its linear address.
It alters either byte 14 or 15 of that page, respectively the last byte
inside and the first byte outside a 15-byte lookahead. Another case
changes the ModR/M to MOV ECX,EAX at the next interrupt-routing poll,
after INC has retired and before the next fetch. A further case instead
revokes execute permission there. A one-instruction budget must stop
before the MOV. Each case runs with the first leaf A bit set and cleared,
using both low and high canonical PCs. In every case the second leaf A bit
starts clear. The poll checks it is still clear after INC. NX faults
precisely before the second instruction, with no retirement of the old MOV.
The ModR/M replacement returns ECX=18 instead of the prior memory value.

The table reports requested executable lengths from the RAM-span wrapper
on the measured warm trial. These are counts of requested bytes across
walks and retries. The two address windows gave matching architectural
results. The printed lengths below come from the low window.

| Change | A set, baseline | A set, lookahead | A clear, baseline | A clear, lookahead |
|---|---:|---:|---:|---:|
| Last probe byte | 964 | 981 | 1924 | 1941 |
| First byte beyond probe | 964 | 21 | 1924 | 1941 |
| ModR/M changed between instructions | 2882 | 1939 | 3842 | 3859 |
| NX between instructions | 960 | 17 | 1920 | 1937 |
| One-instruction budget | 960 | 960 | 1920 | 1920 |

With the first A bit set, a changed tail beyond the probe preserved
both hits. Its 21 bytes comprise 17 for the INC boundary and two 2-byte
reads of the MOV around its own A-bit commit. With the first A bit clear,
the same two hits cost 1941 bytes. The runtime correctly restored and
rechecked the full window, adding 17 bytes over baseline. The baseline
reported 57 sync callbacks and lookahead reported 53, including warming
and independent session setup. Neither the favorable case nor the
unfavorable case predicts a workload average.

## Reproduction

Run in this directory with a local source root, AArch64 GNU tools and
qemu-aarch64. The driver uses one low-priority logical CPU, one make job,
a 768 MiB address-space cap and per-command timeouts. Its temporary files
stay under this directory. The source checkout is read-only.

```sh
python3 -B check.py ../../..
```

Local archive SHA-256 values were
`a88232293b49d520c67c84e78f583df80e2e7bbb437e61b50f169798e00bb4b1`
for x87 and
`05d596ce35c22ba9f7d98feb802e6f8e11c29666e31598bd09341e8d259a4433`
for SSE. These identify this component test's numerical inputs only.
