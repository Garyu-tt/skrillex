/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/machine.h"
#include "skrillex/x64_mmu.h"
#include <openssl/sha.h>
#include <stdio.h>
#include <string.h>

/* Pinned Debian 4 MiB split flash layout. Only this CODE is accepted by the experiment. */
enum { CODE_BYTES = 3653632 };
static unsigned char code[CODE_BYTES];
static const unsigned char expected_digest[32] = {
    0x1a,0x46,0x29,0x55,0x74,0x43,0x0c,0xfb,0x7f,0x82,0x5e,0xe3,0xe4,0xdc,0x64,0xb0,
    0x52,0xac,0xbe,0xf0,0x8e,0x31,0x03,0x77,0xed,0x7c,0x64,0xcb,0x75,0x7a,0x9d,0xc1
};

/* Partial real-address CPU before the first far transfer. CS has a 16-bit
 * default operand/address size. MOV from CR is always a 32-bit transfer here. */
typedef struct {
    uint32_t gpr[8], cr0, cs_base, cs_limit;
    uint16_t cs, ip;
} ResetCpu;

enum Step { RETIRED, MODE_UNSUPPORTED, FETCH_FAULT, OPCODE_UNSUPPORTED };

static enum Step reset_step(const SkrMachine *bus, ResetCpu *cpu) {
    if (cpu->cr0 & (SKR_X64_CR0_PE | SKR_X64_CR0_PG)) return MODE_UNSUPPORTED;
    const uint64_t address=(uint64_t)cpu->cs_base+cpu->ip;
    const uint8_t *insn;
    if (cpu->ip>cpu->cs_limit ||
        skr_machine_ram_span(bus,address,1,SKR_MACHINE_EXECUTE,&insn)) return FETCH_FAULT;
    if (insn[0]!=0x0f) return OPCODE_UNSUPPORTED;
    if (cpu->cs_limit-cpu->ip<2 ||
        skr_machine_ram_span(bus,address,3,SKR_MACHINE_EXECUTE,&insn)) return FETCH_FAULT;
    if (insn[1]!=0x20 || (insn[2]&0xf8)!=0xc0) return OPCODE_UNSUPPORTED;
    /* Unprefixed register encoding: ModR/M.reg selects CR0; r/m selects GPR. */
    cpu->gpr[insn[2]&7]=cpu->cr0;
    cpu->ip=(uint16_t)(cpu->ip+3);
    return RETIRED;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    FILE *file = fopen(argv[1],"rb");
    if (!file) return 2;
    int full = fread(code,1,sizeof code,file)==sizeof code && fgetc(file)==EOF && !ferror(file);
    fclose(file);
    unsigned char digest[32];
    if (!full || !SHA256(code,sizeof code,digest) || memcmp(digest,expected_digest,32)) return 2;

    const uint64_t end=UINT64_C(1)<<32, base=end-sizeof code;
    const uint64_t cs_cache_base=UINT64_C(0xffff0000), ip=0xfff0;
    const uint64_t fetch=cs_cache_base+ip;
    SkrMachine bus={0};
    const uint8_t *span;
    if (skr_machine_map_ram(&bus,base,code,sizeof code,SKR_MACHINE_READ|SKR_MACHINE_EXECUTE) ||
        skr_machine_write_le(&bus,fetch,1,0)!=SKR_MACHINE_PERMISSION ||
        skr_machine_ram_span(&bus,end,1,SKR_MACHINE_READ,&span)!=SKR_MACHINE_UNMAPPED ||
        skr_machine_ram_span(&bus,base-1,1,SKR_MACHINE_READ,&span)!=SKR_MACHINE_UNMAPPED ||
        skr_machine_ram_span(&bus,fetch,16,SKR_MACHINE_EXECUTE,&span) ||
        span!=code+sizeof code-16 || memcmp(span,"\x0f\x20\xc0",3)) return 1;
    printf("physical fetch 0xfffffff0:");
    for (size_t i=0;i<16;i++) printf(" %02x",span[i]);
    puts("");
    SkrX64MmuConfig mmu={.physical_address_bits=48};
    if (skr_x64_mmu_load_cr0(&mmu,UINT64_C(0x60000010))!=SKR_X64_MMU_INVALID_CONFIG)
        return 1;
    puts("Paged System: reset CR0 rejected (INVALID_CONFIG)");
    ResetCpu cpu={.cs=0xf000,.cs_base=(uint32_t)cs_cache_base,.cs_limit=0xffff,
                  .ip=(uint16_t)ip,.cr0=0x60000010};
    ResetCpu test=cpu;
    test.cs_limit=test.ip+1;
    if (reset_step(&bus,&test)!=FETCH_FAULT || test.ip!=ip || test.gpr[0]) return 1;
    test=cpu;
    test.cr0|=SKR_X64_CR0_PE;
    if (reset_step(&bus,&test)!=MODE_UNSUPPORTED || test.ip!=ip || test.gpr[0]) return 1;
    test=cpu;
    test.cr0=SKR_X64_CR0_ET;
    if (reset_step(&bus,&test)!=RETIRED || test.gpr[0]!=test.cr0) return 1;
    if (reset_step(&bus,&cpu)!=RETIRED || cpu.gpr[0]!=cpu.cr0 || cpu.ip!=0xfff3) return 1;
    printf("Reset MOV retired=1 CS=%04x IP=%04x EAX=%08x CR0=%08x\n",
           cpu.cs,cpu.ip,cpu.gpr[0],cpu.cr0);
    if (reset_step(&bus,&cpu)!=OPCODE_UNSUPPORTED || cpu.ip!=0xfff3 ||
        skr_machine_ram_span(&bus,(uint64_t)cpu.cs_base+cpu.ip,2,SKR_MACHINE_EXECUTE,&span) ||
        !SHA256(code,sizeof code,digest) || memcmp(digest,expected_digest,32)) return 1;
    printf("Stopped before %02x %02x at physical 0xfffffff3; ROM digest unchanged\n",span[0],span[1]);
    return 0;
}
