# USIR caller-owned storage and no-heap contract

This note records the ownership boundary implemented by `usir_program_init_borrowed`
and the `SKR_USIR_NO_HEAP` build profile. It is a review checklist, not a claim
that every downstream build configuration has been qualified.

## Ownership

- `usir_program_init` creates an empty, owning program. Its instruction and
  value-type buffers may grow through the normal allocator-backed path.
- `usir_program_init_borrowed` installs caller-provided instruction and
  value-type arrays and marks the program as caller-owned.
- A borrowed program must never resize either array. Capacity exhaustion is
  reported as `USIR_STATUS_OUT_OF_MEMORY`; the caller retains both allocations.
- `usir_program_reset` clears counts and status but preserves pointers,
  capacities, and the caller-ownership marker so the storage can be reused.
- `usir_program_free` clears the program object but does not release borrowed
  arrays. The caller remains responsible for their lifetime.

## No-heap profile

With `SKR_USIR_NO_HEAP`, allocator operations are compiled out. This profile
does not make an owning program capable of growing: callers that need bounded,
allocation-free construction must supply adequate storage through the borrowed
initializer.

The caller must keep both arrays alive and suitably aligned until all use of
the program has ended. The instruction and value-type ranges must be disjoint.
Capacity calculations must be representable in `size_t`; invalid pointers,
overlapping ranges, and arithmetic overflow must be rejected before the
destination program is modified.

## Required qualification

1. Build the USIR regression target with the ordinary allocator profile.
2. Build the same target with `SKR_USIR_NO_HEAP` enabled.
3. Exercise exact-capacity success and one-element-short failure.
4. Reset and reuse borrowed storage, then free the program and verify the
   caller-owned arrays remain writable.
5. Verify failed initialization leaves a pre-existing destination object
   unchanged.
6. Run ASan/UBSan where supported; separately test on the target toolchain.

A successful host test is not evidence of Switch qualification. Record compiler,
flags, target, and exact commit SHA with every acceptance result.
