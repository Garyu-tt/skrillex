# Stacked pull request CI rollout

The Switch workflow in #194 removes the `main` filter from `pull_request` only. Pushes still trigger automatically on `main` only; manual dispatch remains available. The host regression and sanitizer job must pass before the dependent native NRO build.

## Acceptance procedure

1. Review and accept #194 on its actual base, `main`, before propagating the change to experimental branches. Do not bypass checks or independent review.
2. For each existing stack, inspect the workflow on its current base. Integrate the accepted trigger change into that base through the normal review process. A change made only to a child branch is not a reliable rollout to existing stacks. Coordinate with the branch owner; do not rewrite or force-push shared history.
3. After propagation, obtain a fresh pull-request run for the current candidate. Inspect the run's event, head SHA and jobs, not just a green status on a previous commit. Both `host-regression` (including sanitizer regression) and `build` must conclude successfully. Missing or skipped runs are missing evidence, not a pass. Repeat for a changed candidate head.
4. Record the exact SHA, run URL and job conclusions in the PR acceptance record. Manual or push runs may supply additional evidence but must not be represented as pull-request runs or as independent review.

The existing successful [run 47433607638](https://github.com/Garyu-tt/skrillex/actions/runs/47433607638) is for #194 at `5866be9225caa9ba05c55982dc0d1330f2641cc5`, whose base is `main`. Both jobs, including sanitizer and artifact upload, succeeded. This is not evidence that an older stacked PR received its own run.

The NRO build is not a hardware test, release authorization or proof of application compatibility. No workflow permission changes or `pull_request_target` trigger are needed. Rollback of this documentation is a revert of its commit; rollback of the trigger change requires a separately reviewed change and may restore the previous coverage gap.
