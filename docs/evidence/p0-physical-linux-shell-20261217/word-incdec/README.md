# Physical sample08: word INC/DEC continuation

The operator reported that the rebuilt native runner at `f889b463` passed the
sample07 FE instruction and printed the actual Linux 6.12.117 guest banner on
the physical Switch. With the same minimal kernel, shell initrd and legacy
128 MiB arguments, sample08 then stopped at RIP `ffffffff8105864e`, opcode
`66`, after 12,698,078 retirements and 3,294 calls. The separately exported
physical receipt remains authoritative for that execution and its raw logs.

`physical-s8-decode.json` binds the pinned kernel/vmlinux hashes to objdump:
`66 FF C8` is **DEC AX** in `__srcu_read_unlock+0xe`. The compiler uses the
16-bit decrement to test the SRCU nesting value. Register values in the
regression are synthetic; the runner's last-memory field is not an operand
address for this register instruction.

The existing FF /0 and /1 implementation already had correct word arithmetic,
register slicing, carry preservation and transactional memory support. A
global operand-size admission guard still rejected 66-prefixed FF. The fix
adds a specific selector for System Mode, operand16, opcode FF, no LOCK,
no REX.W and flat addressing. Only that selector is admitted through the
operand-size guard. The subsequent /0,/1 group check remains unchanged.

This does not enable all 66-prefixed instructions. Application-mode word
INC/DEC, 66+REX.W, LOCK, FS/GS, address-size override, duplicate 66 and repeat
forms retain their existing refusal. Some are valid ISA encodings outside
the supported profile. CPU checks, feature masks, budgets and ownership
contracts are unchanged. The byte FE fix remains intact.

## Verification

```sh
make -j2 BUILD_DIR=build/p0-word-incdec build/p0-word-incdec/x64-paged
build/p0-word-incdec/x64-paged --word-incdec
```

The unchanged f889 decoder first failed the new test at its initial exact
`66 FF C8` case. With the narrow admission fix, the same test passed. The
receipts bind both decoder hashes, the identical test hash, commands and logs.

The test covers AX and extended word registers, upper 48-bit preservation,
CF value/definedness, OF/SF/ZF/AF/PF at 16-bit boundaries, and a word RMW split
across two noncontiguous physical pages. Success commits both bytes and both
leaf A/D updates. A missing, read-only or MMIO second page leaves the first
byte, all neighboring memory, flags, registers and both leaves unchanged;
no MMIO callback is invoked. Invalid group selectors, excluded prefix forms,
truncated fetches and application-mode refusal are also checked.

Only the new `--word-incdec` selection ran here; it is also included in the
existing unfiltered `x64-paged` CI target. This is host x86-64 **USIR reference**
evidence. AArch64 native execution was unavailable and is explicitly false in
the receipt. No guest image or hardware was executed by these tests. The next
physical runner must separately demonstrate progress past the sample08 stop.
