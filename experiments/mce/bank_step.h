#ifndef SKR_EXPERIMENT_BANK_STEP_H
#define SKR_EXPERIMENT_BANK_STEP_H
/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Serialized same-ring, IST-zero experiment for one uncorrected bank-0 event. */
#include "skrillex/x64_interrupt.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { MC_VECTOR = 18 };
enum McOutcome { FRAME_READY, SHUTDOWN_REQUIRED, FRAME_REJECTED };

typedef struct { uint64_t mcg_status, mc0_status; } Bank;
#define BANK_EVENT UINT64_C(0xa000000000000001)
enum { MCIP = 4, RIPV = 1 };

static enum McOutcome internal_mc(Bank *bank, unsigned reporting_enabled, const SkrMachine *machine,
    const SkrX64MmuConfig *paging, const SkrX64InterruptConfig *tables,
    SkrX64InterruptState *cpu, SkrX64InterruptResult *detail) {
    if (!reporting_enabled || (bank->mcg_status & MCIP)) return SHUTDOWN_REQUIRED;
    if (skr_x64_interrupt_enter(machine, paging, tables, MC_VECTOR, cpu, detail)
        != SKR_X64_INTERRUPT_OK) return FRAME_REJECTED;
    *bank = (Bank){MCIP | RIPV, BANK_EVENT};
    return FRAME_READY;
}

#endif
