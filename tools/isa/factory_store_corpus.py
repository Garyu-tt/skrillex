#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Actual decoded stores and read-modify-write, with whole-state fault checks."""
from pathlib import Path
import sys
from tools.isa.sleigh_usir import compile_one,render_c,Unsupported

def build(out):
    out.mkdir(parents=True,exist_ok=True)
    codes=[("8801",1,0),("668901",2,0),("8901",4,0),("488901",8,0),
           ("8821",1,2),("f611",1,1),("66f711",2,1),("f711",4,1),("48f711",8,1)]
    c=['#include "skrillex/usir.h"','#include "skrillex/aarch64_emit.h"',
       '#include "skrillex/native_code.h"','#include <assert.h>','#include <stdio.h>','#include <string.h>']
    rows=[]
    for i,(raw,width,kind) in enumerate(codes):
        graph=compile_one(bytes.fromhex(raw),memory_contract="flat-single-store-v1")
        assert graph["memory_store_bits"]==width*8
        c.append(render_c(graph,f"candidate_{i}"))
        rows.append(f"{{candidate_{i},{width},{kind},{graph['length']}}},")
    for raw,contract in (("488901",None),("488901","flat-readonly-v1"),
                         ("f048f711","flat-single-store-v1"),("65488901","flat-single-store-v1"),
                         ("488701","flat-single-store-v1")):
        try: compile_one(bytes.fromhex(raw),memory_contract=contract)
        except Unsupported: pass
        else: raise AssertionError("unsafe store admission "+raw)
    c.append("static const struct {int (*build)(UsirProgram *); unsigned width,kind,length;} cases[]={")
    c.extend(rows)
    c.append("""};
int main(void) {
    unsigned passed=0;
    for(size_t i=0;i<sizeof cases/sizeof cases[0];++i) {
        UsirProgram p; usir_program_init(&p);
        assert(cases[i].build(&p));
        uint8_t code[65536]; SkrAarch64EmitResult emit;
        if(skr_aarch64_emit_machine(&p,code,sizeof code,&emit)!=SKR_AARCH64_EMIT_OK) {
            fprintf(stderr,"store emitter: %zu %s\\n",i,emit.error); return 1;
        }
        for(unsigned k=0;k<4;++k) {
            const unsigned width=cases[i].width;
            const uint64_t base=0x8000;
            const uint64_t addr=k==0?base+3:k==1?base+64-width:k==2?base+65-width:base-1;
            uint8_t ram[64],expected_ram[64];
            for(unsigned j=0;j<64;++j) ram[j]=(uint8_t)(j*7+3);
            memcpy(expected_ram,ram,64);
            const uint64_t source=UINT64_C(0xfedcba9876543210);
            UsirMachine initial={.registers={source,addr},.flags=0x65,.defined_flags=0x7f,
                                 .memory=ram,.memory_size=64,.memory_base=base,.next_pc=0x9999};
            for(unsigned j=2;j<32;++j) initial.registers[j]=j+0x1234;
            const int ok=k<2;
            if(ok) for(unsigned j=0;j<width;++j) {
                unsigned off=(unsigned)(addr-base)+j;
                expected_ram[off]=cases[i].kind==1?(uint8_t)~ram[off]:
                    (uint8_t)(source>>(8*(j+(cases[i].kind==2))));
            }
            UsirMachine ref=initial;
            const UsirStatus status=ok?USIR_STATUS_OK:USIR_STATUS_MEMORY_FAULT;
            assert(usir_execute(&p,&ref,NULL)==status);
            assert(!memcmp(ref.registers,initial.registers,sizeof ref.registers));
            assert(ref.flags==initial.flags && ref.defined_flags==initial.defined_flags);
            assert(ref.exited==(unsigned)ok && ref.next_pc==(ok?0x1000+cases[i].length:initial.next_pc));
            assert(!memcmp(ram,expected_ram,64));
#if defined(__aarch64__) && defined(__linux__)
            for(unsigned j=0;j<64;++j) ram[j]=(uint8_t)(j*7+3);
            UsirMachine native=initial; SkrNativeCodeResult result;
            assert(skr_native_code_execute_machine(code,emit.code_size,&native,&result)==SKR_NATIVE_CODE_OK);
            assert(result.executed && result.machine_status==status);
            assert(!memcmp(native.registers,ref.registers,sizeof ref.registers));
            assert(native.flags==ref.flags && native.defined_flags==ref.defined_flags);
            assert(native.exited==ref.exited && native.next_pc==ref.next_pc);
            assert(!memcmp(ram,expected_ram,64));
#endif
            ++passed;
        }
        usir_program_free(&p);
    }
    printf("Factory flat single-store: %u PASS\\n",passed);
    return 0;
}
""")
    (out/"stores.c").write_text("\n".join(c))
if __name__=="__main__": build(Path(sys.argv[1]))
