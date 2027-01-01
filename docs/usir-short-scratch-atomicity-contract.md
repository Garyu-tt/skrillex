# USIR short-scratch execution atomicity contract

This document specifies the observable contract when
`usir_execute_with_scratch` is given less scratch capacity than the program
requires. It complements the regression fixture in `tests/usir_regression.c`.

## Rejection requirements

When preflight determines that the supplied scratch capacity is insufficient,
execution must return `USIR_STATUS_OUT_OF_MEMORY` before mutating caller-owned
machine state.

The rejection path must preserve:

- all architectural registers;
- flags and the defined-flags mask;
- memory pointer, size and base;
- memory bytes;
- next program counter;
- exception and exited state;
- caller-provided return-value storage.

No partially executed instruction may be observable.

## Recovery requirement

The same valid program and machine must remain usable after a short-scratch
rejection. A subsequent call with sufficient scratch capacity must execute
successfully and publish the expected return value.

## Acceptance matrix

| Case | Required assertion |
| --- | --- |
| Capacity below required | Return OUT_OF_MEMORY |
| Register and flag sentinels | Unchanged after rejection |
| Memory metadata and bytes | Unchanged after rejection |
| PC, exception and exited sentinels | Unchanged after rejection |
| Return-value sentinel | Unchanged after rejection |
| Retry with sufficient capacity | Succeeds and publishes expected result |

## Test discipline

Use nonzero sentinels for every machine field so accidental writes are visible.
Check the entire memory fixture, not only the address expected to be touched.
Keep the rejection and successful retry on the same machine object to prove
recovery rather than merely proving that a fresh machine can execute.

The test establishes the public API's preflight behavior for this case. It does
not by itself prove atomicity for faults that occur after execution has begun,
nor does it establish thread safety or concurrent execution guarantees.
