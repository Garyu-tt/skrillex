# Physical sample 10: NEG R12B

The physical Switch Lite run of core `c2c98e2b7d0ba53b1006cce78bd037617da3ca23`
passed the APIC_BASE stop and reached memory-zone, topology and SLUB initialization.
It then stopped after 20,384,135 retired instructions at
`ffffffff8103e63b`, with guest bytes `41f6dc488b3d1b827000bec00c0000`.
The raw archive SHA256 is
`2e1bc82ed99c5ddec1466e51e57648afa62b3bbb344dd67cd663326a236f29ef`.

The unchanged pinned Linux 6.12.117 vmlinux attributes this to
`alloc_workqueue+0x29b`: `41 F6 DC`, **NEG R12B**. The following instructions include
`SBB RDX,RDX`, which consumes the carry computed by NEG. The actual input R12B
value was not recorded, so the test uses all 256 possible byte inputs.
See `physical-s10-decode.json` for the symbol, disassembly and artifact identity.

## Source change

The existing register `X64_NEGATE` implementation already computes `0 - operand`
and the resulting arithmetic flags, but its decoder admitted only F7 forms.
System Mode now admits F6 /3 with a register operand and selects the existing
byte-register slice. F6 remains byte-sized with REX.W. Without REX, fields 4–7
select AH/CH/DH/BH; with REX they select low bytes, including extended registers.
REX.R does not extend the opcode group.

The application profile, F6 memory NEG, byte NOT and the existing unsupported
prefix combinations remain unchanged. No memory implementation, CPU capability
override, device behavior or guard is added. Existing F6 TEST, F7 NEG and the
separate group-3 multiply/divide decoder retain their paths.

## Narrow validation and retained failure

`x64-paged --byte-neg` covers 14 register/prefix selections, every byte value,
and two previous flag states: **7,168 single-instruction cases**. It checks all
arithmetic RFLAGS, definition of those flags, untouched GPR bits and retirement.
Four NEG→SBB cases verify actual carry consumption. It also checks TEST/F7
coexistence, truncated instruction/application rejection, and memory/prefix/group
refusal without RAM, data-page A/D, register, flag or MMIO effects. The normal
x64-paged test entry includes the new function for existing host/AArch64 CI.

Old production `c61856a` fails the first exact `41 F6 DC` opcode-admission
assertion (`old-decoder-negative.*`, exit -6). Independent review then found
an error in the subsequent new test oracle: USIR flag indices had been used as
architectural RFLAGS masks. The original fixed-code test failure is retained in
`oracle-correction-before.*`. Only those expected masks and their comment were
corrected; production code and the first admission assertion did not change.
The old run's test SHA is recorded separately and is not represented as a run
of the corrected test. No duplicate old run was needed for that post-admission
oracle correction.

The corrected narrow test passes with the normal strict compiler flags:
`narrow-regression.json` and `.log`. It ran USIR on x86_64; AArch64 native execution
and passage of the physical S10 stop are pending the next controlled run.
No broad suite or unchanged cold replay ran. Kernel, initramfs, CPU guards,
protected slot A and shared IPL remain unchanged.
