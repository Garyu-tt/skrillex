<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Physical Switch evidence record

Current status: **NOT RUN ON PHYSICAL HARDWARE**.

Do not change that status based only on a successful cross-build, emulator run,
or the presence of a generated NRO. A physical pass requires all mandatory
fields below and the unedited runtime log.

## Run record

```text
Date/time (UTC):
Tester:
Console model:
Horizon firmware:
Custom firmware / hbmenu versions:
Homebrew launch environment and available resources:
NRO SHA-256:
devkitA64 version:
libnx version:
deko3d version:
UAM version:

Compute log line:
Queue-health log line:
Frames-submitted log line:
Software-result log line:

Triangle visible (yes/no):
Background observed (dark green/dark red/other):
Photo or lossless capture location + SHA-256:
Runtime log location + SHA-256:
Unexpected warnings/errors:
Cleanup-mode log line:
Final disposition (PASS/FAIL):
```

## Acceptance conditions

A physical run is accepted only when all of the following hold:

- the NRO hash is tied to a recorded build and is reproduced in the run record;
- `compute_result=PASS`, `mismatches=0`, and expected/actual hashes match;
- `first_render_fence=PASS`, `present_submitted=PASS`, and `queue_health=PASS`;
- at least one frame was submitted and `software_result=PASS`;
- `cleanup_mode=idle_queue_destroy` confirms the timeout-abandon path was not used;
- the tester observes the expected multicolored triangle on a dark green field;
- no non-success deko3d debug callback is present;
- the runtime log and visual evidence are preserved with hashes.

The software log cannot independently establish scanout correctness. Conversely,
a photo without the deterministic compute log cannot establish GPU-to-CPU
readback correctness. Both kinds of evidence are required.
