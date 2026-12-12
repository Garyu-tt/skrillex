/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Host tests for the isolated freestanding witness, never a board launcher. */
#include <stdio.h>
#include "skrillex/exoboot_p0_witness.h"
#include "skrillex/native_code.h"

static int decline(void *context, const uint8_t *staging, size_t size, UsirMachine *machine)
{
    unsigned *calls = context;
    (void)staging; (void)size; (void)machine;
    ++*calls;
    return 0;
}

static int reports_completion_without_execution(void *context, const uint8_t *staging,
                                                 size_t size, UsirMachine *machine)
{
    (void)decline(context, staging, size, machine);
    return 1;
}

static int hosted(void *context, const uint8_t *staging, size_t size, UsirMachine *machine)
{
    unsigned *calls = context;
    ++*calls;
    SkrNativeCodeResult result;
    return skr_native_code_execute_machine(staging, size, machine, &result) == SKR_NATIVE_CODE_OK &&
           result.executed && result.machine_status == USIR_STATUS_OK;
}

int main(void)
{
    unsigned calls = 0;
    SkrP0WitnessReceipt r = {1, 2, 3};
    if (skr_exoboot_p0_witness(NULL, NULL, &r) != SKR_P0_WITNESS_NO_RUNNER ||
        r.guest_rax || r.guest_rcx || r.next_pc) return 1;
    if (skr_exoboot_p0_witness(decline, &calls, &r) != SKR_P0_WITNESS_RUN_REFUSED ||
        calls != 1 || r.guest_rax || r.next_pc) return 1;
    if (skr_exoboot_p0_witness(reports_completion_without_execution, &calls, &r) !=
        SKR_P0_WITNESS_MISMATCH || calls != 2 || r.guest_rax || r.next_pc) return 1;
#if defined(__aarch64__) && defined(__linux__)
    if (skr_exoboot_p0_witness(hosted, &calls, &r) != SKR_P0_WITNESS_OK ||
        calls != 3 || r.guest_rax != UINT64_C(0x200000054) ||
        r.guest_rcx != UINT64_C(0x10000002a) || r.next_pc != UINT64_C(0x10000400011)) return 1;
    puts("Freestanding P0 witness over Linux ARM64 runner: PASS (no board claim)");
#else
    if (skr_exoboot_p0_witness(hosted, &calls, &r) != SKR_P0_WITNESS_RUN_REFUSED ||
        calls != 3 || r.guest_rax || r.next_pc) return 1;
    puts("Freestanding P0 witness: incompatible Linux host refused execution");
#endif
    return 0;
}
