# B130 takeover continuity — Skrillex

## Current continuation: 18 December 2026

Start with [the recovered P1 checkpoint](docs/P1-CONTINUATION-20261218.md)
and the linked shared task queue. The current goal is an unchanged x86-64
Linux distribution reaching KDE on the physical Switch, then guest graphics
acceleration. The historical `/init` and shell results below are preserved
milestones, not completion of that goal. Current work is published in
[PR #1704](https://github.com/Garyu-tt/skrillex/pull/1704).

The new checkpoint supersedes older next-step instructions below without
invalidating their original evidence or rollback configurations.

The [CET-disabled RDSSPD/Q continuation](docs/cet-disabled-rdssp.md) records
the confirmed original Ubuntu loader stop, qualified compatibility fix and
the subsequent full original-guest run. The current process and physical
runtime identities are in the recovered P1 checkpoint. A narrow instruction
fix or a presenter preflight is not a completed graphical boot.

## P0 update: physical Linux shell

The owner now explicitly authorizes the first supported physical Switch Linux
x86-64 attempt and iteration toward an interactive shell. This supersedes the
initial source-only task scope; working slot A, the shared IPL and rollback stay
protected. Continue the new work on `p0/physical-linux-shell-20261217`, from
`366337e59c799df2ec7b2c2d0fc3b1fbcde3dc68`. See
[the P0 shell-input and execution notes](docs/physical-linux-shell.md).

The first P0 source change adds a deterministic shell-initramfs builder using
a supplied static x86-64 BusyBox. It is image preparation, not physical boot
evidence. The initial bounded physical sample uses the unchanged current366
runner; no decoder, replay lifetime or board ownership policy is changed here.
Keep the original 209-byte marker input and witness `aa5d3d7` unchanged.

## B130 parent development line

The parent continuation is `integration/b130-ubuntu-20261217`, based on the exact requested
`704b7117047be380b02634d2673022a04a2b4084`. The unchanged baseline is also kept on
`handoff/b130-20261217`. The reviewable continuation is
[PR #1656](https://github.com/Garyu-tt/skrillex/pull/1656).

The paired Exoboot line is `integration/b130-shared-ui-20261217`, based on
`965380620dc0f23f4b975fa1b462eb6da7cea4c9`. Its
[cross-project continuity](https://github.com/Garyu-tt/exoboot/blob/integration/b130-shared-ui-20261217/CONTINUITY.md)
records the common interface, firmware integration and current build receipts.
This file is a navigation entry point, not a second independent work queue.

## Owner constraints

The initial B130 takeover authorized safe source changes and supported testing;
the P0 update above is the current scope. Keep working Switch slot A and the
common IPL unchanged. Historical trial-A or deployment instructions do not
override this explicit constraint. The completed B130 source takeover did not
perform physical deployment, reboot, SD mutation or trial activation. Record
subsequent physical attempts in their own evidence.

The original laptop package `B130-20261217-213655` remains unchanged. The
continuation checkouts are isolated under `Documents/Exoboot-Skrillex-Continuation/`.
Do not replace the current replay/clock code with older snapshot files. All 16
uncommitted source files and the otherwise-missing media descriptor base have
preserved recovery branches; the full 2,968-file package remains the original
archive of build outputs and other historical material.

## Completed source work and evidence

Read [docs/B130-TAKEOVER-20261217.md](docs/B130-TAKEOVER-20261217.md) and its
evidence directory before choosing a new check. Cross-tool forwarding, ABI2/common
test registration, C++ linkage coverage and v1/v2 machine/media description
compatibility are integrated. Native and AArch64 checks passed. Two clean
Profile16 builds produced identical runtime BIN/ELF and receiver object bytes.
These are build and synthetic/runtime-contract results, not physical boot proof.

The original Ubuntu `/init` witness is preserved at `aa5d3d7` and in B130's
embedded bundle. It resumes a trusted pre-exec checkpoint. The specific
diagnostic VERW/LTR decoder conflict is already fixed in B130 by `888f553c` and
has coexistence coverage. Do not reimplement that fix or rerun long replay merely
because the unchanged historical witness still documents the old defect.

## Remaining physical boundary

Do not supply a dummy `skr_linux_direct16_platform_owns`, turn a local pin into
ownership evidence, or suppress admission failures to get a receiver to link.
Independent physical ownership, DMA/display/SMMU exclusion and qualified CPU
reset/handoff remain unresolved. The low pool was insufficient; the 1,536 MiB
high-memory local reservation does not establish these independent properties.

The restored media API parses descriptions and checks supplied resource limits.
It does not open disk/ISO files, create or format media, allocate guest RAM or
start the installer. Full Ubuntu installer execution, a persistent installed
rootfs, cold boot and execution on the physical Switch Lite are separate pending
acceptance stages.

Use existing receipts when inputs and scope are unchanged. Repeat a check only
for a changed source/tool input, a concrete unresolved failure or a required
gate. Preserve failed attempts and distinguish native host, QEMU, build-only,
checkpoint-resume and physical results. Publish new source and evidence on an
isolated branch and keep exact commit identities in the report.
