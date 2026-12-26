# Linux replay diagnostic — System word SAR

This isolated diagnostic branch is based on the tested #214 head plus the R11 System flat-memory `SAR r/m16,1` implementation.

The `linux-real-replay.yml` workflow records the exact Ubuntu kernel package/version, input hashes, commit SHA, serial output and actual bounded stop bytes. `SKRILLEX_INIT_OK` is the only positive /init milestone; a bounded unsupported-instruction stop is diagnostic evidence, not boot success.

No Linux kernel or initramfs is committed. The workflow generates a minimal smoke initramfs and downloads a versioned Ubuntu archive kernel. This branch exists only to obtain exact replay evidence for issue #218; it is not a second implementation branch or a deployment approval.
