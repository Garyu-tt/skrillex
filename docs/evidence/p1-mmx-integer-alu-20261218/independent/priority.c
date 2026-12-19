#define main preserved_fixture_main
#include "tests/x64_system_sse_move_regression.c"
#undef main

int main(void) {
    static const uint8_t ops[] = {0xfc,0xfd,0xfe,0xf8,0xf9,0xfa,
        0xec,0xed,0xe8,0xe9,0xdc,0xdd,0xd8,0xd9,0xdb,0xdf,0xeb,0xef};
    unsigned cases = 0;
    for (unsigned op = 0; op < sizeof ops; ++op)
        for (unsigned state = 1; state < 8; ++state) {
            Fixture f; init(&f); install_fault_gates(&f);
            SkrX64SystemState s = initial();
            s.x87.control &= (uint16_t)~1u;
            s.x87.status = state & 4u ? 0x8081u : 0;
            s.x87.tag = 0x5555u;
            s.registers[2] = DATA_VA;
            if (state & 1u) f.paging.cr0_extra_flags |= SKR_X64_CR0_EM;
            if (state & 2u) f.paging.cr0_extra_flags |= SKR_X64_CR0_TS;
            const unsigned vector = state & 1u ? 6 : state & 2u ? 7 : 16;
            const unsigned off = 0x500;
            const uint64_t handler = CODE_VA + HANDLER_OFFSET;
            put64(f.meta + off + vector * 16, (handler & 0xffff) | ((uint64_t)KERNEL_CS << 16)
                | (UINT64_C(0x8e) << 40) | ((handler & UINT64_C(0xffff0000)) << 32));
            put64(f.meta + off + vector * 16 + 8, handler >> 32);
            pte(&f, DATA_VA, MMIO_PA | PTE_P | PTE_W | PTE_U | PTE_NX);
            const uint8_t code[] = {0x0f,ops[op],0x02};
            memcpy(f.code + s.rip - CODE_VA, code, sizeof code);
            SkrX64SystemState before = s;
            SkrX64SystemConfig c = config(&f, 1);
            c.idt.idtr_base = META_VA + off; c.idt.limit = 17 * 16 - 1;
            SkrX64RunResult result;
            assert(skr_x64_run_system(&f.machine,&f.paging,&c,CODE_VA,sizeof f.code,
                &s,1,SKR_X64_RUN_REFERENCE,&result) == SKR_X64_RUN_HALTED);
            assert(result.exception_entries == 1 && result.instructions == 1);
            assert(result.interrupt_vector == vector && !result.memory_width);
            assert(!f.mmio_calls && !result.mmio_accesses);
            assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)));
            assert(!memcmp(&s.x87, &before.x87, sizeof s.x87));
            assert(!memcmp(&s.fx, &before.fx, sizeof s.fx));
            ++cases;
        }
    printf("Independent MMX exception-priority combinations PASS: %u cases; EM before TS before pending x87, before operand/MMIO\n", cases);
    return 0;
}
