#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent flat-read and terminal-edge differential corpus."""
from pathlib import Path
import sys
from tools.isa.sleigh_usir import compile_one,render_c,Unsupported

def build(out):
    out.mkdir(parents=True,exist_ok=True)
    generated=['#include "skrillex/usir.h"','#include "skrillex/aarch64_emit.h"',
               '#include "skrillex/native_code.h"','#include <assert.h>',
               '#include <stdio.h>','#include <string.h>']
    cases=[]
    # MOV RAX/EAX/AX/AL, [RCX + displacement] with narrow/unaligned/boundary reads.
    for width,prefix,opcode in [(8,"","8a"),(16,"66","8b"),(32,"","8b"),(64,"48","8b")]:
        for disp in (0,1,7,15):
            code=bytes.fromhex(prefix+opcode+"41"+f"{disp:02x}")
            graph=compile_one(code,memory_contract="flat-readonly-v1")
            cases.append((graph,width//8,disp,0,0,0))
    # RIP-relative read exercises direct RAM varnodes if SLEIGH uses them.
    graph=compile_one(bytes.fromhex("488b0501000000"),memory_contract="flat-readonly-v1")
    cases.append((graph,8,8,0,0,0))
    # Jcc truth tables: independent architectural condition from flag bits.
    for group in range(16):
        graph=compile_one(bytes((0x70+group,5)),flag_contract={"defined":[],"undefined":[]},
                          control_contract="terminal-direct-v1")
        for f in range(32):
            cf,pf,zf,sf,of=(bool(f&(1<<i)) for i in range(5))
            cond=[of,not of,cf,not cf,zf,not zf,cf or zf,not(cf or zf),
                  sf,not sf,pf,not pf,sf!=of,sf==of,zf or sf!=of,not zf and sf==of][group]
            flags=int(cf)|(int(pf)<<1)|(int(zf)<<3)|(int(sf)<<4)|(int(of)<<5)|64
            cases.append((graph,0,0,flags,0x1007 if cond else 0x1002,1))
    graph=compile_one(bytes.fromhex("eb05"),control_contract="terminal-direct-v1")
    cases.append((graph,0,0,0x65,0x1007,1))
    # Dedup generated builders so all 32 flag seeds share one graph.
    builders={}
    rows=[]
    for graph,width,disp,flags,target,kind in cases:
        key=graph["bytes"]
        if key not in builders:
            name=f"effect_{len(builders)}"
            builders[key]=name
            generated.append(render_c(graph,name))
        rows.append(f'    {{{builders[key]},{width},{disp},{flags},{target},{kind},{graph["length"]},"{key}"}},')
    for raw,kwargs in [("488b01",{}),("488901",{"memory_contract":"flat-readonly-v1"}),
                       ("64488b01",{"memory_contract":"flat-readonly-v1"}),
                       ("7405",{"flag_contract":{"defined":[],"undefined":[]}})]:
        try: compile_one(bytes.fromhex(raw),**kwargs)
        except Unsupported: pass
        else: raise AssertionError("unsupported effect admitted "+raw)
    generated.append("""static const struct {
    int (*build)(UsirProgram *); unsigned width,disp,flags,target,kind,length; const char *name;
} cases[] = {""")
    generated.extend(rows)
    generated.append("""};
int main(void) {
    size_t runs=0;
    for (size_t i=0;i<sizeof cases/sizeof cases[0];++i) {
        UsirProgram p; usir_program_init(&p);
        assert(cases[i].build(&p));
        uint8_t code[65536]; SkrAarch64EmitResult emit;
        if(skr_aarch64_emit_machine(&p,code,sizeof code,&emit)!=SKR_AARCH64_EMIT_OK) {
            fprintf(stderr,"emit %s: %s\\n",cases[i].name,emit.error);return 1;
        }
        for(unsigned fault=0;fault<(cases[i].kind?1u:2u);++fault) {
            uint8_t data[32],reference_data[32],native_data[32];
            for(unsigned k=0;k<32;++k)data[k]=(uint8_t)(0xa0+k);
            memcpy(reference_data,data,32);memcpy(native_data,data,32);
            const uint64_t seed=UINT64_C(0x123456789abcdef0);
            UsirMachine initial={.registers={seed,0x1000},.flags=cases[i].kind?cases[i].flags:0x65,
                .defined_flags=0x7f,.next_pc=0x9999,.memory_base=0x1000,
                .memory_size=fault?cases[i].disp+cases[i].width-1:32};
            for(unsigned k=2;k<32;++k)initial.registers[k]=0x11223344+k;
            UsirMachine expected=initial,reference=initial;
            reference.memory=reference_data;
            UsirStatus status=fault?USIR_STATUS_MEMORY_FAULT:USIR_STATUS_OK;
            if(!fault) {
                expected.exited=1;
                expected.next_pc=cases[i].kind?cases[i].target:0x1000+cases[i].length;
                if(!cases[i].kind) {
                    uint64_t v=0,mask=UINT64_MAX>>(64-cases[i].width*8);
                    for(unsigned k=0;k<cases[i].width;++k)v|=(uint64_t)data[cases[i].disp+k]<<(8*k);
                    expected.registers[0]=(cases[i].width<4?seed&~mask:0)|v;
                }
            }
            assert(usir_execute(&p,&reference,NULL)==status);
            assert(!memcmp(reference.registers,expected.registers,sizeof expected.registers));
            assert(reference.flags==expected.flags && reference.defined_flags==expected.defined_flags);
            assert(reference.next_pc==expected.next_pc && reference.exited==expected.exited);
            assert(!memcmp(reference_data,data,32));
#if defined(__aarch64__) && defined(__linux__)
            UsirMachine native=initial; native.memory=native_data; SkrNativeCodeResult result;
            assert(skr_native_code_execute_machine(code,emit.code_size,&native,&result)==SKR_NATIVE_CODE_OK);
            assert(result.executed && result.machine_status==status);
            assert(!memcmp(native.registers,expected.registers,sizeof expected.registers));
            assert(native.flags==expected.flags && native.defined_flags==expected.defined_flags);
            assert(native.next_pc==expected.next_pc && native.exited==expected.exited);
            assert(!memcmp(native_data,data,32));
#endif
            ++runs;
        }
        usir_program_free(&p);
    }
    printf("Factory flat-load/direct-edge: %zu PASS\\n",runs);
    return 0;
}
""")
    (out/"effects.c").write_text("\n".join(generated))
    print(f"Generated {len(builders)} builders, {len(cases)} test inputs; execution pending")
if __name__=="__main__": build(Path(sys.argv[1]))
