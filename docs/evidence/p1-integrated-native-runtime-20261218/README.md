# Integrated native runtime validation, 2026-12-18

This combines the existing portable presenter, memory NOT correction, standard evdev/VirtIO input and optional native Zstd/ELF loader in one isolated runtime. Guest kernel, libc, Mesa, KDE and apps are not changed. The default runtime has no new native-output dependency.

The optional link-time host output factory selects an already implemented embedding backend. Its opaque arguments remain outside the portable CPU/device model. The owner initializes the display before VirGL and destroys it after VirGL and the borrowed provider. The Exoboot implementation is maintained in Exoboot.

Actual checks: default replay CLI PASS; explicit output CLI validation, refusal and cleanup PASS; optional Zstd/ELF loading and rejection PASS; standard evdev two-device replay/CLI checks PASS. All optional net/GPU/input/Zstd/output macros compile together with strict warnings. Independent source review found no blocking issues. These tests do not establish actual native output success, physical stock-kernel boot, guest hardware acceleration or KDE.

The first combined invocation mistakenly named `check-replay-input`, which is not a Make target; exit 2 is preserved. The corrected invocation uses the existing `check-input-evdev` and both requested gates pass. No implementation change was needed for that invocation error.

Integrated source origins: presenter a9993cf/f1d2d973; memory NOT 3064ba3; standard input e77e619 and runner 6589673; native Zstd/ELF 02e03f7. Local cherry commits are 5c7d1c4, 259c5f0, f9b82d5 and ced7dcf. Makefile and option-array conflicts were resolved by retaining each independent feature, followed by these integration gates.
