# Original Ubuntu after the disabled-CET RDSSP fix

Status: **RUNNING, DESKTOP NOT ACCEPTED**. The guest started
2026-12-18T15:47:02Z (17:47:02 Kyiv). The first saved live snapshot is
15:48:20Z: 60,082,485 retired instructions in the runner prefix, one connected
scanout, no observed userspace/desktop marker and no final result. The exact
runner PID/starttime was checked against `/proc` when that snapshot was read.
Inspect the live result before describing a later outcome.

Preparation validated all source/input hashes without starting a guest.
The preceding frozen fingerprint run then stopped naturally, with an exact
original-loader RDSSPQ window match. The new launch guard checked that result
and verified the preceding runner's PID/starttime was no longer active.

## Frozen build and plan

| Item | Identity |
| --- | --- |
| Source commit | `f393c2468a791dbaf3c8d740eebcc2539623e246` |
| Source tree | `a3a37993b2203f63f440b75341591e6fed73adf5` |
| Runner | `ld16-reference-software-capture`, 392144 bytes |
| Runner SHA256 | `189588fae7a70306c105f5ec7202c60f575c502c223721259de92b939c9bab85` |
| Plan SHA256 | `172c7560aa9a2da4bd86dc4f5e5bf6bb56e5ca13e55baac0273059d57d29c934` |
| Source archive SHA256 | `7e2625e2873f62498455b9260d097dcd9af09165de84c6227a7ea8d703ff9a8b` |
| Runtime package SHA256 | `c59c6c79327f39a8a822eeef19dea6d0be0c7a419bb0d628ff08f6bf2d425cb1` |
| Supervisor PID / starttime | `1414228` / `180264772` |
| Runner PID / starttime | `1414534` / `180268327` |
| Preceding final result SHA256 | `5354295575d755d0e8f546737fb4fcda2c5c01bc6415edfdfc8b477dbe1f99ce` |

VM directory:
`/srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-rdssp-01`.
It has its own runtime, source export, fresh writable disk, FIFO and
capture directory. The old capture and fingerprint runs remain untouched.
The exact 349-file source export is checked before/after build and again on
the VM. The unchanged libvirglrenderer, libslirp, libzstd and Mesa dependency
closure are pinned by the plan. Host compilation passed with GCC 14.2.0;
the no-argument runtime load control returned expected usage exit 2.

The source contains the qualified RDSSPD/RDSSPQ disabled-CET no-operation,
the opt-in executable fingerprint, compressed-disk support and early release
of copied boot-input buffers. This plan selects a fresh RAW disk. The native
ARM64 compressed/COW hardware experiment has separate qualification.

## Unchanged guest and execution bounds

| Original input | SHA256 |
| --- | --- |
| Ubuntu kernel 6.8.0-151-generic | `fc6f2a37b8dafff46ac1ff66361503b1f6eeab0e2df680447299235b7d6453be` |
| Original initrd | `6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863` |
| Original 3 GiB ext4 rootfs and fresh initial copy | `32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202` |

Source disk inode 10297450 and new disk inode 11477076 are distinct. The
plan maker and supervisor independently verified the input digests. Source
identity and final source/mutable disk digests will be recorded at completion.
No kernel, initrd, loader, libc or package was edited for this run.

Execution remains reference mode, 1536 MiB guest RAM, host RNG/RTC and user
networking, with the original root UUID and `systemd.unit=graphical.target`.
The software renderer has one 1280x720 scanout and archives the first 120
frames. The fixed bounds are 8e9 guest instructions, 1.1m calls, 7200 seconds
plus 5 seconds termination grace, 6 GiB RLIMIT_AS, zero core size, nice +10,
and 256 MiB per log. Shell and systemd markers do not stop the run; no guest
commands are injected. Seed values and real guest registers stay redacted.
The fingerprint covers up to 15 executable RAM bytes, not a decoded length.

## Desktop input readiness

The read-only `debugfs` receipts under `rootfs-readiness/` inspect the exact
original image without mounting or changing it. The dpkg status contains
installed Plasma desktop/workspace, KWin Wayland, SDDM, Xorg, Mesa and systemd.
The default target points to `graphical.target`, the display manager is SDDM,
and the existing configuration selects user `p1` with
`Session=plasmawayland.desktop`. The corresponding session file exists.
This verifies the intended input, not a functioning graphical session.
The queried optional X11 window-manager package is absent; the prepared
session selects Wayland and does not rely on that package.

## Reproduce and continue

The build recipe, exact source manifest, preparation/launch scripts and fully
hashed plan are included. `prepare_only.py` created and validated the plan
without launching a guest. Once the preceding run ended, this guarded command
launched the supervisor (do not repeat it for the existing run):

```sh
python3 /srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-rdssp-01/launch_after_previous.py \
  --plan-sha256 172c7560aa9a2da4bd86dc4f5e5bf6bb56e5ca13e55baac0273059d57d29c934
```

Existing output paths are refused. To repeat the experiment, create another
owned directory with a fresh disk and regenerate/hash its exact plan; do not
reuse the listed run directory or mutable image. Record the preceding final
fingerprint attribution and the new process identity, then follow userspace,
graphical-target and actual frame progress. A software frame alone does not
establish KDE acceptance or Tegra acceleration.
