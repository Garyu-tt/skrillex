/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/x64_run.h"

#include "skrillex/block_cache.h"
#include "skrillex/x64_cpuid.h"
#ifndef SKR_X64_REFERENCE_ONLY
#include "skrillex/aarch64_emit.h"
#ifndef SKR_X64_NATIVE_BORROWED
#include "skrillex/usir_opt.h"
#endif
#endif
#include "x64_lift_internal.h"
#include "x64_mmu_internal.h"

#if !defined(SKR_X64_REFERENCE_ONLY) && !defined(SKR_X64_NATIVE_BORROWED)
#include <stdlib.h>
#endif
#include <string.h>

#ifndef SKR_X64_CACHE_ENTRIES
#define SKR_X64_CACHE_ENTRIES 64
#endif

#ifdef SKR_X64_REFERENCE_BORROWED
#if SKR_X64_CACHE_ENTRIES != 0
#error SKR_X64_REFERENCE_BORROWED requires SKR_X64_CACHE_ENTRIES=0
#endif
#ifndef SKR_X64_REFERENCE_INSTRUCTION_CAPACITY
#define SKR_X64_REFERENCE_INSTRUCTION_CAPACITY 1024
#endif
#ifndef SKR_X64_REFERENCE_VALUE_CAPACITY
#define SKR_X64_REFERENCE_VALUE_CAPACITY 4096
#endif
#endif

#ifdef SKR_X64_REFERENCE_ONLY
#ifndef SKR_X64_REFERENCE_BORROWED
#error SKR_X64_REFERENCE_ONLY requires SKR_X64_REFERENCE_BORROWED
#endif
#if SKR_X64_CACHE_ENTRIES != 0
#error SKR_X64_REFERENCE_ONLY requires SKR_X64_CACHE_ENTRIES=0
#endif
#endif

#ifdef SKR_X64_NATIVE_BORROWED
#ifdef SKR_X64_REFERENCE_ONLY
#error SKR_X64_NATIVE_BORROWED is incompatible with SKR_X64_REFERENCE_ONLY
#endif
#ifndef SKR_X64_REFERENCE_BORROWED
#error SKR_X64_NATIVE_BORROWED requires SKR_X64_REFERENCE_BORROWED
#endif
#if SKR_X64_CACHE_ENTRIES != 0
#error SKR_X64_NATIVE_BORROWED requires SKR_X64_CACHE_ENTRIES=0
#endif
#ifndef SKR_USIR_NO_HEAP
#error SKR_X64_NATIVE_BORROWED requires SKR_USIR_NO_HEAP
#endif
#ifndef SKR_BLOCK_CACHE_NO_HEAP
#error SKR_X64_NATIVE_BORROWED requires SKR_BLOCK_CACHE_NO_HEAP
#endif
#ifndef SKR_NATIVE_CODE_BARE_METAL
#error SKR_X64_NATIVE_BORROWED requires SKR_NATIVE_CODE_BARE_METAL
#endif
#ifndef SKR_NATIVE_CODE_BARE_METAL_BASE
#error SKR_NATIVE_CODE_BARE_METAL_BASE is required by SKR_X64_NATIVE_BORROWED
#endif
#ifndef SKR_NATIVE_CODE_BARE_METAL_BYTES
#error SKR_NATIVE_CODE_BARE_METAL_BYTES is required by SKR_X64_NATIVE_BORROWED
#endif
#ifndef SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT
#error SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT is required by SKR_X64_NATIVE_BORROWED
#endif
#if SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT < 4 || \
    (SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT & \
     (SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT - 1)) != 0
#error SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT must be a power of two at least 4
#endif
#endif

enum {
    X64_DECODE_WINDOW = SKR_X64_MAX_BLOCK_INSTRUCTIONS * 15,
    X64_CACHE_ENTRIES = SKR_X64_CACHE_ENTRIES,
    X64_CACHE_BYTES = 512 * 1024,
    X64_CODE_CAPACITY = 64 * 1024,
    X64_DESCRIPTOR_OPERAND_BYTES = 10,
    X64_STRING_ITERATION_QUANTUM = 1024,
    X64_DATA_SEGMENT_MASK = (1u << SKR_X64_SEG_ES) | (1u << SKR_X64_SEG_DS) |
                           (1u << SKR_X64_SEG_FS) | (1u << SKR_X64_SEG_GS)
};

#ifdef SKR_X64_NATIVE_BORROWED
_Static_assert((size_t)(SKR_NATIVE_CODE_BARE_METAL_BYTES) >= X64_CODE_CAPACITY,
               "native emitter arena must hold one complete x64 block");
#endif

#ifdef SKR_X64_NATIVE_FIXED_CACHE
#ifndef SKR_X64_NATIVE_BORROWED
#error SKR_X64_NATIVE_FIXED_CACHE requires SKR_X64_NATIVE_BORROWED
#endif
#include "x64_native_fixed_cache.h"
#include "native_code_fixed_internal.h"
_Static_assert(SKR_NATIVE_CODE_BARE_METAL_BYTES >=
    SKR_X64_FIXED_CACHE_SLOTS * X64_CODE_CAPACITY, "fixed cache arena too small");
_Static_assert(SKR_X64_FIXED_CACHE_SLOTS == 128, "fixed cache geometry mismatch");
_Static_assert((int)X64_DECODE_WINDOW == (int)SKR_X64_FIXED_CACHE_WINDOW,
    "fixed cache decode window mismatch");
static SkrX64FixedCacheLease borrowed_arena_busy;
static SkrX64FixedCacheEntry borrowed_slots[SKR_X64_FIXED_CACHE_SLOTS];
static SkrX64FixedCacheSession *borrowed_owner;

int skr_x64_fixed_session_begin(SkrX64FixedCacheSession *session)
{
    if (!session || !skr_x64_fixed_cache_acquire(&borrowed_arena_busy))
        return 0;
    uintptr_t arena = (uintptr_t)(SKR_NATIVE_CODE_BARE_METAL_BASE);
    if (!arena || (arena & (SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT - 1u)) ||
        arena > UINTPTR_MAX - (size_t)SKR_NATIVE_CODE_BARE_METAL_BYTES) {
        skr_x64_fixed_cache_release(&borrowed_arena_busy);
        return 0;
    }
    memset(borrowed_slots, 0, sizeof borrowed_slots);
    session->arena = arena;
    session->call.busy = 0;
#ifdef SKR_X64_NATIVE_PROFILE
    session->totals = (SkrNativeProfileTotals){0};
#ifdef SKR_X64_NATIVE_PROFILE_TIMED
    session->stages=(SkrStageClock){0};
#endif
#endif
    __atomic_store_n(&borrowed_owner, session, __ATOMIC_RELEASE);
    return 1;
}

#ifdef SKR_X64_NATIVE_PROFILE
size_t skr_x64_fixed_session_profile(SkrX64FixedCacheSession *session,
                                     uint8_t *out,size_t cap)
{
    if (!session || !out || cap < SKR_PROFILE_WIRE_BYTES ||
        __atomic_load_n(&borrowed_owner,__ATOMIC_ACQUIRE)!=session ||
        !skr_x64_fixed_cache_acquire(&session->call))
        return 0;
    size_t n=0;
    if (__atomic_load_n(&borrowed_owner,__ATOMIC_ACQUIRE)==session)
        n=skr_profile_encode(&session->totals,out,cap);
    skr_x64_fixed_cache_release(&session->call);
    return n;
}

#ifdef SKR_X64_NATIVE_PROFILE_TIMED
int skr_x64_fixed_session_timing(SkrX64FixedCacheSession *s,SkrStageClock *out)
{
    if(!s||!out||__atomic_load_n(&borrowed_owner,__ATOMIC_ACQUIRE)!=s||
       !skr_x64_fixed_cache_acquire(&s->call))return 0;
    int ok=__atomic_load_n(&borrowed_owner,__ATOMIC_ACQUIRE)==s;
    if(ok)*out=s->stages;
    skr_x64_fixed_cache_release(&s->call);
    return ok;
}
#endif

static void accumulate_profile(SkrNativeProfileTotals *t,const SkrX64RunResult *r)
{
    const SkrX64NativeProfile *p=&r->native_profile;
#define ADD(field,value) skr_profile_add(&t->field,(value),&t->flags)
    ADD(calls,1); ADD(retired,r->instructions);
    ADD(native_blocks,r->native_blocks); ADD(cache_hits,r->cache_hits);
    ADD(hit_attempts,p->hit_attempts); ADD(miss_attempts,p->miss_attempts);
    ADD(emitted_blocks,p->emitted_blocks); ADD(emitted_bytes,p->emitted_bytes);
    ADD(replaced_slots,p->replaced_slots); ADD(full_syncs,p->full_syncs);
    ADD(short_syncs,p->short_syncs);
#undef ADD
    t->occupied_slots=p->occupied_slots;
    t->resident_code_bytes=p->resident_code_bytes;
    if(t->occupied_slots>t->peak_slots)t->peak_slots=t->occupied_slots;
    if(t->resident_code_bytes>t->peak_code_bytes)t->peak_code_bytes=t->resident_code_bytes;
}
#endif

int skr_x64_fixed_session_end(SkrX64FixedCacheSession *session)
{
    if (!session || __atomic_load_n(&borrowed_owner, __ATOMIC_ACQUIRE) != session ||
        !skr_x64_fixed_cache_acquire(&session->call))
        return 0;
    if (__atomic_load_n(&borrowed_owner, __ATOMIC_ACQUIRE) != session) {
        skr_x64_fixed_cache_release(&session->call);
        return 0;
    }
    memset(borrowed_slots, 0, sizeof borrowed_slots);
    __atomic_store_n(&borrowed_owner, NULL, __ATOMIC_RELEASE);
    session->arena = 0;
    skr_x64_fixed_cache_release(&session->call);
    skr_x64_fixed_cache_release(&borrowed_arena_busy);
    return 1;
}
#endif

typedef struct AddressSpace {
    const SkrMachine *machine;
    const SkrX64MmuConfig *paging;
    unsigned cpl;
    int allow_mmio;
    const SkrX64SystemConfig *system;
    SkrX64SystemState *state;
    SkrX64MmuConfig *active_paging;
    const SkrX64MmuConfig *paging_capabilities;
#ifdef SKR_X64_NATIVE_FIXED_CACHE
    SkrX64FixedCacheSession *fixed_session;
#endif
} AddressSpace;

typedef struct SystemCpu {
    SkrX64InterruptConfig idt;
    SkrX64SyscallMsrs syscall;
    SkrX64DebugState debug;
    SkrX64X87Environment x87;
    SkrX64SegmentBases segment_bases;
    uint16_t data_selectors[SKR_X64_SEG_GS + 1];
    unsigned supervisor_data_segments;
    uint64_t cr2;
    uint64_t page_fault_return_rsp;
    size_t last_divide_error_retirement;
    unsigned page_fault_active;
    unsigned interrupt_enabled;
    unsigned shadow;
    unsigned halted;
    unsigned resume_flag;
    unsigned id_flag;
    uint64_t tsc_base;
} SystemCpu;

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
    uint8_t bytes[X64_DESCRIPTOR_OPERAND_BYTES];
    RamPart parts[2];
    size_t part_count;
    uint64_t mmio_address;
    int is_mmio;
    SkrX64MmuAdUpdates updates;
} DataStage;

typedef enum DataAccess {
    DATA_READ,
    DATA_WRITE,
    DATA_READ_MODIFY_WRITE
} DataAccess;

static int canonical_span(uint64_t address, size_t size) {
    if (!size || size - 1 > UINT64_MAX - address) return 0;
    uint64_t last = address + (size - 1);
    return last <= UINT64_C(0x00007fffffffffff) ||
           address >= UINT64_C(0xffff800000000000);
}

static uint64_t load_qword(const uint8_t *bytes) {
    uint64_t value = 0;
    for (unsigned byte = 0; byte < sizeof value; ++byte)
        value |= (uint64_t)bytes[byte] << (8 * byte);
    return value;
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
                       DataAccess access, DataStage *stage, AccessFault *fault) {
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
                                     access == DATA_READ ? SKR_X64_MMU_READ : SKR_X64_MMU_WRITE,
                                     &physical, fault, &stage->updates);
        if (!span) return 0;
        RamPart part = {.offset = offset, .size = span};
        if (access != DATA_READ) {
            fault->backing = skr_machine_ram_write_span(space->machine, physical,
                                                         span, &part.destination);
            if (fault->backing != SKR_MACHINE_OK && access == DATA_READ_MODIFY_WRITE)
                return 0;
        }
        if (access != DATA_WRITE) {
            fault->backing = skr_machine_ram_span(space->machine, physical, span,
                                                   SKR_MACHINE_READ, &part.source);
        }
        if (fault->backing == SKR_MACHINE_NOT_RAM && access != DATA_READ_MODIFY_WRITE &&
            space->allow_mmio && span == size) {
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

static void copy_staged_data(DataStage *stage, int overlay_ad) {
    for (size_t part = 0; part < stage->part_count; ++part) {
        const RamPart *read = &stage->parts[part];
        uint8_t *copy = stage->bytes + read->offset;
        memcpy(copy, read->source, read->size);
        if (overlay_ad) skr_x64_mmu_overlay_ad(&stage->updates, read->source, copy, read->size);
    }
}

static void read_staged_data(DataStage *stage) {
    skr_x64_mmu_apply_ad(&stage->updates);
    copy_staged_data(stage, 0);
}

static void write_staged_data(const DataStage *stage) {
    skr_x64_mmu_apply_ad(&stage->updates);
    for (size_t part = 0; part < stage->part_count; ++part) {
        const RamPart *write = &stage->parts[part];
        memcpy(write->destination, stage->bytes + write->offset, write->size);
    }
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
    if (access->is_store) {
        uint64_t value = access->is_immediate_store
            ? access->store_value : next->registers[access->data_register] >> access->register_shift;
        return skr_machine_write_le(machine, address, access->width, value);
    }
    uint64_t *reg = &next->registers[access->data_register];
    uint64_t value;
    SkrMachineStatus status = skr_machine_read_le(machine, address, access->width, &value);
    if (status != SKR_MACHINE_OK) return status;
    const unsigned destination_width = access->load_register_width
        ? access->load_register_width : access->width;
    if (access->load_sign_extend) {
        const uint64_t sign = UINT64_C(1) << (access->width * 8 - 1);
        value = (value ^ sign) - sign;
        if (destination_width < 8) value &= UINT64_MAX >> (64 - destination_width * 8);
    }
    if (destination_width < 4) {
        const uint64_t mask = (UINT64_C(1) << (destination_width * 8)) - 1;
        *reg = (*reg & ~(mask << access->register_shift)) | (value << access->register_shift);
    } else {
        *reg = value;
    }
    return SKR_MACHINE_OK;
}

static const uint8_t rflags_bits[USIR_FLAG_COUNT] = {
    [USIR_FLAG_CARRY] = 0, [USIR_FLAG_PARITY] = 2,
    [USIR_FLAG_AUXILIARY] = 4, [USIR_FLAG_ZERO] = 6,
    [USIR_FLAG_SIGN] = 7, [USIR_FLAG_OVERFLOW] = 11,
    [USIR_FLAG_DIRECTION] = 10
};

static uint64_t usir_flags_from_rflags(uint64_t rflags) {
    uint64_t flags = 0;
    for (unsigned flag = 0; flag < USIR_FLAG_COUNT; ++flag)
        flags |= ((rflags >> rflags_bits[flag]) & 1u) << flag;
    return flags;
}

static void import_rflags(UsirMachine *machine, uint64_t rflags, uint64_t defined) {
    machine->flags = usir_flags_from_rflags(rflags);
    machine->defined_flags = defined;
}

static uint64_t export_rflags(const UsirMachine *machine, const SystemCpu *cpu) {
    uint64_t rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    if (cpu->interrupt_enabled) rflags |= SKR_X64_INTERRUPT_RFLAGS_IF;
    if (cpu->resume_flag) rflags |= SKR_X64_INTERRUPT_RFLAGS_RF;
    if (cpu->id_flag) rflags |= SKR_X64_SYSTEM_RFLAGS_ID;
    /* Undefined USIR values get a deterministic zero in a concrete frame. */
    uint64_t defined = machine->flags & machine->defined_flags;
    for (unsigned flag = 0; flag < USIR_FLAG_COUNT; ++flag)
        rflags |= ((defined >> flag) & 1u) << rflags_bits[flag];
    return rflags;
}

static SkrX64InterruptState interrupt_state(const SkrX64RunResult *result,
                                             const SystemCpu *cpu) {
    return (SkrX64InterruptState){
        .rip = result->guest_pc, .rsp = result->machine.registers[4],
        .rflags = export_rflags(&result->machine, cpu), .cs = cpu->idt.cs, .ss = cpu->idt.ss
    };
}

static void publish_interrupt_state(const SkrX64InterruptState *arch,
                                    SkrX64RunResult *result, SystemCpu *cpu) {
    cpu->interrupt_enabled = (arch->rflags & SKR_X64_INTERRUPT_RFLAGS_IF) != 0;
    cpu->resume_flag = (arch->rflags & SKR_X64_INTERRUPT_RFLAGS_RF) != 0;
    cpu->id_flag = (arch->rflags & SKR_X64_SYSTEM_RFLAGS_ID) != 0;
    cpu->idt.cs = arch->cs;
    cpu->idt.ss = arch->ss;
    cpu->shadow = 0;
    result->machine.registers[4] = arch->rsp;
    result->machine.next_pc = arch->rip;
    result->machine.exited = 1;
    result->machine.exception = 0;
    result->guest_pc = arch->rip;
}

static void invalidate_all_blocks(SkrBlockCache *cache, SkrX64RunResult *result) {
    result->invalidated_blocks += skr_block_cache_entry_count(cache);
    skr_block_cache_clear(cache);
}

#if !defined(SKR_X64_REFERENCE_ONLY) && !defined(SKR_X64_NATIVE_BORROWED)
static void release_native_block(void *resource, void *context) {
    SkrNativeCodeStatus *failure = context;
    const SkrNativeCodeStatus status = skr_native_code_release(resource, NULL);
    if (*failure == SKR_NATIVE_CODE_OK) *failure = status;
}

static SkrNativeCodeStatus execute_cacheable_native(
    SkrBlockCache *cache, const SkrBlockCacheKey *key, const SkrX64LiftResult *lift,
    const uint8_t *code, size_t code_size, UsirMachine *next, SkrNativeCodeResult *execution,
    SkrNativeCodeStatus *cleanup_failure) {
    SkrNativeCode *prepared = NULL;
    SkrNativeCodeStatus status = skr_native_code_prepare_machine(code, code_size,
                                                                 &prepared, execution);
    if (status != SKR_NATIVE_CODE_OK) return status;

    const SkrBlockCacheResource resource = {
        .value = prepared,
        .bytes = execution->allocation_size,
        .release = release_native_block,
        .context = cleanup_failure
    };
    status = skr_native_code_execute_prepared_machine(prepared, next, execution);
    if (status == SKR_NATIVE_CODE_OK && execution->machine_status == USIR_STATUS_OK &&
        next->exited && !next->exception &&
        skr_block_cache_put_resource(cache, key, (const uint8_t *)lift,
                                     sizeof *lift, &resource) == SKR_BLOCK_CACHE_OK)
        return status;

    const SkrNativeCodeStatus cleanup = skr_native_code_release(prepared, NULL);
    return cleanup == SKR_NATIVE_CODE_OK ? status : cleanup;
}
#endif

#if !defined(SKR_X64_REFERENCE_ONLY) && !defined(SKR_X64_NATIVE_BORROWED)
static void release_reference_block(void *resource, void *context) {
    (void)context;
    usir_free_prepared(resource);
}

static UsirStatus execute_cacheable_reference(
    SkrBlockCache *cache, const SkrBlockCacheKey *key, const SkrX64LiftResult *lift,
    UsirProgram *program, UsirMachine *next) {
    UsirPreparedProgram *prepared = NULL;
    size_t bytes = 0;
    if (usir_prepare_execution(program, &prepared, &bytes) != USIR_STATUS_OK)
        return usir_execute(program, next, NULL);

    const SkrBlockCacheResource resource = {
        .value = prepared,
        .bytes = bytes,
        .release = release_reference_block
    };
    const UsirStatus status = usir_execute_prepared(prepared, next, NULL);
    if (status != USIR_STATUS_OK || !next->exited || next->exception ||
        skr_block_cache_put_resource(cache, key, (const uint8_t *)lift,
                                     sizeof *lift, &resource) != SKR_BLOCK_CACHE_OK)
        usir_free_prepared(prepared);
    return status;
}
#endif

static void commit_interrupt(const SkrX64InterruptState *arch, SystemCpu *cpu,
                             SkrBlockCache *cache, SkrX64RunResult *result) {
    publish_interrupt_state(arch, result, cpu);
    cpu->halted = 0;
    /* A stack frame can alias executable physical RAM or its PTEs. */
    invalidate_all_blocks(cache, result);
}

static SkrX64RunStatus poll_interrupt(const AddressSpace *space, SystemCpu *cpu,
                                      SkrBlockCache *cache, SkrX64RunResult *result) {
    const SkrX64SystemConfig *system = space->system;
    if (system->route_interrupts)
        system->route_interrupts(system->route_context, system->lapic);

    uint8_t vector;
    if (!cpu->interrupt_enabled || cpu->shadow)
        return SKR_X64_RUN_OK;
    if (system->interrupt_source) {
        if (!system->interrupt_source->peek(system->interrupt_source->context, &vector))
            return SKR_X64_RUN_OK;
    } else if (!skr_x64_lapic_peek(system->lapic, &vector)) {
        return SKR_X64_RUN_OK;
    }

    SkrX64InterruptState arch = interrupt_state(result, cpu);
    result->interrupt_vector = vector;
    result->interrupt_status = system->interrupt_source
        ? skr_x64_interrupt_enter_source(space->machine, space->paging, &cpu->idt,
                                         system->interrupt_source, vector,
                                         &arch, &result->interrupt)
        : skr_x64_interrupt_enter_pending(space->machine, space->paging, &cpu->idt,
                                          system->lapic, vector,
                                          &arch, &result->interrupt);
    if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
        return SKR_X64_RUN_INTERRUPT_FAULT;

    commit_interrupt(&arch, cpu, cache, result);
    ++result->interrupt_entries;
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus deliver_page_fault(const AddressSpace *space, SystemCpu *cpu,
                                          SkrBlockCache *cache, SkrX64RunResult *result) {
    cpu->cr2 = result->mmu.linear_address;
    if (cpu->page_fault_active) return SKR_X64_RUN_PAGE_FAULT;

    SkrX64InterruptState arch = interrupt_state(result, cpu);
    result->interrupt_vector = SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR;
    result->interrupt_status = skr_x64_interrupt_enter_page_fault(
        space->machine, space->paging, &cpu->idt, result->mmu.page_fault_error,
        &arch, &result->interrupt);
    if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
        return SKR_X64_RUN_INTERRUPT_FAULT;

    cpu->page_fault_active = 1;
    cpu->page_fault_return_rsp = arch.rsp + sizeof(uint64_t);
    commit_interrupt(&arch, cpu, cache, result);
    result->stop_opcode = 0;
    result->ir_status = USIR_STATUS_OK;
    ++result->exception_entries;
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus deliver_divide_error(const AddressSpace *space, SystemCpu *cpu,
                                            SkrBlockCache *cache, SkrX64RunResult *result) {
    result->interrupt_vector = SKR_X64_INTERRUPT_DIVIDE_ERROR_VECTOR;
    if (cpu->last_divide_error_retirement == result->instructions)
        return SKR_X64_RUN_DIVIDE_FAULT;

    SkrX64InterruptState arch = interrupt_state(result, cpu);
    result->interrupt_status = skr_x64_interrupt_enter_divide_error(
        space->machine, space->paging, &cpu->idt, &arch, &result->interrupt);
    if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
        return SKR_X64_RUN_INTERRUPT_FAULT;

    cpu->last_divide_error_retirement = result->instructions;
    commit_interrupt(&arch, cpu, cache, result);
    ++result->exception_entries;
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus load_table_register(const AddressSpace *space,
                                          const SkrX64MemoryAccess *access,
                                          uint64_t *table_base, uint16_t *table_limit,
                                          SkrX64RunResult *result) {
    uint64_t address = skr_x64_memory_address(access, &result->machine);
    DataStage stage = {0};
    AccessFault fault = {0};
    if (!stage_data(space, address, X64_DESCRIPTOR_OPERAND_BYTES, DATA_READ, &stage, &fault) ||
        stage.is_mmio)
        return report_access_fault(result, &fault, X64_DESCRIPTOR_OPERAND_BYTES,
                                    SKR_X64_RUN_MEMORY_FAULT);

    read_staged_data(&stage);
    uint64_t base = load_qword(stage.bytes + 2);
    if (!canonical_span(base, 1)) {
        result->memory_address = address;
        result->memory_width = X64_DESCRIPTOR_OPERAND_BYTES;
        result->memory_status = SKR_MACHINE_RANGE;
        return SKR_X64_RUN_EXECUTION_FAILED;
    }
    *table_base = base;
    *table_limit = (uint16_t)(stage.bytes[0] | ((uint16_t)stage.bytes[1] << 8));
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus store_gdtr(const AddressSpace *space, const SkrX64MemoryAccess *access,
                                 const SystemCpu *cpu, SkrBlockCache *cache,
                                 SkrX64RunResult *result) {
    uint64_t address = skr_x64_memory_address(access, &result->machine);
    DataStage stage = {0};
    AccessFault fault = {0};
    if (!stage_data(space, address, X64_DESCRIPTOR_OPERAND_BYTES, DATA_WRITE, &stage, &fault) ||
        stage.is_mmio)
        return report_access_fault(result, &fault, X64_DESCRIPTOR_OPERAND_BYTES,
                                    SKR_X64_RUN_MEMORY_FAULT);

    stage.bytes[0] = (uint8_t)cpu->idt.gdtr_limit;
    stage.bytes[1] = (uint8_t)(cpu->idt.gdtr_limit >> 8);
    for (unsigned byte = 0; byte < sizeof cpu->idt.gdtr_base; ++byte)
        stage.bytes[2 + byte] = (uint8_t)(cpu->idt.gdtr_base >> (8 * byte));
    write_staged_data(&stage);
    invalidate_all_blocks(cache, result);
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus report_descriptor_fault(SkrX64RunResult *result) {
    if (result->interrupt_status != SKR_X64_INTERRUPT_PAGE_FAULT)
        return SKR_X64_RUN_INTERRUPT_FAULT;

    AccessFault fault = {.linear = result->interrupt.linear_address,
                         .backing = result->interrupt.machine_status,
                         .paging = result->interrupt.mmu_status, .walk = result->interrupt.mmu};
    return report_access_fault(result, &fault, 1, SKR_X64_RUN_MEMORY_FAULT);
}

static SkrX64RunStatus bad_control_target(SkrX64RunResult *result, uint64_t target) {
    result->memory_address = target;
    result->memory_status = SKR_MACHINE_RANGE;
    return SKR_X64_RUN_EXECUTION_FAILED;
}

static int is_near_call(SkrX64SystemOpcode opcode) {
    return opcode == SKR_X64_SYSTEM_CALL_NEAR || opcode == SKR_X64_SYSTEM_CALL_NEAR_REGISTER ||
           opcode == SKR_X64_SYSTEM_CALL_NEAR_MEMORY;
}

static SkrX64RunStatus read_near_pointer(const AddressSpace *space,
                                        const SkrX64MemoryAccess *address,
                                        DataStage *stage, uint64_t *target,
                                        SkrX64RunResult *result) {
    const uint64_t linear = skr_x64_memory_address(address, &result->machine);
    AccessFault fault = {0};
    result->memory_address = linear;
    result->memory_width = sizeof(uint64_t);
    if (!stage_data(space, linear, sizeof(uint64_t), DATA_READ, stage, &fault) || stage->is_mmio)
        return report_access_fault(result, &fault, sizeof(uint64_t), SKR_X64_RUN_MEMORY_FAULT);
    copy_staged_data(stage, 1);
    *target = load_qword(stage->bytes);
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus execute_memory_stack(const AddressSpace *space,
                                           const SkrX64SystemInstruction *instruction,
                                           const SystemCpu *cpu, SkrX64InterruptState *arch,
                                           SkrBlockCache *cache, SkrX64RunResult *result) {
    const unsigned width = instruction->operand16 ? 2u : 8u;
    const int pop = instruction->opcode == SKR_X64_SYSTEM_POP_MEMORY;
    const uint64_t next_rsp = pop ? arch->rsp + width : arch->rsp - width;
    UsirMachine address_state = result->machine;
    /* POP computes an RSP-based destination after increment, PUSH reads
       its source using the original RSP. Do not commit RSP until both pass. */
    if (pop) address_state.registers[4] = next_rsp;
    uint64_t operand = skr_x64_memory_address(&instruction->address, &address_state);
    if (instruction->source_segment == SKR_X64_ADDRESS_FS) operand += cpu->segment_bases.fs;
    if (instruction->source_segment == SKR_X64_ADDRESS_GS) operand += cpu->segment_bases.gs;
    const uint64_t read_address = pop ? arch->rsp : operand;
    const uint64_t write_address = pop ? operand : next_rsp;
    DataStage source = {0}, destination = {0};
    AccessFault fault = {0};
    AddressSpace ram = *space;
    ram.allow_mmio = 0;
    if (!stage_data(&ram, read_address, width, DATA_READ, &source, &fault) ||
        !stage_data(&ram, write_address, width, DATA_WRITE, &destination, &fault))
        return report_access_fault(result, &fault, (uint8_t)width, SKR_X64_RUN_MEMORY_FAULT);
    /* The operand can overlap the destination or its page tables. Both
       translations are checked before any architecturally visible write. */
    skr_x64_mmu_apply_ad(&source.updates);
    skr_x64_mmu_apply_ad(&destination.updates);
    copy_staged_data(&source, 0);
    memcpy(destination.bytes, source.bytes, width);
    write_staged_data(&destination);
    invalidate_all_blocks(cache, result);
    result->memory_address = write_address;
    result->memory_width = (uint8_t)width;
    arch->rsp = next_rsp;
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus execute_near_stack(const AddressSpace *space,
                                         const SkrX64SystemInstruction *instruction,
                                         SkrX64InterruptState *arch, SkrBlockCache *cache,
                                         SkrX64RunResult *result) {
    const SkrX64SystemOpcode opcode = instruction->opcode;
    const int returning = opcode == SKR_X64_SYSTEM_RETURN_NEAR;
    const int pop_flags = opcode == SKR_X64_SYSTEM_POP_FLAGS;
    const int leave = opcode == SKR_X64_SYSTEM_LEAVE;
    const int push_flags = opcode == SKR_X64_SYSTEM_PUSH_FLAGS;
    const int pop = returning || pop_flags || leave || opcode == SKR_X64_SYSTEM_POP_REGISTER;
    const int call = is_near_call(opcode);
    const int call_memory = opcode == SKR_X64_SYSTEM_CALL_NEAR_MEMORY;
    const uint64_t return_pc = arch->rip + instruction->length;
    uint64_t call_target = return_pc + instruction->immediate;
    DataStage target = {0};
    if (opcode == SKR_X64_SYSTEM_CALL_NEAR_REGISTER) {
        call_target = result->machine.registers[instruction->register_index];
    } else if (call_memory) {
        /* An RSP-based operand uses the stack pointer before the push. */
        const SkrX64RunStatus status = read_near_pointer(space, &instruction->address, &target,
                                                         &call_target, result);
        if (status != SKR_X64_RUN_OK) return status;
    }
    if (call && !canonical_span(call_target, 1)) return bad_control_target(result, call_target);

    const unsigned width = (leave || push_flags) && instruction->operand16 ? 2 : sizeof(uint64_t);
    const uint64_t stack_pointer = leave ? result->machine.registers[5] : arch->rsp;
    const uint64_t address = pop ? stack_pointer : stack_pointer - width;
    result->memory_address = address;
    result->memory_width = (uint8_t)width;
    DataStage stage = {0};
    AccessFault fault = {0};
    if (!stage_data(space, address, width, pop ? DATA_READ : DATA_WRITE,
                    &stage, &fault) || stage.is_mmio)
        return report_access_fault(result, &fault, (uint8_t)width, SKR_X64_RUN_MEMORY_FAULT);

    if (pop) {
        copy_staged_data(&stage, 1);
        const uint64_t value = load_qword(stage.bytes);
        if (returning && !canonical_span(value, 1)) return bad_control_target(result, value);
        if (pop_flags) {
            /* The supplied value may only enable modes represented by the runner. */
            uint64_t unavailable = UINT64_C(0x44100); /* AC, NT, TF. */
            if (space->cpl == 0) unavailable |= UINT64_C(3) << 12; /* IOPL */
            if (value & unavailable) {
                result->ir_status = USIR_STATUS_UNSUPPORTED;
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            }
            uint64_t writable = SKR_X64_SYSTEM_RFLAGS_MASK & ~SKR_X64_INTERRUPT_RFLAGS_RF;
            if (space->cpl == 3) writable &= ~SKR_X64_INTERRUPT_RFLAGS_IF;
            arch->rflags = (arch->rflags & ~writable) | (value & writable) |
                          SKR_X64_INTERRUPT_RFLAGS_FIXED;
            import_rflags(&result->machine, arch->rflags, SKR_X64_SYSTEM_DEFINED_FLAGS);
        }
        skr_x64_mmu_apply_ad(&stage.updates);
        arch->rsp = address + width;
        if (returning)
            arch->rip = value;
        else if (leave)
            result->machine.registers[5] = width == 2
                ? (stack_pointer & ~UINT64_C(0xffff)) | (uint16_t)value : value;
        else if (!pop_flags) {
            if (instruction->register_index == 4)
                arch->rsp = value;
            else
                result->machine.registers[instruction->register_index] = value;
        }
    } else {
        uint64_t value = instruction->immediate;
        if (call) value = return_pc;
        else if (push_flags)
            /* The flags image excludes RF, VM, and reserved upper bits. */
            value = arch->rflags & UINT64_C(0x00fcffff);
        else if (opcode == SKR_X64_SYSTEM_PUSH_REGISTER)
            value = result->machine.registers[instruction->register_index];
        for (unsigned byte = 0; byte < width; ++byte)
            stage.bytes[byte] = (uint8_t)(value >> (byte * 8));
        /* Both operands have passed preflight, including when their RAM overlaps. */
        if (call_memory) skr_x64_mmu_apply_ad(&target.updates);
        write_staged_data(&stage);
        invalidate_all_blocks(cache, result);
        arch->rsp = address;
        if (call) arch->rip = call_target;
    }
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus load_segment(const AddressSpace *space,
                                   const SkrX64SystemInstruction *instruction,
                                   const SystemCpu *cpu, SkrX64InterruptState *arch,
                                   SkrBlockCache *cache, SkrX64RunResult *result) {
    uint16_t selector;
    uint64_t target = 0;
    int far_jump = instruction->opcode == SKR_X64_SYSTEM_JUMP_FAR;
    if (far_jump) {
        uint64_t address = skr_x64_memory_address(&instruction->address, &result->machine);
        DataStage stage = {0};
        AccessFault fault = {0};
        if (!stage_data(space, address, X64_DESCRIPTOR_OPERAND_BYTES, DATA_READ, &stage, &fault) ||
            stage.is_mmio)
            return report_access_fault(result, &fault, X64_DESCRIPTOR_OPERAND_BYTES,
                                       SKR_X64_RUN_MEMORY_FAULT);
        read_staged_data(&stage);
        target = load_qword(stage.bytes);
        selector = (uint16_t)(stage.bytes[8] | ((uint16_t)stage.bytes[9] << 8));
        if (!canonical_span(target, 1)) {
            result->interrupt_status = SKR_X64_INTERRUPT_INVALID_FRAME;
            result->interrupt = (SkrX64InterruptResult){.linear_address = target};
            return SKR_X64_RUN_INTERRUPT_FAULT;
        }
        result->interrupt_status = skr_x64_interrupt_load_cs(
            space->machine, space->paging, &cpu->idt, selector, &result->interrupt);
    } else {
        selector = (uint16_t)result->machine.registers[instruction->register_index];
        result->interrupt_status = skr_x64_interrupt_load_ss(
            space->machine, space->paging, &cpu->idt, selector, &result->interrupt);
    }

    if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
        return report_descriptor_fault(result);

    if (far_jump) {
        arch->cs = selector;
        arch->rip = target;
    } else {
        arch->ss = selector;
    }
    /* A descriptor's Accessed bit may alias code or a page-table entry. */
    if (selector) invalidate_all_blocks(cache, result);
    return SKR_X64_RUN_OK;
}

static uint64_t *segment_base_msr(SkrX64SegmentBases *bases, uint32_t index) {
    switch (index) {
    case SKR_X64_MSR_FS_BASE: return &bases->fs;
    case SKR_X64_MSR_GS_BASE: return &bases->gs;
    case SKR_X64_MSR_KERNEL_GS_BASE: return &bases->kernel_gs;
    default: return NULL;
    }
}

static SkrX64SyscallStatus execute_msr(SystemCpu *cpu, const AddressSpace *space,
                                      int write, uint64_t registers[16]) {
    uint32_t index = (uint32_t)registers[1];
    uint64_t *base = segment_base_msr(&cpu->segment_bases, index);
    unsigned nx_enabled = space->paging->nx_enabled;
    if (write) {
        uint64_t value = ((uint64_t)(uint32_t)registers[2] << 32) | (uint32_t)registers[0];
        if (index == SKR_X64_MSR_EFER) {
            unsigned requested_nx = (value & SKR_X64_EFER_NXE) != 0;
            if (requested_nx && !space->paging_capabilities->nx_enabled)
                return SKR_X64_SYSCALL_INVALID_VALUE;
            /* The MSR helper validates the fixed long-mode bits and updates SCE. */
            SkrX64SyscallStatus status =
                skr_x64_syscall_write_msr(&cpu->syscall, requested_nx, index, value);
            if (status == SKR_X64_SYSCALL_OK)
                space->active_paging->nx_enabled = requested_nx;
            return status;
        }
        if (!base) return skr_x64_syscall_write_msr(&cpu->syscall, nx_enabled, index, value);
        if (!canonical_span(value, 1)) return SKR_X64_SYSCALL_INVALID_TARGET;
        *base = value;
        return SKR_X64_SYSCALL_OK;
    }

    uint64_t value;
    if (base) {
        value = *base;
    } else {
        SkrX64SyscallStatus status = skr_x64_syscall_read_msr(
            &cpu->syscall, nx_enabled, index, &value);
        if (status != SKR_X64_SYSCALL_OK) return status;
    }
    registers[0] = (uint32_t)value;
    registers[2] = value >> 32;
    return SKR_X64_SYSCALL_OK;
}

static uint64_t string_value(const uint8_t *bytes, unsigned width) {
    uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i) value |= (uint64_t)bytes[i] << (8*i);
    return value;
}

static void string_compare_flags(UsirMachine *machine, uint64_t left, uint64_t right, unsigned width) {
    const uint64_t mask = UINT64_MAX >> (64 - width*8);
    const uint64_t sign = UINT64_C(1) << (width*8 - 1);
    const uint64_t difference = (left - right) & mask;
    unsigned parity = 1;
    for (unsigned bit = 0; bit < 8; ++bit) parity ^= (unsigned)((difference >> bit) & 1u);
    const uint64_t flags =
        ((uint64_t)(left < right) << USIR_FLAG_CARRY) |
        ((uint64_t)parity << USIR_FLAG_PARITY) |
        ((uint64_t)(((left ^ right ^ difference) & 0x10u) != 0) << USIR_FLAG_AUXILIARY) |
        ((uint64_t)(difference == 0) << USIR_FLAG_ZERO) |
        ((uint64_t)((difference & sign) != 0) << USIR_FLAG_SIGN) |
        ((uint64_t)(((left ^ right) & (left ^ difference) & sign) != 0) << USIR_FLAG_OVERFLOW);
    const uint64_t direction = UINT64_C(1) << USIR_FLAG_DIRECTION;
    machine->flags = (machine->flags & direction) | flags;
    machine->defined_flags |= SKR_X64_SYSTEM_DEFINED_FLAGS & ~direction;
}

static int is_string_opcode(SkrX64SystemOpcode opcode) {
    return opcode == SKR_X64_SYSTEM_MOVE_STRING || opcode == SKR_X64_SYSTEM_STORE_STRING ||
           opcode == SKR_X64_SYSTEM_COMPARE_STRING || opcode == SKR_X64_SYSTEM_SCAN_STRING;
}

static SkrX64RunStatus execute_string_element(const AddressSpace *space,
                                             const SkrX64SystemInstruction *instruction,
                                             SystemCpu *cpu, SkrBlockCache *cache,
                                             SkrX64RunResult *result, int *again) {
    uint64_t *registers = result->machine.registers;
    *again = 0;
    if (instruction->repeat && registers[1] == 0) return SKR_X64_RUN_OK;

    const uint64_t direction_flag = UINT64_C(1) << USIR_FLAG_DIRECTION;
    if (!(result->machine.defined_flags & direction_flag)) {
        result->ir_status = USIR_STATUS_UNDEFINED_VALUE;
        return SKR_X64_RUN_EXECUTION_FAILED;
    }

    const int copy = instruction->opcode == SKR_X64_SYSTEM_MOVE_STRING;
    const int compare = instruction->opcode == SKR_X64_SYSTEM_COMPARE_STRING;
    const int scan = instruction->opcode == SKR_X64_SYSTEM_SCAN_STRING;
    const int reads_source = copy || compare;
    uint64_t source_address = registers[6];
    if (instruction->source_segment == SKR_X64_ADDRESS_FS)
        source_address += cpu->segment_bases.fs;
    else if (instruction->source_segment == SKR_X64_ADDRESS_GS)
        source_address += cpu->segment_bases.gs;

    AddressSpace ram = *space;
    ram.allow_mmio = 0;
    DataStage source = {0}, destination = {0};
    AccessFault fault = {0};
    const uint8_t width = instruction->width;
    if ((reads_source && !stage_data(&ram, source_address, width, DATA_READ, &source, &fault)) ||
        !stage_data(&ram, registers[7], width, compare || scan ? DATA_READ : DATA_WRITE, &destination, &fault))
        return report_access_fault(result, &fault, width, SKR_X64_RUN_MEMORY_FAULT);

    if (compare || scan) {
        /* Both reads preflight before either A/D update; no dirty bits or data writes. */
        if (compare) skr_x64_mmu_apply_ad(&source.updates);
        skr_x64_mmu_apply_ad(&destination.updates);
        if (compare) copy_staged_data(&source, 0);
        copy_staged_data(&destination, 0);
        const uint64_t left = compare ? string_value(source.bytes, width) :
                                       registers[0] & (UINT64_MAX >> (64 - 8*width));
        const uint64_t right = string_value(destination.bytes, width);
        const uint64_t step = (result->machine.flags & direction_flag) ? UINT64_C(0) - width : width;
        if (compare) registers[6] += step;
        registers[7] += step;
        if (instruction->repeat) --registers[1];
        *again = instruction->repeat && registers[1] &&
                 ((instruction->repeat == 1) == (left == right));
        /* Preserve the incoming flags on an unfinished compare, including a
           later fault or work-quantum yield. Publish the terminating subtraction. */
        if (!*again) string_compare_flags(&result->machine, left, right, width);
        return SKR_X64_RUN_OK;
    }

    /* Commit one complete element before publishing the next restart state. */
    if (copy) {
        read_staged_data(&source);
        memcpy(destination.bytes, source.bytes, width);
    } else {
        for (unsigned byte = 0; byte < width; ++byte)
            destination.bytes[byte] = (uint8_t)(registers[0] >> (8u * byte));
    }
    write_staged_data(&destination);
    invalidate_all_blocks(cache, result);
    uint64_t step = (result->machine.flags & direction_flag) ? UINT64_C(0) - width : width;
    if (copy) registers[6] += step;
    registers[7] += step;
    if (instruction->repeat) --registers[1];
    *again = instruction->repeat && registers[1];
    return SKR_X64_RUN_OK;
}

static void multiply_qword(UsirMachine *machine, unsigned source_register, int signed_product) {
    const uint64_t a = machine->registers[0], b = machine->registers[source_register];
    const uint64_t al = (uint32_t)a, ah = a >> 32;
    const uint64_t bl = (uint32_t)b, bh = b >> 32;
    const uint64_t cross = ah * bl + ((al * bl) >> 32);
    uint64_t high = ah * bh + (cross >> 32) + ((al * bh + (uint32_t)cross) >> 32);
    /* Correct the unsigned high half only for a signed two's-complement product. */
    if (signed_product && (a >> 63)) high -= b;
    if (signed_product && (b >> 63)) high -= a;
    const uint64_t low = a * b;
    const uint64_t overflow_flags = (UINT64_C(1) << USIR_FLAG_CARRY) | (UINT64_C(1) << USIR_FLAG_OVERFLOW);
    machine->registers[0] = low;
    machine->registers[2] = high;
    machine->flags &= ~overflow_flags;
    const uint64_t narrow_high = signed_product ? UINT64_C(0) - (low >> 63) : 0;
    if (high != narrow_high) machine->flags |= overflow_flags;
    machine->defined_flags = (machine->defined_flags & (UINT64_C(1) << USIR_FLAG_DIRECTION)) |
                             overflow_flags;
}

static int divide_signed_dword(UsirMachine *machine, uint32_t divisor_bits) {
    uint64_t *registers = machine->registers;
    const uint64_t dividend_bits = ((uint64_t)(uint32_t)registers[2] << 32) |
                                   (uint32_t)registers[0];
    if (!divisor_bits) return 0;

    /* Divide magnitudes so even the minimum signed dividend is representable. */
    const int dividend_negative = dividend_bits >> 63;
    const int divisor_negative = divisor_bits >> 31;
    const uint64_t dividend = dividend_negative ? UINT64_C(0) - dividend_bits : dividend_bits;
    const uint32_t divisor = divisor_negative ? UINT32_C(0) - divisor_bits : divisor_bits;
    const uint64_t quotient = dividend / divisor;
    const int quotient_negative = dividend_negative != divisor_negative;
    if (quotient > (quotient_negative ? UINT64_C(0x80000000) : INT32_MAX)) return 0;

    const uint32_t remainder = (uint32_t)(dividend % divisor);
    registers[0] = (uint32_t)(quotient_negative ? UINT64_C(0) - quotient : quotient);
    registers[2] = dividend_negative ? UINT32_C(0) - remainder : remainder;
    machine->defined_flags &= UINT64_C(1) << USIR_FLAG_DIRECTION;
    return 1;
}

static int divide_unsigned_dword(UsirMachine *machine, unsigned divisor_register) {
    uint64_t *registers = machine->registers;
    const uint32_t divisor = (uint32_t)registers[divisor_register];
    const uint32_t high = (uint32_t)registers[2];
    /* High >= divisor catches both zero divisor and quotient overflow. */
    if (high >= divisor) return 0;
    const uint64_t dividend = ((uint64_t)high << 32) | (uint32_t)registers[0];
    registers[0] = (uint32_t)(dividend / divisor);
    registers[2] = (uint32_t)(dividend % divisor);
    machine->defined_flags &= UINT64_C(1) << USIR_FLAG_DIRECTION;
    return 1;
}

static int divide_unsigned_qword(UsirMachine *machine, unsigned divisor_register) {
    uint64_t *registers = machine->registers;
    const uint64_t divisor = registers[divisor_register];
    const uint64_t high = registers[2];
    const uint64_t low = registers[0];
    /* This also rejects a zero divisor without evaluating host division. */
    if (high >= divisor) return 0;

    uint64_t quotient;
    uint64_t remainder;
    if (!high) {
        quotient = low / divisor;
        remainder = low % divisor;
    } else {
        quotient = 0;
        remainder = high;
        for (unsigned bit = 64; bit; --bit) {
            /* Preserve the 65th remainder bit before the portable left shift. */
            const unsigned carry = (unsigned)(remainder >> 63);
            remainder = (remainder << 1) | ((low >> (bit - 1)) & 1u);
            quotient <<= 1;
            if (carry || remainder >= divisor) {
                remainder -= divisor;
                quotient |= 1;
            }
        }
    }

    registers[0] = quotient;
    registers[2] = remainder;
    machine->defined_flags &= UINT64_C(1) << USIR_FLAG_DIRECTION;
    return 1;
}

#define DEBUG_STATUS_FIXED UINT32_C(0xffff0ff0)
#define DEBUG_STATUS_WRITABLE UINT32_C(0x0000e00f)
#define DEBUG_CONTROL_FIXED UINT32_C(0x00000400)
#define DEBUG_CONTROL_INACTIVE UINT32_C(0xffff0300)
#define DEBUG_CONTROL_ACTIVE UINT32_C(0x000020ff)

static int debug_move(SkrX64DebugState *debug, unsigned index, int write, uint64_t *reg) {
    /* The current CR4 profile keeps DE=0: DR4 and DR5 alias DR6 and DR7. */
    if (index == 4 || index == 5) index += 2;
    if (index < 4) {
        if (write) debug->address[index] = *reg;
        else *reg = debug->address[index];
    } else if (index == 6) {
        if (write) {
            if (*reg >> 32) return 0;
            debug->status = (uint32_t)*reg & DEBUG_STATUS_WRITABLE;
        } else *reg = debug->status | DEBUG_STATUS_FIXED;
    } else {
        if (write) {
            /* Do not silently accept modes that need #DB delivery. */
            if (*reg >> 32 || (*reg & DEBUG_CONTROL_ACTIVE)) return 0;
            debug->control = (uint32_t)*reg & DEBUG_CONTROL_INACTIVE;
        } else *reg = debug->control | DEBUG_CONTROL_FIXED;
    }
    return 1;
}

static SkrX64RunStatus execute_system(const AddressSpace *space,
                                      const SkrX64SystemInstruction *instruction,
                                      SystemCpu *cpu, SkrBlockCache *cache,
                                      SkrX64RunResult *result) {
    SkrX64SystemOpcode opcode = instruction->opcode;
    const int near_jump = opcode == SKR_X64_SYSTEM_JUMP_NEAR_REGISTER ||
                          opcode == SKR_X64_SYSTEM_JUMP_NEAR_MEMORY;
    SkrX64InterruptState arch = interrupt_state(result, cpu);
    if (space->cpl == 3) {
        switch (opcode) {
        case SKR_X64_SYSTEM_READ_SEGMENT:
        case SKR_X64_SYSTEM_WRITE_DATA_SEGMENT:
        case SKR_X64_SYSTEM_READ_TR:
        case SKR_X64_SYSTEM_SGDT:
        case SKR_X64_SYSTEM_PUSH_REGISTER:
        case SKR_X64_SYSTEM_PUSH_MEMORY:
        case SKR_X64_SYSTEM_POP_MEMORY:
        case SKR_X64_SYSTEM_POP_REGISTER:
        case SKR_X64_SYSTEM_POP_FLAGS:
        case SKR_X64_SYSTEM_LEAVE:
        case SKR_X64_SYSTEM_PUSH_FLAGS:
        case SKR_X64_SYSTEM_MULTIPLY_SIGNED_QWORD:
        case SKR_X64_SYSTEM_MULTIPLY_UNSIGNED_QWORD:
        case SKR_X64_SYSTEM_DIVIDE_SIGNED_DWORD:
        case SKR_X64_SYSTEM_DIVIDE_SIGNED_DWORD_MEMORY:
        case SKR_X64_SYSTEM_DIVIDE_UNSIGNED_DWORD:
        case SKR_X64_SYSTEM_DIVIDE_UNSIGNED_QWORD:
        case SKR_X64_SYSTEM_PUSH_IMMEDIATE:
        case SKR_X64_SYSTEM_CALL_NEAR:
        case SKR_X64_SYSTEM_CALL_NEAR_REGISTER:
        case SKR_X64_SYSTEM_CALL_NEAR_MEMORY:
        case SKR_X64_SYSTEM_RETURN_NEAR:
        case SKR_X64_SYSTEM_JUMP_NEAR_REGISTER:
        case SKR_X64_SYSTEM_JUMP_NEAR_MEMORY:
        case SKR_X64_SYSTEM_MOVE_STRING:
        case SKR_X64_SYSTEM_STORE_STRING:
        case SKR_X64_SYSTEM_COMPARE_STRING:
        case SKR_X64_SYSTEM_SCAN_STRING:
        case SKR_X64_SYSTEM_SYSCALL:
        case SKR_X64_SYSTEM_CPUID:
        case SKR_X64_SYSTEM_RDTSC:
        case SKR_X64_SYSTEM_FNINIT:
        case SKR_X64_SYSTEM_FNCLEX:
        case SKR_X64_SYSTEM_FNSTSW_AX:
        case SKR_X64_SYSTEM_FNSTSW_MEMORY:
        case SKR_X64_SYSTEM_FNSTCW_MEMORY:
            break;
        case SKR_X64_SYSTEM_IRETQ:
        case SKR_X64_SYSTEM_WRITE_SS:
        case SKR_X64_SYSTEM_JUMP_FAR:
        case SKR_X64_SYSTEM_RETURN_FAR:
            result->ir_status = USIR_STATUS_UNSUPPORTED;
            return SKR_X64_RUN_UNSUPPORTED_GUEST;
        default:
            return SKR_X64_RUN_PRIVILEGE_FAULT;
        }
    }
    if (opcode == SKR_X64_SYSTEM_SYSCALL) {
        uint64_t *registers = result->machine.registers;
        result->syscall_status = skr_x64_syscall_enter(
            &cpu->syscall, arch.rip + instruction->length, arch.rflags,
            &arch, &registers[1], &registers[11]);
        if (result->syscall_status != SKR_X64_SYSCALL_OK)
            return SKR_X64_RUN_SYSCALL_FAULT;
        uint64_t defined = result->machine.defined_flags | usir_flags_from_rflags(cpu->syscall.fmask);
        import_rflags(&result->machine, arch.rflags, defined);
        invalidate_all_blocks(cache, result);
        ++result->syscall_entries;
    } else if (opcode == SKR_X64_SYSTEM_SYSRETQ) {
        const uint64_t *registers = result->machine.registers;
        result->syscall_status = skr_x64_syscall_return(
            &cpu->syscall, registers[1], registers[11], SKR_X64_SYSTEM_RFLAGS_MASK, &arch);
        if (result->syscall_status == SKR_X64_SYSCALL_OK && !cpu->idt.gdtr_loaded)
            result->syscall_status = SKR_X64_SYSCALL_INVALID_SELECTORS;
        if (result->syscall_status != SKR_X64_SYSCALL_OK)
            return SKR_X64_RUN_SYSCALL_FAULT;
        import_rflags(&result->machine, arch.rflags, SKR_X64_SYSTEM_DEFINED_FLAGS);
        invalidate_all_blocks(cache, result);
        ++result->syscall_returns;
    } else if (opcode == SKR_X64_SYSTEM_IRETQ) {
        uint64_t frame = arch.rsp;
        result->interrupt_status = skr_x64_interrupt_iretq(
            space->machine, space->paging, &cpu->idt, &arch, &result->interrupt);
        if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
            return SKR_X64_RUN_INTERRUPT_FAULT;
        if (arch.cs & 3u) {
            /* IRETQ to the outer ring clears unusable selectors without changing FS/GS bases. */
            for (unsigned segment = SKR_X64_SEG_ES; segment <= SKR_X64_SEG_GS; ++segment) {
                if (!(cpu->data_selectors[segment] >> 3) ||
                    (cpu->supervisor_data_segments & (1u << segment)))
                    cpu->data_selectors[segment] = 0;
            }
            cpu->supervisor_data_segments = 0;
        }
        if (cpu->idt.gdtr_loaded) {
            /* The descriptor accessed bit may alias code or a page-table entry. */
            invalidate_all_blocks(cache, result);
        }
        import_rflags(&result->machine, arch.rflags, SKR_X64_SYSTEM_DEFINED_FLAGS);
        if (cpu->page_fault_active && frame == cpu->page_fault_return_rsp) {
            cpu->page_fault_active = 0;
            cpu->page_fault_return_rsp = 0;
        }
        ++result->interrupt_returns;
    } else {
        if (opcode == SKR_X64_SYSTEM_RDMSR || opcode == SKR_X64_SYSTEM_WRMSR) {
            unsigned previous_nx = space->paging->nx_enabled;
            uint64_t *registers = result->machine.registers;
            if ((uint32_t)registers[1] == SKR_X64_MSR_TSC) {
                if (opcode == SKR_X64_SYSTEM_WRMSR) {
                    const uint64_t value = ((uint64_t)(uint32_t)registers[2] << 32) | (uint32_t)registers[0];
                    /* The retiring WRMSR is the first tick after the requested value. */
                    cpu->tsc_base = value - result->instructions;
                } else {
                    const uint64_t value = cpu->tsc_base + result->instructions;
                    registers[0] = (uint32_t)value;
                    registers[2] = value >> 32;
                }
                result->syscall_status = SKR_X64_SYSCALL_OK;
            } else {
                result->syscall_status = execute_msr(cpu, space,
                    opcode == SKR_X64_SYSTEM_WRMSR, registers);
            }
            if (result->syscall_status != SKR_X64_SYSCALL_OK)
                return SKR_X64_RUN_SYSCALL_FAULT;
            if (space->paging->nx_enabled != previous_nx) invalidate_all_blocks(cache, result);
        } else if (opcode == SKR_X64_SYSTEM_SWAPGS) {
            uint64_t previous_gs = cpu->segment_bases.gs;
            cpu->segment_bases.gs = cpu->segment_bases.kernel_gs;
            cpu->segment_bases.kernel_gs = previous_gs;
        } else if (opcode == SKR_X64_SYSTEM_CPUID) {
            uint64_t *registers = result->machine.registers;
            SkrX64CpuidResult identity = skr_x64_cpuid(
                space->paging_capabilities, (uint32_t)registers[0], (uint32_t)registers[1]);
            registers[0] = identity.eax;
            registers[3] = identity.ebx;
            registers[1] = identity.ecx;
            registers[2] = identity.edx;
        } else if (opcode == SKR_X64_SYSTEM_RDTSC) {
            const uint64_t value = cpu->tsc_base + result->instructions;
            result->machine.registers[0] = (uint32_t)value;
            result->machine.registers[2] = value >> 32;
        } else if (opcode == SKR_X64_SYSTEM_FNINIT) {
            cpu->x87 = (SkrX64X87Environment){.control = 0x037f, .tag = 0xffff, .initialized = 1};
        } else if (opcode == SKR_X64_SYSTEM_FNCLEX) {
            cpu->x87.status &= (uint16_t)~0x80ffu;
        } else if (opcode == SKR_X64_SYSTEM_FNSTSW_AX) {
            result->machine.registers[0] = (result->machine.registers[0] & ~UINT64_C(0xffff)) |
                                           cpu->x87.status;
        } else if (opcode == SKR_X64_SYSTEM_FNSTSW_MEMORY || opcode == SKR_X64_SYSTEM_FNSTCW_MEMORY) {
            uint64_t address = skr_x64_memory_address(&instruction->address, &result->machine);
            if (instruction->address32) address = (uint32_t)address;
            if (instruction->source_segment == SKR_X64_ADDRESS_FS) address += cpu->segment_bases.fs;
            else if (instruction->source_segment == SKR_X64_ADDRESS_GS) address += cpu->segment_bases.gs;
            DataStage stage = {0};
            AccessFault fault = {0};
            result->memory_address = address;
            result->memory_width = 2;
            if (!stage_data(space, address, 2, DATA_WRITE, &stage, &fault) || stage.is_mmio)
                return report_access_fault(result, &fault, 2, SKR_X64_RUN_MEMORY_FAULT);
            const uint16_t word = opcode == SKR_X64_SYSTEM_FNSTSW_MEMORY ? cpu->x87.status : cpu->x87.control;
            stage.bytes[0] = (uint8_t)word;
            stage.bytes[1] = (uint8_t)(word >> 8);
            write_staged_data(&stage);
            invalidate_all_blocks(cache, result);
        } else if (opcode == SKR_X64_SYSTEM_PORT_IN || opcode == SKR_X64_SYSTEM_PORT_OUT) {
            uint64_t *registers = result->machine.registers;
            const unsigned write = opcode == SKR_X64_SYSTEM_PORT_OUT;
            const unsigned width = instruction->width;
            const uint64_t mask = UINT32_MAX >> (32u - width * 8u);
            const uint16_t port = (uint16_t)(instruction->port_from_dx
                ? registers[2] : instruction->immediate);
            uint32_t value = write ? (uint32_t)(registers[0] & mask) : 0;
            result->port_io_port = port;
            result->port_io_width = instruction->width;
            result->port_io_status = space->system->port_io
                ? space->system->port_io(space->system->port_io_context, port, width, write, &value)
                : SKR_MACHINE_UNMAPPED;
            if (result->port_io_status != SKR_MACHINE_OK) return SKR_X64_RUN_PORT_IO_FAULT;
            if (!write) {
                const uint64_t retained = width == 4 ? 0 : registers[0] & ~mask;
                registers[0] = retained | (value & mask);
            }
            ++result->port_io_accesses;
        } else if (opcode == SKR_X64_SYSTEM_INVLPG) {
            uint64_t address = skr_x64_memory_address(&instruction->address, &result->machine);
            /* The operand identifies an address. Page walks are already uncached. */
            if (canonical_span(address, 1)) invalidate_all_blocks(cache, result);
        } else if (opcode == SKR_X64_SYSTEM_LIDT || opcode == SKR_X64_SYSTEM_LGDT) {
            uint64_t base = 0;
            uint16_t limit = 0;
            SkrX64RunStatus status = load_table_register(space, &instruction->address,
                                                          &base, &limit, result);
            if (status != SKR_X64_RUN_OK) return status;
            if (opcode == SKR_X64_SYSTEM_LGDT) {
                cpu->idt.gdtr_base = base;
                cpu->idt.gdtr_limit = limit;
                cpu->idt.gdtr_loaded = 1;
            } else {
                cpu->idt.idtr_base = base;
                cpu->idt.limit = limit;
            }
        } else if (opcode == SKR_X64_SYSTEM_SGDT) {
            SkrX64RunStatus status = store_gdtr(space, &instruction->address, cpu, cache, result);
            if (status != SKR_X64_RUN_OK) return status;
        } else if (opcode == SKR_X64_SYSTEM_RETURN_FAR) {
            result->interrupt_status = skr_x64_interrupt_retfq(
                space->machine, space->paging, &cpu->idt, &arch, &result->interrupt);
            if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
                return report_descriptor_fault(result);
            invalidate_all_blocks(cache, result);
        } else if (opcode == SKR_X64_SYSTEM_PUSH_MEMORY || opcode == SKR_X64_SYSTEM_POP_MEMORY) {
            SkrX64RunStatus status = execute_memory_stack(space, instruction, cpu, &arch, cache, result);
            if (status != SKR_X64_RUN_OK) return status;
        } else if (opcode == SKR_X64_SYSTEM_PUSH_REGISTER || opcode == SKR_X64_SYSTEM_POP_REGISTER ||
                   opcode == SKR_X64_SYSTEM_PUSH_IMMEDIATE || opcode == SKR_X64_SYSTEM_PUSH_FLAGS ||
                   is_near_call(opcode) || opcode == SKR_X64_SYSTEM_RETURN_NEAR ||
                   opcode == SKR_X64_SYSTEM_POP_FLAGS || opcode == SKR_X64_SYSTEM_LEAVE) {
            SkrX64RunStatus status = execute_near_stack(space, instruction, &arch, cache, result);
            if (status != SKR_X64_RUN_OK) return status;
        } else if (opcode == SKR_X64_SYSTEM_MULTIPLY_SIGNED_QWORD ||
                   opcode == SKR_X64_SYSTEM_MULTIPLY_UNSIGNED_QWORD) {
            multiply_qword(&result->machine, instruction->register_index,
                           opcode == SKR_X64_SYSTEM_MULTIPLY_SIGNED_QWORD);
        } else if (opcode == SKR_X64_SYSTEM_DIVIDE_SIGNED_DWORD ||
                   opcode == SKR_X64_SYSTEM_DIVIDE_SIGNED_DWORD_MEMORY) {
            uint32_t divisor;
            if (opcode == SKR_X64_SYSTEM_DIVIDE_SIGNED_DWORD_MEMORY) {
                const uint64_t address = skr_x64_memory_address(&instruction->address, &result->machine);
                DataStage stage = {0};
                AccessFault fault = {0};
                result->memory_address = address;
                result->memory_width = 4;
                if (!stage_data(space, address, 4, DATA_READ, &stage, &fault) || stage.is_mmio)
                    return report_access_fault(result, &fault, 4, SKR_X64_RUN_MEMORY_FAULT);
                /* A checked read precedes the arithmetic (including a divide error). */
                read_staged_data(&stage);
                divisor = 0;
                for (unsigned byte = 0; byte < 4; ++byte)
                    divisor |= (uint32_t)stage.bytes[byte] << (8u * byte);
            } else {
                divisor = (uint32_t)result->machine.registers[instruction->register_index];
            }
            if (!divide_signed_dword(&result->machine, divisor))
                return deliver_divide_error(space, cpu, cache, result);
        } else if (opcode == SKR_X64_SYSTEM_DIVIDE_UNSIGNED_DWORD) {
            if (!divide_unsigned_dword(&result->machine, instruction->register_index))
                return deliver_divide_error(space, cpu, cache, result);
        } else if (opcode == SKR_X64_SYSTEM_DIVIDE_UNSIGNED_QWORD) {
            if (!divide_unsigned_qword(&result->machine, instruction->register_index))
                return deliver_divide_error(space, cpu, cache, result);
        } else if (near_jump) {
            uint64_t target;
            DataStage pointer = {0};
            if (opcode == SKR_X64_SYSTEM_JUMP_NEAR_MEMORY) {
                const SkrX64RunStatus status = read_near_pointer(space, &instruction->address, &pointer,
                                                                &target, result);
                if (status != SKR_X64_RUN_OK) return status;
            } else {
                target = result->machine.registers[instruction->register_index];
            }
            if (!canonical_span(target, 1)) return bad_control_target(result, target);
            skr_x64_mmu_apply_ad(&pointer.updates);
            arch.rip = target;
        } else if (is_string_opcode(opcode)) {
            int again;
            SkrX64RunStatus status = execute_string_element(space, instruction, cpu, cache, result, &again);
            if (status != SKR_X64_RUN_OK) return status;
            result->ir_status = USIR_STATUS_OK;
            if (again) return SKR_X64_RUN_OK;
        } else if (opcode == SKR_X64_SYSTEM_WRITE_SS || opcode == SKR_X64_SYSTEM_JUMP_FAR) {
            SkrX64RunStatus status = load_segment(space, instruction, cpu, &arch, cache, result);
            if (status != SKR_X64_RUN_OK) return status;
        } else if (opcode == SKR_X64_SYSTEM_WRITE_DATA_SEGMENT) {
            const uint16_t selector = (uint16_t)result->machine.registers[instruction->register_index];
            const SkrX64SegmentRegister segment = instruction->segment_register;
            SkrX64DataDescriptor descriptor;
            result->interrupt_status = skr_x64_interrupt_load_data_segment(
                space->machine, space->paging, &cpu->idt, selector, &descriptor, &result->interrupt);
            if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
                return report_descriptor_fault(result);
            cpu->data_selectors[segment] = selector;
            cpu->supervisor_data_segments &= ~(1u << segment);
            cpu->supervisor_data_segments |= descriptor.supervisor_only << segment;
            if (segment == SKR_X64_SEG_FS) cpu->segment_bases.fs = descriptor.base;
            if (segment == SKR_X64_SEG_GS) cpu->segment_bases.gs = descriptor.base;
            /* A descriptor's Accessed bit may alias code or a page-table entry. */
            if (selector >> 3) invalidate_all_blocks(cache, result);
        } else if (opcode == SKR_X64_SYSTEM_LOAD_LDTR) {
            const uint16_t selector = (uint16_t)result->machine.registers[instruction->register_index];
            /* This profile never loads an LDT. A null GDT selector keeps it invalid
             * and must not read the descriptor table. Non-null loads are unsupported. */
            if (selector & ~3u) {
                result->ir_status = USIR_STATUS_UNSUPPORTED;
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            }
        } else if (opcode == SKR_X64_SYSTEM_LOAD_TR) {
            uint16_t selector = (uint16_t)result->machine.registers[instruction->register_index];
            SkrX64TaskRegister tr;
            result->interrupt_status = skr_x64_interrupt_load_tr(
                space->machine, space->paging, &cpu->idt, selector, &tr, &result->interrupt);
            if (result->interrupt_status != SKR_X64_INTERRUPT_OK)
                return report_descriptor_fault(result);
            cpu->idt.tr = tr;
            /* The descriptor's Busy bit may alias executable RAM or a page-table entry. */
            invalidate_all_blocks(cache, result);
        } else if (opcode == SKR_X64_SYSTEM_READ_TR) {
            uint64_t *destination = &result->machine.registers[instruction->register_index];
            uint64_t upper = instruction->operand16 ? *destination & ~UINT64_C(0xffff) : 0;
            *destination = upper | cpu->idt.tr.selector;
            if (instruction->register_index == 4) arch.rsp = *destination;
        } else if (opcode == SKR_X64_SYSTEM_READ_SEGMENT) {
            const SkrX64SegmentRegister segment = instruction->segment_register;
            const uint16_t selector = segment == SKR_X64_SEG_CS ? arch.cs
                                     : segment == SKR_X64_SEG_SS ? arch.ss
                                                               : cpu->data_selectors[segment];
            uint64_t *destination = &result->machine.registers[instruction->register_index];
            uint64_t upper = instruction->operand16 ? *destination & ~UINT64_C(0xffff) : 0;
            *destination = upper | selector;
            if (instruction->register_index == 4) arch.rsp = *destination;
        } else if (opcode == SKR_X64_SYSTEM_READ_DR || opcode == SKR_X64_SYSTEM_WRITE_DR) {
            uint64_t *reg = &result->machine.registers[instruction->register_index];
            if (!debug_move(&cpu->debug, instruction->debug_register,
                            opcode == SKR_X64_SYSTEM_WRITE_DR, reg)) {
                result->ir_status = USIR_STATUS_UNSUPPORTED;
                return SKR_X64_RUN_UNSUPPORTED_GUEST;
            }
            if (opcode == SKR_X64_SYSTEM_READ_DR && instruction->register_index == 4)
                arch.rsp = *reg;
        } else if (opcode == SKR_X64_SYSTEM_READ_CR0 ||
                   opcode == SKR_X64_SYSTEM_READ_CR2 || opcode == SKR_X64_SYSTEM_READ_CR3 ||
                   opcode == SKR_X64_SYSTEM_READ_CR4) {
            uint64_t value = space->paging->cr3;
            if (opcode == SKR_X64_SYSTEM_READ_CR0) value = skr_x64_mmu_read_cr0(space->paging);
            else if (opcode == SKR_X64_SYSTEM_READ_CR2) value = cpu->cr2;
            else if (opcode == SKR_X64_SYSTEM_READ_CR4) value = skr_x64_mmu_read_cr4(space->paging);
            result->machine.registers[instruction->register_index] = value;
            if (instruction->register_index == 4) arch.rsp = value;
            result->machine.defined_flags &= UINT64_C(1) << USIR_FLAG_DIRECTION;
        } else if (opcode == SKR_X64_SYSTEM_WRITE_CR0 || opcode == SKR_X64_SYSTEM_WRITE_CR3 ||
                   opcode == SKR_X64_SYSTEM_WRITE_CR4) {
            uint64_t value = result->machine.registers[instruction->register_index];
            if (opcode == SKR_X64_SYSTEM_WRITE_CR0)
                result->mmu_status = skr_x64_mmu_load_cr0(space->active_paging, value);
            else if (opcode == SKR_X64_SYSTEM_WRITE_CR3)
                result->mmu_status = skr_x64_mmu_load_cr3(space->active_paging, value);
            else
                result->mmu_status = skr_x64_mmu_load_cr4(space->active_paging, value);
            if (result->mmu_status != SKR_X64_MMU_OK)
                return SKR_X64_RUN_EXECUTION_FAILED;
            result->machine.defined_flags &= UINT64_C(1) << USIR_FLAG_DIRECTION;
            invalidate_all_blocks(cache, result);
            if (opcode == SKR_X64_SYSTEM_WRITE_CR3) ++result->cr3_writes;
        }
        if (opcode != SKR_X64_SYSTEM_JUMP_FAR && opcode != SKR_X64_SYSTEM_RETURN_FAR &&
            !is_near_call(opcode) && opcode != SKR_X64_SYSTEM_RETURN_NEAR && !near_jump)
            arch.rip += instruction->length;
        arch.rflags &= ~SKR_X64_INTERRUPT_RFLAGS_RF;
        if (opcode == SKR_X64_SYSTEM_STI)
            arch.rflags |= SKR_X64_INTERRUPT_RFLAGS_IF;
        else if (opcode == SKR_X64_SYSTEM_CLI)
            arch.rflags &= ~SKR_X64_INTERRUPT_RFLAGS_IF;
    }

    unsigned shadow = !cpu->shadow && (opcode == SKR_X64_SYSTEM_WRITE_SS ||
                       (opcode == SKR_X64_SYSTEM_STI && !cpu->interrupt_enabled));
    publish_interrupt_state(&arch, result, cpu);
    cpu->shadow = shadow;
    cpu->halted = opcode == SKR_X64_SYSTEM_HLT;
    result->ir_status = USIR_STATUS_OK;
    ++result->instructions;
    return SKR_X64_RUN_OK;
}

static SkrX64RunStatus run_code(const uint8_t *code, size_t code_size,
                                uint64_t code_start, uint64_t entry,
                                size_t instruction_budget, SkrX64RunMode mode,
                                const AddressSpace *mapping,
                                const uint64_t initial_registers[16],
                                SkrX64RunResult *result) {
    if (!result) return SKR_X64_RUN_INVALID_ARGUMENT;
    AddressSpace active_space = *mapping;
    const AddressSpace *space = &active_space;
    *result = (SkrX64RunResult){.guest_pc = entry};
    if ((!code && !space->paging) || !canonical_span(code_start, code_size) ||
        !instruction_budget)
        return SKR_X64_RUN_INVALID_ARGUMENT;
#ifdef SKR_X64_REFERENCE_ONLY
    if (mode != SKR_X64_RUN_REFERENCE) return SKR_X64_RUN_INVALID_ARGUMENT;
#else
    if (mode != SKR_X64_RUN_REFERENCE && mode != SKR_X64_RUN_NATIVE)
        return SKR_X64_RUN_INVALID_ARGUMENT;
    if (mode == SKR_X64_RUN_NATIVE) {
        const SkrNativeCodeCapability capability =
            skr_native_code_capability();
#ifdef SKR_X64_NATIVE_BORROWED
        if (capability !=
            SKR_NATIVE_CODE_CAPABILITY_BARE_METAL_AARCH64_IN_PLACE) {
#else
        if (capability == SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
#endif
            result->native_status = SKR_NATIVE_CODE_UNAVAILABLE;
            return SKR_X64_RUN_NATIVE_UNAVAILABLE;
        }
    }
#endif

    UsirProgram program;
#ifdef SKR_X64_REFERENCE_BORROWED
    UsirInstruction reference_instructions[SKR_X64_REFERENCE_INSTRUCTION_CAPACITY];
    UsirType reference_types[SKR_X64_REFERENCE_VALUE_CAPACITY];
    uint64_t reference_values[SKR_X64_REFERENCE_VALUE_CAPACITY + 1];
    if (usir_program_init_borrowed(&program, reference_instructions,
            SKR_X64_REFERENCE_INSTRUCTION_CAPACITY, reference_types,
            SKR_X64_REFERENCE_VALUE_CAPACITY) != USIR_STATUS_OK)
        return SKR_X64_RUN_OUT_OF_MEMORY;
#else
    usir_program_init(&program);
#endif
    SkrBlockCache cache = SKR_BLOCK_CACHE_INITIALIZER;
#ifdef SKR_X64_NATIVE_FIXED_CACHE
    SkrX64FixedCacheEntry *borrowed = borrowed_slots;
    int borrowed_lease = 0, session_call = 0;
#endif
#if defined(SKR_X64_REFERENCE_ONLY) || defined(SKR_X64_NATIVE_BORROWED)
    const int cache_ready = 0;
#else
    /* A one-instruction reference system call cannot reuse this call-local
     * cache. Keep the native and multi-instruction paths unchanged. */
    const int single_reference_step = space->system &&
        mode == SKR_X64_RUN_REFERENCE && instruction_budget == 1;
    const int cache_ready = !single_reference_step &&
        skr_block_cache_init(&cache, X64_CACHE_ENTRIES,
                             X64_CACHE_BYTES) == SKR_BLOCK_CACHE_OK;
#endif
    SkrNativeCodeStatus cache_cleanup = SKR_NATIVE_CODE_OK;
#ifndef SKR_X64_REFERENCE_ONLY
    uint8_t *scratch = NULL;
#endif
    SkrX64RunStatus status = SKR_X64_RUN_OK;
#ifndef SKR_X64_REFERENCE_ONLY
    if (mode == SKR_X64_RUN_NATIVE) {
#ifdef SKR_X64_NATIVE_BORROWED
#ifdef SKR_X64_NATIVE_FIXED_CACHE
        if (space->fixed_session) {
            if (__atomic_load_n(&borrowed_owner, __ATOMIC_ACQUIRE) != space->fixed_session ||
                !skr_x64_fixed_cache_acquire(&space->fixed_session->call)) {
                result->native_status = SKR_NATIVE_CODE_PROTECTION_FAILED;
                status = SKR_X64_RUN_EXECUTION_FAILED;
                goto done;
            }
            session_call = 1;
            if (__atomic_load_n(&borrowed_owner, __ATOMIC_ACQUIRE) != space->fixed_session) {
                result->native_status = SKR_NATIVE_CODE_PROTECTION_FAILED;
                status = SKR_X64_RUN_EXECUTION_FAILED;
                goto done;
            }
        } else {
            if (!skr_x64_fixed_cache_acquire(&borrowed_arena_busy)) {
                result->native_status = SKR_NATIVE_CODE_PROTECTION_FAILED;
                status = SKR_X64_RUN_EXECUTION_FAILED;
                goto done;
            }
            borrowed_lease = 1;
            memset(borrowed_slots, 0, sizeof borrowed_slots);
        }
#endif
        const uintptr_t arena =
            (uintptr_t)(SKR_NATIVE_CODE_BARE_METAL_BASE);
        if (!arena ||
            (arena & (SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT - 1u)) != 0 ||
#ifdef SKR_X64_NATIVE_FIXED_CACHE
            arena > UINTPTR_MAX - (size_t)(SKR_NATIVE_CODE_BARE_METAL_BYTES) ||
            (space->fixed_session && arena != space->fixed_session->arena)) {
#else
            arena > UINTPTR_MAX - X64_CODE_CAPACITY) {
#endif
            result->native_status = SKR_NATIVE_CODE_PROTECTION_FAILED;
            status = SKR_X64_RUN_EXECUTION_FAILED;
            goto done;
        }
        scratch = (uint8_t *)arena;
#ifdef SKR_X64_NATIVE_PROFILE
        result->native_profile.available = 1;
#endif
#else
        scratch = malloc(X64_CODE_CAPACITY);
        if (!scratch || !cache_ready) {
            status = SKR_X64_RUN_OUT_OF_MEMORY;
            goto done;
        }
#endif
    }
#endif

    if (initial_registers)
        memcpy(result->machine.registers, initial_registers,
               16 * sizeof result->machine.registers[0]);
    result->machine.defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS;
    SystemCpu cpu = {.last_divide_error_retirement = SIZE_MAX};
    if (space->state) {
        import_rflags(&result->machine, space->state->rflags, space->state->defined_flags);
        cpu.idt = space->system->idt;
        cpu.syscall = space->state->syscall;
        cpu.debug = space->state->debug;
        cpu.tsc_base = space->state->tsc;
        cpu.x87 = space->state->x87.initialized ? space->state->x87 :
            (SkrX64X87Environment){.control = 0x037f, .tag = 0xffff, .initialized = 1};
        cpu.segment_bases = space->state->segment_bases;
        cpu.data_selectors[SKR_X64_SEG_ES] = space->state->es;
        cpu.data_selectors[SKR_X64_SEG_DS] = space->state->ds;
        cpu.data_selectors[SKR_X64_SEG_FS] = space->state->fs;
        cpu.data_selectors[SKR_X64_SEG_GS] = space->state->gs;
        cpu.supervisor_data_segments = space->state->supervisor_data_segments;
        if (space->state->idtr_loaded) {
            cpu.idt.idtr_base = space->state->idtr_base;
            cpu.idt.limit = space->state->idtr_limit;
        }
        if (space->state->gdtr_loaded) {
            cpu.idt.gdtr_base = space->state->gdtr_base;
            cpu.idt.gdtr_limit = space->state->gdtr_limit;
            cpu.idt.gdtr_loaded = 1;
        }
        if (space->state->segments_loaded) {
            cpu.idt.cs = space->state->cs;
            cpu.idt.ss = space->state->ss;
        }
        if (space->state->tr.selector) cpu.idt.tr = space->state->tr;
        cpu.cr2 = space->state->cr2;
        cpu.page_fault_return_rsp = space->state->page_fault_return_rsp;
        cpu.page_fault_active = space->state->page_fault_active;
        cpu.interrupt_enabled =
            (space->state->rflags & SKR_X64_INTERRUPT_RFLAGS_IF) != 0;
        cpu.resume_flag = (space->state->rflags & SKR_X64_INTERRUPT_RFLAGS_RF) != 0;
        cpu.id_flag = (space->state->rflags & SKR_X64_SYSTEM_RFLAGS_ID) != 0;
        cpu.shadow = space->state->interrupt_shadow;
        cpu.halted = space->state->halted;
    }
    size_t pending_string_steps = 0;
#ifdef SKR_LINUX_DIRECT_PROGRESS
    size_t progress_loops = 0;
    SkrX64ProgressSchedule progress_schedule = {0};
#endif
    while (result->instructions < instruction_budget) {
#ifdef SKR_LINUX_DIRECT_PROGRESS
        ++progress_loops;
        if (space->system && space->system->progress_observer &&
            skr_x64_progress_due(
                &progress_schedule, result->instructions, progress_loops,
                space->system->progress_instruction_interval,
                space->system->progress_loop_interval))
            space->system->progress_observer(
                space->system->progress_context, result, progress_loops);
#endif
        if (cache_cleanup != SKR_NATIVE_CODE_OK) {
            status = SKR_X64_RUN_EXECUTION_FAILED;
            goto finish;
        }
        if (space->system) {
            status = poll_interrupt(space, &cpu, &cache, result);
            if (status != SKR_X64_RUN_OK) goto finish;
            if (cpu.halted) {
                status = SKR_X64_RUN_HALTED;
                goto finish;
            }
            active_space.cpl = cpu.idt.cs & 3u;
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
                goto memory_fault;
            }
            fetch_short = copied < available;
            available = copied;
            guest_bytes = fetched;
        } else {
            guest_bytes = code + offset;
        }
        /* Paged hits are matched against a fresh executable view, including aliases. */
        SkrBlockCacheKey key = {SKR_GUEST_ARCH_AMD64, 64, pc, guest_bytes, available};
        SkrBlockCacheView view = {0};
        int found = 0;
        SkrX64LiftResult lift;
        SkrX64SystemInstruction system_instruction = space->system
            ? skr_x64_decode_system(guest_bytes, available, pc)
            : (SkrX64SystemInstruction){0};
        if (fetch_short && system_instruction.incomplete) {
            result->stop_opcode = guest_bytes[0];
            status = report_access_fault(result, &fetch_fault, 1, SKR_X64_RUN_INVALID_PC);
            goto memory_fault;
        }
        int system_opcode = system_instruction.opcode != SKR_X64_SYSTEM_NONE;
        size_t remaining = instruction_budget - result->instructions;
        size_t limit = remaining < SKR_X64_MAX_BLOCK_INSTRUCTIONS
                           ? remaining : SKR_X64_MAX_BLOCK_INSTRUCTIONS;
        if (cpu.shadow) limit = 1;
        if (!system_opcode && cache_ready &&
            skr_block_cache_lookup_prefix(&cache, &key, &view, &found) !=
                SKR_BLOCK_CACHE_OK) {
            status = SKR_X64_RUN_TRANSLATION_FAILED;
            goto finish;
        }
        if (found) {
            if (view.payload_size != sizeof lift || !view.resource) {
                status = SKR_X64_RUN_TRANSLATION_FAILED;
                goto finish;
            }
            memcpy(&lift, view.payload, sizeof lift);
            if (lift.instruction_count > limit) found = 0;
        }
#ifdef SKR_X64_NATIVE_FIXED_CACHE
        SkrX64FixedCacheEntry *be = &borrowed[skr_x64_fixed_cache_index(pc)];
        int borrowed_hit = mode == SKR_X64_RUN_NATIVE && !system_opcode &&
            skr_x64_fixed_cache_match(be, pc, guest_bytes, available, limit,
                                      space->system != NULL);
        if (borrowed_hit) lift = be->lift;
#endif
        if (system_opcode) {
            lift = (SkrX64LiftResult){
                .bytes_consumed = system_instruction.length,
                .instruction_count = 1
            };
        } else if (!found
#ifdef SKR_X64_NATIVE_FIXED_CACHE
                   && !borrowed_hit
#endif
        ) {
#ifdef SKR_X64_NATIVE_PROFILE_TIMED
            uint64_t lift_start=skr_stage_now();
#endif
            result->ir_status = space->system
                ? skr_x64_lift_system_block(key.source, key.source_size, pc, limit, &program, &lift)
                : skr_x64_lift_block_limit(key.source, key.source_size, pc, limit, &program, &lift);
#ifdef SKR_X64_NATIVE_PROFILE_TIMED
            if(mode==SKR_X64_RUN_NATIVE)skr_stage_record(&result->native_profile.stages,SKR_STAGE_LIFT,lift_start,skr_stage_now());
#endif
            if (result->ir_status != USIR_STATUS_OK) {
                result->stop_opcode = lift.stop_opcode;
                if (fetch_short && lift.needs_more) {
                    status = report_access_fault(result, &fetch_fault, 1, SKR_X64_RUN_INVALID_PC);
                    goto memory_fault;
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
                goto memory_fault;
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
        if (system_opcode) {
            result->stop_opcode = guest_bytes[0];
            status = execute_system(space, &system_instruction, &cpu, &cache, result);
            if (status != SKR_X64_RUN_OK) goto memory_fault;
            result->stop_opcode = 0;
            /* Long REP instructions yield with their restart state even if none retired. */
            if (is_string_opcode(system_instruction.opcode) &&
                result->guest_pc == pc && ++pending_string_steps == X64_STRING_ITERATION_QUANTUM) {
                status = SKR_X64_RUN_BUDGET_EXHAUSTED;
                goto finish;
            }
            continue;
        }

        UsirMachine next = result->machine;
        DataStage stage = {0};
        const SkrX64MemoryAccess *access = &lift.memory_access;
        if (access->width) {
            if (lift.instruction_count != 1 ||
                lift.end != SKR_X64_LIFT_MEMORY_INSTRUCTION ||
                (access->width != 1 && access->width != 2 && access->width != 4 && access->width != 8) ||
                access->data_register >= 16 || access->segment > SKR_X64_ADDRESS_GS ||
                (access->register_shift && (access->width != 1 || access->register_shift != 8)) ||
                (access->is_read_only_alu && access->is_store) ||
                (access->load_sign_extend && !access->load_register_width) ||
                (access->load_register_width &&
                 (access->is_store || access->is_read_only_alu || access->register_shift ||
                  access->load_register_width <= access->width ||
                  (access->load_register_width != 2 && access->load_register_width != 4 &&
                   access->load_register_width != 8))) ||
                (access->is_read_modify_write && !access->is_store) ||
                (access->is_bit_string && (access->width == 1 ||
                                           (!access->is_read_modify_write && !access->is_read_only_alu) ||
                                           access->segment != SKR_X64_ADDRESS_FLAT))) {
                status = SKR_X64_RUN_TRANSLATION_FAILED;
                goto finish;
            }
            uint64_t effective = skr_x64_memory_address(access, &result->machine);
            uint64_t address = effective;
            if (access->segment == SKR_X64_ADDRESS_FS)
                address += cpu.segment_bases.fs;
            else if (access->segment == SKR_X64_ADDRESS_GS)
                address += cpu.segment_bases.gs;
            result->memory_address = address;
            result->memory_width = access->width;
            AccessFault data_fault = {0};
            DataAccess kind = access->is_read_modify_write ? DATA_READ_MODIFY_WRITE
                              : access->is_store ? DATA_WRITE : DATA_READ;
            if (!stage_data(space, address, access->width, kind, &stage, &data_fault) ||
                (stage.is_mmio && (access->is_read_only_alu || access->is_ram_only))) {
                result->stop_opcode = lift.stop_opcode;
                status = report_access_fault(result, &data_fault, access->width,
                                             SKR_X64_RUN_MEMORY_FAULT);
                goto memory_fault;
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
                invalidate_all_blocks(&cache, result);
                next.exited = 1;
                next.exception = 0;
                next.next_pc = lift.fallthrough_pc;
                result->machine = next;
                result->guest_pc = next.next_pc;
                result->ir_status = USIR_STATUS_OK;
                ++result->instructions;
                ++result->mmio_accesses;
                cpu.shadow = 0;
                cpu.resume_flag = 0;
                continue;
            }
            if (kind == DATA_READ) read_staged_data(&stage);
            else if (kind == DATA_READ_MODIFY_WRITE) copy_staged_data(&stage, 1);
            next.memory = stage.bytes;
            /* Segmented and bit-string operands use a zero-based checked buffer. */
            next.memory_base = access->segment == SKR_X64_ADDRESS_FLAT && !access->is_bit_string
                                   ? effective : 0;
            next.memory_size = access->width;
        }
#ifndef SKR_X64_REFERENCE_ONLY
#ifndef SKR_X64_NATIVE_BORROWED
        const int cacheable = cache_ready && lift.end != SKR_X64_LIFT_UNSUPPORTED &&
            (lift.end != SKR_X64_LIFT_INSTRUCTION_LIMIT ||
             limit == SKR_X64_MAX_BLOCK_INSTRUCTIONS);
#endif
        if (mode == SKR_X64_RUN_NATIVE) {
            SkrNativeCodeResult execution;
#ifdef SKR_X64_NATIVE_BORROWED
            if (found) {
                status = SKR_X64_RUN_TRANSLATION_FAILED;
                goto finish;
            }
            SkrAarch64EmitResult emission;
#ifdef SKR_X64_NATIVE_FIXED_CACHE
            uint8_t *slot = scratch + (size_t)(be - borrowed) * X64_CODE_CAPACITY;
            if (!borrowed_hit) {
#ifdef SKR_X64_NATIVE_PROFILE
                ++result->native_profile.miss_attempts;
                if (be->code_size) ++result->native_profile.replaced_slots;
#endif
                be->code_size = 0;
#ifdef SKR_X64_NATIVE_PROFILE_TIMED
                uint64_t emit_start=skr_stage_now();
                const int emit_ok=skr_aarch64_emit_machine(&program,slot,X64_CODE_CAPACITY,&emission)==SKR_AARCH64_EMIT_OK;
                skr_stage_record(&result->native_profile.stages,SKR_STAGE_EMIT,emit_start,skr_stage_now());
                if (!emit_ok) {
#else
                if (skr_aarch64_emit_machine(&program, slot, X64_CODE_CAPACITY,
                                             &emission) != SKR_AARCH64_EMIT_OK) {
#endif
                    status = SKR_X64_RUN_TRANSLATION_FAILED;
                    goto finish;
                }
#ifdef SKR_X64_NATIVE_PROFILE
                ++result->native_profile.emitted_blocks;
                result->native_profile.emitted_bytes += emission.code_size;
#endif
                const uint64_t pe = skr_native_code_fixed_pe();
                result->native_status = skr_native_code_execute_machine(
                    slot, emission.code_size, &next, &execution);
                if (result->native_status == SKR_NATIVE_CODE_OK &&
                    execution.executed && pe == skr_native_code_fixed_pe()) {
                    skr_x64_fixed_cache_publish(be, pc, guest_bytes, available,
                        limit, space->system != NULL, &lift, emission.code_size);
                    be->published_pe = pe;
                }
            } else {
#ifdef SKR_X64_NATIVE_PROFILE
                ++result->native_profile.hit_attempts;
#endif
                result->native_status = skr_native_code_execute_fixed_hit(
                    slot, be->code_size, be->published_pe, &next, &execution);
                if (result->native_status == SKR_NATIVE_CODE_OK)
                    ++result->cache_hits;
            }
#ifdef SKR_X64_NATIVE_PROFILE
            result->native_profile.full_syncs += execution.full_syncs;
            result->native_profile.short_syncs += execution.short_syncs;
#ifdef SKR_X64_NATIVE_PROFILE_TIMED
            skr_stage_merge(&result->native_profile.stages,&execution.stages);
#endif
#endif
#else
            if (skr_aarch64_emit_machine(&program, scratch,
                                         X64_CODE_CAPACITY, &emission) !=
                    SKR_AARCH64_EMIT_OK) {
                status = SKR_X64_RUN_TRANSLATION_FAILED;
                goto finish;
            }
            result->native_status = skr_native_code_execute_machine(
                scratch, emission.code_size, &next, &execution);
#endif
#else
            if (found) {
                result->native_status = skr_native_code_execute_prepared_machine(
                    view.resource, &next, &execution);
            } else {
                result->ir_status = skr_usir_fold_constants(&program, NULL);
                if (result->ir_status == USIR_STATUS_OK)
                    result->ir_status = skr_usir_eliminate_dead_values(&program, NULL);
                SkrAarch64EmitResult emission;
                if (result->ir_status != USIR_STATUS_OK ||
                    skr_aarch64_emit_machine(&program, scratch,
                                             X64_CODE_CAPACITY, &emission) !=
                        SKR_AARCH64_EMIT_OK) {
                    status = SKR_X64_RUN_TRANSLATION_FAILED;
                    goto finish;
                }
                if (cacheable) {
                    result->native_status = execute_cacheable_native(
                        &cache, &key, &lift, scratch, emission.code_size, &next, &execution,
                        &cache_cleanup);
                } else {
                    result->native_status = skr_native_code_execute_machine(
                        scratch, emission.code_size, &next, &execution);
                }
                if (result->native_status == SKR_NATIVE_CODE_ALLOCATION_FAILED &&
                    !execution.executed && (cacheable || skr_block_cache_entry_count(&cache))) {
                    invalidate_all_blocks(&cache, result);
                    if (cache_cleanup == SKR_NATIVE_CODE_OK)
                        result->native_status = skr_native_code_execute_machine(
                            scratch, emission.code_size, &next, &execution);
                }
            }
#endif
            result->ir_status = execution.machine_status;
            if (result->native_status == SKR_NATIVE_CODE_UNAVAILABLE) {
                status = SKR_X64_RUN_NATIVE_UNAVAILABLE;
                goto finish;
            }
#ifdef SKR_X64_NATIVE_BORROWED
        } else {
            result->ir_status = usir_execute_with_scratch(
                &program, &next, NULL, reference_values,
                SKR_X64_REFERENCE_VALUE_CAPACITY + 1);
        }
#else
        } else if (found) {
            result->ir_status = usir_execute_prepared(view.resource, &next, NULL);
        } else if (cacheable) {
            result->ir_status = execute_cacheable_reference(&cache, &key, &lift, &program, &next);
        } else {
#ifdef SKR_X64_REFERENCE_BORROWED
            result->ir_status = usir_execute_with_scratch(
                &program, &next, NULL, reference_values,
                SKR_X64_REFERENCE_VALUE_CAPACITY + 1);
#else
            result->ir_status = usir_execute(&program, &next, NULL);
#endif
        }
#endif
#else
        result->ir_status = usir_execute_with_scratch(
            &program, &next, NULL, reference_values,
            SKR_X64_REFERENCE_VALUE_CAPACITY + 1);
#endif
        if (cache_cleanup != SKR_NATIVE_CODE_OK) {
            status = SKR_X64_RUN_EXECUTION_FAILED;
            goto finish;
        }
        if (result->native_status != SKR_NATIVE_CODE_OK ||
            result->ir_status != USIR_STATUS_OK || !next.exited || next.exception) {
            result->stop_opcode = lift.stop_opcode;
            status = result->ir_status == USIR_STATUS_MEMORY_FAULT
                         ? SKR_X64_RUN_MEMORY_FAULT : SKR_X64_RUN_EXECUTION_FAILED;
            goto finish;
        }
#ifndef SKR_X64_REFERENCE_ONLY
        if (mode == SKR_X64_RUN_NATIVE) ++result->native_blocks;
#endif
        if (found) ++result->cache_hits;
        if (access->is_store) {
            write_staged_data(&stage);
            if (cache_ready && !space->paging) {
                size_t invalidated = 0;
                (void)skr_block_cache_invalidate_write(&cache, result->memory_address,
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
        cpu.shadow = 0;
        cpu.resume_flag = 0;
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
        continue;

memory_fault:
        if (!space->system || status != SKR_X64_RUN_PAGE_FAULT) goto finish;
        status = deliver_page_fault(space, &cpu, &cache, result);
        if (status != SKR_X64_RUN_OK) goto finish;
    }
    status = cpu.halted ? SKR_X64_RUN_HALTED : SKR_X64_RUN_BUDGET_EXHAUSTED;

finish:
    if (space->state) {
        memcpy(space->state->registers, result->machine.registers,
               sizeof space->state->registers);
        space->state->rip = result->guest_pc;
        space->state->rflags = export_rflags(&result->machine, &cpu);
        space->state->defined_flags = result->machine.defined_flags;
        space->state->interrupt_shadow = cpu.shadow;
        space->state->halted = cpu.halted;
        space->state->idtr_base = cpu.idt.idtr_base;
        space->state->idtr_limit = cpu.idt.limit;
        space->state->idtr_loaded = 1;
        space->state->cr2 = cpu.cr2;
        space->state->page_fault_return_rsp = cpu.page_fault_return_rsp;
        space->state->page_fault_active = cpu.page_fault_active;
        space->state->cr3 = space->paging->cr3;
        space->state->cr3_loaded = 1;
        space->state->cr4 = skr_x64_mmu_read_cr4(space->paging);
        space->state->cr4_loaded = 1;
        space->state->gdtr_base = cpu.idt.gdtr_base;
        space->state->gdtr_limit = cpu.idt.gdtr_limit;
        space->state->gdtr_loaded = cpu.idt.gdtr_loaded;
        space->state->cs = cpu.idt.cs;
        space->state->ss = cpu.idt.ss;
        space->state->segments_loaded = 1;
        space->state->tr = cpu.idt.tr;
        space->state->syscall = cpu.syscall;
        space->state->debug = cpu.debug;
        space->state->x87 = cpu.x87;
        space->state->tsc = cpu.tsc_base + result->instructions;
        space->state->segment_bases = cpu.segment_bases;
        space->state->es = cpu.data_selectors[SKR_X64_SEG_ES];
        space->state->ds = cpu.data_selectors[SKR_X64_SEG_DS];
        space->state->fs = cpu.data_selectors[SKR_X64_SEG_FS];
        space->state->gs = cpu.data_selectors[SKR_X64_SEG_GS];
        space->state->supervisor_data_segments = cpu.supervisor_data_segments;
        space->state->write_protect = space->paging->write_protect;
        space->state->cr0_extra_flags = space->paging->cr0_extra_flags;
        space->state->nx_enabled = space->paging->nx_enabled;
        space->state->mmu_controls_loaded = 1;
    }
#ifndef SKR_X64_REFERENCE_ONLY
done:
#endif
    skr_block_cache_destroy(&cache);
    if (cache_cleanup != SKR_NATIVE_CODE_OK) {
        result->native_status = cache_cleanup;
        if (status == SKR_X64_RUN_OK || status == SKR_X64_RUN_BUDGET_EXHAUSTED ||
            status == SKR_X64_RUN_HALTED)
            status = SKR_X64_RUN_EXECUTION_FAILED;
    }
    usir_program_free(&program);
#ifdef SKR_X64_NATIVE_FIXED_CACHE
#ifdef SKR_X64_NATIVE_PROFILE
    /* Read metadata only while the acquired call/arena lease is still held. */
    if (result->native_profile.available) {
        for (size_t i = 0; i < SKR_X64_FIXED_CACHE_SLOTS; ++i) {
            if (!borrowed[i].code_size) continue;
            ++result->native_profile.occupied_slots;
            result->native_profile.resident_code_bytes += borrowed[i].code_size;
        }
#ifdef SKR_X64_NATIVE_PROFILE_TIMED
        if(session_call){
            accumulate_profile(&space->fixed_session->totals,result);
            skr_stage_merge(&space->fixed_session->stages,&result->native_profile.stages);
        }
#else
        if(session_call)
            accumulate_profile(&space->fixed_session->totals,result);
#endif
    }
#endif
    if (session_call)
        skr_x64_fixed_cache_release(&space->fixed_session->call);
    if (borrowed_lease)
        skr_x64_fixed_cache_release(&borrowed_arena_busy);
#endif
#ifndef SKR_X64_REFERENCE_ONLY
#ifndef SKR_X64_NATIVE_BORROWED
    free(scratch);
#endif
#endif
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

#ifdef SKR_X64_NATIVE_FIXED_CACHE
static SkrX64RunStatus run_system_impl(SkrX64FixedCacheSession *fixed_session,
                                       const SkrMachine *machine,
#else
SkrX64RunStatus skr_x64_run_system(const SkrMachine *machine,
#endif
                                  const SkrX64MmuConfig *paging,
                                  const SkrX64SystemConfig *system,
                                  uint64_t code_start, size_t code_size,
                                  SkrX64SystemState *state,
                                  size_t instruction_budget, SkrX64RunMode mode,
                                  SkrX64RunResult *result) {
    const int source_valid = system && system->interrupt_source &&
                             system->interrupt_source->peek &&
                             system->interrupt_source->accept;
    const int lapic_valid = system && system->lapic && system->lapic->mapped;
    if (!machine || !paging || !system ||
        (system->interrupt_source ? !source_valid : !lapic_valid) ||
        !state || !(state->rflags & SKR_X64_INTERRUPT_RFLAGS_FIXED) ||
        (state->rflags & ~SKR_X64_SYSTEM_RFLAGS_MASK) ||
        (state->defined_flags & ~SKR_X64_SYSTEM_DEFINED_FLAGS) ||
        (state->supervisor_data_segments & ~(unsigned)X64_DATA_SEGMENT_MASK) ||
        state->idtr_loaded > 1 || state->cr3_loaded > 1 || state->page_fault_active > 1 ||
        state->gdtr_loaded > 1 || system->idt.gdtr_loaded > 1 || state->segments_loaded > 1 ||
        (state->gdtr_loaded && !canonical_span(state->gdtr_base, 1)) ||
        (!state->gdtr_loaded && system->idt.gdtr_loaded &&
         !canonical_span(system->idt.gdtr_base, 1)) ||
        (state->page_fault_active && !canonical_span(state->page_fault_return_rsp, 1)) ||
        state->interrupt_shadow > 1 || state->halted > 1 || state->syscall.sce > 1 ||
        state->mmu_controls_loaded > 1 || state->cr4_loaded > 1 ||
        (state->debug.status & ~DEBUG_STATUS_WRITABLE) ||
        (state->debug.control & ~DEBUG_CONTROL_INACTIVE) ||
        (state->mmu_controls_loaded && (state->write_protect > 1 || state->nx_enabled > 1 ||
                                       (state->nx_enabled && !paging->nx_enabled))) ||
        !canonical_span(state->segment_bases.fs, 1) ||
        !canonical_span(state->segment_bases.gs, 1) ||
        !canonical_span(state->segment_bases.kernel_gs, 1) ||
        (state->interrupt_shadow && state->halted)) {
        if (result) *result = (SkrX64RunResult){.guest_pc = state ? state->rip : 0};
        return SKR_X64_RUN_INVALID_ARGUMENT;
    }
    const SkrX64TaskRegister *tr = state->tr.selector ? &state->tr : &system->idt.tr;
    const uint16_t cs = state->segments_loaded ? state->cs : system->idt.cs;
    const uint16_t ss = state->segments_loaded ? state->ss : system->idt.ss;
    const unsigned cpl = cs & 3u;
    if ((tr->selector && (!(tr->selector >> 3) || (tr->selector & 4u) ||
                          !canonical_span(tr->base, 1))) ||
        (cpl != 0 && cpl != 3) ||
        (cpl == 3 && ((!state->gdtr_loaded && !system->idt.gdtr_loaded) ||
                      !(cs >> 3) || !(ss >> 3) || ((cs | ss) & 4u) || (ss & 3u) != 3u ||
                      state->halted || state->interrupt_shadow))) {
        if (result) *result = (SkrX64RunResult){.guest_pc = state->rip};
        return SKR_X64_RUN_INVALID_ARGUMENT;
    }
    SkrX64MmuConfig active = *paging;
    active.write_protect = state->mmu_controls_loaded ? state->write_protect : !!paging->write_protect;
    if (state->mmu_controls_loaded) active.cr0_extra_flags = state->cr0_extra_flags;
    active.nx_enabled = state->mmu_controls_loaded ? state->nx_enabled : !!paging->nx_enabled;
    uint64_t cr3 = state->cr3_loaded ? state->cr3 : paging->cr3;
    uint64_t cr4 = state->cr4_loaded ? state->cr4 : skr_x64_mmu_read_cr4(paging);
    SkrX64MmuStatus mmu_status = (active.cr0_extra_flags & ~SKR_X64_CR0_EXTRA_FLAGS)
        ? SKR_X64_MMU_INVALID_CONFIG : skr_x64_mmu_load_cr4(&active, cr4);
    if (mmu_status == SKR_X64_MMU_OK)
        mmu_status = skr_x64_mmu_load_cr3(&active, cr3);
    if (mmu_status != SKR_X64_MMU_OK) {
        if (result) *result = (SkrX64RunResult){.guest_pc = state->rip, .mmu_status = mmu_status};
        return SKR_X64_RUN_INVALID_ARGUMENT;
    }
    SkrX64SystemConfig bounded = *system;
    bounded.idt.rflags_mask = SKR_X64_SYSTEM_RFLAGS_MASK;
    const AddressSpace space = {.machine = machine, .paging = &active, .allow_mmio = 1,
                                .system = &bounded, .state = state, .active_paging = &active,
                                .paging_capabilities = paging
#ifdef SKR_X64_NATIVE_FIXED_CACHE
                                , .fixed_session = fixed_session
#endif
                                };
    return run_code(NULL, code_size, code_start, state->rip, instruction_budget, mode,
                    &space, state->registers, result);
}

#ifdef SKR_X64_NATIVE_FIXED_CACHE
SkrX64RunStatus skr_x64_run_system(const SkrMachine *machine,
    const SkrX64MmuConfig *paging, const SkrX64SystemConfig *system,
    uint64_t code_start, size_t code_size, SkrX64SystemState *state,
    size_t budget, SkrX64RunMode mode, SkrX64RunResult *result)
{
    return run_system_impl(NULL, machine, paging, system, code_start,
        code_size, state, budget, mode, result);
}

SkrX64RunStatus skr_x64_fixed_session_run(SkrX64FixedCacheSession *session,
    const SkrMachine *machine, const SkrX64MmuConfig *paging,
    const SkrX64SystemConfig *system, uint64_t code_start, size_t code_size,
    SkrX64SystemState *state, size_t budget, SkrX64RunResult *result)
{
    if (!session) {
        if (result) *result = (SkrX64RunResult){.guest_pc = state ? state->rip : 0};
        return SKR_X64_RUN_INVALID_ARGUMENT;
    }
    return run_system_impl(session, machine, paging, system, code_start,
        code_size, state, budget, SKR_X64_RUN_NATIVE, result);
}
#endif

const char *skr_x64_run_status_name(SkrX64RunStatus status) {
    static const char *const names[] = {
        "ok", "invalid argument", "native execution unavailable", "out of memory",
        "guest PC outside executable code", "unsupported guest instruction",
        "guest instruction budget exhausted", "translation failed", "execution failed",
        "guest memory fault", "guest page fault", "guest interrupt or segment fault",
        "guest halted until an eligible interrupt", "guest privilege fault",
        "guest system call or MSR fault", "guest divide error recurred without retirement",
        "guest port I/O fault"
    };
    return (unsigned)status < sizeof names / sizeof names[0] ? names[status]
                                                              : "unknown";
}
