# Executable-code fingerprint qualification

See [the diagnostic contract](../../code-fingerprint.md) for invocation, byte
selection, partial-window behavior and static ELF interpretation.

- `host/before.json` pins the baseline runner and the original no-option/unknown
  option controls. The new flag was rejected before implementation.
- `host/after.json` records final source hashes, unit and seeded CLI results.
  Without the option, stdout/stderr are byte-identical to the baseline. With the
  option, exactly one fingerprint line is added while the original execution
  result and seed redaction are unchanged.
- Adjacent raw stdout/stderr preserve the public synthetic control. Its public
  test seed is deliberately placed in guest registers and operand-addressed RAM;
  those values are not printed by either seeded invocation.
- `host/asan.json` and raw output record the instrumented window/MMU unit control
  with ASan/UBSan and leak detection disabled for the known ptrace environment.
- `aarch64/qualification.json` and raw outputs record the same helper/test and
  MMU/machine source hashes on existing GCC 15.2.0 and qemu-aarch64 10.2.1. All
  includes and supporting sources reused from frozen v2 were verified unchanged
  between recovered base `438e188c` and `5f00a9f` before this qualification.
- `static-elf-control.json` records independent Python SHA256 matching over
  executable segments of the seven previously pinned ELF candidates. One match
  occurs at the original loader's file/VA `0x1e2d0`. It is not live-run evidence.

The AArch64 unit archive remains at the laptop WSL directory
`/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0/p1-code-fingerprint-20261218-v1/`.
The original ELF control receipt remains on the VM at
`/srv/mirbi/memory/projects/p1-proshka-20261218/ubuntu-fault-01/fingerprint-control.json`.
No long guest run, original guest artifact or physical device was changed for
this diagnostic qualification.
