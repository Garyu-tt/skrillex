# Offline superoptimizer (experimental)

Looks for shorter or lower-latency replacements of short register-only sequences
in the code Skrillex actually executed, after Bansal and Aiken (OSDI 2008).
It is not part of the translator and nothing here runs on the target console.

| file | what it does |
|---|---|
| `extract.py` | windows of 2–4 instructions, with live-out sets, from a trace dump (words + execution counts) |
| `search.c` | bounded enumeration (up to 3 instructions) filtered on test vectors |
| `model.py` | instruction semantics for the SMT proof (z3) |
| `superopt.py` | search, prove, feed counterexamples back, check on a processor, write the database |
| `selftest.py` | `model.py`, `search.c` and a processor must agree on random instructions |
| `coverage.py` | share of the trace the database would remove, no instruction counted twice |
| `measure.py` | cycle benchmark of every rule, for the target |

    pip install z3-solver
    python3 extract.py words.bin weights.bin 250 > windows.json
    python3 superopt.py windows.json rules.json qemu-aarch64
    python3 selftest.py 3000 4 qemu-aarch64
    python3 coverage.py words.bin weights.bin rules.json

`rules.json` is the database: original, replacement, live-out set (the
precondition: straight-line code, nothing else read afterwards), proof, processor
check, A57 latency model, executed count, and measured cycles.

Not covered: memory accesses, branches, SIMD, and anything that needs knowing
more than one window. A rule in the database is proven; it is not yet applied by
the translator. No stochastic search or neural candidate generator: bounded
enumeration has not been exhausted as a source of rules.
