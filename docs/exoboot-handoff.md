# Exoboot integration: receiver stage
Independent implementation of the V1 byte interface defined by
Garyu-tt/exoboot PR #2 (0d5637d). No guest OS modifications.

The final 144 bytes consist of SKRHAND1, LE32 version 1, LE32 path length,
and 128 bytes of zero-padded ASCII path. Exoboot patches the in-memory
image; the receiving side validates the complete slot before exposing the
machine path. No guest memory or persistent storage is modified by this API.

The packaging utility only appends an aligned blank trailer to an already
linked raw BPMP first stage. It does not build that stage, infer its
architecture, or turn libnx/NRO into a freestanding runtime. The 0x30000
byte bound follows Exoboot's existing payload loader. Use a new output filename;
the packer refuses to replace an existing image. A linker-defined
trailer address and a verified ARM7-to-Cortex-A57 launch contract are still
needed. The AArch64 host test validates the portable parser under QEMU user
mode, not Tegra initialization.

Next: implement a dedicated BPMP first stage using existing board-init
interfaces, validate the actual runtime image/load ranges, and pass the
validated descriptor to AArch64. Then read the machine manifest and expose
standard virtual firmware, disk and CD-ROM interfaces. No physical disk
passthrough or HOS boot-policy changes in this stage.
