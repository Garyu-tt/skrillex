/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"

#include "skrillex/aarch64_emit.h"
#include "skrillex/block_cache.h"
#include "skrillex/usir_opt.h"
#include "skrillex/x64_lift.h"
#include "x64_mmu_internal.h"

#include <stdlib.h>
#include <string.h>

enum {
    X64_DECODE_WINDOW = SKR_X64_MAX_BLOCK_INSTRUCTIONS * 15,
    X64_CACHE_ENTRIES = 64,
    X64_CACHE_BYTES = 512 * 1024,
    X64_CODE_CAPACITY = 64 * 1024
};

typedef struct AddressSpace {
    const SkrMachine *machine;
    const SkrX64MmuConfig *paging;
    unsigned cpl;
    int allow_mmio;
    const SkrX64SystemConfig *system;
    SkrX64SystemState *state;
} AddressSpace;

typedef enum SystemOpcode {
    SYSTEM_NONE,
    SYSTEM_CLI,
    SYSTEM_STI,
    SYSTEM_HLT,
    SYSTEM_IRETQ
} SystemOpcode;

typedef struct SystemFlags {
    unsigned interrupt_enabled;
    unsigned shadow;
    unsigned halted;
} SystemFlags;

typedef struct AccessFault {
    uint64_t linear;
    SkrMachineStatus backing;
    SkrX64MmuStatus paging;
    SkrX64MmuResult walk;
} AccessFault;

typedef struct RamPart {
    const uint8_t *source;
    uint8_t *destination;
    size_t offset;
    size_t size;
} RamPart;

typedef struct DataStage {
    uint8_t bytes[8];
    RamPart parts[2];
    size_t part_count;
    uint64_t mmio_address;
    int is_mmio;
    SkrX64MmuAdUpdates updates;
} DataStage;

static int canonical_span(uint64_t address, size_t size) {
    if (!size || size - 1 > UINT64_MAX - address) return 0;
    uint64_t last = address + (size - 1);
    return last <= UINT64_C(0x00007fffffffffff) ||
           address >= UINT64_C(0xffff800000000000);
}

static size_t physical_span(const AddressSpace *space, uint64_t linear, size_t size,
                             SkrX64MmuAccess access, uint64_t *physical,
                             AccessFault *fault, SkrX64MmuAdUpdates *updates) {
    fault->linear = linear;
    *physical = linear;
    if (!space->paging) return size;
    if (updates)
        fault->paging = skr_x64_mmu_stage_ad(space->machine, space->paging,
                                           linear, access, space->cpl,
                                           &fault->walk, updates);
    else
        fault->paging = skr_x64_mmu_probe(space->machine, space->paging, linear,
                                          access, space->cpl, &fault->walk);
    if (fault->paging != SKR_X64_MMU_OK) {
        fault->backing = fault->walk.machine_status;
        return 0;
    }
    *physical = fault->walk.physical_address;
    uint64_t remaining = fault->walk.page_size -
                         (linear & (fault->walk.page_size - 1));
    return remaining < size ? (size_t)remaining : size;
}

static size_t fetch_paged(const AddressSpace *space, uint64_t start, size_t size,
                           uint8_t *code, AccessFault *fault) {
    size_t copied = 0;
    while (copied < size) {
        uint64_t physical;
        size_t span = physical_span(space, start + copied, size - copied,
                                     SKR_X64_MMU_EXECUTE, &physical, fault, NULL);
        if (!span) break;
        const uint8_t *source;
        SkrMachineStatus status = skr_machine_ram_span(
            space->machine, physical, span, SKR_MACHINE_EXECUTE, &source);
        if (status == SKR_MACHINE_OK) {
            memcpy(code + copied, source, span);
            copied += span;
            continue;
        }
        /* Preserve executable bytes before a physical mapping boundary. */
        for (size_t byte = 0; byte < span; ++byte) {
            status = skr_machine_ram_span(space->machine, physical + byte, 1,
                                          SKR_MACHINE_EXECUTE, &source);
            if (status != SKR_MACHINE_OK) {
                fault->linear = start + copied;
                fault->backing = status;
                return copied;
            }
            code[copied++] = *source;
        }
    }
    return copied;
}

static int stage_fetch_ad(const AddressSpace *space, uint64_t start, size_t size,
                          AccessFault *fault, SkrX64MmuAdUpdates *updates) {
    for (size_t offset = 0; offset < size;) {
        uint64_t physical;
        size_t span = physical_span(space, start + offset, size - offset,
                                     SKR_X64_MMU_EXECUTE, &physical, fault, updates);
        if (!span) return 0;
        offset += span;
    }
    return 1;
}

static int stage_data(const AddressSpace *space, uint64_t linear, size_t size,
                       int is_store, DataStage *stage, AccessFault *fault) {
    fault->linear = linear;
    if (!canonical_span(linear, size)) {
        fault->backing = SKR_MACHINE_RANGE;
        return 0;
    }
    if (!space->machine) {
        fault->backing = SKR_MACHINE_UNMAPPED;
        return 0;
    }
    for (size_t offset = 0; offset < size;) {
        uint64_t physical;
        size_t span = physical_span(space, linear + offset, size - offset,
                                     is_store ? SKR_X64_MMU_WRITE : SKR_X64_MMU_READ,
                                     &physical, fault, &stage->updates);
        if (!span) return 0;
        RamPart part = {.offset = offset, .size = span};
        if (is_store) {
            fault->backing = skr_machine_ram_write_span(space->machine, physical,
                                                         span, &part.destination);
        } else {
            fault->backing = skr_machine_ram_span(space->machine, physical, span,
                                                   SKR_MACHINE_READ, &part.source);
        }
        if (fault->backing == SKR_MACHINE_NOT_RAM && space->allow_mmio && span == size) {
            stage->is_mmio = 1;
            stage->mmio_address = physical;
            return 1;
        }
        if (fault->backing != SKR_MACHINE_OK) return 0;
        if (stage->part_count == sizeof stage->parts / sizeof stage->parts[0]) {
            fault->backing = SKR_MACHINE_RANGE;
            return 0;
        }
        stage->parts[stage->part_count++] = part;
        offset += span;
    }
    return 1;
}

static SkrX64RunStatus report_access_fault(SkrX64RunResult *result,
                                             const AccessFault *fault,
                                             uint8_t width,
                                             SkrX64RunStatus fallback) {
    result->memory_address = fault->linear;
    result->memory_status = fault->backing;
    result->memory_width = width;
    result->mmu_status = fault->paging;
    result->mmu = fault->walk;
    result->ir_status = USIR_STATUS_MEMORY_FAULT;
    if (fault->paging == SKR_X64_MMU_PAGE_FAULT) return SKR_X64_RUN_PAGE_FAULT;
    if (fault->paging == SKR_X64_MMU_INVALID_CONFIG) return SKR_X64_RUN_INVALID_ARGUMENT;
    return fallback;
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

static const uint8_t rflags_bits[USIR_FLAG_COUNT] = {
    [USIR_FLAG_CARRY] = 0, [USIR_FLAG_PARITY] = 2,
    [USIR_FLAG_AUXILIARY] = 4, [USIR_FLAG_ZERO] = 6,
    [USIR_FLAG_SIGN] = 7, [USIR_FLAG_OVERFLOW] = 11,
    [USIR_FLAG_DIRECTION] = 10
};

static void import_rflags(UsirMachine *machine, uint64_t rflags, uint64_t defined) {
    machine->flags = 0;
    machine->defined_flags = defined;
    for (unsigned flag = 0; flag < USIR_FLAG_COUNT; ++flag)
        machine->flags |= ((rflags >> rflags_bits[flag]) & 1u) << flag;
}

static uint64_t export_rflags(const UsirMachine *machine, const SystemFlags *system) {
    uint64_t rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    if (system->interrupt_enabled) rflags |= SKR_X64_INTERRUPT_RFLAGS_IF;
    /* Undefined USIR values get a deterministic zero in a concrete frame. */
    uint64_t defined = machine->flags & machine->defined_flags;
    for (unsigned flag = 0; flag < USIR_FLAG_COUNT; ++flag)
        rflags |= ((defined >> flag) & 1u) << rflags_bits[flag];
    return rflags;
}

static SkrX64InterruptState interrupt_state(const SkrX64RunResult *result,
                                             const SystemFlags *flags) {
    return (SkrX64InterruptState){
        result->guest_pc, result->machine.registers[4],
        export_rflags(&result->machine, flags)
    };
}

static void publish_interrupt_state(const SkrX64InterruptState *arch,
                                    SkrX64RunResult *result, SystemFlags *flags) {
    flags->interrupt_enabled = (arch->rflags & SKR_X64_INTERRUPT_RFLAGS_IF) != 0;
    flags->shadow = 0;
    result->machine.registers[4] = arch->rsp;
    result->machine.next_pc = arch->rip;
    result->machine.exited = 1;
    result->machine.exception = 0;
    result->guest_pc = arch->rip;
}

static SkrX64RunStatus poll_interrupt(const AddressSpace *space, SystemFlags *flags,
                                      SkrBlockCache *cache, SkrX64RunResult *result) {
    const SkrX64SystemConfig *system = space->system;
    if (system->route_interrupts)
        system->route_interrupts(system->route_context, system->lapic);

    uint8_t vector;
    if (!flags->interrupt_enabled || flags->shadow || !skr_x64_lapic_peek(system->lapic, &vector))
        return SKR_X64_RUN_OK;

    SkrX64InterruptState arch = interrupt_state(result, flags);
    result->interrupt_vector = vector;
    result->interrupt_status = skr_x64_interrupt_enter_pending(
        space->machine, space->paging, &system->idt, system->lapic, vector,
        &arch, &result->interrupt);
    if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
        return SKR_X64_RUN_INTERRUPT_FAULT;

    publish_interrupt_state(&arch, result, flags);
    flags->halted = 0;
    ++result->interrupt_entries;
    /* The interrupt stack can alias executable physical RAM or its PTEs. */
    result->invalidated_blocks += skr_block_cache_entry_count(cache);
    skr_block_cache_clear(cache);
    return SKR_X64_RUN_OK;
}

static SystemOpcode decode_system(const uint8_t *bytes, size_t size) {
    if (bytes[0] == 0xfa) return SYSTEM_CLI;
    if (bytes[0] == 0xfb) return SYSTEM_STI;
    if (bytes[0] == 0xf4) return SYSTEM_HLT;
    if (size >= 2 && bytes[0] == 0x48 && bytes[1] == 0xcf) return SYSTEM_IRETQ;
    return SYSTEM_NONE;
}

static SkrX64RunStatus execute_system(const AddressSpace *space, SystemOpcode opcode,
                                     SystemFlags *flags, SkrX64RunResult *result) {
    SkrX64InterruptState arch = interrupt_state(result, flags);
    if (opcode == SYSTEM_IRETQ) {
        result->interrupt_status = skr_x64_interrupt_iretq(
            space->machine, space->paging, &space->system->idt, &arch, &result->interrupt);
        if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
            return SKR_X64_RUN_INTERRUPT_FAULT;
        import_rflags(&result->machine, arch.rflags, SKR_X64_SYSTEM_DEFINED_FLAGS);
        ++result->interrupt_returns;
    } else {
        arch.rip += 1;
        if (opcode == SYSTEM_STI)
            arch.rflags |= SKR_X64_INTERRUPT_RFLAGS_IF;
        else if (opcode == SYSTEM_CLI)
            arch.rflags &= ~SKR_X64_INTERRUPT_RFLAGS_IF;
    }

    unsigned shadow = opcode == SYSTEM_STI && !flags->interrupt_enabled;
    publish_interrupt_state(&arch, result, flags);
    flags->shadow = shadow;
    flags->halted = opcode == SYSTEM_HLT;
    result->ir_status = USIR_STATUS_OK;
    ++result->instructions;
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus run_code(const uint8_t *code, size_t code_size,
                                uint64_t code_start, uint64_t entry,
                                size_t instruction_budget, SkrX64RunMode mode,
                                const AddressSpace *space,
                                const uint64_t initial_registers[16],
                                SkrX64RunResult *result) {
    if (!result) return SKR_X64_RUN_INVALID_ARGUMENT;
    *result = (SkrX64RunResult){.guest_pc = entry};
    if ((!code && !space->paging) || !canonical_span(code_start, code_size) ||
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
    result->machine.defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS;
    SystemFlags system_flags = {0};
    if (space->state) {
        import_rflags(&result->machine, space->state->rflags, space->state->defined_flags);
        system_flags.interrupt_enabled =
            (space->state->rflags & SKR_X64_INTERRUPT_RFLAGS_IF) != 0;
        system_flags.shadow = space->state->interrupt_shadow;
        system_flags.halted = space->state->halted;
    }
    while (result->instructions < instruction_budget) {
        if (space->system) {
            status = poll_interrupt(space, &system_flags, &cache, result);
            if (status != SKR_X64_RUN_OK) goto finish;
            if (system_flags.halted) {
                status = SKR_X64_RUN_HALTED;
                goto finish;
            }
        }
        uint64_t pc = result->guest_pc;
        if (pc < code_start || pc - code_start >= code_size) {
            status = SKR_X64_RUN_INVALID_PC;
            goto finish;
        }
        size_t offset = (size_t)(pc - code_start);
        size_t available = code_size - offset;
        if (available > X64_DECODE_WINDOW) available = X64_DECODE_WINDOW;
        uint8_t fetched[X64_DECODE_WINDOW];
        AccessFault fetch_fault = {0};
        int fetch_short = 0;
        const uint8_t *guest_bytes;
        if (space->paging) {
            size_t copied = fetch_paged(space, pc, available, fetched, &fetch_fault);
            if (!copied) {
                status = report_access_fault(result, &fetch_fault, 1, SKR_X64_RUN_INVALID_PC);
                goto finish;
            }
            fetch_short = copied < available;
            available = copied;
            guest_bytes = fetched;
        } else {
            guest_bytes = code + offset;
        }
        SkrBlockCacheKey key = {SKR_GUEST_ARCH_AMD64, 64, pc, guest_bytes, available};
        SkrBlockCacheView view = {0};
        int found = 0;
        SkrX64LiftResult lift;
        SystemOpcode system_opcode = space->system ? decode_system(guest_bytes, available)
                                                  : SYSTEM_NONE;
        size_t remaining = instruction_budget - result->instructions;
        size_t limit = remaining < SKR_X64_MAX_BLOCK_INSTRUCTIONS
                           ? remaining : SKR_X64_MAX_BLOCK_INSTRUCTIONS;
        if (system_flags.shadow) limit = 1;
        if (system_opcode == SYSTEM_NONE && mode == SKR_X64_RUN_NATIVE &&
            skr_block_cache_lookup_prefix(&cache, &key, &view, &found) !=
                SKR_BLOCK_CACHE_OK) {
            status = SKR_X64_RUN_TRANSLATION_FAILED;
            goto finish;
        }
        if (found) {
            if (view.payload_size <= sizeof lift) {
                status = SKR_X64_RUN_TRANSLATION_FAILED;
                goto finish;
            }
            memcpy(&lift, view.payload, sizeof lift);
            if (lift.instruction_count > limit) found = 0;
        }
        if (system_opcode != SYSTEM_NONE) {
            lift = (SkrX64LiftResult){
                .bytes_consumed = system_opcode == SYSTEM_IRETQ ? 2 : 1,
                .instruction_count = 1
            };
        } else if (!found) {
            result->ir_status = skr_x64_lift_block_limit(
                key.source, key.source_size, pc, limit, &program, &lift);
            if (result->ir_status != USIR_STATUS_OK) {
                result->stop_opcode = lift.stop_opcode;
                if (fetch_short && lift.needs_more) {
                    status = report_access_fault(result, &fetch_fault, 1, SKR_X64_RUN_INVALID_PC);
                } else {
                    status = result->ir_status == USIR_STATUS_UNSUPPORTED
                                 ? SKR_X64_RUN_UNSUPPORTED_GUEST
                                 : SKR_X64_RUN_TRANSLATION_FAILED;
                }
                goto finish;
            }
            key.source_size = lift.bytes_consumed;
        }
        if (!lift.instruction_count || !lift.bytes_consumed ||
            lift.bytes_consumed > available || lift.instruction_count > limit) {
            status = SKR_X64_RUN_TRANSLATION_FAILED;
            goto finish;
        }
        if (space->paging) {
            AccessFault update_fault = {0};
            SkrX64MmuAdUpdates updates = {0};
            if (!stage_fetch_ad(space, pc, lift.bytes_consumed, &update_fault, &updates)) {
                status = report_access_fault(result, &update_fault, 1, SKR_X64_RUN_INVALID_PC);
                goto finish;
            }
            if (updates.count) {
                skr_x64_mmu_apply_ad(&updates);
                /* An executable alias of a page table can expose the new A bits. */
                uint8_t refreshed[X64_DECODE_WINDOW];
                if (fetch_paged(space, pc, available, refreshed, &update_fault) != available ||
                    memcmp(refreshed, fetched, available) != 0)
                    continue;
            }
        }
        if (system_opcode != SYSTEM_NONE) {
            result->stop_opcode = guest_bytes[0];
            status = execute_system(space, system_opcode, &system_flags, result);
            if (status != SKR_X64_RUN_OK) goto finish;
            result->stop_opcode = 0;
            continue;
        }

        UsirMachine next = result->machine;
        DataStage stage = {0};
        const SkrX64MemoryAccess *access = &lift.memory_access;
        if (access->width) {
            if (lift.instruction_count != 1 ||
                lift.end != SKR_X64_LIFT_MEMORY_INSTRUCTION ||
                (access->width != 4 && access->width != 8) ||
                access->data_register >= 16) {
                status = SKR_X64_RUN_TRANSLATION_FAILED;
                goto finish;
            }
            uint64_t address = skr_x64_memory_address(access, &result->machine);
            result->memory_address = address;
            result->memory_width = access->width;
            AccessFault data_fault = {0};
            if (!stage_data(space, address, access->width, access->is_store,
                            &stage, &data_fault)) {
                result->stop_opcode = lift.stop_opcode;
                status = report_access_fault(result, &data_fault, access->width,
                                             SKR_X64_RUN_MEMORY_FAULT);
                goto finish;
            }
            if (stage.is_mmio) {
                /* Complete translation before calling a device that may DMA into RAM. */
                skr_x64_mmu_apply_ad(&stage.updates);
                result->memory_status = execute_mmio(space->machine, access,
                                                      stage.mmio_address, &next);
                if (result->memory_status != SKR_MACHINE_OK) {
                    result->stop_opcode = lift.stop_opcode;
                    result->ir_status = USIR_STATUS_MEMORY_FAULT;
                    status = SKR_X64_RUN_MEMORY_FAULT;
                    goto finish;
                }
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
                system_flags.shadow = 0;
                continue;
            }
            if (!access->is_store) {
                skr_x64_mmu_apply_ad(&stage.updates);
                for (size_t part = 0; part < stage.part_count; ++part) {
                    const RamPart *read = &stage.parts[part];
                    memcpy(stage.bytes + read->offset, read->source, read->size);
                }
            }
            next.memory = stage.bytes;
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
                    goto finish;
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
                goto finish;
            }
        } else {
            result->ir_status = usir_execute(&program, &next, NULL);
        }
        if (result->native_status != SKR_NATIVE_CODE_OK ||
            result->ir_status != USIR_STATUS_OK || !next.exited || next.exception) {
            result->stop_opcode = lift.stop_opcode;
            status = result->ir_status == USIR_STATUS_MEMORY_FAULT
                         ? SKR_X64_RUN_MEMORY_FAULT : SKR_X64_RUN_EXECUTION_FAILED;
            goto finish;
        }
        if (mode == SKR_X64_RUN_NATIVE) {
            ++result->native_blocks;
            if (found) ++result->cache_hits;
            else if (lift.end != SKR_X64_LIFT_UNSUPPORTED &&
                     (lift.end != SKR_X64_LIFT_INSTRUCTION_LIMIT ||
                      limit == SKR_X64_MAX_BLOCK_INSTRUCTIONS))
                (void)skr_block_cache_put(&cache, &key, view.payload, view.payload_size);
        }
        if (access->is_store) {
            skr_x64_mmu_apply_ad(&stage.updates);
            for (size_t part = 0; part < stage.part_count; ++part) {
                const RamPart *write = &stage.parts[part];
                memcpy(write->destination, stage.bytes + write->offset, write->size);
            }
            if (mode == SKR_X64_RUN_NATIVE) {
                if (space->paging) {
                    /* A virtual store may alias code or change its page tables. */
                    result->invalidated_blocks += skr_block_cache_entry_count(&cache);
                    skr_block_cache_clear(&cache);
                } else {
                    size_t invalidated = 0;
                    (void)skr_block_cache_invalidate_write(&cache, next.memory_base,
                                                           access->width, &invalidated);
                    result->invalidated_blocks += invalidated;
                }
            }
        }
        next.memory = NULL;
        next.memory_base = 0;
        next.memory_size = 0;
        result->machine = next;
        result->instructions += lift.instruction_count;
        result->guest_pc = next.next_pc;
        system_flags.shadow = 0;
        if (lift.end == SKR_X64_LIFT_RETURN) goto finish;
        if (result->instructions == instruction_budget) break;
        if (lift.end == SKR_X64_LIFT_UNSUPPORTED) {
            if (space->system) continue;
            result->stop_opcode = lift.stop_opcode;
            status = fetch_short && lift.needs_more
                         ? report_access_fault(result, &fetch_fault, 1, SKR_X64_RUN_INVALID_PC)
                         : SKR_X64_RUN_UNSUPPORTED_GUEST;
            goto finish;
        }
    }
    status = system_flags.halted ? SKR_X64_RUN_HALTED : SKR_X64_RUN_BUDGET_EXHAUSTED;

finish:
    if (space->state) {
        memcpy(space->state->registers, result->machine.registers,
               sizeof space->state->registers);
        space->state->rip = result->guest_pc;
        space->state->rflags = export_rflags(&result->machine, &system_flags);
        space->state->defined_flags = result->machine.defined_flags;
        space->state->interrupt_shadow = system_flags.shadow;
        space->state->halted = system_flags.halted;
    }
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
    const AddressSpace space = {0};
    return run_code(code, code_size, code_start, entry, instruction_budget, mode,
                    &space, NULL, result);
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
    const AddressSpace space = {.machine = machine, .allow_mmio = allow_mmio};
    return run_code(code, code_size, code_start, entry, instruction_budget, mode,
                    &space, initial_registers, result);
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

SkrX64RunStatus skr_x64_run_machine_paged(const SkrMachine *machine,
                                          const SkrX64MmuConfig *paging,
                                          unsigned cpl, uint64_t code_start,
                                          size_t code_size, uint64_t entry,
                                          const uint64_t initial_registers[16],
                                          size_t instruction_budget, SkrX64RunMode mode,
                                          SkrX64RunResult *result) {
    if (!machine || !paging || cpl > 3) {
        if (result) *result = (SkrX64RunResult){.guest_pc = entry};
        return SKR_X64_RUN_INVALID_ARGUMENT;
    }
    const AddressSpace space = {.machine = machine, .paging = paging, .cpl = cpl,
                                .allow_mmio = 1};
    return run_code(NULL, code_size, code_start, entry, instruction_budget, mode,
                    &space, initial_registers, result);
}

SkrX64RunStatus skr_x64_run_system(const SkrMachine *machine,
                                  const SkrX64MmuConfig *paging,
                                  const SkrX64SystemConfig *system,
                                  uint64_t code_start, size_t code_size,
                                  SkrX64SystemState *state,
                                  size_t instruction_budget, SkrX64RunMode mode,
                                  SkrX64RunResult *result) {
    if (!machine || !paging || !system || !system->lapic || !system->lapic->mapped ||
        !state || !(state->rflags & SKR_X64_INTERRUPT_RFLAGS_FIXED) ||
        (state->rflags & ~SKR_X64_SYSTEM_RFLAGS_MASK) ||
        (state->defined_flags & ~SKR_X64_SYSTEM_DEFINED_FLAGS) ||
        state->interrupt_shadow > 1 || state->halted > 1 ||
        (state->interrupt_shadow && state->halted) ||
        (state->interrupt_shadow && !(state->rflags & SKR_X64_INTERRUPT_RFLAGS_IF))) {
        if (result) *result = (SkrX64RunResult){.guest_pc = state ? state->rip : 0};
        return SKR_X64_RUN_INVALID_ARGUMENT;
    }
    SkrX64SystemConfig bounded = *system;
    bounded.idt.rflags_mask = SKR_X64_SYSTEM_RFLAGS_MASK;
    const AddressSpace space = {.machine = machine, .paging = paging, .allow_mmio = 1,
                                .system = &bounded, .state = state};
    return run_code(NULL, code_size, code_start, state->rip, instruction_budget, mode,
                    &space, state->registers, result);
}

const char *skr_x64_run_status_name(SkrX64RunStatus status) {
    static const char *const names[] = {
        "ok", "invalid argument", "native execution unavailable", "out of memory",
        "guest PC outside executable code", "unsupported guest instruction",
        "guest instruction budget exhausted", "translation failed", "execution failed",
        "guest memory fault", "guest page fault", "guest interrupt delivery or return fault",
        "guest halted until an eligible interrupt"
    };
    return (unsigned)status < sizeof names / sizeof names[0] ? names[status]
                                                              : "unknown";
}
