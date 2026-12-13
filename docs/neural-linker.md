<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Neural Linker: source-certified autonomous vertical slice

The Neural Linker is an offline, proof-guided synthesis path beside the
hand-written x86 lifter. It does not replace the existing decoder, reference
executor, optimizer, AArch64 emitter, or fallback execution. Those components
remain the semantic oracle, primitive library, deterministic verifier, and
native backend.

This slice is deliberately bounded to lane-independent bitwise dataflow with
at most three inputs. The source boundary is no longer a hand-qualified graph
or a single allowlisted block:

```text
task v2: exact x86 bytes + PC (no caller graph)
        -> fresh skr_x64_lift_block execution
        -> field-wise source certificate + canonical USIR SHA-256
        -> effect-aware graph/dependency discovery
        -> group exact sources by normalized semantic class
        -> recall a re-verified translation rule, if present
        -> rank target DAGs with a trained contextual perceptron
        -> synthesize with counterexample-guided search
        -> inspect complete truth/cost at the proof gate
        -> independently re-run exhaustive proof for the winner
        -> reward/penalize the policy and retain counterexamples
        -> atomically checkpoint reusable rules and exact source bindings
        -> rebuild a validated USIR program
        -> emit and execute native AArch64
        -> persist scheduler state/report and select the next ready class
           from the supplied batch plus durable deferred intake
```

The model only orders candidates. It cannot mark a graph verified, write an
executable recipe, or bypass source/target contract checks. A candidate is
promoted only after the independent exhaustive verifier recomputes its truth
table and proves a strict target-operation reduction. The C recipe bridge
then independently recomputes the truth table and reachable operation count,
rejects dead nodes, and only then emits USIR. The recipe validator does not by
itself prove a relation to source bytes. That relation is supplied
by `skr_neural_source_certify_x64()`: it requires a valid fresh lift, exact
input-end consumption, no unhandled suffix, sequential control, a recognized
effect/flag contract, and a graph derived from USIR rather than JSON. Export
embeds the complete certificate, and the native regression rebuilds it with
`skr_neural_source_verify_x64()` before admitting the learned recipe.

The certificate proves equivalence to the current Skrillex x64-lifter/USIR
contract. It is not an independent proof that the lifter implements every
Intel or AMD architectural detail.

## Held-out x86-64 task

The committed task contains these actual long-mode bytes:

```text
48 89 f8    mov rax,rdi
48 21 f0    and rax,rsi
48 09 f8    or  rax,rdi
48 21 f0    and rax,rsi
```

Effect-aware discovery finds only `x=RDI` and `y=RSI`; unrelated `RDX` is no
longer a declared input. Its formal dataflow is `(((x & y) | x) & y)`. The
source uses three bitwise operations.
The learned graph is `x & y`, one target operation. Both have packed truth
table `0x8` in `x,y` row order. The final source instruction and the learned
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
| Strict two-input task search to the one-op optimum | 31 proof-gate candidates inspected | 2 candidates, including one deliberately wrong experimental proposal |
| Aggregate twelve-function three-input held-out benchmark before any held-out feedback | 1,166 proof-gate candidates inspected | 66 candidates |
| Source versus learned direct bitwise cost | 3 | 1 |

The wrong experimental proposal is `x | y`. The verifier rejects it, retains
the first mismatching row, continues CEGIS, updates the model, and promotes only the proved `x & y`
candidate. A new process loads the checkpoint and reuses the verified graph
with zero proof-gate candidate inspections and no retraining.

`x86-absorption-rdx.json` supplies different bytes, PC and output register but
the same normalized truth/effect contract. Its source-certificate and USIR
digests differ, while its semantic-class and translation-rule IDs match. The
autonomous factory therefore performs one synthesis, adds two independently
fresh-certified source bindings, and records the second as semantic reuse with
zero additional proof-gate inspections.

## Persistent knowledge and invalidation

`models/neural_linker/bitwise-v2.json` is a canonical
`skrillex.neural-knowledge.v2` checkpoint. It separates `experimental`,
`rejected`, reusable `rules`, and exact `source_bindings` and includes:

- integer model weights, epochs, training pairs, online updates, and the
  training and held-out corpus digests;
- field-wise C certificates with exact source and canonical-USIR SHA-256,
  candidate identity, proof-gate count, counterexamples and constraints;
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
fresh-certifies the task, resolves its exact binding, and revalidates the
reusable rule. Each generated C fixture embeds the source certificate plus all
three identities; the C source verifier rebuilds the exact certificate and the
recipe validator recomputes semantics and cost before constructing typed USIR.
Host and AArch64 regressions export and execute both the original RAX binding
and the semantically reused RDX/PC binding.
Existing AOT and block-cache
facilities can cache the resulting verified native code without trusting
persisted machine bytes.

## Reproduce the cycle

From the repository root:

```text
make PYTHON=python neural-source-certifier
python -B -m tools.neural_linker verify \
  --store models/neural_linker/bitwise-v2.json \
  --task tests/neural_linker/x86-absorption.json \
  --source-certifier build/neural-source-certify
python -B -m tools.neural_linker benchmark
# Optional post-feedback transfer report (not the held-out claim):
python -B -m tools.neural_linker benchmark \
  --store models/neural_linker/bitwise-v2.json
make PYTHON=python check-neural-linker
make PYTHON=python check-neural-factory
make PYTHON=python neural-linker-native
make PYTHON=python neural-linker-native-reuse
```

On an x86-64 Linux host with the AArch64 cross compiler and user emulator:

```text
make PYTHON=python3 build/aarch64/neural-linker-native
qemu-aarch64 build/aarch64/neural-linker-native
make PYTHON=python3 build/aarch64/neural-linker-native-reuse
qemu-aarch64 build/aarch64/neural-linker-native-reuse
```

The AArch64 program is real generated machine code. It is produced by
`skr_aarch64_emit_machine()` and invoked through
`skr_native_code_execute_machine()`. Each binding regression covers the four
two-input zero/all-ones rows twice, with two values in an unrelated register,
plus five deterministic full-width edge vectors.

To create a new store rather than reuse the committed checkpoint:

```text
python -B -m tools.neural_linker bootstrap \
  --store build/new-knowledge.json \
  --task tests/neural_linker/x86-absorption.json \
  --source-certifier build/neural-source-certify
python -B -m tools.neural_linker cycle \
  --store build/new-knowledge.json \
  --task tests/neural_linker/x86-absorption.json \
  --source-certifier build/neural-source-certify

python -B -m tools.neural_linker factory-cycle \
  --store build/factory-knowledge.json \
  --factory-state build/factory-state.json \
  --report build/factory-report.json \
  --source-certifier build/neural-source-certify \
  --task tests/neural_linker/x86-absorption.json \
  --task tests/neural_linker/x86-absorption-rdx.json
```

The second command reports a cache hit and zero proof-gate candidates. `cycle`
implements the complete analyze/recall/synthesize/verify/reward/learn/store
loop. `export-c` consumes only a reverified entry.

## Current boundary

This is not yet a general neural x86 translator. Task v2 accepts exact bytes
and PC for any block, but only the current source projector can promote a
block into synthesis. Caller-supplied graphs no longer exist in the task
format. The bounded source/target vocabulary is
`IAND`, `IOR`, `IXOR`, zero, and all-ones; there are at most three inputs and
64 source-graph nodes, and three enumerated target operations. Production
admission currently requires one full-width output register, sequential
fallthrough, no input flags or memory, and the exact x86 logical-result flag
policy. Arithmetic, narrow writes, memory, branches, input flags, extra
outputs, excessive inputs/nodes and partial lifts return explicit
machine-readable deferral reasons. Source/intake deferrals are durable and
re-probed on every factory cycle. Once a source is certified, a deferred
semantic class is retried only when one of its declared relevant contracts
changes.

The deterministic `skrillex.neural-factory-report.v1` separates exact source
instances, semantic classes, proved rules, reuse and unavailable telemetry.
It does not invent ISA coverage, VRAM, CPU/RAM timing or native-performance
measurements when no validated receipt exists. The two-source regression
reports two source instances, one semantic class, one proved rule and one
reuse (50%).

Those limits are explicit so later slices can extend source semantics and
target capabilities without weakening the proof gate or pretending sampled
behavior is equivalence.
