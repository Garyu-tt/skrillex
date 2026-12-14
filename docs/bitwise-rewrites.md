<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Offline bitwise rewrite proposals

`tools.superopt.bitwise` proposes smaller USIR expressions built from
`IAND`, `IOR` and `IXOR` on at most three scalar inputs. Each node is
an opcode followed by its operands. Operation operands are zero-based
references to earlier nodes. `INPUT` names a declared input. `CONST` accepts
`"zero"` and `"ones"`, where `"ones"` sets every bit at the chosen width.
The output is a node reference. See the [factoring fixture](../tests/superopt/and-factor.json).

Run this example from the repository root with Python 3.10 or later:

```text
python -B -m tools.superopt.bitwise propose tests/superopt/and-factor.json --out proof.json
python -B -m tools.superopt.bitwise verify proof.json
python -B -m unittest discover -s tests/superopt -p "test_*.py"
```

Candidate generation uses trees of at most three operations and keeps up to
two variants per root opcode and truth function at each enumeration step.
Common subexpressions share a single node in the resulting DAG. A pairwise
perceptron trains deterministically on instruction-count labels from the
generated corpus. Its six features count each operation family, dependency
depth, repeated operand uses and constant leaves.

The target cost model counts one AArch64 `AND`, `ORR` or `EOR` per
reachable operation under direct register lowering. The count excludes
constant materialization, copies, register spills and the rest of the block.
It models this lowering rather than a global instruction-count optimum,
measured latency or runtime speed. [Arm A64 instruction set overview](https://developer.arm.com/-/media/Files/pdf/graphics-and-multimedia/ARMv8_InstructionSetOverview.pdf).

The verifier evaluates both expressions on every one-bit assignment to the
same ordered inputs. Each supported opcode relates corresponding bits
independently, so equality on every row proves equality at any integer width.
The rewrite must also reduce the direct AArch64 count. The model score only
chooses the order in which the verifier tries candidates.

A record stores both DAGs, the target cost model, the packed truth table, the
row count and both instruction counts. Row `i` assigns input `j` according to
bit `j` of `i`. Each load and write verifies graph structure, input order,
equivalence and the stored proof values again. Failed proposals produce no
new record. The output must not identify the input graph file, including
hard-link and symbolic-link aliases; use a separate proof destination. The tool runs offline independently of the C executor. This
format excludes memory, flags, traps, side effects and any rule that depends
on known values outside the declared expression.
