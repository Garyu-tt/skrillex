/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKRILLEX_X64_INTERRUPT_H
#define SKRILLEX_X64_INTERRUPT_H

#include "skrillex/x64_lapic.h"
#include "skrillex/x64_mmu.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_X64_INTERRUPT_RFLAGS_FIXED (UINT64_C(1) << 1)
#define SKR_X64_INTERRUPT_RFLAGS_IF (UINT64_C(1) << 9)
#define SKR_X64_INTERRUPT_RFLAGS_RF (UINT64_C(1) << 16)
#define SKR_X64_INTERRUPT_RFLAGS_MASK UINT64_C(0x257fd7)
#define SKR_X64_INTERRUPT_DIVIDE_ERROR_VECTOR 0u
#define SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR 14u

typedef enum SkrX64InterruptStatus {
    SKR_X64_INTERRUPT_OK = 0,
    SKR_X64_INTERRUPT_INVALID_ARGUMENT,
    SKR_X64_INTERRUPT_IDT_LIMIT,
    SKR_X64_INTERRUPT_INVALID_GATE,
    SKR_X64_INTERRUPT_INVALID_FRAME,
    SKR_X64_INTERRUPT_PAGE_FAULT,
    SKR_X64_INTERRUPT_MACHINE_FAULT,
    SKR_X64_INTERRUPT_NOT_PENDING,
    SKR_X64_INTERRUPT_GDT_LIMIT,
    SKR_X64_INTERRUPT_INVALID_DESCRIPTOR,
    SKR_X64_INTERRUPT_TSS_LIMIT
} SkrX64InterruptStatus;

typedef struct SkrX64TaskRegister {
    uint64_t base;
    uint32_t limit;   /* Effective inclusive byte limit cached by LTR. */
    uint16_t selector; /* Zero represents an unloaded task register. */
} SkrX64TaskRegister;

typedef struct SkrX64InterruptConfig {
    uint64_t idtr_base;
    uint16_t limit;   /* Inclusive IDT byte limit. */
    uint16_t cs;     /* Current code selector. */
    uint16_t ss;     /* Current stack selector. */
    /* Zero uses the default mask. A subset must include the fixed bit. */
    uint64_t rflags_mask;
    uint64_t gdtr_base;
    uint16_t gdtr_limit;   /* Inclusive GDT byte limit when loaded. */
    unsigned gdtr_loaded; /* Otherwise CS and SS are prepared by the caller. */
    SkrX64TaskRegister tr;
} SkrX64InterruptConfig;

typedef struct SkrX64InterruptState {
    uint64_t rip;
    uint64_t rsp;
    uint64_t rflags;
    /* Outputs on success. The current input selectors come from the config. */
    uint16_t cs;
    uint16_t ss;
} SkrX64InterruptState;

typedef struct SkrX64InterruptResult {
    uint64_t linear_address;   /* Offending address, when applicable. */
    SkrX64MmuStatus mmu_status;
    SkrX64MmuResult mmu;       /* The walk for a paging or RAM backing error. */
    SkrMachineStatus machine_status;
} SkrX64InterruptResult;

/*
 * A serialized external interrupt controller. Peek is observational: it
 * returns one and writes the currently offered vector, or returns zero while
 * preserving both the source and the output. Accept atomically claims the
 * expected vector at interrupt-entry commit. A zero return from accept must
 * have no source side effects. The caller serializes both callbacks.
 */
typedef int (*SkrX64InterruptPeek)(void *context, uint8_t *vector);
typedef int (*SkrX64InterruptAccept)(void *context, unsigned vector);

typedef struct SkrX64InterruptSource {
    void *context;
    SkrX64InterruptPeek peek;
    SkrX64InterruptAccept accept;
} SkrX64InterruptSource;

typedef struct SkrX64DataDescriptor {
    uint32_t base;
    unsigned supervisor_only;
} SkrX64DataDescriptor;

/*
 * Enter a present long-mode interrupt or trap gate targeting CPL0. The active GDT
 * profile supports current CPL0 and CPL3. The prepared profile uses the
 * current ring-0 CS. For an external interrupt, the caller checks whether
 * CPU interrupt delivery is enabled before calling. The frame saves the
 * current CS, SS and RSP. On a CPL3 to CPL0 transition with IST 0, the cached
 * task register locates TSS.RSP0. IST 1 through 7 select their own TSS stack
 * at either CPL. The new SS is null across a ring transition. Entry from
 * ring 0 preserves SS. Accesses to the IDT, GDT, TSS and frame use supervisor
 * paging and require RAM backing. The caller serializes Machine access.
 * Successful entry publishes the frame, descriptor Accessed bit, paging
 * A/D bits and CPU state together. The diagnostic result is optional.
 */
SkrX64InterruptStatus skr_x64_interrupt_enter(const SkrMachine *machine,
                                              const SkrX64MmuConfig *paging,
                                              const SkrX64InterruptConfig *config,
                                              unsigned vector,
                                              SkrX64InterruptState *state,
                                              SkrX64InterruptResult *result);

/*
 * Enter and accept a vector from a generic serialized interrupt source. All
 * gate, descriptor, TSS and frame accesses are staged before accept is called.
 * If the source no longer offers the vector, return NOT_PENDING without
 * publishing paging bits, a frame, CPU state or source changes.
 */
SkrX64InterruptStatus skr_x64_interrupt_enter_source(
    const SkrMachine *machine, const SkrX64MmuConfig *paging,
    const SkrX64InterruptConfig *config, const SkrX64InterruptSource *source,
    unsigned vector, SkrX64InterruptState *state, SkrX64InterruptResult *result);

/*
 * Enter and accept the expected vector from the local APIC as one operation.
 * If the LAPIC no longer offers the vector, leave it and the CPU unchanged.
 * The caller serializes access to both devices for the duration of the call.
 */
SkrX64InterruptStatus skr_x64_interrupt_enter_pending(const SkrMachine *machine,
                                                      const SkrX64MmuConfig *paging,
                                                      const SkrX64InterruptConfig *config,
                                                      SkrX64Lapic *lapic, unsigned vector,
                                                      SkrX64InterruptState *state,
                                                      SkrX64InterruptResult *result);

/*
 * Deliver #DE at the faulting RIP. The five-qword frame starts with RIP and
 * saves RF set. The flags mask must allow RF. The caller owns fault nesting.
 */
SkrX64InterruptStatus skr_x64_interrupt_enter_divide_error(const SkrMachine *machine,
                                                           const SkrX64MmuConfig *paging,
                                                           const SkrX64InterruptConfig *config,
                                                           SkrX64InterruptState *state,
                                                           SkrX64InterruptResult *result);

/* Deliver #GP(0), saving the faulting RIP and RF. CR2 is unaffected. */
SkrX64InterruptStatus skr_x64_interrupt_enter_general_protection(
    const SkrMachine *machine, const SkrX64MmuConfig *paging,
    const SkrX64InterruptConfig *config, SkrX64InterruptState *state,
    SkrX64InterruptResult *result);

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
/* Deliver software breakpoint #BP with the following RIP and gate DPL check. */
SkrX64InterruptStatus skr_x64_interrupt_enter_breakpoint(
    const SkrMachine *machine, const SkrX64MmuConfig *paging,
    const SkrX64InterruptConfig *config, SkrX64InterruptState *state,
    SkrX64InterruptResult *result);

/* Deliver synchronous #NM/#MF without an error code, or x87 memory #SS/#GP
 * with error code zero. All save the faulting RIP and RF. */
SkrX64InterruptStatus skr_x64_interrupt_enter_x87_fault(
    const SkrMachine *machine, const SkrX64MmuConfig *paging,
    const SkrX64InterruptConfig *config, unsigned vector, SkrX64InterruptState *state,
    SkrX64InterruptResult *result);

/* Deliver diagnostic SIMD #UD/#NM/#XM without an error code, or #GP with error
 * code zero. All save the faulting RIP and RF. */
SkrX64InterruptStatus skr_x64_interrupt_enter_simd_fault(
    const SkrMachine *machine, const SkrX64MmuConfig *paging,
    const SkrX64InterruptConfig *config, unsigned vector, SkrX64InterruptState *state,
    SkrX64InterruptResult *result);
#endif

/*
 * Deliver a page fault through the same gate and stack profile.
 * RIP is the faulting instruction. The frame starts with the zero-extended
 * page-fault error code and saves RF set. The flags mask must allow RF, and
 * the error code may contain present, write, reserved and fetch bits, and
 * the user-access bit when the interrupted context is CPL3.
 * The caller owns CR2 and exception nesting. The handler removes the error
 * code before IRETQ.
 */
SkrX64InterruptStatus skr_x64_interrupt_enter_page_fault(const SkrMachine *machine,
                                                         const SkrX64MmuConfig *paging,
                                                         const SkrX64InterruptConfig *config,
                                                         uint32_t error_code,
                                                         SkrX64InterruptState *state,
                                                         SkrX64InterruptResult *result);

/*
 * At CPL0, validate a new selector and publish its descriptor Accessed bit
 * and paging A/D changes together. Non-null selectors require an active GDT
 * and RPL zero. SS accepts the null selector at CPL0. CS must select a
 * present, non-conforming 64-bit code descriptor and non-null SS a present
 * writable data descriptor. The caller publishes the new CPU selector after
 * success and serializes Machine access. The diagnostic result is optional.
 */
SkrX64InterruptStatus skr_x64_interrupt_load_ss(const SkrMachine *machine,
                                                const SkrX64MmuConfig *paging,
                                                const SkrX64InterruptConfig *config,
                                                uint16_t selector,
                                                SkrX64InterruptResult *result);
SkrX64InterruptStatus skr_x64_interrupt_load_cs(const SkrMachine *machine,
                                                const SkrX64MmuConfig *paging,
                                                const SkrX64InterruptConfig *config,
                                                uint16_t selector,
                                                SkrX64InterruptResult *result);

/*
 * Validate a DS, ES, FS or GS selector in the current ring. A non-null GDT
 * selector must identify a present data or readable code descriptor. The
 * cached base, privilege and Accessed bit are published only on success. A
 * null selector returns a zero descriptor and skips the table walk. The
 * descriptor output is optional.
 */
SkrX64InterruptStatus skr_x64_interrupt_load_data_segment(const SkrMachine *machine,
                                                          const SkrX64MmuConfig *paging,
                                                          const SkrX64InterruptConfig *config,
                                                          uint16_t selector,
                                                          SkrX64DataDescriptor *descriptor,
                                                          SkrX64InterruptResult *result);

/*
 * Load the visible selector and cached base and limit of an available
 * 64-bit TSS descriptor from an active GDT at CPL0. The selector's RPL does
 * not affect the lookup and is retained for readback. The whole 16-byte
 * descriptor receives a supervisor write check before publishing Busy, A/D
 * and the new task register. Entry reads the TSS body on a stack switch.
 * Calls must be serialized with Machine access. On failure memory and tr are
 * unchanged. The diagnostic result is optional.
 */
SkrX64InterruptStatus skr_x64_interrupt_load_tr(const SkrMachine *machine,
                                                const SkrX64MmuConfig *paging,
                                                const SkrX64InterruptConfig *config,
                                                uint16_t selector,
                                                SkrX64TaskRegister *tr,
                                                SkrX64InterruptResult *result);

/*
 * Return to a same-ring CPL0 code descriptor in an active GDT. The 64-bit
 * frame contains RIP and a qword whose low 16 bits select CS. Stack read
 * effects and the descriptor Accessed bit are staged before updating
 * RIP, CS and RSP. SS and RFLAGS retain their input values.
 */
SkrX64InterruptStatus skr_x64_interrupt_retfq(const SkrMachine *machine,
                                              const SkrX64MmuConfig *paging,
                                              const SkrX64InterruptConfig *config,
                                              SkrX64InterruptState *state,
                                              SkrX64InterruptResult *result);

/*
 * Restore RIP, RSP, RFLAGS, CS and SS from a long-mode frame at CPL0. With
 * an active GDT, return to CPL0 or CPL3. CS must select a present 64-bit
 * non-conforming code descriptor at the return ring. A non-null SS must
 * select a present writable data descriptor at that ring, with matching
 * RPL. Null SS is valid at CPL0. The prepared profile requires the current
 * ring-0 CS and SS. GDT and frame reads use supervisor paging, with the
 * interrupt-entry transaction contract. LDT selectors are unsupported.
 * RFLAGS must include the fixed bit and exclude all bits outside the configured
 * mask. The default profile excludes VM, VIF, VIP and reserved flag bits.
 */
SkrX64InterruptStatus skr_x64_interrupt_iretq(const SkrMachine *machine,
                                              const SkrX64MmuConfig *paging,
                                              const SkrX64InterruptConfig *config,
                                              SkrX64InterruptState *state,
                                              SkrX64InterruptResult *result);

#ifdef __cplusplus
}
#endif

#endif
