# USIR review queue audit — 2027-01-01

This is a dated review snapshot, not an acceptance record. It records public GitHub metadata observed on 2027-01-01 and deliberately separates automated evidence from independent approval.

## Observed open work

| PR | Head | Base | State at audit | Evidence / disposition |
| --- | --- | --- | --- | --- |
| [#2197](https://github.com/Garyu-tt/skrillex/pull/2197) | `0d229e1622a0c564f3788b1cda3761d9b18e0c64` | `main` | Draft, mergeable | Borrowed-storage overlap fix. An existing Sourcery review reports blocking findings in `source/usir.c` and `tests/usir_regression.c`. This audit does not invoke, answer, or request another bot review; the PR is not accepted. |
| [#2196](https://github.com/Garyu-tt/skrillex/pull/2196) | `fb28d04d135da2bf5313e07a40701a4d3f2e9e5b` | `main` | Draft, mergeable | Borrowed-storage initialization boundary tests; remains a draft. |
| [#2195](https://github.com/Garyu-tt/skrillex/pull/2195) | `81964d8f4a5b16a3973605154c829702c3f13264` | `test/usir-short-scratch-full-machine-atomicity-r01` | Draft, mergeable | Stacked scratch-capacity regression; exact-head Universal acceptance remains necessary. |
| [#2194](https://github.com/Garyu-tt/skrillex/pull/2194) | `dff06a292fa14aa6f6adb216d6d90c21d99a1e46` | `main` | Draft, mergeable | Shader optimization evidence plan; documentation-only candidate. |
| [#2193](https://github.com/Garyu-tt/skrillex/pull/2193) | `898790c6292887be386368d3143219bca47028e9` | `main` | Draft, mergeable | Short-scratch machine-state regression; exact-head validation remains necessary. |

## Acceptance boundary

- Draft PRs are not merge candidates.
- `mergeable=true` is not approval and does not satisfy required checks.
- Host/Universal results must be tied to the exact tested commit.
- Automated bot feedback is not independent human approval.
- No Sourcery review was requested, triggered, or used in this audit.
- No bot comments were answered and no repeat review was requested.
- No protection rule or required review was bypassed.

## Next technical work

The borrowed-storage overlap change in #2197 is important, but its existing bot findings are intentionally left untouched under the current operating rule. A separate technical review should establish overflow-safe range arithmetic, alignment requirements, and destination-object preservation on every rejection path before that work can be considered ready.

For the scratch and borrowed-storage test stack, require exact-head Universal, sanitizer, and AArch64/QEMU evidence where the workflow defines those checks. A factory evidence-intake pass alone is not a substitute for execution.

## Scope note

USIR host regression and AArch64/QEMU evidence do not establish physical Nintendo Switch qualification. NRO build success is not equivalent to a device boot or runtime test.
