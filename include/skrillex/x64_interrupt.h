/* SPDX-License-Identifier: GPL-3.0-or-later */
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
 * Enter a present long-mode interrupt gate at CPL0. For an
 * external interrupt, the caller checks whether CPU interrupt delivery is
 * enabled before calling. The frame saves the current CS and SS. With an
 * active GDT, the gate's CS may select any present, non-conforming 64-bit
 * code descriptor for ring 0. The prepared profile requires the current CS.
 * IST 1 through 7 select a stack pointer from the cached task register's TSS
 * and preserve the current SS at CPL0. IDT, GDT, TSS and stack use supervisor
 * paging and must be backed by RAM. The caller serializes Machine access. The frame,
 * descriptor Accessed bit, paging A/D bits and CPU state update together
 * after validation. On failure these are unchanged. The diagnostic result is
 * optional.
 */
SkrX64InterruptStatus skr_x64_interrupt_enter(const SkrMachine *machine,
                                              const SkrX64MmuConfig *paging,
                                              const SkrX64InterruptConfig *config,
                                              unsigned vector,
                                              SkrX64InterruptState *state,
                                              SkrX64InterruptResult *result);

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
 * Deliver a supervisor page fault through the same gate and stack profile.
 * RIP is the faulting instruction. The frame starts with the zero-extended
 * page-fault error code and saves RF set. The flags mask must allow RF, and
 * the error code may contain the present, write, reserved and fetch bits.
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
 * Validate a new same-ring selector and publish its descriptor Accessed bit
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
 * Load the visible selector and cached base and limit of an available
 * 64-bit TSS descriptor from an active GDT at CPL0. The selector's RPL does
 * not affect the lookup and is retained for readback. The whole 16-byte
 * descriptor receives a supervisor write check before publishing Busy, A/D
 * and the new task register. The TSS body is read when needed by IST.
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
 * Restore RIP, RSP, RFLAGS, CS and SS from a long-mode frame. With an active
 * GDT, the frame's selectors must satisfy the same ring-0 descriptor rules
 * as load_cs and load_ss. The prepared profile requires the current CS and
 * SS. The GDT, stack and paging checks use the interrupt-entry transaction
 * contract. Privilege switches and LDT selectors are unsupported.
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
