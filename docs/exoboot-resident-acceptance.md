# Exoboot/Skrillex: resident-runtime acceptance boundary

This is a verification checklist, not a new ABI or a hardware authorization. It tracks #346 and keeps #208's existing V1 launcher trailer separate from a future resident-runtime handoff.

| Gate | Required observation | Current evidence |
| --- | --- | --- |
| V1 receiver and raw launcher packaging | Verify the exact candidate and run the checked-in host receiver and packaging tests. AArch64 user-mode execution checks the portable receiver, not board startup. | Host receiver, packer and AArch64 user-mode receiver passed at [4c0cd20](https://github.com/Garyu-tt/skrillex/actions/runs/47440495736/job/145416664121). This is the draft #208 head, not main or approval to adopt it; subsequent packer fixes have their own SHAs. |
| V1 producer/receiver integration | Record both checked-out commits; require the producer-to-receiver PASS. Record firmware build separately from runtime. | [Wire job](https://github.com/Garyu-tt/exoboot/actions/runs/47440951730/job/145418222165) passed Exoboot #3 preview `07a3fec6c6dd0804893e0d3ee191c808f8df9aa9` (PR head `8cdb10612f6b215bfb17ac4e019ed3464af29360`) with Skrillex #208 receiver `4c0cd20f48f18ae1f24ddd89e45b9fe82fcc8c51`. [Firmware/Nyx build](https://github.com/Garyu-tt/exoboot/actions/runs/47440951730/job/145418221824) also passed in that run. This does not cover a changed receiver, resident startup, or hardware. |
| Native bypass | With Skrillex absent or disabled, exercise the original boot and recovery paths and compare observable results to the pinned upstream baseline. | NOT RUN |
| Freestanding startup | Inspect linked dependencies, then verify the board reaches the selected resident entry point before OS handoff with the expected execution level and owned memory ranges. A host build or QEMU user-mode run cannot pass this gate. | NOT RUN |
| Handoff and recovery | Review the separately versioned resident handoff, ownership and failure contract; check the compatible profile and recovery path independently from the V1 trailer parser. | NOT RUN |
| Enhanced native Horizon | Confirm a native boot on a specifically identified revision and exercise each explicitly supported service separately. Native boot alone does not prove optional services or foreign app compatibility. | NOT RUN |
| Cross-ISA x86-64 Arch | Record an unmodified guest image, ordinary signed GRUB, kernel start and a userspace marker through Skrillex on the same run. A host-direct kernel replay or independent QEMU/OVMF boot does not count. | NOT RUN |

For any future PASS, record the exact source and artifact revisions, execution environment (host, emulator, or physical), raw evidence, and the observation that meets the gate. Keep a missing, ambiguous, or unperformed check as NOT RUN. Do not infer physical or resident readiness from receiver CI.
