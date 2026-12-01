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
    SKR_X64_INTERRUPT_NOT_PENDING
} SkrX64InterruptStatus;

typedef struct SkrX64InterruptConfig {
    uint64_t idtr_base;
    uint16_t limit;   /* Inclusive IDT byte limit. */
    uint16_t cs;
    uint16_t ss;
    /* Zero uses the default mask. A subset must include the fixed bit. */
    uint64_t rflags_mask;
} SkrX64InterruptConfig;

typedef struct SkrX64InterruptState {
    uint64_t rip;
    uint64_t rsp;
    uint64_t rflags;
} SkrX64InterruptState;

typedef struct SkrX64InterruptResult {
    uint64_t linear_address;   /* Offending address, when applicable. */
    SkrX64MmuStatus mmu_status;
    SkrX64MmuResult mmu;       /* The walk for a paging or RAM backing error. */
    SkrMachineStatus machine_status;
} SkrX64InterruptResult;

/*
 * Enter a present long-mode interrupt gate at CPL0 with IST zero. The flat
 * CS and SS selectors are fixed by the caller. For an external interrupt, the
 * caller checks whether CPU interrupt delivery is enabled before calling.
 * GDT/TSS changes are outside this profile. IDT and stack use
 * supervisor paging and must be backed by RAM. The caller serializes Machine
 * access. The frame, paging A/D bits and CPU state update after validation.
 * On failure they are unchanged. The diagnostic result is optional.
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
 * Restore RIP, RSP and RFLAGS from a long-mode frame with the same CS and SS.
 * The stack and paging checks use the same contract as interrupt entry.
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
