/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/exoboot_p0_witness.h"
#include "skrillex/aarch64_emit.h"
#include "skrillex/x64_lift.h"
#include "exoboot_p0_guest.h"
#include <string.h>

SkrP0WitnessStatus skr_exoboot_p0_witness_v2(SkrP0WitnessRunner runner, void *context,
                                            SkrP0WitnessWorkspace *workspace,
                                            SkrP0WitnessReceipt *receipt)
{
    if (!receipt) return SKR_P0_WITNESS_NO_RUNNER;
    *receipt = (SkrP0WitnessReceipt){0};
    if (!runner) return SKR_P0_WITNESS_NO_RUNNER;
    if (!workspace) return SKR_P0_WITNESS_NO_WORKSPACE;
    const uint64_t start = UINT64_C(0x10000400000);
    const uint8_t bytes[] = {0x13, 0x57, 0x9b, 0xdf};
    _Static_assert(sizeof bytes == sizeof workspace->ram, "fixed P0 RAM size");
    UsirProgram program;
    SkrX64LiftResult lift;
    SkrAarch64EmitResult emission;
    if (usir_program_init_borrowed(&program,
            workspace->instructions, sizeof workspace->instructions / sizeof workspace->instructions[0],
            workspace->types, sizeof workspace->types / sizeof workspace->types[0]) != USIR_STATUS_OK)
        return SKR_P0_WITNESS_PREPARE_FAILED;
    if (skr_x64_lift_block(skr_exoboot_p0_arithmetic, sizeof skr_exoboot_p0_arithmetic,
                           start, &program, &lift) != USIR_STATUS_OK ||
        lift.end != SKR_X64_LIFT_RETURN || lift.instruction_count != 4 ||
        lift.bytes_consumed != sizeof skr_exoboot_p0_arithmetic ||
        skr_aarch64_emit_machine(&program, workspace->staging, sizeof workspace->staging,
                                 &emission) != SKR_AARCH64_EMIT_OK ||
        emission.code_size == 0 || emission.code_size > sizeof workspace->staging || emission.code_size % 4) {
        usir_program_free(&program);
        return SKR_P0_WITNESS_PREPARE_FAILED;
    }

    memcpy(workspace->ram, bytes, sizeof bytes);
    memcpy(workspace->reference_ram, bytes, sizeof bytes);
    UsirMachine *live = &workspace->live;
    UsirMachine *reference = &workspace->reference;
    *live = (UsirMachine){0};
    for (unsigned i = 0; i < 32; ++i)
        live->registers[i] = UINT64_C(0x1234567800000000) + i;
    live->flags = (UINT64_C(1) << USIR_FLAG_DIRECTION) | (UINT64_C(1) << USIR_FLAG_CARRY);
    live->defined_flags = live->flags;
    live->next_pc = UINT64_C(0xfeedface);
    live->memory = workspace->ram;
    live->memory_size = sizeof workspace->ram;
    live->memory_base = UINT64_C(0x100000000); /* synthetic guest RAM, not a board address */
    *reference = *live;
    reference->memory = workspace->reference_ram;
    UsirStatus status = usir_execute_with_scratch(&program, reference, NULL, workspace->scratch,
                                                   sizeof workspace->scratch / sizeof workspace->scratch[0]);
    usir_program_free(&program);
    if (status != USIR_STATUS_OK || reference->registers[0] != UINT64_C(0x200000054) ||
        reference->registers[1] != UINT64_C(0x10000002a) ||
        reference->next_pc != start + sizeof skr_exoboot_p0_arithmetic ||
        !reference->exited || reference->exception || memcmp(workspace->reference_ram, bytes, sizeof bytes))
        return SKR_P0_WITNESS_PREPARE_FAILED;
    if (runner(context, workspace->staging, emission.code_size, live) != 1)
        return SKR_P0_WITNESS_RUN_REFUSED;
    if (memcmp(live->registers, reference->registers, sizeof live->registers) ||
        live->flags != reference->flags || live->defined_flags != reference->defined_flags ||
        live->next_pc != reference->next_pc || live->exited != reference->exited ||
        live->exception != reference->exception || live->memory != workspace->ram ||
        live->memory_size != sizeof workspace->ram || live->memory_base != reference->memory_base ||
        memcmp(workspace->ram, bytes, sizeof bytes))
        return SKR_P0_WITNESS_MISMATCH;
    *receipt = (SkrP0WitnessReceipt){live->registers[0], live->registers[1], live->next_pc};
    return SKR_P0_WITNESS_OK;
}
