# Exoboot machine editor draft receiver

Tested v1 peer: Garyu-tt/exoboot#244 at commit
`aea0062455e6e9dc26e66359576e0c5e74f900b6`. This records the peer used for
format compatibility testing; it is not an ABI promise. Version 1 remains
accepted byte-for-byte with `arch=x86_64`, `vcpus=1..64` and
`ram_mib=1..65536`; its media fields remain empty and its boot policy remains
unspecified.

Version 2 adds a declarative, fail-closed media contract:

```ini
[exoboot-machine-draft-v2]
arch=x86_64
vcpus=1
ram_mib=512
system_disk=exoboot/disks/ubuntu.raw
system_access=existing-writable
optical_iso=exoboot/iso/ubuntu-24.04.5-live-server-amd64.iso
optical_access=readonly
boot=optical
```

The system disk is mandatory and must name an existing RAW regular file under
`exoboot/disks/`. `system_access` has exactly one accepted value:
`existing-writable`. It means that a future provider may open the named file
writable; it does not authorize creating, truncating, formatting or
overwriting any path during descriptor parsing or launch.

Optical media is either an existing ISO regular file under `exoboot/iso/`
with `optical_access=readonly`, or the exact pair:

```ini
optical_iso=none
optical_access=none
```

`boot=optical` requires an ISO. `boot=system` is valid both with an attached
ISO and without one, so the final post-install profile can explicitly boot the
installed disk after the ISO is removed.

Both path classes are bounded to 191 bytes plus a terminator. Only `/` is a
separator. Every component must begin and end with an ASCII alphanumeric and
may otherwise contain ASCII alphanumerics, `.`, `_` or `-`. Empty, `.` and
`..` components, backslashes, drive letters, encoded separators, controls,
wrong prefixes and wrong extensions are rejected. System paths end in `.raw`;
optical paths end in `.iso`. Unknown, duplicate or capability-like fields such
as `create`, `format` and `overwrite` invalidate the marked descriptor.

The caller must provide the entire file, not a truncated prefix. Legacy and
unknown-version descriptors remain opaque; malformed v1/v2 descriptors do not
modify the output. The backend must still supply real resource limits to
`skr_exoboot_draft_fits`; format maxima do not imply supported CPU count,
available physical RAM or execution support.

This remains a standalone receiver API and regression. It does not open
files, allocate guest RAM, choose a provider, attach AHCI media, launch a
guest, install Ubuntu or run on Nintendo Switch. It is not called by the
firmware launcher and does not change `SKRHAND1`. A later versioned handoff
must let the Skrillex runtime reopen and own these files after Exoboot stops
its storage service.

The end goal remains a physical Switch completing the official Ubuntu AMD64
installer against the writable RAW disk, then cold-booting that installed
system with `optical_iso=none` and a persistent writable root. Parser tests do
not substitute for any of those physical acceptance results.

Run `make build/exoboot-machine-draft && build/exoboot-machine-draft`, or
`make check`. The same regression is part of `check-aarch64` through a static
AArch64 binary under QEMU. Isolated GCC/Clang warning, ASan, UBSan and leak
checks are also supported.
