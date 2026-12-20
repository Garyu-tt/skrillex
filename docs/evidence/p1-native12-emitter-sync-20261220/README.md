# Dense emitter preflight and synchronization

The dense 4096-byte slot path retries a block of up to 65536 bytes in
the overflow buffer. In a separate test translation unit this probe
calls the same USIR validation and preflight once and then selects an
output buffer for the immutable plan. It never caches the overflow
buffer. The prototype leaves the original source and G04 untouched.

The [closed G03 counters](../p1-native11-g03-profile-20261220/g03-summary.json)
show 9613609 retries in 1096236412 emitter calls. Holding the requests
fixed, one plan per request would remove 0.877 percent of preparation
passes. The fraction of elapsed time is unknown.

## Two independent executions of the probe

Each AMD64 measurement used GCC 15.2 on an i5-11300H under WSL with
one logical CPU. Each paired reduction is the median of eight pairs of
thread CPU time measurements. Only generation from ready USIR was timed.

| Output bytes | Validations before / after | First reduction | Repeat reduction |
| ---: | ---: | ---: | ---: |
| 72 | 1 / 1 | 4.0% | 2.2% |
| 4096 | 1 / 1 | 2.3% | −2.6% |
| 4112 | 2 / 1 | 29.6% | 36.9% |
| 9848 | 2 / 1 | 36.2% | 33.0% |

Both ordinary cases had pairs with both signs. The two overflowing
cases saved one preparation pass. Status, required lengths, generated
bytes, surrounding memory and refusal checks matched. An oversized
74072-byte block and invalid USIR did not write output. All fields
other than timings match in [the first run](measurement-final.json)
and [the repeat](repeat.json).

On QEMU Cortex-A57, eight fresh executions agreed with USIR and needed
eight full synchronizations. 128 same-PE hits added none. Four simulated
PE changes added four and four unaligned requests were refused. The
fixed hit retained ISB. This experiment provides no reason to remove
fresh-code synchronization, permission checks or barriers. A future
implementation would also need to preserve the failure-before-publication
tests and distinguish actual emitter calls from overflow decisions.

## Reproduction

Use the source tree at b419968c71bd9420899c24bbfaaba47643a986a8
for the source argument or a checkout matching the pinned files.
From this directory on x86-64 Linux with GCC, GNU AArch64 cross tools
and qemu-aarch64 installed, run the following command.

```sh
python3 -B run.py ../../..
```

The script verifies the input digests before and after the probe.
The AArch64 results concern functional checks and synchronization
counts only. There are no physical Tegra timings for this prototype.
