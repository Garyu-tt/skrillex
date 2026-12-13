<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Neural Linker: first trainable vertical slice

The Neural Linker is an offline, proof-guided synthesis path beside the
hand-written x86 lifter. It does not replace the existing decoder, reference
executor, optimizer, AArch64 emitter, or fallback execution. Those components
remain the semantic oracle, primitive library, deterministic verifier, and
native backend.

This first slice is deliberately bounded to bitwise dataflow with at most
three inputs. It is nevertheless a real trainable and persistent path:

```text
exact qualified x86 bytes + bound formal source graph
        -> analyze semantic truth table, source binding, and contracts
        -> recall re-verified knowledge, if present
        -> rank target DAGs with a trained contextual perceptron
        -> synthesize with counterexample-guided search
        -> inspect complete truth/cost at the proof gate
        -> independently re-run exhaustive proof for the winner
        -> reward/penalize the policy and retain counterexamples
        -> atomically checkpoint experimental and verified knowledge
        -> rebuild a validated USIR program
        -> emit and execute native AArch64
```

The model only orders candidates. It cannot mark a graph verified, write an
executable recipe, or bypass source/target contract checks. A candidate is
promoted only after the independent exhaustive verifier recomputes its truth
table and proves a strict target-instruction reduction. The C recipe bridge
then independently recomputes the truth table and reachable operation count,
rejects dead nodes, and only then emits USIR. The recipe validator by itself
does not prove a relation to arbitrary source bytes: v1 export admits exactly
the block below, persists its byte/graph digests, and the native regression
independently lifts those bytes and compares the complete source machine state.

## Held-out x86-64 task

The committed task contains these actual long-mode bytes:

```text
48 89 f8    mov rax,rdi
48 21 f0    and rax,rsi
48 09 f8    or  rax,rdi
48 21 f0    and rax,rsi
```

With `x=RDI`, `y=RSI`, and an intentionally irrelevant `z=RDX`, its formal
dataflow is `(((x & y) | x) & y)`. The source uses three bitwise operations.
The learned graph is `x & y`, one target operation. Both have packed truth
table `0x88` in `x,y,z` row order. The final source instruction and the learned
recipe use the same x86 logical-result flag contract, so the native fixture
compares all registers, flags and definedness, next PC, exception state, exit
state, and memory metadata—not just the result register.

The learner is not trained on this operation under a different graph spelling.
Every semantic function whose minimum candidate cost is exactly one operation
is excluded from training at all supported arities. The held-out set contains
18 semantic contracts: one at arity one, five at arity two, and twelve at
arity three. Training labels come from independently verified, non-held-out
functions.

The reproducible gates record these measurements:

| Gate | Untrained | Trained |
|---|---:|---:|
| Strict task search to the one-op optimum | 410 proof-gate candidates inspected | 6 candidates, including one deliberately wrong experimental proposal |
| Aggregate twelve-function three-input held-out benchmark before any held-out feedback | 1,166 proof-gate candidates inspected | 66 candidates |
| Source versus learned direct bitwise cost | 3 | 1 |

The wrong experimental proposal is `x | y`. The verifier rejects it, retains
the first mismatching row, continues CEGIS, accumulates five distinct
counterexamples, updates the model, and promotes only the proved `x & y`
candidate. A new process loads the checkpoint and reuses the verified graph
with zero proof-gate candidate inspections and no retraining.

Running the same suite against the post-feedback checkpoint reports 42
candidate inspections. That later number is useful evidence that counterexample feedback was
retained, but it is not used as the held-out-generalization claim because the
checkpoint has already learned from the `0x88` task.

## Persistent knowledge and invalidation

`models/neural_linker/bitwise-v1.json` is a canonical
`skrillex.neural-knowledge.v1` checkpoint. It separates `experimental`,
`rejected`, and `verified` records and includes:

- integer model weights, epochs, training pairs, online updates, and the
  training and held-out corpus digests;
- qualified x86/source binding, candidate identity, proof-gate candidate
  count, counterexamples,
  proof values, performance, and execution constraints;
- fingerprints for graph, feature, generator, source, verifier, target-cost,
  trainer, and AArch64 ABI contracts;
- a monotonic generation, parent digest, and whole-payload SHA-256 integrity
  digest.

Writes serialize the compare/checkpoint/publish critical section across
processes, use a same-directory temporary file, `fsync`, and atomic
replacement. Every generation is also stored under a content-addressed
checkpoint name; identical content is deduplicated and a committed HEAD is
materialized as a parent checkpoint before an update. Duplicate JSON keys,
nonfinite numbers, unknown fields, oversized input, broken integrity, stale
writers or contracts, forged proofs, and modified graphs fail closed. Contract
changes require explicit retraining or reverification; they do not silently
migrate verified status.

Native bytes are derived cache data, never knowledge authority. Export first
revalidates the stored graph and proof. The generated C recipe embeds the
source/task, model, and knowledge identities; the C validator recomputes its
semantics and cost before constructing typed USIR. Existing AOT and block-cache
facilities can cache the resulting verified native code without trusting
persisted machine bytes.

## Reproduce the cycle

From the repository root:

```text
python -B -m tools.neural_linker verify \
  --store models/neural_linker/bitwise-v1.json \
  --task tests/neural_linker/x86-absorption.json
python -B -m tools.neural_linker benchmark
# Optional post-feedback transfer report (not the held-out claim):
python -B -m tools.neural_linker benchmark \
  --store models/neural_linker/bitwise-v1.json
make PYTHON=python check-neural-linker
make PYTHON=python build/neural-linker-native
```

On an x86-64 Linux host with the AArch64 cross compiler and user emulator:

```text
make PYTHON=python3 build/aarch64/neural-linker-native
qemu-aarch64 build/aarch64/neural-linker-native
```

The AArch64 program is real generated machine code. It is produced by
`skr_aarch64_emit_machine()` and invoked through
`skr_native_code_execute_machine()`. The regression covers all eight
zero/all-ones assignments and five deterministic full-width edge vectors.

To create a new store rather than reuse the committed checkpoint:

```text
python -B -m tools.neural_linker bootstrap \
  --store build/new-knowledge.json \
  --task tests/neural_linker/x86-absorption.json
python -B -m tools.neural_linker cycle \
  --store build/new-knowledge.json \
  --task tests/neural_linker/x86-absorption.json
```

The second command reports a cache hit and zero proof-gate candidates. `cycle`
implements the complete analyze/recall/synthesize/verify/reward/learn/store
loop. `export-c` consumes only a reverified entry.

## Current boundary

This is not a general neural x86 translator. The v1 CLI admits only the exact
qualified byte block documented above; arbitrary caller-supplied x86 bytes and
graphs fail closed. The internal bounded search vocabulary is
`IAND`, `IOR`, `IXOR`, zero, and all-ones; there are at most three inputs and
three enumerated target operations. The executable bridge currently admits
64-bit register dataflow and either preserved flags or the x86 logical-result
flag policy. Memory, traps, arbitrary control flow, floating point, vectors,
and broader instruction discovery remain outside this first contract.

Those limits are explicit so later slices can extend source semantics and
target capabilities without weakening the proof gate or pretending sampled
behavior is equivalence.
