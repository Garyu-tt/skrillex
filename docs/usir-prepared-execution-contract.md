# USIR prepared execution ownership and fault contract

This document describes the current portable prepared-execution API. It does not
claim thread-safe sharing of one prepared object or support for schema-only
opcodes.

## Ownership transition

A successful `usir_prepare_execution` transfers the program's owned instruction
and value-type buffers into a prepared object and leaves the source program
empty and initialized. The prepared object owns its execution workspace and
must be released with `usir_free_prepared`.

Preparation is all-or-nothing from the caller's perspective:

- validation or unsupported-opcode failure leaves the source program intact;
- allocation or size-overflow failure leaves the source program intact;
- on failure, the caller's prepared pointer and optional byte-count output are
  unchanged;
- on success, the source program has no buffers, no instructions, no values,
  and an OK status.

The caller must pass an empty prepared-pointer slot. A non-null existing
prepared pointer is not replaced or freed by a failed call.

## Execution and lifetime

A prepared object is reusable sequentially. The same object must not be
executed concurrently by multiple callers because its SSA workspace is owned
by that object. Callers that need concurrent execution must prepare independent
objects or use independent execution storage in a future API.

Every SSA use must be dominated by a result definition in the same invocation.
The executor relies on this property rather than clearing the full workspace
before every run. The validator is therefore part of the safety boundary; do
not execute a program whose validation has been bypassed or whose instruction
buffers were modified after preparation.

A runtime fault preserves architectural effects completed before the fault.
For example, a register write before a later memory fault remains visible.
The failing memory operation does not write outside the supplied memory
window. The return-value output is updated only by a RETURN instruction; a
fault before RETURN leaves the caller's prior output value unchanged.

## Acceptance matrix

| Case | Required result |
|---|---|
| Empty or malformed source program | Preparation fails; source and output parameters remain unchanged |
| Schema-only opcode | Preparation returns unsupported; source program remains available |
| Missing terminator | Preparation fails; existing instructions remain in source |
| Successful preparation | Buffers transfer once; source becomes empty; prepared object owns storage |
| Second preparation into occupied slot | Invalid-program result; existing prepared object and byte count remain unchanged |
| Sequential execution with different register inputs | Each invocation uses current machine inputs and produces its own result |
| Runtime memory fault after earlier register effects | Earlier effects remain; failing access has no out-of-range write |
| Runtime fault before RETURN | Caller-provided return value remains unchanged |
| Free null pointer | No effect |
| Free prepared object | Owned program buffers and workspace are released exactly once |

Tests should assert both status and ownership after every failed preparation.
For runtime faults, assert the machine state, memory bytes, exit/exception
fields, and return-value sentinel. Run the same deterministic fixture through
ordinary and prepared execution where both APIs support the same semantics.

## Scope boundary

The prepared object is single-caller-at-a-time. This contract does not imply
reentrancy, concurrent sharing, signal safety, persistent serialization, or
cross-process ownership. A future concurrent API needs explicit per-invocation
workspace and a separately tested lifetime protocol.
