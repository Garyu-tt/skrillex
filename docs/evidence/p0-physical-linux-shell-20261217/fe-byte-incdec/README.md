# Physical sample07: byte INC/DEC decoder continuation

The operator's physical Switch sample07 reached RIP `ffffffff8104e8b2` and
stopped with unsupported opcode `fe` after 12,500,315 retired instructions and
3,268 runner calls. The reported bytes begin `fe4d00`; guest serial output was
empty. The separate physical capture remains the authority for host identity,
elapsed time and raw execution outcome.

`physical-s7-decode.json` binds the pinned minimal kernel and vmlinux to the
actual objdump output. The address is `vprintk_store+0x342`, and `FE 4D 00` is
`DEC BYTE PTR [RBP+0]`. The ending `printk_exit_irqrestore` macro decrements the
byte recursion counter. Thus the guest had reached the kernel's high-half
printk path after decompression. No RBP value was supplied to this analysis;
the regression uses an explicitly synthetic operand address, not the runner's
last-memory field as an assumed operand.

The decoder already handled FF /0 and /1 with carry-preserving arithmetic and
staged read/modify/write transactions. It did not recognize the byte FE group.
The fix admits FE /0 and /1 only in System Mode, selects eight-bit arithmetic
even with REX.W and uses the existing byte-register selection for AH/BH and
REX low-byte registers. It reuses the established flag and memory commit paths.
REX.R does not extend the opcode group. Groups /2 through /7 remain refused.

Application-mode FE remains unsupported. The existing prefix boundary remains:
LOCK, 66, 67, FS/GS and repeat forms are not added to this byte profile. Some
of these encodings are valid x86 instructions but remain outside the supported
profile. No kernel CPU checks, CPUID feature bits, native lifetime, execution
budgets or canonical-transition guards change.

## Narrow verification

```sh
make -j2 BUILD_DIR=build/p0-byte-incdec build/p0-byte-incdec/x64-paged
build/p0-byte-incdec/x64-paged --byte-incdec
```

The same test is also called by the existing unfiltered `x64-paged` CI target.
Only its new `--byte-incdec` selection was executed for this change. Coverage:

- The exact FE4D00 physical instruction form at the reported high-half RIP.
- INC/DEC byte boundary values, OF/SF/ZF/AF/PF, and preserved CF with both
  defined and undefined incoming carry; unrelated RFLAGS remain unchanged.
- AL/AH/BH, SPL/BPL, extended low-byte registers, REX.W byte width and ignored
  REX.R group extension; all other register bits are preserved.
- A byte operand at the last address of a page with the following page absent,
  proving byte width and no neighboring writes.
- Missing/read-only data pages and MMIO refusal without retirement, flag or
  register publication, RAM changes, data-leaf A/D changes or device callbacks.
- Invalid groups and excluded prefixes on memory/register operands, truncated
  fetches and unchanged application-profile refusal.

The new test was first built against the unchanged decoder at commit
`8a90763ed174fca36645e8dc039864b35d9c76ca`. It failed at the first FE4D00
execution assertion, as intended. The same test bytes then passed with the
decoder change. `old-decoder-negative.json` and `narrow-regression.json` bind
both results to their source/test hashes and logs.

These are **host x86-64 USIR reference checks on a synthetic fixture**.
AArch64 native execution was unavailable on this host and is explicitly false
in the receipt. No guest image was booted or hardware accessed by this test.
The next rebuilt runner must be tested separately on the physical Switch;
this source result does not claim that sample07 has been passed there.
