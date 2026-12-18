# VirtIO-input and Linux libevdev qualification, 2026-12-18

Source commit `e77e619b726cfacfe9f79edc7f17f85a681db9e6`, tree
`35a307cb3c8d70f884620f198708816b5f3de02e`, builds on common transport
`17bd457e4f3b3e551aa45a34fdacfdb94be5c4a2`. The portable endpoint uses
standard device ID 18 and event/status queues. The optional Linux adapter reuses
libevdev and borrows an already selected nonblocking descriptor.

## Confirmed checks

| Check | Result | Evidence |
| --- | --- | --- |
| Portable input configuration, scattered events, complete-report FIFO, feedback, reset and atomic descriptor failures | PASS on x86_64 and AArch64 | `host/virtio-input.log`, `arm64/virtio-input-test.stdout` |
| Existing common endpoint and MMIO block regressions | PASS | `host/virtio-mmio-endpoint.log`, `host/virtio-mmio.log` |
| libevdev capabilities, full state, multitouch recovery, lost key releases, backpressure and descriptor ownership | PASS on x86_64 and AArch64 | `host/evdev-input.log`, `arm64/evdev-input-test.stdout` |
| Portable core and Linux adapter with AddressSanitizer/UndefinedBehaviorSanitizer | PASS | `sanitizer/validation.json` and raw logs |
| Exact small source archive recreated from the pinned Git tree | SHA256 matches | `arm64/prepare_source.py`, `arm64/source-manifest.json` |

The host run used the existing system `libevdev.so.2.3.0` and an unmodified
header from the pinned upstream 1.13.7 archive. The system library version is
not inferred from its SONAME; its actual SHA256 is recorded. Host build/test
commands and raw output are in `host/validation.json`. That receipt was written
before committing the already finalized source; the enclosing source manifest
and tree pin identify the same code.

The AArch64 build compiled unmodified upstream libevdev 1.13.7 into a private
static library, with no system installation. Archive:
`https://www.freedesktop.org/software/libevdev/libevdev-1.13.7.tar.xz`, SHA256
`0caf824971108f15bb2ad356433bae198d7d3bf1e82d43f63626e069e060bfa6`.
Compiler: GCC 15.2.0, `/usr/bin/aarch64-linux-gnu-gcc`, SHA256
`50d0961827e521a7c06d7794d4b15282559a117d365a149aaca5726917ab1603`.
Both static test binaries executed with `qemu-aarch64 -cpu cortex-a57`; ELF
headers, commands, dependency hashes, times and original stdout/stderr are in
`arm64/result.json` and its adjacent logs.

| Static AArch64 binary | Bytes | SHA256 |
| --- | ---: | --- |
| `virtio-input` | 709104 | `47d466a6649d843f1919aab3f481856c9f40d466fe6c45c67d31c168b3a5e54c` |
| `evdev-input` | 784064 | `0d26622ca0ca0d1fd535a88a9b8b75fde49ac6d46229c5d32748023d8db38fbb` |

The sanitizer receipt explicitly sets `ASAN_OPTIONS=detect_leaks=0` because
LeakSanitizer cannot operate under this executor's ptrace setup. Address and
undefined-behavior checks remained enabled. These are not leak-check results.

## Reproduce the private AArch64 build

From a repository containing the pinned source tree, choose a new output
directory. Copy `arm64/build_input.py` into it, then run:

```sh
python3 docs/evidence/p1-virtio-input-20261218/arm64/prepare_source.py /your/new/output/source.tar.gz
python3 /your/new/output/build_input.py
```

The first script obtains each source blob from the pinned Git tree and verifies
its hash. It recreates the exact 17-file archive, 37330 bytes, SHA256
`b4a5cfe2a01cf38f10b8c1959f6aba8a7de79e9069a6f10b1143e76ef2f8223d`.
The build script verifies it, downloads and verifies the upstream library,
compiles in an isolated temporary directory and saves logs/binaries beside the
script. It requires the already available AArch64 cross compiler, make, Python
and qemu-aarch64. It does not install dependencies or alter another checkout.

## Scope and next gate

The adapter tests use real libevdev capability/state APIs with synthetic input
objects. Only descriptor initialization and event delivery are wrapped. Real
pipe descriptors check nonblocking mode and ownership. No physical input node,
uinput device, Switch UART or SD partition was opened by these tests.

The standard guest input driver, a physical button/touch event, compositor
coordinates and desktop interactivity have not been tested by this packet.
The next integration gate must connect this endpoint to the machine's assigned
MMIO/IRQ resources, run the unchanged guest VirtIO input driver and observe
actual host events. Existing native drivers remain the host device backend.
The supported report size, synchronization behavior and explicit unsupported
multitouch/snapshot limits are documented in `docs/virtio-input.md`.
