# Skrillex: Ubuntu /init witness

Exact source tree of the local diagnostic build verified on December 16, 2026
(Kyiv time). This commit is a standalone witness snapshot, not an upstream
merge candidate or a claim of a physical Switch boot.

The pinned Ubuntu 6.8.0-151.151 guest resumed just before userspace from
the SHA-256 verified local checkpoint. Linux executed the initramfs /init
in CPL3. The process called write(1, ..., 17) and the guest COM1 printed
SKRILLEX_INIT_OK. It then used pause as designed. Two x86-64 runs and
one ARM64 Cortex-A57 QEMU run (Skrillex reference backend) produced
identical serial and trace. Terminal count 3101022432 instructions;
388163 runner calls. Counters include the restored execution history.

The snapshot and the guest binaries are not included; see their SHA-256
identifiers under evidence/. Resume uses trusted same-ABI local state only.

```sh
make -j3 BUILD_DIR=debug CFLAGS='-O2 -std=c11 -Wall -Wextra -Werror -Wpedantic -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_ADVERTISE_PARTIAL_X87 -DSKR_DIAGNOSTIC_TRAMPOLINE_RAM -DSKR_DIAGNOSTIC_LONG_REPLAY -DSKR_DIAGNOSTIC_SAMPLE_LATE -DSKR_DIAGNOSTIC_LATE_PIT_DIVISOR=8 -DSKR_DIAGNOSTIC_UART_TX_IRQ' debug/linux-replay
debug/linux-replay bzImage initramfs.gz 512 3110000000 reference --resume-local=near-execinit.state > serial.log 2> replay.log
python3 -B verify_init_witness.py initramfs.gz serial.log --expect confirmed
```

This diagnostic profile uses a bounded late PIT clock ratio and models COM1
transmit-empty IRQ only. It does not disable interrupts, W^X, or the
watchdog. Invalid FX alignment/MXCSR is reported as a terminal diagnostic
fault; this is not a production hardware model. Cold boot, full rootfs,
production JIT, and physical Tegra remain unverified.
