/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Serialized same-ring, IST-zero experiment for one uncorrected bank-0 event. */
#include "skrillex/x64_interrupt.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { PAGE = 4096, MC_VECTOR = 18 };
enum Outcome { FRAME_READY, SHUTDOWN_REQUIRED, FRAME_REJECTED };

typedef struct { uint64_t mcg_status, mc0_status; } Bank;
#define BANK_EVENT UINT64_C(0xa000000000000001)
enum { MCIP = 4, RIPV = 1 };

static enum Outcome internal_mc(Bank *bank, unsigned reporting_enabled, const SkrMachine *machine,
    const SkrX64MmuConfig *paging, const SkrX64InterruptConfig *tables,
    SkrX64InterruptState *cpu, SkrX64InterruptResult *detail) {
    if (!reporting_enabled || (bank->mcg_status & MCIP)) return SHUTDOWN_REQUIRED;
    if (skr_x64_interrupt_enter(machine, paging, tables, MC_VECTOR, cpu, detail)
        != SKR_X64_INTERRUPT_OK) return FRAME_REJECTED;
    *bank = (Bank){MCIP | RIPV, BANK_EVENT};
    return FRAME_READY;
}

static void put64(unsigned char *p, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) p[i] = (unsigned char)(value >> (8*i));
}

static void check(const unsigned char *rom, unsigned enabled, unsigned deny_high) {
    unsigned char tables[4*PAGE] = {0}, stack[2*PAGE], image[PAGE];
    memcpy(image, rom, PAGE);
    memset(stack, 0xa5, sizeof stack);
    SkrMachine m = {0};
    const unsigned rw = SKR_MACHINE_READ | SKR_MACHINE_WRITE;
    assert(!skr_machine_map_ram(&m, 0x1000, tables, sizeof tables, rw));
    assert(!skr_machine_map_ram(&m, 0x7000, stack, PAGE, rw));
    assert(!skr_machine_map_ram(&m, 0x8000, stack+PAGE, PAGE, rw));
    assert(!skr_machine_map_ram(&m, 0xf0000, image, PAGE, SKR_MACHINE_READ|SKR_MACHINE_EXECUTE));
    for (unsigned i = 0; i < 3; ++i) put64(tables+i*PAGE, (i+2)*PAGE+3);
    unsigned char *pt = tables+3*PAGE;
    const uint64_t nx = UINT64_C(1)<<63;
    put64(pt+7*8, nx|0x7003);
    put64(pt+8*8, nx|(deny_high ? 0x8001 : 0x8003));
    put64(pt+0xf0*8, 0xf0001);
    const SkrX64MmuConfig paging = {.cr3=0x1000, .physical_address_bits=36,
                                     .nx_enabled=1, .write_protect=1};
    const SkrX64InterruptConfig gate = {.cs=24,.ss=16,.gdtr_loaded=1,
        .gdtr_base=0xf0098,.gdtr_limit=31,.idtr_base=0xf00be,.limit=19*16-1};
    SkrX64InterruptState cpu = {.rip=0xf008a,.rsp=deny_high ? 0x8010 : 0x8000,
                                 .rflags=6,.cs=24,.ss=16};
    unsigned char original_cpu[sizeof cpu], original_tables[sizeof tables];
    memcpy(original_cpu,&cpu,sizeof cpu);
    memcpy(original_tables,tables,sizeof tables);
    SkrX64InterruptResult detail;
    Bank bank = {0};
    enum Outcome outcome = internal_mc(&bank,enabled,&m,&paging,&gate,&cpu,&detail);
    unsigned char expected[sizeof stack];
    memset(expected,0xa5,sizeof expected);
    if (enabled && !deny_high) {
        assert(outcome == FRAME_READY && cpu.rip == 0xf008c && cpu.rsp == 0x7fd8);
        assert(cpu.cs==24 && cpu.ss==16 && cpu.rflags==6);
        assert(bank.mcg_status == 5 && bank.mc0_status == BANK_EVENT);
        unsigned char entered[sizeof cpu];
        memcpy(entered,&cpu,sizeof cpu);
        assert(internal_mc(&bank,enabled,&m,&paging,&gate,&cpu,&detail)==SHUTDOWN_REQUIRED);
        assert(!memcmp(entered,&cpu,sizeof cpu));
        assert(bank.mcg_status == 5 && bank.mc0_status == BANK_EVENT);
        const uint64_t words[] = {0xf008a,24,6,0x8000,16};
        for (unsigned i=0;i<5;++i) put64(expected+0xfd8+i*8, words[i]);
        /* Only the Accessed and Dirty flags may change in successful walks. */
        for (unsigned i=0;i<sizeof tables;++i)
            assert(((tables[i]^original_tables[i]) & (i%8==0 ? 0x9f : 0xff))==0);
    } else {
        assert(outcome == (enabled ? FRAME_REJECTED : SHUTDOWN_REQUIRED));
        assert(bank.mcg_status == 0 && bank.mc0_status == 0);
        if (enabled) assert(detail.mmu_status == SKR_X64_MMU_PAGE_FAULT &&
                            detail.linear_address == 0x8000);
        assert(!memcmp(original_cpu,&cpu,sizeof cpu));
        assert(!memcmp(original_tables,tables,sizeof tables));
    }
    assert(!memcmp(expected,stack,sizeof stack) && !memcmp(rom,image,PAGE));
}

int main(void) {
    unsigned char rom[PAGE];
    assert(fread(rom,1,PAGE,stdin)==PAGE);
    check(rom,1,0);
    check(rom,0,0);
    check(rom,1,1);
    puts("PASS: vector 18 frame, disabled shutdown, split-stack refusal");
}
