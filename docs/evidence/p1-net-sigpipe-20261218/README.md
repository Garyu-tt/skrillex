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
The independent exact VM build and next unchanged guest replay are separate
gates and will have their own receipts.
