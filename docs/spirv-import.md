# Reproducible SPIR-V core grammar import

Skrillex imports the official Khronos SPIR-V core JSON grammar as a
deterministic syntax and inventory catalog. A separate
[compute translator](spirv-compute.md) validates and lowers a bounded
binary SPIR-V shader to GLSL for offline UAM compilation.

## Pinned upstream source

`isa/spirv/spirv-headers-source.json` pins the official `KhronosGroup/SPIRV-Headers` repository by full Git revision and pins `include/spirv/unified1/spirv.core.grammar.json` by SHA-256. The importer checks both when Git metadata is available. The upstream grammar and notices are under the MIT license described by `SPIRV-Headers/LICENSE`.

Only `spirv.core.grammar.json` is imported. Extended-instruction-set grammar files such as GLSL.std.450, OpenCL.std, and non-semantic debug grammars are deliberately outside this catalog.

The official [SPIR-V Machine-Readable Grammar](https://registry.khronos.org/SPIR-V/specs/unified1/MachineReadableGrammar.html) primarily describes SPIR-V binary syntax. It supplies opcodes, operand descriptors, enumerants, versions, capabilities, extensions, aliases, and provisional markers, but it does not supply executable shader semantics.

## Decode binary instruction boundaries

The host decoder accepts little-endian and big-endian SPIR-V 1.0–1.6 modules.
It checks the five-word header and every instruction's word count. It emits
byte offsets, raw operand words, and the catalog ID and canonical name of
known opcodes. Unknown opcodes retain their numeric opcode with a null catalog
ID. The decoder leaves operands, module validity and shader semantics to
separate stages. [SPIR-V binary format](https://registry.khronos.org/SPIR-V/specs/unified1/SPIRV.html#_binary_form).

```sh
spirv-as --target-env spv1.6 tests/isa/fixtures/spirv-compute-empty.spvasm -o compute.spv
spirv-val --target-env spv1.6 compute.spv
python tools/isa/spirv_decode.py --catalog ../work/spirv-core-catalog.json compute.spv
```

## Generate the catalog and compact summary

From the repository root, with the pinned checkout in the workspace `work/spirv-headers` directory:

```powershell
python tools/isa/import_spirv.py `
  --spirv-headers-root ..\work\spirv-headers `
  --source-lock isa\spirv\spirv-headers-source.json `
  --output ..\work\spirv-core-catalog.json

python tools/isa/spirv_coverage.py `
  --catalog ..\work\spirv-core-catalog.json `
  --support isa\spirv\support.json `
  --repo-root . `
  --output docs\generated\spirv-coverage.md

python -m unittest discover -s tests\isa -p "test_spirv_*.py"
```

Use `--check` instead of `--output` to fail when an existing generated artifact differs. The complete catalog is a build artifact in `work/`; only the compact deterministic summary is committed.

## Alias and identity rules

Every instruction is stored once and keyed by its numeric opcode as `spirv:opcode:<number>`. Canonical names and all upstream `aliases` map to that same ID. Alias names are not duplicated as separate opcode records. Duplicate numeric opcodes, colliding canonical names, colliding aliases, or aliases that shadow a different instruction are rejected.

Operand enumerants follow the same rule within their operand kind: one numeric value is stored once, while canonical and alias names resolve to the same enumerant ID. Composite operand bases remain ordered and may repeat because repetition is meaningful for kinds such as pairs.

## Evidence contract

`isa/spirv/support.json` may make claims only for exact numeric opcode IDs. Every claimed opcode must independently describe:

- `decode`
- `validation`
- `semantics`
- `translation`
- `verification`

Allowed states are `missing`, `partial`, `implemented_unverified`, `verified`, and `unsupported_by_design`. Implemented states require evidence, verified states require a test or hardware result, and unsupported-by-design states require a rationale. Translation requires decoding, validation, and semantics. Full verification requires every preceding stage to be verified.

The overlay records framing evidence from the original compute fixture and
seven partial lowering claims from the storage-buffer kernels. The
two-buffer test adds evidence for reading from a distinct SSBO at the same
invocation index. The project keeps full verification pending until target
execution and readback are available.
