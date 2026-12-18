#define main unused_sse_suite
#include "x64_system_sse_move_regression.c"
#undef main
int main(void){
for(unsigned store=0;store<2;++store)for(unsigned bits=0;bits<8;++bits){
 Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[2]=DATA_VA;
 f.paging.cr0_extra_flags=(bits&1?SKR_X64_CR0_EM:0)|(bits&2?SKR_X64_CR0_TS:0);if(bits&4)s.x87.status|=0x81;
 pte(&f,DATA_VA,MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX);SkrX64SystemState before=s;
 const uint8_t code[]={0xf0,0x0f,(uint8_t)(store?0x7f:0x6f),0x02};SkrX64RunResult r={0};
 assert(run(&f,&s,code,sizeof code,0,SKR_X64_RUN_REFERENCE,&r)==SKR_X64_RUN_UNSUPPORTED_GUEST);
 assert(!r.instructions&&!r.interrupt_vector&&!r.memory_width&&!r.mmio_accesses&&!f.mmio_calls);
 unchanged(&s,&before);assert(!memcmp(s.fx.xmm,before.fx.xmm,sizeof s.fx.xmm));assert(s.rip==before.rip);
 assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));}
puts("MMX LOCK memory scoped refusal: 16 controls PASS (no #UD claim, no MMIO or state commit)");return 0;}
