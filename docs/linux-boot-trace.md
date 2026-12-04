# Linux boot trace oracle

Reference for proactive instruction coverage, separate from the Skrillex boot gate.
The workflow pins the exact Ubuntu 6.8.0-151.151 bzImage and smoke initramfs SHA256
from run 47433137853, uses QEMU TCG, 512 MiB, one vCPU, the same command line,
and records the QEMU version. The QEMU firmware, CPU and devices differ from
Skrillex's direct long-mode entry; the count is not a percentage of Skrillex boot.
The plugin records executed instruction callbacks (dispatches, not architectural
retirement), exact byte sequences and PCs with first occurrence and frequency.
It freezes at the synthetic /init entry 0x400100; the independent serial marker
and complete accounting are required for success. The 500k record limit is
fail-closed via the overflow flag. Firmware and real-mode bytes can appear;
mode must be verified before assigning decoder tasks. Encodings are not ISA forms:
different immediates/displacements may share one form, and identical bytes can
have different modes. Next step: classify with a mode-aware decoder, compare
against the exact System-mode test evidence, and prioritize by first appearance.
Do not infer support from mnemonic alone or treat a QEMU boot as a Skrillex boot.
