#define main preserved_sse_main
#include "tests/x64_system_sse_move_regression.c"
#undef main
static const unsigned ops[] = {0x60,0x61,0x62,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6a,0x6b,0x74,0x75,0x76};
static void fp_same(const SkrX64SystemState *a, const SkrX64SystemState *b) {
    assert(!memcmp(&a->x87,&b->x87,sizeof a->x87));
    assert(!memcmp(&a->fx,&b->fx,sizeof a->fx));
}
int main(void) {
    unsigned priority = 0, footprint = 0;
    for (unsigned op = 0; op < 15; ++op) for (unsigned bits = 1; bits < 8; ++bits) {
        Fixture f; init(&f); install_fault_gates(&f);
        SkrX64SystemState s = initial();
        s.registers[2] = DATA_VA;
        s.x87.tag = 0xaaaa;
        if (bits & 1) f.paging.cr0_extra_flags |= SKR_X64_CR0_EM;
        if (bits & 2) f.paging.cr0_extra_flags |= SKR_X64_CR0_TS;
        if (bits & 4) { s.x87.control &= (uint16_t)~1u; s.x87.status |= 0x8081; }
        pte(&f,DATA_VA,MMIO_PA|PTE_P|PTE_U|PTE_W);
        const unsigned vector = bits & 1 ? 6 : bits & 2 ? 7 : 16;
        const uint64_t handler = CODE_VA + HANDLER_OFFSET;
        put64(f.meta+0x500+vector*16,(handler&0xffff)|((uint64_t)KERNEL_CS<<16)|
              (UINT64_C(0x8e)<<40)|((handler&UINT64_C(0xffff0000))<<32));
        put64(f.meta+0x508+vector*16,handler>>32);
        SkrX64SystemConfig c = config(&f,1); c.idt.idtr_base=META_VA+0x500; c.idt.limit=17*16-1;
        const uint8_t code[]={0x0f,(uint8_t)ops[op],0x02};
        memcpy(f.code+s.rip-CODE_VA,code,3);
        const SkrX64SystemState before=s; SkrX64RunResult r;
        assert(skr_x64_run_system(&f.machine,&f.paging,&c,CODE_VA,sizeof f.code,&s,1,SKR_X64_RUN_REFERENCE,&r)==SKR_X64_RUN_HALTED);
        assert(r.exception_entries==1&&r.interrupt_vector==vector&&r.instructions==1);
        fp_same(&s,&before);
        assert(!f.mmio_calls&&!r.mmio_accesses&&!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));
        ++priority;
    }
    for (unsigned op = 0; op < 15; ++op) for (unsigned bytes = 1; bytes <= 8; ++bytes) {
        Fixture f; init(&f); SkrX64SystemState s=initial();
        uint8_t storage[16]; memset(storage,0x6b,sizeof storage);
        for (unsigned i=0;i<8;++i) storage[4+i]=(uint8_t)(i*31+1);
        const uint64_t pa=UINT64_C(0x670000000);
        assert(skr_machine_map_ram(&f.machine,pa,storage+4,bytes,SKR_MACHINE_READ)==SKR_MACHINE_OK);
        pte(&f,DATA_VA,pa|PTE_P|PTE_U);
        s.registers[2]=DATA_VA;s.x87.tag=0xaaaa;
        const SkrX64SystemState before=s; SkrX64RunResult r;
        const uint8_t code[]={0x0f,(uint8_t)ops[op],0x02};
        const unsigned needed=ops[op]>=0x60&&ops[op]<=0x62?4:8;
        const SkrX64RunStatus status=run(&f,&s,code,3,0,SKR_X64_RUN_REFERENCE,&r);
        if(bytes>=needed) {
            assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED&&r.instructions==1&&s.rip==before.rip+3);
            assert((leaf(&f,DATA_VA)&(PTE_A|PTE_D))==PTE_A);
        } else {
            assert(status==SKR_X64_RUN_MEMORY_FAULT&&!r.instructions&&s.rip==before.rip);
            fp_same(&s,&before);
            assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));
        }
        assert(r.memory_width==needed&&!f.mmio_calls&&!r.mmio_accesses);
        for(unsigned i=0;i<4;++i)assert(storage[i]==0x6b&&storage[12+i]==0x6b);
        ++footprint;
    }
    printf("Independent MMX controls PASS priorities=%u physical-region-spans=%u\n",priority,footprint);
    return 0;
}
