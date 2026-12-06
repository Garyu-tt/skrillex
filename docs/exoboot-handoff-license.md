# Exoboot handoff licensing
At the project owner's direction (2026-12-06), the five original handoff
receiver/packaging implementation and regression files introduced in
4c0cd20f48f18ae1f24ddd89e45b9fe82fcc8c51 are offered under GPL-2.0-or-later.
Their pre-transition blobs were verified identical to the original
addition; no third-party notices or copied implementation were found
in these five files. Existing GPLv3-or-later grants remain valid.

Scope: include/skrillex/exoboot_handoff.h, source/exoboot_handoff.c,
tests/exoboot_handoff_regression.c, tests/exoboot_pack_regression.py,
tools/exoboot/pack_launcher.py. No other code is relicensed by this
change; the CPU engine and third-party dependencies still require
separate review. Retain the repository GPLv3 text and this GPLv2 text.
This is not blanket clearance of the runtime or a combined release.
