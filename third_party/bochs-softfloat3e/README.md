# Pinned standalone arithmetic subset

This directory contains 42 **byte-preserved** files from
[Bochs commit `0fa85971024ed751d9660a3c9fdc56df07e6984b`](https://github.com/bochs-emu/Bochs/tree/0fa85971024ed751d9660a3c9fdc56df07e6984b/bochs/cpu/softfloat3e).
The upstream directory is Berkeley SoftFloat Release 3e with Bochs adaptations.
Only the selected f32/f64 arithmetic dependency closure is compiled here.
The upstream Makefile is provenance, not the build entry point.

`manifest.json` binds each path, exact URL, size, SHA-256 and Git blob hash.
Run `python3 tools/verify_softfloat_vendor.py` from the repository root to
verify the complete file inventory. No network download occurs at build time.
Do not silently edit or replace upstream files. A future upgrade must change
the pin, manifest and qualification together.

Each source retains its original copyright and license notice. The complete
BSD 3-clause terms are in [upstream/COPYING.txt](upstream/COPYING.txt); binary
redistributions must include those terms. The Skrillex wrapper and standalone
configuration are separate GPL-3.0-or-later files outside `upstream/`.

Bochs passes `softfloat_status_t` explicitly for these operations, including
rounding and exception state. That avoids importing the original library's
global/TLS control variables into a multi-vCPU runtime. The standalone config
uses integer primitives and needs no Bochs emulator configuration, C++ runtime,
allocation, thread-local storage or guest operating-system changes.

The qualified interface currently admits **masked** f32/f64 add, subtract,
multiply, divide and square root. This is an arithmetic foundation, not a
complete x86 FPU, SSE/SSE2 implementation or CPUID feature claim. See
[the integration and evidence note](../../docs/P1-SOFTFLOAT-FOUNDATION-20261218.md).
