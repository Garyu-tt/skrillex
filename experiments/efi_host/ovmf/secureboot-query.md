# SecureBoot size query at the Debian GRUB boundary

Run `bash experiments/efi_host/ovmf/run.sh` with the dependencies listed in that script. Each disposable guest measures both calls before testing its child. The first call uses the EFI global variable GUID, the UTF-16 name SecureBoot, NULL Attributes, a pointer to a zero UINTN and NULL Data. The second uses the returned size, a byte initialized to 0xa5 and an attributes word initialized to all ones. The probe aborts on any mismatch.

| Call | EFI status | DataSize | Attributes | Data |
| --- | --- | --- | --- | --- |
| Size query | 0x8000000000000005 | 1 | NULL | NULL |
| Read | 0 | 1 | 0x6 (BS and RT) | 0x01 |

The signed Debian x86-64 GRUB replay (SHA-256 970bccf30d50a10b6f8559474a8de0f61218431c0f969a22231f8c8542573565) stopped after 1962 instructions at RIP 0x150fb, attempting an indirect call at RuntimeServices + 0x48 with R15=0. RCX=0x240ffe0 names SecureBoot; RDX=0x209c0 points to 8be4df61-93ca-11d2-aa0d-00e098032b8c. R8=0, R9=0x7e90 points to a zero size, and the fifth argument is NULL. Only the first call shape was observed in Skrillex. Both responses above come from a signed measurement application in OVMF.

## Acceptance contract

Keep runtime dispatch stopped until an authenticated, current PK/KEK/db/dbx state belongs to this VM and the same enforcement path controls every child. Bind authorization to the actual immutable bytes admitted by LoadImage and to the corresponding handle at StartImage. Verify trusted entry, foreign rejection and rejection of the identical previously admitted child after authenticated revocation. A stale policy, mismatched VM, missing enforcement or unverifiable child must stop dispatch. Reference serial logs and file hashes identify a test run; they cannot authorize another VM or serve as its variable backend.

The separate positive Arch reference used initial VARS SHA-256 62280148839b7322357871151e7599873b89055f0a5cb66134f366c875c55fbc, CODE 1a46295574430cfb7f825ee3e4dc64b052acbef08e310377ed7c64cb757a9dc1 and signed observer 71c4f08fdd92be97aa2a365688e4765935d53261bc6c4a3becc284621183e529. One serial stream covered the query, SetupMode=0, successful LoadImage, Debian GRUB configuration, ARCH.EFI and Arch systemd PID 1. This stream and the three child-control runs have separate ephemeral enrollment identities.

[UEFI 2.10 GetVariable](https://uefi.org/specs/UEFI/2.10/08_Services_Runtime_Services.html#getvariable)
