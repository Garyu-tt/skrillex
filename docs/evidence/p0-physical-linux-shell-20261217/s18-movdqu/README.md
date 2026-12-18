# S18 unaligned 128-bit load

Physical S18 ran source `eba785875afb57064d783cdf68e71c665fe5fabc` on the
Switch and passed the previous pointer-list instruction sequence. It stopped
at RIP `0x4a9292` on `f3 0f 6f 40 20`: MOVDQU xmm0, [rax + 0x20]. The sample
retired 121,342,174 instructions in 29,277 calls, with 13,428,403 native syncs;
raw status was 3. Host uptime was 9486.92 to 9651.81 seconds (164.89 seconds).
The physical predecessor archive `sample-18.tgz` has SHA256
`4e4db5375c8861400293430d4a0aadd1ef51e6510c2202b78b5d1bdb24860c36`.
Root preserves that archive and the physical boot evidence separately.

The pinned BusyBox SHA256 remains
`7ae95c260622412ceba6eb9f45d68f616cdc091a1d71d6c0a08b5875bb2c31dd`.
Read-only extraction of [0x4a9230, 0x4a9460), 560 bytes, produced SHA256
`97c368f4b371ad2ed98d53a888181607e25d0afe6d2d6db91bfe42f50af5702b`.
The saved disassembly covers the complete neighboring function beginning at
0x4a9240. Its call to 0x4d9890 is the preceding physical S17 blocker. After
the new MOVDQU load, the next SSE instruction is the already supported MOVUPS
store at 0x4a92ee, copying the loaded sixteen bytes into [rbx + 0x468].

Only F3 0F 6F with a memory source is added under the existing diagnostic
macro. It copies all sixteen bytes, accepts unaligned addresses, and preserves
GPRs, flags, other XMM registers, x87 state and MXCSR. It uses complete-span
RAM permission checks and staged commit. Register MOVDQU, MOVDQA, F3 stores,
REX.W, address-size/segment overrides and unsupported prefix combinations
remain unavailable. Existing EM/OSFXSR #UD and TS #NM checks precede operand
translation and retain the original faulting RIP.

## Staging capacity correction

Independent review found that the existing `DataStage.bytes` scratch array
was still sized for the ten-byte descriptor operand. The preceding S17
MOVUPS store and this sixteen-byte load would access beyond that array;
structure padding on the tested ABI did not make those accesses valid C.
The scratch array now has a separate sixteen-byte capacity. Compile-time
assertions bind it to both descriptor and XMM operand sizes, and the SIMD
copy width derives from the XMM object size. Descriptor transfers remain
exactly ten bytes.

All staging callers were audited. Scalar, stack, string and descriptor
scratch transfers use at most ten bytes. Larger FXSAVE/FXRSTOR and
FNSAVE/FRSTOR images use separate buffers and the checked RAM-part metadata;
they do not copy through this scratch array. The RAM-part offset/copy paths
remain unchanged. This corrects the discovered host-language buffer overrun;
the earlier physical trace is evidence of execution, not proof of complete
SSE correctness.

## Focused verification

The regression executes the exact S18 bytes at the real RIP, checks all
sixteen loaded bytes including the high half, and then executes the exact
thirteen following instructions through the MOVUPS store. It checks the full
resulting memory image, including surrounding scalar fields. Additional
cases cover all sixteen XMM destinations, REX-extended SIB addressing,
unaligned cross-page loads, read-only source pages, second-page absence/user
permission/MMIO/backing failures without partial XMM or A/D changes,
noncanonical addresses, control-fault ordering, truncated instruction
fetches, and diagnostic/default/systemless containment. Existing S15-S17
cases still pass.

The same test compiled against the unchanged `eba7858` predecessor fails
with UNSUPPORTED_GUEST at 0x4a9292 before retirement. Both candidate builds
pass strict host compilation and execution. Exact commands, test/binary
hashes and outputs are in `candidate.json`, `candidate.log`,
`old-negative.json` and `old-negative.log`. An independent source reviewer
approved the corrected production code and exact recorded test version.

CPUID feature advertisement, guest inputs, budgets and device admission are
unchanged. These receipts are host USIR verification; they do not claim a
successful native AArch64 or physical S19 run. Root performs the subsequent
real Switch sample.
