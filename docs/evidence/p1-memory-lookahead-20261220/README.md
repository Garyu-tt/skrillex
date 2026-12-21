# Comparing a memory boundary in the dense native cache

An optional build flag `-DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1`
applies only to the dense fixed cache. No preset, boot image or running
Switch process uses it. Unguarded comparisons of only the consumed bytes
would permit a changed following instruction to enter the preceding block.

## What must match

The lifter marks MEMORY_BOUNDARY when it has already lifted one or more
instructions and the next decoded instruction accesses memory. The latter
starts a separate block. Its valid encoding is at most 15 bytes. With the
same virtual PC, system mode, and compatible instruction limits, compare
the complete consumed prefix plus 15 fresh bytes beginning at the stop
offset. The extra bytes cover the successfully decoded next instruction.
The count must remain strictly below both limits. Both the old and new
views must be long enough. A short page walk or a byte change returns to
the full lookup. INPUT_END and UNSUPPORTED still use the full path.

The existing permission walk, guest retirement, data checks, publication,
execution lease, PE check, and synchronization stay in place. Only bytes
of instructions actually executed are used to stage accessed bits. On a
pending page-table update the runner restores the original executable
span before setting A, then uses the existing post-update comparison.
The full_fetches diagnostic counts ordinary fallback fetches and excludes
additional walks made while applying A updates.

## Synthetic checks

On a warm INC EAX followed by MOV ECX,[RBX] the ordinary path requests a
960-byte executable view for INC and a 2-byte view for MOV. The experiment
requests 17 plus 2. On 128 identical pairs the actual RAM span wrapper
counted 123136 versus 2432 bytes. Both paths reused all 256 blocks.
These are requested lengths in this fixture, with no assumption about
physical memory traffic or wall time. The 220639811 full hits in the
[physical G04 first-prompt sample](https://github.com/Garyu-tt/exoboot/commit/bfc59d7c0c02b381060e05ebb25536858d04e109)
include other stop reasons. The eligible fraction is unknown.

The alias case places a page table entry at PC+24 outside the 17-byte
comparison. When A was clear in a warm entry, shortening the comparison
without restoring the span before applying A produced two native interrupt
polls against three reference polls. The corrected path must retry once,
keeping all three polls. With A already set both require two polls.
The test counts actual route callbacks without injecting a physical IRQ.

Run the suite from the repository root with the GNU AArch64 cross
compiler and QEMU user mode.

```sh
python3 -B tests/check_x64_memory_lookahead.py
```

The matrix covers two and four ways with diagnostics on, then repeats
the experiment with diagnostics off. Tests compare generated AArch64
to the USIR reference for registers, flags, TSC, RIP, retirement, RAM,
page tables and faults. Cases include changed ModR/M, exact spans from
4 through 17 bytes, reduced budget, executable aliases, and unavailable
or non-executable next pages both inside and beyond the executed bytes.
See [the selected output](results.txt).
