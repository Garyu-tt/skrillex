<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Skrillex Machine and execution profiles

The guest instruction set, guest ABI, machine model and host acceleration
are independent choices. Skrillex Machine owns the physical address map.
Frontends lift guest instructions into USIR. A CPU backend consumes USIR and a
graphics backend consumes shader and resource operations through its own
submission interface. Host-specific code selects executable-memory,
presentation and device I/O adapters.

| Profile | Executable boundary | Further requirements |
|---|---|---|
| Application Mode | PE32 reference runtime and a freestanding AMD64 PE32+/ELF64 runner. Both 64-bit loaders map independent R, RX and RW ranges, including zero-filled BSS. | Guest calling convention, dynamic loading, OS ABI adaptation and threads. |
| System Mode | A flat or paged AMD64 guest sets up VirtIO-MMIO and reads a block sector. The system profile enforces guest user paging and supports IRETQ, IRQ or #PF on TSS.RSP0 or IST, fast system calls with guest FS and GS bases, and optional scalar port I/O with an empty legacy PCI configuration controller. | x86 reset, FSGSBASE instructions, TSS I/O bitmap, TLB and PCID, other exception vectors and nested faults, level routing, clocks, populated PCI buses and firmware boot. |
| Installation Mode | Deterministic AMD64 entry-block compilation writes a versioned artifact with exact guest bytes and AArch64 code. Verification recompiles with the current backend and compares the entire artifact. | A whole-program inventory, relocations, a persistently reusable trust boundary, semantic deduplication and AOT/JIT handoff for dynamic blocks. |

## Address map and device execution

RAM regions declare read, write and execute rights. A nonempty access must fit
entirely in one region. MMIO callbacks receive offsets within their own
region. The address map uses full-width physical addresses and detects range
overflow before exposing a pointer or invoking a callback. Callers provide RAM
storage and serialize access. The application profile uses a flat guest
address map. `skr_x64_run_machine_paged` adds translation from linear to
physical addresses before instruction fetch and data access.

An AMD64 data block contains one dword or qword MOV. The runtime validates
permissions, rejects spans outside the AMD64 48-bit canonical ranges and
stages the whole RAM operand. A successful store publishes
the whole operand and invalidates overlapping addresses in the native block
cache. A failed access preserves the destination and points to the faulting
instruction. The application path accepts RAM spans. The flat Machine I/O
profile accepts synchronous MMIO explicitly. It performs device accesses
through checked bus callbacks and conservatively clears cached native blocks
after a successful callback, since the device can write through DMA.

The page-table probe checks 48-bit canonical addresses, 4 KiB and 2 MiB
pages, feature-gated 1 GiB pages, U/S, R/W, NX and CR0.WP. The paged profile
reports the instruction start, the faulting linear byte and the page-fault
bits. Fetch across a page boundary uses executable physical RAM. It stops
at the first inaccessible byte and lets a completed prefix or terminator
run without publishing an unused fetch fault. A data store spanning pages
publishes all its bytes after both translations and their RAM permissions
succeed. Split MMIO accesses stop before a device callback. Cache entries
are cleared after paged stores because an alias can change code or a
page-table entry. The remap regression re-enters the same linear address
and executes code from its replacement physical page.

Decoder lookahead probes page tables without changing them. The runner sets
Accessed for the bytes of a block selected within the remaining instruction
budget. It rereads code after an A-bit change so executable aliases see the
new bytes. For RAM operands it checks every span and paging-entry write before
publishing any operand effects. A read observes A bits before loading an
aliased table entry. A RAM store sets Dirty before publishing its bytes, so an
explicit store to its own paging entry can clear the bits. MMIO publishes its
translation effects before invoking a device, including when the device
rejects the request. `skr_x64_mmu_touch` remains available for an explicit
single-page operation. Speculative A-bit timing and TLB behavior remain
outside this serialized execution profile. [Intel SDM,
volume 3A, sections 5.7–5.8](https://www.intel.com/content/www/us/en/content-details/874249/intel-64-and-ia-32-architectures-software-developer-s-manual-volume-3a-system-programming-guide-part-1.html).

MOV to and from CR3 use the four-level CPL0 profile with PCID disabled.
Write validation rejects reserved high bits before changing CR3. Readback
includes the physical root and PWT/PCD, with other low bits cleared. Each
successful write, including a write of the same value, invalidates the
native block cache before the next fetch. The next walk checks backing
for the new root and uses it for code, data, and interrupt delivery. The
active CR3 persists across calls. MOV from CR2 and both CR3 forms leave
arithmetic flags undefined. [Intel SDM, MOV to and from control registers](https://cdrdv2-public.intel.com/868141/253667-089-sdm-vol-2b.pdf#page=41), [Intel SDM, four-level CR3](https://cdrdv2-public.intel.com/874249/253668-090-sdm-vol-3a.pdf#page=131).

The CPL0 dispatcher supports register MOV to and from CR0. In the prepared
long-mode profile, PE, ET, NE and PG read as set. A write can change WP,
MP and AM. ET reads as one regardless of the written bit. A write requesting
other changes stops before retirement.
WP disabled permits supervisor writes through a guest read-only page
entry. CPL3 still uses user write permissions. A successful CR0 write
clears native blocks and persists WP, MP and AM for subsequent calls.
MP and AM affect readback in this profile. FPU and alignment-check
exception behavior are outside the current profile.
[Intel SDM, CR0 and WP](https://cdrdv2-public.intel.com/874249/253668-090-sdm-vol-3a.pdf#page=74).

The CPL0 dispatcher reads and writes CR4 in the four-level paging profile.
PAE must stay set. PSE and PGE persist across calls. Page sizes in the
four-level walk still follow the PS bits in paging entries. The uncached
walk sees changes to global and ordinary entries in the same way.
A write requesting LA57, PCID or another unsupported control stops before
retirement. Successful writes invalidate native blocks. Arithmetic flags
have the same undefined-state contract as MOV involving CR0 and CR3.
[Intel SDM, four-level paging controls](https://cdrdv2-public.intel.com/874249/253668-090-sdm-vol-3a.pdf#page=113).

The CPL0 dispatcher accepts the 64-bit ModR/M memory form of INVLPG with
optional REX register extensions. It computes the operand address without
accessing it or updating its paging entries.
The runner always walks guest page tables afresh and conservatively clears
translated blocks for a canonical operand. A noncanonical operand retires
as a no-op. CPL3 execution stops with a privilege diagnostic.
[Intel SDM, INVLPG](https://cdrdv2-public.intel.com/671110/325383-sdm-vol-2abcd.pdf#page=643).

The System dispatcher supports qword `POP` into any AMD64 general-purpose
register. The stack read is checked across pages before the result and
the updated RSP become visible. For `POP RSP`, the popped value is the final RSP.
`LEAVE` reads the saved frame pointer from checked RAM at the original RBP
before updating RSP and RBP. The 16-bit form advances RSP by two bytes and
replaces the low word of RBP. A failed read preserves both registers.
[Intel SDM, LEAVE](https://cdrdv2-public.intel.com/868140/253666-089-sdm-vol-2a.pdf#page=660).
`PUSHFQ` and `PUSHF` store eight or two bytes through the checked RAM
stack path. The saved flags image clears RF and VM. A failed store
preserves RSP, flags and both pages' contents and access bits.
[Intel SDM, PUSHF/PUSHFQ](https://www.intel.com/content/dam/www/public/us/en/documents/manuals/64-ia-32-architectures-software-developer-vol-2b-manual.pdf#page=518).
`POPFQ` uses the same checked stack read to load arithmetic flags and DF.
CPL0 can load IF. CPL3 keeps the active IF at IOPL 0. RF clears and bit 1
reads as one. A request to enable an unmodeled writable mode stops before
the stack changes. Indirect near `JMP r/m64` checks the canonical target
before committing RIP. The memory form stages a qword read from checked
RAM and commits its paging updates only after validating the pointer.
The next fetch enforces execute permission under the active CR3.
Near `CALL r/m64` latches the register or checked RAM target before
committing the return-address push. The target read and stack write
are staged together. `CALL [RSP]` addresses the original stack pointer.

`CWD`, `CDQ` and `CQO` sign-extend the accumulator into its register
pair through USIR. System `IDIV r32` divides the signed `EDX:EAX`
dividend and commits the quotient to EAX and remainder to EDX together.
Dividing by zero or overflowing the quotient enters vector 0 without
retiring the instruction or modifying CR2. The checked exception frame
starts with the faulting RIP, so `IRETQ` can retry directly. The runner
stops if divide error recurs before any instruction retires.
[Intel SDM, IDIV](https://cdrdv2-public.intel.com/868140/253666-089-sdm-vol-2a.pdf#page=559).

The checked RAM read-modify-write path accepts the AMD64 qword
`AND r/m64,imm8` and the dword and qword memory forms of `OR r/m,imm8`.
It sign-extends the immediate and checks the whole operand before
changing data, flags or paging entries. A paging-entry alias reads
the staged access bits before applying the mask. The byte and word
register-to-RAM `OR` forms use the same path and update the selected width.
[Intel SDM, AND](https://cdrdv2-public.intel.com/789575/253666-sdm-vol-2a.pdf#page=188).
The checked memory forms of `SETcc` write a byte from the selected
condition. They require write permission and preserve registers and flags.
The immediate byte `SUB` form updates checked RAM and computes the
arithmetic flags at byte width.
The dword and qword memory forms of `INC` and `DEC` share this staged
write path. They preserve the value and definedness of CF. In System
Mode, FS and GS may select the base for these unlocked memory operands.
System `LOCK CMPXCHG` uses that path for dword and qword RAM. Both match
and mismatch require write permission over the entire operand and stage
a write. A match preserves all of RAX. A mismatch copies the prior
qword or zero-extended prior dword to RAX. The compare sets arithmetic
flags at the operand width. The single-vCPU
profile relies on the existing external serialization of Machine and
its backing memory. System `LOCK INC` and `LOCK DEC` use the same
contract for checked dword and qword RAM and preserve CF.
System `LOCK ADD` with a register source uses the same contract for
checked dword and qword RAM and updates arithmetic flags at operand width.
System byte `LOCK OR` and `LOCK AND` with an immediate use the same
contract and compute logical flags from the byte result.
[Intel SDM, CMPXCHG](https://cdrdv2-public.intel.com/868137/325462-089-sdm-vol-1-2abcd-3abcd-4.pdf#page=890).
System `BTS r/m64,r64`, with or without `LOCK`, uses the signed register offset to select
the qword before checking the RAM write. It sets the bit selected by
the low six bits of the offset and copies its previous value to CF.
ZF and DF are preserved. The same checked access covers split pages.
System qword memory `BT` uses that signed index calculation for a
read-only operand. It can read a write-protected mapping and leaves
the data and page Dirty bits unchanged.
System `LOCK BTR` clears the selected qword bit and uses the same
checked write even if the bit was already zero.
[Intel SDM, BTS](https://cdrdv2-public.intel.com/825743/325462-sdm-vol-1-2abcd-3abcd-4.pdf#page=722).

The System dispatcher copies MOVS byte, word, dword and qword elements
between RAM operands with 64-bit addresses. DF sets the index direction.
FS and GS select the source segment base. STOS uses the same checked
destination path and takes its element from AL, AX, EAX or RAX. It
updates RDI and preserves RSI. REP skips all data accesses
when RCX is zero. Each completed element commits memory and updates
the indices and, for REP, RCX. A fault leaves RIP on the string instruction so it can
resume with the remaining elements. The dispatcher checks interrupts
between iterations under the current interrupt shadow. Long REP sequences
can yield at the instruction budget boundary with zero retired instructions.
[Intel SDM, MOVS](https://cdrdv2-public.intel.com/858447/253667-088-sdm-vol-2b.pdf#page=113),
[Intel SDM, REP](https://cdrdv2-public.intel.com/929354/253667-093-sdm-vol-2b.pdf#page=572),
[Intel SDM, STOS](https://cdrdv2-public.intel.com/774492/325383-sdm-vol-2abcd.pdf#page=1401).

`CLD` and `STD` use the shared AMD64 lift at CPL0 and CPL3. The prepared
entry regression starts at offset `0x200` with RSI pointing at boot
parameters, follows `CLD` with `CLI`, and stops at `HLT`. The test exercises
the first two instructions of the Linux 6.12 compressed kernel's 64-bit entry.
[Linux x86 boot protocol](https://docs.kernel.org/6.12/arch/x86/boot.html#id19),
[Linux 6.12 startup_64](https://github.com/torvalds/linux/blob/v6.12/arch/x86/boot/compressed/head_64.S#L286-L299).

A separate probe uses the installed WSL2 6.18.33.2 `bzImage` entry bytes
with prepared paging and a boot parameter page populated from that header.
The host command `build/skrillex --inspect-linux PATH` checks a Linux
x86-64 `bzImage` header and reports the protected-mode span, 64-bit entry
file offset, compressed payload span and placement metadata. It reads
only the setup header and uses the complete file length for range checks.
[Linux x86 boot protocol](https://docs.kernel.org/6.12/arch/x86/boot.html).
The `skr_linux_bzimage_build_zero_page` API builds the direct 64-bit entry
`boot_params` page from a validated setup header and caller-supplied RAM
and reserved E820 ranges. Invalid or overlapping entries leave the output
untouched. An alternate replay seeds the prepared 80 MiB machine with
three ranges before the guest copies the zero page. USIR and AArch64 under
QEMU both reproduce the exact map at physical `0x3c8a620`, independently
of the input at `0x90000`.
[Linux zero-page layout](https://docs.kernel.org/arch/x86/zero-page.html).
The optional `SkrLinuxBzImageOptions` form also publishes a caller-loaded
low initrd. Its start is aligned to 4 KiB, its final byte is within the
image's `initrd_addr_max`, and the entire page-rounded span fits in E820
RAM, including across adjacent RAM entries. The legacy builder continues
to build the same page for callers that supply only a command line.
In both runners WSL Linux copies the address `0x04c00000` and length 111
of a test `newc` gzip payload into its own `boot_params`. From immediately
before the Linux reservation call, both runners finish the call and record
the corresponding 4 KiB kernel reservation in `memblock.reserved`.
[Linux x86 initrd fields](https://docs.kernel.org/arch/x86/boot.html).
[WSL Linux early initrd reservation](https://github.com/microsoft/WSL2-Linux-Kernel/blob/linux-msft-wsl-6.18.33.2/arch/x86/kernel/setup.c#L330-L340).

For a userspace acceptance test, run
`python3 tools/linux/make_smoke_initramfs.py smoke-initramfs.cpio.gz`.
Unlike the 111-byte handoff-only fixture, this [newc archive](https://docs.kernel.org/6.16/driver-api/early-userspace/buffer-format.html)
contains an executable x86-64 `/init` and `/dev/console`. The process
writes `SKRILLEX_INIT_OK` and waits; observing that marker through the
guest console proves userspace, while reserving or unpacking the archive does not.
Supply the archive and its true byte length before the guest copies boot parameters.

Both AMD64 execution modes run through the first DEFLATE Huffman setup.
The guest loads the
early IDT, reads and writes CR4, then returns from paging preparation.
The backward `REP MOVSQ` copies `0x1085000` bytes of the prepared image
before the guest reloads GDTR and jumps into the relocated code.
`REP STOSQ` then clears `0x239b8` bytes of BSS and the guest reloads
IDTR with base `0x4b9b050` and limit `0x1ff`. The identity-map helper
uses the guest byte loop to clear the `0x20000`-byte page-table pool.
The guest builds its own four-level identity map and writes CR3 with
`0x4bc1000`. The probe checks the full page pool and resumes with the old
root temporarily unavailable, confirming that the new map supplies the
following instruction fetches. Intel KVM verifies the handoff independently.
The decompressor clears the boot-parameter bit with `AND byte
[RDI+0x211],0xfd` at instruction 329,087. It reads boot parameters
with `MOVZX`, checks for EFI, and scans all 8,192 candidate addresses
for an ACPI RSDP in `[0xe0000,0x100000)`. The prepared input has no
RSDP there. A subsequent run segment verifies `MOVSXD` in the
allocator and the DEFLATE jump table, the allocator's dword increment,
a logical shift by one, and the Huffman setup's word decrement at
instruction 494,762. The arithmetic right shift at instruction 515,728
reduces RCX from `0x800` to `0x200`. The next instruction stores
`0x200` as a Huffman table entry. Intel KVM independently verifies
these checkpoints.

The prepared image next reaches its first decompressed ELF-byte store.
After 534,175 instructions, the store at `RIP=0x4b807f2` faults on the
unmapped output address `0x1000000`. The Linux IDT entry uses a
long-mode trap gate. The dispatcher stages the error code and saved
state before entering the handler. The guest evaluates a register `SETE`
and installs the missing output mapping in its own page tables. It
returns with `IRETQ` and retries the store, writing `0x7f` on
instruction 534,438. The first four output bytes form the ELF signature
at instruction 534,540. Intel/KVM independently verifies the fault
frame, the new mapping and the resulting bytes.

A reference run continues the original image until the guest
decompressor has written all 62,013,508 bytes of the gzip member.
The output matches independent zlib decompression. The guest then
multiplies the three ELF64 program headers by 56 bytes and executes
`ENDBR64` in the loaded kernel text. USIR and native AArch64 under QEMU
both retire `LEAVE` at `0x1202712`, restoring RSP to `0x3403f20`
and RBP to `0x3403f38`. Both then pass the far return to the next
startup stage and reach `PUSHFQ` at `0x1250ea0` after 779,880,691
guest instructions. Both runners then save `RFLAGS=0x93` at
`0x3403f38` and execute the startup's 16-bit `XOR DI,DI`. They
reach `BT EDX,12` at `0x37b5db4` after 779,880,731 instructions
with matching registers and flags. `BT` clears CF for this EDX value
and preserves ZF. Both runners take the same branch and begin building
the early page tables. They reach `CDQ` at `0x37b5f46` after
779,880,791 guest instructions, then execute `CDQ` and `IDIV R12D`
with matching registers and a quotient and remainder of zero.
Both execute `INC R8D` at `0x37b5f90`, preserve CF and finish a loop
that populates early page tables. They reach the qword `AND` at
`0x37b5fbd` after 779,881,127 guest instructions. The instruction changes
the first targeted entry at `0x343c000` from `0x1e3` to `0x1e2`.
Both runners then reach `CDQE` at `0x37b5ff2` after 779,881,406
guest instructions. With `CDQE` available, they complete the early
paging loop and activate the new CR3 at `0x387a000`. Both reach the
indirect jump through the kernel's high-half entry pointer at
`0x37c82ce` after 779,883,846 guest instructions. The jump loads
`0xffffffff81250d4f` from `0x3a06eb1` under the new CR3.
Both runners fetch and execute the high-half kernel code. The register
`BTS ECX,4` at `0xffffffff81250d5c` sets ECX to `0x30` and puts the
old value of the bit, zero, in CF. It retires at instruction 779,883,852.
The next instruction, `MOV CR4,RCX` at `0xffffffff81250d60`, adds PSE.
The kernel then adds PGE. Both runners retain the sequence `0x20`,
`0x30`, `0xb0` across dispatch boundaries and reach `MOV CR0,RAX` at
`0xffffffff81250e7c` after 779,883,970 guest instructions. Both accept
`CR0=0x80050033` and enter the kernel's C startup. The next stop is
`IMUL RAX,RCX` inside the BSS-clearing routine at `0xffffffff8239d3d1`
after 779,884,030 guest instructions. Both runners then retire the
multiply with RAX zero and CF and OF clear. They complete the
BSS-clearing routine and reach `XOR DIL,0x80` at `0xffffffff837c8b74`
after 780,912,639 instructions. Separate sentinel-filled replays confirm
that the guest clears every byte of the 5,980,160-byte BSS and BRK ranges.
The byte XOR changes RDI from `0xb0` to `0x30`. Linux installs its early
IDT and reading the boot parameters at `0xffff888000090000` raises a
not-present supervisor read fault. Both runners deliver vector 14 with
error code 0. The handler's memory `INC` raises its recursion counter
at instruction 780,916,404. The guest maps `0xffff888000090000` to
physical `0x90000` and executes `IRETQ` on instruction 780,916,583.
Both runners retry the original boot-parameter load successfully on the
next instruction and reach `OR DWORD PTR [RBX+0x4c],2` at
`0xffffffff813ea7c3` after 780,918,256 guest instructions. The OR
writes `2` to `0xffffffff835ba4cc`, which was zero. Both runners
retire `LOCK CMPXCHG QWORD PTR [RBX],RDX` at `0xffffffff823a5920`
on instruction 780,918,606. The qword at `0xffffffff835bc0c0` changes
from zero to `0xffffffff8340e940` with ZF set. Both then reach the
word memory OR at `0xffffffff837f93ad` after 780,918,751 instructions.
That operation sets the low bit of the word at `0xffffffff8378186e`.
Both runners then retire `LOCK INC DWORD PTR [RBX+0x58]` at
`0xffffffff813e966e` on instruction 780,918,838, incrementing the
dword at `0xffffffff835bf4b8` from zero to one. They retire
`LOCK BTS QWORD PTR [RIP+disp32],RAX` at `0xffffffff837ef007` on
instruction 780,920,194 and set the qword at `0xffffffff8377f260`
from zero to one with CF clear and ZF preserved. The next stop is
the GS-relative memory `INC` at `0xffffffff8135430a` after
780,920,530 guest instructions. Both runners then increment the per-CPU
dword at `0xffffffff83c51030` from one to two. They reach the RIP-relative
memory-source `IMUL` at `0xffffffff82399771` after 780,920,548
instructions, in the kernel path that derives time from jiffies. The
checked RAM multiply reads `0xfffedb08` and returns
`0x3d08ba269b4800` with CF and OF clear. Both runners continue into
the early printk formatter and reach `XOR R12B,R12B` at
`0xffffffff8238749d` after 780,920,656 instructions. The byte XOR
clears R12B and sets ZF. Both runners continue decoding the first
`%s` conversion and reach `OR BYTE PTR [RCX],AL` at
`0xffffffff82387509` after 780,920,784 guest instructions. The checked
OR writes back the zero byte and recalculates logical flags. Both
runners copy the `Linux version` banner into the reserved printk
text block and reach `66 90` at `0xffffffff81370a3b`
after 780,925,334 guest instructions. The two-byte NOP preserves
registers and flags. Both runners finalize the first printk record
with sequence zero and length 166. Its text matches the kernel
banner without the trailing newline. They retire memory `SETE` at
`0xffffffff81375e66` on instruction 780,925,479 and write `1` to
`0xffffffff83403c67` with flags unchanged. They retire the byte memory
`SUB` at `0xffffffff81370de4` on instruction 780,925,713 and decrement
the printk byte counter at `0xffffffff83ce1c5a` from one to zero.
Both advance to six finalized printk descriptors and reach
`LOCK OR BYTE PTR [RIP+disp32],2` at `0xffffffff837d0351` after
780,943,188 guest instructions. They retire the instruction and set the
byte at `0xffffffff8377c7bf` from zero to two. The next stop is
`ROL AX,8` at `0xffffffff81270826` after 780,943,230 instructions.
They retire the rotate at 780,943,231 with AX `0x3030`, CF clear
and OF undefined. Both reach the qword memory `BT` at
`0xffffffff81273793` after 780,943,521 guest instructions. Index
`0x191` selects bit 17 of the qword at `0xffffffff8377c7e0`.
Both runners read its zero value into CF at 780,943,522 and reach
`LOCK BTR` at `0xffffffff812737aa` after 780,943,557 instructions.
They retire the reset with CF clear and the selected qword still zero.
Both retire unlocked memory `BTS` at `0xffffffff812737c4` on
instruction 780,943,564 and set bit 17 of the stack qword at
`0xffffffff83403cc8`. They reach `SHR R8B,6` at `0xffffffff82385c67`
after 780,946,150 guest instructions. Both retire the shift at
780,946,151 with R8 `0xffff0a00`, CF clear and ZF set. The USIR
interpreter continues through Linux's jump-label sort and reaches
`2e 2e 2e 31 c0` at `0xffffffff823a5911` after 814,231,109 instructions
with the original boot parameters and 814,231,020 with the three E820
ranges supplied before the kernel copies the zero page. The interpreter
and native runner each resume from both checkpoints, retire the five-byte
instruction, clear RAX and set PF and ZF. AMD64 register XOR accepts
leading CS overrides and an optional following REX prefix within the
15-byte instruction limit. The paged regression also verifies an exact
instruction-fetch fault and retry when this sequence crosses a page.
The interpreter reaches `AND DWORD PTR [RIP+disp32],-2` at
`0xffffffff837c984e` after 817,079,263 instructions with the original
boot parameters. With E820, the interpreter instead reaches the Linux
PCI configuration probe's `OUT DX,EAX` at `0xffffffff82366d06` after
817,080,010 instructions with DX `0xcf8` and EAX `0x80001000`.
From the original checkpoint, both runners retire the dword AND at
817,079,264 and change `0x00008001` to `0x00008000` at `0xffffffff8340e888`.
They reach the same PCI access after 817,080,098 instructions.
With the optional empty PCI configuration controller attached, both runners
write `0x80001000` to `CF8` and read `0xffff` into AX from `CFC`. The
original-parameter replay reaches `CMP AX,0x8086` at `0xffffffff837c99fc`
after 817,080,105 instructions. The E820 replay reaches the same instruction
after 817,080,017 instructions. Both runners preserve RAX `0x8000ffff`
and clear CF and ZF when they retire this comparison. With the original
boot parameters, they then reach `ADD WORD PTR [RAX+0x10],BX` at
`0xffffffff81370e92` after 817,136,461 instructions. With E820, the
same instruction follows 817,137,735 retired instructions.
The compare checkpoints contain eight finalized printk records, ending
at `BIOS-provided physical RAM map:`. Both runners retire the word ADD and
raise the first map record's text length from 55 to 61. The original and
E820 checkpoints next reach `OR BYTE PTR [RAX+0x13],2` at
`0xffffffff81370ea8` after 817,137,960 and 817,139,234 instructions,
respectively. Both runners retire the byte OR and change the record's
metadata byte from `0xc0` to `0xc2`. The E820 replay then finalizes all
three `BIOS-e820` map records. Linux reports usable ranges `0–0x9efff`
and `0x100000–0x4ffffff`, and a reserved range `0x9f000–0xfffff`.
The original boot parameters produce one `BIOS-e801` map record.
Both replays next reach `ADC ESI,0` in the static-call trampoline path
at `0xffffffff812643d6` after 817,141,572 and 817,158,297 instructions,
respectively. Both runners retire the ADD-with-carry with ESI still two
and CF and ZF clear. The next unsupported form is 32-bit
`LOCK CMPXCHG DWORD PTR [RDI],EDX` at `0xffffffff823aaac7`, reached after
818,108,943 instructions with the original parameters and 818,125,668
with E820 in both runners. The locked compare-and-exchange then updates
Linux's `resource_lock` at `0xffffffff83cde090` from zero to `0xff` with
ZF set. Both runners complete registration of `System ROM` and reach
`AND DX,0x80` in the PAT fallback at `0xffffffff812aa4b0`, after
818,155,291 original or 818,164,967 E820 instructions. The word AND
changes `DX` from `0xe0` to `0x80` in both runners. The kernel finishes
the cache-mode update and reaches `AND AL,DL` at `0xffffffff815f3be9`,
after 818,184,673 original or 818,194,361 E820 instructions. Both
runners retire the byte AND with AL zero and PF and ZF set, continue the
memblock scan, and reach `OR AL,0x80` at `0xffffffff837e7a91` after
818,186,252 original or 818,196,047 E820 instructions. The E820 and
initrd replay reaches the same instruction after 818,196,612 instructions.
Both runners retire the accumulator OR with `AL=0x80` and SF set.
The initialization proceeds to `OR AH,1` at `0xffffffff837e7ab2`
after 818,186,293, 818,196,088, or 818,196,653 instructions, respectively.
The byte-group OR then updates AH to `0xff` with PF and SF set. The
replays with E820 build the direct map and switch to CR3 `0x3436000`.
The initrd replay publishes `0xffff888004c00000` and
`0xffff888004c0006f` as `initrd_start` and `initrd_end`, respectively.
The new page tables map the interval to the 111-byte fixture in physical
RAM. The original boot parameters reach Linux's `extend_brk` BUG at
`0xffffffff837c95f3` after 818,933,225 instructions. The alternate RAM
map provides a suitable page-table allocation and passes that branch.
The E820 replays reach `f3 48 0f bc c9` in `_find_first_bit` at
`0xffffffff81ad4bd5` after 820,319,871 guest instructions without initrd
and 820,325,239 with initrd. The AMD64 guest profile leaves BMI1 disabled,
so this encoding executes register BSF. With RCX initially one, both
runners produce RCX zero and clear ZF. Linux assigns both ranges to node
zero and allocates `NODE_DATA(0)`. In `sparse_buffer_alloc`, both runners
then reach `DIV RDI` at `0xffffffff8162ea36` after 821,923,487 instructions
without initrd and 821,929,246 with it. The initrd replay allocates the
vmemmap buffer at `0x04a00000`, ending at the reserved initrd page.
Both runners divide `RDX:RAX` by `0x1000` and get remainder `0xfff`.
The quotient points into the buffer for that boot configuration. Linux
then maps all 512 backing pages for the first SPARSEMEM section and
reaches `LOCK ADD QWORD PTR [RIP+disp32],RDI` at `0xffffffff8158e81d`
after 822,221,877 or 822,227,636 instructions, respectively. Both runners
increment `nr_memmap_boot_pages` from zero to 512 and then reach a locked
byte AND at `0xffffffff837e83c2` after 822,222,052 or 822,227,811
instructions, respectively. Both runners retire two locked byte ANDs in
`paging_init`, clearing node zero in the `N_MEMORY` and `N_NORMAL_MEMORY`
masks before setting up zones. They reach `OR QWORD PTR [RSI],RAX` at
`0xffffffff81acb86a` after 822,258,108 E820 instructions or 822,263,867
with initrd.
The later boot profiles continue through debug-register initialization
to `LOCK XADD QWORD PTR [RDI],RAX` at `0xffffffff8135f853`, after
824,273,025 instructions with E820 or 824,278,799 with E820 and the
209-byte smoke initramfs. Both runners retire the checked System RAM
operation with `dmar_global_lock` changed from one to zero, RAX set to one,
and RFLAGS `0x57`. They reach `OR R14B,CL` at `0xffffffff812dc39c`
after 824,293,474 or 824,299,248 instructions, respectively.
Both runners keep R14 unchanged and set PF and ZF when executing
`OR R14B,CL` during page allocator CPU-hotplug registration. The next
stop is `XOR BYTE PTR [R12+0x50],0x06` at `0xffffffff82392ead`, after
824,294,499 E820 or 824,300,273 initramfs instructions.
Both runners retire this byte XOR inside `insn_get_prefixes`, changing
the local operand width from four to two when Linux decodes `66 90`.
They next reach `ADD BYTE PTR [R12+5],1` at `0xffffffff82392e4d` after
824,294,503 or 824,300,277 instructions, respectively.
Both runners increment the prefix counter byte from zero to one and
continue to `BTR QWORD PTR [RAX],13` at `0xffffffff815ebb48` after
824,511,048 E820 instructions or 824,516,887 with the smoke initramfs.
This stop is in `__free_pages_core`, where Linux clears the reserved
bit in page descriptors before passing a block to the page allocator.
[WSL Linux release of early pages](https://github.com/microsoft/WSL2-Linux-Kernel/blob/linux-msft-wsl-6.18.33.2/mm/page_alloc.c#L1519-L1549).
[WSL Linux instruction prefix decoder](https://github.com/microsoft/WSL2-Linux-Kernel/blob/linux-msft-wsl-6.18.33.2/arch/x86/lib/insn.c#L116-L153).
[WSL Linux page allocator CPU-hotplug registration](https://github.com/microsoft/WSL2-Linux-Kernel/blob/linux-msft-wsl-6.18.33.2/mm/page_alloc.c#L5885-L5903).
[WSL Linux DMAR detection](https://github.com/microsoft/WSL2-Linux-Kernel/blob/linux-msft-wsl-6.18.33.2/drivers/iommu/intel/dmar.c#L863-L890).
[WSL Linux paging and zone initialization](https://github.com/microsoft/WSL2-Linux-Kernel/blob/linux-msft-wsl-6.18.33.2/arch/x86/mm/init_64.c#L787-L800).
[WSL Linux accounting for boot metadata pages](https://github.com/microsoft/WSL2-Linux-Kernel/blob/linux-msft-wsl-6.18.33.2/mm/vmstat.c#L981-L995).
[Intel SDM, BMI1-disabled BSF fallback](https://cdrdv2-public.intel.com/835757/325383-sdm-vol-2abcd.pdf#page=1459).
[WSL Linux sparse memory buffer allocation](https://github.com/microsoft/WSL2-Linux-Kernel/blob/linux-msft-wsl-6.18.33.2/mm/sparse.c#L414-L450).
[WSL Linux early page allocator](https://github.com/microsoft/WSL2-Linux-Kernel/blob/linux-msft-wsl-6.18.33.2/arch/x86/mm/init.c#L117-L148).
[WSL Linux CR4 and PTE mask initialization](https://github.com/microsoft/WSL2-Linux-Kernel/blob/linux-msft-wsl-6.18.33.2/arch/x86/mm/init.c#L201-L228).
[WSL Linux memblock filtering](https://github.com/microsoft/WSL2-Linux-Kernel/blob/linux-msft-wsl-6.18.33.2/mm/memblock.c#L1075-L1087).
[WSL Linux PAT fallback](https://github.com/microsoft/WSL2-Linux-Kernel/blob/linux-msft-wsl-6.18.33.2/arch/x86/mm/pat/memtype.c#L197-L208).
[WSL Linux ROM resource registration](https://github.com/microsoft/WSL2-Linux-Kernel/blob/linux-msft-wsl-6.18.33.2/arch/x86/kernel/probe_roms.c#L218-L224).
[WSL Linux static-call trampoline path](https://github.com/microsoft/WSL2-Linux-Kernel/blob/linux-msft-wsl-6.18.33.2/arch/x86/kernel/static_call.c#L131-L143).
[Intel SDM, segment overrides in 64-bit mode](https://cdrdv2-public.intel.com/843820/325462-sdm-vol-1-2abcd-3abcd-4-1.pdf#page=74).
[WSL Linux jump-label initialization](https://github.com/microsoft/WSL2-Linux-Kernel/blob/linux-msft-wsl-6.18.33.2/kernel/jump_label.c).
[Intel SDM, rotate count and flags](https://cdrdv2-public.intel.com/789581/325383-sdm-vol-2abcd.pdf#page=1263).
[WSL Linux printk ring buffer](https://raw.githubusercontent.com/microsoft/WSL2-Linux-Kernel/linux-msft-wsl-6.18.33.2/kernel/printk/printk_ringbuffer.c).

The System runner dispatches scalar AMD64 `IN` and `OUT` in CPL0 through
the optional `SkrX64SystemConfig.port_io` callback. Port numbers come from
DX or an unsigned immediate byte. Transfers use one, two or four bytes.
A rejected transaction leaves the instruction unretired and reports the
port, width and callback status. Bind `skr_x64_empty_pci_config_access`
to a zero-initialized `SkrX64EmptyPciConfig` to model legacy PCI
configuration mechanism 1 with an empty bus. Enabled data cycles to
absent functions return one bits across the transfer width and discard
writes. The caller owns the address latch across runner invocations and
can dispatch unclaimed cycles to other guest devices. This single-vCPU
profile uses CPL0 port permissions. String I/O, I/O permission bitmaps,
and real PCI functions remain outside this profile.
[Intel register semantics for CF8 and CFC](https://www.intel.com/content/dam/doc/datasheet/e8501-chipset-north-bridge-datasheet.pdf#page=56).

The split-ring implementation validates descriptor chains and checked RAM
permissions before dispatching a device handler. It handles 16-bit index
rollover and can report an interrupt request after publishing a used record.
The read-only block backend implements `VIRTIO_BLK_T_IN`. VirtIO-MMIO v2
negotiates `VERSION_1` and `RO`, handles 64-bit queue addresses, gates queue
service on `DRIVER_OK` and exposes the interrupt level and acknowledgment.
The test guest builds its own descriptors and queue in RAM above 4 GiB,
reads a 512-byte sector, and acknowledges the used-buffer interrupt.
The integration test also runs with AArch64-generated CPU blocks under QEMU
and nonidentity linear mappings for code, RAM, VirtIO and the local APIC.
VirtIO descriptors contain physical DMA addresses. [OASIS VirtIO 1.3](https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html).

The xAPIC models a single vCPU with fixed edge vectors, TPR/PPR priority,
pending IRR bits, in-service ISR bits and EOI through a physical MMIO page.
A synchronous host router can submit a vector at dispatcher boundaries.
The system test observes the VirtIO assertion and routes it to the local APIC.
The runner accepts the vector when IF permits delivery and enters the guest's
handler. The handler observes ISR, acknowledges VirtIO, writes EOI and
executes IRETQ. Level-triggered routing, LAPIC timers and interprocessor
interrupts remain separate work. [Intel SDM, volume 3A](https://www.intel.com/content/www/us/en/content-details/874249/intel-64-and-ia-32-architectures-software-developer-s-manual-volume-3a-system-programming-guide-part-1.html).

`SkrX64SystemConfig.interrupt_source` selects a serialized external IRQ
controller for delivery. A source-only machine may omit the local APIC.
The runner checks IF and the STI shadow before asking for a vector. An
observational `peek` offers the vector, and `accept` claims it only after
the runner has checked the IDT, stack and frame writes. A rejected claim
leaves the frame, paging bits and CPU state intact for retry. The same
vector can be delivered again after IRETQ without a LAPIC EOI. The
router receives a null LAPIC pointer on a source-only machine. The
regression uses a deterministic test controller and covers HLT wakeup,
failed entry and repeated interrupts.

`skr_x64_run_system` accepts an initial IDTR and CS/SS from the caller.
The prepared profile starts at ring 0. An active GDT also permits a saved
ring-3 state. LIDT reads a ten-byte descriptor from paged RAM and preserves the
loaded limit and canonical base across calls. It handles 64-bit interrupt
gates and can switch to a stack selected by IST. Entry aligns RSP down to
16 bytes and stages the five-qword RIP, CS, RFLAGS, original RSP and SS frame
before accepting the vector. A failed gate or stack check leaves the vector
pending and the frame untouched. IRETQ checks and restores that frame without
acknowledging the local APIC. Undefined arithmetic flags are written as
zero when represented in a concrete frame. [Intel SDM, 64-bit stack
frame](https://cdrdv2-public.intel.com/874240/325462-090-sdm-vol-1-2abcd-3abcd-4.pdf#page=3355).

LGDT and SGDT load and store a ten-byte descriptor-table operand in
paged RAM. LGDT preserves the canonical base and inclusive limit across
execution calls. SGDT checks both pages and all paging-entry changes
before publishing a split store. With an active GDT, `REX.W FF /5` reads a
ten-byte far pointer from paged RAM and loads CS and RIP. Register-direct
`MOV SS, r16` loads SS at CPL0 and blocks delivery until the following
instruction retires. Register-direct `MOV r16/r32/r64, Sreg` reads each
of ES, CS, SS, DS, FS and GS.
CS must describe present nonconforming 64-bit code. SS accepts present
writable data or a null selector at CPL0. IRQ and #PF entry load the code
selector from the gate. IRETQ checks and restores the saved selectors.
The CPU state preserves CS and SS across execution calls. Setting a clear
descriptor Accessed bit preflights write access to its full eight-byte
span, then publishes the bit together with paging effects. Failed validation
preserves the current selectors, frame and descriptor bytes.
[Intel SDM, instruction reference](https://www.intel.com/content/www/us/en/content-details/858444/intel-64-and-ia-32-architectures-software-developer-s-manual-combined-volumes-2a-2b-2c-and-2d-instruction-set-reference-a-z.html).

Register-direct MOV loads DS, ES, FS and GS at CPL0 and CPL3. Non-null GDT
selectors use the cached permissions and base of a present data or readable
code descriptor. A null selector skips the table and preserves its visible
RPL bits. On explicit null loads this Intel-style profile clears the active
FS or GS base. On IRETQ to CPL3 it clears unusable visible data selectors
while preserving the active FS and GS bases. These two cases were replayed
on Intel through KVM. [Intel SDM, MOV](https://cdrdv2-public.intel.com/929354/253667-093-sdm-vol-2b.pdf#page=39) ·
[Intel SDM, IRETQ](https://cdrdv2-public.intel.com/929353/253666-093-sdm-vol-2a.pdf#page=613).

Register-direct LTR loads the selector and caches the 64-bit TSS base and
effective limit from a 16-byte GDT descriptor. It preflights the descriptor
read and write before setting Busy and changing TR. Register-direct STR
reads the visible selector to a 16-, 32- or 64-bit register. The full TR
persists across calls. [Intel SDM, LTR](https://cdrdv2-public.intel.com/874240/325462-090-sdm-vol-1-2abcd-3abcd-4.pdf#page=1276).

An interrupt or trap gate with IST 1–7 reads the current stack pointer from
the cached TSS base, checks it, and saves the interrupted SS:RSP on that
stack. Both gate types save the incoming flags and clear live TF, NT and
RF. An interrupt gate clears live IF. A trap gate preserves IF.
The live SS is preserved at the same privilege level. A replay on an Intel
Core processor through KVM checked both a software gate and an injected IRQ.
For entry from CPL3 to CPL0, a gate with IST zero selects TSS.RSP0, and
the live kernel SS becomes null. A nonzero IST takes precedence over RSP0.
The runner stages the frame, descriptor and paging effects before accepting
the interrupt. A failed TSS read or stack check leaves the vector pending.
[Intel SDM, flags on gate entry](https://cdrdv2-public.intel.com/835781/325462-sdm-vol-1-2abcd-3abcd-4.pdf#page=3296).
[AMD64 Architecture Programmer’s Manual, volume 2](https://www.amd.com/content/dam/amd/en/documents/processor-tech-docs/programmer-references/24593.pdf#page=100).

A kernel IRETQ frame can restore CPL3 with present long-mode code and
writable stack descriptors from the active GDT. CS and SS must both select
ring 3, and the saved RIP and RSP must be canonical. The next guest fetch
and data accesses use U/S permissions at every level of the page walk.
IDT, GDT, TSS and the kernel frame use supervisor permissions. An unprefixed
System `PUSH` writes a checked qword from a register or sign-extended
immediate. Direct near `CALL` writes the following RIP before transferring
control. Near `RET` consumes the return qword at either supported CPL.
Same-ring CPL0 `RETFQ` consumes two qwords for RIP and CS and uses the
low 16 bits of the selector. The stack and GDT checks complete before
publishing the new `RIP`, `RSP` and `CS`.
[Intel SDM, PUSH](https://cdrdv2-public.intel.com/929354/253667-093-sdm-vol-2b.pdf#page=530) ·
[Intel SDM, RET](https://cdrdv2-public.intel.com/929354/253667-093-sdm-vol-2b.pdf#page=584).
The existing CPL0 synthetic fixtures can still use their RET completion.
Recognized privileged instructions in user code stop with a privilege
diagnostic before retiring. The profile assumes UMIP and IOPL are zero.
[Intel SDM, 64-bit interrupt stack frame](https://cdrdv2-public.intel.com/874240/325462-090-sdm-vol-1-2abcd-3abcd-4.pdf#page=3355).

The guest can read and write EFER, STAR, LSTAR and FMASK at CPL0.
EFER reports already-active long mode and the current NXE bit. If the
initial paging configuration supports NX, the guest can change NXE with
WRMSR. A successful change clears native blocks and persists across calls.
A set NX page bit denies instruction fetch when NXE is active and counts
as reserved when NXE is clear. Long mode stays active. SYSCALL saves the next
RIP in RCX and the modeled flags in R11 with RF clear. It masks active flags
through FMASK and enters CPL0 using the guest LSTAR and STAR values. SYSRETQ
checks the canonical RCX target, restores flags from R11 within the modeled
mask, and installs the CPL3 selectors derived from STAR. The instructions
preserve RSP and make no stack frame. The guest handler chooses any stack
change and implements the ABI. The bounded user context requires an active
GDT, which SYSRETQ does not read. [Intel SDM, SYSCALL and SYSRET](https://cdrdv2-public.intel.com/929354/253667-093-sdm-vol-2b.pdf#page=708).

The guest can read and write IA32_FS_BASE, IA32_GS_BASE and
IA32_KERNEL_GS_BASE through privileged RDMSR and WRMSR. A noncanonical
write leaves the current base intact. SWAPGS exchanges GS and its
kernel backup at CPL0. SYSCALL and SYSRETQ preserve these bases, so the
guest can use SWAPGS at both ends of a kernel entry.

The System decoder accepts one FS or GS prefix for scalar dword and qword
ModR/M memory MOV, including SIB and RIP-relative addressing. The
dispatcher adds the live segment base modulo 2^64 and checks the resulting
linear span with the current page permissions. Each translated instruction
uses the staged operand at offset zero, so a change of segment base needs
no recompilation. [Intel SDM, 64-bit segmentation](https://cdrdv2-public.intel.com/868137/325462-089-sdm-vol-1-2abcd-3abcd-4.pdf#page=3201) · [Intel SDM, SWAPGS](https://cdrdv2-public.intel.com/874240/325462-090-sdm-vol-1-2abcd-3abcd-4.pdf#page=1981).

CPUID is available at CPL0 and CPL3. The synthetic vendor is
`SkrillexCPU!`, with basic range through leaf 7 and extended range through
`0x80000008`. Leaf 1 reports MSR access and the prepared PAE paging
profile with PGE and conditional moves. Leaf 7 and unmodeled leaves
return zero. Extended leaf
`0x80000001` reports SYSCALL and long mode. NX and 1 GiB page support
come from the initial guest paging configuration. Changing NXE leaves
the reported NX capability intact. Leaf `0x80000008` reports the
configured physical width and a 48-bit linear width. Replies use EAX, EBX,
ECX and EDX and zero-extend each output. No host capabilities are queried.
[Intel SDM, CPUID](https://cdrdv2-public.intel.com/929353/253666-093-sdm-vol-2a.pdf#page=321) · [AMD, extended address-size leaf](https://www.amd.com/content/dam/amd/en/documents/processor-tech-docs/programmer-references/56255_OSRR.pdf#page=68).

A fetch or operand page fault updates CR2 and enters IDT vector 14 with the
faulting RIP, an error code before the usual frame and RF set in the saved
RFLAGS. The guest can read CR2 with MOV r64,CR2, repair the mapping, advance
RSP past the error code and retry the instruction through IRETQ. A fault
while the page-fault handler is active stops with diagnostics and preserves
the first frame. A failure during delivery also preserves the original
paging diagnostics. [Intel SDM, page fault](https://cdrdv2-public.intel.com/843856/253668-sdm-vol-3a-dec-24.pdf#page=145), [Intel SDM, saved RF](https://cdrdv2-public.intel.com/843857/253669-sdm-vol-3b-dec-24.pdf#page=153).

### Legacy Linux console and timer devices

The caller-owned legacy platform now includes a transactional dual 8259 PIC,
8254 PIT channels 0 and 2, and a polling COM1-compatible 16550 UART. The PIC
implements initialization, masking, edge/level inputs, priority, cascade,
acknowledgement, EOI and ELCR ports through the generic interrupt-source
contract. The PIT supports deterministic channel-0 IRQ0 delivery and the
channel-2 gate/output behavior used by Linux timer calibration. The UART owns
ports `0x3f8..0x3ff`, always reports an empty transmitter and records THR
writes in a caller-provided bounded byte transcript. It allocates no storage,
performs no host I/O and reports transcript overflow explicitly.

The `x64-pit-hlt-wake` regression executes `STI; HLT`, advances the PIT to
its programmed deadline, accepts IRQ0 through the PIC, executes the guest EOI
handler and returns through IRETQ before the next HLT. The device and wake tests
run on native x86-64 and under QEMU AArch64. This proves the portable virtual
device path; it is not by itself evidence of Linux userspace or physical
Nintendo Switch execution.

CLI, STI, HLT, IRETQ, LIDT, LGDT, SGDT, LTR, STR, segment and control-register
operations, and the fast system-call instructions use the portable dispatcher.
Guest handler code uses
the normal USIR or AArch64 path between checked device accesses. MOV SS and
an STI that sets IF from zero defer pending interrupts until after the next
instruction, including across a budget stop. HLT preserves the next RIP
and waits for an eligible interrupt. These controls consume one instruction each. Interrupt and
exception entry consume zero. The serialized state can be resumed with a
new budget or after the caller raises a vector. Other exception vectors,
asynchronous multiprocessor timing and intermediate rings are outside this
profile.

## Offline entry compilation

```sh
make host x64-fixtures
build/skrillex --prepare-x64 build/SkrillexX64-test.exe entry.skraot
build/skrillex --verify-x64-aot build/SkrillexX64-test.elf entry.skraot
```

The two fixture containers share the same entry address and first block.
The artifact binds the version and ABI, guest address, exact decoded
source, instruction count and emitted bytes. The CLI creates a new file.
Verification compares it with a fresh lift, optimization and emission. The
runtime currently executes freshly emitted blocks from its in-memory JIT
cache. This gate establishes reproducibility of the saved block. Trusted
reuse and measured installation-time benefit remain unverified.

The existing offline learned bitwise pass proposes transformations. Its
independent truth-table proof prevents unverified proposals from becoming
optimization rules. USIR, architectural effects and device protocols retain
deterministic semantics.

## Platform and dependency choices

Use an x86/AMD64 compatibility profile whose CPU features can be enabled
from verified ISA evidence. Silvermont/Airmont gives a baseline for test
selection. Cortex-A57 and Tegra X1 GM20B define the first measured target.
GeForce 830M is a Maxwell-era compatibility reference. VirtIO device profiles
express interfaces and capabilities. An independent
guest driver can use those interfaces while the host selects its own hardware
oriented backend. GPU performance should come from the available host GPU
and measured pipelines.

| Component | Role and portability |
|---|---|
| deko3d and UAM | Keep the existing Switch-specific submission and offline Maxwell compilation adapters. The three Switch smoke applications cover dispatch, readback and triangle presentation. [deko3d](https://github.com/devkitPro/deko3d) · [UAM](https://github.com/devkitPro/uam). |
| Linux DRM/KMS, Mesa and Nouveau/NVK | Linux is an independent host target for GPU submission and presentation. NVK uses the Linux kernel interface. Its documented NVIDIA generation range alone gives no execution evidence for this Switch software stack. Review any shader compiler extraction independently of the kernel driver. [DRM/KMS](https://docs.kernel.org/gpu/drm-kms.html) · [NVK](https://docs.mesa3d.org/drivers/nvk.html). |
| envytools | Use public register and instruction documentation for Maxwell investigations and comparison with emitted code. Review per-file licensing before importing implementation or generated tables. [envytools](https://envytools.readthedocs.io/en/latest/). |
| VirtIO-GPU, VirGL and Venus | Keep the guest protocol above host drivers. VirGL targets a host OpenGL renderer. Venus transports Vulkan through a host renderer with platform prerequisites. Each path needs a real queue-to-renderer round trip with compatibility tests. [VirtIO GPU specification](https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html) · [VirGL](https://docs.mesa3d.org/drivers/virgl.html) · [Venus](https://docs.mesa3d.org/drivers/venus.html). |
| QEMU, OVMF and SeaBIOS | Use QEMU as an external system reference. Select a pinned firmware and reproducible guest image once reset, MMU, interrupt and bus prerequisites exist. QEMU has GPLv2 licensing, so inspect exact file terms before incorporating code. [QEMU system emulation](https://www.qemu.org/docs/master/system/introduction.html) · [QEMU license](https://www.qemu.org/docs/master/about/license.html) · [OVMF](https://github.com/tianocore/edk2/tree/master/OvmfPkg) · [SeaBIOS](https://www.seabios.org/). |

These are component candidates and architecture references. Current builds
retain their existing verified dependencies and accompanying notices.
