/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../tools/linux/replay_fault_report.h"

#include <assert.h>
#include <string.h>

static size_t capture(SkrX64RunStatus status, const SkrX64SystemState *state,
                      const SkrX64RunResult *result, char text[4096]) {
    SkrX64SystemState state_before;
    SkrX64RunResult result_before;
    memcpy(&state_before, state, sizeof state_before);
    memcpy(&result_before, result, sizeof result_before);
    FILE *out = tmpfile();
    assert(out);
    replay_report_fault(out, status, state, result);
    assert(!fflush(out));
    assert(!fseek(out, 0, SEEK_END));
    const long length = ftell(out);
    assert(length >= 0 && length < 4096);
    assert(!fseek(out, 0, SEEK_SET));
    assert(fread(text, 1, (size_t)length, out) == (size_t)length);
    text[length] = '\0';
    assert(!fclose(out));
    assert(!memcmp(state, &state_before, sizeof state_before));
    assert(!memcmp(result, &result_before, sizeof result_before));
    return (size_t)length;
}

int main(void) {
    SkrX64SystemState state = {0};
    SkrX64RunResult result = {0};
    state.cs = 0x33;
    state.ss = 0x2b;
    state.segments_loaded = 1;
    state.rip = UINT64_C(0x4a9089);
    state.registers[4] = UINT64_C(0x7ffe16955fd0);
    state.registers[5] = UINT64_C(0xffffc9000000bd20);
    state.rflags = UINT64_C(0x202);
    state.page_fault_active = 1;
    state.page_fault_return_rsp = UINT64_C(0xfffffe0000010fc8);
    /* Deliberately distinct values expose swapped, truncated or conflated fields. */
    state.cr2 = UINT64_C(0x5f5f48);
    state.cr3 = UINT64_C(0x12345678000);
    state.cr3_loaded = 1;
    state.cr4 = UINT64_C(0x6a0);
    state.cr4_loaded = 1;
    state.mmu_controls_loaded = 1;
    state.write_protect = 1;
    state.nx_enabled = 1;
    state.cr0_extra_flags = UINT64_C(0x40002);
    state.idtr_loaded = 1;
    state.idtr_base = UINT64_C(0xfffffe0000000000);
    state.idtr_limit = 0xfff;
    state.gdtr_loaded = 1;
    state.gdtr_base = UINT64_C(0xfffffe0000001000);
    state.gdtr_limit = 0x7f;
    state.tr.selector = 0x40;
    state.tr.base = UINT64_C(0xfffffe0000003000);
    state.tr.limit = 0x206f;
    result.mmu_status = SKR_X64_MMU_PAGE_FAULT;
    result.mmu.page_fault_error = SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_USER;
    result.mmu.linear_address = UINT64_C(0x5f5f48);
    result.mmu.table_address = UINT64_C(0x1234567afa8);
    result.memory_address = UINT64_C(0x5f5f48);
    result.memory_width = 8;
    /* An active guard can leave an earlier successful interrupt result intact. */
    result.interrupt_status = SKR_X64_INTERRUPT_OK;
    result.interrupt_vector = 32;
    result.interrupt.linear_address = UINT64_C(0xffff888001234000);
    result.interrupt.mmu_status = SKR_X64_MMU_OK;
    result.interrupt.mmu.page_fault_error = UINT32_C(0xdead);
    result.interrupt.mmu.linear_address = UINT64_C(0xffff888005678000);
    result.interrupt.mmu.table_address = UINT64_C(0x19876543000);
    result.exception_entries = 2;
    result.interrupt_entries = 3;
    result.interrupt_returns = 5;
    result.syscall_entries = 7;
    result.syscall_returns = 11;
    result.cr3_writes = 13;

    char text[4096];
    assert(capture(SKR_X64_RUN_PAGE_FAULT, &state, &result, text));
    assert(strstr(text, "fault-cpu cs=0033 ss=002b segments-loaded=1 rip=00000000004a9089"));
    assert(strstr(text, "rsp=00007ffe16955fd0 rbp=ffffc9000000bd20 rflags=0000000000000202 pf-active=1 "
                        "pf-no-progress=0 "
                        "pf-return-rsp=fffffe0000010fc8\n"));
    assert(strstr(text, "fault-controls cr2=00000000005f5f48 cr3=0000012345678000 "
                        "cr3-loaded=1 cr4=00000000000006a0 cr4-loaded=1 "
                        "controls-loaded=1 wp=1 nx=1 cr0-extra=0000000000040002\n"));
    assert(strstr(text, "fault-access mmu-status=4 pf-error-valid=1 pf-error=00000006 "
                        "linear=00000000005f5f48 table=000001234567afa8 "
                        "memory=00000000005f5f48 width=8"));
    assert(strstr(text, "fault-tables idtr-loaded=1 idtr=fffffe0000000000 idt-limit=0fff "
                        "gdtr-loaded=1 gdtr=fffffe0000001000 gdt-limit=007f "
                        "tr=0040 tss=fffffe0000003000 tss-limit=0000206f\n"));
    assert(strstr(text, "fault-raw-last-interrupt status=0 vector=32 "
                        "linear=ffff888001234000 mmu-status=0 pf-error-valid=0 "
                        "pf-error=0000dead mmu-linear=ffff888005678000 "
                        "mmu-table=0000019876543000"));
    assert(strstr(text, "fault-final-slice exceptions=2 interrupts=3 irets=5 "
                        "syscalls=7 sysrets=11 cr3-writes=13\n"));

    /* Distinguish an outstanding context after progress from a retry guard. */
    state.page_fault_no_progress = 1;
    assert(capture(SKR_X64_RUN_PAGE_FAULT, &state, &result, text));
    assert(strstr(text, "pf-active=1 pf-no-progress=1 pf-return-rsp=fffffe0000010fc8\n"));

    /* A real delivery failure has its own MMU fault; don't replace the original. */
    state.page_fault_active = 0;
    state.page_fault_no_progress = 0;
    state.page_fault_return_rsp = 0;
    result.interrupt_status = SKR_X64_INTERRUPT_PAGE_FAULT;
    result.interrupt_vector = 14;
    result.interrupt.mmu_status = SKR_X64_MMU_PAGE_FAULT;
    result.interrupt.mmu.page_fault_error = SKR_X64_MMU_PF_WRITE;
    assert(capture(SKR_X64_RUN_INTERRUPT_FAULT, &state, &result, text));
    assert(strstr(text, "pf-active=0 pf-no-progress=0 pf-return-rsp=0000000000000000\n"));
    assert(strstr(text, "fault-access mmu-status=4 pf-error-valid=1 pf-error=00000006"));
    assert(strstr(text, "fault-raw-last-interrupt status=5 vector=14 "
                        "linear=ffff888001234000 mmu-status=4 pf-error-valid=1 pf-error=00000002"));

    result.mmu_status = SKR_X64_MMU_TABLE_ACCESS;
    assert(capture(SKR_X64_RUN_MEMORY_FAULT, &state, &result, text));
    assert(strstr(text, "fault-access mmu-status=5 pf-error-valid=0 pf-error=00000006"));

    /* Budget, HLT, unsupported ISA and other exits keep their existing output. */
    for (unsigned s = SKR_X64_RUN_OK; s <= SKR_X64_RUN_CLOCK_FAULT; ++s) {
        if (s == SKR_X64_RUN_PAGE_FAULT || s == SKR_X64_RUN_INTERRUPT_FAULT ||
            s == SKR_X64_RUN_MEMORY_FAULT)
            continue;
        assert(!capture((SkrX64RunStatus)s, &state, &result, text));
    }
    puts("Captured replay fault state, independent delivery record and status filtering: PASS");
    return 0;
}
