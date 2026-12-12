#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate assembler corpus and independently computed expectations.
Run every generated USIR candidate on the host and actual A64 code under QEMU.
"""
from pathlib import Path
import subprocess
import sys
from tools.isa.sleigh_usir import compile_one, render_c, Unsupported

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
    # Let the assembler measure each instruction before slot padding. The
    # compiler's decoded length must not also define its own PC oracle.
    asm=".intel_syntax noprefix\n.text\n"+"\n".join(
        f".Lstart{i}:\n{insn}\n.Lend{i}:\n.balign 16,0x90"
        for i,(insn,_,_) in enumerate(cases))+"\n.section .rodata\n"
    asm+="\n".join(f".byte .Lend{i}-.Lstart{i}" for i in range(len(cases)))+"\n"
    (out/"corpus.s").write_text(asm)
    subprocess.run(["as","--64","-o",str(out/"corpus.o"),str(out/"corpus.s")],check=True)
    subprocess.run(["objcopy","-O","binary","-j",".text",str(out/"corpus.o"),str(out/"corpus.bin")],check=True)
    subprocess.run(["objcopy","-O","binary","-j",".rodata",str(out/"corpus.o"),str(out/"lengths.bin")],check=True)
    lengths=(out/"lengths.bin").read_bytes()
    if len(lengths)!=len(cases) or any(not 1<=n<=15 for n in lengths):
        raise ValueError("unexpected assembler instruction lengths")
    raw=(out/"corpus.bin").read_bytes()
    if len(raw)!=16*len(cases):
        raise ValueError("unexpected assembler corpus size")
    generated=['#include "skrillex/usir.h"','#include "skrillex/aarch64_emit.h"',
        '#include "skrillex/native_code.h"','#include <stdio.h>','#include <string.h>']
    rows=[]
    for i,(asm,ra,rc) in enumerate(cases):
        graph=compile_one(raw[i*16:i*16+15])
        length=lengths[i]
        if type(graph["length"]) is not int or graph["length"]!=length:
            raise ValueError(f"decoded length mismatch: {asm} (expected {length}, got {graph['length']})")
        generated.append(render_c(graph,f"candidate_{i}"))
        rows.append(f'    {{candidate_{i},UINT64_C({ra}),UINT64_C({rc}),{length},"{asm}"}},')
    # Explicit negative controls: unsupported architectural effects are not NOPs.
    for raw_hex in ("488b01","c3","0f20c0","4801c8"):
        try: compile_one(bytes.fromhex(raw_hex))
        except Unsupported: pass
        else: raise AssertionError("unsafe admission "+raw_hex)
    generated.append("""static const struct {
    int (*build)(UsirProgram *); uint64_t rax,rcx; unsigned length; const char *name;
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
        expected.next_pc=0x1000+cases[i].length; expected.exited=1;
        if (usir_execute(&program,&reference,NULL)!=USIR_STATUS_OK ||
            memcmp(reference.registers,expected.registers,sizeof expected.registers) ||
            reference.flags!=expected.flags || reference.defined_flags!=expected.defined_flags ||
            reference.next_pc!=expected.next_pc || !reference.exited || reference.exception) {
            fprintf(stderr,"semantic mismatch: %s\\n",cases[i].name); return 1;
        }
        uint8_t bytes[65536]; SkrAarch64EmitResult emit;
        if (skr_aarch64_emit_machine(&program,bytes,sizeof bytes,&emit)!=SKR_AARCH64_EMIT_OK) {
            fprintf(stderr,"emit: %s\\n",cases[i].name); usir_program_free(&program); return 1;
        }
#if defined(__aarch64__) && defined(__linux__)
        UsirMachine generated=initial; SkrNativeCodeResult run;
        if (skr_native_code_execute_machine(bytes,emit.code_size,&generated,&run)!=SKR_NATIVE_CODE_OK ||
            !run.executed || run.machine_status!=USIR_STATUS_OK ||
            memcmp(generated.registers,expected.registers,sizeof expected.registers) ||
            generated.flags!=expected.flags || generated.defined_flags!=expected.defined_flags ||
            generated.next_pc!=expected.next_pc || !generated.exited || generated.exception) {
            fprintf(stderr,"native mismatch: %s\\n",cases[i].name); usir_program_free(&program); return 1;
        }
#endif
        usir_program_free(&program);
    }
    printf("Generated SLEIGH -> USIR candidates: %zu PASS\\n",sizeof cases/sizeof cases[0]);
    return 0;
}
""")
    (out/"generated.c").write_text("\n".join(generated))
    print(f"Generated {len(cases)} independent candidate programs; execution pending")
if __name__=="__main__": build(Path(sys.argv[1]))
