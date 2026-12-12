# Scoped AMD64 license transition

At the project owner's direction, the original project-owned AMD64
source/header closure of X64_TEST is offered under GPL-2.0-or-later.
The prior GPL-3.0-or-later grants remain available.

Scope: exactly 34 C and header files listed by the compiler-derived
inventory in workflow 47669820041, audited tree
26a751cd53fe67b75c3e6c31f116fff222065b5f and base
52295fcc7904421ed96631276947bb5f8aa77a9b. The visible history names
Codex and Garyu-tt only; the automated notice scan found no third-party
copyright/derivation markers. Git metadata is not itself legal proof.
The grant applies only to original code for which the owner holds the
necessary rights, not to any unidentified third-party material.

The source changes are restricted to the initial SPDX line. Both GPL
texts are retained. All other code, build scripts, tests and assets
retain their existing licenses. The CI gate verifies the exact closure
against the base and runs host regressions. This is not a clearance of
the full repository or the final Switch runtime's dependency closure;
review target-specific libraries, toolchain outputs, and additional
sources before distributing a combined artifact.
