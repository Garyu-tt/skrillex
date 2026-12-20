# Optional aggregate GPU scatter list limit

Leave `SKR_VIRTIO_GPU_SG_LIMIT_BYTES` undefined for the standard profile.
To bound the backing entry arrays per endpoint, compile consistently with
`-DSKR_VIRTIO_GPU_SG_LIMIT_BYTES=33554432`. The setting is a positive byte
count that fits size_t and holds at least one entry. Leftover bytes smaller
than one entry cannot be used. No public configuration struct changes.
The cap works with or without diagnostics.

The host still permits 64 MiB backing per resource and 256 MiB in total.
Resource estimates, capsets, context count and renderer interfaces stay the
same. This profile **can reject a previously accepted fragmented request**.
It only limits the allocation payload of arrays of BackingEntry records.
Temporary wire copies, allocation overhead, renderer records, shadows, driver
memory and guest memory are separate. No startup or admission rule changes.

## Accounting and errors

The endpoint services one request at a time. Before allocating a structurally
valid attachment list, subtract its entry count from the cap in whole entries.
Then subtract each live resource's entry count, checking before every
subtraction. This includes the one pending request and all retained arrays.
There is no additional reservation or release counter. The calculation reads
at most one count per resource and does not rely on optional diagnostics.

An aggregate refusal consumes the chain once, echoes the guest fence if
requested and returns RESP_ERR_OUT_OF_MEMORY (0x1201). It does not allocate
the list, copy backing, call the renderer, wait on a fence or latch a failure.
An excessive per-resource entry count remains an invalid parameter (0x1205).
Unknown IDs, duplicate attachments, malformed headers, request size, count
and exact wire length are checked first. Range contents are checked after
the allocation gate. A list that exceeds the aggregate cap and contains
invalid addresses can therefore receive 0x1201 before address validation.

Validation failures and pre-dispatch allocation errors retain no list.
Successful detach and unref clear the owner record after finish. Backend
failure or timeout leaves the list charged until synchronous renderer reset.
The serialized, non-reentrant contract is essential. Any future concurrent
queue service requires a new reservation design.

On LP64 one entry takes 16 bytes. 32 MiB holds 2,097,152 entries. At one
4 KiB segment per entry, 256 MiB of backing requires 65,536 entries, or
1 MiB of metadata. This is a conditional calculation. No minimum segment
size beyond the existing nonzero check is enforced. The direct descriptor
count is separate from the number of records in a copied command.

The cap is not a request deadline. Existing pairwise overlap checks can
still dominate a highly fragmented request. The VirGL finish timer starts
after dispatch and cannot bound that validation work or a blocking host call.

## Statistics

With `SKR_DIAGNOSTIC_GPU_BACKING=1`, VirGL and `--runtime-stats`, the cap
selects `gpu-backing-stats version=2` in the same position as version 1.
After `reject-quarantine`, version 2 adds `reject-sg-limit` and
`sg-limit-bytes`, followed by `last-rejection` and the existing suffix.
The new rejection is disjoint from `reject-entry-limit` and `reject-sg-oom`.
The new last-rejection value is `sg-limit`. A refusal has no SG allocator
request and does not inflate the actual or attempted allocation peaks.
The declared attachment size can still contribute to max-attach-bytes.

The optional diagnostic snapshot gains the rejection bucket and configured
byte limit. The C accessor call is unchanged. The version 2 accessor uses
a distinct linker symbol to prevent mixing two snapshot sizes. With the cap
undefined the previous version 1 layout and record are preserved. The submit
record remains version 1 in both profiles.

## Test

Compile the self-contained fixture on LP64 from the repository root.
The test includes the real endpoint for failure injection. The 63-byte
configuration exercises three available entries and a partial remainder.
The 32 MiB configuration tests the boundary with synthetic owner counts
and small real attachment requests. It avoids allocating millions of records.

```sh
for bytes in 63 33554432
do
  cc -std=c11 -O2 -Wall -Wextra -Wpedantic -Werror -UNDEBUG -Iinclude \
    -DSKR_VIRTIO_GPU_SG_LIMIT_BYTES="$bytes" -DSKR_DIAGNOSTIC_GPU_BACKING=1 \
    -DSKR_DIAGNOSTIC_GPU_SUBMITS=1 tests/virtio_gpu_sg_quota_regression.c \
    source/virtio_mmio.c source/virtio_block.c source/virtio_split.c \
    source/machine.c -o virtio-gpu-sg-test && ./virtio-gpu-sg-test || exit 1
done
```

Omit both diagnostic flags to exercise enforcement independently.
