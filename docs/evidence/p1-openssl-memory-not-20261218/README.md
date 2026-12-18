# Original OpenSSL memory NOT

The real original Alpine libcrypto instruction `48 f7 57 a4` stopped after DHCP/DNS during HTTPS. Its source qword was outside the saved forward memory window and is **unknown**. Tests preserve the original instruction bytes and use explicitly synthetic memory, never fabricated witness data.

The decoder now admits existing transactional RAM RMW for F7 /2 dword/qword, XOR with all-one bits and unchanged flags. Other widths/LOCK capability stay unchanged. The system regression passes through both privilege levels, address families, partial definedness and split-page failure atomicity. At the initial source seal, full live continuation and ARM64 qualification were pending. The subsequent [ARM64 qualification](arm64/README.md) passes the complete system-MMU suite; the live guest continuation remains a separate gate.

The baseline negative control fails at the original three-byte prefix: old code refuses the unsupported memory form before its displacement, while the new decoder waits for the missing byte. Full original unsupported execution is retained in Exoboot `p1-network-20261218/not-memory-stop`.
