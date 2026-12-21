# Optional VirtIO GPU backing counters

Leave `SKR_DIAGNOSTIC_GPU_BACKING` undefined for the ordinary build.
For a diagnostic build, add `-DSKR_DIAGNOSTIC_GPU_BACKING=1` consistently to
the endpoint, runner and test compilation flags. With VirGL support, a GPU
attached and `--runtime-stats`, each statistics sample includes a separate
`gpu-backing-stats version=1` line. The submit counters have their own
independent switch and unchanged format. No guest change is needed.

The accessor `skr_virtio_gpu_backing_stats` borrows the same serialized host path
as the existing submit snapshot. It needs a live endpoint and a caller-owned
output struct. No background sampler, additional allocation or clock read is
required. Extra input length reads and output can affect timing.

| Field | Meaning |
|---|---|
| `shadow-bytes`, `sg-bytes`, `total-bytes` | Currently allocated shadow payload, scatter list arrays including ABI padding, and their sum. |
| `peak-shadow-bytes`, `peak-sg-bytes`, `peak-total-bytes` | Lifetime maxima of the three gauges. The total is sampled at each allocation and release. Separate peaks can occur at different times. |
| `peak-requested-bytes` | Maximum live sum plus one pending SG or shadow allocator request, even if it failed. A quota refusal does not issue the shadow allocation. |
| `max-control-bytes` | Largest control input length after transport checks, including command-limit rejections. |
| `max-attach-bytes` | Largest sum of declared range lengths from a copied, exact-size list within the entry limit. This includes invalid ranges or a quota failure. Missing input buffers and truncated or oversized lists are excluded. |
| `max-shadow-request`, `max-sg-request` | Largest individual allocator request for each class, in bytes. |
| `attempts`, `completed`, `reject-*` | ATTACH_BACKING control requests with a readable header and valid response capacity. Each is counted once at completion. Even an early response allocation failure has a bucket. |
| `last-rejection` | Last failed attachment's bucket, including subsequent requests rejected during quarantine. Success and reset preserve this history. |
| `quarantined`, `backend-error` | Current endpoint latch and current backend result code for any command. Both clear on reset. |
| `resets`, `overflow` | Reset count includes transport resets during setup. Treat affected totals as unreliable if the sticky overflow or accounting inconsistency flag is set. |

The buckets distinguish an invalid request, command size, request buffer
allocation, entry count, per-resource and aggregate quotas, SG and shadow
allocation, backend attach, finish, and quarantine. Requests outside the
attachment path do not contribute to these rejection counters. A failing
detach or unref leaves the backing charged and can latch quarantine.

Successful pending allocations count while validation or dispatch is in
progress. They leave the gauges when freed. Backing retained on a failed
renderer operation stays charged until the synchronous backend reset has
returned. Lifetime peaks and counts survive reset. Final runtime statistics
precede cleanup. No guest addresses or content are logged.

These are requested allocation payloads. RSS, allocator overhead, guest
memory, request and response buffers, driver resources, renderer allocations
and JIT memory are outside the three byte gauges. The default 64 MiB per
resource and 256 MiB aggregate backing quotas are unchanged.

## Contract test

Run from the repository root with a local C compiler. The test includes the
endpoint once for allocator fault injection and checked-counter boundary
tests. It reuses the ordinary in-memory transport contract suite.

```sh
cc -std=c11 -O2 -Wall -Wextra -Werror -Wpedantic -UNDEBUG \
  -DSKR_DIAGNOSTIC_GPU_BACKING=1 -Iinclude \
  tests/virtio_gpu_backing_regression.c source/virtio_mmio.c \
  source/virtio_block.c source/virtio_split.c source/machine.c \
  -o virtio-gpu-backing-test
./virtio-gpu-backing-test
```

The same test accepts `-DSKR_DIAGNOSTIC_GPU_SUBMITS=1` alongside the new flag.
The mock renderer makes no claim about physical GPU behavior or a guest boot.
