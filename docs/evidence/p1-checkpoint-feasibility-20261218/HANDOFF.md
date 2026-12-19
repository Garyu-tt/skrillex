# Persistent guest checkpoint feasibility

## Conclusion

**Not currently available as a validated replay feature.** This bounded source-only audit examined integration `759b8317eb3dcc845eb45fab706a96aee5e33773`. It did not checkpoint S33, change the runner, or launch anything.

`skr_x64_run_system` accepts caller-owned `SkrX64SystemState` and can continue a stopped CPU in the same process. The public state preserves interrupt shadow, HLT, descriptor/control registers, pending-PF bookkeeping, x87 and the selected XMM profile. That useful restart contract is not a serialized whole-machine checkpoint.

`replay_execute` instead constructs a fresh local CPU state, replay clock, idle/accounting state and native cache session. Its `ReplayExecution` is an output report; there is no state import argument or replay save/load CLI. The LD16 mailbox “snapshot” contains report/telemetry, not all RAM and device state. Existing COW map “snapshots” cover disk metadata only.

A historical trusted pre-exec checkpoint witness is documented in `docs/B130-TAKEOVER-20261217.md` and `docs/physical-linux-shell.md` as `aa5d3d7`; that commit is not in this local object store. The documentation explicitly distinguishes it from a cold boot. It does not establish a current stock-desktop VM restore facility.

## Minimum state and actual barriers

| Area | Required state / missing contract |
| --- | --- |
| CPU and RAM | All mapped guest RAM plus GPA/size/permission layout; complete architectural state, HLT/shadow, pending exception bookkeeping, x87/XMM/MXCSR and active controls. Raw structure dumps are not a stable format: host pointers, padding and compile-time profiles vary. Pin source/profile/input hashes and define a versioned encoding. |
| Time and interrupts | PIC IRR/ISR/IMR, priority/init state, ELCR/levels; LAPIC; all PIT count/latch/mode phases; RTC CMOS/phase; UART FIFO/IRQ/timeout state; TSC and LD16 clock remainder. The latter is currently local to the execution loop. Optional host-monotonic mode would require an explicit re-anchoring policy; wall downtime must not accidentally become device elapsed time. |
| Virtio | Every transport's negotiated features/status/selectors/config generation/interrupt bits, queue layout/ready/completed cursor, plus descriptor/avail/used bytes in RAM. Rebinding must preserve these values: ordinary queue initialization resets the used header. Stop at a completed serialized CPU/service boundary, with no borrowed descriptor pointers or running callback. |
| Block/COW | Same immutable base identity and a dedicated consistent COW version. Flush publishes the dirty map into the next generation; a file copy alone can miss current in-memory dirty mapping. Pair that durable generation with the exact RAM/device point. Existing flush/reopen is a useful component, not a CPU/disk checkpoint transaction. Never resume both branches against one writable COW. |
| RNG | The host source supplies one boot-time SETUP_RNG_SEED record and erases private scratch. It is not a persistent external PRNG device. Preserve the boot record and subsequent guest RNG state through RAM; do not rerun seed installation or regenerate entropy on restore. |
| GPU | Even before the first resource, preserve transport/capset/display/config/IRQ state and verify zero contexts/resources/backing. There is no core or renderer export/import API. After resource creation, private allocations, backing shadows, scanout/cursor state and backend contexts make a general restore materially larger; synchronous finish helps quiescence but does not serialize a renderer. |
| Host adapters | Rebind callbacks, RAM pointers, descriptors and output sinks. Attached libevdev/libslirp have external state without a whole-VM restore contract. Regenerate native translations rather than restoring host code/pointers. Preserve or explicitly rebase execution quotas/statistics without creating retirements. |

The single serialized CPU/service path and synchronous virtio callbacks provide a possible future quiescent boundary. They do not supply versioned serialization, atomic RAM/COW capture, restore validation, or end-to-end equivalence tests. Adding those is a separate feature, not a safe switch in the present S33 binary. A restored run would remain diagnostic and would not qualify power-off/cold boot.

## Existing fast path for the next failure

Use the current fault fingerprint to pin original guest bytes and reconstruct only their required register/memory inputs in a bounded guest regression. The existing example is:

- `tests/x64_stock_cpu_init_regression.c`
- `tests/fixtures/p1_ubuntu_cpu_init.h`
- `tools/build/stock_cpu_init.mk`
- `docs/evidence/p1-stock-loader-cpu-init-20261218/`

That regression executes original loader dispatch/raw/active/ISA code, verifies pinned spans and runs reference/native forms. It is a proven pattern for a precise later opcode or short function failure; it does not reproduce arbitrary prior userspace or device history. `tools/linux/replay_code_fingerprint.h` and `replay_fault_report.h` already produce bounded original-code/fault context for choosing such a fixture.

No new implementation or qualification tests were run for this audit. Source identities and inspected anchors are in `source-audit.json`.
