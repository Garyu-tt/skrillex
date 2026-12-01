/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"

#include "skrillex/aarch64_emit.h"
#include "skrillex/block_cache.h"
#include "skrillex/usir_opt.h"
#include "skrillex/x64_lift.h"

#include <stdlib.h>
#include <string.h>

enum {
    X64_DECODE_WINDOW = 64 * 15,
    X64_CACHE_ENTRIES = 64,
    X64_CACHE_BYTES = 512 * 1024,
    X64_CODE_CAPACITY = 64 * 1024
};

static int canonical_span(uint64_t address, size_t size) {
    if (!size || size - 1 > UINT64_MAX - address) return 0;
    uint64_t last = address + (size - 1);
    return last <= UINT64_C(0x00007fffffffffff) ||
           address >= UINT64_C(0xffff800000000000);
}

static SkrMachineStatus execute_mmio(const SkrMachine *machine,
                                      const SkrX64MemoryAccess *access,
                                      uint64_t address, UsirMachine *next) {
    if (access->is_store)
        return skr_machine_write_le(machine, address, access->width,
                                     next->registers[access->data_register]);
    return skr_machine_read_le(machine, address, access->width,
                                &next->registers[access->data_register]);
}

static SkrX64RunStatus run_code(const uint8_t *code, size_t code_size,
                                uint64_t code_start, uint64_t entry,
                                size_t instruction_budget, SkrX64RunMode mode,
                                const SkrMachine *machine,
                                const uint64_t initial_registers[16],
                                int allow_mmio,
                                SkrX64RunResult *result) {
    if (!result) return SKR_X64_RUN_INVALID_ARGUMENT;
    *result = (SkrX64RunResult){.guest_pc = entry};
    if (!code || !canonical_span(code_start, code_size) ||
        !instruction_budget ||
        (mode != SKR_X64_RUN_REFERENCE && mode != SKR_X64_RUN_NATIVE))
        return SKR_X64_RUN_INVALID_ARGUMENT;
    if (mode == SKR_X64_RUN_NATIVE &&
        skr_native_code_capability() == SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        result->native_status = SKR_NATIVE_CODE_UNAVAILABLE;
        return SKR_X64_RUN_NATIVE_UNAVAILABLE;
    }

    UsirProgram program;
    usir_program_init(&program);
    SkrBlockCache cache = SKR_BLOCK_CACHE_INITIALIZER;
    uint8_t *scratch = NULL;
    SkrX64RunStatus status = SKR_X64_RUN_OK;
    if (mode == SKR_X64_RUN_NATIVE) {
        scratch = malloc(sizeof(SkrX64LiftResult) + X64_CODE_CAPACITY);
        if (!scratch || skr_block_cache_init(&cache, X64_CACHE_ENTRIES,
                                              X64_CACHE_BYTES) != SKR_BLOCK_CACHE_OK) {
            status = SKR_X64_RUN_OUT_OF_MEMORY;
            goto done;
        }
    }

    if (initial_registers)
        memcpy(result->machine.registers, initial_registers,
               16 * sizeof result->machine.registers[0]);
    result->machine.defined_flags = (UINT64_C(1) << USIR_FLAG_COUNT) - 1;
    while (result->instructions < instruction_budget) {
        uint64_t pc = result->guest_pc;
        if (pc < code_start || pc - code_start >= code_size) {
            status = SKR_X64_RUN_INVALID_PC;
            goto done;
        }
        size_t offset = (size_t)(pc - code_start);
        size_t available = code_size - offset;
        if (available > X64_DECODE_WINDOW) available = X64_DECODE_WINDOW;
        SkrBlockCacheKey key = {SKR_GUEST_ARCH_AMD64, 64, pc, code + offset,
                                 available};
        SkrBlockCacheView view = {0};
        int found = 0;
        SkrX64LiftResult lift;
        if (mode == SKR_X64_RUN_NATIVE &&
            skr_block_cache_lookup_prefix(&cache, &key, &view, &found) !=
                SKR_BLOCK_CACHE_OK) {
            status = SKR_X64_RUN_TRANSLATION_FAILED;
            goto done;
        }
        if (found) {
            if (view.payload_size <= sizeof lift) {
                status = SKR_X64_RUN_TRANSLATION_FAILED;
                goto done;
            }
            memcpy(&lift, view.payload, sizeof lift);
        } else {
            result->ir_status = skr_x64_lift_block(key.source, key.source_size,
                                                    pc, &program, &lift);
            if (result->ir_status != USIR_STATUS_OK) {
                result->stop_opcode = lift.stop_opcode;
                status = result->ir_status == USIR_STATUS_UNSUPPORTED
                             ? SKR_X64_RUN_UNSUPPORTED_GUEST
                             : SKR_X64_RUN_TRANSLATION_FAILED;
                goto done;
            }
            key.source_size = lift.bytes_consumed;
        }
        if (!lift.instruction_count || lift.instruction_count >
                                          instruction_budget - result->instructions) {
            status = SKR_X64_RUN_BUDGET_EXHAUSTED;
            goto done;
        }

        UsirMachine next = result->machine;
        uint8_t staging[8] = {0};
        uint8_t *target = NULL;
        const SkrX64MemoryAccess *access = &lift.memory_access;
        if (access->width) {
            if (lift.instruction_count != 1 ||
                lift.end != SKR_X64_LIFT_MEMORY_INSTRUCTION ||
                (access->width != 4 && access->width != 8) ||
                access->data_register >= 16) {
                status = SKR_X64_RUN_TRANSLATION_FAILED;
                goto done;
            }
            uint64_t address = skr_x64_memory_address(access, &result->machine);
            result->memory_address = address;
            result->memory_width = access->width;
            if (!canonical_span(address, access->width)) {
                result->memory_status = SKR_MACHINE_RANGE;
            } else if (!machine) {
                result->memory_status = SKR_MACHINE_UNMAPPED;
            } else if (access->is_store) {
                result->memory_status = skr_machine_ram_write_span(
                    machine, address, access->width, &target);
            } else {
                const uint8_t *source;
                result->memory_status = skr_machine_ram_span(
                    machine, address, access->width, SKR_MACHINE_READ, &source);
                if (result->memory_status == SKR_MACHINE_OK)
                    memcpy(staging, source, access->width);
            }
            if (result->memory_status == SKR_MACHINE_NOT_RAM && allow_mmio) {
                result->memory_status = execute_mmio(machine, access, address, &next);
                if (result->memory_status == SKR_MACHINE_OK) {
                    /* A device may have changed RAM through DMA. */
                    result->invalidated_blocks += skr_block_cache_entry_count(&cache);
                    skr_block_cache_clear(&cache);
                    next.exited = 1;
                    next.exception = 0;
                    next.next_pc = lift.fallthrough_pc;
                    result->machine = next;
                    result->guest_pc = next.next_pc;
                    result->ir_status = USIR_STATUS_OK;
                    ++result->instructions;
                    ++result->mmio_accesses;
                    continue;
                }
            }
            if (result->memory_status != SKR_MACHINE_OK) {
                result->stop_opcode = lift.stop_opcode;
                result->ir_status = USIR_STATUS_MEMORY_FAULT;
                status = SKR_X64_RUN_MEMORY_FAULT;
                goto done;
            }
            next.memory = staging;
            next.memory_base = address;
            next.memory_size = access->width;
        }
        if (mode == SKR_X64_RUN_NATIVE) {
            if (!found) {
                result->ir_status = skr_usir_fold_constants(&program, NULL);
                if (result->ir_status == USIR_STATUS_OK)
                    result->ir_status = skr_usir_eliminate_dead_values(&program, NULL);
                SkrAarch64EmitResult emission;
                if (result->ir_status != USIR_STATUS_OK ||
                    skr_aarch64_emit_machine(&program, scratch + sizeof lift,
                                             X64_CODE_CAPACITY, &emission) !=
                        SKR_AARCH64_EMIT_OK) {
                    status = SKR_X64_RUN_TRANSLATION_FAILED;
                    goto done;
                }
                memcpy(scratch, &lift, sizeof lift);
                view.payload = scratch;
                view.payload_size = sizeof lift + emission.code_size;
            }
            SkrNativeCodeResult execution;
            result->native_status = skr_native_code_execute_machine(
                view.payload + sizeof lift, view.payload_size - sizeof lift, &next,
                &execution);
            result->ir_status = execution.machine_status;
            if (result->native_status == SKR_NATIVE_CODE_UNAVAILABLE) {
                status = SKR_X64_RUN_NATIVE_UNAVAILABLE;
                goto done;
            }
        } else {
            result->ir_status = usir_execute(&program, &next, NULL);
        }
        if (result->native_status != SKR_NATIVE_CODE_OK ||
            result->ir_status != USIR_STATUS_OK || !next.exited || next.exception) {
            result->stop_opcode = lift.stop_opcode;
            status = result->ir_status == USIR_STATUS_MEMORY_FAULT
                         ? SKR_X64_RUN_MEMORY_FAULT : SKR_X64_RUN_EXECUTION_FAILED;
            goto done;
        }
        if (mode == SKR_X64_RUN_NATIVE) {
            ++result->native_blocks;
            if (found) ++result->cache_hits;
            else (void)skr_block_cache_put(&cache, &key, view.payload, view.payload_size);
        }
        if (target) {
            memcpy(target, staging, access->width);
            if (mode == SKR_X64_RUN_NATIVE) {
                size_t invalidated = 0;
                (void)skr_block_cache_invalidate_write(&cache, next.memory_base,
                                                       access->width, &invalidated);
                result->invalidated_blocks += invalidated;
            }
        }
        next.memory = NULL;
        next.memory_base = 0;
        next.memory_size = 0;
        result->machine = next;
        result->instructions += lift.instruction_count;
        result->guest_pc = next.next_pc;
        if (lift.end == SKR_X64_LIFT_RETURN) goto done;
        if (lift.end == SKR_X64_LIFT_UNSUPPORTED) {
            result->stop_opcode = lift.stop_opcode;
            status = SKR_X64_RUN_UNSUPPORTED_GUEST;
            goto done;
        }
    }
    status = SKR_X64_RUN_BUDGET_EXHAUSTED;

done:
    skr_block_cache_destroy(&cache);
    usir_program_free(&program);
    free(scratch);
    return status;
}

SkrX64RunStatus skr_x64_run_code(const uint8_t *code, size_t code_size,
                                 uint64_t code_start, uint64_t entry,
                                 size_t instruction_budget, SkrX64RunMode mode,
                                 SkrX64RunResult *result) {
    return run_code(code, code_size, code_start, entry, instruction_budget, mode,
                    NULL, NULL, 0, result);
}

static SkrX64RunStatus run_machine(const SkrMachine *machine,
                                   uint64_t code_start, size_t code_size,
                                   uint64_t entry,
                                   const uint64_t initial_registers[16],
                                   size_t instruction_budget, SkrX64RunMode mode,
                                   int allow_mmio, SkrX64RunResult *result) {
    if (!result || !machine) return SKR_X64_RUN_INVALID_ARGUMENT;
    const uint8_t *code;
    SkrMachineStatus span = skr_machine_ram_span(
        machine, code_start, code_size, SKR_MACHINE_READ | SKR_MACHINE_EXECUTE, &code);
    if (span != SKR_MACHINE_OK) {
        *result = (SkrX64RunResult){.guest_pc = entry, .memory_status = span};
        return SKR_X64_RUN_INVALID_PC;
    }
    return run_code(code, code_size, code_start, entry, instruction_budget, mode,
                    machine, initial_registers, allow_mmio, result);
}

SkrX64RunStatus skr_x64_run_machine(const SkrMachine *machine,
                                    uint64_t code_start, size_t code_size,
                                    uint64_t entry,
                                    const uint64_t initial_registers[16],
                                    size_t instruction_budget, SkrX64RunMode mode,
                                    SkrX64RunResult *result) {
    return run_machine(machine, code_start, code_size, entry, initial_registers,
                       instruction_budget, mode, 0, result);
}

SkrX64RunStatus skr_x64_run_machine_io(const SkrMachine *machine,
                                       uint64_t code_start, size_t code_size,
                                       uint64_t entry,
                                       const uint64_t initial_registers[16],
                                       size_t instruction_budget, SkrX64RunMode mode,
                                       SkrX64RunResult *result) {
    return run_machine(machine, code_start, code_size, entry, initial_registers,
                       instruction_budget, mode, 1, result);
}

const char *skr_x64_run_status_name(SkrX64RunStatus status) {
    static const char *const names[] = {
        "ok", "invalid argument", "native execution unavailable", "out of memory",
        "guest PC outside executable code", "unsupported guest instruction",
        "guest instruction budget exhausted", "translation failed", "execution failed",
        "guest memory fault"
    };
    return (unsigned)status < sizeof names / sizeof names[0] ? names[status]
                                                              : "unknown";
}
