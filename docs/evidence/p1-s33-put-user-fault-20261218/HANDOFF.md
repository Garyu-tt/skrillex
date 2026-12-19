# S33 terminal uaccess fault: bounded static finding

Root's final S33 record reports status 10 (`guest page fault`), accounting_fault=0, 2,211,316,985 retired instructions, 277,037 calls, and 4416.775373679 elapsed seconds. The process exited with raw status 3 at 2026-12-18T22:41:42Z. Both W+X checks passed (last guest 228.077959 s); the kernel announced `Run /init` at 228.088268 s. This is an init execution attempt inside the kernel, not proof of a userspace instruction.

## Exact original instruction and recovery

RIP `ffffffff821f2f9d` is `__put_user_8+0xd`: bytes `48 89 01`, AT&T `mov %rax,(%rcx)`, an eight-byte user-memory store. The reported fault address is `000071c5c4d7a068`.

The sealed Ubuntu exception table contains entry `ffffffff82e4a64c`, bytes `51893aff80893aff03000000`. Relative decoding yields this exact fault address, fixup `ffffffff821f2fd0`, and type 3 (`EX_TYPE_UACCESS`). The fixup sets ECX=-14 (`EFAULT`) at `ffffffff821f2fd3` and returns. A valid demand fault instead enters Linux's page-fault handling and retries after resolution. The stopped MOV is supported; replacing guest uaccess is not a solution.

## Exact return-path limitation

Original `asm_exc_page_fault` at `ffffffff82400ba0` calls `error_entry`, adopts its returned pt_regs pointer, calls `exc_page_fault`, then jumps to `error_return`.

Normal CPL0 `error_entry` returns the existing frame pointer at `ffffffff824016e5`. `error_return` at `ffffffff82401750` chooses `restore_regs_and_return_to_kernel` at `ffffffff82401265`: pop saved registers, skip orig_ax, IRET at `ffffffff8240128c`. This retains the original hardware frame unless the separate LDT/ESPFIX return path applies.

CPL3 entry or explicit bad-IRET recovery instead uses `sync_regs` at `ffffffff8226a560`, which can copy 21 qwords. PTI's user return copies a frame onto its trampoline at `ffffffff824011fd..82401218`. These real paths do not establish that ordinary init-time CPL0 uaccess used a copied supervisor frame.

## Translator hypothesis and missing evidence

Current/native04 `deliver_page_fault` updates CR2, then refuses another PAGE_FAULT while private `page_fault_active` is set. Its same-CPL IRET reset requires the original saved frame address; validated outer-ring IRET/SYSRET clears separately. SSE lane owns a focused before/after guest witness. Root/SSE are checking the exact final dispatch path.

A copied supervisor frame, task switch, or later nested fault differs from failure while delivering an exception. Clearing the flag on every supervisor IRET would also need to preserve IRQ returns into an outer handler. See Intel SDM Vol3A #DF rules in [the official manual](https://cdrdv2-public.intel.com/825743/325462-sdm-vol-1-2abcd-3abcd-4.pdf).

S33's final latch, RSP, CR2/error and delivery fields were not captured. Why this run retained/refused its page-fault context is still a hypothesis. No unchanged reboot, live checkpoint or guest patch was performed.

## Evidence

`diagnosis.json` contains root-reported observations and exact original ELF/System.map seals. `kernel-windows.json` preserves bounded original bytes, addresses, hashes and the exception entry. Boot alternatives may patch return thunks; the ELF is not represented as a current RAM dump.

Upstream v6.8 explanatory files remain at `/workspace/scratch/2c4a84bc3181/s33-fault-primary-20261218`; disassembly is at `/workspace/scratch/2c4a84bc3181/s33-return-windows`. Exact Ubuntu evidence is the sealed original ELF, not an assumption of source identity with upstream.
