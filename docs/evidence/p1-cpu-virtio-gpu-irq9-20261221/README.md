# Guest delivery of the first GPU interrupt after a cold import

Four stopped synthetic x86-64 machines reached the same seven later states as the continuous controls. Every 2,234,436-byte observation matched except at offset 56. This byte charges one additional host call for splitting execution. After two disk interrupts the guest configured both GPU queues, issued GET_DISPLAY_INFO, handled IRQ9 through vector 0x71 and returned to read 1280 × 720 before halting.

## Replay

Set SKR to the LF checkout of Skrillex containing the published `docs/evidence/p1-cpu-virtio-gpu-restore-20261221` package and its pinned CPU and device sources. On Linux AMD64 with GCC, GNU ld, Python 3 and an allowed CPU, run from this directory. The test uses one CPU at nice 19. Code and objects are built in a private temporary directory under /tmp. Checkpoints and observations travel through memory and pipes.

~~~sh
sha256sum -c SHA256SUMS
nice -n 19 taskset -c 2 python3 -B run.py --root "$SKR" | cmp - results.txt
nice -n 19 taskset -c 2 python3 -B run.py --root "$SKR" --ubsan | cmp - results.txt
~~~

The driver verifies the public build helper, C fixtures and shared header, then uses that helper to check 73 dependencies and build temporary adaptations. No production source changes are needed. Both compiler modes produced identical output. SHA-256 of results.txt is `e37429b8104018d0280e9399b4697b5efc3c46ed3985ef1240a796dec575a7b2`.

## Test protocol

The parent package ended with CLI and HLT, followed by a host-driven request. This test extends the synthetic program at its last HLT and preinstalls an IRQ9 gate and handler. The changed RAM and IDT require four new pinned input hashes. The cold record format remains 2,234,013 bytes. Only the exact sealed prefixes at 8, 18, 22 and 27 GPU negotiation accesses can resume. Each has IRQ5 pending. Each import reconstructs both devices, checks all bytes against a fresh serialization and exercises the inherited live binding refusals. The second sector alone is read in the new process.

The CPU unmasks IRQ2 and IRQ9, sets level triggering via ELCR, writes two queue layouts and sets DRIVER_OK. The guest builds a read-only 24-byte request and writable 408-byte response in the 128 KiB GPU DMA mapping using two descriptors. It publishes the available index, writes the notification, then executes STI and a shadow NOP. The device completes synchronously. The guest reads and acknowledges the actual IRQ bits through MMIO, sends slave and master EOIs through its port bus and executes IRETQ. The test never calls the parent's host-side query or PIC acceptance helper.

Each row below starts again from reset or a sealed prefix. A separate `replay_execute` run checks every unsplit stop and each prefix. Each of the 28 restored comparisons uses a fresh process. Intermediate observations have no import path.

| Retired | Guest point | Line 9 | CPU PIC accepts | Master / slave ISR |
| ---: | --- | ---: | ---: | ---: |
| 103 | Notified, IF still clear, vector 0x71 pending | 1 | 2 | 0 / 0 |
| 107 | Handler saved status 1 | 1 | 3 | 4 / 2 |
| 108 | Device ACK | 0 | 3 | 4 / 2 |
| 110 | Slave EOI | 0 | 3 | 4 / 0 |
| 111 | Master EOI | 0 | 3 | 0 / 0 |
| 112 | IRETQ, stack and IF restored | 0 | 3 | 0 / 0 |
| 122 | Response recorded, CLI and HLT | 0 | 3 | 0 / 0 |

## Scope

The one-way comparison joins the inherited CPU, legacy devices and 2 MiB low-RAM record, 4 KiB disk DMA, 128 KiB GPU DMA and two 440-byte transport summaries. Each summary contains the negotiated features, selectors, status, interrupt bits, generation and all eight queue layouts, readiness bits and completion counters. The C code verifies actual machine pointers, handler frame, line transitions and queue bindings. Python independently checks serialized PIC fields, RIP, accounting, guest output, queue indices and response. Disk, control and cursor completions finish at 2, 1 and 0. A separate monitor PIC only mirrors the IRQ9 level. No host acknowledgement touches that mirror. The driver also rejects 26 invalid records and checks the out-of-range mapping failure.

The test covers a synchronous USIR model with a mock backend. Both paths use the same CPU implementation. The negotiation codec refuses capture once the queues are configured. These comparisons establish no active-queue restore, VirGL context transfer, physical GPU operation, stock Ubuntu restart, real-time clock continuity or recovery of an active runner.
