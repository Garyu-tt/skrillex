# SPDX-License-Identifier: GPL-3.0-or-later
"""Conditional candidate starts for small, complete, immutable synthetic TB paths."""
import ctypes as C
from typing import NamedTuple


class Step(NamedTuple):
    pc: int
    end: str
    used: int
    count: int
    target: int
    width: int
    partial: int


def require(cond,why):
    if not cond:
        raise ValueError(why)


def adapter(path):
    u=C.c_uint64
    step=C.CDLL(str(path)).candidate
    step.argtypes=(C.c_char_p,C.c_size_t,u,C.c_size_t,C.POINTER(u))
    step.restype=C.c_char_p

    def decode(pc,code,limit):
        require(0<=pc<(1<<64) and 1<=limit<=64 and 0<len(code)<=960,'bounds')
        out=(u*5)()
        end=step(code,len(code),pc,limit,out).decode('ascii')
        require(end not in ('invalid','unsupported','partial'),end)
        return Step(pc,end,*out)

    return decode


def segment(decode,entries,quantum=8192,shadow=False):
    """Treat every TB as fully completed. Fresh 960-byte upper bound at each start.
    Each quantum is a hypothetical new call. No hidden control transfers."""
    require(1<=len(entries)<=128 and 1<=quantum<=8192,'bounds')
    memory={}
    positions=[]
    for pc,data in entries:
        require(0<=pc and 0<len(data)<=4096 and pc+len(data)<1<<64,'bounds')
        for i,b in enumerate(data):
            require(memory.setdefault(pc+i,b)==b,'changed bytes')
        i=0
        while i<len(data):
            op=decode(pc+i,data[i:i+15],1)
            require(op.count==1 and 1<=op.used<=15,'position')
            positions.append(op)
            require(len(positions)<=4096,'bounds')
            i+=op.used
            require(i==len(data) or op.end not in ('jmp','jcc','sys-ret'),'internal edge')
    for a,b in zip(positions,positions[1:]):
        if a.end in ('sys-ret','sys-rep','system'):
            raise ValueError('unmodeled successor')
        valid={a.pc+a.used}
        if a.end=='jmp':
            valid={a.target}
        if a.end=='jcc':
            valid.add(a.target)
        require(b.pc in valid,'edge')

    starts=[]
    i=0
    while i<len(positions):
        pc=positions[i].pc
        window=bytearray()
        for addr in range(pc,pc+960):
            if addr not in memory:
                break
            window.append(memory[addr])
        limit=1 if i==0 and shadow else min(64,quantum-i%quantum)
        block=decode(pc,bytes(window),limit)
        # Missing bytes are an unknown suffix, not an execute fault or a
        # forced end of block. Refuse ambiguous starts at that open edge.
        require(not block.partial and block.end!='open','unknown tail')
        part=positions[i:i+block.count]
        require(len(part)==block.count and sum(x.used for x in part)==block.used,'extent')
        require(all(a.pc+a.used==b.pc for a,b in zip(part,part[1:])),'nonlinear block')
        require(not any(x.end.startswith('sys') for x in part) or
                (block.count==1 and block.end==part[0].end),'system overlap')
        if block.end=='memory':
            require(block.width and block.count==1,'memory width')
        starts.append(block)
        i+=block.count
    return starts
