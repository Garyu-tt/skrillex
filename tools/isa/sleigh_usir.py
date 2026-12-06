#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Experimental SLEIGH -> scalar USIR compiler. No per-x86-opcode handlers.

Offline candidate generation only. Unsupported spaces, control flow, flags,
wide values and unmodeled architectural effects fail closed; no guest execution hook.
"""
from __future__ import annotations
import argparse
import json
from pathlib import Path
from types import SimpleNamespace

class Unsupported(ValueError):
    pass

REGS = {}
for i, stem in enumerate(("A","C","D","B","SP","BP","SI","DI")):
    if i < 4:
        names = ("R"+stem+"X","E"+stem+"X",stem+"X",stem+"L")
        REGS[stem+"H"] = (i,8,8)
    else:
        names = ("R"+stem,"E"+stem,stem,stem+"L")
    for name, width in zip(names,(64,32,16,8)):
        REGS[name] = (i,0,width)
for i in range(8,16):
    for suffix,width in (("",64),("D",32),("W",16),("B",8)):
        REGS["R"+str(i)+suffix] = (i,0,width)

BINARY = {
    "INT_ADD":"IADD","INT_SUB":"ISUB","INT_MULT":"IMUL",
    "INT_AND":"IAND","INT_OR":"IOR","INT_XOR":"IXOR"
}
SHIFT = {"INT_LEFT":"SHL","INT_RIGHT":"LSHR","INT_SRIGHT":"ASHR"}
COMPARE = {"INT_EQUAL":"ICMP_EQ","INT_NOTEQUAL":"ICMP_EQ",
           "INT_LESS":"ICMP_ULT","INT_SLESS":"ICMP_ULT",
           "INT_LESSEQUAL":"ICMP_ULT","INT_SLESSEQUAL":"ICMP_ULT"}

def width(v):
    bits = v.size * 8
    if bits not in (8,16,32,64):
        raise Unsupported(f"width {bits}")
    return bits

FLAGS={"CF":0,"PF":1,"AF":2,"ZF":3,"SF":4,"OF":5,"DF":6}
BOOL={"BOOL_AND":"IAND","BOOL_OR":"IOR","BOOL_XOR":"IXOR"}

class Compiler:
    def __init__(self,*,explore_flags=False,explore_memory=False,explore_control=False,explore_store=False):
        self.nodes = []
        self.value_count=0
        self.registers = {}
        self.dirty = set()
        self.unique = {}
        self.explore_flags=explore_flags
        self.flags={}
        self.flag_reads=set()
        self.flag_writes=set()
        self.arithmetic=[]
        self.explore_memory=explore_memory
        self.explore_control=explore_control
        self.memory_reads=[]
        self.explore_store=explore_store
        self.pending_store=None
        self.branch=None

    def emit(self, op, inputs=(), bits=64, immediate=0, auxiliary=0):
        self.value_count+=1
        ident=self.value_count
        self.nodes.append(dict(id=ident,op=op,inputs=list(inputs),bits=bits,
                               immediate=immediate,auxiliary=auxiliary))
        return ident

    def const(self,x,bits=64):
        return self.emit("CONSTANT",bits=bits,immediate=x & ((1<<bits)-1))

    def binary(self,op,a,b,bits=64):
        return self.emit(op,(a,b),bits)

    def masked(self,a,bits):
        return a if bits==64 else self.binary("IAND",a,self.const((1<<bits)-1))

    def shift(self,op,a,n):
        if n==0: return a
        if not 0<n<64: raise Unsupported("out-of-range shift")
        return self.binary(op,a,self.const(n))

    def signed(self,a,bits):
        return a if bits==64 else self.shift("ASHR",self.shift("SHL",a,64-bits),64-bits)

    def boolean(self,v):
        return self.emit("SELECT",(v,self.const(1),self.const(0)))

    def truth(self,v):
        return self.binary("IXOR",self.binary("ICMP_EQ",v,self.const(0),1),self.const(1,1),1)

    def flag_id(self,v):
        if v.space.name!="register" or v.size!=1: return None
        name=v.getRegisterName().upper()
        return FLAGS.get(name)

    def reg(self,v):
        name=v.getRegisterName().upper()
        if name not in REGS or REGS[name][2]!=width(v):
            raise Unsupported("register "+name)
        return REGS[name]

    def full(self,r):
        if r not in self.registers:
            self.registers[r]=self.emit("GET_REGISTER",auxiliary=r)
        return self.registers[r]

    def load(self,address,bits):
        if not self.explore_memory: raise Unsupported("primitive LOAD")
        if self.pending_store is not None: raise Unsupported('read after staged store')
        self.memory_reads.append(bits)
        value=self.emit("LOAD",(address,),bits=bits)
        return value if bits==64 else self.emit("ZERO_EXTEND",(value,))

    def store(self,address,value,bits):
        if not self.explore_store: raise Unsupported("effect STORE")
        if self.pending_store is not None: raise Unsupported("multiple stores")
        if bits!=64: value=self.emit("TRUNCATE",(value,),bits=bits)
        self.pending_store=(address,value,bits)

    def read(self,v):
        bits=width(v)
        space=v.space.name
        if space=="const": return self.const(v.offset & ((1<<bits)-1))
        if space=="register":
            flag=self.flag_id(v)
            if flag is not None:
                if not self.explore_flags: raise Unsupported("register "+v.getRegisterName().upper())
                if flag not in self.flags:
                    self.flags[flag]=self.boolean(self.emit("GET_FLAG",bits=1,auxiliary=flag))
                    self.flag_reads.add(flag)
                return self.flags[flag]
            r,lane,bits=self.reg(v)
            return self.masked(self.shift("LSHR",self.full(r),lane),bits)
        if space=="unique":
            cells=[self.unique.get(v.offset+i) for i in range(v.size)]
            if any(c is None for c in cells): raise Unsupported("uninitialized unique slice")
            first,shift=cells[0]
            if all(c==(first,shift+8*i) for i,c in enumerate(cells)):
                return self.masked(self.shift("LSHR",first,shift),bits)
            value=self.const(0)
            for i,(node,bit) in enumerate(cells):
                byte=self.masked(self.shift("LSHR",node,bit),8)
                value=self.binary("IOR",value,self.shift("SHL",byte,8*i))
            return value
        if space=="ram" and self.explore_memory:
            return self.load(self.const(v.offset),bits)
        raise Unsupported("read space "+space)

    def write(self,v,value):
        bits=width(v)
        value=self.masked(value,bits)
        if v.space.name=="unique":
            for i in range(v.size):
                self.unique[v.offset+i]=(value,8*i)
            return
        if v.space.name=="ram" and self.explore_store:
            self.store(self.const(v.offset),value,bits)
            return
        if v.space.name!="register": raise Unsupported("write space "+v.space.name)
        flag=self.flag_id(v)
        if flag is not None:
            if not self.explore_flags: raise Unsupported("register "+v.getRegisterName().upper())
            self.flags[flag]=self.boolean(self.truth(value))
            self.flag_writes.add(flag)
            return
        r,lane,bits=self.reg(v)
        # P-code partial-register writes preserve other bytes. Explicit SLEIGH
        # zero-extension writes to the full register are lowered separately.
        if bits==64: self.registers[r]=value
        else:
            mask=((1<<bits)-1)<<lane
            prior=self.binary("IAND",self.full(r),self.const(~mask))
            self.registers[r]=self.binary("IOR",prior,self.shift("SHL",value,lane))
        self.dirty.add(r)

    # Wide P-code temporaries are split into ordinary i64 SSA limbs. The
    # machine has no SIMD register file yet: never alias wide architectural
    # registers to the scalar register array.
    def limbs(self,v):
        w=v.size*8
        if w<=64: return [self.read(v)]
        if w not in (128,256,512): raise Unsupported(f"width {w}")
        if v.space.name=="const":
            return [self.const(v.offset>>(64*i)) for i in range(w//64)]
        if v.space.name!="unique": raise Unsupported("wide architectural space "+v.space.name)
        return [self.read(SimpleNamespace(size=8,space=v.space,offset=v.offset+8*i))
                for i in range(w//64)]

    def put_limbs(self,v,values):
        w=v.size*8
        if w<=64:
            if len(values)!=1: raise Unsupported("scalar limb count")
            self.write(v,values[0])
            return
        if w not in (128,256,512) or len(values)!=w//64:
            raise Unsupported("wide output width")
        if v.space.name!="unique": raise Unsupported("wide architectural space "+v.space.name)
        for i,value in enumerate(values):
            self.write(SimpleNamespace(size=8,space=v.space,offset=v.offset+8*i),value)

    def slice_limbs(self,values,start,bits):
        if start<0 or bits<=0: raise Unsupported("wide slice bounds")
        result=[]
        for offset in range(start,start+bits,64):
            index,shift=divmod(offset,64)
            lo=values[index] if index<len(values) else self.const(0)
            value=self.shift("LSHR",lo,shift)
            if shift and index+1<len(values):
                value=self.binary("IOR",value,self.shift("SHL",values[index+1],64-shift))
            result.append(self.masked(value,min(64,start+bits-offset)))
        return result

    def wide_addsub(self,a,b,subtract):
        carry=self.const(0)
        result=[]
        for x,y in zip(a,b):
            v=self.binary("ISUB" if subtract else "IADD",x,y)
            c1=self.binary("ICMP_ULT",x,y,1) if subtract else self.binary("ICMP_ULT",v,x,1)
            out=self.binary("ISUB" if subtract else "IADD",v,carry)
            c2=self.binary("ICMP_ULT",v,carry,1) if subtract else self.binary("ICMP_ULT",out,v,1)
            carry=self.boolean(self.binary("IOR",c1,c2,1))
            result.append(out)
        return result

    def wide_multiply(self,a,b):
        # 32-bit digits: product + accumulator + carry fits exactly in u64.
        mask=self.const(0xffffffff)
        def digits(limbs):
            return [part for v in limbs for part in
                    (self.binary("IAND",v,mask),self.shift("LSHR",v,32))]
        x,y=digits(a),digits(b)
        out=[self.const(0) for _ in x]
        for i,xx in enumerate(x):
            carry=self.const(0)
            for j in range(len(x)-i):
                p=self.binary("IMUL",xx,y[j])
                t=self.binary("IADD",self.binary("IADD",p,out[i+j]),carry)
                out[i+j]=self.binary("IAND",t,mask)
                carry=self.shift("LSHR",t,32)
        return [self.binary("IOR",out[i],self.shift("SHL",out[i+1],32))
                for i in range(0,len(out),2)]

    def wide_compare(self,name,a,b):
        equal=self.const(1,1)
        less=self.const(0,1)
        for i,(x,y) in enumerate(zip(a,b)):
            if name.startswith("INT_S") and i==len(a)-1:
                bias=self.const(1<<63)
                x,y=self.binary("IXOR",x,bias),self.binary("IXOR",y,bias)
            same=self.binary("ICMP_EQ",x,y,1)
            lower=self.binary("ICMP_ULT",x,y,1)
            less=self.binary("IOR",lower,self.binary("IAND",same,less,1),1)
            equal=self.binary("IAND",equal,same,1)
        if name=="INT_EQUAL": result=equal
        elif name=="INT_NOTEQUAL": result=self.binary("IXOR",equal,self.const(1,1),1)
        elif name.endswith("LESSEQUAL"): result=self.binary("IOR",less,equal,1)
        else: result=less
        return self.boolean(result)

    def lower_wide(self,op):
        name=op.opcode.name
        args=op.inputs
        w=op.output.size*8
        sizes=[v.size*8 for v in args]
        if w not in (8,16,32,64,128,256,512) or any(x not in (8,16,32,64,128,256,512) for x in sizes):
            raise Unsupported("wide operand width")
        if name=="COPY" and sizes==[w]:
            out=self.limbs(args[0])
        elif name in ("INT_AND","INT_OR","INT_XOR","INT_ADD","INT_SUB","INT_MULT") and sizes==[w,w] and w>64:
            a,b=(self.limbs(v) for v in args)
            if name=="INT_MULT": out=self.wide_multiply(a,b)
            elif name in ("INT_ADD","INT_SUB"): out=self.wide_addsub(a,b,name=="INT_SUB")
            else: out=[self.binary(BINARY[name],x,y) for x,y in zip(a,b)]
        elif name in COMPARE and w==8 and len(sizes)==2 and sizes[0]==sizes[1] and sizes[0]>64:
            a,b=(self.limbs(v) for v in args)
            out=[self.wide_compare(name,a,b)]
        elif name in ("INT_NEGATE","INT_2COMP") and sizes==[w] and w>64:
            a=self.limbs(args[0])
            out=[self.binary("IXOR",x,self.const(-1)) for x in a] if name=="INT_NEGATE" else self.wide_addsub([self.const(0) for _ in a],a,True)
        elif name=="SUBPIECE" and len(args)==2 and args[1].space.name=="const":
            start=args[1].offset*8
            if start+w>sizes[0]: raise Unsupported("wide subpiece bounds")
            out=self.slice_limbs(self.limbs(args[0]),start,w)
        elif name=="PIECE" and len(args)==2 and sum(sizes)==w:
            # Combine nonoverlapping pieces, including sub-limb inputs.
            high,low=(self.limbs(v) for v in args)
            out=[]
            for i in range((w+63)//64):
                start=i*64
                lower=self.slice_limbs(low,start,64)[0] if start<sizes[1] else self.const(0)
                if start>=sizes[1]:
                    upper=self.slice_limbs(high,start-sizes[1],64)[0]
                elif start+64>sizes[1]:
                    upper=self.shift("SHL",high[0],sizes[1]-start)
                else: upper=self.const(0)
                out.append(self.binary("IOR",lower,upper))
        elif name in ("INT_ZEXT","INT_SEXT") and len(args)==1 and sizes[0]<w:
            out=self.limbs(args[0])
            fill=self.const(0)
            if name=="INT_SEXT":
                if sizes[0]<64: out[0]=self.signed(out[0],sizes[0])
                fill=self.shift("ASHR",out[-1],63)
            out=out+[fill]*((w+63)//64-len(out))
        elif name in SHIFT and len(args)==2 and sizes[0]==w and w>64 and args[1].space.name=="const":
            a=self.limbs(args[0])
            n=args[1].offset
            fill=self.shift("ASHR",a[-1],63) if name=="INT_SRIGHT" else self.const(0)
            padded=a+[fill]*len(a)
            if name=="INT_LEFT":
                q,b=divmod(min(n,w),64)
                out=[]
                for i in range(len(a)):
                    j=i-q
                    v=self.shift("SHL",a[j],b) if j>=0 else self.const(0)
                    if b and j>0: v=self.binary("IOR",v,self.shift("LSHR",a[j-1],64-b))
                    out.append(v)
            else:
                out=self.slice_limbs(padded,min(n,w),w)
        else:
            raise Unsupported("wide primitive "+name)
        self.put_limbs(op.output,out)

    def lower(self,op,*,terminal=False):
        name=op.opcode.name
        args=op.inputs
        if name in ("BRANCH","CBRANCH") and self.explore_control:
            # A direct external edge is different from a relative P-code
            # micro-op branch. Only admit the final operation in this graph.
            if (not terminal or op.output is not None or
                len(args)!=(2 if name=="CBRANCH" else 1) or
                args[0].space.name!="ram" or width(args[0])!=64):
                raise Unsupported("internal or nonterminal control flow")
            self.branch=(self.const(args[0].offset),
                         self.truth(self.read(args[1])) if name=="CBRANCH" else None)
            return
        if name=="STORE" and self.explore_store:
            if (op.output is not None or len(args)!=3 or args[0].space.name!="const" or
                args[0].getSpaceFromConst().name!="ram" or width(args[1]) not in (32,64)):
                raise Unsupported("nonflat STORE address")
            self.store(self.read(args[1]),self.read(args[2]),width(args[2]))
            return
        if op.output is None: raise Unsupported("effect "+name)
        if op.output.size>8 or any(v.size>8 for v in args):
            self.lower_wide(op)
            return
        bits=width(op.output)
        if name=="COPY" and len(args)==1:
            value=self.read(args[0])
        elif name=="LOAD" and len(args)==2 and self.explore_memory:
            if (args[0].space.name!="const" or args[0].getSpaceFromConst().name!="ram" or
                width(args[1]) not in (32,64)):
                raise Unsupported("nonflat LOAD address")
            value=self.load(self.read(args[1]),bits)
        elif name in BINARY and len(args)==2 and all(width(a)==bits for a in args):
            a,b=self.read(args[0]),self.read(args[1])
            value=self.binary(BINARY[name],a,b)
            if name in ("INT_ADD","INT_SUB"):
                self.arithmetic.append((name,bits,a,b,value))
        elif name in ("INT_NEGATE","INT_2COMP") and len(args)==1:
            a=self.read(args[0])
            value=self.binary("IXOR",a,self.const(-1)) if name=="INT_NEGATE" else self.binary("ISUB",self.const(0),a)
        elif name=="BOOL_NEGATE" and len(args)==1 and bits==8 and width(args[0])==8:
            value=self.boolean(self.binary("ICMP_EQ",self.read(args[0]),self.const(0),1))
        elif name in BOOL and len(args)==2 and bits==8 and all(width(a)==8 for a in args):
            a,b=(self.truth(self.read(arg)) for arg in args)
            value=self.boolean(self.binary(BOOL[name],a,b,1))
        elif name in ("INT_CARRY","INT_SCARRY","INT_SBORROW") and len(args)==2 and bits==8 and width(args[0])==width(args[1]):
            w=width(args[0])
            a,b=(self.read(arg) for arg in args)
            result=self.masked(self.binary("ISUB" if name=="INT_SBORROW" else "IADD",a,b),w)
            if name=="INT_CARRY":
                test=self.binary("ICMP_ULT",result,a,1)
            else:
                ab=self.binary("IXOR",a,b)
                ar=self.binary("IXOR",a,result)
                if name=="INT_SCARRY": ab=self.binary("IXOR",ab,self.const(-1))
                signs=self.binary("IAND",ab,ar)
                test=self.emit("EXTRACT_BIT",(signs,),bits=1,immediate=w-1)
            value=self.boolean(test)
        elif name=="POPCOUNT" and len(args)==1:
            # Generic scalar population count (parallel bit summation).
            a=self.read(args[0])
            a=self.binary("ISUB",a,self.binary("IAND",self.shift("LSHR",a,1),self.const(0x5555555555555555)))
            a=self.binary("IADD",self.binary("IAND",a,self.const(0x3333333333333333)),
                          self.binary("IAND",self.shift("LSHR",a,2),self.const(0x3333333333333333)))
            a=self.binary("IAND",self.binary("IADD",a,self.shift("LSHR",a,4)),self.const(0x0f0f0f0f0f0f0f0f))
            value=self.shift("LSHR",self.binary("IMUL",a,self.const(0x0101010101010101)),56)
        elif name in SHIFT and len(args)==2 and width(args[0])==bits:
            a=self.read(args[0])
            if name=="INT_SRIGHT": a=self.signed(a,bits)
            fallback=self.shift("ASHR",a,63) if name=="INT_SRIGHT" else self.const(0)
            if args[1].space.name=="const":
                n=args[1].offset & ((1<<width(args[1]))-1)
                value=fallback if n>=bits else self.shift(SHIFT[name],a,n)
            else:
                # P-code shifts saturate beyond operand width. USIR shifts
                # trap outside their width: guard even the unselected path.
                n=self.read(args[1])
                valid=self.binary("ICMP_ULT",n,self.const(bits),1)
                safe=self.binary("IAND",n,self.const(63))
                shifted=self.binary(SHIFT[name],a,safe)
                value=self.emit("SELECT",(valid,shifted,fallback))
        elif name in ("INT_ZEXT","INT_SEXT") and len(args)==1 and width(args[0])<bits:
            value=self.read(args[0])
            if name=="INT_SEXT": value=self.signed(value,width(args[0]))
        elif name=="SUBPIECE" and len(args)==2 and args[1].space.name=="const":
            n=args[1].offset*8
            if n+bits>width(args[0]): raise Unsupported("subpiece bounds")
            value=self.shift("LSHR",self.read(args[0]),n)
        elif name=="PIECE" and len(args)==2 and sum(width(a) for a in args)==bits:
            value=self.binary("IOR",self.shift("SHL",self.read(args[0]),width(args[1])),self.read(args[1]))
        elif name in COMPARE and len(args)==2 and width(args[0])==width(args[1]):
            a,b=(self.read(arg) for arg in args)
            if name.startswith("INT_S"):
                # Flipping the operand sign bit maps signed order into
                # unsigned order, without requiring a new backend opcode.
                bias=self.const(1<<(width(args[0])-1))
                a,b=self.binary("IXOR",a,bias),self.binary("IXOR",b,bias)
            invert=name in ("INT_NOTEQUAL","INT_LESSEQUAL","INT_SLESSEQUAL")
            if name.endswith("LESSEQUAL"): a,b=b,a
            test=self.binary(COMPARE[name],a,b,1)
            if invert: test=self.binary("IXOR",test,self.const(1,1),1)
            value=self.boolean(test)
        else: raise Unsupported("primitive "+name)
        self.write(op.output,value)

    def finish(self,pc,length,flag_contract=None):
        commits=[]
        for reg in sorted(self.dirty):
            commits.append(dict(op="SET_REGISTER",inputs=[self.registers[reg]],auxiliary=reg))
        if flag_contract is not None:
            defined=set(flag_contract["defined"])
            undefined=set(flag_contract["undefined"])
            if defined & undefined or not (defined|undefined)<=set(FLAGS.values()):
                raise Unsupported("invalid flag contract")
            # SLEIGH may omit AF. An explicit external contract may recover
            # it from a unique two-input integer arithmetic event, not from
            # the final register or a guessed mnemonic.
            supplement=flag_contract.get("auxiliary_from")
            if supplement is not None:
                if (not isinstance(supplement,dict) or
                    set(supplement)!={"operation","width"} or
                    supplement["operation"] not in ("INT_ADD","INT_SUB") or
                    supplement["width"] not in (8,16,32,64) or
                    FLAGS["AF"] not in defined or FLAGS["AF"] in self.flag_writes or
                    FLAGS["AF"] in self.flag_reads):
                    raise Unsupported("invalid auxiliary flag supplement")
                events=[e for e in self.arithmetic
                        if e[:2]==(supplement["operation"],supplement["width"])]
                if len(events)!=1:
                    raise Unsupported("ambiguous auxiliary flag arithmetic event")
                _,_,a,b,result=events[0]
                changed=self.binary("IXOR",self.binary("IXOR",a,b),result)
                self.flags[FLAGS["AF"]]=self.boolean(self.emit("EXTRACT_BIT",(changed,),bits=1,immediate=4))
                self.flag_writes.add(FLAGS["AF"])
            if not defined<=self.flag_writes or not self.flag_writes<=defined|undefined:
                raise Unsupported("flag contract disagrees with P-code writes")
        else:
            defined=self.flag_writes
            undefined=set()
        for flag in sorted(defined):
            value=self.truth(self.flags[flag])
            commits.append(dict(op="SET_FLAG",inputs=[value],auxiliary=flag))
        for flag in sorted(undefined):
            commits.append(dict(op="UNDEFINE_FLAG",inputs=[],auxiliary=flag))
        # All potentially trapping reads and computations precede the only
        # store. Register/flag effects cannot publish before its bounds check.
        if self.pending_store is not None:
            address,value,_=self.pending_store
            self.nodes.append(dict(op="STORE",inputs=[address,value],auxiliary=0))
        self.nodes.extend(commits)
        dest=self.const(pc+length)
        if self.branch is None:
            self.nodes.append(dict(op="DISPATCH",inputs=[dest],auxiliary=0))
        else:
            target,condition=self.branch
            self.nodes.append(dict(op="DISPATCH_IF" if condition is not None else "DISPATCH",
                inputs=[condition,target,dest] if condition is not None else [target],auxiliary=0))
        return self.nodes

def compile_one(code,pc=0x1000,*,context=None,flag_contract=None,
                memory_contract=None,control_contract=None):
    import pypcode
    if not 1<=len(code)<=15 or not 0<=pc<=2**64-16:
        raise Unsupported("invalid instruction buffer/PC")
    ctx=context if context is not None else pypcode.Context("x86:LE:64:default")
    ctx.reset()
    # The decoder may report a length beyond the supplied buffer; never accept it.
    decoded=ctx.disassemble(code,base_address=pc,max_instructions=1).instructions
    if len(decoded)!=1 or decoded[0].length>len(code):
        raise Unsupported("incomplete instruction")
    length=decoded[0].length
    ops=ctx.translate(code[:length],base_address=pc,max_instructions=1).ops
    marks=[op for op in ops if op.opcode.name=="IMARK"]
    if not ops or ops[0].opcode.name!="IMARK" or len(marks)!=1 or len(marks[0].inputs)!=1:
        raise Unsupported("instruction boundary")
    mark=marks[0].inputs[0]
    if mark.offset!=pc or mark.size!=length: raise Unsupported("decoder disagreement")
    return compile_ops(code[:length],pc,decoded[0].mnem,ops[1:],flag_contract=flag_contract,
                       memory_contract=memory_contract,control_contract=control_contract)

def compile_ops(code,pc,mnemonic,ops,*,explore_flags=False,flag_contract=None,
                explore_memory=False,memory_contract=None,explore_control=False,control_contract=None):
    if memory_contract not in (None,"flat-readonly-v1","flat-single-store-v1"):
        raise Unsupported("unknown memory contract")
    if control_contract not in (None,"terminal-direct-v1"):
        raise Unsupported("unknown control contract")
    # Segmented accesses, LOCK and address semantics outside the explicitly
    # approved flat model are not silently accepted by an execution contract.
    if memory_contract is not None:
        for byte in code:
            if byte in (0xf0,0x64,0x65):
                raise Unsupported("memory contract excludes LOCK/FS/GS")
            if byte not in (0x66,0x67,0xf2,0xf3,0x26,0x2e,0x36,0x3e) and not 0x40<=byte<=0x4f:
                break
    compiler=Compiler(explore_flags=explore_flags or flag_contract is not None,
                      explore_memory=explore_memory or memory_contract is not None,
                      explore_control=explore_control or control_contract is not None,
                      explore_store=explore_memory and memory_contract is None or memory_contract=="flat-single-store-v1")
    for index,op in enumerate(ops): compiler.lower(op,terminal=index==len(ops)-1)
    length=len(code)
    graph={"schema_version":1,"status":"candidate","architecture":"x86-64",
            "bytes":code[:length].hex(),"pc":pc,"length":length,
            "mnemonic":mnemonic,"pcode_ops":len(ops),
            "nodes":compiler.finish(pc,length,flag_contract)}
    if compiler.flag_reads or compiler.flag_writes or flag_contract is not None:
        graph["flag_reads"]=sorted(compiler.flag_reads)
        graph["flag_writes"]=sorted(compiler.flag_writes)
        graph["flag_contract"]=flag_contract
    if compiler.memory_reads:
        graph["memory_reads"]=compiler.memory_reads
        graph["memory_contract"]=memory_contract
    if compiler.pending_store is not None:
        # Implicitly atomic exchange is outside this flat non-atomic contract.
        if memory_contract is not None and mnemonic.upper()=="XCHG":
            raise Unsupported("implicit atomic exchange")
        graph["memory_store_bits"]=compiler.pending_store[2]
        graph["memory_contract"]=memory_contract
    if compiler.branch is not None:
        graph["control_contract"]=control_contract
    return graph

def render_c(graph,name="build_candidate"):
    if not name.isidentifier() or not name.isascii(): raise ValueError("invalid function name")
    if ("flag_reads" in graph or "flag_writes" in graph) and graph.get("flag_contract") is None:
        raise Unsupported("unresolved architectural flag contract")
    if "memory_reads" in graph and graph.get("memory_contract") not in ("flat-readonly-v1","flat-single-store-v1"):
        raise Unsupported("unresolved memory contract")
    if "memory_store_bits" in graph and graph.get("memory_contract")!="flat-single-store-v1":
        raise Unsupported("unresolved store contract")
    if "control_contract" in graph and graph["control_contract"]!="terminal-direct-v1":
        raise Unsupported("unresolved control contract")
    lines=[f"static int {name}(UsirProgram *p) {{"]
    for node in graph["nodes"]:
        args=node["inputs"]
        inputs="(UsirValue[]){"+",".join(f"v{i}" for i in args)+"}" if args else "NULL"
        op="USIR_OP_"+node["op"]
        aux=node["auxiliary"]
        if "id" in node:
            ident=node["id"]
            lines.append(f"    UsirValue v{ident}=usir_emit_value(p,{op},usir_type_integer({node['bits']}),{inputs},{len(args)},UINT64_C({node['immediate']}),{aux});")
            lines.append(f"    if (!v{ident}) return 0;")
        else:
            lines.append(f"    if (usir_emit_effect(p,{op},{inputs},{len(args)},0,{aux})!=USIR_STATUS_OK) return 0;")
    return "\n".join(lines+["    return usir_validate(p,NULL,0)==USIR_STATUS_OK;","}",""])

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("hex")
    parser.add_argument("--pc",type=lambda x:int(x,0),default=0x1000)
    parser.add_argument("--format",choices=("json","c"),default="json")
    args=parser.parse_args()
    try: graph=compile_one(bytes.fromhex(args.hex),args.pc)
    except (Unsupported,ValueError) as error: parser.exit(2,f"unsupported: {error}\n")
    print(json.dumps(graph,sort_keys=True,indent=2) if args.format=="json" else render_c(graph))
if __name__=="__main__": main()
