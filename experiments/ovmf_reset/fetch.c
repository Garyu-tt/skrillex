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
    uint32_t gpr[8], flags, cr0, cr4, cs_base, cs_limit;
    uint16_t cs, ds;
    uint32_t ip, code32;
    uint32_t ds_base, ds_limit, gdtr_base;
    uint16_t gdtr_limit;
} ResetCpu;

enum Step { RETIRED, MODE_UNSUPPORTED, FETCH_FAULT, OPCODE_UNSUPPORTED, CR4_PROFILE_UNAVAILABLE };

/* Leaf 1 EDX is the single capability source for this experiment.
 * No backend for machine checks, FX state, or SIMD exceptions is installed. */
static const uint32_t firmware_leaf1_edx = 0;
static uint32_t firmware_cr4_mask(void) {
    uint32_t mask=0;
    if (firmware_leaf1_edx & (1u<<7)) mask |= 1u<<6;
    if (firmware_leaf1_edx & (1u<<24)) mask |= 1u<<9;
    if (firmware_leaf1_edx & (1u<<25)) mask |= 1u<<10;
    return mask;
}

/* The only protected-mode step in this reset experiment is the immediate
 * far jump from the inherited 16-bit CS cache to a ring-zero GDT code segment. */
static enum Step protected_jump(const SkrMachine *bus, ResetCpu *cpu) {
    const uint8_t *insn, *d, *target;
    if (cpu->code32 || (cpu->cs & 3)) return MODE_UNSUPPORTED;
    if (cpu->ip>cpu->cs_limit || cpu->cs_limit-cpu->ip<7 ||
        skr_machine_ram_span(bus,(uint64_t)cpu->cs_base+cpu->ip,8,SKR_MACHINE_EXECUTE,&insn))
        return FETCH_FAULT;
    if (insn[0]!=0x66 || insn[1]!=0xea) return MODE_UNSUPPORTED;
    uint32_t offset=insn[2] | (uint32_t)insn[3]<<8 | (uint32_t)insn[4]<<16 | (uint32_t)insn[5]<<24;
    unsigned selector=insn[6] | (unsigned)insn[7]<<8;
    if (!selector || (selector&7) || selector+7u>cpu->gdtr_limit ||
        skr_machine_ram_span(bus,(uint64_t)cpu->gdtr_base+selector,8,SKR_MACHINE_READ,&d))
        return MODE_UNSUPPORTED;
    /* Present, ring 0, nonconforming accessed code; no descriptor writeback. */
    if ((d[5]&0xfd)!=0x99 || (d[6]&0x60)!=0x40) return MODE_UNSUPPORTED;
    uint32_t base=d[2] | (uint32_t)d[3]<<8 | (uint32_t)d[4]<<16 | (uint32_t)d[7]<<24;
    uint32_t limit=d[0] | (unsigned)d[1]<<8 | (uint32_t)(d[6]&15)<<16;
    if (d[6]&0x80) limit=(limit<<12)|0xfff;
    if (offset>limit || skr_machine_ram_span(bus,(uint64_t)base+offset,1,SKR_MACHINE_EXECUTE,&target))
        return FETCH_FAULT;
    cpu->cs=(uint16_t)selector;
    cpu->cs_base=base;
    cpu->cs_limit=limit;
    cpu->code32=1;
    cpu->ip=offset;
    return RETIRED;
}

static enum Step reset_step(const SkrMachine *bus, ResetCpu *cpu) {
    if (cpu->cr0 & SKR_X64_CR0_PG) return MODE_UNSUPPORTED;
    if ((cpu->cr0 & SKR_X64_CR0_PE) && cpu->code32) {
        const uint64_t address=(uint64_t)cpu->cs_base+cpu->ip;
        const uint8_t *instruction;
        if (cpu->ip>cpu->cs_limit || skr_machine_ram_span(bus,address,1,SKR_MACHINE_EXECUTE,&instruction))
            return FETCH_FAULT;
        if (instruction[0]==0x0f) {
            if (cpu->cs_limit-cpu->ip<1 ||
                skr_machine_ram_span(bus,address,2,SKR_MACHINE_EXECUTE,&instruction)) return FETCH_FAULT;
            if (instruction[1]==0xa2) {
                if (cpu->gpr[0]!=1) return OPCODE_UNSUPPORTED;
                cpu->gpr[0]=0;
                cpu->gpr[1]=0;
                cpu->gpr[2]=firmware_leaf1_edx;
                cpu->gpr[3]=0;
                cpu->ip+=2;
                return RETIRED;
            }
            if (instruction[1]!=0x22) return OPCODE_UNSUPPORTED;
            if (cpu->cs_limit-cpu->ip<2 ||
                skr_machine_ram_span(bus,address,3,SKR_MACHINE_EXECUTE,&instruction)) return FETCH_FAULT;
            if ((instruction[2]&0xf8)==0xe0) {
                uint32_t requested=cpu->gpr[instruction[2]&7];
                if ((cpu->cs&3) || (requested & ~firmware_cr4_mask())) return CR4_PROFILE_UNAVAILABLE;
                cpu->cr4=requested;
                cpu->ip+=3;
                return RETIRED;
            }
            return OPCODE_UNSUPPORTED;
        }
        if (instruction[0]<0xb8 || instruction[0]>0xbf) return OPCODE_UNSUPPORTED;
        if (cpu->cs_limit-cpu->ip<4 || skr_machine_ram_span(bus,address,5,SKR_MACHINE_EXECUTE,&instruction))
            return FETCH_FAULT;
        cpu->gpr[instruction[0]-0xb8]=instruction[1] | (uint32_t)instruction[2]<<8 |
                                      (uint32_t)instruction[3]<<16 | (uint32_t)instruction[4]<<24;
        cpu->ip+=5;
        return RETIRED;
    }
    if (cpu->cr0 & SKR_X64_CR0_PE) return protected_jump(bus,cpu);
    const uint64_t address=(uint64_t)cpu->cs_base+cpu->ip;
    const uint8_t *insn;
    if (cpu->ip>cpu->cs_limit ||
        skr_machine_ram_span(bus,address,1,SKR_MACHINE_EXECUTE,&insn)) return FETCH_FAULT;
    unsigned op=insn[0], length;
    if (op>=0xb8 && op<=0xbf) length=3;
    else switch (op) {
    case 0x2e: length=5; break;
    case 0x66:
        if (cpu->cs_limit-cpu->ip<1 ||
            skr_machine_ram_span(bus,address,2,SKR_MACHINE_EXECUTE,&insn)) return FETCH_FAULT;
        length=(insn[1]>=0xb8 && insn[1]<=0xbf) ? 6 : 3;
        break;
    case 0x0f: case 0xe9: length=3; break;
    case 0xfa: length=1; break;
    case 0x8e: case 0xeb: case 0xa8: case 0x74: length=2; break;
    default: return OPCODE_UNSUPPORTED;
    }
    if (length-1>cpu->cs_limit-cpu->ip ||
        skr_machine_ram_span(bus,address,length,SKR_MACHINE_EXECUTE,&insn)) return FETCH_FAULT;
    uint16_t next=(uint16_t)(cpu->ip+length);
    if (op==0x2e) {
        /* CS override, 32-bit operand size, 16-bit [BX] addressing. */
        if (memcmp(insn+1,"\x66\x0f\x01\x17",4)) return OPCODE_UNSUPPORTED;
        uint16_t offset=(uint16_t)cpu->gpr[3];
        const uint8_t *desc;
        if (offset>cpu->cs_limit || cpu->cs_limit-offset<5 ||
            skr_machine_ram_span(bus,(uint64_t)cpu->cs_base+offset,6,SKR_MACHINE_READ,&desc))
            return FETCH_FAULT;
        cpu->gdtr_limit=(uint16_t)(desc[0] | (unsigned)desc[1]<<8);
        cpu->gdtr_base=desc[2] | (uint32_t)desc[3]<<8 | (uint32_t)desc[4]<<16 | (uint32_t)desc[5]<<24;
    } else if (op==0x0f) {
        if ((insn[2]&0xf8)!=0xc0) return OPCODE_UNSUPPORTED;
        if (insn[1]==0x20) cpu->gpr[insn[2]&7]=cpu->cr0;
        else if (insn[1]==0x22) {
            uint32_t value=cpu->gpr[insn[2]&7];
            /* Only the PE transition with low legacy controls and caching enabled. */
            if (!(value&SKR_X64_CR0_PE) || (value&~0x3fu)) return MODE_UNSUPPORTED;
            cpu->cr0=value | SKR_X64_CR0_ET;
        } else return OPCODE_UNSUPPORTED;
    } else if (op>=0xb8 && op<=0xbf) {
        unsigned dst=op-0xb8;
        cpu->gpr[dst]=(cpu->gpr[dst]&0xffff0000u) | insn[1] | ((uint32_t)insn[2]<<8);
    } else if (op==0x66 && length==6) {
        cpu->gpr[insn[1]-0xb8]=insn[2] | (uint32_t)insn[3]<<8 |
                               (uint32_t)insn[4]<<16 | (uint32_t)insn[5]<<24;
    } else if (op==0x66) {
        if (insn[1]!=0x89 || (insn[2]&0xc0)!=0xc0) return OPCODE_UNSUPPORTED;
        cpu->gpr[insn[2]&7]=cpu->gpr[(insn[2]>>3)&7];
    } else if (op==0x8e) {
        if ((insn[1]&0xf8)!=0xd8) return OPCODE_UNSUPPORTED;
        cpu->ds=(uint16_t)cpu->gpr[insn[1]&7];
        cpu->ds_base=(uint32_t)cpu->ds<<4;
    } else if (op==0xfa) {
        cpu->flags &= ~0x200u;
    } else if (op==0xa8) {
        unsigned result=(cpu->gpr[0]&0xffu)&insn[1];
        unsigned parity=result;
        parity^=parity>>4;
        parity^=parity>>2;
        parity^=parity>>1;
        /* TEST clears CF and OF, sets SF/ZF/PF; AF is undefined. */
        cpu->flags &= ~0x8c5u;
        cpu->flags |= (result&0x80u) | (result==0 ? 0x40u : 0) | ((parity&1u) ? 0 : 4u);
    } else if (op==0xe9 || op==0xeb || (cpu->flags&0x40u)) {
        /* Sign extend rel8; rel16 already has the correct low 16 bits. */
        unsigned displacement=insn[1];
        if (op==0xe9) displacement |= (unsigned)insn[2]<<8;
        else if (displacement&0x80u) displacement |= 0xff00u;
        next=(uint16_t)(next+displacement);
        const uint8_t *target;
        if (next>cpu->cs_limit ||
            skr_machine_ram_span(bus,(uint64_t)cpu->cs_base+next,1,SKR_MACHINE_EXECUTE,&target))
            return FETCH_FAULT;
    }
    cpu->ip=next;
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
                  .gpr={[2]=0x60fb1},.ds_limit=0xffff,.gdtr_limit=0xffff,.flags=2,.ip=(uint16_t)ip,.cr0=0x60000010};
    ResetCpu test=cpu;
    test.cs_limit=test.ip+1;
    if (reset_step(&bus,&test)!=FETCH_FAULT || test.ip!=ip || test.gpr[0]) return 1;
    test=cpu;
    test.cr0|=SKR_X64_CR0_PE;
    if (reset_step(&bus,&test)!=MODE_UNSUPPORTED || test.ip!=ip || test.gpr[0]) return 1;
    test=cpu;
    test.cr0=SKR_X64_CR0_ET;
    if (reset_step(&bus,&test)!=RETIRED || test.gpr[0]!=test.cr0) return 1;
    /* Exercise the other conditional outcome on the same ROM bytes. */
    test=cpu;
    test.ip+=3;
    test.gpr[0]=1;
    test.flags|=0x8c5u;
    if (reset_step(&bus,&test)!=RETIRED || test.flags!=2 || test.gpr[0]!=1 ||
        reset_step(&bus,&test)!=RETIRED || test.ip!=0xfff7) return 1;
    test=cpu;
    test.ip=0xfff5;
    test.flags|=0x40;
    test.cs_limit=0xfff6;
    if (reset_step(&bus,&test)!=FETCH_FAULT || test.ip!=0xfff5) return 1;

    test=cpu;
    test.ip=0xff10;
    test.gpr[7]=0xabcd0000;
    if (reset_step(&bus,&test)!=RETIRED || test.gpr[7]!=0xabcd5042u) return 1;
    test.ip=0xfe90;
    test.flags|=0x200;
    if (reset_step(&bus,&test)!=RETIRED || test.flags!=2) return 1;
    test=cpu;
    test.ip=0xfe99;
    test.gpr[3]=0xfffb;
    if (reset_step(&bus,&test)!=FETCH_FAULT || test.ip!=0xfe99 || test.gdtr_base || test.gdtr_limit!=0xffff) return 1;
    for (unsigned retired=0;retired<=19;++retired) {
        printf("state %u %04x %08x %04x %08x %04x %08x %04x %08x %04x",
               retired,cpu.ip,cpu.cr0,cpu.cs,cpu.cs_base,cpu.cs_limit,cpu.flags,
               cpu.ds,cpu.ds_base,cpu.ds_limit);
        for (unsigned i=0;i<8;++i) printf(" %08x",cpu.gpr[i]);
        if (skr_machine_ram_span(&bus,(uint64_t)cpu.cs_base+cpu.ip,3,SKR_MACHINE_EXECUTE,&span)) return 1;
        printf(" %08x %04x %u %02x%02x%02x\n",cpu.gdtr_base,cpu.gdtr_limit,cpu.code32,span[0],span[1],span[2]);
        if (retired==14) {
            uint64_t operand=(uint64_t)cpu.cs_base+(uint16_t)cpu.gpr[3];
            if (skr_machine_ram_span(&bus,operand,6,SKR_MACHINE_READ,&span)) return 1;
            printf("operand %08x ",(unsigned)operand);
            for (unsigned i=0;i<6;++i) printf("%02x",span[i]);
            puts("");
        }
        if (retired==16) {
            test=cpu;
            test.gpr[0]|=SKR_X64_CR0_PG;
            ResetCpu before=test;
            if (reset_step(&bus,&test)!=MODE_UNSUPPORTED || memcmp(&test,&before,sizeof test)) return 1;
        }
        if (retired==17) {
            test=cpu;
            test.gdtr_limit=0x16;
            ResetCpu before=test;
            if (reset_step(&bus,&test)!=MODE_UNSUPPORTED || memcmp(&test,&before,sizeof test)) return 1;
            test=cpu;
            test.gdtr_base+=8; /* Same selector now points at the neighboring descriptor. */
            before=test;
            if (reset_step(&bus,&test)==RETIRED || memcmp(&test,&before,sizeof test)) return 1;
        }
        if (retired<19 && reset_step(&bus,&cpu)!=RETIRED) return 1;
    }
    ResetCpu before=cpu;
    if (cpu.ip!=0xfffffeb4u || cpu.gpr[0]!=0x640 ||
        reset_step(&bus,&cpu)!=CR4_PROFILE_UNAVAILABLE || memcmp(&before,&cpu,sizeof cpu) ||
        !SHA256(code,sizeof code,digest) || memcmp(digest,expected_digest,32)) return 1;
    const uint32_t denied[]={1u<<6,1u<<9,1u<<10,1u<<15,0x8640};
    for (size_t i=0;i<sizeof denied/sizeof denied[0];++i) {
        test=cpu;
        test.gpr[0]=denied[i];
        before=test;
        if (reset_step(&bus,&test)!=CR4_PROFILE_UNAVAILABLE || memcmp(&before,&test,sizeof test)) return 1;
    }
    test=cpu;
    test.gpr[0]=0;
    before=test;
    before.ip+=3;
    if (reset_step(&bus,&test)!=RETIRED || memcmp(&before,&test,sizeof test)) return 1;
    SkrMachine probe={0};
    uint8_t cpuid[]={0x0f,0xa2};
    if (skr_machine_map_ram(&probe,0x1000,cpuid,sizeof cpuid,SKR_MACHINE_READ|SKR_MACHINE_EXECUTE)) return 1;
    test=cpu;
    test.ip=0x1000;
    test.gpr[0]=1;
    if (reset_step(&probe,&test)!=RETIRED || test.ip!=0x1002 ||
        test.gpr[0] || test.gpr[1] || test.gpr[2] || test.gpr[3]) return 1;
    if (skr_x64_mmu_load_cr4(&mmu,cpu.gpr[0])!=SKR_X64_MMU_INVALID_CONFIG) return 1;
    puts("MOV CR4: 0x640 and 0x8640 rejected before commit; ROM digest verified");
    return 0;
}
