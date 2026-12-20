# One PIC for two VirtIO Block devices, COM1 and the RTC

The [single-device test](../p1-drained-mmio-block-20261220/README.md)
left open how to reconnect several IRQ sources to one saved PIC8259.
This CPU-only experiment checks that transition on four stopped synthetic
states. It uses two real modeled VirtIO-MMIO block endpoints and direct
split queues, the UART16550, RTC and PIC8259 implementations, one machine
and 8192 bytes of synthetic RAM. All host storage callbacks use separate
in-memory patterns. All UART operations target the model in memory.

All **96 continuations** passed. Four cuts each ran in all 24 permutations
of the four initial connections. The PIC matched the uninterrupted control
at 1,464 comparison points. Neither restored disk read its completed
sector again. Each read the next sector exactly once. The two builds
produced identical stdout. See [results.txt](results.txt).

## Reproduce

On Linux AMD64 with GCC, ASan and UBSan, run from this directory. Choose
one available CPU. The repository argument defaults to the containing
Skrillex tree. The script checks [source.sha256](source.sha256), uses a
temporary copy of the previous test with its entry point renamed, builds
sequentially and compares the optimized and instrumented outputs. Neither
prior single-device suite runs. The earlier helper code supplies the
synthetic reader, direct-ring constants, digest and PIC codecs and the
private transport implementation for this white-box test.

~~~sh
nice -n 19 taskset -c 0 sh run.sh /path/to/skrillex
~~~

Both builds produced SHA-256
fad511fdf81dca0608baa22dbea295a6ce4814494ead4887f6a4ebde2fa15ee7.
No runtime package, guest OS, device file, live UART, external clock or
network service is needed. Production source and public interfaces remain
unchanged.

## Actual routing and synthetic assumptions

| Source | Replay route | Modeled action |
| --- | --- | --- |
| COM1 | tools/linux/replay_system.c, ports 0x3f8 0x3ff, IRQ4 | RX, THRE or RX timeout. OUT2 gates the line. MSR starts at 0xb0. |
| Disk | tools/linux/replay_disk.h and replay_disk.c, 0xf0000000, IRQ5 | One completed read with USED and CONFIG pending. Generation 1. |
| Optional read-only medium | Same files, 0xf0001000, IRQ6 | A second independent queue and medium, with USED pending or previously acknowledged. |
| RTC | tools/linux/replay_system.c and source/x64_rtc.c, IRQ8 | First periodic event, slave IRQ0 via master cascade IRQ2. Reading C releases IRQ8. |

The initial map order follows tools/linux/replay.c with the optional
medium before the disk. Its presence here is a fixture choice. The
MMIO base and IRQ values come from the replay headers. The test mirrors
the synchronous routing callbacks and checks their results. It does
not execute replay_system.c, the host file adapters or replay_execute.
The PIC has reset vector bases 0x08 and 0x70, fixed priority and explicit
EOI. Interrupts are simultaneously pending, with serialized processing.
The model never drives cascade IRQ2 directly.

| Cut | State before continuing | Required behavior |
| --- | --- | --- |
| 0 | All four pending | Accept IRQ8, issue slave then master EOI, then deliver IRQ4, IRQ5 and IRQ6. A partial IRQ5 ACK leaves CONFIG asserted. |
| 1 | IRQ6, IRQ5 and IRQ4 accepted successively and still high, IRQ8 pending | Service the cascade and unwind three nested edge-triggered handlers without another edge. Identify THRE exactly once. |
| 2 | IRQ6 edge latched with line low, IRQ5 level high, UART one tick before timeout | Accept IRQ5. Advancing one UART tick allows IRQ4 to preempt it. EOI before clearing CONFIG offers IRQ5 again. The old IRQ6 edge remains eligible. |
| 3 | Slave EOI already issued for IRQ8, master IRQ2 still in service, IRQ6 masked | Master EOI releases IRQ4 and IRQ5. IRQ6 survives until unmasked. |

After each interrupted sequence, both queues complete a new sector-one
read, a second byte reaches COM1 and another RTC event arrives. The PIC
ends at eight acceptances including those before the cut. The test
compares PIC bytes, event order, complete RAM, both medium digests and
both independent backend call counts. The fresh read counts are 0,1
on each endpoint.

## Restore transaction

One independently retained digest and epoch bind a 366-byte record.
Numeric fields are little-endian. Digest bytes use the standard SHA-256
order. RAM is already loaded into the destination's separate mapping.

| Offsets | Contents |
| --- | --- |
| 0 15 | Version tag and external epoch |
| 16 47 | Both PIC chips, line levels, ELCR and accepted count |
| 48 103 | Both MMIO bases, IRQ numbers, queue page bases, interrupt bits and generations |
| 104 135 | UART profile, RX FIFO, idle ticks, THRE pending and wire level |
| 136 269 | CMOS registers, selected index, NMI bit and RTC phase |
| 270 365 | Digests of all RAM and both distinct synthetic media |

The two queues have disjoint fixed pages above 4 GiB. Each has one
completed direct read, cursor 1, eight entries, no suppression, zero
selectors, VERSION_1 plus RO and status 15. These fixed properties are
checked at the source. Admission validates both destination bindings,
exact routes and media, and calls skr_virtio_split_rebind_idle for both
rings before publishing anything. The source builder is a trusted test
fixture with assertions. No host pointers are serialized.

A private staging copy connects each restored source to a copy of the
**same** saved PIC. Every initial callback must leave every encoded PIC
field unchanged. The check also compares the UART's derived IRQ level,
its timeout when applicable, and RTC register C. Only a complete pass
allows the disconnected staged devices to move into the destination.
The final connections point at the new owners. The staging PIC and its
callback contexts never become live. No vCPU, device operation or
external event may interleave with this procedure.

The 33 rejection cases cover the external seal and epoch, invalid order,
changed PIC or device fields, a second queue with pending work, swapped
backend owner, inconsistent timing, non-fresh receivers and repeat import.
Several inputs have matching test digests but inconsistent source levels
or owner state. Each refusal preserved all bytes of the destination,
including both mappings, callbacks, counters, RAM and PIC.

## Ordering controls and limits

* A cold UART connection before restoring a high THRE interrupt generates
  a false low-to-high transition. The pending bit reappears while IRQ4 is
  still in service. Reading the real IIR as an admission probe also consumes
  THRE. The successful path uses a disconnected copy and no IIR reads.
* Connecting a fresh MMIO transport early clears a pending IRQ5 level.
  Rebuilding requests solely from current levels loses the latched IRQ6
  edge after the device has lowered its output.
* The supported histories have no completed EOI with an edge source still
  high. That condition can be legal in other histories. The admission
  check deliberately refuses it here. A low line with a retained edge and
  the gap between slave and master EOI are both explicitly supported.

These bounded histories establish a shared PIC integration result only.
A production cut would also need authoritative quiescence and generation
evidence, all other line owners including timers and graphics, complete
CPU interrupt state, the host service schedule, UART input and output
position, and the actual disk and clock state. No arbitrary PIC mode,
unrelated pending interrupt, writable medium, asynchronous callback or
full Linux restore is qualified.
