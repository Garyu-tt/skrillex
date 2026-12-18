/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LINUX_REPLAY_FAULT_REPORT_H
#define SKR_LINUX_REPLAY_FAULT_REPORT_H

#include "skrillex/x64_run.h"
#include <inttypes.h>
#include <stdio.h>

/* Report captured values only: no guest walks, RAM reads, MMIO or state changes.
 * The interrupt fields are the raw last result in the final runner slice. In
 * particular, the active-page-fault guard does not attempt another delivery and
 * leaves those fields unchanged. Counters below are not whole-run totals. */
static inline void replay_report_fault(FILE *out, SkrX64RunStatus status,
                                      const SkrX64SystemState *state,
                                      const SkrX64RunResult *result) {
    if (!out || !state || !result ||
        (status != SKR_X64_RUN_PAGE_FAULT &&
         status != SKR_X64_RUN_INTERRUPT_FAULT &&
         status != SKR_X64_RUN_MEMORY_FAULT))
        return;

    fprintf(out, "fault-cpu cs=%04x ss=%04x segments-loaded=%u rip=%016" PRIx64
                 " rsp=%016" PRIx64 " rbp=%016" PRIx64 " rflags=%016" PRIx64
                 " pf-active=%u pf-no-progress=%u pf-return-rsp=%016" PRIx64 "\n",
            (unsigned)state->cs, (unsigned)state->ss, state->segments_loaded,
            state->rip, state->registers[4], state->registers[5], state->rflags,
            state->page_fault_active, state->page_fault_no_progress,
            state->page_fault_return_rsp);
    fprintf(out, "fault-controls cr2=%016" PRIx64 " cr3=%016" PRIx64
                 " cr3-loaded=%u cr4=%016" PRIx64 " cr4-loaded=%u"
                 " controls-loaded=%u wp=%u nx=%u cr0-extra=%016" PRIx64 "\n",
            state->cr2, state->cr3, state->cr3_loaded, state->cr4,
            state->cr4_loaded, state->mmu_controls_loaded,
            state->write_protect, state->nx_enabled, state->cr0_extra_flags);
    fprintf(out, "fault-access mmu-status=%u pf-error-valid=%u pf-error=%08" PRIx32
                 " linear=%016" PRIx64 " table=%016" PRIx64
                 " memory=%016" PRIx64 " width=%u mmu-machine-status=%u"
                 " data-machine-status=%u\n",
            (unsigned)result->mmu_status,
            (unsigned)(result->mmu_status == SKR_X64_MMU_PAGE_FAULT),
            result->mmu.page_fault_error, result->mmu.linear_address,
            result->mmu.table_address, result->memory_address,
            (unsigned)result->memory_width, (unsigned)result->mmu.machine_status,
            (unsigned)result->memory_status);
    fprintf(out, "fault-tables idtr-loaded=%u idtr=%016" PRIx64 " idt-limit=%04x"
                 " gdtr-loaded=%u gdtr=%016" PRIx64 " gdt-limit=%04x"
                 " tr=%04x tss=%016" PRIx64 " tss-limit=%08" PRIx32 "\n",
            state->idtr_loaded, state->idtr_base, (unsigned)state->idtr_limit,
            state->gdtr_loaded, state->gdtr_base, (unsigned)state->gdtr_limit,
            (unsigned)state->tr.selector, state->tr.base, state->tr.limit);
    fprintf(out, "fault-raw-last-interrupt status=%u vector=%u linear=%016" PRIx64
                 " mmu-status=%u pf-error-valid=%u pf-error=%08" PRIx32
                 " mmu-linear=%016" PRIx64 " mmu-table=%016" PRIx64
                 " machine-status=%u\n",
            (unsigned)result->interrupt_status, result->interrupt_vector,
            result->interrupt.linear_address, (unsigned)result->interrupt.mmu_status,
            (unsigned)(result->interrupt.mmu_status == SKR_X64_MMU_PAGE_FAULT),
            result->interrupt.mmu.page_fault_error,
            result->interrupt.mmu.linear_address, result->interrupt.mmu.table_address,
            (unsigned)result->interrupt.machine_status);
    fprintf(out, "fault-final-slice exceptions=%zu interrupts=%zu irets=%zu"
                 " syscalls=%zu sysrets=%zu cr3-writes=%zu\n",
            result->exception_entries, result->interrupt_entries,
            result->interrupt_returns, result->syscall_entries,
            result->syscall_returns, result->cr3_writes);
}

#endif
