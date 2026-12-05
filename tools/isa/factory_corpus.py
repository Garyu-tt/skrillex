#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate assembler corpus and independently computed expectations.
Run every generated USIR candidate on the host and actual A64 code under QEMU.
"""
from pathlib import Path
import subprocess
import sys
from tools.isa.sleigh_usir import compile_one, render_c, Unsupported, Compiler, compile_ops
from types import SimpleNamespace

def build(out):
    out.mkdir(parents=True,exist_ok=True)
    seed=0x123456789abcdef0
    other=0xfedcba9876543210
    cases=[]
    # Each case is independent. Assembly is used only to build the test corpus;
    # the compiler consumes bytes, and has no x86 mnemonic-based lowering.
    for w,a,b in [(8,"al","cl"),(16,"ax","cx"),(32,"eax","ecx"),(64,"rax","rcx")]:
        mask=(1<<w)-1
        def write(old,v):
            return ((old & ~mask) if w<32 else 0)|(v&mask)
        cases.extend([
            (f"mov {a},{b}",write(seed,other),other),
            (f"mov {b},{a}",seed,write(other,seed)),
            (f"not {a}",write(seed,~seed),other),
            (f"not {b}",seed,write(other,~other)),
            (f"xchg {a},{b}",write(seed,other),write(other,seed)),
        ])
        for imm in (0,1,7,127):
            cases.append((f"mov {a},{imm}",write(seed,imm),other))
    cases.extend([
        ("mov ah,cl",(seed&~0xff00)|((other&255)<<8),other),
        ("mov ch,al",seed,(other&~0xff00)|((seed&255)<<8)),
        ("movzx eax,cl",other&255,other),
        ("movzx rax,cx",other&65535,other),
        ("movsx rax,cl",((other&255)-256 if other&128 else other&255)&((1<<64)-1),other),
        ("movsxd rax,ecx",((other&0xffffffff)-2**32 if other&0x80000000 else other&0xffffffff)&((1<<64)-1),other),
    ])
    for scale in (1,2,4,8):
        for disp in (0,7,-16,0x1234):
            addr=(seed+other*scale+disp)&((1<<64)-1)
            cases.append((f"lea rax,[rax+rcx*{scale}+({disp})]",addr,other))
    asm=".intel_syntax noprefix\n.text\n"+ "\n".join(insn+"\n.balign 16,0x90" for insn,_,_ in cases)+"\n"
    (out/"corpus.s").write_text(asm)
    subprocess.run(["as","--64","-o",str(out/"corpus.o"),str(out/"corpus.s")],check=True)
    subprocess.run(["objcopy","-O","binary","-j",".text",str(out/"corpus.o"),str(out/"corpus.bin")],check=True)
    raw=(out/"corpus.bin").read_bytes()
    assert len(raw)==16*len(cases)
    generated=['#include "skrillex/usir.h"','#include "skrillex/aarch64_emit.h"',
        '#include "skrillex/native_code.h"','#include <assert.h>','#include <stdio.h>','#include <string.h>']
    rows=[]
    for i,(asm,ra,rc) in enumerate(cases):
        graph=compile_one(raw[i*16:i*16+15])
        generated.append(render_c(graph,f"candidate_{i}"))
        rows.append(f'    {{candidate_{i},UINT64_C({ra}),UINT64_C({rc}),{graph["length"]},"{asm}",0x65}},')
    # Test the generic P-code primitive rather than any x86 mnemonic. The
    # existing C harness uses fixed input registers and checks all outputs.
    def reg(name,size):
        return SimpleNamespace(size=size,space=SimpleNamespace(name="register"),
                               getRegisterName=lambda:name)
    def const(value,size):
        return SimpleNamespace(size=size,space=SimpleNamespace(name="const"),offset=value)
    primitive_count=0
    for width,src,dst in ((8,"al","al"),(16,"ax","ax"),(32,"eax","eax"),(64,"rax","rax")):
        mask=(1<<width)-1
        source=seed&mask
        signed=source-(1<<width) if source&(1<<(width-1)) else source
        for kind in ("INT_LEFT","INT_RIGHT","INT_SRIGHT"):
            for count in (0,1,width-1,width,width+1,63,64,255):
                compiler=Compiler()
                # Store the dynamic count in RCX in the graph, then restore
                # it afterwards. This exercises the dynamic lowering path.
                compiler.write(reg("RCX",8),compiler.const(count))
                compiler.lower(SimpleNamespace(opcode=SimpleNamespace(name=kind),
                    output=reg(dst,width//8),inputs=[reg(src,width//8),reg("RCX",8)]))
                if width==32:
                    # P-code partial writes do not implicitly zero extend:
                    # model the explicit full-register write made by SLEIGH.
                    compiler.write(reg("RAX",8),compiler.read(reg("EAX",4)))
                compiler.write(reg("RCX",8),compiler.const(other))
                result=(source<<count if kind=="INT_LEFT" else
                        source>>count if kind=="INT_RIGHT" else signed>>count)&mask
                expected=((seed&~mask) if width<32 else 0)|result
                graph={"nodes":compiler.finish(0x1000,1)}
                i=len(rows)
                generated.append(render_c(graph,f"candidate_{i}"))
                rows.append(f'    {{candidate_{i},UINT64_C({expected}),UINT64_C({other}),1,"{kind} {width} count {count}",0x65}},')
                primitive_count+=1
    # Actual decoded arithmetic with explicitly supplied architectural
    # flag contract. Independent expected values are calculated below.
    flag_cases=[]
    for w,a,b in [(8,"al","cl"),(16,"ax","cx"),(32,"eax","ecx"),(64,"rax","rcx")]:
        mask=(1<<w)-1
        x,y=seed&mask,other&mask
        sign=1<<(w-1)
        for op in ("add","sub","cmp"):
            v=(x+y if op=="add" else x-y)&mask
            cf=(x+y>mask) if op=="add" else x<y
            of=bool(((~(x^y) if op=="add" else (x^y))&(x^v))&sign)
            af=bool((x^y^v)&16)
            pf=(v&255).bit_count()%2==0
            flags=64|int(cf)|(int(pf)<<1)|(int(af)<<2)|(int(v==0)<<3)|(int(bool(v&sign))<<4)|(int(of)<<5)
            expected=seed if op=="cmp" else ((seed&~mask) if w<32 else 0)|v
            flag_cases.append((f"{op} {a},{b}",expected,flags,w,"INT_ADD" if op=="add" else "INT_SUB"))
        # Borrow across bit 3 must set AF. All four low lanes end in zero.
        v=(x-1)&mask
        flags=64|int(x==0)|(int((v&255).bit_count()%2==0)<<1)|4|(int(v==0)<<3)|(int(bool(v&sign))<<4)|(int(x==sign)<<5)
        flag_cases.append((f"sub {a},1",((seed&~mask) if w<32 else 0)|v,flags,w,"INT_SUB"))
    # AH=0xde, plus 3 crosses the low nibble and preserves AL.
    x=(seed>>8)&255
    v=(x+3)&255
    flags=64|int(x+3>255)|(int((v&255).bit_count()%2==0)<<1)|(int(bool((x^3^v)&16))<<2)|(int(v==0)<<3)|(int(bool(v&128))<<4)|(int(bool((~(x^3)&(x^v))&128))<<5)
    flag_cases.append(("add ah,3",(seed&~0xff00)|(v<<8),flags,8,"INT_ADD"))
    asm=".intel_syntax noprefix\n.text\n"+"\n".join(a+"\n.balign 16,0x90" for a,_,_,_,_ in flag_cases)+"\n"
    (out/"flags.s").write_text(asm)
    subprocess.run(["as","--64","-o",str(out/"flags.o"),str(out/"flags.s")],check=True)
    subprocess.run(["objcopy","-O","binary","-j",".text",str(out/"flags.o"),str(out/"flags.bin")],check=True)
    raw_flags=(out/"flags.bin").read_bytes()
    assert len(raw_flags)==16*len(flag_cases)
    for i,(asm,ra,flags,width,operation) in enumerate(flag_cases):
        graph=compile_one(raw_flags[i*16:i*16+15],flag_contract={"defined":list(range(6)),"undefined":[],
                          "auxiliary_from":{"operation":operation,"width":width}})
        name=f"candidate_{len(rows)}"
        generated.append(render_c(graph,name))
        rows.append(f'    {{{name},UINT64_C({ra}),UINT64_C({other}),{graph["length"]},"{asm}",{flags}}},')
    # Do not admit incomplete or mismatched AF contracts.
    for contract in ({"defined":list(range(6)),"undefined":[]},
                     {"defined":list(range(6)),"undefined":[],"auxiliary_from":{"operation":"INT_SUB","width":8}},
                     {"defined":list(range(6)),"undefined":[],"auxiliary_from":{"operation":"INT_ADD","width":16}}):
        try: compile_one(bytes.fromhex("00c8"),flag_contract=contract)
        except Unsupported: pass
        else: raise AssertionError("incorrect AF contract admitted")
    # Direct P-code admission uses the same conservative bound as decoding.
    for length,pc in ((0,0),(16,0),(1,-1),(1,2**64-15),(1,2**64),
                      (1,1.0),(1,True)):
        compiler=Compiler()
        for check in (lambda: compiler.finish(pc,length),
                      lambda: compile_ops(bytes(length),pc,"test",[])):
            try: check()
            except Unsupported: pass
            else: raise AssertionError(f"invalid instruction boundary: {length}, {pc}")
        assert not compiler.nodes
    for length in (True,1.0):
        compiler=Compiler()
        try: compiler.finish(0,length)
        except Unsupported: pass
        else: raise AssertionError("noninteger length admitted")
        assert not compiler.nodes
    for length,pc in ((1,0),(15,0),(15,2**64-16),(1,2**64-16)):
        graph=compile_ops(bytes(length),pc,"test",[])
        assert graph["length"]==length
        assert graph["nodes"][-2]["immediate"]==pc+length
        assert graph["nodes"][-1]["op"]=="DISPATCH"
    # Schema checks must reject malformed contracts even without any P-code.
    for bad in ([], {}, {"defined":[]}, {"defined":[],"undefined":[],"typo":0},
                {"defined":None,"undefined":[]}, {"defined":"0","undefined":[]},
                {"defined":[True],"undefined":[]}, {"defined":[2.0],"undefined":[]},
                {"defined":[[2]],"undefined":[]}, {"defined":[0,0],"undefined":[]},
                {"defined":[7],"undefined":[]}, {"defined":[0],"undefined":[0]},
                {"defined":[2],"undefined":[],"auxiliary_from":{"operation":"INT_ADD","width":8.0}},
                {"defined":[2],"undefined":[],"auxiliary_from":{"operation":"INT_ADD"}},
                {"defined":[2],"undefined":[],"auxiliary_from":[]}):
        compiler=Compiler()
        for check in (lambda: compiler.finish(0x1000,1,bad),
                      lambda: compile_ops(b"\x90",0x1000,"test",[],flag_contract=bad)):
            try: check()
            except Unsupported: pass
            else: raise AssertionError(f"malformed flag contract admitted: {bad!r}")
        assert not compiler.nodes, "invalid schema emitted nodes"
    assert compile_ops(b"\x90",0x1000,"test",[],
                       flag_contract={"defined":[],"undefined":[]})["length"]==1
    # Explicit negative controls: unsupported architectural effects are not NOPs.
    for raw_hex in ("488b01","c3","0f20c0","4801c8"):
        try: compile_one(bytes.fromhex(raw_hex))
        except Unsupported: pass
        else: raise AssertionError("unsafe admission "+raw_hex)
    generated.append("""static const struct {
    int (*build)(UsirProgram *); uint64_t rax,rcx; unsigned length; const char *name; uint64_t flags;
} cases[] = {""")
    generated.extend(rows)
    generated.append("""};
int main(void) {
    for (size_t i=0;i<sizeof cases/sizeof cases[0];++i) {
        UsirProgram program;
        usir_program_init(&program);
        if (!cases[i].build(&program)) { fprintf(stderr,"build: %s\\n",cases[i].name); return 1; }
        UsirMachine initial={.registers={UINT64_C(0x123456789abcdef0),UINT64_C(0xfedcba9876543210)},
            .flags=0x65,.defined_flags=0x7f};
        for (unsigned r=2;r<32;++r) initial.registers[r]=UINT64_C(0x1122334455667788)+r;
        UsirMachine reference=initial, expected=initial;
        expected.registers[0]=cases[i].rax; expected.registers[1]=cases[i].rcx;
        expected.flags=cases[i].flags;
        expected.next_pc=0x1000+cases[i].length; expected.exited=1;
        if (usir_execute(&program,&reference,NULL)!=USIR_STATUS_OK ||
            memcmp(reference.registers,expected.registers,sizeof expected.registers) ||
            reference.flags!=expected.flags || reference.defined_flags!=expected.defined_flags ||
            reference.next_pc!=expected.next_pc || !reference.exited || reference.exception) {
            fprintf(stderr,"semantic mismatch: %s\\n",cases[i].name); return 1;
        }
        uint8_t bytes[65536]; SkrAarch64EmitResult emit;
        assert(skr_aarch64_emit_machine(&program,bytes,sizeof bytes,&emit)==SKR_AARCH64_EMIT_OK);
#if defined(__aarch64__) && defined(__linux__)
        UsirMachine generated=initial; SkrNativeCodeResult run;
        assert(skr_native_code_execute_machine(bytes,emit.code_size,&generated,&run)==SKR_NATIVE_CODE_OK);
        assert(run.executed && run.machine_status==USIR_STATUS_OK);
        assert(!memcmp(generated.registers,expected.registers,sizeof expected.registers));
        assert(generated.flags==expected.flags && generated.defined_flags==expected.defined_flags);
        assert(generated.next_pc==expected.next_pc && generated.exited && !generated.exception);
#endif
        usir_program_free(&program);
    }
    printf("Generated SLEIGH -> USIR candidates: %zu PASS\\n",sizeof cases/sizeof cases[0]);
    return 0;
}
""")
    (out/"generated.c").write_text("\n".join(generated))
    print(f"Generated {len(cases)} decoded candidate programs and {primitive_count} generic dynamic-shift cases; execution pending")
if __name__=="__main__": build(Path(sys.argv[1]))
