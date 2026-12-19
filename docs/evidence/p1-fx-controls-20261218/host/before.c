/* Frozen f393c24 instruction-level witness; no guest changes. */
#define main related_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main
int main(void) {
    const uint8_t forms[][3]={{0x0f,0xae,0x0a},{0x0f,0xae,0x12},{0x0f,0xae,0x1a}};
    const char *names[]={"FXRSTOR m512 (legacy)","LDMXCSR m32","STMXCSR m32"};
    for(unsigned i=0;i<3;++i) {
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[2]=DATA_VA+0x100;
        memset(f.data+0x100,0,512);f.data[0x100]=0x7f;f.data[0x101]=3;
        f.data[0x118]=0x80;f.data[0x119]=0x1f;
        const SkrX64SystemState before=s; uint8_t old[sizeof f.data];memcpy(old,f.data,sizeof old);
        SkrX64RunResult r;SkrX64RunStatus status=run(&f,&s,forms[i],3,0,SKR_X64_RUN_REFERENCE,&r);
        printf("%s status=%s retired=%zu rip=%016"PRIx64"\n",names[i],skr_x64_run_status_name(status),r.instructions,s.rip);
        assert(status==SKR_X64_RUN_UNSUPPORTED_GUEST && !r.instructions && s.rip==before.rip);
        unchanged(&s,&before);assert(!memcmp(&s.fx,&before.fx,sizeof s.fx));
        assert(!memcmp(old,f.data,sizeof old) && !(leaf(&f,DATA_VA)&(PTE_A|PTE_D)) && !f.mmio_calls);
    }
    puts("Before: all three missing instructions preserve architectural state and data PASS");
    return 0;
}
