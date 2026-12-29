# Ubuntu /init witness

This additive diagnostic PR preserves exact, already tested source commit `aa5d3d7818b006df47593e1ffb6346739e8af259`. It does not replace the production runtime or transplant an unreviewed patch onto main.

Ubuntu 6.8.0-151.151 (x86-64 guest) reached a real userspace `/init` on Skrillex. `/init` issued a 17-byte `write`; guest COM1 emitted `SKRILLEX_INIT_OK`. Two x86-64 runs and one ARM64 Cortex-A57 QEMU run of Skrillex's reference backend yielded byte-identical output and traces. A separate clean clone of the bundle reproduced the same witness. The saved guest starts immediately before exec, not at power-on. The terminal stop was the expected idle after the test init's pause syscall.

## Reproduce

1. Download `ubuntu-init-witness.bundle` and verify its SHA-256: `dce6c204515ddb9ed51e363f50f79d256c5e8f95d3141b5c9991616560ff7c44`.
2. Run `git clone -b diagnostic/ubuntu-init-witness ubuntu-init-witness.bundle witness`. The exact source, serial and trace logs, and input and checkpoint digests are inside that repository.
3. With the original kernel, initramfs and trusted checkpoint, run `sh reproduce-init.sh witness INPUTS_DIRECTORY CHECKPOINT NEW_RESULTS_DIRECTORY`. The private runtime checkpoint and guest binaries are deliberately not included.

## Boundaries and follow-up

- Diagnostic-only x87/XMM context, checked VERW, userspace boundary handling, late PIT pacing and COM1 TX IRQ. This is not a claim about JIT, a production UART or a full Ubuntu root filesystem.
- Cold boot is not qualified. It independently reached kernel initialization; the proven bundle still has a cold LTR regression caused by overly broad VERW decode dispatch. Keep this witness unchanged; put the regression fix and cold evidence in a separate reviewable change.
- Physical Tegra / Nintendo Switch remains untested by this witness.
