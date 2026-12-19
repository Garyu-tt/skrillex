# G03 verification cost and remaining limits

## Physical samples

The original BusyBox readiness check on Ubuntu kernel 6.8.0-151-generic
checks /init, /bin/busybox and two VirtIO modules. In the archived G03
observer records, /init first reports success at 055 and the final module
at 059. The three files **after** /init total 1,045,994 bytes in the
sealed cpio.

| Observation | UTC on 2026-12-19 | Retired | Newly visible checks |
|---|---|---:|---|
| 054 | 22:30:14 | 2,267,106,220 | None |
| 055 | 22:31:14 | 2,299,144,196 | /init |
| 058 | 22:34:14 | 2,403,281,720 | /bin/busybox and virtio_dma_buf.ko |
| 059 | 22:35:14 | 2,439,322,500 | virtio-gpu.ko |

Using 055 to 058 as an inner interval and 054 to 059 as an outer interval
gives approximately **104–173 million guest instructions per MiB** of
observed work around verification. The midpoint is 139 million. This
includes the entire guest, kernel activity and time spent on adjacent
steps. Snapshots are non-atomic and retired progress updates only every
roughly four million instructions. These figures are planning estimates.
The intervals are neither precise file boundaries nor confidence limits.

## Independent AMD64 control

On WSL2 kernel 6.18.33.2-microsoft-standard-WSL2, the original musl
loader ran the exact guest BusyBox sha256sum on zero-filled inputs
and six extracted Ubuntu ELFs. The PMU measured only the new child
from exec through exit with kernel and hypervisor excluded. Counts
require uninterrupted event scheduling and correct file digests.
All inputs and medians are recorded in `busybox_cost.json`.

Two independent runs gave marginal costs of 72,239,218–72,239,219
user instructions/MiB. Hashing Xorg alone took 174,861,562 instructions
in the recorded median. Across 3,000,920 bytes of Xorg, modesetting,
glamor, xauth, xdpyinfo and xmessage, the summed medians were 207,819,161
and 207,819,164. An independent rerun from the checkout gave 207,822,063.
Kernel work, scripts and execution of Xorg are excluded.
The command invokes the loader directly in this control. Loader and
filesystem details differ from the physical guest.

## Budget implications

The resumed readiness suffix verifies these six ELFs. The original
Xorg helper repeats all six checks on `start` and `clients`. Three passes
therefore involve about 623 million AMD64 user instructions in the WSL
control. Scaling the much coarser G03 intervals suggests around
0.90–1.48 billion guest instructions around the verification work, with
a 1.19 billion midpoint. The disk-backed files may cost more than the
RAM-backed fixture. These estimates do not include all other work.

For comparison, 252,313,333 further instructions elapsed between 059
and the first readiness-begin marker at 068. The helper also repeatedly
launches applets to check required commands, mounts, processes and the
display. Its 15 pairs of applet checks run for each of `start`, `_server`,
`clients` and `_message`. The control flow still needs successful
Xorg help, VT and authenticated server readiness, real xdpyinfo,
xmessage, a resource frame and physical confirmation.

At 082 (22:58:14 UTC), 4,899,889,929 retirements and 713,693 calls
remained. The launcher additionally sets a 14,400-second wall timeout
near 01:35:29 UTC on 2026-12-20. The 079–082 observed rate of
467,156 instructions/s, if sustained, would bring the wall timeout
before the instruction cap. This rate changes with the workload.

The selected CLI limits equal both extended maxima in
`tools/linux/replay_budget.h`. In Native11 at `eb8e343`,
`tools/linux/replay_system.c` copies the limits into local constants
before its execution loop. It ends the native session after this loop.
`tools/linux/replay.c` accepts no live extension or restored machine
state. The existing controls provide no supported continuation beyond
these bounds in the same guest.

## Reproduction

Run in this directory with Linux x86-64, Python 3 and user-mode PMU
access. No system configuration changes are required or attempted.
`OFFLINE` holds the verified cpio's bin/busybox and
lib/ld-musl-x86_64.so.1 under their basenames.

```sh
nice -n 10 python3 -B busybox_cost.py "$OFFLINE" "$P0/p1-g02-prep-2645-01/original-xorg-attribution-01"
python3 -B g03_cost_windows.py "$P0" | cmp - g03_cost_windows.json
```

The PMU output varies slightly. The second probe reads only selected
historical files and checks physical identity and marker progression.
