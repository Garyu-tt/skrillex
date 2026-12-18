# Hosted AMD64-v1 diagnostic probe: real init, libc ISA refusal

One bounded hosted full-guest run used frozen local `ac46e6b` / published
`07c39e2`, tree `c7458150e32ff8eb13bd6b9efa51e1c64331ceb2`. It was not
restarted when the later CPU and performance changes arrived. This explicitly
experimental CPUID profile is fault-finding evidence, not release acceptance.

At 2026-12-18T20:50:35Z the supervisor observed the unchanged kernel's
`Run /init as init process`. Serial then records the original libc refusing
`CPU ISA level is lower than required` and PID 1 exiting 127, causing the
kernel panic `Attempted to kill init! exitcode=0x00007f00`. The owned process
group was stopped at 20:50:37Z, elapsed 2488.90 seconds, and all final source
disk/base identity and SHA256 checks passed. The last periodic runner sample
was 2,139,100,453 retired instructions / 265,841 calls; this is not an exact
terminal instruction count. There was no guest scanout frame or KDE result.

## Checked cause boundaries

The compiled runner is SHA256
`5ec0fb3f0b2aaba7787b945becf3981f2ceb226f1fd50756104102b3fa782228`.
Its actual `skr_x64_cpuid` machine code returns leaf 1 EDX `0x0780a171`,
including FPU, CX8, CMOV, MMX, FXSR, SSE and SSE2. The build receipt confirms
all five required diagnostic macros and both numerical libraries. The CPUID
source blob is identical in `ac46e6b`, physical source `202587a` / `9ace70f`,
and integration `5717d38`: `39e5ef262f44ef8238ca4bccda2d0f530a1aa200`.

A fresh read-only ELF-note/hash check found identical libc and loader bytes
in the preserved original initrd extraction and rootfs audit. Libc requires
`GNU_PROPERTY_X86_ISA_1_NEEDED = 1`, baseline only. The loader's separate
`GNU_PROPERTY_X86_FEATURE_1_AND = 3` denotes CET compatibility and is not an
ISA-v2/v3 requirement. Exact file hashes and properties are in `summary.json`.
The existing original classifier fixture initializes usable features from
raw CPUID; it does not execute the loader's complete CPU-feature initialization.
The vendor/usable-feature path is the unresolved next diagnosis, owned by root.
No guest library, source CPUID policy, or active physical run was changed here.

## Preserved evidence and ownership

Full logs, finalized result, pinned inputs/plan and new COW remain on Yoda Linux:
`/srv/mirbi/memory/projects/p1-proshka-20261218/stock-amd64v1-ac46e6b-01`.
Use `run-01/result.json`, `serial.log`, `runner.log`, and
`diagnosis-01/actual-elf-notes.json`; hashes of the final result/logs are in
`summary.json`. The supervisor's input locks were advisory; final identity
and hashes provide preservation evidence. No guest commands were sent.

Preparation scripts, build logs, frozen source package and binary remain at
`/workspace/scratch/2c4a84bc3181/hosted-ac46e6b-01`. This hosted lane has no
remaining live runner. Physical S32 belongs to root; do not act on it here.
