# Direct Linux bzImage host replay

This is a bounded host diagnostic, not GRUB, physical hardware, or an EFI
firmware path. It uses a relocatable x86-64 bzImage, optional initrd and
identity-mapped long-mode entry. No kernel or initrd is included.

Run the synthetic contract with `make check-linux-replay`. It tests the boot
parameter page, initrd, serial output, PIT transaction, bounded execution,
and status reporting. To run with approved local fixture inputs, invoke
`build/linux-replay bzImage initrd-or-- RAM-MiB instruction-budget reference|native`.

The replay bus connects the caller-owned PIC and PIT from Skrillex #1149.
The PIT advances by committed virtual CPU ticks at bounded execution-slice
boundaries; this is not cycle-accurate timing. HLT is reported as a stop,
not fast-forwarded. COM1 still uses the historical replay console, not the
separate buffered UART model. A runner stop is not evidence of Linux boot.

The runner and synthetic tests are adapted from the project's historical
direct-entry branch at `4072a632b1e109c8c92f534438a3c0b5069ca601`. The
new fixture does not rerun the historical real Ubuntu checkpoint.
