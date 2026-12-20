# Exoboot machine editor draft receiver

Tested peer: Garyu-tt/exoboot#244 at commit
aea0062455e6e9dc26e66359576e0c5e74f900b6. This records the peer used for
format compatibility testing; it is not an ABI promise.
The parser accepts the versioned ASCII editor draft with arch=x86_64,
vcpus=1..64 and ram_mib=1..65536. The caller must provide the entire file,
not a truncated prefix. Legacy descriptors remain opaque; malformed marked
descriptors do not modify the output.

The backend must supply actual resource limits to skr_exoboot_draft_fits.
Format maxima do not imply supported CPU count, available physical RAM, or
execution support. This is a standalone receiver API and host regression,
not yet called by the firmware launcher. No allocation, boot or SD writes.
The existing SKRHAND1 path ABI is unchanged. GPU and disk schemas remain
unnegotiated.

Run make build/exoboot-machine-draft && build/exoboot-machine-draft, or
make check. The isolated regression was also compiled with GCC C11 warnings
as errors, ASan and UBSan.
