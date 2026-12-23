/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Use the same real paging fixtures as the fixed-cache contract. The linker
 * wrapper observes requested executable spans; it never replaces the MMU or
 * the generated AArch64 code. */
#include "skrillex/usir.h"
#define usir_program_init(program) \
    assert(usir_program_init_borrowed((program), (UsirInstruction[1024]){0}, \
           1024, (UsirType[4097]){0}, 4096) == USIR_STATUS_OK)
#define main owning_paged_regression_main
#include "x64_paged_regression.c"
#undef main
#undef usir_program_init
#include "x64_native_fixed_cache.h"
#include <inttypes.h>
#include <time.h>

static uint64_t executable_bytes, executable_spans;

SkrMachineStatus __real_skr_machine_ram_span(const SkrMachine *machine,
    uint64_t address, size_t size, unsigned permissions, const uint8_t **bytes);

SkrMachineStatus __wrap_skr_machine_ram_span(const SkrMachine *machine,
    uint64_t address, size_t size, unsigned permissions, const uint8_t **bytes)
{
    /* A whole-page request maps the TLB's view of an executable page and reads
     * no bytes; only the requests for instruction bytes are counted. */
    if ((permissions & SKR_MACHINE_EXECUTE) && size != 4096) {
        executable_bytes += size;
        ++executable_spans;
    }
    return __real_skr_machine_ram_span(machine, address, size, permissions, bytes);
}

typedef struct Pair {
    Fixture native, reference;
    SkrX64Lapic native_lapic, reference_lapic;
    SkrX64SystemConfig native_system, reference_system;
    SkrX64FixedCacheSession session;
    SkrX64RunResult result;
    SkrX64SystemState state;
    uint64_t fetched;
} Pair;

static void init_pair(Pair *pair)
{
    memset(pair, 0, sizeof *pair);
    init_fixture(&pair->native);
    init_fixture(&pair->reference);
    assert(skr_x64_lapic_map(&pair->native_lapic, &pair->native.machine,
        SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&pair->reference_lapic, &pair->reference.machine,
        SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    pair->native_system = (SkrX64SystemConfig){
        .idt = {.cs = 8, .ss = 16}, .lapic = &pair->native_lapic};
    pair->reference_system = (SkrX64SystemConfig){
        .idt = {.cs = 8, .ss = 16}, .lapic = &pair->reference_lapic};
    assert(skr_x64_fixed_session_begin(&pair->session));
}

static SkrX64SystemState initial_state(uint64_t pc)
{
    return (SkrX64SystemState){.rip = pc,
        .registers = {[0] = 17, [1] = 23, [3] = DATA_VA},
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS};
}

static void put_code(Pair *pair, unsigned page, size_t offset,
                     const uint8_t *bytes, size_t count)
{
    assert(page < 2 && offset <= PAGE && count <= PAGE - offset);
    memcpy(pair->native.code[page] + offset, bytes, count);
    memcpy(pair->reference.code[page] + offset, bytes, count);
}

static void put_leaf(Pair *pair, uint64_t address, uint64_t entry)
{
    put_entry(&pair->native, 3, address, entry);
    put_entry(&pair->reference, 3, address, entry);
}

static SkrX64RunStatus run_pair(Pair *pair, SkrX64SystemState initial,
                                size_t budget, size_t code_size)
{
    SkrX64SystemState reference_state = initial;
    SkrX64RunResult reference;
    pair->state = initial;
    executable_bytes = executable_spans = 0;
    SkrX64RunStatus status = skr_x64_fixed_session_run(&pair->session,
        &pair->native.machine, &pair->native.config, &pair->native_system,
        CODE_VA, code_size, &pair->state, budget, &pair->result);
    pair->fetched = executable_bytes;
    assert(skr_x64_run_system(&pair->reference.machine, &pair->reference.config,
        &pair->reference_system, CODE_VA, code_size, &reference_state, budget,
        SKR_X64_RUN_REFERENCE, &reference) == status);
    assert(pair->result.instructions == reference.instructions);
    assert(pair->result.guest_pc == reference.guest_pc);
    assert(pair->result.mmu_status == reference.mmu_status);
#if defined(SKR_X64_INLINE_MEMORY) && SKR_X64_INLINE_MEMORY
    /* Translated accesses that succeed do not publish the diagnostic address. */
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
#endif
    assert(pair->result.memory_address == reference.memory_address);
    assert(pair->result.mmu.page_fault_error == reference.mmu.page_fault_error);
    assert(pair->state.rip == reference_state.rip);
    assert(pair->state.rflags == reference_state.rflags);
    assert(pair->state.defined_flags == reference_state.defined_flags);
    assert(pair->state.interrupt_shadow == reference_state.interrupt_shadow);
    assert(pair->state.tsc == reference_state.tsc);
    assert(!memcmp(pair->state.registers, reference_state.registers,
        sizeof pair->state.registers));
    assert(!memcmp(pair->native.tables, pair->reference.tables,
        sizeof pair->native.tables));
    assert(!memcmp(pair->native.code, pair->reference.code, sizeof pair->native.code));
    assert(!memcmp(pair->native.data, pair->reference.data, sizeof pair->native.data));
    return status;
}

#ifndef SKR_X64_PREFIX_FIXTURE_ONLY
/* Hits served from the resident executable page read the live bytes: a loop
 * that stays unchanged copies nothing through the span interface, and a loop
 * that rewrites its own immediate is seen on every iteration. */
static void verify_resident_prefix(void)
{
    const uint8_t still[] = {0x01, 0xc2,             /* add edx,eax */
                             0xff, 0xce,             /* dec esi */
                             0x75, 0xfa};            /* jnz start */
    const uint8_t patched[] = {0xb8, 1, 0, 0, 0,     /* mov eax,1 */
                               0x01, 0xc2,           /* add edx,eax */
                               0xfe, 0x05, 0xf4, 0xff, 0xff, 0xff, /* inc imm */
                               0xff, 0xce,           /* dec esi */
                               0x75, 0xef};          /* jnz start */
    Pair pair;
    init_pair(&pair);
    put_leaf(&pair, CODE_VA, CODE_PA0 | PTE_PRESENT | PTE_WRITE | PTE_USER);
    put_code(&pair, 0, 0, still, sizeof still);
    SkrX64SystemState initial = initial_state(CODE_VA);
    initial.registers[2] = 0;
    initial.registers[6] = 200;
    assert(run_pair(&pair, initial, 600, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(pair.state.registers[2] == 200 * 17);
    /* A few cold 960-byte windows only: copying six bytes per hit would pass
     * four windows' worth after two hundred hits. */
    assert(pair.result.cache_hits > 150 && pair.fetched < 4 * 960);

    /* The fixture's code RAM is read-only to the guest: run the self-patching
     * loop from a writable and executable page of its own. */
    static _Alignas(4096) uint8_t page[2][4096];
    const uint64_t page_pa = UINT64_C(0x900000);
    assert(skr_machine_map_ram(&pair.native.machine, page_pa, page[0], 4096,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&pair.reference.machine, page_pa, page[1], 4096,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    memcpy(page[0], patched, sizeof patched);
    memcpy(page[1], patched, sizeof patched);
    put_leaf(&pair, CODE_VA, page_pa | PTE_PRESENT | PTE_WRITE | PTE_USER);
    initial.registers[2] = 0;
    initial.registers[6] = 20;
    assert(run_pair(&pair, initial, 100, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(pair.state.registers[2] == 20 * 21 / 2);
    assert(page[0][1] == 21 && !memcmp(page[0], page[1], 4096));
    assert(skr_x64_fixed_session_end(&pair.session));
}

/* PUSH, POP, CALL and RET may open a translated block. Whatever such a block
 * cannot do on the spot (a fault, a split access, a bad return address) must
 * reach the interpreter with nothing retired. Every run is compared with the
 * reference, cold and then from the cache. */
static void verify_stack_openers(void)
{
    const uint8_t code[] = {0x50,                   /* 0: push rax */
                            0x59,                   /* pop rcx */
                            0xe8, 2, 0, 0, 0,       /* call 9 */
                            0xeb, 0xf7,             /* 7: jmp 0 */
                            0x5a,                   /* 9: pop rdx */
                            0x52,                   /* push rdx */
                            0xc3};                  /* 11: ret to 7 */
    Pair pair;
    init_pair(&pair);
    put_code(&pair, 0, 0, code, sizeof code);
    SkrX64SystemState initial = initial_state(CODE_VA);
    initial.registers[4] = DATA_VA + 0x800;
    for (int pass = 0; pass < 2; ++pass)
        assert(run_pair(&pair, initial, 40, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(pair.result.cache_hits);

    /* A stack slot split across two pages: the block leaves, the step runs. */
    initial.registers[4] = DATA_VA + PAGE + 4;
    assert(run_pair(&pair, initial, 6, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);

    /* No page under the opening PUSH: the same fault, nothing retired. */
    initial.registers[4] = DATA_VA + 8 * PAGE;
    for (int pass = 0; pass < 2; ++pass) {
        assert(run_pair(&pair, initial, 6, 2 * PAGE) != SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(!pair.result.instructions && pair.state.rip == CODE_VA);
    }

    /* RET alone at the head of a block, then to a non-canonical address. */
    initial = initial_state(CODE_VA + 11);
    initial.registers[4] = DATA_VA + 0x400;
    const uint64_t good = CODE_VA + 7, bad = UINT64_C(0x0000800000000000);
    memcpy(pair.native.data[0] + 0x400, &good, 8);
    memcpy(pair.reference.data[0] + 0x400, &good, 8);
    for (int pass = 0; pass < 2; ++pass)
        assert(run_pair(&pair, initial, 1, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    memcpy(pair.native.data[0] + 0x400, &bad, 8);
    memcpy(pair.reference.data[0] + 0x400, &bad, 8);
    assert(run_pair(&pair, initial, 1, 2 * PAGE) != SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(!pair.result.instructions && pair.state.rip == CODE_VA + 11);
    assert(skr_x64_fixed_session_end(&pair.session));
}

static void set_pointer(Pair *pair, size_t offset, uint64_t value)
{
    memcpy(pair->native.data[0] + offset, &value, 8);
    memcpy(pair->reference.data[0] + offset, &value, 8);
}

static void verify_indirect_transfers(void)
{
    const uint8_t code[] = {0xff, 0x13,             /* 0: call [rbx] */
                            0xff, 0xc6,             /* inc esi */
                            0xff, 0x63, 0x08,       /* jmp [rbx+8] */
                            [0x10] = 0xff, 0xc7,    /* inc edi */
                            0xc3,                   /* ret */
                            [0x20] = 0xff, 0x14, 0x24, /* call [rsp] */
                            0xeb, 0xfb,             /* jmp 0x20 */
                            [0x30] = 0xff, 0x25, 0xca, 0x0f, 0, 0}; /* jmp [rip] */
    Pair pair;
    init_pair(&pair);
    put_code(&pair, 0, 0, code, sizeof code);
    set_pointer(&pair, 0, CODE_VA + 0x10);
    set_pointer(&pair, 8, CODE_VA);
    SkrX64SystemState initial = initial_state(CODE_VA);
    initial.registers[4] = DATA_VA + 0x800;
    for (int pass = 0; pass < 2; ++pass)
        assert(run_pair(&pair, initial, 40, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(pair.result.cache_hits);

    /* The target comes from the stack pointer before the push. */
    initial = initial_state(CODE_VA + 0x20);
    initial.registers[4] = DATA_VA + 0x400;
    set_pointer(&pair, 0x400, CODE_VA + 0x10);
    for (int pass = 0; pass < 2; ++pass)
        assert(run_pair(&pair, initial, 24, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);

    /* No page under the pointer, under the pushed slot, or a non-canonical
     * target: the same fault as the interpreter, with nothing retired. */
    const uint64_t pointers[] = {DATA_VA + 8 * PAGE, DATA_VA, DATA_VA};
    const uint64_t stacks[] = {DATA_VA + 0x800, DATA_VA + 8 * PAGE, DATA_VA + 0x800};
    for (int which = 0; which < 3; ++which) {
        if (which == 2) set_pointer(&pair, 0, UINT64_C(0x0000800000000000));
        initial = initial_state(CODE_VA);
        initial.registers[3] = pointers[which];
        initial.registers[4] = stacks[which];
        for (int pass = 0; pass < 2; ++pass) {
            assert(run_pair(&pair, initial, 8, 2 * PAGE) != SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(!pair.result.instructions && pair.state.rip == CODE_VA);
        }
    }

    /* A pointer split across two pages leaves the block and still transfers. */
    set_pointer(&pair, PAGE - 4, CODE_VA + 0x10);
    set_pointer(&pair, 0, CODE_VA + 0x10);
    initial = initial_state(CODE_VA);
    initial.registers[3] = DATA_VA + PAGE - 4;
    initial.registers[4] = DATA_VA + 0x800;
    (void)run_pair(&pair, initial, 4, 2 * PAGE);
    assert(skr_x64_fixed_session_end(&pair.session));
}

/* Overwritten flag writes may go, but never one that a fault, a side exit, a
 * carry user or the end of the block can see. */
static void verify_flag_visibility(void)
{
    const uint8_t code[] = {0x48, 0x01, 0xc8,       /* 0: add rax,rcx */
                            0x48, 0x89, 0x03,       /* mov [rbx],rax */
                            0x48, 0x29, 0xc8,       /* sub rax,rcx */
                            0x48, 0x11, 0xc8,       /* adc rax,rcx */
                            0x48, 0x31, 0xd2,       /* xor rdx,rdx */
                            0xff, 0xc2,             /* inc edx: keeps CF */
                            0xeb, 0xed};            /* jmp 0 */
    Pair pair;
    init_pair(&pair);
    put_code(&pair, 0, 0, code, sizeof code);
    SkrX64SystemState initial = initial_state(CODE_VA);
    initial.registers[0] = UINT64_MAX - 3;
    for (int pass = 0; pass < 2; ++pass)
        for (size_t budget = 1; budget < 16; ++budget)
            assert(run_pair(&pair, initial, budget, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    /* The store faults: the flags of the ADD before it must be published. */
    initial.registers[3] = DATA_VA + 8 * PAGE;
    for (int pass = 0; pass < 2; ++pass)
        assert(run_pair(&pair, initial, 8, 2 * PAGE) != SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(skr_x64_fixed_session_end(&pair.session));
}

static int device_read(void *context, uint64_t offset, uint8_t *bytes, size_t size)
{
    (void)context;
    (void)offset;
    memset(bytes, 0, size);
    return 1;
}

static int device_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size)
{
    (void)context;
    (void)offset;
    (void)bytes;
    (void)size;
    return 1;
}

/* Blocks that open with a load, a read-operand ALU or a store are translated
 * whole too, with the same rule: what cannot finish in the block leaves before
 * it with nothing retired. */
static void verify_memory_openers(void)
{
    const uint8_t code[] = {0x48, 0x8b, 0x03,       /* 0: mov rax,[rbx] */
                            0x48, 0x03, 0x4b, 0x08, /* add rcx,[rbx+8] */
                            0x48, 0x89, 0x43, 0x10, /* mov [rbx+16],rax */
                            0xeb, 0xf3};            /* jmp 0 */
    Pair pair;
    init_pair(&pair);
    put_code(&pair, 0, 0, code, sizeof code);
    SkrX64SystemState initial = initial_state(CODE_VA);
    for (int pass = 0; pass < 2; ++pass)
        assert(run_pair(&pair, initial, 40, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(pair.result.cache_hits);

    /* The opening load split across two pages: the block leaves, the step runs,
     * and the cached block is replaced instead of being retried forever. */
    initial.registers[3] = DATA_VA + PAGE - 4;
    for (int pass = 0; pass < 2; ++pass)
        assert(run_pair(&pair, initial, 8, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    initial.registers[3] = DATA_VA;
    assert(run_pair(&pair, initial, 40, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);

    /* No page under the opening load: the same fault, nothing retired. */
    initial.registers[3] = DATA_VA + 8 * PAGE;
    for (int pass = 0; pass < 2; ++pass) {
        assert(run_pair(&pair, initial, 8, 2 * PAGE) != SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(!pair.result.instructions && pair.state.rip == CODE_VA);
    }
    assert(skr_x64_fixed_session_end(&pair.session));

    /* A store that only the one-instruction path may refuse (SETcc to a device)
     * must leave the accessed and dirty bits alone, inside a block as well. */
    const uint8_t refused[] = {0xff, 0xc1,          /* inc ecx */
                               0x0f, 0x94, 0x03,    /* sete byte [rbx] */
                               0xeb, 0xf9};         /* jmp 0 */
    const uint64_t device = UINT64_C(0x860000000);
    init_pair(&pair);
    put_code(&pair, 0, 0, refused, sizeof refused);
    assert(skr_machine_map_mmio(&pair.native.machine, device, PAGE,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE, NULL, device_read, device_write) == SKR_MACHINE_OK);
    assert(skr_machine_map_mmio(&pair.reference.machine, device, PAGE,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE, NULL, device_read, device_write) == SKR_MACHINE_OK);
    put_leaf(&pair, DATA_VA, device | PTE_PRESENT | PTE_WRITE);
    initial = initial_state(CODE_VA);
    assert(run_pair(&pair, initial, 6, 2 * PAGE) == SKR_X64_RUN_MEMORY_FAULT);
    assert(pair.result.instructions == 1);
    assert(skr_x64_fixed_session_end(&pair.session));
}

static void verify_short_memory_prefix(void)
{
    Pair pair;
    init_pair(&pair);
    const uint8_t load[] = {0x8b, 0x03}; /* mov eax,[rbx] */
    put_code(&pair, 0, 0, load, sizeof load);
    SkrX64SystemState initial = initial_state(CODE_VA);
    assert(run_pair(&pair, initial, 1, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(pair.state.registers[0] == UINT64_C(0x5a5a5a5a));
    assert(!pair.result.cache_hits);
    assert(run_pair(&pair, initial, 1, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(pair.result.cache_hits == 1 && pair.fetched == sizeof load);

    /* A changed speculative tail is not part of this complete instruction. */
    const uint8_t changed_tail[] = {0xff, 0xc1};
    put_code(&pair, 0, 32, changed_tail, sizeof changed_tail);
    assert(run_pair(&pair, initial, 1, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(pair.result.cache_hits == 1 && pair.fetched == sizeof load);

    /* Hits still restore A bits through the ordinary transactional staging. */
    put_leaf(&pair, CODE_VA, CODE_PA0 | PTE_PRESENT | PTE_USER);
    put_leaf(&pair, DATA_VA, DATA_PA0 | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);
    assert(run_pair(&pair, initial, 1, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(pair.result.cache_hits == 1 && pair.fetched == 2 * sizeof load);
    assert(leaf_ad(&pair.native, CODE_VA) == PTE_ACCESSED);
    assert(leaf_ad(&pair.native, DATA_VA) == PTE_ACCESSED);

    /* A real instruction mutation must miss and execute the new destination. */
    const uint8_t changed_load[] = {0x8b, 0x0b}; /* mov ecx,[rbx] */
    put_code(&pair, 0, 0, changed_load, sizeof changed_load);
    assert(run_pair(&pair, initial, 1, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(!pair.result.cache_hits && pair.state.registers[0] == 17);
    assert(pair.state.registers[1] == UINT64_C(0x5a5a5a5a));

    const uint8_t replacement[] = {0xb8, 77, 0, 0, 0};
    put_code(&pair, 1, 0, replacement, sizeof replacement);
    put_leaf(&pair, CODE_VA, CODE_PA1 | PTE_PRESENT | PTE_USER);
    assert(run_pair(&pair, initial, 1, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(!pair.result.cache_hits && pair.state.registers[0] == 77);
    put_leaf(&pair, CODE_VA, CODE_PA1 | PTE_PRESENT | PTE_USER | PTE_NX);
    assert(run_pair(&pair, initial, 1, 2 * PAGE) != SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(!pair.result.instructions && !pair.result.cache_hits);
    assert(pair.result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
    assert(pair.state.registers[0] == initial.registers[0]);
    assert(skr_x64_fixed_session_end(&pair.session));
    puts("Prefix: 2-byte hits, tail independence, A-bit reset, code mutation, PTE remap and NX PASS");
}

static void verify_prefix_page_edges(void)
{
    for (unsigned crossing = 0; crossing <= 1; ++crossing) {
        Pair pair;
        init_pair(&pair);
        const uint8_t load[] = {0x48, 0x8b, 0x03};
        size_t offset = PAGE - sizeof load + crossing;
        put_code(&pair, 0, offset, load, sizeof load - crossing);
        if (crossing) put_code(&pair, 1, 0, load + sizeof load - 1, 1);
        SkrX64SystemState initial = initial_state(CODE_VA + offset);
        assert(run_pair(&pair, initial, 1, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(run_pair(&pair, initial, 1, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(pair.result.cache_hits == 1 && pair.fetched == sizeof load);
        for (unsigned present = 0; present <= 1; ++present) {
            put_leaf(&pair, CODE_VA + PAGE,
                present ? CODE_PA1 | PTE_PRESENT | PTE_USER | PTE_NX : 0);
            SkrX64RunStatus status = run_pair(&pair, initial, 1, 2 * PAGE);
            if (crossing) {
                assert(status != SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(!pair.result.instructions && !pair.result.cache_hits);
                assert(pair.result.mmu.linear_address == CODE_VA + PAGE);
                assert(pair.state.registers[0] == initial.registers[0]);
            } else {
                assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(pair.result.cache_hits == 1 && pair.fetched == sizeof load);
            }
            assert(leaf_ad(&pair.native, CODE_VA + PAGE) == 0);
        }
        assert(skr_x64_fixed_session_end(&pair.session));
    }
    puts("Prefix: consumed versus speculative cross-page NX/non-present faults PASS");
}

static void verify_dependent_endings(void)
{
    for (unsigned ending = 0; ending < 3; ++ending) {
        Pair pair;
        init_pair(&pair);
        const uint8_t code[] = {0xff, 0xc0, 0x8b, 0x0b, 0xf4};
        put_code(&pair, 0, 0, code, sizeof code);
        size_t bound = ending == 2 ? 2 : 2 * PAGE;
        if (ending == 1) {
            const uint8_t halt = 0xf4;
            put_code(&pair, 0, 2, &halt, 1);
        }
        SkrX64SystemState initial = initial_state(CODE_VA);
        SkrX64RunStatus before = run_pair(&pair, initial, 2, bound);
        assert(before == (ending == 1 ? SKR_X64_RUN_HALTED :
                          ending == 2 ? SKR_X64_RUN_INVALID_PC : SKR_X64_RUN_BUDGET_EXHAUSTED));
        const uint8_t next[] = {0xff, 0xc1}; /* inc ecx now belongs in the block */
        put_code(&pair, 0, 2, next, sizeof next);
        assert(run_pair(&pair, initial, 2, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(pair.state.registers[0] == 18 && pair.state.registers[1] == 24);
        assert(!pair.result.cache_hits && pair.result.native_blocks == 1);
        assert(skr_x64_fixed_session_end(&pair.session));
    }
    puts("Prefix: MEMORY_BOUNDARY, UNSUPPORTED and INPUT_END keep complete-window revalidation PASS");
}

static void verify_prefix_budget_and_shadow(void)
{
    Pair pair;
    init_pair(&pair);
    const uint8_t code[] = {0xff, 0xc0, 0xff, 0xc1, 0xeb, 0xfa};
    put_code(&pair, 0, 0, code, sizeof code);
    SkrX64SystemState initial = initial_state(CODE_VA);
    assert(run_pair(&pair, initial, 3, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(pair.result.native_blocks == 1 && !pair.result.cache_hits);
    assert(run_pair(&pair, initial, 2, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(pair.state.rip == CODE_VA + 4 && pair.result.instructions == 2);
    assert(!pair.result.cache_hits);
    initial.interrupt_shadow = 1;
    assert(run_pair(&pair, initial, 2, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(pair.state.rip == CODE_VA + 4 && pair.result.native_blocks == 2);
    assert(!pair.state.interrupt_shadow);
    assert(skr_x64_fixed_session_end(&pair.session));
    puts("Prefix: reduced instruction budget and interrupt shadow match Reference PASS");
}

static void verify_warm_executable_leaf_alias(void)
{
    Pair pair;
    init_pair(&pair);
    const uint64_t executable_table = TABLE_PA + sizeof pair.native.tables;
    const uint64_t entry = executable_table | PTE_PRESENT | PTE_USER;
    uint8_t before[5];
    for (unsigned byte = 0; byte < sizeof before; ++byte)
        before[byte] = (uint8_t)(entry >> (byte * 8));
    /* The low byte is ADD EAX,imm32; setting the PTE A bit makes it AND. */
    assert(before[0] == 0x05 && (before[0] | PTE_ACCESSED) == 0x25);
    const uint32_t immediate = (uint32_t)(entry >> 8);
    put_code(&pair, 0, 0, before, sizeof before);
    SkrX64SystemState initial = initial_state(CODE_VA);
    initial.registers[0] = UINT32_C(0x11223344);
    const uint32_t added = (uint32_t)initial.registers[0] + immediate;
    const uint32_t masked = (uint32_t)initial.registers[0] & immediate;
    assert(added != masked);

    assert(run_pair(&pair, initial, 1, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(pair.state.registers[0] == added && !pair.result.cache_hits);
    assert(run_pair(&pair, initial, 1, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(pair.state.registers[0] == added && pair.result.cache_hits == 1);
    assert(pair.fetched == sizeof before);

    assert(skr_machine_map_ram(&pair.native.machine, executable_table,
        pair.native.tables + 3 * PAGE, PAGE,
        SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&pair.reference.machine, executable_table,
        pair.reference.tables + 3 * PAGE, PAGE,
        SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    put_leaf(&pair, CODE_VA, entry);
    assert(!leaf_ad(&pair.native, CODE_VA));
    assert(!memcmp(pair.native.tables + 3 * PAGE, before, sizeof before));

    /* The warm consumed prefix initially matches. The execute walk commits A,
     * changes the aliased opcode, and must discard that match before effects. */
    assert(run_pair(&pair, initial, 1, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(pair.result.instructions == 1 && !pair.result.cache_hits);
    assert(pair.state.registers[0] == masked);
    assert(get_entry(&pair.native, 3, CODE_VA) == (entry | PTE_ACCESSED));
    assert(pair.native.tables[3 * PAGE] == 0x25);

    assert(run_pair(&pair, initial, 1, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(pair.state.registers[0] == masked && pair.result.cache_hits == 1);
    /* Two-way may retain the stale ADD in the other way and probe it first. */
    assert(pair.fetched >= sizeof before && pair.fetched <= 2 * sizeof before);
    assert(skr_x64_fixed_session_end(&pair.session));
    puts("Prefix: warm executable PTE alias revalidates ADD-to-AND A-bit mutation PASS");
}

static void benchmark(void)
{
    Fixture fixture;
    init_fixture(&fixture);
    /* Real loads, stores and loop control, placed near a page boundary. This
     * is a component benchmark under AArch64 Linux/QEMU, never Switch timing. */
    const uint8_t loop[] = {0x8b, 0x03, 0xff, 0xc0, 0x89, 0x03,
                            0xff, 0xc9, 0x75, 0xf6};
    const size_t offset = PAGE - 32;
    memcpy(fixture.code[0] + offset, loop, sizeof loop);
    memset(fixture.data[0], 0, 4);
    const uint64_t iterations = 50000;
    uint64_t registers[16] = {[1] = iterations, [3] = DATA_VA};
    struct timespec start, end;
    SkrX64RunResult result;
    executable_bytes = executable_spans = 0;
    assert(clock_gettime(CLOCK_MONOTONIC, &start) == 0);
    assert(skr_x64_run_machine_paged(&fixture.machine, &fixture.config, 3,
        CODE_VA, 2 * PAGE, CODE_VA + offset, registers, iterations * 5,
        SKR_X64_RUN_NATIVE, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(clock_gettime(CLOCK_MONOTONIC, &end) == 0);
    uint64_t elapsed = (uint64_t)(end.tv_sec - start.tv_sec) * UINT64_C(1000000000);
    if (end.tv_nsec >= start.tv_nsec) elapsed += (uint64_t)(end.tv_nsec - start.tv_nsec);
    else elapsed -= (uint64_t)(start.tv_nsec - end.tv_nsec);
    uint64_t stored;
    assert(skr_machine_read_le(&fixture.machine, DATA_PA0, 4, &stored) == SKR_MACHINE_OK);
    assert(result.instructions == iterations * 5 && result.machine.registers[0] == iterations);
    assert(!result.machine.registers[1] && stored == iterations);
    printf("{\"iterations\":%" PRIu64 ",\"retired\":%zu,\"native_blocks\":%zu,"
        "\"cache_hits\":%zu,\"execute_fetch_bytes\":%" PRIu64 ","
        "\"execute_fetch_spans\":%" PRIu64 ",\"elapsed_ns\":%" PRIu64 "}\n",
        iterations, result.instructions, result.native_blocks, result.cache_hits,
        executable_bytes, executable_spans, elapsed);
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--benchmark")) {
        benchmark();
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--warm-alias")) {
        verify_warm_executable_leaf_alias();
        return 0;
    }
    assert(argc == 1);
    verify_resident_prefix();
    verify_stack_openers();
    verify_memory_openers();
    verify_indirect_transfers();
    verify_flag_visibility();
    verify_short_memory_prefix();
    verify_warm_executable_leaf_alias();
    verify_prefix_page_edges();
    verify_dependent_endings();
    verify_prefix_budget_and_shadow();
    puts("Fixed native cache prefix revalidation PASS");
    return 0;
}
#endif
