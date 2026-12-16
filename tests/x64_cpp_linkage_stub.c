/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct.h"
#include "skrillex/x64_run.h"

SkrX64RunStatus skr_x64_run_system(
    const SkrMachine *machine, const SkrX64MmuConfig *paging,
    const SkrX64SystemConfig *system, uint64_t code_start, size_t code_size,
    SkrX64SystemState *state, size_t instruction_budget, SkrX64RunMode mode,
    SkrX64RunResult *result) {
    (void)machine;
    (void)paging;
    (void)system;
    (void)code_start;
    (void)code_size;
    (void)state;
    (void)instruction_budget;
    (void)mode;
    (void)result;
    return SKR_X64_RUN_INVALID_ARGUMENT;
}

SkrLinuxDirectStatus skr_linux_direct_elf4(
    const SkrLinuxDirectInputs *inputs, SkrLinuxDirectReport *report) {
    (void)inputs;
    (void)report;
    return SKR_LINUX_DIRECT_INVALID_ARGUMENT;
}
