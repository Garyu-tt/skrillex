# Physical sample 12: address-prefixed direct near CALL

Sample 12 ran the unchanged `cfae3186a2768109fdb0f4cf3ca0873b4926c2ce` runtime,
Linux 6.12.117 and BusyBox initramfs on the physical Switch Lite, using the existing
1536 MiB Profile16. The kernel passed trampoline allocation, initialized COM1
and unpacked the initramfs. Its final serial line is `Run /init as init process`.
The runner then stopped in userspace after 121,284,085 retired instructions.
This establishes kernel init execution and interpreter entry; no init-script-body
marker or guest shell has yet been observed.

The pinned static AMD64 BusyBox is 2,024,544 bytes, SHA256
`7ae95c260622412ceba6eb9f45d68f616cdc091a1d71d6c0a08b5875bb2c31dd`.
Its ELF entry is `0x4a6580`; the stop at `0x4a659b` is entry+`0x1b`:

```text
67 e8 bf 2a 00 00    addr32 call 0x4a9060
```

The full instruction length is six bytes, so the return address is `0x4a65a1`.
`physical-s12-decode.json` records the verified asset, disassembly and physical
archive hash. The ELF is stripped. A libc symbol or specific linker relaxation
is not claimed from this evidence.

## Narrow supported change

The system decoder previously refused an address-size override except for two
x87 stores. It now also lets primary opcode E8 reach the existing direct CALL
decoder. All later operand-size, REX, repeat and segment restrictions remain.
The executor is unchanged: it adds signed rel32 to the complete next RIP,
checks the canonical target and stages an eight-byte push at full RSP-8.
The new decoder result does not enable 32-bit addressing in the executor.

[Intel SDM Volume 1, section 6.4.7](https://cdrdv2-public.intel.com/843827/253665-sdm-vol-1-dec-24.pdf)
specifies full 64-bit near-branch RIP and stack operation in long mode.
Address size affects loop counters and memory-indirect address calculations;
direct E8 has neither. The
[CALL instruction reference](https://cdrdv2-public.intel.com/671110/325383-sdm-vol-2abcd.pdf)
specifies sign extension of its rel32 displacement. Prefix 67 is included in
instruction length without truncating the target, return address or RSP.

## Focused regression

`x64-system-stack --addr32-call` starts with the exact bytes at the actual ELF
RIP under CPL3, using a synthetic checked stack above 4 GiB. Additional cases
cover upper RIP bits, positive/negative rel32, INT32 boundaries, CALL/RET,
canonical rejection before a stack write, and MMIO refusal without callbacks.
The affected split-stack tests cover missing and read-only second pages,
no partial data or A/D changes, and successful retry. Eighteen other prefix/opcode
forms still refuse; incomplete fetch and the smaller application profile remain
covered. The normal host/AArch64 stack suite includes the new test function.

The identical test SHA first fails against old `cfae318` at the exact CPL3
instruction-admission assertion, then passes with this decoder change. Both
strict compiler commands and outputs are saved in `old-decoder-negative.*`
and `narrow-regression.*`. These are USIR checks on x86_64; they do not establish
passage of the stop on AArch64. Independent review is recorded in `review.json`.

No broad suite, unchanged cold replay, BusyBox rebuild or kernel change was made.
The next physical run must establish further userspace progress. Slot A, shared
IPL, Profile16 ownership boundaries, CPUID and CPU guards remain unchanged.
