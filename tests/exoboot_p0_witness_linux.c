/* SPDX-License-Identifier: GPL-2.0-or-later */
#if defined(SKR_P0_PAIRED_LAYOUT) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif
/* Host tests for the isolated freestanding witness, never a board launcher. */
#include <stdio.h>
#include <string.h>
#include "skrillex/exoboot_p0_witness.h"
#include "skrillex/native_code.h"
#if defined(SKR_P0_PAIRED_LAYOUT)
#include <sys/mman.h>
#include <unistd.h>
#include "p0_native_return.h"
#include "p0_reservation_layout.h"
#endif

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

#if defined(SKR_P0_PAIRED_LAYOUT)
/* This is process-owned RAM and modeled READY, not a board lease.
 * The Linux runner continues to own executable mappings and cache sync. */
static int two_stage_linux(void)
{
    long page = sysconf(_SC_PAGESIZE);
    if (page < 16 || (uint64_t)page > SIZE_MAX / 8) return 1;
    const size_t arena_size = 8 * (size_t)page;
    void *arena = mmap(NULL, arena_size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (arena == MAP_FAILED) return 1;
    int failed = 1;
    const struct exo_p0_span owned = {(uintptr_t)arena, arena_size};
    const struct exo_p0_requirements need = {(uint64_t)page,
        sizeof(SkrP0WitnessWorkspace), 2 * (uint64_t)page};
    struct exo_p0_reservation_layout layout;
    if (!exo_p0_plan_reservation(owned, (uint64_t)page, need, &layout) ||
        layout.workspace.base % _Alignof(SkrP0WitnessWorkspace) ||
        layout.workspace.base + layout.workspace.length != layout.guard.base ||
        mprotect((void *)(uintptr_t)layout.workspace.base, (size_t)layout.workspace.length,
                 PROT_READ | PROT_WRITE))
        goto out;

    const struct exo_p0_identity id = {3, 5, 7};
    struct exo_p0_ack ack = {0};
    struct exo_p0_observation obs = {id, EXO_P0_PEER_READY};
    struct exo_p0_native_receipt native = {id, 0};
    const uint64_t a = UINT64_C(0x12345678a0b0c0d0), b = UINT64_C(0xff00ff0012345678);
    if (!exo_p0_ack_start(&ack, id, 0, 8) ||
        exo_p0_native_result_matches(&ack, a, b, &native) ||
        exo_p0_ack_poll(&ack, &obs, 1) != EXO_P0_READY_SEEN)
        goto out;
#if defined(__aarch64__)
    native.value = exo_p0_native_return(a, b);
    obs.phase = EXO_P0_PEER_COMPLETED;
    if (exo_p0_ack_poll(&ack, &obs, 2) != EXO_P0_COMPLETED)
        goto out;
    ++native.identity.generation;
    if (exo_p0_native_result_matches(&ack, a, b, &native))
        goto out;
    native.identity = id;
    if (!exo_p0_native_result_matches(&ack, a, b, &native))
        goto out;
    unsigned calls = 0;
    SkrP0WitnessReceipt r = {0};
    if (skr_exoboot_p0_witness_v2(hosted, &calls,
          (SkrP0WitnessWorkspace *)(uintptr_t)layout.workspace.base, &r) != SKR_P0_WITNESS_OK ||
        calls != 1 || r.guest_rax != UINT64_C(0x200000054) ||
        r.guest_rcx != UINT64_C(0x10000002a) || r.next_pc != UINT64_C(0x10000400011))
        goto out;
    puts("Paired P0: native return then translated AMD64 succeeded with Linux-owned workspace");
#else
    if (exo_p0_native_result_matches(&ack, a, b, &native))
        goto out;
    puts("Paired P0: incompatible host did not invoke either execution stage");
#endif
    failed = 0;
out:
    return munmap(arena, arena_size) || failed;
}
#endif

int main(void)
{
#if defined(SKR_P0_PAIRED_LAYOUT)
    if (two_stage_linux()) return 1;
#endif
    static SkrP0WitnessWorkspace workspace;
    unsigned calls = 0;
    memset(&workspace, 0xa5, sizeof workspace);
    SkrP0WitnessReceipt r = {1, 2, 3};
    if (skr_exoboot_p0_witness_v2(NULL, NULL, &workspace, &r) != SKR_P0_WITNESS_NO_RUNNER ||
        r.guest_rax || r.guest_rcx || r.next_pc) return 1;
    r = (SkrP0WitnessReceipt){1, 2, 3};
    if (skr_exoboot_p0_witness_v2(decline, &calls, NULL, &r) != SKR_P0_WITNESS_NO_WORKSPACE ||
        calls || r.guest_rax || r.guest_rcx || r.next_pc) return 1;
    if (skr_exoboot_p0_witness_v2(decline, &calls, &workspace, &r) != SKR_P0_WITNESS_RUN_REFUSED ||
        calls != 1 || r.guest_rax || r.next_pc) return 1;
    if (skr_exoboot_p0_witness_v2(reports_completion_without_execution, &calls, &workspace, &r) !=
        SKR_P0_WITNESS_MISMATCH || calls != 2 || r.guest_rax || r.next_pc) return 1;
#if defined(__aarch64__) && defined(__linux__)
    if (skr_exoboot_p0_witness_v2(hosted, &calls, &workspace, &r) != SKR_P0_WITNESS_OK ||
        calls != 3 || r.guest_rax != UINT64_C(0x200000054) ||
        r.guest_rcx != UINT64_C(0x10000002a) || r.next_pc != UINT64_C(0x10000400011)) return 1;
    puts("Freestanding P0 witness over Linux ARM64 runner: PASS (no board claim)");
#else
    if (skr_exoboot_p0_witness_v2(hosted, &calls, &workspace, &r) != SKR_P0_WITNESS_RUN_REFUSED ||
        calls != 3 || r.guest_rax || r.next_pc) return 1;
    puts("Freestanding P0 witness: incompatible Linux host refused execution");
#endif
    printf("P0_WITNESS_WORKSPACE_BYTES=%zu\n", sizeof workspace);
    return 0;
}
