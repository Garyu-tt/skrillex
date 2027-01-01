# Rubrica shader optimization: evidence and acceptance plan

## Status

Research plan for issue #1809. This document does not claim an implemented optimizer, a neural compression win, or a performance result on Tegra X1.

## Baseline before optimization

Every candidate must be compared with the unmodified shader/pipeline on the same physical device, software image, driver, power profile, scene, and capture method. Record:

- source and compiled shader hashes;
- GPU and driver identifiers, API/ABI, compiler version, and pipeline layout;
- warm-up policy and cold/warm cache state;
- GPU timestamp duration, frame time, FPS and 1% low;
- peak and steady-state memory, bandwidth where measurable, and power/thermal state;
- output image captures and a deterministic workload identifier.

Do not compare measurements from different thermal or clock conditions as if they were paired runs.

## Candidate pipeline

1. Capture a representative shader and workload from an authorized test application.
2. Normalize and validate the input IR; reject unsupported extensions or undefined behavior.
3. Generate one candidate transformation at a time, preserving an immutable original.
4. Compile with the target toolchain and record all compiler diagnostics.
5. Run differential validation against the original on deterministic inputs.
6. Run image and numerical comparisons with explicit per-workload tolerances.
7. Measure cold and warm execution on physical Switch hardware.
8. Retain a candidate only when the improvement is repeatable and no correctness, memory, power, or stability gate regresses.

Offline search or neural-assisted candidate generation must not become runtime neural inference on Switch. A generated candidate is untrusted until compiled and differentially validated.

## Semantic gates

Reject a candidate if it changes any required:

- descriptor, binding, or resource access;
- synchronization, barriers, atomics, or memory ordering;
- derivatives, implicit LOD, interpolation, or control-flow convergence;
- NaN/Inf, signed-zero, denormal, or precision behavior outside the declared tolerance;
- shader stage interface or pipeline compatibility.

Exact mode must preserve the original contract. Balanced/Fast modes require explicit opt-in and workload-specific tolerances. Never silently select a relaxed variant for a workload that requires exact behavior.

## Cache and provenance

A persisted variant key must bind the original shader hash, normalized IR hash, transformation identifier/version, compiler/toolchain version, GPU/driver identity, relevant feature bits, pipeline layout, and declared quality mode. Validate metadata before reuse. On mismatch, corruption, or missing provenance, discard the variant and use the original shader.

## Physical acceptance

For each candidate, perform paired cold and warm runs with repeated samples. Report median and tail behavior, not only the best run. Record GPU time separately from CPU submission and total frame time. Include image comparison artifacts and raw machine-readable measurements.

A candidate is accepted only if:
- semantic and image checks pass;
- performance improvement exceeds measurement noise across repeated paired runs;
- RAM/bandwidth/power remain within declared budgets;
- no thermal instability or device reset occurs;
- fallback to the original pipeline is demonstrated.

## Neural texture reconstruction

Evaluate against native BC/ASTC, conventional compression, and mip streaming. Include decoder cost, tile misses, cache pressure, bandwidth, image error, and power. Tegra X1/Maxwell has no tensor-core assumption to rely on; neural reconstruction must demonstrate an end-to-end win on the actual target.

## Required report

Publish workload and device provenance, candidate hashes, toolchain, raw samples, summary statistics, visual error metrics, rejected candidates, and the exact fallback path. If physical measurements are unavailable, label the result as compile-time or host-only evidence and do not claim a Switch performance gain.
