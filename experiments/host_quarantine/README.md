# Host-only instruction rollback probe

From the repository root, with the libx86emu 3.5 headers and library available:

    cc -std=c11 -O2 -Wall -Wextra -Werror -Iinclude experiments/host_quarantine/check.c source/machine.c -lx86emu -o /tmp/skr-quarantine
    timeout 4 /tmp/skr-quarantine

The measurements used upstream 41aaa2f246d362f6d7dea262052a43141743ead2
with the separate CR0.ET fix. Neither fixture writes CR0. Both ran on
x86-64 Linux and in a static AArch64 Linux build under qemu-aarch64.
For that cross-build GCC 14.2 used the same external abort-on-host-port
bindings as the earlier portability probe. No library source is bundled.

The documented x86emu_clone API creates a disposable machine. Each trial
maps private RAM and shared RX fixture bytes through SkrMachine. A one-step
instruction budget and the callback's refusal flag control commit. The test
compares the entire live x86 register structure and both separately allocated
MSR arrays before and after discarding a failed trial. This includes hidden
segment caches. For PUSHAD one complete stack write reaches private RAM
before the second push fails. Live RAM retains the earlier MOV result.

Scope: single-threaded, RAM only, fixed mappings, two ordinary store
instructions, no irreversible callbacks. This probe does not implement a
general retirement detector for exceptions, interrupts, REP or I/O.
Upstream api.c copies pointer-valued fields such as the private context;
decode.c reinitializes disasm_ptr and default_seg at the next decode.
The trial installs its own context before execution. The source audit and
tests establish isolation at these instruction boundaries only; they do not
establish portable serialization of an arbitrary running emulator.
