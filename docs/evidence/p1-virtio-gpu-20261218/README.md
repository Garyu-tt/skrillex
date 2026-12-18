# Virtio-gpu transport validation

This packet qualifies the new standard GPU endpoint, its upstream renderer
adapter and the test harness. It does **not** contain a physical execution or
an execution by a guest distribution kernel/Mesa. The host render controls use
llvmpipe with an explicit software-test flag. Their final records always set
hardware_candidate=false, guest_os=false and presentation=false.

`validation.json` identifies the final source and binary hashes. The earlier
`initial-validation.json` and initial logs remain unchanged. After the ARM
cross compiler rejected a discarded signal-handler `write()` result, the final
source retained that result and both renderer controls were rebuilt and rerun.
The final execution records are `final-commands.json`, `gles-final.stdout`,
`gl-final.stdout` and `software-rejected-final.stdout`. The renderer input,
capset and raw RGBA artifacts live in the corresponding final-artifacts folders.

The normal contract regression covers ordinary and malformed requests, backing
validation, query publication, fences, failure quarantine and lifetime/reset.
`sanitizer.json` and its logs record ASan/UBSan for that unchanged core/test
closure. LSan was explicitly disabled because of the already established
executor ptrace limitation; no leak-check claim is made.

`arm64-manifest.json` is byte-identical to the private bundle manifest and lists
the source hashes, actual compile/link/QEMU commands and input runtime manifests.
All its source hashes were independently compared with this worktree before
commit. `arm64-bundle-receipt.json` identifies the additive package on the laptop.
The ARM contract executes under QEMU Cortex-A57. The dynamic ARM executable's
loader startup is checked by deliberately passing an invalid option, expecting
exit 2; no GPU availability is inferred from that test.

Both final renderer paths complete 29 GPU control commands and 25 real renderer
fences. Each checks capsets against the upstream renderer, four full 64×64 RGBA
readbacks, 64-bit guest fence identity and a partial 2D upload with nontrivial
row stride. Each copies 279,168 backing bytes in each direction and balances
five created/destroyed native contexts. These are correctness checks, not FPS,
latency or memory-use benchmarks.

The protocol, host integration and limitations are documented in
[virtio-gpu.md](../../virtio-gpu.md).

Raw `readelf -h` output retains the tool's trailing space on its ELF magic line.
It is intentionally not normalized: its hash must match the captured ARM build
record. The source/document whitespace check excludes only that raw output file.
