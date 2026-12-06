#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Differential tests for multi-limb P-code temporaries, no fake SIMD state."""
from pathlib import Path
from types import SimpleNamespace as N
import sys
from tools.isa.sleigh_usir import Compiler,render_c,Unsupported

def tmp(offset,bits): return N(size=bits//8,space=N(name="unique"),offset=offset)
def imm(value,bits): return N(size=bits//8,space=N(name="const"),offset=value)
def reg(name): return N(size=8,space=N(name="register"),getRegisterName=lambda:name)
def op(name,out,*args): return N(opcode=N(name=name),output=out,inputs=args)

def build(out):
    out.mkdir(parents=True,exist_ok=True)
    c=['#include "skrillex/usir.h"','#include "skrillex/aarch64_emit.h"',
       '#include "skrillex/native_code.h"','#include <assert.h>','#include <stdio.h>','#include <string.h>']
    rows=[]
    for w in (128,256,512):
        mask=(1<<w)-1
        pairs=((mask,1),(0,1),((1<<(w-1))|3,0xfedcba9876543210))
        for a,b in pairs:
            tests=[("INT_ADD",a+b),("INT_SUB",a-b),("INT_AND",a&b),
                   ("INT_OR",a|b),("INT_XOR",a^b)]
            if w<=256: tests.append(("INT_MULT",a*b))
            for name,expected in tests:
                p=Compiler()
                x,y,z=tmp(0,w),tmp(128,w),tmp(256,w)
                p.put_limbs(x,p.limbs(imm(a,w)))
                p.put_limbs(y,p.limbs(imm(b,w)))
                p.lower(op(name,z,x,y))
                emit_case(c,rows,p,z,w,expected&mask,name)
        a=(1<<(w-1))|0x123456789abcdef0
        signed=a-(1<<w)
        for n in (0,1,63,64,65,w-1,w,w+1):
            for name,expected in (("INT_LEFT",a<<n),("INT_RIGHT",a>>n),("INT_SRIGHT",signed>>n)):
                p=Compiler()
                x,z=tmp(0,w),tmp(256,w)
                p.put_limbs(x,p.limbs(imm(a,w)))
                p.lower(op(name,z,x,imm(n,32)))
                emit_case(c,rows,p,z,w,expected&mask,name)
    # Generic wide comparisons, including cross-limb order and signed boundary.
    # Replace the low limb of the first operand with a register-derived value
    # so the generated backend cannot assume both operands are constants.
    initial=0x123456789abcdef0+7
    for w in (128,256,512):
        mask=(1<<w)-1
        sign=1<<(w-1)
        pairs=((0,0),(mask,mask),(0,mask),(mask,0),(sign,sign-1),
               (sign-1,sign),(1<<64,(1<<64)-1),((1<<64)-1,1<<64),
               (sign+1,sign+2),(sign+2,sign+1),(initial,initial))
        for dynamic in (False,True):
            for a,b in pairs:
                for name in ("INT_EQUAL","INT_NOTEQUAL","INT_LESS",
                             "INT_LESSEQUAL","INT_SLESS","INT_SLESSEQUAL"):
                    p=Compiler()
                    x,y,z=tmp(0,w),tmp(128,w),tmp(256,8)
                    limbs=p.limbs(imm(a,w))
                    left=a
                    if dynamic:
                        limbs[0]=p.read(reg("RDI"))
                        left=(a&~((1<<64)-1))|initial
                    p.put_limbs(x,limbs)
                    p.put_limbs(y,p.limbs(imm(b,w)))
                    p.lower(op(name,z,x,y))
                    l,r=left,b
                    if name.startswith("INT_S"):
                        l=l-(1<<w) if l&sign else l
                        r=r-(1<<w) if r&sign else r
                    expected=int(l==r if name=="INT_EQUAL" else l!=r if name=="INT_NOTEQUAL"
                                 else l<=r if name.endswith("LESSEQUAL") else l<r)
                    emit_case(c,rows,p,z,64,expected,name)
    # Cross-limb SUBPIECE, PIECE and sign/zero extension.
    for offset in (1,7,8,9,15,16,24):
        p=Compiler()
        a=int("0123456789abcdef"*4,16)
        x=tmp(0,256); z=tmp(256,64)
        p.put_limbs(x,p.limbs(imm(a,256)))
        p.lower(op("SUBPIECE",z,x,imm(offset,32)))
        emit_case(c,rows,p,z,64,(a>>(8*offset))&((1<<64)-1),"SUBPIECE")
    for name in ("INT_SEXT","INT_ZEXT"):
        for width in (8,16,32,64):
            p=Compiler(); z=tmp(256,128)
            value=(1<<(width-1))|1
            p.lower(op(name,z,imm(value,width)))
            expected=value if name=="INT_ZEXT" else value-(1<<width)
            emit_case(c,rows,p,z,128,expected&((1<<128)-1),name)
    p=Compiler(); z=tmp(256,128)
    p.lower(op("PIECE",z,imm(0xfedcba9876543210,64),imm(0x123456789abcdef0,64)))
    emit_case(c,rows,p,z,128,0xfedcba9876543210123456789abcdef0,"PIECE")
    # Reject architectural wide state instead of mapping it onto GPRs.
    try: Compiler().limbs(N(size=16,space=N(name="register")))
    except Unsupported: pass
    else: raise AssertionError("wide register admitted")
    c.append("static const struct {int (*build)(UsirProgram *); unsigned n; uint64_t expected[8]; const char *name;} cases[]={")
    c.extend(rows)
    c.append("""};
int main(void) {
    for(size_t i=0;i<sizeof cases/sizeof cases[0];++i) {
        UsirProgram p; usir_program_init(&p);
        assert(cases[i].build(&p));
        UsirMachine initial={.flags=0x65,.defined_flags=0x7f};
        for(unsigned j=0;j<32;++j) initial.registers[j]=UINT64_C(0x123456789abcdef0)+j;
        UsirMachine expected=initial,ref=initial;
        for(unsigned j=0;j<cases[i].n;++j) expected.registers[j]=cases[i].expected[j];
        assert(usir_execute(&p,&ref,NULL)==USIR_STATUS_OK);
        assert(!memcmp(ref.registers,expected.registers,sizeof ref.registers));
        assert(ref.flags==initial.flags && ref.defined_flags==initial.defined_flags);
        assert(ref.exited && ref.next_pc==0x1001 && !ref.exception);
        uint8_t code[65536]; SkrAarch64EmitResult emit;
        if(skr_aarch64_emit_machine(&p,code,sizeof code,&emit)!=SKR_AARCH64_EMIT_OK) {
            fprintf(stderr,"wide emitter %zu %s: %s\\n",i,cases[i].name,emit.error); return 1;
        }
#if defined(__aarch64__) && defined(__linux__)
        UsirMachine native=initial; SkrNativeCodeResult result;
        assert(skr_native_code_execute_machine(code,emit.code_size,&native,&result)==SKR_NATIVE_CODE_OK);
        assert(result.executed && result.machine_status==USIR_STATUS_OK);
        assert(!memcmp(native.registers,ref.registers,sizeof ref.registers));
        assert(native.flags==ref.flags && native.defined_flags==ref.defined_flags);
        assert(native.exited==ref.exited && native.next_pc==ref.next_pc && !native.exception);
#endif
        usir_program_free(&p);
    }
    printf("Factory wide temporary: %zu PASS\\n",sizeof cases/sizeof cases[0]);
    return 0;
}
""")
    (out/"wide.c").write_text("\n".join(c))

def emit_case(c,rows,p,z,w,expected,name):
    names=("RAX","RCX","RDX","RBX","RSP","RBP","RSI","RDI")
    for i,value in enumerate(p.limbs(z)): p.write(reg(names[i]),value)
    fn=f"wide_{len(rows)}"
    c.append(render_c({"nodes":p.finish(0x1000,1)},fn))
    values=",".join(f"UINT64_C({(expected>>(64*i))&((1<<64)-1)})" for i in range(w//64))
    rows.append(f'{{{fn},{w//64},{{{values}}},"{name}"}},')

if __name__=="__main__": build(Path(sys.argv[1]))
