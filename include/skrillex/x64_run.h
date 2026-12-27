/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKRILLEX_X64_RUN_H
#define SKRILLEX_X64_RUN_H

#include "skrillex/native_code.h"
#include "skrillex/machine.h"
#include "skrillex/x64_interrupt.h"
#include "skrillex/x64_lapic.h"
#include "skrillex/x64_mmu.h"
#include "skrillex/x64_syscall.h"
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
#include "skrillex/x64_fixed_cache_stats.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum SkrX64RunMode {
    SKR_X64_RUN_REFERENCE = 0,
    SKR_X64_RUN_NATIVE
} SkrX64RunMode;

typedef enum SkrX64RunStatus {
    SKR_X64_RUN_OK = 0,
    SKR_X64_RUN_INVALID_ARGUMENT,
    SKR_X64_RUN_NATIVE_UNAVAILABLE,
    SKR_X64_RUN_OUT_OF_MEMORY,
    SKR_X64_RUN_INVALID_PC,
    SKR_X64_RUN_UNSUPPORTED_GUEST,
    SKR_X64_RUN_BUDGET_EXHAUSTED,
    SKR_X64_RUN_TRANSLATION_FAILED,
    SKR_X64_RUN_EXECUTION_FAILED,
    SKR_X64_RUN_MEMORY_FAULT,
    SKR_X64_RUN_PAGE_FAULT,
    SKR_X64_RUN_INTERRUPT_FAULT,
    SKR_X64_RUN_HALTED,
    SKR_X64_RUN_PRIVILEGE_FAULT,
    SKR_X64_RUN_SYSCALL_FAULT,
    SKR_X64_RUN_DIVIDE_FAULT, /* Divide error recurred without retiring an instruction. */
    SKR_X64_RUN_PORT_IO_FAULT,
    SKR_X64_RUN_CLOCK_FAULT, /* External time provider failed; no guest exception. */
    SKR_X64_RUN_SYSTEM_CALL /* Only with SkrX64SystemConfig.host_syscalls. */
} SkrX64RunStatus;

typedef struct SkrX64RunResult {
    UsirMachine machine;
    uint64_t guest_pc;
    size_t instructions;
    size_t native_blocks;
    size_t cache_hits; /* Reused reference or native translations that executed. */
    size_t invalidated_blocks;
    size_t cache_flushes; /* whole-cache drops, counted even when already empty */
    size_t mmio_accesses;
    uint64_t memory_address;
    uint8_t memory_width;
    unsigned stop_opcode;
    UsirStatus ir_status;
    SkrNativeCodeStatus native_status;
    SkrMachineStatus memory_status;
    SkrX64MmuStatus mmu_status;
    SkrX64MmuResult mmu;
    SkrX64InterruptStatus interrupt_status;
    SkrX64InterruptResult interrupt;
    size_t interrupt_entries;
    size_t interrupt_returns;
    unsigned interrupt_vector; /* Latest vector considered for entry. */
    size_t exception_entries;
    size_t cr3_writes;
    SkrX64SyscallStatus syscall_status;
    size_t syscall_entries;
    size_t syscall_returns;
    size_t port_io_accesses; /* Successfully retired scalar IN/OUT instructions. */
    SkrMachineStatus port_io_status; /* Status of the last attempted port transaction. */
    uint16_t port_io_port;
    uint8_t port_io_width;
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
    SkrX64FixedCacheStats fixed_cache;
#endif
} SkrX64RunResult;

#ifdef SKR_LINUX_DIRECT_PROGRESS
/* Diagnostic-only observer. It is called from the serialized runner loop and
 * must not mutate the runner result or guest state. */
typedef void (*SkrX64ProgressObserver)(
    void *context, const SkrX64RunResult *result, size_t loop_iterations);

typedef struct SkrX64ProgressSchedule {
    size_t last_instructions;
    size_t last_loop_iterations;
} SkrX64ProgressSchedule;

static inline int skr_x64_progress_due(
    SkrX64ProgressSchedule *schedule, size_t instructions,
    size_t loop_iterations, size_t instruction_interval,
    size_t loop_interval) {
    if (!schedule || instructions < schedule->last_instructions ||
        loop_iterations < schedule->last_loop_iterations)
        return 0;
    const int due =
        (instruction_interval &&
         instructions - schedule->last_instructions >= instruction_interval) ||
        (loop_interval &&
         loop_iterations - schedule->last_loop_iterations >= loop_interval);
    if (due) {
        schedule->last_instructions = instructions;
        schedule->last_loop_iterations = loop_iterations;
    }
    return due;
}
#endif

#define SKR_X64_SYSTEM_DEFINED_FLAGS ((UINT64_C(1) << USIR_FLAG_COUNT) - 1)
#define SKR_X64_SYSTEM_RFLAGS_ID (UINT64_C(1) << 21)
#define SKR_X64_SYSTEM_RFLAGS_MASK (UINT64_C(0xed7) | SKR_X64_INTERRUPT_RFLAGS_RF | SKR_X64_SYSTEM_RFLAGS_ID)

#define SKR_X64_MSR_TSC UINT32_C(0x10)
#define SKR_X64_MSR_FS_BASE UINT32_C(0xc0000100)
#define SKR_X64_MSR_GS_BASE UINT32_C(0xc0000101)
#define SKR_X64_MSR_KERNEL_GS_BASE UINT32_C(0xc0000102)

typedef struct SkrX64SegmentBases {
    uint64_t fs;
    uint64_t gs;
    uint64_t kernel_gs;
} SkrX64SegmentBases;

/* Only inactive guest breakpoint state. Zero initialization yields reset DR6/DR7. */
typedef struct SkrX64DebugState {
    uint64_t address[4];
    uint32_t status;  /* Writable bits only; fixed one bits are synthesized. */
    uint32_t control; /* No breakpoint enables or general-detect bit. */
} SkrX64DebugState;

/* The baseline tracks x87 control state. The diagnostic profile additionally
 * saves the physical register stack and implements a subset of x87 operations. */
typedef struct SkrX64X87Environment {
    uint16_t control;
    uint16_t status;
    uint16_t tag;
    unsigned initialized;
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    uint32_t ip_offset, ip_selector_opcode, operand_offset;
    uint16_t operand_selector;
    uint8_t physical_registers[8][10];
#endif
} SkrX64X87Environment;

typedef struct SkrX64SystemState {
    uint64_t registers[16];
    uint64_t rip;
    uint64_t rflags;
    uint64_t defined_flags; /* USIR flag indices. Use SKR_X64_SYSTEM_DEFINED_FLAGS at reset. */
    unsigned interrupt_shadow; /* One instruction remains after STI or MOV SS. */
    unsigned halted; /* RIP already points beyond HLT. */
    uint64_t idtr_base;
    uint16_t idtr_limit;
    unsigned idtr_loaded; /* Zero seeds the descriptor from the configuration. */
    uint64_t cr2;
    uint64_t page_fault_return_rsp; /* Frame position after discarding the error code. */
    unsigned page_fault_active;
    unsigned page_fault_no_progress; /* Host retry guard: no retirement since successful #PF entry. */
    uint64_t cr3;
    unsigned cr3_loaded; /* Zero seeds the register from the paging configuration. */
    uint64_t gdtr_base;
    uint16_t gdtr_limit;
    unsigned gdtr_loaded; /* Zero uses the optional descriptor table in system.idt. */
    uint16_t cs;
    uint16_t ss;
    unsigned segments_loaded; /* Zero seeds the selectors from system.idt. */
    SkrX64TaskRegister tr; /* A zero selector uses the optional initial TR. */
    SkrX64SyscallMsrs syscall; /* Zero initializes the fast system-call MSRs. */
    SkrX64SegmentBases segment_bases; /* Canonical FS, GS and kernel GS bases. */
    unsigned write_protect; /* Active CR0.WP after mmu_controls_loaded. */
    unsigned nx_enabled; /* Active EFER.NXE after mmu_controls_loaded. */
    unsigned mmu_controls_loaded; /* Zero seeds the controls from the paging configuration. */
    uint16_t es;
    uint16_t ds;
    uint16_t fs;
    uint16_t gs;
    unsigned supervisor_data_segments; /* Cached permissions at ModR/M indices ES=0, DS=3, FS=4, GS=5. */
    uint64_t cr4;
    unsigned cr4_loaded; /* Zero seeds CR4 from the paging configuration. */
    uint64_t cr0_extra_flags; /* Active CR0 extra flags after mmu_controls_loaded. */
    SkrX64DebugState debug;
    SkrX64X87Environment x87;
    /* Default: one tick per retired instruction, modulo 2^64. With an external
     * TSC provider this is the last successful provider sample instead. */
    uint64_t tsc;
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    struct SkrX64DiagnosticFx {
        uint32_t ip_high, operand_high, mxcsr;
        unsigned initialized;
        uint8_t xmm[16][16];
    } fx;
#endif
} SkrX64SystemState;

/* Run before each interrupt poll. Lapic is NULL when an external source is
 * configured without one; such a router can service its own context. */
typedef void (*SkrX64RouteInterrupts)(void *context, SkrX64Lapic *lapic);

/* A serialized guest I/O port transaction, with width 1, 2 or 4 bytes.
 * For OUT, *value holds the truncated accumulator. For IN, fill *value on
 * success. A rejected access must have no device side effects. */
typedef SkrMachineStatus (*SkrX64PortIo)(void *context, uint16_t port,
                                       unsigned width, unsigned write, uint32_t *value);

/* Explicit opt-in clock. Both callbacks are required and serialized with CPU
 * and device execution. Read may synchronize peripherals; write implements
 * the guest IA32_TSC offset without changing peripheral elapsed time. Return
 * zero on failure, leaving the requested value/offset uncommitted. The caller
 * owns the provider across runner calls. No retired instructions are created.
 * Reads occur at TSC accesses, call exit and at most 256 interrupt-poll loop
 * boundaries apart. This is a work bound, not a host scheduling guarantee. */
typedef struct SkrX64TscClock {
    int (*read)(void *context, uint64_t *value);
    int (*write)(void *context, uint64_t value);
    void *context;
} SkrX64TscClock;

typedef struct SkrX64SystemConfig {
    SkrX64InterruptConfig idt; /* The runner supplies its own RFLAGS mask. */
    SkrX64Lapic *lapic;
    SkrX64RouteInterrupts route_interrupts;
    void *route_context;
    SkrX64PortIo port_io; /* Optional CPL0 bus. NULL leaves ports unmapped. */
    void *port_io_context;
    /* Optional sole delivery source. It may coexist with mapped LAPIC MMIO,
     * but overrides LAPIC polling and permits lapic to be NULL. */
    const SkrX64InterruptSource *interrupt_source;
    const SkrX64TscClock *tsc_clock; /* NULL preserves deterministic time. */
    /* Set the APIC bit of CPUID leaf 1. Only for a caller whose LAPIC has the
     * timer and LVT registers a guest then uses. */
    unsigned advertise_apic;
#ifdef SKR_X64_VCPU_THREADS
    unsigned apic_id; /* This vCPU's ID in CPUID leaf 1. */
#endif
#ifdef SKR_X64_SYSTEM_CANONICAL_PAIR
    /* Only for full 48-bit system spans. Allow execution in the other
     * canonical half under exactly the same fetch and paging checks. */
    unsigned canonical_pair;
#endif
#ifdef SKR_LINUX_DIRECT_PROGRESS
    SkrX64ProgressObserver progress_observer;
    void *progress_context;
    size_t progress_instruction_interval;
    size_t progress_loop_interval;
#endif
    /* For a host that runs one CPL3 program and is its operating system:
     * SYSCALL ends the run with SKR_X64_RUN_SYSTEM_CALL, RIP past it and RCX
     * and R11 as the instruction leaves them. No supervisor code is entered. */
    unsigned host_syscalls;
    /* With host_syscalls: the host changes the value whenever page tables or
     * RAM mappings change, or bytes of a page the guest cannot write. A run
     * that finds the value and the paging controls of the previous one keeps
     * its translations and block links. NULL: every run starts without them. */
    const uint64_t *mapping_generation;
    /* With host_syscalls: answer a call without ending the run. `registers` are
     * the sixteen as SYSCALL leaves them; write the result to registers[0] and
     * return nonzero. Return 0 to end the run as above instead. A call that is
     * answered here must not change anything else the run depends on: page
     * tables, mappings, bytes of pages the guest cannot write, segment bases. */
    int (*host_system_call)(void *context, uint64_t *registers);
    void *host_context;
} SkrX64SystemConfig;

/*
 * Run an immutable, contiguous freestanding AMD64 code span from guest entry.
 * Registers and flags start at zero. A near RET completes this entry routine
 * with RAX as its result. Native mode propagates failures. No guest stack,
 * memory access or operating system services are provided by this entry point.
 */
SkrX64RunStatus skr_x64_run_code(const uint8_t *code, size_t code_size,
                                 uint64_t code_start, uint64_t entry,
                                 size_t instruction_budget, SkrX64RunMode mode,
                                 SkrX64RunResult *result);

/*
 * Use a serialized physical bus for instruction fetch and staged data access.
 * The executable interval must be contained in one RAM mapping. Data
 * operands can target RAM only. Pass NULL for zero-initialized registers.
 */
SkrX64RunStatus skr_x64_run_machine(const SkrMachine *machine,
                                    uint64_t code_start, size_t code_size,
                                    uint64_t entry,
                                    const uint64_t initial_registers[16],
                                    size_t instruction_budget, SkrX64RunMode mode,
                                    SkrX64RunResult *result);

/*
 * Opt in to serialized device access in the flat Machine profile. An isolated
 * MOV to or from MMIO is a checked bus operation. Native fragments are used
 * for RAM and register blocks only. Memory-destination ADD requires RAM.
 * CPU and DMA activity must be serialized.
 */
SkrX64RunStatus skr_x64_run_machine_io(const SkrMachine *machine,
                                       uint64_t code_start, size_t code_size,
                                       uint64_t entry,
                                       const uint64_t initial_registers[16],
                                       size_t instruction_budget, SkrX64RunMode mode,
                                       SkrX64RunResult *result);

/*
 * Execute a bounded linear code interval through four-level guest paging.
 * Decoding probes without A/D effects. Execution sets Accessed on selected
 * fetch pages and on checked operands, and Dirty on write leaves. A RAM
 * operand and the corresponding paging changes are staged across both
 * spans before any write. MMIO uses one translated page and updates paging
 * entries before the serialized device callback. No TLB is used.
 * On PAGE_FAULT, guest_pc is the instruction start and mmu.linear_address
 * identifies the failing fetch or data address.
 */
SkrX64RunStatus skr_x64_run_machine_paged(const SkrMachine *machine,
                                          const SkrX64MmuConfig *paging,
                                          unsigned cpl, uint64_t code_start,
                                          size_t code_size, uint64_t entry,
                                          const uint64_t initial_registers[16],
                                          size_t instruction_budget, SkrX64RunMode mode,
                                          SkrX64RunResult *result);

/*
 * Run the serialized CPL0/CPL3 paging profile with a mapped xAPIC by default.
 * An optional transactional interrupt source can replace LAPIC delivery and
 * permits no LAPIC to be configured. The optional router runs synchronously
 * before each source poll and may observe serialized device state.
 * CLI, STI, HLT and REX.W IRETQ are handled at instruction boundaries. STI
 * keeps pending interrupts blocked until the next instruction retires when
 * IF was clear. An interrupt entry uses no instruction budget. HLT and
 * IRETQ each use one. HLT returns HALTED while awaiting an eligible IRQ.
 * State is in/out: after a runtime stop it describes the last committed
 * boundary, including the interrupt shadow needed to resume later.
 * MOVS and STOS with 64-bit addresses commit one checked RAM element at
 * a time. REP keeps RIP at the instruction until RCX reaches zero. A
 * page fault preserves completed elements and their updated indices
 * and count. Long REP sequences can return BUDGET_EXHAUSTED before any
 * instruction retires.
 * Supply bit 1 in RFLAGS. Modeled flags are arithmetic, DF, IF and RF.
 * Guest interrupt handlers and resumed instructions use the same code span.
 * LIDT loads a ten-byte RAM descriptor and persists IDTR in state. The
 * runner delivers a single active #PF through vector 14 with an error code
 * and exposes CR2 through MOV r64,CR2. The handler discards the error code
 * before IRETQ. A fault during an active #PF handler stops with diagnostics.
 * MOV to/from CR3 uses the four-level, no-PCID profile. A successful write
 * persists CR3 and invalidates native blocks before the next fetch. The
 * MOV forms for CR2 and CR3 leave arithmetic flags undefined.
 * MOV to/from CR4 persists PAE, PSE and PGE for the same four-level profile.
 * LGDT and SGDT use ten-byte paged RAM operands. Register MOV can read
 * CS and SS or load SS. REX.W far JMP loads CS and RIP from a ten-byte
 * paged RAM pointer. MOV SS defers pending interrupts for one instruction.
 * With an active GDT, interrupt entry and IRETQ can change ring-0 selectors.
 * State preserves the current CS and SS across calls.
 * Register LTR loads TR and marks its 64-bit TSS descriptor busy. Register
 * STR reads its selector. An IST gate can use the current TSS for its stack.
 * With an active GDT, a CPL0 IRETQ can restore a CPL3 frame. User instructions
 * and operands use user page permissions. IRQ and #PF can return to CPL0
 * through TSS.RSP0 or IST. Recognized privileged instructions at CPL3 stop
 * before retirement. RDMSR/WRMSR deliver #GP(0); the diagnostic TRACK_OS_XMM
 * profile also delivers #GP(0) for CLI/STI/HLT in its fixed IOPL=0 mode,
 * and for the recognized MOV CR0/2/3/4 and INVLPG forms before any operand
 * effect. The ordinary profile retains its explicit refusal of those forms.
 * Diagnostic CPL3 scalar IN/OUT deliver #GP(0) when a checked TSS I/O-map
 * base is at or beyond the cached inclusive TSS limit. A present bitmap
 * remains unsupported; no CPL3 port transaction is performed.
 * System PUSH and near CALL write checked qwords to the
 * guest stack, including calls through a register or a checked RAM pointer.
 * POP and C3 RET read checked qwords in both supported rings.
 * The 48 CB far return consumes two qwords and loads a same-ring CPL0
 * code descriptor.
 * The guest can program EFER.SCE, STAR, LSTAR and FMASK through RDMSR/WRMSR.
 * SYSCALL and SYSRETQ transfer control directly and preserve the guest RSP.
 * The guest can program the canonical FS/GS bases and kernel GS through MSRs.
 * SWAPGS exchanges GS and kernel GS at CPL0. System memory MOV accepts FS/GS
 * overrides and applies the current base before checking guest page rights.
 * MOV CR0 can change write protection within the prepared long-mode profile
 * and retain MP and AM for readback.
 * EFER.NXE can change when supported by the initial paging configuration.
 * CPUID queries the bounded guest CPU profile at CPL0 or CPL3. CPL0 INVLPG
 * invalidates native blocks for a canonical operand without accessing its page.
 */
SkrX64RunStatus skr_x64_run_system(const SkrMachine *machine,
                                  const SkrX64MmuConfig *paging,
                                  const SkrX64SystemConfig *system,
                                  uint64_t code_start, size_t code_size,
                                  SkrX64SystemState *state,
                                  size_t instruction_budget, SkrX64RunMode mode,
                                  SkrX64RunResult *result);
const char *skr_x64_run_status_name(SkrX64RunStatus status);

#ifdef __cplusplus
}
#endif

#endif
