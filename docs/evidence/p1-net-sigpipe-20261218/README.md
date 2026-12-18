# Native closed-stream signal containment

Actual unchanged Alpine network06 on source `0661590` reached DHCP and DNS, then
the hosted process terminated by SIGPIPE (status -13) during the HTTPS phase.
It ran 418.174896 seconds; its last sampled progress was 416443803 retirements.
There was no final translator unsupported-instruction dump. This is a host
embedding failure, not evidence of a new CPU instruction boundary or successful
HTTPS. The exact guest result and logs remain in the companion Exoboot packet.

Original libslirp4.8.0 source archive SHA-256
`1c2e3d30e41a055ed41f9d0b3234d0d143bc28f5ad84bb101413f830844df757`
shows `slirp_send` forwarding flags to native `send`; `sowrite` passes zero.
The upstream QEMU POSIX signal-policy source is blob
`52925c23d3d9160ff6680421f90b299195d0dc38` at tag v10.0.0.
Linux glibc2.39 sigprocmask implementation is blob
`b426aa2839a13a15c63c9fbe7eb6cabcfce512b5`.

The optional adapter now contains newly generated SIGPIPE at each native
library boundary using the calling Linux thread's mask. Existing dispositions,
the previous mask and an earlier pending SIGPIPE survive. A simultaneous
unrelated externally sent SIGPIPE can coalesce with an I/O-generated one; this
is a closed-stream embedding policy, not arbitrary signal virtualization.
Guest packages, trust checks, CPU code and the default runner are unchanged.

The regression wraps the real upstream constructor/input/poll/cleanup calls
and injects an actual closed local socket. Original real ARP/DHCP/ring tests
still execute. Default/custom/ignored dispositions, masks and earlier pending
signal cases pass. The same final regression compiled with the byte-exact old
adapter dies by signal13, while the candidate exits0. `negative-control.json`
retains the exact build command, source hashes and compiler version. This
reproduces the signal containment defect; it does not reconstruct the remote
peer's exact close sequence from an unavailable host stack trace.

The full optional check-net-user gate passes (real DHCP/rings, signal cases,
serialized host-service test and opt-in CLI). The retained tail is the final
tool-output chunk, not a claim that the earlier build-output chunk was saved.
The independent exact VM build and unchanged guest replay have now completed;
their original receipts and logs are retained in `network07/`.

## Actual unchanged guest continuation

Network07 uses integrated source `76261bf5fa9e77d06c2331fbcda164aa18af7ae2`,
tree `e8de0205b56cb9be68d3258fd3bbeba0bd8134d9`, and network runner SHA-256
`c8e1e0de39f51971fc5008e026beeabe92bfc188eb99b43955e7db1139ad5476`.
The source identity and original kernel/initramfs hashes are asserted by its
retained launcher. The original guest's CA bundle, package keys and HTTPS
verification are unchanged.

Real DHCP and DNS pass. After 416 million retired instructions, the runner
records `net-user host-sigpipe-suppressed boundary=input` and continues instead
of dying by signal13. APK reports an ordinary TLS error for the first index,
then proceeds to the community request. Execution later stops at the actual
unsupported `66 0F 7F 04 04` MOVDQA memory store in original libcrypto:
RIP `0x7fb4ded5fb28`, 476,756,003 retirements, 98,082 calls, exit3 after
485.201641 seconds. Its complete CPU state and original ELF attribution are
preserved. That CPU correction is a separate workstream and is not included
in this networking PR. HTTPS completion and package download remain unqualified
through this runtime.

This result establishes actual signal containment during the unchanged guest
request. It does not establish the exact remote peer-close cause, certificate
success, physical networking, or full stock Ubuntu acceptance. The guest kernel
in this network fixture remains the diagnostic P1 kernel.

## Publication ancestry and already completed checks

Local publication commit `850b035eee8c6cc1c4efdebc299995308685cf1f` is the
SIGPIPE-only cherry-pick of integrated `76261bf` above the existing net draft.
Its whole tree is `5a0d2b6678c99b9370dd55f465d0d69c92a4821f`; independent CPU
fixes used by network07 are deliberately outside this publication ancestry.
`publication-base/source-mapping.json` verifies byte-identical production
adapter and SIGPIPE regression blobs between these two source commits.

The already completed `check-net-user` on this exact publication base exits
zero in 7.803302 seconds. Its complete stdout, stderr, command and source/tree
receipt are retained in `publication-base/`; no guest or CPU run is repeated
for this documentation/publication step. The raw network07 packet is copied
byte-for-byte from Exoboot commit `851a58d870ba849dddfdf7f82cfdf2edcec61c2a`.
