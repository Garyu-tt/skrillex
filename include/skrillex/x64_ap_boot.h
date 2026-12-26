/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKRILLEX_X64_AP_BOOT_H
#define SKRILLEX_X64_AP_BOOT_H
/*
 * Start-up of an application processor. A guest sends INIT and SIPI, and the
 * processor runs real-mode and protected-mode code until it enters long mode.
 * The translator executes 64-bit code only, so this small interpreter covers
 * that path and hands over a system state at the far jump into 64-bit code.
 *
 * It implements the integer subset an operating system's SMP trampoline uses
 * (Linux arch/x86/realmode and verify_cpu), not a general 16/32-bit CPU. An
 * unsupported instruction stops it with SKR_X64_AP_FAULT.
 */
#include <stdint.h>

#include "skrillex/x64_run.h"

typedef enum SkrX64ApStatus {
    SKR_X64_AP_RUNNING = 0, /* The step budget is used up; call again. */
    SKR_X64_AP_PAUSED,      /* PAUSE was executed; the caller may yield. */
    SKR_X64_AP_HALTED,      /* HLT: the guest code gave up. */
    SKR_X64_AP_LONG_MODE,   /* A far jump entered 64-bit code. */
    SKR_X64_AP_FAULT        /* Unsupported instruction or rejected access. */
} SkrX64ApStatus;

typedef struct SkrX64ApSegment {
    uint64_t base;
    uint16_t selector;
    unsigned big; /* Descriptor D/B: 32-bit default size. */
} SkrX64ApSegment;

typedef struct SkrX64ApBoot {
    const SkrMachine *machine;
    SkrX64MmuConfig features; /* For table walks and CPUID. */
    uint32_t apic_id;
    uint32_t registers[8];
    uint32_t eip, eflags;
    SkrX64ApSegment segments[6]; /* ES, CS, SS, DS, FS, GS. */
    uint64_t cr0, cr3, cr4, efer;
    uint64_t gdt_base, idt_base;
    uint16_t gdt_limit, idt_limit;
    uint64_t steps; /* Instructions executed so far. */
    uint64_t fault_address; /* Linear address of the faulting instruction. */
    SkrX64ApStatus status;
} SkrX64ApBoot;

/* State after SIPI: CS:IP = (start_address >> 4):0, start_address page aligned
 * below 1 MiB. features is copied. */
void skr_x64_ap_boot_reset(SkrX64ApBoot *ap, const SkrMachine *machine,
                           const SkrX64MmuConfig *features, uint32_t apic_id,
                           uint64_t start_address);

/* Execute at most max_steps instructions. */
SkrX64ApStatus skr_x64_ap_boot_run(SkrX64ApBoot *ap, uint64_t max_steps);

/* After SKR_X64_AP_LONG_MODE, fill the state the translator continues from.
 * Returns zero before that. */
int skr_x64_ap_boot_state(const SkrX64ApBoot *ap, SkrX64SystemState *state);

#endif
