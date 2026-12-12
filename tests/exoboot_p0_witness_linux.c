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
#include "p0_return_record.h"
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
/* A host-owned buffer models a stable snapshot, not shared-memory publication.
 * The stale test uses a separate attempt; a refused attempt cannot retry. */
static int paired_native_snapshot(struct exo_p0_ack *ack,
    struct exo_p0_identity id, uint64_t a, uint64_t b, uint64_t native_value,
    struct exo_p0_native_receipt previous)
{
    uint8_t buffer[EXO_P0_RETURN_RECORD_BYTES + 2];
    memset(buffer, 0xa5, sizeof buffer);
    uint8_t *wire = buffer + 1; /* Do not rely on native alignment. */
    struct exo_p0_return_record encoded = {{id, EXO_P0_PEER_COMPLETED}, native_value};
    struct exo_p0_return_record decoded;
    struct exo_p0_ack stale_attempt = *ack;
    encoded.observation.identity = previous.identity;
    encoded.value = previous.value;
    if (!exo_p0_return_record_write(wire, EXO_P0_RETURN_RECORD_BYTES, encoded) ||
        !exo_p0_return_record_read(wire, EXO_P0_RETURN_RECORD_BYTES, &decoded) ||
        exo_p0_ack_poll(&stale_attempt, &decoded.observation, 2) != EXO_P0_REFUSED)
        return 0;

    encoded.observation.identity = id;
    encoded.value = native_value;
    if (!exo_p0_return_record_write(wire, EXO_P0_RETURN_RECORD_BYTES, encoded) ||
        buffer[0] != 0xa5 || buffer[sizeof buffer - 1] != 0xa5 ||
        exo_p0_return_record_read(wire, EXO_P0_RETURN_RECORD_BYTES - 1, &decoded))
        return 0;
    wire[6] = 1; /* Reserved byte: reject before treating it as an observation. */
    if (exo_p0_return_record_read(wire, EXO_P0_RETURN_RECORD_BYTES, &decoded))
        return 0;
    wire[6] = 0;
    if (!exo_p0_return_record_read(wire, EXO_P0_RETURN_RECORD_BYTES, &decoded) ||
        exo_p0_ack_poll(ack, &decoded.observation, 2) != EXO_P0_COMPLETED)
        return 0;
    struct exo_p0_native_receipt native = {decoded.observation.identity, decoded.value};
    struct exo_p0_native_receipt incorrect = native;
    incorrect.value ^= 1;
    if (exo_p0_native_result_matches(ack, a, b, &incorrect) ||
        !exo_p0_native_result_matches(ack, a, b, &native))
        return 0;
    puts("Paired P0 return snapshot: PASS (stable host fixture, no ownership claim)");
    return 1;
}

struct paired_guest_context {
    unsigned calls;
    uintptr_t callback_sp;
};

#if defined(__aarch64__)
/* Reuse Exoboot's host-only AAPCS64 bridge. Never install it in firmware. */
extern uint64_t exo_test_a57_call_on_stack(void *top, uint64_t a, uint64_t b,
                                          uintptr_t *observed_sp);

static int paired_native_on_stack(const struct exo_p0_reservation_layout *layout,
    uint64_t a, uint64_t b, uint64_t *value)
{
    const uintptr_t bottom = (uintptr_t)layout->stack.base;
    const size_t bytes = (size_t)layout->stack.length;
    if (bytes < 16 || bottom > UINTPTR_MAX - bytes ||
        layout->guard.base > bottom || layout->guard.length != bottom - layout->guard.base)
        return 0;
    const uintptr_t top = bottom + bytes;
    if (top % 16 || mprotect((void *)bottom, bytes, PROT_READ | PROT_WRITE))
        return 0;

    uintptr_t before, after, observed = 0;
    __asm__ volatile("mov %0, sp" : "=r"(before) : : "memory");
    *value = exo_test_a57_call_on_stack((void *)top, a, b, &observed);
    __asm__ volatile("mov %0, sp" : "=r"(after) : : "memory");
    return before == after && observed == top - 16 &&
           (before < bottom || before >= top);
}

/* This adapter carries the V2 arguments over the test-only stack switch.
 * The callback still uses Linux's existing managed executable mappings. */
extern SkrP0WitnessStatus skr_test_v2_on_stack(void *top, SkrP0WitnessRunner runner,
    void *context, SkrP0WitnessWorkspace *workspace, SkrP0WitnessReceipt *receipt);

static void paired_record_sp(struct paired_guest_context *state)
{
    uintptr_t sp;
    __asm__ volatile("mov %0, sp" : "=r"(sp) : : "memory");
    state->callback_sp = sp;
}

static int paired_hosted(void *opaque, const uint8_t *staging, size_t size,
                         UsirMachine *machine)
{
    struct paired_guest_context *state = opaque;
    paired_record_sp(state);
    return hosted(&state->calls, staging, size, machine);
}

/* Refuses synchronously without invoking any guest machine code. */
static int paired_decline(void *opaque, const uint8_t *staging, size_t size,
                          UsirMachine *machine)
{
    struct paired_guest_context *state = opaque;
    paired_record_sp(state);
    return decline(&state->calls, staging, size, machine);
}

static int paired_checked_call(uintptr_t bottom, uintptr_t top,
    SkrP0WitnessRunner runner, struct paired_guest_context *guest,
    SkrP0WitnessWorkspace *workspace, SkrP0WitnessReceipt *receipt,
    SkrP0WitnessStatus expected)
{
    *guest = (struct paired_guest_context){0};
    uintptr_t before, after;
    __asm__ volatile("mov %0, sp" : "=r"(before) : : "memory");
    SkrP0WitnessStatus status = skr_test_v2_on_stack((void *)top, runner,
                                                     guest, workspace, receipt);
    __asm__ volatile("mov %0, sp" : "=r"(after) : : "memory");
    return status == expected && before == after &&
           (before < bottom || before >= top) &&
           guest->calls == 1 && !(guest->callback_sp % 16) &&
           guest->callback_sp >= bottom && guest->callback_sp < top;
}
#endif

/* This is process-owned RAM and modeled READY, not a board lease.
 * The Linux runner continues to own executable mappings and cache sync. */
static int two_stage_linux(void)
{
    long page = sysconf(_SC_PAGESIZE);
    if (page < 4096 || (uint64_t)page > SIZE_MAX / 16) return 1;
    const size_t arena_size = 16 * (size_t)page;
    void *arena = mmap(NULL, arena_size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (arena == MAP_FAILED) return 1;
    int failed = 1;
    const struct exo_p0_identity id = {3, 5, 7};
    const struct exo_p0_native_receipt stale_fixture = {{3, 5, 6}, 0};
#if defined(__aarch64__)
    uint64_t native_value = 0;
#endif
    const uint64_t a = UINT64_C(0x12345678a0b0c0d0), b = UINT64_C(0xff00ff0012345678);
    const struct exo_p0_span owned = {(uintptr_t)arena, arena_size};
    /* Allow the required alignment padding between the V2 call's RW pieces. */
    const size_t call_bytes = sizeof(SkrP0WitnessWorkspace) + sizeof(SkrP0WitnessReceipt) +
        sizeof(struct paired_guest_context) + _Alignof(SkrP0WitnessWorkspace) - 1 +
        _Alignof(SkrP0WitnessReceipt) - 1 + _Alignof(struct paired_guest_context) - 1;
    /* Test allowance for hosted callbacks, not a measured board bound. */
    const struct exo_p0_requirements need = {(uint64_t)page, call_bytes, 8 * (uint64_t)page};
    struct exo_p0_reservation_layout layout;
    if (!exo_p0_plan_reservation(owned, (uint64_t)page, need, &layout) ||
        layout.workspace.base % _Alignof(SkrP0WitnessWorkspace) ||
        layout.workspace.base + layout.workspace.length != layout.guard.base ||
        mprotect((void *)(uintptr_t)layout.workspace.base, (size_t)layout.workspace.length,
                 PROT_READ | PROT_WRITE))
        goto out;

    struct exo_p0_call_storage storage;
    if (!exo_p0_plan_call_storage(layout.workspace,
            (struct exo_p0_rw_request){sizeof(SkrP0WitnessWorkspace), _Alignof(SkrP0WitnessWorkspace)},
            (struct exo_p0_rw_request){sizeof(SkrP0WitnessReceipt), _Alignof(SkrP0WitnessReceipt)},
            (struct exo_p0_rw_request){sizeof(struct paired_guest_context),
                                       _Alignof(struct paired_guest_context)}, &storage) ||
        storage.workspace.base % _Alignof(SkrP0WitnessWorkspace) ||
        storage.receipt.base % _Alignof(SkrP0WitnessReceipt) ||
        storage.context.base % _Alignof(struct paired_guest_context) ||
        storage.workspace.base < layout.workspace.base ||
        storage.workspace.base + storage.workspace.length > storage.receipt.base ||
        storage.receipt.base + storage.receipt.length > storage.context.base ||
        storage.context.base + storage.context.length > layout.guard.base)
        goto out;
    puts("Paired P0 V2 call storage: PASS (Linux-owned workspace, receipt and context)");

    struct exo_p0_ack ack = {0};
    struct exo_p0_observation obs = {id, EXO_P0_PEER_READY};
    struct exo_p0_native_receipt native = {id, 0};
    if (!exo_p0_ack_start(&ack, id, 0, 8) ||
        exo_p0_native_result_matches(&ack, a, b, &native) ||
        exo_p0_ack_poll(&ack, &obs, 1) != EXO_P0_READY_SEEN)
        goto out;
#if defined(__aarch64__)
    if (!paired_native_on_stack(&layout, a, b, &native_value) ||
        !paired_native_snapshot(&ack, id, a, b, native_value, stale_fixture))
        goto out;
    puts("Paired P0: guarded Linux stack returned before AMD64 dispatch");
    struct paired_guest_context *guest = (void *)(uintptr_t)storage.context.base;
    SkrP0WitnessReceipt *r = (SkrP0WitnessReceipt *)(uintptr_t)storage.receipt.base;
    SkrP0WitnessWorkspace *work = (void *)(uintptr_t)storage.workspace.base;
    const uintptr_t stack_bottom = (uintptr_t)layout.stack.base;
    const uintptr_t stack_top = stack_bottom + (uintptr_t)layout.stack.length;

    *r = (SkrP0WitnessReceipt){1, 2, 3};
    if (!paired_checked_call(stack_bottom, stack_top, paired_decline, guest,
                             work, r, SKR_P0_WITNESS_RUN_REFUSED) ||
        r->guest_rax || r->guest_rcx || r->next_pc)
        goto out;
    puts("Paired P0: guarded V2 refusal restored caller and cleared receipt");

    if (!paired_checked_call(stack_bottom, stack_top, paired_hosted, guest,
                             work, r, SKR_P0_WITNESS_OK) ||
        r->guest_rax != UINT64_C(0x200000054) ||
        r->guest_rcx != UINT64_C(0x10000002a) || r->next_pc != UINT64_C(0x10000400011))
        goto out;
    puts("Paired P0: V2 runner observed the guarded Linux stack and restored its caller");
    puts("Paired P0: native return then translated AMD64 succeeded with Linux-owned workspace");
#else
    struct exo_p0_ack modeled = ack;
    if (exo_p0_native_result_matches(&ack, a, b, &native) ||
        !paired_native_snapshot(&modeled, id, a, b, exo_p0_native_expected(a, b), stale_fixture))
        goto out;
    puts("Paired P0: incompatible host did not invoke either execution stage");
#endif
    failed = 0;
out:
    if (munmap(arena, arena_size) || failed)
        return 1;
#if defined(__aarch64__)
    /* Host-only: retry natively on the original caller stack, with no
     * arena left to use. A real board needs its own independent release. */
    const struct exo_p0_identity retry = {id.launch, id.reservation, id.generation + 1};
    const struct exo_p0_native_receipt previous = {id, native_value};
    const struct exo_p0_observation retry_ready = {retry, EXO_P0_PEER_READY};
    struct exo_p0_ack retry_ack = {0};
    if (!exo_p0_ack_start(&retry_ack, retry, 0, 8) ||
        exo_p0_ack_poll(&retry_ack, &retry_ready, 1) != EXO_P0_READY_SEEN ||
        !paired_native_snapshot(&retry_ack, retry, a ^ 1, b,
                                exo_p0_native_return(a ^ 1, b), previous))
        return 1;
    puts("Paired P0: fresh native retry passed after Linux arena release");
#endif
    return 0;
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
