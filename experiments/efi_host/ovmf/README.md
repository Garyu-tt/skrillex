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
mode reporting. The OVMF cases below exercise trusted, foreign and revoked child signatures.
See [UEFI 2.10 chapter 32](https://uefi.org/specs/UEFI/2.10/32_Secure_Boot_and_Driver_Signing.html)
and [image services, section 7.4](https://uefi.org/specs/UEFI/2.10_A/07_Services_Boot_Services.html#image-services).

## Reproduce on an isolated Debian amd64 Linux VM

Use Debian's authenticated qemu-system-x86, ovmf, virt-firmware, gnu-efi,
sbsigntool, gcc, binutils, openssl, dosfstools, mtools and Python 3 packages.
Run `bash experiments/efi_host/ovmf/run.sh` as an ordinary user. For locally
extracted packages set OVMF_PACKAGE_ROOT to their root. Three TCG guests use the
same read-only firmware, signed parent and initially identical enrolled state.
The parent and trusted child have separate enrolled signers. The foreign child
uses the same unsigned payload signed by a key absent from db. In the third
guest, the signed child is copied from the trusted case and compared byte for
byte after reading it back from the test ESP. The parent appends the child
signer certificate to dbx with SetVariable using a KEK-signed time-based
authenticated update. It rechecks both mode variables before calling LoadImage.
This revokes all images signed by this test certificate within that disposable
guest. Every run creates fresh keys, so signed child hashes vary between runs. The guests have no NIC and see only disposable file-backed
media. Ephemeral keys remain in host tmpfs during the test. Require explicit
firmware output for all three decisions.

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

### First authenticated append attempt

OVMF CODE SHA-256 was
`1a46295574430cfb7f825ee3e4dc64b052acbef08e310377ed7c64cb757a9dc1`.
The baseline signed child entered and returned. The foreign signature produced
LoadImage status 0x800000000000000f. The third guest received the identical
baseline child (SHA-256
`0be89c00664d08ba212f4b324e1a7f4a7f48aea17fa0090b4d159b252ec73857`).
Its authenticated dbx append returned 0x800000000000001a
(EFI_SECURITY_VIOLATION). The probe returned immediately and the harness
failed the revoked case. There is no post-revocation LoadImage result.

### Bounded retry on the same OVMF CODE

The trusted child entered and the foreign signer received EFI_ACCESS_DENIED.
The revoked-case payload matched the trusted ESP payload byte for byte
(SHA-256 475372318f53d2599636bb55c7a3cbfb07c5e58e423a8b213b83e84b7b491f79).
The detached CMS verified over UTF-16LE dbx, the image security database GUID,
attributes 0x67, EFI_TIME (2026-12-03 20:43:31 UTC) and the exact ESL. The
guest compared the enrolled KEK X.509 entry with the verified CMS signer DER.
SetVariable returned EFI_SUCCESS. The parent then aborted before LoadImage in
the dbx readback check. Its fixed 32 KiB buffer and exact suffix comparison
share an error path; the trace cannot distinguish a read error from a
representation mismatch. No revoked child load was measured. The firmware
retried the parent; both append status lines were zero. No further VM trial.

A subsequent readback probe should use GetVariable's size negotiation and log
both statuses and sizes. Parse each bounded EFI_SIGNATURE_LIST, compare the
X.509 entry itself, and only then call LoadImage on the matching child bytes.

### First firmware fetch under Skrillex (planned)

Use the unchanged System runner at #43 a6e2917d885955c4a6994055b111672f66681320
as the baseline. Map the pinned 3653632-byte CODE read-only at
[0xffc84000, 0x100000000), with the disposable 540672-byte VARS bank at
[0xffc00000, 0xffc84000). Begin with no flash writes or host device access.
Model the x86 reset CS selector 0xf000, hidden base 0xffff0000, IP 0xfff0,
16-bit defaults and paging off. Verify that the first fetch at 0xfffffff0
reads 0f 20 c0 (MOV EAX,CR0); compare the next PC and register with a QEMU
reset trace. Stop before any instruction whose reset-mode semantics are absent.
The existing paged CPL0/CPL3 runner cannot model this entry as configured.
This is a first-fetch test plan; no OVMF instruction was executed in Skrillex.

### Verified revocation and readback

Run the same command above. The parent negotiates dbx size, enforces a 1 MiB
cap and traverses the entire sequence of EFI_SIGNATURE_LIST records with
bounded little-endian reads. It compares X.509 entry data after the owner GUID
to the independent DER certificate used for the trusted child.

On the measured OVMF run the size query returned EFI_BUFFER_TOO_SMALL (913
bytes), then the read returned EFI_SUCCESS (913 bytes). Two complete lists
spanned 76 and 837 bytes; exactly one X.509 entry matched. SecureBoot remained
1 and SetupMode remained 0. The trusted child entered and returned; after
revocation LoadImage returned EFI_ACCESS_DENIED and the child never entered.
Both signed ESP payloads hashed to
`1db607c584e847ed011a66302f4183708510d1c666b8d4fc73c9988f268f1d8b`.
The foreign-signature control also returned EFI_ACCESS_DENIED.
