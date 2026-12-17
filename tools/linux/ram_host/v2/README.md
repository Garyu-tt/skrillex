# Opt-in bounded guest console for the RAM host

The host-image packager supports `--interactive-guest` and, with that option,
`--guest-layout legacy128|profile16`. The v2 default is `legacy128` (128 MiB).
The other layout retains profile16 with 1,536 MiB. Layout selection without the
opt-in flag is rejected before creating the output directory.

```sh
python3 -B tools/linux/make_ram_host_initramfs.py \
  --busybox /inputs/static-aarch64-busybox \
  --replay /inputs/ld16-fixed-replay \
  --guest-kernel /inputs/bzImage \
  --guest-initramfs /inputs/initramfs-shell.cpio.gz \
  --firmware-dir /inputs/recovered-xusb-firmware \
  --interactive-guest --guest-layout legacy128 \
  /existing-parent/new-ram-host-v2
```

This command packages supplied files; it executes no input and performs no
device operation. Firmware pins and ELF, bzImage, cpio and size checks still
apply. Supply a BusyBox with the applets listed in the resulting manifest;
the generator does not claim to verify a supplied ARM executable's applets.

Without `--interactive-guest`, the v1 archive payload, included scripts and
default behavior are unchanged for identical inputs. The manifest records
the actual new generator SHA256; that provenance field is not frozen to an
older revision. The additional console files and applets occur only in v2.

## Runtime contract

The existing host `/init` verifies input hashes and invokes one automatic
sample. V2 keeps immutable limits: 600 seconds to TERM, five seconds to KILL,
3,200,000,000 retired instructions, 440,000 calls, and native execution. There
are no guest disks or new disk mounts. The command line enables the serial
console, selects `rdinit=/init`, and retains the documented minimal-kernel
diagnostic options. A layout choice is not proof of kernel or CPU compatibility.

The exclusive `/run/p0/guest-v2` directory guards against a second launch or
reuse of queued input. The parent holds the guest FIFO open with a keeper;
the runner closes that extra descriptor and reads the FIFO through stdin.
Closing or reconnecting a console therefore neither injects EOF into a live
guest nor creates another guest run. The parent closes the keeper after the
child exits and publishes the raw status with an atomic rename.

| Record in `/run/p0/guest-v2` | Meaning |
|---|---|
| `command.txt` | Exact quoted runner command, including bounds and layout |
| `runner-pid`, `runner-state` | Host process PID and Linux `/proc` start time |
| `start`, `end` | Captured host uptime before/after the child |
| `raw-status` | Actual returned process status; no GNU-timeout code assumption |
| `serial.log` | Guest stdout only |
| `runner.log` | Runner stderr only |
| `input` | FIFO for bounded guest input delivery |

From the actual `HOST-ARM64-p0#` prompt, run `/p0/guest-console.sh`. It prints
guest stdout and accepts lines of at most 512 bytes. Host terminal echo is
disabled while attached. Host-originated notices are explicitly labelled
`[HOST ARM64]` on stderr. A successful send is not a guest acknowledgement;
only an observed guest response can establish that a command was handled.

Type `~.` on a line by itself, or send EOF, to return to the host shell. No
guest kill, restart or extension of its budgets occurs. Pending or partly
typed guest input is discarded under a separate bounded cleanup before the
saved terminal settings are restored. The tested detach/exit paths remove
queued bytes; terminal setup/discard can still fail, and new input after the
drain is outside an atomic guarantee. The console never evaluates input.
The restore is attempted even if the terminal setup or discard fails. Each
cleanup timeout includes its one-second kill grace; inherited ignored TERM
can require that KILL to enforce the bound.

The sender checks the process PID plus start time before and after opening
the FIFO. Final status or a dead/zombie/reused PID refuses input. Each send
has a two-second TERM timeout and one-second kill grace; a full input pipe
cannot hang the console indefinitely. If exit races with a write, delivery
is reported as uncertain, and the once-only run prevents a later consumer.

Guest exit wakes an idle console read after the final stdout bytes have been
drained. The raw status and applicable budgets are reported before returning
to the host. A later attachment to a stopped sample displays saved stdout and
refuses input. No host prompt, echoed input, FIFO setup or process exit is
treated as proof of guest `/init` or an interactive guest shell.

## Focused validation

```sh
python3 -B tests/test_ram_host_console_initramfs.py -v
```

Packaging tests cover v1 payload preservation, both v2 layouts, deterministic
outputs, rejection before output creation and unchanged qualification flags.
Native Linux transport tests run the actual script logic in temporary paths
with an explicit fake process. They cover process identity refusal, bounded
full FIFO, real argument/receipt capture, once-only launch, separated streams,
echo restoration, escape/EOF, concurrent attachment refusal and final output
on asynchronous exit. They also verify that pasted or partially typed guest
input is absent when control returns to a host reader.

Set `P0_TEST_BUSYBOX` to an existing native BusyBox to test its shell and
timeout directly. Otherwise the tests use a native POSIX utility dispatcher.
These are transport tests, not ARM code execution, emulated Linux boot or
physical Switch evidence. The preserved initial fixture portability failure,
its narrow correction and native BusyBox results are in
[ram-host-console-v2 evidence](../../../../docs/evidence/p0-physical-linux-shell-20261217/ram-host-console-v2/).
