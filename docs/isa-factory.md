# ISA semantic factory (experimental)

Owner direction #241: stop adding x86 opcode handlers one at a time.

- XED remains the canonical encoding inventory and coverage identities.
- SLEIGH (pypcode 3.3.3) automatically decodes machine bytes and supplies P-code operations.
- A single P-code-to-USIR compiler maps scalar primitives, register lanes and temporary storage. It does not dispatch by x86 mnemonic.
- The existing USIR interpreter and A64 emitter execute the generated programs. The current production lifter is untouched.

Run `python -m tools.isa.sleigh_usir 4889c8 --format c` after installing the pinned dependency.
Run `python -m tools.isa.factory_corpus build/factory` to generate the independently specified test corpus.

This is an offline candidate generator, not a claim of full XED coverage. P-code is not a formal proof of x86 architectural semantics. Memory, flags, control flow, vector state and dynamic shifts are intentionally refused at this gate. Next: architectural flag contracts from XED and a second semantics oracle, precise memory/exception lowering, then automated XED-encoder form enumeration and differential evidence per exact record; production integration only after reviewed equivalence. For full-system semantics investigate shina-lab/sail-x86 (https://github.com/shina-lab/sail-x86) and K x86-64 semantics (https://github.com/kframework/X86-64-semantics), with pinned revisions and license review. A57 capability filters remain mandatory for any new A64 operations.
