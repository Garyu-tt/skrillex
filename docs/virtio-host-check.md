# VirtIO host regression gate

Run `tools/check_virtio_host.sh` from a Linux host with make and a C11 compiler
supporting Undefined Behavior Sanitizer. It builds and runs split ring, block,
MMIO, generic MMIO endpoint, and input regression binaries in a fresh temporary
directory, with assertions and non-recovering UBSan enabled. Set `TMPDIR` to a
writable directory with sufficient space and `JOBS` to control compilation
parallelism. Only the newly created temporary build directory is removed.
GitHub Actions uses the same entry point.

For a normal non-sanitized incremental run, use `make check-virtio-host`.
This is a host-only gate, not a full host suite, AArch64 execution, or proof of
physical Switch/Linux operation. It does not establish independent review.
