# USIR borrowed-buffer capacity and rollback contract

Status: host regression contract for the bounded x64 lifting path. This is not
evidence of allocator-failure coverage for owned/dynamic programs or of
hardware execution.

## Independent resources

A borrowed `UsirProgram` has two independently bounded resources:

- instruction storage, measured in `instruction_capacity`;
- SSA type/value storage, measured in `value_capacity`.

A test that constrains both capacities together cannot identify which resource
caused an allocation failure. Capacity tests must keep one resource comfortably
available while constraining the other.

## Failure contract

When lifting one guest instruction fails because either borrowed resource is
exhausted:

- the lift result reports `USIR_STATUS_OUT_OF_MEMORY`;
- no guest bytes are reported as consumed;
- no partial instruction count or memory-access descriptor is published;
- the borrowed program is reusable and returns to its pre-lift empty state;
- caller-owned instruction and type buffers remain caller-owned and are not
  freed by program teardown.

The test must inspect both the result object and the program object. Checking
only the returned status can miss a partial IR mutation; checking only the
program can miss an incorrectly published success-shaped result.

## Required capacity matrix

| Resource under test | Other resource | Boundary cases |
|---|---|---|
| Instruction storage | ample SSA type storage | zero, one, two, and exact required count |
| SSA type storage | ample instruction storage | zero, one, two, and exact required count |

For every failing boundary, assert status, bytes consumed, instruction count,
memory-access width, program status, instruction count, value count, and
successful teardown. Where the API permits zero-capacity borrowed storage,
assert that initialization succeeds and the first required emission fails
without mutation; otherwise document the explicit initialization rejection.

## Reuse and ownership follow-up

After an exhaustion failure, reuse the same borrowed program with a separate
fixture whose required capacity is within the available bounds. Verify that
the second lift succeeds and that no instruction/value from the failed attempt
is visible. Keep canary values around caller-owned buffers where the fixture
layout permits it.

Do not claim that a successful rollback test proves all USIR emitters are
transactional. Extend the matrix to each operation family that can allocate
multiple instructions or values before failing.
