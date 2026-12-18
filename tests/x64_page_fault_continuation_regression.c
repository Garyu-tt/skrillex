/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Targeted continuation controls. The preserved before-fix witness records
 * the original refusal; it does not prove physical S33 frame relocation. */
#define main original_system_fault_regression_main
#include "x64_system_fault_regression.c"
#undef main

enum { WITNESS_HANDLER = 16, RELOCATED_FRAME = 0x200 };
#define USER_FIRST (CODE_VA + 8 * PAGE_SIZE)
#define USER_SECOND (USER_FIRST + PAGE_SIZE)
#define WITNESS_VALUE UINT64_C(0x123456789abcdef0)

static const uint8_t witness_code[] = {
    0x48,0x89,0x01,                    /* Original __put_user_8: mov [rcx],rax. */
    0x48,0x81,0xc1,0x00,0x10,0x00,0x00, /* add rcx,4096 */
    0x48,0x89,0x01,                    /* Write another initially absent page. */
    0xf4,0x90,0x90,
    0x41,0x0f,0x20,0xd4,              /* mov r12,cr2 */
    0x4d,0x89,0x08,                   /* mov [r8],r9: install first demand PTE */
    0x48,0x83,0xc4,0x08,              /* discard #PF error code */
    0x48,0x89,0xe6,                   /* mov rsi,rsp */
    0x4c,0x89,0xdf,                   /* mov rdi,r11: chosen IRET frame */
    0xb9,0x05,0x00,0x00,0x00,         /* mov ecx,5 */
    0xf3,0x48,0xa5,                   /* rep movsq: actual guest frame copy */
    0x4c,0x89,0xe1,                   /* mov rcx,r12: restore fault address */
    0x4c,0x89,0xdc,                   /* mov rsp,r11 */
    0x48,0xcf                         /* actual supervisor IRETQ */
};

static void verify_return(unsigned relocated, SkrX64RunMode mode) {
    Fixture f; init_fixture(&f);
    memset(f.code, 0x90, sizeof f.code);
    memcpy(f.code, witness_code, sizeof witness_code);
    const uint64_t user = UINT64_C(4);
    for (unsigned level=0; level<3; ++level) {
        uint64_t entry=TABLE_PA+level*PAGE_SIZE+entry_offset(CODE_VA,39-9*level);
        assert(skr_machine_write_le(&f.machine,entry,8,read_physical64(&f.machine,entry)|user)==SKR_MACHINE_OK);
    }
    install_gate(&f.machine,CODE_VA+WITNESS_HANDLER,INTERRUPT_GATE);
    const SkrX64SystemConfig system = {
        .idt={.idtr_base=IDT_VA,.limit=IDT_LIMIT,.cs=KERNEL_CS,.ss=KERNEL_SS},
        .lapic=&f.lapic
    };
    SkrX64SystemState s = {
        .registers = {[0]=WITNESS_VALUE,[1]=USER_FIRST+TARGET_OFFSET,
            [4]=STACK_VA+STACK_OFFSET,[8]=TABLE_ALIAS_VA+entry_offset(USER_FIRST,12),
            [9]=TARGET_PTE|user,[11]=STACK_VA+(relocated?RELOCATED_FRAME:FRAME_OFFSET+8)},
        .rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs=KERNEL_CS,.ss=KERNEL_SS,.segments_loaded=1
    };
    SkrX64RunResult r;
    assert(skr_x64_run_system(&f.machine,&paging,&system,CODE_VA,sizeof f.code,&s,1,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions==1 && r.exception_entries==1 && s.page_fault_active && !s.page_fault_no_progress);
    assert(s.cr2==USER_FIRST+TARGET_OFFSET && r.mmu.page_fault_error==SKR_X64_MMU_PF_WRITE);
    const uint64_t original_frame=s.page_fault_return_rsp;
    assert(original_frame==STACK_VA+FRAME_OFFSET+8);
    assert(skr_x64_run_system(&f.machine,&paging,&system,CODE_VA,sizeof f.code,&s,9,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions==9 && r.interrupt_returns==1 && !r.exception_entries);
    assert(s.rip==CODE_VA && s.cs==KERNEL_CS && s.ss==KERNEL_SS);
    assert(s.registers[4]==STACK_VA+STACK_OFFSET && s.registers[0]==WITNESS_VALUE);
    assert(s.page_fault_active==relocated);
    assert(!s.page_fault_no_progress);
    assert(s.page_fault_return_rsp==(relocated?original_frame:0));
    if(relocated) assert(!memcmp(f.stack+RELOCATED_FRAME,f.stack+FRAME_OFFSET+8,40));
    const SkrX64RunStatus status=skr_x64_run_system(&f.machine,&paging,&system,CODE_VA,sizeof f.code,&s,3,mode,&r);
    assert(read_physical64(&f.machine,TARGET_PA+TARGET_OFFSET)==WITNESS_VALUE);
    assert(read_physical64(&f.machine,leaf_address(USER_SECOND))==0);
    assert(s.cr2==USER_SECOND+TARGET_OFFSET);
    assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions==3 && r.exception_entries==1);
    assert(s.rip==CODE_VA+WITNESS_HANDLER+READ_CR2_BYTES && !s.page_fault_no_progress);
    assert(r.mmu.page_fault_error==SKR_X64_MMU_PF_WRITE && s.registers[0]==WITNESS_VALUE);
    assert(read_physical64(&f.machine,STACK_PA+FRAME_OFFSET)==SKR_X64_MMU_PF_WRITE);
    assert(read_physical64(&f.machine,STACK_PA+FRAME_OFFSET+8)==CODE_VA+10);
}

/* A successfully entered handler may fault later, or schedule a different
 * kernel context. Neither is a fault during construction of the first frame. */
static void verify_nested(unsigned switched_stack, unsigned split_before_fault, SkrX64RunMode mode) {
    Fixture f; init_fixture(&f);
    memset(f.code,0x90,sizeof f.code);
    const uint8_t put_user[] = {0x48,0x89,0x01,0xf4};
    const uint8_t handler[] = {
        0x41,0x0f,0x20,0xd4,              /* First handler instruction retires. */
        0x48,0x81,0xc1,0x00,0x10,0x00,0x00,
        0x48,0x89,0x01,0xf4              /* Nested put_user on another page. */
    };
    const uint8_t switch_context[] = {
        0x4c,0x89,0xdc,                   /* mov rsp,r11 */
        0x4c,0x89,0xf1,                   /* mov rcx,r14 */
        0x41,0xff,0xe5                    /* jmp r13 */
    };
    memcpy(f.code,put_user,sizeof put_user);
    memcpy(f.code+WITNESS_HANDLER,handler,sizeof handler);
    memcpy(f.code+48,put_user,sizeof put_user);
    if(switched_stack) memcpy(f.code+WITNESS_HANDLER+READ_CR2_BYTES,
                             switch_context,sizeof switch_context);
    install_gate(&f.machine,CODE_VA+WITNESS_HANDLER,INTERRUPT_GATE);
    const SkrX64SystemConfig system = {
        .idt={.idtr_base=IDT_VA,.limit=IDT_LIMIT,.cs=KERNEL_CS,.ss=KERNEL_SS},
        .lapic=&f.lapic
    };
    SkrX64SystemState s = {
        .registers={[0]=WITNESS_VALUE,[1]=USER_FIRST+TARGET_OFFSET,
            [4]=STACK_VA+STACK_OFFSET,[11]=STACK_VA+0x900,
            [13]=CODE_VA+48,[14]=USER_SECOND+TARGET_OFFSET},
        .rip=CODE_VA,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs=KERNEL_CS,.ss=KERNEL_SS,.segments_loaded=1
    };
    SkrX64RunResult r;
    assert(skr_x64_run_system(&f.machine,&paging,&system,CODE_VA,sizeof f.code,&s,1,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions==1 && r.exception_entries==1 && s.page_fault_active && !s.page_fault_no_progress);
    assert(s.rip==CODE_VA+WITNESS_HANDLER+READ_CR2_BYTES);
    const unsigned setup=switched_stack?3u:1u;
    if(split_before_fault) {
        assert(skr_x64_run_system(&f.machine,&paging,&system,CODE_VA,sizeof f.code,&s,setup,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==setup && !r.exception_entries && !s.page_fault_no_progress);
    }
    uint8_t stack_before[PAGE_SIZE]; memcpy(stack_before,f.stack,sizeof stack_before);
    const SkrX64RunStatus status=skr_x64_run_system(&f.machine,&paging,&system,
        CODE_VA,sizeof f.code,&s,split_before_fault?1u:setup+1u,mode,&r);
    assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions==(split_before_fault?1u:setup+1u));
    assert(r.exception_entries==1 && !r.interrupt_returns && s.page_fault_active && !s.page_fault_no_progress);
    assert(s.cr2==USER_SECOND+TARGET_OFFSET && r.mmu.page_fault_error==SKR_X64_MMU_PF_WRITE);
    assert(s.rip==CODE_VA+WITNESS_HANDLER+READ_CR2_BYTES);
    const size_t frame=(switched_stack?0x900u:FRAME_OFFSET)-FRAME_SIZE;
    assert(s.registers[4]==STACK_VA+frame && s.page_fault_return_rsp==STACK_VA+frame+8);
    assert(read_physical64(&f.machine,STACK_PA+frame)==SKR_X64_MMU_PF_WRITE);
    assert(read_physical64(&f.machine,STACK_PA+frame+8)==CODE_VA+(switched_stack?48u:WITNESS_HANDLER+READ_CR2_BYTES+7u));
    assert(read_physical64(&f.machine,STACK_PA+frame+16)==KERNEL_CS);
    assert(read_physical64(&f.machine,STACK_PA+frame+24)==(SKR_X64_INTERRUPT_RFLAGS_FIXED|SKR_X64_INTERRUPT_RFLAGS_RF));
    assert(read_physical64(&f.machine,STACK_PA+frame+32)==STACK_VA+(switched_stack?0x900u:FRAME_OFFSET));
    assert(read_physical64(&f.machine,STACK_PA+frame+40)==KERNEL_SS);
    assert(!memcmp(stack_before,f.stack,frame));
    assert(!memcmp(stack_before+frame+FRAME_SIZE,f.stack+frame+FRAME_SIZE,PAGE_SIZE-frame-FRAME_SIZE));
    assert(!read_physical64(&f.machine,leaf_address(USER_FIRST)));
    assert(!read_physical64(&f.machine,leaf_address(USER_SECOND)));
    assert(s.registers[0]==WITNESS_VALUE && read_physical64(&f.machine,TARGET_PA+TARGET_OFFSET)==TARGET_VALUE);
}

static void prepare_retry(Fixture *f, SkrX64SystemState *s) {
    init_fixture(f);
    memset(f->code,0x90,sizeof f->code);
    memcpy(f->code,witness_code,3);
    f->code[3]=0xf4;
    memcpy(f->code+WITNESS_HANDLER,witness_code+WITNESS_HANDLER,READ_CR2_BYTES);
    *s=(SkrX64SystemState){
        .registers={[0]=WITNESS_VALUE,[1]=USER_FIRST+TARGET_OFFSET,[4]=STACK_VA+STACK_OFFSET},
        .rip=CODE_VA,.cr2=INITIAL_CR2,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs=KERNEL_CS,.ss=KERNEL_SS,.segments_loaded=1
    };
}

static void verify_retry_state(SkrX64RunMode mode) {
    Fixture f; SkrX64SystemState s; prepare_retry(&f,&s);
    const SkrX64SystemConfig system={
        .idt={.idtr_base=IDT_VA,.limit=IDT_LIMIT,.cs=KERNEL_CS,.ss=KERNEL_SS},.lapic=&f.lapic
    };
    SkrX64RunResult r;
    uint8_t original_stack[PAGE_SIZE]; memcpy(original_stack,f.stack,sizeof original_stack);
    /* An invalid gate cannot set the retry bit or modify the exception frame. */
    assert(skr_x64_run_system(&f.machine,&paging,&system,CODE_VA,sizeof f.code,&s,1,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!r.instructions && !r.exception_entries && !s.page_fault_active && !s.page_fault_no_progress);
    assert(s.rip==CODE_VA && s.cr2==USER_FIRST+TARGET_OFFSET);
    assert(r.mmu.page_fault_error==SKR_X64_MMU_PF_WRITE && !memcmp(original_stack,f.stack,sizeof original_stack));
    install_gate(&f.machine,CODE_VA+WITNESS_HANDLER,INTERRUPT_GATE);
    assert(skr_x64_run_system(&f.machine,&paging,&system,CODE_VA,sizeof f.code,&s,1,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions==1 && r.exception_entries==1 && s.page_fault_active && !s.page_fault_no_progress);

    /* Failed first handler fetch retains the zero-retirement bit across calls. */
    prepare_retry(&f,&s);
    const uint64_t handler=NX_HANDLER_VA+WITNESS_HANDLER;
    const size_t code_size=NX_HANDLER_VA-CODE_VA+sizeof f.code;
    write_leaf(&f.machine,NX_HANDLER_VA,CODE_PA|PTE_PRESENT|PTE_NX);
    install_gate(&f.machine,handler,INTERRUPT_GATE);
    for(unsigned attempt=0;attempt<2;++attempt) {
        if(attempt) memcpy(original_stack,f.stack,sizeof original_stack);
        assert(skr_x64_run_system(&f.machine,&paging,&system,CODE_VA,code_size,&s,1,mode,&r)==SKR_X64_RUN_PAGE_FAULT);
        assert(!r.instructions && r.exception_entries==1-attempt && s.page_fault_active && s.page_fault_no_progress==1);
        assert(s.rip==handler && s.cr2==handler && s.registers[4]==STACK_VA+FRAME_OFFSET);
        assert(r.mmu.page_fault_error==(SKR_X64_MMU_PF_PRESENT|SKR_X64_MMU_PF_INSTRUCTION));
        if(attempt) assert(!memcmp(original_stack,f.stack,sizeof original_stack));
        assert(read_physical64(&f.machine,TARGET_PA+TARGET_OFFSET)==TARGET_VALUE);
    }
    /* Making the handler executable permits progress; the stale bit then clears. */
    write_leaf(&f.machine,NX_HANDLER_VA,CODE_PA|PTE_PRESENT);
    assert(skr_x64_run_system(&f.machine,&paging,&system,CODE_VA,code_size,&s,1,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions==1 && !r.exception_entries && s.page_fault_active && !s.page_fault_no_progress);

    for(unsigned invalid=0;invalid<2;++invalid) {
        prepare_retry(&f,&s);
        s.page_fault_active=invalid?0u:1u;
        s.page_fault_return_rsp=invalid?0:STACK_VA+FRAME_OFFSET+8;
        s.page_fault_no_progress=invalid?1u:2u;
        SkrX64SystemState before=s;
        uint8_t tables_before[sizeof f.tables]; memcpy(tables_before,f.tables,sizeof tables_before);
        memcpy(original_stack,f.stack,sizeof original_stack);
        assert(skr_x64_run_system(&f.machine,&paging,&system,CODE_VA,sizeof f.code,&s,1,mode,&r)==SKR_X64_RUN_INVALID_ARGUMENT);
        assert(!memcmp(&before,&s,sizeof s) && !memcmp(tables_before,f.tables,sizeof tables_before));
        assert(!memcmp(original_stack,f.stack,sizeof original_stack));
    }
}

typedef struct PendingIrq { unsigned pending; } PendingIrq;
static int pending_irq_peek(void *context,uint8_t *vector) {
    PendingIrq *irq=context; if(!irq->pending) return 0;
    *vector=32; return 1;
}
static int pending_irq_accept(void *context,unsigned vector) {
    PendingIrq *irq=context; if(!irq->pending || vector!=32) return 0;
    irq->pending=0; return 1;
}

static void verify_irq_return(SkrX64RunMode mode) {
    Fixture f; SkrX64SystemState s; prepare_retry(&f,&s);
    const uint8_t later_store[]={0x48,0x81,0xc1,0,0x10,0,0,0x48,0x89,0x01};
    memcpy(f.code+WITNESS_HANDLER+READ_CR2_BYTES,later_store,sizeof later_store);
    f.code[48]=0x48; f.code[49]=0xcf;
    install_gate(&f.machine,CODE_VA+WITNESS_HANDLER,TRAP_GATE);
    const uint64_t handler=CODE_VA+48,gate=IDT_PA+32*16;
    const uint64_t low=(handler&UINT64_C(0xffff))|((uint64_t)KERNEL_CS<<16)|
        ((uint64_t)INTERRUPT_GATE<<40)|((handler&UINT64_C(0xffff0000))<<32);
    assert(skr_machine_write_le(&f.machine,gate,8,low)==SKR_MACHINE_OK);
    assert(skr_machine_write_le(&f.machine,gate+8,8,handler>>32)==SKR_MACHINE_OK);
    PendingIrq pending={0};
    const SkrX64InterruptSource source={.context=&pending,.peek=pending_irq_peek,.accept=pending_irq_accept};
    const SkrX64SystemConfig system={
        .idt={.idtr_base=IDT_VA,.limit=33*16-1,.cs=KERNEL_CS,.ss=KERNEL_SS},
        .lapic=&f.lapic,.interrupt_source=&source
    };
    s.rflags|=SKR_X64_INTERRUPT_RFLAGS_IF;
    SkrX64RunResult r;
    assert(skr_x64_run_system(&f.machine,&paging,&system,CODE_VA,sizeof f.code,&s,1,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.exception_entries==1 && s.page_fault_active && !s.page_fault_no_progress);
    const uint64_t outer_frame=s.page_fault_return_rsp;
    pending.pending=1;
    assert(skr_x64_run_system(&f.machine,&paging,&system,CODE_VA,sizeof f.code,&s,1,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions==1 && r.interrupt_entries==1 && r.interrupt_returns==1 && !r.exception_entries);
    assert(!pending.pending && s.page_fault_active && s.page_fault_return_rsp==outer_frame && !s.page_fault_no_progress);
    assert(s.rip==CODE_VA+WITNESS_HANDLER+READ_CR2_BYTES && s.registers[4]==STACK_VA+FRAME_OFFSET);
    assert(skr_x64_run_system(&f.machine,&paging,&system,CODE_VA,sizeof f.code,&s,2,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions==2 && r.exception_entries==1 && s.cr2==USER_SECOND+TARGET_OFFSET);
    assert(!s.page_fault_no_progress && !read_physical64(&f.machine,leaf_address(USER_SECOND)));
}

static void suite(SkrX64RunMode mode) {
    verify_return(0,mode); verify_return(1,mode);
    for(unsigned switched=0;switched<2;++switched)
        for(unsigned split=0;split<2;++split) verify_nested(switched,split,mode);
    verify_fault_recovery(mode);
    verify_fault_fetching_handler(mode);
    verify_retry_state(mode);
    verify_irq_return(mode);
    printf("Page-fault continuation %s: recovery and precise retry guards PASS\n",
           mode==SKR_X64_RUN_NATIVE?"native":"reference");
}

int main(void) {
    suite(SKR_X64_RUN_REFERENCE);
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        suite(SKR_X64_RUN_NATIVE);
    return 0;
}
