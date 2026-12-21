# Optional completed VirtIO GPU submissions

This diagnostic is for a future build. Native11 and the ongoing G03 run have
no such counters. The existing `SkrVirtioGpuStats` aggregates commands and
fence waits across operations. The VirGL close record also includes host
contexts, fences and transfer bytes. Neither counts successful guest
`VIRTIO_GPU_CMD_SUBMIT_3D` payloads separately.

## Enabling and reading

Leave `SKR_DIAGNOSTIC_GPU_SUBMITS` undefined for the ordinary build. For a
diagnostic build define it consistently for the endpoint and the reader. Use
a distinct build directory so object files with different flags cannot mix.
There is no new guest feature, command or CLI option.

With the existing VirGL replay path attached and `--runtime-stats` enabled,
the serialized host statistics callback adds a `gpu-submit-stats version=1`
line at existing progress and final boundaries. It follows the original
runtime line and any fixed-cache line. No additional clock, GPU API or
per-command log operation is used. Without an attached GPU there is no line.
The host API `skr_virtio_gpu_submit_stats` copies a snapshot while the
device is live. It returns zero on invalid arguments or an absent device.

| Field | Meaning |
|---|---|
| final, retired, calls | Join keys from the adjacent runtime sample. The calls field counts CPU run calls. |
| completed | Successful SUBMIT_3D requests, including successful zero-byte payloads |
| nonempty | Subset of completed requests with at least one command word |
| payload-bytes | Sum of submitted command bytes, excluding the 32-byte request prefix and unrelated resource transfers |
| resets | Cumulative device reset callbacks, including negotiation resets. Totals survive transport resets. |
| overflow | Sticky flag. Each counter saturates independently at UINT64_MAX. Discard overflowed samples. |

The endpoint records success only after request validation, backing checks,
backend submission and successful `finish` with result publication. The real
VirGL adapter wraps `virgl_renderer_submit_cmd` and waits for a renderer
fence. Backend rejection, finish timeout and quarantine do not increment the
submission counters. This measures completed requests, not all backend calls.

Compare two ordered, non-overflowed snapshots from the same verified runner,
boot and device instance. Require unchanged resets, no relevant backend error,
monotonic totals, a positive nonempty delta and a positive payload delta. The
byte delta must be a multiple of four and at least four times the nonempty
delta. A change establishes completed guest command streams during that
interval. Resource uploads, cursor moves and mere presentation cannot produce
that change.

**Attribution remains limited to the device and interval.** A stream can
contain state changes only. Contexts and applications can share the interval.
The record cannot identify KWin, an app, a draw, a particular frame or the
physical processor. A software backend could also produce it. Pair the
measurement with actual guest KWin and application renderer strings, render
node and session identity, a nonsoftware host VirGL renderer, and correlated
capture and independent panel evidence. No command payload or process name
is logged.

## Standalone host check

From a checkout with the diagnostic applied, a fresh local test directory
can be selected with the existing target.

```sh
out=$(mktemp -d)
make BUILD_DIR="$out" CPPFLAGS='-Iinclude -DSKR_DIAGNOSTIC_GPU_SUBMITS' "$out/virtio-gpu"
"$out/virtio-gpu"
```

The focused regression uses the existing serialized MMIO and split-ring
fixture with a contract double. It exercises empty and multiword payloads,
fenced requests, malformed lengths, missing contexts, disabled features,
submission rejection, finish timeout, quarantine, reset, two independent
devices and cleanup. The candidate was tested on x86-64 Ubuntu with GCC
15.2.0 at -O2 and with AddressSanitizer and UndefinedBehaviorSanitizer.
The default endpoint object matched the unmodified object byte-for-byte.
The default replay preprocessed source matched with VirGL off, on and on
with fixed-cache diagnostics. Enabled variants passed syntax checks. The
statistics callback alone was exercised with a synthetic saturation fixture.
No runtime, renderer or guest was built or launched by these checks.
