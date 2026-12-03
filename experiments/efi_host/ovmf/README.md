# Protected launch acceptance contract

The Linux Debian tracer has no authenticated firmware policy provider. Passing
`--require-secure-boot` requests protected execution and exits with host status
3 before reading the PE or CA or creating a guest. This applies even to the
pinned, Debian-signed image. The ordinary first-entry profile remains a
diagnostic experiment. No guest variable or EFI status is produced by this gate.

## Requirements for a future provider

* Establish a guest-specific root of authority outside guest-writable memory.
  Verify the integrity, provenance and freshness of the complete policy snapshot
  (including platform mode, PK, KEK, db and dbx). Authenticate updates under
  their applicable authority, reject replay and rollback, and commit atomically.
  An absent, malformed, stale or unverifiable snapshot denies protected launch.
* Bind each image decision to the verified snapshot and exact immutable image
  supplied to the loader. Apply revocations and authorization rules before
  entry. Cover the initial image and every child, including buffer-backed loads.
  Bind StartImage to its authorized image handle and policy generation. Deny
  paths that cannot enforce this contract, including unmediated child execution.
* Only after those invariants hold may the variable service expose mode derived
  from that policy. A successful signature check on one PE or a serial transcript
  is insufficient. Never import the host's firmware variable store.

The proposed provider must pass missing/tampered/replayed policy tests and
trusted, foreign, revoked and modified child-image tests before enabling guest
mode reporting. The OVMF pair below only exercises the trusted/foreign cases.
See [UEFI 2.10 chapter 32](https://uefi.org/specs/UEFI/2.10/32_Secure_Boot_and_Driver_Signing.html)
and [image services, section 7.4](https://uefi.org/specs/UEFI/2.10_A/07_Services_Boot_Services.html#image-services).

## Reproduce on an isolated Debian amd64 Linux VM

Use Debian's authenticated qemu-system-x86, ovmf, virt-firmware, gnu-efi,
sbsigntool, gcc, binutils, openssl, dosfstools, mtools and Python 3 packages.
Run `bash experiments/efi_host/ovmf/run.sh` as an ordinary user. For locally
extracted packages set OVMF_PACKAGE_ROOT to their root. Two TCG guests use the
same read-only firmware, signed parent and initially identical enrolled state.
Both signatures are made over the same child PE. Only the trusted signer is
enrolled in db. The guests have no NIC and see only disposable file-backed
media. Ephemeral keys remain in host tmpfs during the test. Require explicit
firmware output for both positive and negative decisions.

The independent Skrillex refusal can be reproduced with the signed image and
Debian CA used in experiment #39:

    python3 experiments/efi_host/debian_grub_preflight.py --require-secure-boot --first-entry IMAGE CA

## Observed diagnostic boundary

On the local MOV and memory-service integration at
`99b914f2f85557daa1a0263bd1fa555c5a442394`, the Debian PE with SHA-256
`970bccf30d50a10b6f8559474a8de0f61218431c0f969a22231f8c8542573565`
retired 1962 instructions. At RIP 0x150fb, the indirect call through
[ R15 + 0x48 ] faulted reading linear address 0x48. The runtime table
pointer in the guest system table was zero. Arguments named SecureBoot
under the EFI global GUID, with null Attributes and Data and zero input
DataSize. No EFI response was returned. This trace requires the local
integration; the clean #42 tracer stops earlier on the missing MOV instruction.
