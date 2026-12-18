# Stock initramfs host expansion: reproducible preparation evidence

This packet qualifies an optional loader artifact. It does not record physical
execution or a completed desktop boot. See the [design and deployment limits](../../P1-HOST-INITRAMFS-EXPANSION-20261218.md).

The original initrd is 19,657,493 bytes, SHA256
`6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863`.
The two preserved CPIO archives yield a 38,792,704-byte standard boot buffer,
SHA256 `fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874`.
Both qualified versions generate exactly that output. No guest file is
extracted, repacked or changed. The source remains unchanged through two
content hashes and inode/size/time checks per preparation.

## Preserved sequence

1. Version 1 (`ff634f7b...`) passed seven controls and the actual stock conversion
   on the build VM at 16:32 UTC. Its exact source is preserved under `raw/v1`.
   GNU gzip 1.13 independently produced identical decoded suffix bytes; the
   entire early archive/padding prefix also matches the original input.
2. Independent review reproduced a host-input defect: opening a FIFO read-only
   blocked before the regular-file check. The one-second timeout and lack of
   output are retained in `independent/fifo-negative.json`. This was a tool
   input edge case, not a Linux guest failure.
3. Version 2 (`cc83f601...`) adds nonblocking open before fstat. A separate
   reviewer invocation returns 2 promptly for the same FIFO without producing
   output. Eight controls, including this FIFO case, pass on the build VM at
   16:37 UTC. The actual original image again produces the identical expanded
   buffer. `raw/v2/source-pins.json` binds the current tool and fixture source.

`MANIFEST.json` seals 19 raw artifacts, including the independent source review. Each qualification lists exact argv,
exit code, timestamps and stdout/stderr byte counts and hashes. The local
existing packaging suite additionally passed 31 tests; that observation is
distinct from the eight saved VM controls. The new fixture is included in the
existing P0 Linux input packaging CI workflow.

Run the evidence verifier without a guest image or a guest process:

```sh
python3 docs/evidence/p1-host-initramfs-expansion-20261218/verify_saved_evidence.py
```

The expanded payload is retained on the VM at
`/srv/mirbi/memory/projects/p1-proshka-20261218/initramfs-expansion-02/stock-output-01/initrd.expanded.cpio`.
The original preparation under `initramfs-expansion-01` remains intact. These
large input/output files are not duplicated into Git. Reproduction requires
the pinned original initrd and uses a new output directory.

An isolated hosted boot with the expanded artifact is a separate experiment;
its runtime plan and results belong in its own run packet. A physical attempt
requires fresh memory accounting for the larger file and staging copies.
Neither saved conversion duration is an emulator boot-time measurement.
